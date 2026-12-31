// The installer (setup.h): shown at the first start, drawn by the menu (menu.mm calls setup_draw in setup mode, with
// its ImGui context, fonts and input) over the pixel-art backdrop (backdrop.mm). The player picks:
//   - the game: their own copy, as an extracted folder (exefs + romfs, the update already
//     applied). Only that: no NSP / XCI files, no prod.keys, no separate update, no mods (the owner's decision);
//   - the DLC, if the game has one (project.mk) and they have it: its extracted folder, beside the game's (runtime/dlc.h);
//   - the install folder (default: this program's folder; another one gets a copy of the program first).
// A thread then does the work: the code modules into the data root's extracted/exefs, the RomFS image
// (extracted/romfs.bin, the only copy of the game data, plus the videos as files), the game code recompiled on this
// PC (runtime/gamebuild.c), and every shader compiled ahead (nvn/vulkan/device.c vk_prepare_install, with the
// release's pipeline seed): later starts go straight to the game. An app update with new game code rebuilds only that.
#include <SDL3/SDL.h>
#include <dirent.h>
#include <errno.h>
#include <math.h>
#include <pthread.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>
#include <algorithm>
#include <atomic>
#include <string>
#include <vector>
#ifdef _WIN32
#include <windows.h>
#else
#include <sys/statvfs.h>
#endif

#include "imgui.h"
#include "imgui_internal.h"  // (SetFocusID, NavCursorVisible: the start page's cursor)
#include "theme.h"
#include "option_rows.h"
#include "osk.h"
#include "pages.h"
#include "i18n.h"
#include "backdrop.h"

#ifdef __APPLE__
#import <Metal/Metal.h>
#import <QuartzCore/CAMetalLayer.h>
#endif
#include "menu.h"
#include "setup.h"

#ifndef __APPLE__
#endif
extern "C" {
#include "../diagnostics.h"
#include "../dlc.h"
#include "../mods.h"
#include "../gamebuild.h"
#include "../gamelib.h"
#include "../paths.h"
#include "../platform.h"
#include "../nup.h"
#include "../romfs_build.h"
#include "../rt.h"
#include "../switch2.h"
#include "../settings.h"
#include "../version.h"
#ifdef __APPLE__
void *ui_metal_layer(void);
void *ui_metal_device(void);
#else
bool vk_frame_begin(const float clear[4]);
void vk_frame_end(const char *shot_path);
void *vk_frame_cmd(void);
unsigned vk_integrated_short(void);
int vk_prepare_install(void (*progress)(int phase, int done, int total), volatile int *cancel);
#endif
void ui_window_init(void);
SDL_Window *ui_window(void);
}

// ------------------------------------------------------------------ files
static bool file_exists(const std::string &p) {
    struct stat st;
    return stat(p.c_str(), &st) == 0;
}
static bool is_dir(const std::string &p) {
    struct stat st;
    return stat(p.c_str(), &st) == 0 && S_ISDIR(st.st_mode);
}
static std::string lower(std::string s) {
    for (auto &c : s) c = (char)tolower((unsigned char)c);
    return s;
}
static std::string ext_of(const std::string &p) {
    size_t d = p.find_last_of('.'), s = p.find_last_of("/\\");
    return d == std::string::npos || (s != std::string::npos && d < s) ? "" : lower(p.substr(d));
}
static std::string dir_of(const std::string &p) {
    size_t s = p.find_last_of("/\\");
    return s == std::string::npos ? "." : p.substr(0, s);
}

static bool data_there(const std::string &root) {  // the RomFS image, or (a source checkout) the folder main.c makes it from
    return file_exists(root + "/romfs.bin") || is_dir(root + "/romfs/" APP_ROMFS_DIR);
}

bool setup_ready(const char *root) {
    std::string r = root;
    if (loader_peek_game((r + "/exefs/main").c_str()) == GAME_OTHER || !data_there(r)) return false;
    return gamelib_present(root);
}

// exefs: the folder with main and main.npdm; romfs: the folder with project.mk's APP_ROMFS_DIR (the game's data root).
// Found in the picked folder or a few levels below it (dumping tools nest them differently).
static int g_scan_errno;  // the first folder that couldn't be read while looking
static void find_game(const std::string &dir, int depth, std::string &exefs, std::string &romfs, std::string &package) {
    if (depth > 4 || (!exefs.empty() && !romfs.empty())) return;
    if (exefs.empty() && file_exists(dir + "/main") && file_exists(dir + "/main.npdm")) exefs = dir;
    if (romfs.empty() && is_dir(dir + "/" APP_ROMFS_DIR)) romfs = dir;
    DIR *d = opendir(dir.c_str());
    if (!d) {
        if (!g_scan_errno) g_scan_errno = errno ? errno : EACCES;
        LOG("[setup] can't read %s: %s\n", dir.c_str(), strerror(errno));
        return;
    }
    std::vector<std::string> sub;
    while (struct dirent *e = readdir(d)) {
        std::string n = e->d_name;
        if (n[0] == '.') continue;
        std::string ext = ext_of(n);
        if (package.empty() && (ext == ".xci" || ext == ".nsp")) package = dir + "/" + n;
        if (is_dir(dir + "/" + n)) sub.push_back(dir + "/" + n);
    }
    closedir(d);
    std::sort(sub.begin(), sub.end());
    for (auto &s : sub) find_game(s, depth + 1, exefs, romfs, package);
}

static double free_gb_at(const char *dir) {  // < 0: unknown
#ifdef _WIN32
    wchar_t w[1100];
    ULARGE_INTEGER avail;
    MultiByteToWideChar(CP_UTF8, 0, dir, -1, w, 1100);
    return GetDiskFreeSpaceExW(w, &avail, NULL, NULL) ? (double)avail.QuadPart / 1e9 : -1;
#else
    struct statvfs s;
    return statvfs(dir, &s) == 0 ? (double)s.f_bavail * (double)s.f_frsize / 1e9 : -1;
#endif
}
static double free_gb(const char *dir) {  // (a folder that isn't made yet: the nearest one above it that is)
    std::string d = dir;
    double gb;
    while ((gb = free_gb_at(d.c_str())) < 0) {
        size_t cut = d.find_last_of("/\\", d.size() > 1 ? d.size() - 2 : 0);
        if (cut == std::string::npos || !cut) break;
        d.resize(cut);
    }
    return gb;
}

static std::string norm(std::string s) {  // (comparing folders: one separator, one case on Windows)
    for (auto &c : s) {
        if (c == '\\') c = '/';
#ifdef _WIN32
        c = (char)tolower((unsigned char)c);
#endif
    }
    while (s.size() > 1 && s.back() == '/') s.pop_back();
    return s;
}

// ------------------------------------------------------------------ the choices (main thread; dialogs answer on any)
static pthread_mutex_t g_lock = PTHREAD_MUTEX_INITIALIZER;
static std::string g_pick_game;      // the game's folder
static std::string g_pick_dlc;       // the DLC's folder as picked, and the one in it with its files
static std::string g_dlc_dir;
static double g_dlc_gb;
static std::string g_dest;      // the install folder ("" = here)
static std::string g_here;      // this program's data root
static std::string g_notice;    // a problem with a choice, shown under it
static int g_notice_row = -1;

enum { ROW_GAME, ROW_DEST };

// The chosen game folder, checked as soon as it is chosen (its own thread: a big folder takes a moment to look through),
// so a problem shows there and not after Install. The work checks it again: the folder can change meanwhile.
struct GameCheck {
    bool ok = false;
    std::string installed;              // the game already set up by this program, there (moved, renamed, another copy of the program's)
    int nup = -1;                       // a .nup file: its package used (exefs and romfs empty)
    std::string exefs, romfs, version;  // (version: of a copy that is known, right or wrong)
    std::string head, hint;             // not ok: what is wrong, what is needed
    double need_gb = 0;                 // free space the install needs
};
static GameCheck check_game(const std::string &src);
static std::string installed_at(const std::string &dir);
static bool g_portable;  // (main thread) the confirmation's Portable mode
enum { CK_NONE, CK_BUSY, CK_BAD, CK_OK };
static std::atomic<int> g_ck{CK_NONE};
static GameCheck g_check;  // (g_lock)
static unsigned g_ck_seq;  // (g_lock) the newest choice: an older one's answer is dropped
static std::atomic<int> g_dlc_ck{CK_NONE};  // the same for the DLC's folder
static unsigned g_dlc_seq;
static std::atomic<bool> g_confirm{false};  // Continue pressed on the first step (owner 2026-12-10: the DLC is chosen there too)

static void check_done(const GameCheck &c, unsigned seq) {
    pthread_mutex_lock(&g_lock);
    if (seq == g_ck_seq) g_check = c, g_ck = c.ok ? CK_OK : CK_BAD;
    pthread_mutex_unlock(&g_lock);
    if (!c.ok) LOG("[setup] not usable: %s - %s\n", c.head.c_str(), c.hint.c_str());
}
struct CheckJob { std::string path; unsigned seq; };
static void *check_thread(void *a) {
    CheckJob *j = (CheckJob *)a;
    check_done(check_game(j->path), j->seq);
    delete j;
    return NULL;
}
static void choose_game(const std::string &p) {
    LOG("[setup] game: %s\n", p.c_str());
    g_confirm = false;
    pthread_mutex_lock(&g_lock);
    g_pick_game = p;
    g_notice.clear(), g_notice_row = -1;
    unsigned seq = ++g_ck_seq;
    g_check = GameCheck();
    g_ck = CK_BUSY;
    pthread_mutex_unlock(&g_lock);
    CheckJob *j = new CheckJob{p, seq};
    pthread_t th;
    if (pthread_create(&th, NULL, check_thread, j) == 0) pthread_detach(th);
    else check_thread(j);
}
static void *check_dlc_thread(void *a) {
    CheckJob *j = (CheckJob *)a;
    char dir[1200];
    bool ok = dlc_find(j->path.c_str(), dir, sizeof dir);
    double gb = ok ? (double)romfs_dir_bytes(dir) / 1e9 : 0;
    LOG("[setup] DLC: %s in %s\n", ok ? dir : "(none)", j->path.c_str());
    pthread_mutex_lock(&g_lock);
    if (j->seq == g_dlc_seq) g_dlc_dir = ok ? dir : "", g_dlc_gb = gb, g_dlc_ck = ok ? CK_OK : CK_BAD;
    pthread_mutex_unlock(&g_lock);
    delete j;
    return NULL;
}
static void choose_dlc(const std::string &p) {  // ("": without it)
    g_confirm = false;
    pthread_mutex_lock(&g_lock);
    g_pick_dlc = p, g_dlc_dir.clear(), g_dlc_gb = 0;
    unsigned seq = ++g_dlc_seq;
    g_dlc_ck = p.empty() ? CK_NONE : CK_BUSY;
    pthread_mutex_unlock(&g_lock);
    if (p.empty()) return;
    CheckJob *j = new CheckJob{p, seq};
    pthread_t th;
    if (pthread_create(&th, NULL, check_dlc_thread, j) == 0) pthread_detach(th);
    else check_dlc_thread(j);
}
static void forget_game(void) {  // (back to the first step)
    g_confirm = false;
    pthread_mutex_lock(&g_lock);
    g_pick_game.clear(), g_ck_seq++, g_ck = CK_NONE;
    g_notice.clear(), g_notice_row = -1;
    pthread_mutex_unlock(&g_lock);
}

static void SDLCALL picked_game(void *, const char *const *files, int) {
    if (files && files[0]) choose_game(files[0]);
}
static void SDLCALL picked_dlc(void *, const char *const *files, int) {
    if (files && files[0]) choose_dlc(files[0]);
}
static void SDLCALL picked_dest(void *, const char *const *files, int) {
    if (!files || !files[0]) return;
    if (!installed_at(files[0]).empty()) { choose_game(files[0]); return; }  // (the game is there already: nothing to install)
    pthread_mutex_lock(&g_lock);
    g_dest = files[0];
    if (g_notice_row == ROW_DEST) g_notice.clear(), g_notice_row = -1;
    pthread_mutex_unlock(&g_lock);
}

// ------------------------------------------------------------------ the work (its own thread)
enum { ST_IDLE, ST_BUSY, ST_FAILED, ST_DONE };
static std::atomic<int> g_state{ST_IDLE};
static std::string g_root;                  // where the game files go (the data root's extracted/)
static std::string g_step, g_fail_head, g_fail_hint;
static std::atomic<float> g_frac{0};
static int g_phase, g_fail_phase;           // game data, game code, graphics: the one being done, the one that failed
static bool g_data_done;
static uint64_t g_t0;                       // when the work started (time left)
static bool g_code_only;                    // the files are there: only the game code (a new version of the app)
static bool g_prepared_here;                // a shader preparation finished in this process (restart_after_prep)
static volatile int g_cancel;
static std::string g_job_game, g_job_dlc;  // the choices the work runs with (the DLC: "" without)
static float g_files_end;                  // where the bar is when the game's own files are done (the DLC's come after)
static bool g_cli;                          // RecompLauncher's setup step (setup_prepare_cli): no shader pass

static void set_step(const char *s) {
    pthread_mutex_lock(&g_lock);
    g_step = s;
    pthread_mutex_unlock(&g_lock);
    LOG("[setup] %s\n", s);
}

static void fail(const char *head, const std::string &hint) {
    pthread_mutex_lock(&g_lock);
    g_fail_phase = g_phase;
    g_fail_head = head;
    g_fail_hint = hint;
    pthread_mutex_unlock(&g_lock);
    LOG("[setup] failed: %s - %s\n", head, hint.c_str());
    g_state = ST_FAILED;
}

// the bar's phases: game files, game code, shaders - their ends by the time each takes (2026-12-10, a 20-thread laptop: 7 s,
// 103 s, 295 s), so the time left shown is about right; the packaged compiler takes longer: 600 s of 937 there (2026-12-26)
static const float kBarData = 0.03f, kBarCode = 0.64f;
static void data_progress(uint64_t done, uint64_t total) {
    if (total) g_frac = g_files_end * (float)((double)done / (double)total);
}
static void dlc_progress(uint64_t done, uint64_t total) {
    if (total) g_frac = g_files_end + (kBarData - g_files_end) * (float)((double)done / (double)total);
}
static void code_progress(double f, const char *step) {
    g_frac = (g_code_only ? 0 : kBarData) + (g_code_only ? 1.0f : kBarCode - kBarData) * (float)f;
    static const char *last;
    if (step != last) last = step, set_step(step);
}
static void shader_progress(int phase, int done, int total) {
    float f = total ? (float)done / (float)total : 0;
    // (0 translating, 1 compiling: nearly all of it, 2 the recorded pipelines: seconds without a release's seed)
    static const float ends[] = {kBarCode, kBarCode + 0.01f, 0.99f, 1};
    int p = phase < 0 ? 0 : phase > 2 ? 2 : phase;
    g_frac = fmaxf(g_frac.load(), ends[p] + (ends[p + 1] - ends[p]) * f);  // (never back)
    char s[96];
    snprintf(s, sizeof s, phase == 2 ? "Compiling pipelines  %d / %d" : "Compiling shaders  %d / %d", done, total);
    pthread_mutex_lock(&g_lock);
    g_step = s;
    pthread_mutex_unlock(&g_lock);
}

static bool copy_file_to(const std::string &src, const std::string &dst) {
    FILE *in = fopen(src.c_str(), "rb");
    if (!in) return false;
    FILE *out = fopen(dst.c_str(), "wb");
    if (!out) { fclose(in); return false; }
    std::vector<char> buf(1 << 20);
    size_t n;
    bool ok = true;
    while (ok && (n = fread(buf.data(), 1, buf.size(), in)) > 0) ok = fwrite(buf.data(), 1, n, out) == n;
    fclose(in);
    return fclose(out) == 0 && ok;
}

// Is this folder the player's game (exefs + romfs, the update applied)? Its messages say what was found and what is
// needed, never how to get it (the owner's decision, as the README's).
// A folder whose extracted/ this program filled (its game code beside the files: a player's own copy hasn't): the folder
// itself, that extracted/, or a folder that holds it. "": none
static std::string installed_at(const std::string &dir) {
    auto is = [](const std::string &d) {
        std::string r = d + "/extracted";
        return file_exists(r + "/" GAMELIB_NAME ".id") && loader_peek_game((r + "/exefs/main").c_str()) != GAME_OTHER && data_there(r);
    };
    std::string d = dir;
    while (d.size() > 1 && (d.back() == '/' || d.back() == '\\')) d.pop_back();
    if (is(d)) return d;
    size_t cut = d.find_last_of("/\\");
    if (cut != std::string::npos && cut && d.substr(cut + 1) == "extracted" && is(d.substr(0, cut))) return d.substr(0, cut);
    std::string found;
    if (DIR *o = opendir(d.c_str())) {
        while (struct dirent *e = readdir(o))
            if (e->d_name[0] != '.' && is(d + "/" + e->d_name)) { found = d + "/" + e->d_name; break; }
        closedir(o);
    }
    return found;
}
// The same for a .nup file: its first package with the version needed (the game itself, or an update, which holds all of it too).
static GameCheck check_nup(const std::string &src) {
    GameCheck c;
    auto no = [&](const std::string &head, const char *hint) { c.head = head, c.hint = hint; return c; };
    char why[256] = "";
    Nup *n = nup_open(src.c_str(), why, sizeof why);
    if (!n) {
        LOG("[setup] .nup: %s\n", why);
        return no("That .nup file can't be read", "It is damaged or incomplete. Choose another one, or the folder that has exefs and romfs inside.");
    }
    bool sdk = false, romfs = false, main = false;
    for (int i = 0; i < nup_packages(n) && c.nup < 0; i++) {
        uint8_t h[0x60];
        const char *v = NULL;
        if (!nup_main_header(n, i, h, sizeof h)) continue;
        main = true;
        bool ours = loader_peek_header(h, &v) != GAME_OTHER;
        LOG("[setup] .nup package %d: version %s\n", i, v ? v : "unknown");
        if (v && strcmp(v, "unknown")) c.version = v;
        if (!ours) continue;
        const RomfsEntry *e;
        double bytes = 0;
        int files = nup_romfs(n, i, &e);
        sdk = nup_has_exefs(n, i, "sdk") && nup_has_exefs(n, i, "main.npdm"), romfs = false;
        for (int k = 0; k < files; k++) bytes += (double)e[k].size, romfs |= !strncmp(e[k].path, APP_ROMFS_DIR "/", sizeof APP_ROMFS_DIR);
        if (sdk && romfs) c.nup = i, c.need_gb = bytes / 1e9 + 6;
        else break;  // (the right version, not all of it: said below)
    }
    nup_close(n);
    if (c.nup >= 0) { c.ok = true; return c; }
    if (sdk || romfs) return no("This copy is incomplete", "The .nup file doesn't have the complete game. Choose another one.");
    if (c.version.empty()) return no(main ? "This isn't " APP_GAME : "This copy is incomplete", "Choose a .nup file with your own copy of the game.");
    char h[96];
    snprintf(h, sizeof h, tr("This copy is version %s"), c.version.c_str());
    return no(h, APP_NAME " needs version 1.0.0 of the game.");
}
static GameCheck check_game(const std::string &src) {
    GameCheck c;
    auto no = [&](const std::string &head, const char *hint) { c.head = head, c.hint = hint; return c; };
    if (nup_is(src.c_str())) return check_nup(src);
    if (!is_dir(src)) return no("That file can't be used", "Choose a .nup file, or the folder that has exefs and romfs inside. NSP and XCI files can't be used.");
    if (std::string in = installed_at(src); !in.empty() && !rt_launcher_data() && norm(in) != norm(rt_data_root())) {
        LOG("[setup] the game is already set up in %s\n", in.c_str());
        c.installed = in, c.ok = true;
        if (const char *v = loader_peek_any_version((in + "/extracted/exefs/main").c_str())) c.version = strcmp(v, "unknown") ? v : "";
        return c;
    }
    std::string package;
    g_scan_errno = 0;
    find_game(src, 0, c.exefs, c.romfs, package);
    LOG("[setup] exefs: %s, romfs: %s\n", c.exefs.empty() ? "(none)" : c.exefs.c_str(), c.romfs.empty() ? "(none)" : c.romfs.c_str());
    if (c.exefs.empty() || c.romfs.empty()) {
        if (!package.empty()) return no("That folder has an NSP or XCI file", "Those can't be used. Choose a folder that has exefs and romfs inside.");
        if (g_scan_errno == EPERM || g_scan_errno == EACCES) return no("That folder can't be read", "Choose a folder you have access to.");
        if (!c.exefs.empty()) return no("The romfs folder is missing", "Choose a folder that has both exefs and romfs inside.");
        if (!c.romfs.empty()) return no("The exefs folder is missing", "Choose a folder that has both exefs and romfs inside.");
        return no("The game isn't in that folder", "Choose the folder that has exefs and romfs inside.");
    }
    std::string mine = norm(std::string(rt_data_root()) + "/" + g_root);
    if (!norm(c.exefs).compare(0, mine.size(), mine) || !norm(c.romfs).compare(0, mine.size(), mine))
        return no("That is " APP_NAME "'s own folder", "Choose the folder with your own copy of the game.");
    if (const char *v = loader_peek_any_version((c.exefs + "/main").c_str())) c.version = !strcmp(v, "1.4") ? "1.4.0" : !strcmp(v, "unknown") ? "" : v;
    if (loader_peek_game((c.exefs + "/main").c_str()) == GAME_OTHER) {
        if (c.version.empty()) return no("This isn't " APP_GAME, "Choose the folder with your own copy of the game.");
        char h[96];
        snprintf(h, sizeof h, tr("This copy is version %s"), c.version.c_str());
        return no(h, APP_NAME " needs version 1.0.0 of the game.");
    }
    if (!file_exists(c.exefs + "/sdk")) return no("This copy is incomplete", "The sdk file is missing from exefs. Choose a folder with the complete game.");
    // (Which game and version it is was checked on main above.)
    c.need_gb = (double)romfs_dir_bytes(c.romfs.c_str()) / 1e9 + 6;
    c.ok = true;
    return c;
}

// The game files from the player's folder.
static bool files_from_folder(const std::string &root, const std::string &src) {
    set_step("Looking for the game files...");
    GameCheck c = check_game(src);
    if (!c.ok) { fail(c.head.c_str(), c.hint); return false; }
    const std::string &exefs = c.exefs, &romfs = c.romfs;
    if (!g_job_dlc.empty()) c.need_gb += (double)romfs_dir_bytes(g_job_dlc.c_str()) / 1e9;
    g_files_end = g_job_dlc.empty() ? kBarData : kBarData * 0.85f;
    double have = free_gb(rt_data_root());
    if (have >= 0 && have < c.need_gb) {
        char h[300];
        snprintf(h, sizeof h, "Installing needs about %.0f GB free on this drive. Free some space or choose another "
                              "install folder.", ceil(c.need_gb));
        fail("Not enough free space", h);
        return false;
    }
    rt_remove_game_files(root.c_str());
    mkdir(root.c_str(), 0755);
    if (c.nup >= 0) {  // (straight from the file: nothing unpacked beside it)
        char why[256] = "";
        Nup *n = nup_open(src.c_str(), why, sizeof why);
        const RomfsEntry *e = NULL;
        int files = n ? nup_romfs(n, c.nup, &e) : 0;
        set_step("Copying the game code...");
        bool ok = files && nup_extract_exefs(n, c.nup, (root + "/exefs").c_str(), why, sizeof why);
        if (ok) {
            mkdir((root + "/romfs").c_str(), 0755);
            set_step("Writing the game data...");
            ok = romfs_build_from(e, files, nup_romfs_read, n, (root + "/romfs.bin").c_str(), data_progress, why, sizeof why);
        }
        nup_close(n);
        if (!ok) { rt_remove_game_files(root.c_str()); fail("Setup didn't finish", std::string("Reading the .nup file failed: ") + why); return false; }
        g_frac = kBarData;
        return true;
    }
    set_step("Copying the game code...");
    if (!romfs_copy_tree(exefs.c_str(), (root + "/exefs").c_str(), NULL)) { fail("Setup didn't finish", "Copying the game code failed."); return false; }
    mkdir((root + "/romfs").c_str(), 0755);
    if (is_dir(romfs + "/MovieData") && !romfs_copy_tree((romfs + "/MovieData").c_str(), (root + "/romfs/MovieData").c_str(), NULL)) {
        fail("Setup didn't finish", "Copying the videos failed.");
        return false;
    }
    set_step("Writing the game data...");
    char why[256] = "";
    if (!romfs_build(romfs.c_str(), (root + "/romfs.bin").c_str(), data_progress, why, sizeof why)) {
        fail("Setup didn't finish", std::string("Writing the game data failed: ") + why);
        return false;
    }
    if (!g_job_dlc.empty()) {
        set_step("Copying the DLC...");
        if (!dlc_install(g_job_dlc.c_str(), dlc_progress, why, sizeof why)) {
            fail("The DLC couldn't be copied", "Make sure there's about 2 GB free and try again.");
            return false;
        }
    }
    g_frac = kBarData;
    return true;
}

static void *work(void *) {
    std::string root = g_root;
    g_frac = 0;
    g_t0 = plat_now_ns();
    g_cancel = 0;
    g_data_done = g_code_only, g_phase = 1;
    if (!gamebuild_available()) {
        fail("The game code builder is missing", "Download " APP_NAME " again and keep everything in its folder "
                                                 "together (the zig and recompgen folders).");
        return NULL;
    }
    if (!g_code_only) {
        g_phase = 0;
        if (!files_from_folder(root, g_job_game)) return NULL;
        g_data_done = true, g_phase = 1;
    }
    set_step("Recompiling the game code...");
    // (one thread left free, #186: with every one compiling, the PC froze until it was done; the shader preparation
    // keeps one free too - nvn/vulkan/exec.c vk_prepare_main)
    int cores = SDL_GetNumLogicalCPUCores() > 2 ? SDL_GetNumLogicalCPUCores() - 1 : 1, ram_gb = SDL_GetSystemRAM() / 1024;
    GameBuildOpts o = {code_progress, cores < ram_gb - 2 ? cores : ram_gb - 2 > 1 ? ram_gb - 2 : 1};
    char why[512] = "";
    if (!gamebuild_run(root.c_str(), &o, why, sizeof why)) {
        LOG("[setup] game code: %s\n", why);
        if (strstr(why, "(the zig folder) doesn't run"))  // (#121: a damaged zig.exe - gamebuild.c asks it first)
            fail("The game code builder can't run", "Its compiler (zig\\zig.exe) is probably damaged. Download the "
                 "release again, extract all of it, and check that your antivirus didn't change the zig folder.");
        else
            fail("The game code couldn't be converted", "Make sure there's about 2 GB free and try again.");
        return NULL;
    }
    if (!setup_ready(root.c_str())) { fail("Game files incomplete", "Choose your game again."); return NULL; }
#ifndef __APPLE__
    if (!g_code_only && !g_cli) {  // (the launcher's step has no window or GPU: the game prepares them at its first start)
        // (a release's pipeline seed, if it has one, is unpacked by vk_prepare_install: nvn/vulkan/device.c prep_seed)
        set_step("Compiling shaders...");
        g_frac = kBarCode;
        int code = vk_prepare_install(shader_progress, &g_cancel);
        if (code == -1) return NULL;  // (the window was closed)
        g_prepared_here = code == 0;
        // not fatal: the game prepares what's missing at its next start
        if (code != 0) LOG("[setup] shader preparation ended with %d; the game finishes it at its start\n", code);
    }
#endif
    LOG("[setup] done in %.0fs\n", (double)(plat_now_ns() - g_t0) / 1e9);
    g_frac = 1;
    g_state = ST_DONE;
    return NULL;
}

// ------------------------------------------------------------------ RecompLauncher's setup step
// main.c --prepare [--game <folder or .nup>]: what the installer does - the game files from the player's own copy, then
// the game code - without a window, as RecompLauncher's recomplauncher.json `prepare` runs it. Progress goes to stdout as
// "progress <0..1> <step>" lines, failures as their message and a non-zero exit. Without --game (the launcher rebuilding
// from what it kept: an update, or a game set up before the launcher ran this step) the files already here are used
// and only the game code is built, if it isn't current. The shaders are left to the game's first start (its own page).
// Done: a file in the launcher's data folder (recomplauncher.json prepare.done), wherever the game's data is.
static void cli_progress_print(float f, const std::string &step) {
    if (step.empty()) return;  // (the work has only just started: nothing to say yet)
    if (!g_code_only && f < 1) f /= kBarCode;  // (the installer's bar: files and code up to there, then shaders - not here)
    char line[600];
    snprintf(line, sizeof line, "progress %.2f %s", f < 0 ? 0 : f > 1 ? 1 : f, step.c_str());
    plat_parent_line(line);  // (the launcher's stdout, also when the log took ours)
}
static void *cli_progress_thread(void *) {  // (while the work runs: a line when the step or the bar moves)
    std::string last_step;
    float last = -1;
    while (g_state.load() == ST_BUSY) {
        pthread_mutex_lock(&g_lock);
        std::string step = g_step;
        pthread_mutex_unlock(&g_lock);
        float f = g_frac.load();
        if (step != last_step || f - last >= 0.01f) cli_progress_print(f, step), last_step = step, last = f;
        SDL_Delay(250);
    }
    return NULL;
}
extern "C" int setup_prepare_cli(const char *game) {
    g_cli = true;
    g_root = "extracted";  // (in the data root: rt_paths_init made it the working directory)
    bool files_here = loader_peek_game("extracted/exefs/main") != GAME_OTHER && data_there("extracted");
    std::string done = rt_launcher_data() ? std::string(rt_launcher_data()) + "/setup-done.txt" : "";
    if (!done.empty()) remove(done.c_str());  // (written again at the end: a setup cut short never looks finished)
    LOG("[setup] RecompLauncher setup step: game %s, data %s, game files %s\n", game && *game ? game : "(none)",
        rt_data_root(), files_here ? "here" : "not here");
    if (!game || !*game) {
        if (!files_here) {
            plat_parent_line("No game files yet: choose your game (a .nup file, or the folder with exefs and romfs).");
            return 2;
        }
        g_code_only = true;
    } else {
        g_code_only = false;
        g_job_game = game;
        cli_progress_print(0, "Looking for the game files...");
        if (GameCheck c = check_game(game); !c.ok) {  // (the launcher goes back to choosing it, with this reason)
            plat_parent_line(("wrong-input game " + c.head + ". " + c.hint).c_str());
            return 1;
        }
    }
    if (g_code_only && setup_ready("extracted")) {
        cli_progress_print(1, "Already built");  // (the launcher's own words for nothing to do)
    } else {
        g_state = ST_BUSY;
        pthread_t th;
        pthread_create(&th, NULL, cli_progress_thread, NULL);
        work(NULL);
        if (g_state.load() == ST_BUSY) g_state = ST_FAILED;  // (work returned without saying)
        pthread_join(th, NULL);
        if (g_state.load() != ST_DONE) {
            pthread_mutex_lock(&g_lock);
            std::string head = g_fail_head, hint = g_fail_hint;
            pthread_mutex_unlock(&g_lock);
            plat_parent_line(((head.empty() ? std::string("Setup didn't finish") : head) + ": " + hint).c_str());
            return 1;
        }
        cli_progress_print(1, "Ready to play");
    }
    if (!done.empty()) {
        FILE *f = fopen(done.c_str(), "w");
        if (f) fprintf(f, "%s\n", rt_data_root()), fclose(f);
    }
    return 0;
}

// A shader preparation finished in this process (the setup's last step or the start page's): the game starts in a new
// one, without the start page. The driver reads its own shader cache when the GPU is opened - here before the
// preparation filled it - so ~24,800 programs found only there (exec.c pc_worker) were compiled again while playing:
// ~1,800-2,000 libraries in the owner's new-user tests (2026-11-19), against 5 over 3 ms from a new process.
// Windows: the new process is waited for (plat_exec), so a launcher waiting on this one still works.
// RECOMP_PREP_NO_RESTART=1: played on here, the prepared pipeline cache file taken in.
#ifndef __APPLE__
extern "C" void vk_prepare_take_cache(void);
#endif
static void restart_after_prep(void) {
#ifndef __APPLE__
    if (!g_prepared_here) return;
    g_prepared_here = false;
    if (!getenv("RECOMP_PREP_NO_RESTART")) {
        LOG("[setup] shaders prepared: the game starts again in a new process, straight into the game\n");
        if (SDL_Window *w = ui_window()) SDL_HideWindow(w);
#ifdef _WIN32
        _putenv_s("RECOMP_NO_CONFIG", "1");
        _putenv_s("RECOMP_PREP_PAGE_TEST", "");  // (a test's switch: the page again)
#else
        setenv("RECOMP_NO_CONFIG", "1", 1);
        unsetenv("RECOMP_PREP_PAGE_TEST");
#endif
        plat_exec(NULL);
        LOG("[setup] the new process didn't start: playing on in this one\n");
        if (SDL_Window *w = ui_window()) SDL_ShowWindow(w);
    }
    vk_prepare_take_cache();
#endif
}

static void start_work(void) {
    g_state = ST_BUSY;
    pthread_t th;
    if (pthread_create(&th, NULL, work, NULL) == 0) pthread_detach(th);
    else fail("Setup didn't start", "Try again.");
}

// ------------------------------------------------------------------ the page (render thread, menu.mm)
enum { DLG_NONE, DLG_GAME_FOLDER, DLG_GAME_FILE, DLG_DLC_FOLDER, DLG_DEST };
static std::atomic<int> g_want_dialog{DLG_NONE};  // (dialogs open on the main thread)
static std::atomic<bool> g_want_install{false}, g_want_play{false}, g_want_retry{false}, g_want_folder{false}, g_want_adopt{false};

// a path that fits in w: its end, with "..." in front (Windows: its own separators)
static std::string fit(std::string s, float w) {
#ifdef _WIN32
    std::replace(s.begin(), s.end(), '/', '\\');
#endif
    if (ImGui::CalcTextSize(s.c_str()).x <= w) return s;
    for (size_t cut = 1; cut < s.size(); cut++) {
        std::string t = "..." + s.substr(cut);
        if (ImGui::CalcTextSize(t.c_str()).x <= w) return t;
    }
    return "...";
}

// ------------------------------------------------------------------ the configuration page (before the game boots)
// Until 2026-12-09 every start showed a page first (Play, Settings, Exit). The owner removed it: the menu in play has
// every setting, so a start goes straight into the game. What is left here shows only when there is something to ask or
// say: the shaders need compiling, or the last session crashed. --configure (the configuration program) uses it too.
static std::atomic<bool> g_config{false};
static std::atomic<int> g_config_result{0};  // 1: the game, 2: exit
bool setup_config_shown(void) { return g_config.load(); }
void menu_tabs_draw(float scale, ImFont *font, ImFont *font_big, bool, void (*prelaunch)(float));


// ---- the start pages in the in-game menu's look (theme.h g_ov): the name and the version in a header over a hairline,
// the content as the menu's own two panes (option_rows.h: rows on the left, the description of the one the cursor is on
// on the right), the key hints at the bottom. The install page (below) and the shader preparation use them.
void menu_hint_bar(float scale, int mode);
float menu_hint_bar_height(float scale);
// ---- the frame of the installer's pages and the crash notice (owner 2026-12-10): the header and the key hints at the full
// width, each with a hairline; the steps and the content in a narrower column in the middle. The page is always 489 units
// high (menu.mm: the scale follows the height), so these places hold at any size; only the width changes.
static const float kFrameFoot = 441;
// mode: menu_hint_bar's; note: this line instead of the keys; name: the program's name and version at the left, no hairline
static void pg_footer(float scale, float padx, int mode, const char *note = NULL, bool name = false) {
    float u = ov_unit(), sw = ImGui::GetIO().DisplaySize.x, y = kFrameFoot * u;
    ImDrawList *dl = ImGui::GetWindowDrawList();
    if (name) dl->AddText(ImGui::GetFont(), 11 * u, ImVec2(padx, y + 17 * u), kDimCol, APP_NAME " - v" APP_VERSION);
    else dl->AddRectFilled(ImVec2(padx, y), ImVec2(sw - padx, y + ov_line(u)), ov_col(255, 255, 255, 0.18f));
    if (note) {
        ImFont *f = ImGui::GetFont();
        float fs = 13 * u;
        dl->AddText(f, fs, ImVec2((sw - f->CalcTextSizeA(fs, FLT_MAX, 0, note).x) * 0.5f, y + 15 * u), ov_col(154, 156, 161), note);
        return;
    }
    ImGui::SetCursorScreenPos(ImVec2(padx, y + 2 * u));
    ImGui::BeginGroup();
    ImGui::PushItemWidth(sw - 2 * padx);
    menu_hint_bar(scale, mode);
    ImGui::PopItemWidth();
    ImGui::EndGroup();
}

// ---- the installer's parts (owner 2026-12-24, from build/maqueta-setup: one thing at a time, the steps on top as the HDR
// calibration's; one border on each thing: the accent where the cursor is, grey elsewhere, red for what went wrong).
int g_pg_focus = 4;  // (pages.h)
// The steps, as the HDR calibration's (menu.mm hdr_cal_draw): equal columns with hairlines between, capitals, the shown one over
// a glow of the accent - red, with a "!", when something went wrong in it
static void pg_steps(float padx, int now, bool err) {
    static const char *const names[] = {"Your game", "Confirm", "Install", "Play"};
    ImDrawList *dl = ImGui::GetWindowDrawList();
    ImFont *f = ImGui::GetFont();
    const int N = IM_ARRAYSIZE(names);
    float u = ov_unit(), W = ImGui::GetIO().DisplaySize.x - 2 * padx, y0 = 15 * u, h = 32 * u, by = y0 + h, cw = W / N, r = 7.5f * u, gap = 6 * u;
    for (int k = 0; k < N; k++) {
        bool cur = k == now, bad = cur && err, past = k < now;
        float a = padx + k * cw, b = a + cw, cy = y0 + h * 0.5f;
        if (cur) {
            ImU32 lo = bad ? ov_col(255, 120, 100, 0.28f) : ov_col(OV_ACCENT, 0.28f), hi = bad ? ov_col(255, 120, 100, 0) : ov_col(OV_ACCENT, 0);
            dl->AddRectFilledMultiColor(ImVec2(a, y0), ImVec2(b, by), hi, hi, lo, lo);
            dl->AddRectFilled(ImVec2(a, by - 2 * u), ImVec2(b, by), bad ? kBadCol : kAccCol);
        }
        if (k) dl->AddRectFilled(ImVec2(a, y0 + 9 * u), ImVec2(a + ov_line(u), by - 9 * u), ov_col(255, 255, 255, 0.22f));
        char up[64];
        snprintf(up, sizeof up, "%s", tr(names[k]));
        tr_upper(up);
        float fs = 12.5f * u, tw = ov_text_w(f, fs, up, 0.06f), room = cw - 16 * u - 2 * r - gap;
        if (tw > room) fs *= room / tw, tw = room;
        float x = a + (cw - 2 * r - gap - tw) * 0.5f;
        ImU32 col = bad ? kBadCol : cur ? kWhiteCol : past ? ov_col(201, 203, 208) : kDimCol;
        ImVec2 cc(x + r, cy);
        if (past) dl->AddCircleFilled(cc, r, col, 32), pg_icon(dl, IC_CHECK, cc, 10 * u, kInkCol);
        else if (bad) dl->AddCircleFilled(cc, r, col, 32), pg_center(dl, cc.x, cy - 5.5f * u, 11 * u, kInkCol, "!");
        else {
            char n[4];
            snprintf(n, sizeof n, "%d", k + 1);
            dl->AddCircle(cc, r, cur ? kAccCol : col, 32, 1.2f * u);
            pg_center(dl, cc.x, cy - 5 * u, 10 * u, cur ? kAccCol : col, n);
        }
        ov_text(dl, f, fs, ImVec2(x + 2 * r + gap, cy - fs * 0.5f), col, up, 0.06f);
    }
    dl->AddRectFilled(ImVec2(padx, by), ImVec2(padx + W, by + ov_line(u)), ov_col(255, 255, 255, 0.18f));
}
// The page's title and what to do, under the steps; returns where the rest begins (the same place for one or two lines)
static float pg_title(const char *title, const char *lead, bool bad = false, float y0 = 72) {
    ImDrawList *dl = ImGui::GetWindowDrawList();
    float u = ov_unit(), sw = ImGui::GetIO().DisplaySize.x, w = fminf(sw - 60 * u, 470 * u), fs = 20 * u, y = y0 * u;
    float tw = ov_text_w(ImGui::GetFont(), fs, title, 0);
    if (tw > sw - 60 * u) fs *= (sw - 60 * u) / tw, tw = sw - 60 * u;
    ov_text(dl, ImGui::GetFont(), fs, ImVec2((sw - tw) * 0.5f, y), kWhiteCol, title, 0, true);
    y += 27 * u;
    y += pg_wrap(dl, ImVec2((sw - w) * 0.5f, y), w, 13 * u, bad ? kBadCol : kBodyCol, lead, true);
    return fmaxf(y + 14 * u, (y0 + 80) * u);
}
// A row: a name and a line under it; at the right a button (action), or a word (value). A hairline below
static const float kRowH = 50;
static bool pg_row(const char *id, ImVec2 at, float w, const char *title, const char *line, const char *action, bool main = false,
                   const char *value = NULL, ImU32 vcol = 0) {
    ImDrawList *dl = ImGui::GetWindowDrawList();
    ImFont *f = ImGui::GetFont();
    float u = ov_unit(), h = kRowH * u, pad = 10 * u, fs = 12.5f * u, right = 0;
    bool r = false;
    if (action) {
        float bw = pg_w(fs, action) + 22 * u, bh = 27 * u;
        ImVec2 a(at.x + w - pad - bw, at.y + (h - bh) * 0.5f);
        bool lit;
        r = pg_item(id, a, ImVec2(bw, bh), true, main, &lit);
        pg_box(dl, a, ImVec2(a.x + bw, a.y + bh), lit);
        dl->AddText(f, fs, ImVec2(a.x + 11 * u, a.y + (bh - fs) * 0.5f), lit ? kWhiteCol : kAccCol, action);
        right = bw;
    } else if (value) {
        right = ov_text_w(f, 13 * u, value, 0);
        ov_text(dl, f, 13 * u, ImVec2(at.x + w - pad - right, at.y + (h - 13 * u) * 0.5f), vcol, value, 0, true);
    }
    dl->PushClipRect(at, ImVec2(at.x + w - pad - right - 12 * u, at.y + h), true);
    dl->AddText(f, 14 * u, ImVec2(at.x + pad, at.y + h * 0.5f - 16 * u), ov_col(243, 244, 246), title);
    dl->AddText(f, 11.5f * u, ImVec2(at.x + pad, at.y + h * 0.5f + 3 * u), ov_col(177, 180, 186), line);
    dl->PopClipRect();
    dl->AddRectFilled(ImVec2(at.x, at.y + h - ov_line(u)), ImVec2(at.x + w, at.y + h), ov_col(255, 255, 255, 0.13f));
    return r;
}
// The pages without steps (owner 2026-12-25, build/maqueta-ventanas): the shaders, the crashes, the errors. Their column
static void pg_middle_column(float *x, float *w) {
    float u = ov_unit(), sw = ImGui::GetIO().DisplaySize.x;
    *w = fminf(sw - 2 * 26 * u, 544 * u), *x = (sw - *w) * 0.5f;
}
static float pg_bw(const char *label);
// One thing said or asked, in the middle of the page: a sign (IC_ERROR, or -1: none), a title, what happened (or NULL), what to do,
// the report's row (its path, or NULL), one or two buttons (the cursor on the last). 0, 1 the left button (or the only
// one), 2 the right one. Texts in English, as tr() takes them.
static int page_say(int icon, const char *title, const char *why, const char *lead, const char *report, const char *left, const char *right) {
    float u = ov_unit(), x, w, fs = 20 * u;
    pg_middle_column(&x, &w);
    ImDrawList *dl = ImGui::GetWindowDrawList();
    float cx = x + w * 0.5f, lw = fminf(w, 480 * u);
    const char *t = tr(title);
    float tw = pg_w(fs, t);
    if (tw > w) fs *= w / tw, tw = w;
    float whyh = why ? pg_wrap(NULL, ImVec2(0, 0), w, 15 * u, 0, tr(why)) + 3 * u : 0, lh = pg_wrap(NULL, ImVec2(0, 0), lw, 13 * u, 0, tr(lead));
    float h = (icon >= 0 ? 66 * u : 0) + 28 * u + whyh + lh + (report ? (14 + kRowH) * u : 0) + 24 * u + 36 * u;
    float y = fmaxf(20 * u, (kFrameFoot * u - h) * 0.5f);
    if (icon >= 0) pg_icon(dl, icon, ImVec2(cx, y + 25 * u), 50 * u, kWhiteCol), y += 66 * u;
    ov_text(dl, ImGui::GetFont(), fs, ImVec2(cx - tw * 0.5f, y), kWhiteCol, t, 0, true);
    y += 28 * u;
    if (why) pg_wrap(dl, ImVec2(x, y), w, 15 * u, kWhiteCol, tr(why), true), y += whyh;
    y += pg_wrap(dl, ImVec2(cx - lw * 0.5f, y), lw, 13 * u, kBodyCol, tr(lead), true);
    if (report) {
        static bool failed;
        const char *a = strrchr(report, '/'), *b = strrchr(report, '\\');
        const char *name = a > b ? a + 1 : b ? b + 1 : report;
        y += 14 * u;
        if (pg_row("report", ImVec2(x, y), w, tr("Error report"), failed ? tr("Couldn't open the folder") : name, tr("Open folder")))
            failed = !diagnostics_show_report(report);
        y += kRowH * u;
    }
    y += 24 * u;
    float gap = 11 * u, bw = pg_bw(left);
    if (right) bw = fminf(fmaxf(bw, pg_bw(right)), (w - gap) * 0.5f);
    float bx = cx - (right ? 2 * bw + gap : bw) * 0.5f;
    int r = pg_button(left, ImVec2(bx, y), bw, true, !right) ? 1 : 0;
    if (right && pg_button(right, ImVec2(bx + bw + gap, y), bw, true)) r = 2;
    return r;
}
// A long work: the title, the time left, the big percentage and its bar; returns where the rest goes
ImFont *menu_font_digits(void);  // (menu.mm)
// Whether the work goes on: the compilers' (or the shader preparation's) CPU time, asked each second by a thread of its own
// that ends once nobody draws a bar. The bar moves only while it does, so a bar that stands still means a stopped work.
static std::atomic<uint64_t> g_seen_work{0}, g_seen_bar{0};
static std::atomic<bool> g_watching{false};
static void *watch_work(void *) {
    uint64_t last = plat_children_cpu_ns();
    while (plat_now_ns() - g_seen_bar.load() < 5000000000ull) {
        SDL_Delay(1000);
        uint64_t cpu = plat_children_cpu_ns();  // (less: one of them ended)
        if (cpu == UINT64_MAX || cpu < last || cpu - last > 20000000ull) g_seen_work = plat_now_ns();
        last = cpu;
    }
    g_watching = false;
    return NULL;
}
extern "C" int work_idle_seconds(float f) {
    static float shown = -1;
    uint64_t now = plat_now_ns();
    if (now - g_seen_bar.load() > 5000000000ull || f != shown) shown = f, g_seen_work = now;
    g_seen_bar = now;
    if (!g_watching.exchange(true)) {
        pthread_t t;
        if (pthread_create(&t, NULL, watch_work, NULL)) g_watching = false;
        else pthread_detach(t);
    }
    uint64_t seen = g_seen_work.load();
    return now > seen ? (int)((now - seen) / 1000000000ull) : 0;
}
// A light that runs along the bar while the work goes on
static void pg_bar_light(ImDrawList *dl, float x, float y, float w, float h, float f) {
    float t = fmodf((float)(SDL_GetTicks() % 1800000) / 1000, 1.8f) / 1.8f, bw = w * 0.16f, at = x - bw + (w + 2 * bw) * t;
    const ImU32 on = ov_col(255, 255, 255, 0.75f), off = ov_col(255, 255, 255, 0), dim = ov_col(255, 255, 255, 0.28f);
    for (int part = 0; part < 2; part++) {  // (strong on what is done, faint on the rest)
        float a = part ? x + w * f : x, b = part ? x + w : x + w * f;
        if (b <= a) continue;
        ImU32 c = part ? dim : on;
        dl->PushClipRect(ImVec2(a, y), ImVec2(b, y + h), true);
        dl->AddRectFilledMultiColor(ImVec2(at - bw * 0.5f, y), ImVec2(at, y + h), off, c, c, off);
        dl->AddRectFilledMultiColor(ImVec2(at, y), ImVec2(at + bw * 0.5f, y + h), c, off, off, c);
        dl->PopClipRect();
    }
}
static float pg_progress(float x, float w, float y0, const char *title, const char *line, float f) {
    float u = ov_unit(), cx = x + w * 0.5f, fs = 58 * u, y = (y0 + 54) * u;
    ImDrawList *dl = ImGui::GetWindowDrawList();
    char pct[16];
    snprintf(pct, sizeof pct, "%.0f%%", floorf(f * 100));
    int idle = work_idle_seconds(f);
    char still[200];
    if (idle >= 30) snprintf(still, sizeof still, tr_fmt("No activity for %d s. Your PC may be out of memory: close other programs."), idle), line = still;
    pg_title(title, line, false, y0);
    ImFont *big = menu_font_digits();
    dl->AddText(big, fs, ImVec2(cx - big->CalcTextSizeA(fs, FLT_MAX, 0, pct).x * 0.5f, y), kAccCol, pct);
    y += fs + 14 * u;
    dl->AddRectFilled(ImVec2(x, y), ImVec2(x + w, y + 4.5f * u), ov_col(255, 255, 255, 0.18f));
    dl->AddRectFilled(ImVec2(x, y), ImVec2(x + w * f, y + 4.5f * u), kAccCol);
    if (idle < 10) pg_bar_light(dl, x, y, w, 4.5f * u, f);
    return y + (4.5f + 14) * u;
}
static const char kPhaseCode[] = "Game code";  // (its row says how many files too)
// ... its phases, one row each: done, how far, or waiting. end: where each ends in the whole
static float pg_phases(float x, float w, float y, float f, const char *const *names, const char *const *what, const float *end, int n) {
    float u = ov_unit();
    for (int i = 0; i < n; i++, y += kRowH * u) {
        float from = i ? end[i - 1] : 0;
        int st = f >= end[i] ? 2 : f >= from ? 1 : 0;
        char t[64];
        int done = 0, total = 0;
        if (st == 1 && names[i] == kPhaseCode) gamebuild_files(&done, &total);
        if (total) snprintf(t, sizeof t, "%d / %d   %.0f%%", done, total, floorf((f - from) / (end[i] - from) * 100));
        else snprintf(t, sizeof t, "%.0f%%", floorf((f - from) / (end[i] - from) * 100));
        pg_row(names[i], ImVec2(x, y), w, tr(names[i]), tr(what[i]), NULL, false, st == 2 ? tr("Done") : st ? t : tr("Waiting"), st ? kAccCol : kDimCol);
    }
    return y;
}
static float pg_bw(const char *label) { return fmaxf(208 * ov_unit(), pg_w(14 * ov_unit(), tr(label)) + 40 * ov_unit()); }  // (a button's width)
// A dashed frame (the place to drop a folder)
static void pg_dashed(ImDrawList *dl, ImVec2 a, ImVec2 b, ImU32 col, float th, float dash) {
    for (float x = a.x; x < b.x; x += 2 * dash) {
        float e = fminf(x + dash, b.x);
        dl->AddRectFilled(ImVec2(x, a.y), ImVec2(e, a.y + th), col), dl->AddRectFilled(ImVec2(x, b.y - th), ImVec2(e, b.y), col);
    }
    for (float y = a.y; y < b.y; y += 2 * dash) {
        float e = fminf(y + dash, b.y);
        dl->AddRectFilled(ImVec2(a.x, y), ImVec2(a.x + th, e), col), dl->AddRectFilled(ImVec2(b.x - th, y), ImVec2(b.x, e), col);
    }
}
// The first step's places for a folder: empty (a dashed frame), with one that is right, or with one that isn't
enum { ZONE_EMPTY, ZONE_SET, ZONE_BAD };
static const float kZoneH = 136;
static bool pg_zone(const char *id, ImVec2 at, float w, int state, int icon, const char *title, const char *line, const char *small_,
                    bool enabled, bool main) {
    float u = ov_unit(), h = kZoneH * u, cx = at.x + w * 0.5f, tw = w - 22 * u;
    bool lit;
    bool r = pg_item(id, at, ImVec2(w, h), enabled, main, &lit);
    ImDrawList *dl = ImGui::GetWindowDrawList();
    ImVec2 b(at.x + w, at.y + h);
    dl->AddRectFilled(at, b, state == ZONE_BAD ? ov_col(255, 120, 100, lit ? 0.13f : 0.07f) : lit ? ov_col(OV_ACCENT, 0.09f) :
                             state == ZONE_SET ? ov_col(255, 255, 255, 0.03f) : ov_col(OV_ACCENT, 0));
    if (state != ZONE_EMPTY) dl->AddRect(at, b, state == ZONE_BAD ? kBadCol : lit ? kAccCol : ov_col(255, 255, 255, 0.22f), 0, 0, fmaxf(1, 1.3f * u));
    else pg_dashed(dl, at, b, lit ? kAccCol : ov_col(255, 255, 255, 0.3f), 1.5f * u, 4 * u);
    float fs = 17 * u, tl = pg_w(fs, title);
    if (tl > tw) fs *= tw / tl;  // (a long name in some language: smaller, never cut)
    float lh = pg_wrap(NULL, ImVec2(0, 0), tw, 13 * u, 0, line), all = 32 * u + 10 * u + 23 * u + lh + (small_ ? 18 * u : 0);
    float y = at.y + (h - all) * 0.5f;
    pg_icon(dl, icon, ImVec2(cx, y + 16 * u), 32 * u, state == ZONE_BAD ? kBadCol : kAccCol);
    y += 42 * u;
    pg_center(dl, cx, y, fs, kWhiteCol, title);
    y += 23 * u;
    pg_wrap(dl, ImVec2(cx - tw * 0.5f, y), tw, 13 * u, kBodyCol, line, true);
    if (small_) pg_center(dl, cx, y + lh + 1 * u, 12 * u, kDimCol, small_);
    return r;
}
static void pg_page_changed(int *last, int now) {
    if (now != *last) *last = now, g_pg_focus = 4;
    else if (g_pg_focus > 0) g_pg_focus--;
}

// ---- the shader preparation on this page (no window of its own): asked for at the start when a full
// preparation is due (a fresh install, Compile shaders in the menu, a new translation), then run here with a progress
// bar. Later: the game starts, and the next start asks again.
#ifndef __APPLE__
extern "C" bool vk_prepare_due(void);
extern "C" bool vk_prepare_variants_only(void);  // (device.c: only the settings' shader variants are due)
extern "C" void vk_prepare_skip_this_start(void);
enum { PREP_NONE, PREP_ASK, PREP_RUN, PREP_DONE };
static std::atomic<int> g_prep{PREP_NONE}, g_prep_phase{0}, g_prep_done{0}, g_prep_total{0}, g_prep_code{0};
static volatile int g_prep_cancel;
static uint64_t g_prep_t0, g_prep_phase_t0;
static int g_prep_last_phase = -1;
static void prep_page_progress(int phase, int done, int total) {
    g_prep_phase = phase, g_prep_done = done, g_prep_total = total;
}
static void *prep_page_work(void *) {
    int code = vk_prepare_install(prep_page_progress, &g_prep_cancel);
    g_prep_code = code;
    if (code == 0) g_prepared_here = true;
    if (code != 0) vk_prepare_skip_this_start();  // (cancelled or failed: what is done stays; the game starts)
    g_prep = PREP_DONE;
    return NULL;
}
static void prep_start(void) {
    g_prep_cancel = 0;
    g_prep_t0 = g_prep_phase_t0 = SDL_GetTicksNS();
    g_prep_last_phase = -1;
    g_prep_phase = 0, g_prep_done = 0, g_prep_total = 0;
    g_prep = PREP_RUN;
    pthread_t t;
    if (pthread_create(&t, NULL, prep_page_work, NULL) == 0) pthread_detach(t);
    else { vk_prepare_skip_this_start(); g_prep = PREP_DONE; }
}
static void prep_page(float scale) {
    static int shown = -1;
    pg_page_changed(&shown, g_prep.load());
    float u = ov_unit(), x, w;
    pg_middle_column(&x, &w);
    if (g_prep.load() == PREP_ASK) {
        int r = page_say(-1, "Compile the shaders now?", NULL, "It takes a few minutes and is only done once.\n"
                         "If you leave it for later, the game may stutter at first.", NULL, "Later", "Compile now");
        if (r == 1) vk_prepare_skip_this_start(), g_prep = PREP_DONE;
        else if (r == 2) prep_start();
        pg_footer(scale, 39 * u, 5, NULL, true);
        return;
    }
    static const char *const names[] = {"Translate the shaders", "Compile them", "Last preparations"};
    static const char *const what[] = {"Turned into your PC's format", "For your graphics card", "So the game doesn't stutter"};
    // (where each ends in the whole, by the time they take: 108 s and 232 s on a 20-thread laptop, 2026-12-25; the last: a second without recorded pipelines)
    static const float end[] = {0.32f, 0.98f, 1};
    int ph = g_prep_phase.load(), d = g_prep_done.load(), n = g_prep_total.load();
    ph = ph < 0 ? 0 : ph > 2 ? 2 : ph;
    uint64_t now = SDL_GetTicksNS();
    static float f;  // (never back; from nothing at each start)
    static float f0;
    if (g_prep_last_phase < 0) f = 0;
    if (ph != g_prep_last_phase) {
        LOG("[config] shaders: phase %d after %.0f s\n", ph, (now - g_prep_t0) / 1e9);
        g_prep_last_phase = ph, g_prep_phase_t0 = now, f0 = f;
    }
    float from = ph ? end[ph - 1] : 0, in = n > 0 ? fminf(1, (float)d / (float)n) : 0;
    f = fmaxf(f, from + (end[ph] - from) * in);
    // the time left by this phase's own speed: how much of the whole a second does since it began
    double el = (now - g_prep_phase_t0) / 1e9;
    char line[200];
    int left = el > 5 && f - fmaxf(f0, from) > 0.01f ? (int)ceil(el * (1 - f) / (f - fmaxf(f0, from)) / 60) : 0;
    if (g_prep_cancel) snprintf(line, sizeof line, "%s", tr("Stopping..."));
    else if (left > 0) snprintf(line, sizeof line, tr_fmt("About %d min left. You can keep using your PC."), left);
    else snprintf(line, sizeof line, "%s", tr("You can keep using your PC."));
    float y = pg_phases(x, w, pg_progress(x, w, 42, tr("Compiling the shaders"), line, f), f, names, what, end, 3) + 16 * u;
    float bw = pg_bw("Stop and play");
    if (pg_button("Stop and play", ImVec2(x + (w - bw) * 0.5f, y), bw, !g_prep_cancel)) g_prep_cancel = 1;
    pg_footer(scale, 39 * u, 5, tr("If you stop, what is compiled is kept."), true);
}
#endif

bool menu_sidebar_focused(void);
void menu_focus_sidebar(void);
void menu_hint_bar(float scale, int mode);
float menu_hint_bar_height(float scale);
// The last session's crash (2026-11-19), at the next start, once: its reason, and the report's text copied or its
// file shown for a bug report (on Linux the crash's own box can't have buttons, so this is where they are)
static char g_crash_path[1200], g_crash_reason[256];
static bool g_crash_notice, g_crash_mods;  // (g_crash_mods: with mods on, this start can leave them out)
static void crash_page(float scale) {
    static int shown = -1;
    pg_page_changed(&shown, 1);
    const char *what, *todo;
    diagnostics_plain(g_crash_reason, &what, &todo);
    static std::string lead;
    if (g_crash_mods) lead = std::string(tr(todo)) + "\n" + tr("If a mod could be the cause, start without mods this time."), todo = lead.c_str();
    int r = page_say(-1, "The game closed unexpectedly last time", what, todo, g_crash_path, g_crash_mods ? "Start without mods" : "Continue to the game",
                     g_crash_mods ? "Continue to the game" : NULL);
    static int frames;
    if (getenv("RECOMP_TEST_NO_MODS") && g_crash_mods && ++frames == 90) r = 1;  // (tests: that button)
    if (r == 1 && g_crash_mods) mods_skip();
    if (r) g_config_result = 1;
    pg_footer(scale, 39 * ov_unit(), 3, NULL, true);
}

// The configuration program (--configure: <APP_CONFIG_NAME>.exe): the menu's settings alone, no game
static bool g_configure;
// Restore defaults (#173): a confirmation, then settings.c settings_restore_switch (the old file kept as a backup)
static int g_restore_dialog;     // 0 none, 1 asking
static bool g_restore_auto;      // (tests: Restore pressed)
static char g_restore_note[640];  // the line after a reset, under the buttons
static void restore_dialog(void) {
    if (!g_restore_dialog) return;
    int r = pg_restore_question();
    if (g_restore_auto) g_restore_auto = false, r = 2;
    if (!r) return;
    if (r == 2) {
        char backup[600];
        bool ok = settings_restore_switch(backup, sizeof backup);
        const char *base = backup + strlen(backup);
        while (base > backup && base[-1] != '/' && base[-1] != 92) base--;  // (92: a backslash)
        if (!ok) snprintf(g_restore_note, sizeof g_restore_note, "%s", tr("The backup couldn't be written: nothing was changed."));
        else if (*base) snprintf(g_restore_note, sizeof g_restore_note, tr_fmt("Defaults restored. Your old settings: %s"), base);
        else snprintf(g_restore_note, sizeof g_restore_note, "%s", tr("Defaults restored."));
    }
    g_restore_dialog = 0;
}

// ---- An error that ended the game, or didn't let it start, in a window of its own (error_run, below)
static const char *g_err_title, *g_err_what, *g_err_todo, *g_err_report;
static bool g_err_play;
static void error_page(float scale) {
    static int shown = -1;
    pg_page_changed(&shown, 1);
    int r = page_say(IC_ERROR, g_err_title, g_err_what, g_err_todo, g_err_report, "Close", g_err_play ? "Open the game again" : "Try again");
    if (r) g_config_result = r == 2 ? 1 : 2;
    if (ImGui::IsKeyPressed(ImGuiKey_Escape, false) || ImGui::IsKeyPressed(ImGuiKey_GamepadFaceRight, false)) g_config_result = 2;
    pg_footer(scale, 39 * ov_unit(), 3, NULL, true);
}

static void config_page(float scale, ImFont *font, ImFont *big) {
    ImGuiIO &io = ImGui::GetIO();
    ImGui::SetNextWindowPos(ImVec2(0, 0));
    ImGui::SetNextWindowSize(io.DisplaySize);
    ImGui::Begin("##config", NULL, ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoSavedSettings |
                                       ImGuiWindowFlags_NoBackground | ImGuiWindowFlags_NoScrollWithMouse);
    ImGui::PushFont(font);
    ImGui::GetBackgroundDrawList()->AddRectFilled(ImVec2(0, 0), io.DisplaySize, theme_u32(kPanelV));
    float u = ov_unit(), padx = 39 * u;
    if (g_err_title) error_page(scale);
#ifndef __APPLE__
    else if (g_prep.load() == PREP_ASK || g_prep.load() == PREP_RUN) prep_page(scale);
#endif
    else if (!g_configure) crash_page(scale);
    else {  // (the configuration program: the settings, saved and closed; no game. The menu's tabs, its rows in the middle)
        bool any_popup = ImGui::IsPopupOpen("", ImGuiPopupFlags_AnyPopupId);
        g_pg_focus = 0;  // (the cursor starts on the tabs, not on the buttons)
        float top = 18 * u, by = 392 * u;
        ImGui::SetCursorPos(ImVec2(padx, top));
        ImGui::BeginChild("##cfgtabs", ImVec2(io.DisplaySize.x - 2 * padx, by - (g_restore_note[0] ? 24 : 10) * u - top), ImGuiChildFlags_None,
                          ImGuiWindowFlags_NoBackground | ImGuiWindowFlags_NavFlattened);
        menu_tabs_draw(scale, font, big, false, NULL);
        ImGui::EndChild();
        ImDrawList *dl = ImGui::GetWindowDrawList();
        if (g_restore_note[0]) pg_center(dl, io.DisplaySize.x * 0.5f, by - 18 * u, 11.5f * u, kDimCol, g_restore_note);
        float gap = 11 * u, bw = fmaxf(pg_bw("Restore defaults"), pg_bw("Save and close")), x = (io.DisplaySize.x - 2 * bw - gap) * 0.5f;
        if (pg_button("Restore defaults", ImVec2(x, by), bw, true, false)) g_restore_dialog = 1, g_restore_note[0] = 0;
        if (pg_button("Save and close", ImVec2(x + bw + gap, by), bw, true, false)) g_config_result = 2;
        pg_footer(scale, padx, g_restore_dialog ? 8 : 0, NULL, true);
        restore_dialog();
        // B / Esc: in a page, back to the tabs; on them, saved and closed
        if (!any_popup && !g_restore_dialog && !ui_text_busy() &&
            (ImGui::IsKeyPressed(ImGuiKey_GamepadFaceRight, false) || ImGui::IsKeyPressed(ImGuiKey_Escape, false))) {
            if (!menu_sidebar_focused() && ImGui::GetCurrentContext()->NavCursorVisible) menu_focus_sidebar();
            else g_config_result = 2;
        }
    }
    ImGui::PopFont();
    ImGui::End();
}

// (main thread) the window's frame with the page drawn; shot: a test's picture of it
static void page_frame(SDL_Window *w, const char *shot) {
#ifdef __APPLE__
    @autoreleasepool {
        (void)shot;
        CAMetalLayer *layer = (__bridge CAMetalLayer *)ui_metal_layer();
        id<MTLDevice> dev = (__bridge id<MTLDevice>)ui_metal_device();
        static id<MTLCommandQueue> queue;
        if (!queue) queue = [dev newCommandQueue];
        id<CAMetalDrawable> d = layer ? [layer nextDrawable] : nil;
        if (d) {
            id<MTLCommandBuffer> cb = [queue commandBuffer];
            menu_render(dev, cb, d.texture);
            [cb presentDrawable:d];
            [cb commit];
        } else {
            SDL_Delay(16);
        }
    }
#else
    static const float bgc[4] = {0, 0, 0, 1};
    if (vk_frame_begin(bgc)) {
        int pw, ph;
        SDL_GetWindowSizeInPixels(w, &pw, &ph);
        menu_render(vk_frame_cmd(), (uint32_t)pw, (uint32_t)ph);
        vk_frame_end(shot);
    } else {
        SDL_Delay(16);
    }
#endif
}

// SDL sends a controller's buttons only once it is opened: the game's input (input.c) opens them later, so these pages do
// (owner 2026-11-16: they answered only mouse and keyboard). input.c finds them open and takes them over.
static void pads_open(void) {
    SDL_InitSubSystem(SDL_INIT_GAMEPAD);
    int n = 0;
    SDL_JoystickID *ids = SDL_GetGamepads(&n);
    for (int i = 0; ids && i < n; i++) SDL_OpenGamepad(ids[i]);
    SDL_free(ids);
}
static void pad_added(const SDL_Event &e) {
    if (e.type == SDL_EVENT_GAMEPAD_ADDED && !SDL_GetGamepadFromID(e.gdevice.which)) SDL_OpenGamepad(e.gdevice.which);
}

bool config_run(void) {
    // (test runs and --play: straight into the game)
    const char *skip_vars[] = {"RECOMP_NO_CONFIG", "RECOMP_INPUT", "RECOMP_HOST_INPUT", "RECOMP_WARP", "RECOMP_HIDDEN",
                               "RECOMP_EXIT_AFTER_SHOT", "RECOMP_SETUP_EXIT_WHEN_DONE", "RECOMP_BIND_TEST"};
    // --play (RecompLauncher starts the game so, and Steam launch options): no settings - but a full shader preparation
    // that is due runs here, on the page's progress card, then the game starts. It had a small window of its own
    // (vk_prepare_before_start), stuck at "0 / 0" while the shaders were read, which players took for an old version.
    bool play_prep = false, play_crash = false;  // (play_crash: the last session crashed with mods on: its page, or a mod could keep the game from starting)
#ifndef __APPLE__
    if (getenv("RECOMP_PLAY")) {
        bool test = false;
        for (size_t i = 1; i < sizeof skip_vars / sizeof *skip_vars; i++) test |= getenv(skip_vars[i]) && *getenv(skip_vars[i]);
        if (!test) {
            settings_load(), play_prep = vk_prepare_due();
            char path[1200];
            bool seen = true;
            play_crash = mods_in_use() && diagnostics_last_crash_info(path, sizeof path, NULL, 0, &seen) && !seen;
        }
        if (play_prep) LOG("[config] --play with a shader preparation due: it runs on the page, then the game\n");
    }
#endif
    for (const char *v : skip_vars)
        if (const char *e = getenv(v); e && *e && !(v == skip_vars[0] && !strcmp(e, "0")) && !getenv("RECOMP_PREP_PAGE_TEST") &&
                                       !(v == skip_vars[0] && (play_prep || play_crash))) {
            LOG("[config] page skipped: %s is set%s\n", v, v == skip_vars[0] ? " (or --play)" : "");
            return true;
        }
    settings_load();
#ifndef __APPLE__
    bool prep_due = vk_prepare_due() || getenv("RECOMP_PREP_PAGE_TEST");  // (no window of its own: asked here)
#else
    bool prep_due = false;
#endif
    {   // the last session crashed (its notice not shown yet): shown once
        bool seen = true;
        g_crash_notice = diagnostics_last_crash_info(g_crash_path, sizeof g_crash_path, g_crash_reason, sizeof g_crash_reason,
                                                     &seen) && !seen;
        if (g_crash_notice) {
            LOG("[config] the last session crashed: %s (%s)\n", g_crash_reason, g_crash_path);
            diagnostics_last_crash_seen();
            g_crash_mods = mods_in_use();
            if (getenv("RECOMP_PLAY") && !play_crash) g_crash_notice = false;  // (--play: straight into the game - the report is in the log)
        }
    }
    if (!prep_due && !g_crash_notice) {
        LOG("[config] nothing to ask: straight into the game\n");
        return true;
    }
    ui_window_init();
#ifndef __APPLE__
    // --play, or only the settings' shader variants due (a few seconds, device.c VARIANTS_MARK): no question, made right
    // away, then the game
    bool prep_now = play_prep || (prep_due && vk_prepare_variants_only());
    auto prep_begin = [&] { if (prep_now) prep_start(); else g_prep = PREP_ASK; };
    if (prep_due && !g_crash_notice) prep_begin();
#endif
    SDL_Window *w = ui_window();
    LOG("[config] a page before the game: %s%s\n", g_crash_notice ? "the last crash " : "", prep_due ? "the shaders" : "");
    g_config_result = 0;
    g_config = true;
    menu_setup_mode(true);
    static const char *shot = getenv("RECOMP_CONFIG_SHOT");  // (test) <frame>: the page as build/config.png, then the game
    long frame = 0;
    int result = 0;
    pads_open();
    switch2_start();  // (Switch 2 controllers over Bluetooth: runtime/switch2.h)
    while (!result) {
        SDL_Event e;
        while (SDL_PollEvent(&e)) {
            if (e.type == SDL_EVENT_QUIT) result = 2;
            else {
                pad_added(e);
                menu_handle_event(&e);
            }
        }
        menu_apply_window_requests(w);
        {   // the display's refresh for Frame rate: Match display (the game's renderer keeps it current later)
            SDL_DisplayID d = SDL_GetDisplayForWindow(w);
            const SDL_DisplayMode *m = d ? SDL_GetCurrentDisplayMode(d) : NULL;
            if (m && m->refresh_rate > 0) g_display_hz = (int)(m->refresh_rate + 0.5f);
        }
        {   // (60 frames a second: the page is static, and a mailbox swapchain would otherwise draw it flat out)
            static uint64_t next;
            uint64_t now = SDL_GetTicksNS();
            if (next > now && next - now < 100000000ull) SDL_DelayNS(next - now);  // (a sleep, no spinning: a page, not the game)
            next = (next > now && next - now < 100000000ull ? next : now) + 16666667ull;
        }
        frame++;
        bool s = shot && frame == atol(shot);
#ifndef __APPLE__
        // RECOMP_PREP_PAGE_TEST=1 (tests): the question at frame 60 (build/prep_ask.png), Compile now at 90, the progress
        // at 900 (build/prep_run.png), then stopped. =play: Compile now at 90, left to finish, then the game (a new
        // player's path: tools' stutter census)
        static const char *pt = getenv("RECOMP_PREP_PAGE_TEST");
        const char *pshot = NULL;
        if (pt && !strcmp(pt, "play")) {
            if (frame == 90 && g_prep.load() == PREP_ASK) prep_start();
        } else if (pt) {
            if (frame == 60) pshot = "build/prep_ask.png";
            if (frame == 90 && g_prep.load() == PREP_ASK) prep_start();
            if (frame == 900) pshot = "build/prep_run.png";
            if (frame == 901) g_prep_cancel = 1;
        }
        if (pshot) { page_frame(w, pshot); continue; }
#endif
        page_frame(w, s ? "build/config.png" : NULL);
        if (s) result = 1;
        if (!result) result = g_config_result.exchange(0);
#ifndef __APPLE__
        // on from the crash notice with a preparation due: that first (the shot test: straight on)
        if (result == 1 && !s && g_prep.load() == PREP_NONE && prep_due) { prep_begin(); result = 0; }
        static bool quit_after;  // (closed while compiling: it stops first, then the program exits)
        if (g_prep.load() == PREP_RUN && result == 2) { g_prep_cancel = 1; quit_after = true; result = 0; }
        if (g_prep.load() == PREP_DONE && !result) result = quit_after ? 2 : 1;
#endif
    }
#ifndef __APPLE__
    while (g_prep.load() == PREP_RUN) SDL_Delay(20);  // (stopped: its process ends)
#endif
    g_config = false;
    menu_setup_mode(false);
    settings_save();
    LOG("[config] %s\n", result == 1 ? "play" : "exit");
    if (result == 1) restart_after_prep();
    return result == 1;
}

// ---- the installer's steps (the folder, the confirmation, the work, done), each over the width w
static void step_game(float x, float w, int ck, const GameCheck &c, const std::string &game, int dck, const std::string &dlc) {
    float u = ov_unit();
    bool busy = ck == CK_BUSY, ok = ck == CK_OK, bad = ck == CK_BAD, go = ok && dck != CK_BUSY;
    if (ok && !c.installed.empty()) {  // (set up before: used as it is, no other step)
        float y = pg_title(tr("The game is already installed there"), tr("It is used as it is: nothing is copied again."));
        if (pg_zone("game", ImVec2(x, y), w, ZONE_SET, IC_CHECK, APP_GAME, fit(c.installed, w - 24 * u).c_str(), tr("Select to change it"), true, false))
            g_want_dialog = DLG_GAME_FOLDER;
        y += kZoneH * u + 21 * u;
        float bw = pg_bw("Use this folder");
        if (pg_button("Use this folder", ImVec2(x + (w - bw) * 0.5f, y), bw, true, true)) g_want_adopt = true;
        return;
    }
    // (a folder dropped on this page is checked at once too)
    float y = pg_title(tr(bad ? c.head.c_str() : "Choose your game"),
                       tr(bad ? c.hint.c_str() : "Your own copy: its folder with exefs and romfs, or a .nup file. It is only read on this PC: nothing is changed or uploaded."));
    // the game, and beside it the DLC, if the player has it (owner 2026-12-10: both on this step)
    float gap = 10 * u, w1 = APP_DLC[0] ? (w - gap) * 0.6f : w, w2 = w - gap - w1;
    char t[64], found[600];
    snprintf(t, sizeof t, APP_GAME "%s%s", c.version.empty() ? "" : " ", c.version.c_str());
    if (!c.version.empty()) snprintf(found, sizeof found, APP_GAME ", %s %s.", tr("version"), c.version.c_str());
    else snprintf(found, sizeof found, tr("No usable game in %s"), fit(game, w1 * 0.55f).c_str());
    if (bad ? pg_zone("game", ImVec2(x, y), w1, ZONE_BAD, IC_CROSS, tr("Choose another copy"), found, NULL, true, true)
        : ok ? pg_zone("game", ImVec2(x, y), w1, ZONE_SET, IC_CHECK, t, fit(game, w1 - 24 * u).c_str(), tr("Select to change it"), true, false)
             : pg_zone("game", ImVec2(x, y), w1, ZONE_EMPTY, IC_FOLDER, tr(busy ? "Checking your game..." : "Drop your game's folder or .nup here"),
                       tr(busy ? "This takes a moment" : "or select to browse for the folder"), NULL, !busy, true))
        g_want_dialog = DLG_GAME_FOLDER;
    ImVec2 p2(x + w1 + gap, y);
    if (!APP_DLC[0]) {  // (project.mk: the game has none)
    } else if (dck == CK_OK) {
        if (pg_zone("dlc", p2, w2, ZONE_SET, IC_CHECK, tr("DLC: " APP_DLC), fit(dlc, w2 - 24 * u).c_str(), tr("Select to remove it"), true, false))
            choose_dlc("");
    } else if (dck == CK_BAD ? pg_zone("dlc", p2, w2, ZONE_BAD, IC_CROSS, tr("That folder isn't the DLC"), tr("Choose another one or go on without it"), NULL, true, false)
                             : pg_zone("dlc", p2, w2, ZONE_EMPTY, IC_PLUS, tr("DLC: " APP_DLC),
                                       tr(dck == CK_BUSY ? "This takes a moment" : "Optional: if you have it, choose its folder"), NULL, dck != CK_BUSY, false))
        g_want_dialog = DLG_DLC_FOLDER;
    y += kZoneH * u + 21 * u;
    float bw = pg_bw("Continue"), fw = pg_bw("Choose a .nup file"), bx = x + (w - bw - gap - fw) * 0.5f;  // (system dialogs pick folders or files, not both)
    if (pg_button("Choose a .nup file", ImVec2(bx, y), fw, !busy, false)) g_want_dialog = DLG_GAME_FILE;
    if (pg_button("Continue", ImVec2(bx + fw + gap, y), bw, go, go)) g_confirm = true;
}
// Before anything else, on a PC whose graphics can't use enough memory for the game (owner 2026-12-30: said before the hours
// of work, not after them, and the player may go on all the same)
static std::atomic<bool> g_warn_pc{false};
static void step_warn_pc(void) {
    int r = page_say(IC_ERROR, "This PC may not be able to run the game", "This PC's graphics can't use enough memory",
                     "The game needs a dedicated graphics card, or 16 GB of RAM with integrated graphics. You can install it anyway, but that may take hours and the game will most likely close at the start.",
                     NULL, "Continue anyway", "Close");
    if (r == 1) {
        LOG("[setup] the warning about this PC's graphics: continued\n");
        g_warn_pc = false;
    } else if (r == 2) {
        SDL_Event e = {};
        e.type = SDL_EVENT_QUIT;
        SDL_PushEvent(&e);
    }
}
static bool dest_room(const GameCheck &c, double dlc_gb, const std::string &dest, double *have) {
    *have = free_gb(dest.c_str());
    return *have < 0 || *have >= c.need_gb + dlc_gb;
}
static void step_confirm(float x, float w, const GameCheck &c, const std::string &game, double dlc_gb, const std::string &dest, const std::string &notice) {
    float u = ov_unit(), textw = w - 130 * u;
    double have, need = c.need_gb + dlc_gb;
    bool room = dest_room(c, dlc_gb, dest, &have);
    std::string lead = std::string(tr("It takes several minutes and is done only once.")) + " " + tr("You can keep using your PC.");
    float y = pg_title(tr(room ? "Ready to install?" : "Not enough free space"),
                       !notice.empty() ? tr(notice.c_str()) : room ? lead.c_str() : tr("Choose a folder on another drive."), !notice.empty());
    char t[200], v[120];
    snprintf(t, sizeof t, APP_GAME "%s%s%s%s", c.version.empty() ? "" : " ", c.version.c_str(), dlc_gb > 0 ? " + " : "", dlc_gb > 0 ? tr("DLC " APP_DLC) : "");
    if (pg_row("game", ImVec2(x, y), w, t, fit(game, textw).c_str(), tr("Change"))) g_confirm = false;  // (the first step, both folders kept)
    y += kRowH * u;
    if (pg_row("dest", ImVec2(x, y), w, tr("Installs to"), fit(dest, textw).c_str(), rt_launcher_data() ? NULL : tr("Change"), !room) && !rt_launcher_data()) g_want_dialog = DLG_DEST;  // (a launcher: its own folder)
    y += kRowH * u;
    if (have < 0) snprintf(v, sizeof v, tr("Needs %.0f GB"), ceil(need));
    else snprintf(v, sizeof v, tr("Needs %.0f GB, %.0f GB free"), ceil(need), floor(have));
    pg_row("space", ImVec2(x, y), w, tr("Disk space"), tr("Your saves are kept there too."), NULL, false, v, room ? kAccCol : kBadCol);
    y += kRowH * u;
    if (rt_portable_possible()) {
        if (pg_row("portable", ImVec2(x, y), w, tr("Portable mode"), tr("Keeps the shader cache in the game's folder too. Best on a fast drive."), tr(g_portable ? "On" : "Off")))
            g_portable = !g_portable;
        y += kRowH * u;
    }
    y += 21 * u;
    float bw = pg_bw("Install");
    if (pg_button("Install", ImVec2(x + (w - bw) * 0.5f, y), bw, room, room)) g_want_install = true;
}
// The work's phases, as rows: how each one is
static const char *const kPhase[] = {"Game data", kPhaseCode, "Graphics"};
static const char *const kPhaseWhat[] = {"Copying the levels, music and textures", "Converting it for your PC",
                                         "Preparing them for your graphics card, so the game doesn't stutter"};
static void step_busy(float x, float w) {
    float f = fminf(1, g_frac.load()), secs = (float)((plat_now_ns() - g_t0) / 1e9);
    char line[200], title[120];
    int left = f > 0.04f ? (int)ceil(secs * (1 - f) / f / 60) : 0;
    if (g_code_only) {  // (one phase, the game code, and no steps over it: lower on the page)
        snprintf(title, sizeof title, tr_fmt("Updating to version %s"), APP_VERSION);
        pg_progress(x, w, 140, title, tr("A few minutes, only once. Your saves and settings are kept."), f);
        return;
    }
    if (left > 0) snprintf(line, sizeof line, tr_fmt("About %d min left. You can keep using your PC."), left);
    else snprintf(line, sizeof line, "%s", tr("You can keep using your PC."));
    static const float end[] = {kBarData, kBarCode, 1};  // (the bar's phases: data_progress, code_progress, shader_progress)
    pg_phases(x, w, pg_progress(x, w, 72, tr("Installing"), line, f), f, kPhase, kPhaseWhat, end, 3);
}
static void step_failed(float x, float w, const std::string &head, const std::string &hint) {
    float u = ov_unit();
    std::string lead = std::string(tr(hint.c_str())) + " " + tr("Your copy of the game was not changed.");
    float y = pg_title(tr(head.c_str()), lead.c_str());
    for (int i = 0; i < 3; i++, y += kRowH * u) {  // (the phases, as the progress page names them)
        int st = i == g_fail_phase ? 0 : i < g_fail_phase && (i > 0 || g_data_done) ? 1 : 2;
        pg_row(kPhase[i], ImVec2(x, y), w, tr(kPhase[i]), tr(kPhaseWhat[i]), NULL, false, tr(st == 0 ? "Failed" : st == 1 ? "Done" : "Not started"),
               st == 0 ? kBadCol : st == 1 ? kAccCol : kDimCol);
    }
    y += 18 * u;
    float gap = 11 * u, bw = fminf(fmaxf(pg_bw("Choose another folder"), pg_bw("Try again")), (w - gap) * 0.5f);
    if (pg_button("Choose another folder", ImVec2(x + w * 0.5f - gap * 0.5f - bw, y), bw, true, false)) g_code_only = false, forget_game(), g_state = ST_IDLE;
    if (pg_button("Try again", ImVec2(x + w * 0.5f + gap * 0.5f, y), bw, true)) g_want_retry = true;
    y += (36 + 11) * u;
    pg_wrap(ImGui::GetWindowDrawList(), ImVec2(x, y), w, 11.5f * u, kDimCol, tr("Report the problem with " APP_EXE ".log, from the install folder."), true);
}
static void step_done(float x, float w) {
    float u = ov_unit(), bw = 290 * u;
    float y = pg_title(tr("Ready to play"), tr("In the game, Esc opens the menu. On a controller, press its two middle buttons together.")) + 26 * u;
    if (pg_button("Play", ImVec2(x + (w - bw) * 0.5f, y), bw, true)) g_want_play = true;
    y += (36 + 26) * u;
    if (pg_row("folder", ImVec2(x, y), w, tr("Game folder"), fit(rt_data_root(), w - 130 * u).c_str(), tr("Open"))) g_want_folder = true;
}

void setup_draw(float scale, void *font_v, void *font_big_v) {
    ImFont *font = (ImFont *)font_v, *big = (ImFont *)font_big_v;
    if (g_config.load()) { config_page(scale, font, big); return; }
    ImGuiIO &io = ImGui::GetIO();
    ImGui::SetNextWindowPos(ImVec2(0, 0));
    ImGui::SetNextWindowSize(io.DisplaySize);
    ImGui::Begin("##setup", NULL, ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoSavedSettings |
                                      ImGuiWindowFlags_NoBackground | ImGuiWindowFlags_NoScrollWithMouse);
    ImGui::PushFont(font);
    // the install page, in the in-game menu's look: black, the steps, then one thing at a time
    ImGui::GetBackgroundDrawList()->AddRectFilled(ImVec2(0, 0), io.DisplaySize, theme_u32(kPanelV));
    float u = ov_unit(), padx = 39 * u, x, w;  // (padx: the steps' and the footer's margin)
    w = fminf(io.DisplaySize.x - 2 * 26 * u, 544 * u), x = (io.DisplaySize.x - w) * 0.5f;

    std::string head, hint, game, dlc, dest, notice;
    GameCheck c;
    pthread_mutex_lock(&g_lock);
    head = g_fail_head, hint = g_fail_hint;
    game = g_pick_game, dest = g_dest.empty() ? g_here : g_dest;
    if (g_notice_row == ROW_DEST) notice = g_notice;
    c = g_check;
    dlc = g_pick_dlc;
    double dlc_gb = g_dlc_gb;
    int ck = g_ck.load(), dck = g_dlc_ck.load();
    pthread_mutex_unlock(&g_lock);
    int st = g_state.load();
    static int shown = -1;
    bool confirm = ck == CK_OK && c.installed.empty() && g_confirm.load();
    bool warn = st == ST_IDLE && g_warn_pc.load();
    pg_page_changed(&shown, warn ? 1000 : st * 100 + (st == ST_IDLE ? ck * 10 + (confirm ? 9 : dck) : 0));

    int step = st == ST_DONE ? 3 : st == ST_BUSY || st == ST_FAILED ? 2 : confirm ? 1 : 0;
    double have;
    bool err = st == ST_FAILED || (st == ST_IDLE && (step == 0 ? ck == CK_BAD : !dest_room(c, dlc_gb, dest, &have)));
    if (!g_code_only && !warn) pg_steps(padx, step, err);
    if (st == ST_BUSY) step_busy(x, w);
    else if (st == ST_FAILED) step_failed(x, w, head, hint);
    else if (st == ST_DONE) { if (!g_code_only) step_done(x, w); }
    else if (warn) step_warn_pc();
    else if (confirm) step_confirm(x, w, c, game, dlc_gb, dest, notice);
    else step_game(x, w, ck, c, game, dck, dlc);
    bool back = st == ST_IDLE && confirm && !warn;
    if (back && (ImGui::IsKeyPressed(ImGuiKey_Escape, false) || ImGui::IsKeyPressed(ImGuiKey_GamepadFaceRight, false))) g_confirm = false;
    pg_footer(scale, padx, back ? 4 : st == ST_FAILED ? 5 : 3, st == ST_BUSY ? tr(g_code_only ? "If you close this window, the update stops." : "If you close this window, the installation stops.") : NULL, true);
    ImGui::PopFont();
    ImGui::End();
}

// ------------------------------------------------------------------ the loop (main thread)
bool setup_run(const char *root) {
    g_root = root;
    g_here = rt_data_root();
    g_portable = rt_portable() || (getenv("RECOMP_SETUP_PORTABLE") && atoi(getenv("RECOMP_SETUP_PORTABLE")));  // (the variable: tests)
    ui_window_init();
    SDL_Window *w = ui_window();
    std::string r = root;
    LOG("[setup] data root %s, game files %s\n", rt_data_root(), root);
    if (loader_peek_game((r + "/exefs/main").c_str()) != GAME_OTHER && data_there(r)) {
        g_code_only = true;  // a new version of the app: the files are there, its game code isn't
        start_work();
    }
#ifndef __APPLE__
    if (unsigned mb = g_code_only ? 0 : vk_integrated_short()) {
        LOG("[setup] this PC's graphics can use %u MB, too little for the game: the player is asked\n", mb);
        g_warn_pc = true;
    }
#endif
    menu_setup_mode(true);
    pads_open();
    // (tests) the choices as given
    if (const char *p = getenv("RECOMP_SETUP_PICK"); p && *p) choose_game(p);
    if (const char *p = getenv("RECOMP_SETUP_DLC"); p && *p) choose_dlc(p);
    bool test_confirm = getenv("RECOMP_SETUP_CONFIRM") != NULL;  // (Continue pressed as soon as it can be)
    if (const char *d = getenv("RECOMP_SETUP_DEST"); d && *d) g_dest = d;
    if (const char *s = getenv("RECOMP_SETUP_START"); s && atoi(s) && !g_pick_game.empty() && g_state.load() == ST_IDLE)
        g_want_install = true;
    static const char *shot = getenv("RECOMP_SETUP_SHOT");  // (test) <frame>: the page as build/setup.png
    long frame = 0;
    for (;;) {
        SDL_Event e;
        while (SDL_PollEvent(&e)) {
            if (e.type == SDL_EVENT_QUIT) {  // (a build running: its helpers end with this process)
                LOG("window closed during setup\n");
                g_cancel = 1;
                menu_setup_mode(false);
                return false;
            }
            pad_added(e);
            if (e.type == SDL_EVENT_DROP_FILE && e.drop.data && g_state.load() == ST_IDLE) {  // (a folder dropped on the window: the DLC's or the game's)
                if (dlc_is_folder(e.drop.data)) choose_dlc(e.drop.data);
                else choose_game(e.drop.data);
            }
            menu_handle_event(&e);
        }
        menu_apply_window_requests(w);
        if (test_confirm && !g_warn_pc.load() && g_ck.load() == CK_OK && g_dlc_ck.load() != CK_BUSY) {
            pthread_mutex_lock(&g_lock);
            (g_check.installed.empty() ? g_confirm : g_want_adopt) = true, test_confirm = false;  // (or Use this folder)
            pthread_mutex_unlock(&g_lock);
        }
        bool busy = g_state.load() == ST_BUSY;
        {   // (the bar against the clock, in the log: are its phases' shares right?)
            static int tenth;
            int t = (int)(g_frac.load() * 10);
            if (busy && t > tenth) LOG("[setup] %d%% after %.0fs\n", t * 10, (double)(plat_now_ns() - g_t0) / 1e9);
            tenth = t;
        }
        switch (busy ? (int)DLG_NONE : g_want_dialog.exchange(DLG_NONE)) {
        case DLG_GAME_FOLDER: SDL_ShowOpenFolderDialog(picked_game, NULL, w, NULL, false); break;
        case DLG_GAME_FILE: {
            static const SDL_DialogFileFilter nup[] = {{".nup", "nup"}};
            SDL_ShowOpenFileDialog(picked_game, NULL, w, nup, 1, NULL, false);
            break;
        }
        case DLG_DLC_FOLDER: SDL_ShowOpenFolderDialog(picked_dlc, NULL, w, NULL, false); break;
        case DLG_DEST: SDL_ShowOpenFolderDialog(picked_dest, NULL, w, g_here.c_str(), false); break;
        default: break;
        }
        if (g_want_folder.exchange(false)) diagnostics_show_report((std::string(rt_data_root()) + "/extracted").c_str());
        if (g_want_retry.exchange(false) && !busy) {
            if (g_code_only) start_work();
            else g_want_install = true;
        }
        if (!busy && g_want_adopt.exchange(false)) {
            pthread_mutex_lock(&g_lock);
            std::string in = g_check.installed;
            pthread_mutex_unlock(&g_lock);
            if (!in.empty() && rt_set_data_root(in.c_str())) {
                // a new process, so its settings, saves and log are the ones there; a new version of the program: it converts
                // the game code again by itself (g_code_only)
                LOG("[setup] the game in %s is used: started again\n", in.c_str());
#ifdef _WIN32
                if (getenv("RECOMP_DATA_ROOT")) _putenv_s("RECOMP_DATA_ROOT", rt_data_root());
#else
                if (getenv("RECOMP_DATA_ROOT")) setenv("RECOMP_DATA_ROOT", rt_data_root(), 1);
                unsetenv("RECOMP_LOG_APPEND");  // (its log in the folder now used, not on in this one)
#endif
                SDL_HideWindow(w);
                plat_exec(NULL);
                SDL_ShowWindow(w);
            }
            choose_game(in);  // (not usable, or not started: shown again)
        }
        if (!busy && g_dlc_ck.load() != CK_BUSY && g_want_install.exchange(false)) {  // (the DLC's folder still being looked at: after that)
            pthread_mutex_lock(&g_lock);
            std::string game = g_pick_game, dlc = g_dlc_dir, dest = g_dest;
            // another folder for the game: the data root moves there (paths.c rt_set_data_root, remembered next to the
            // exe); the program itself stays where it is
            bool ok = true;
            if (!dest.empty() && norm(dest) != norm(g_here)) {
                ok = rt_set_data_root(dest.c_str());
                if (ok) g_here = rt_data_root(), g_dest.clear(), g_notice.clear(), g_notice_row = -1;
                else g_notice = "That folder can't be used. Choose one you own, in Documents or on another drive.", g_notice_row = ROW_DEST;
            }
            pthread_mutex_unlock(&g_lock);
            if (ok && rt_portable_possible() && g_portable != rt_portable()) rt_set_portable(g_portable, true);
            if (ok) {
                g_job_game = game, g_job_dlc = dlc, g_code_only = false;
                start_work();
            }
        }
        if (g_state.load() == ST_DONE && getenv("RECOMP_SETUP_EXIT_WHEN_DONE")) {  // (test) end here, the game not started
            LOG("[setup] done; exiting (RECOMP_SETUP_EXIT_WHEN_DONE)\n");
            menu_setup_mode(false);
            return false;
        }
        if (!g_code_only && shot && getenv("RECOMP_SETUP_STATE") && frame == 0) {  // (test) a page without the work: busy, failed, done
            const char *t = getenv("RECOMP_SETUP_STATE");
            g_t0 = plat_now_ns() - 180000000000ull, g_frac = 0.16f;
            if (!strcmp(t, "failed")) g_data_done = true, g_phase = 1, fail("The game code couldn't be converted", "Make sure there's about 2 GB free and try again.");
            else if (!strcmp(t, "code")) g_code_only = true, g_phase = 1, g_state = ST_BUSY;  // (a new version's game code)
            else g_state = !strcmp(t, "busy") ? ST_BUSY : ST_DONE;
        }
        if (g_state.load() == ST_DONE && (g_code_only || g_want_play.exchange(false))) {
            if (!g_code_only && !getenv("RECOMP_WINDOW")) {  // a new install plays in fullscreen (the menu can change it)
                g_settings.window_mode = BORDERLESS;
                settings_save();
                menu_request_window_apply();
                menu_apply_window_requests(w);
            }
            if (!g_code_only) restart_after_prep();
            break;
        }
#ifdef __APPLE__
        @autoreleasepool {  // the window's Metal layer: the page drawn over the whole drawable, then presented
            CAMetalLayer *layer = (__bridge CAMetalLayer *)ui_metal_layer();
            id<MTLDevice> dev = (__bridge id<MTLDevice>)ui_metal_device();
            static id<MTLCommandQueue> queue;
            if (!queue) queue = [dev newCommandQueue];
            id<CAMetalDrawable> d = layer ? [layer nextDrawable] : nil;
            if (d) {
                id<MTLCommandBuffer> cb = [queue commandBuffer];
                menu_render(dev, cb, d.texture);
                [cb presentDrawable:d];
                [cb commit];
            } else {
                SDL_Delay(16);
            }
        }
#else
        static const float bgc[4] = {92 / 255.0f, 148 / 255.0f, 238 / 255.0f, 1};
        if (vk_frame_begin(bgc)) {
            int pw, ph;
            SDL_GetWindowSizeInPixels(w, &pw, &ph);
            menu_render(vk_frame_cmd(), (uint32_t)pw, (uint32_t)ph);
            frame++;
            bool s = shot && frame == atol(shot);
            vk_frame_end(s ? "build/setup.png" : NULL);
        } else {
            SDL_Delay(16);
        }
#endif
        // 60 pictures a second, also while it works (owner 2026-11-18: at the ~15 a second it had while installing, the
        // page and its progress bar looked stuck). The cost is small now that it is paced: on a handheld PC the page at
        // 60 took 9.5% of one core, a fifth of that in the precise delay's spinning - a plain sleep here. (Unpaced, on
        // a mailbox swapchain, it was drawn thousands of times a second and took most of a core from the compile.)
        (void)busy;
        {
            static uint64_t next;
            uint64_t now = SDL_GetTicksNS();
            if (next > now && next - now < 100000000ull) SDL_DelayNS(next - now);
            next = (next > now && next - now < 100000000ull ? next : now) + 16666667ull;
        }
    }
    menu_setup_mode(false);
    return true;
}

// --configure (runtime/main.c): the configuration program - <APP_CONFIG_NAME>.exe on Windows, the AppImage's
// and the Mac app's "Configure" action. The menu's settings alone in a 1280 x 800 window of its own: the
// same settings and settings.ini, no game (no live picture behind it), saved when closed. Tests:
// RECOMP_CONFIGURE_SHOT=<frame> build/configure.png, then closed; RECOMP_CONFIGURE_RESET_TEST=<frame> the Restore
// defaults question at that frame (build/configure_reset.png 30 frames on), answered Restore 10 later, the page after it
// (build/configure_after.png 30 on), then closed.
extern int g_tab_request_ext;  // (menu.mm: tests open a tab)
extern void menu_tabs_focus(bool first_tab);
extern "C" void configure_run(void) {
    g_configure = true;
    g_game = GAME_YOSHI;  // (no game is loaded here, and the menu's pages ask which: without it the Layout tab had no actions and crashed)
    settings_load();
    LOG("[configure] the configuration program (%s)\n", settings_current_file());
    opt_one_column = true;
    ui_window_init();
    SDL_Window *w = ui_window();
    SDL_SetWindowTitle(w, APP_CONFIG_NAME);
    g_config_result = 0;
    g_config = true;
    menu_setup_mode(true);
    if (getenv("RECOMP_MENU_TAB")) g_tab_request_ext = atoi(getenv("RECOMP_MENU_TAB"));
    pads_open();
    menu_tabs_focus(false);
    const char *shot_env = getenv("RECOMP_CONFIGURE_SHOT"), *reset_env = getenv("RECOMP_CONFIGURE_RESET_TEST");
    long shot = shot_env ? atol(shot_env) : -1, reset = reset_env ? atol(reset_env) : -1, frame = 0;
    int result = 0;
    while (!result) {
        SDL_Event e;
        while (SDL_PollEvent(&e)) {
            if (e.type == SDL_EVENT_QUIT) result = 2;
            else {
                pad_added(e);
                menu_handle_event(&e);
            }
        }
        {   // the display's refresh for Frame rate: Match display
            SDL_DisplayID d = SDL_GetDisplayForWindow(w);
            const SDL_DisplayMode *m = d ? SDL_GetCurrentDisplayMode(d) : NULL;
            if (m && m->refresh_rate > 0) g_display_hz = (int)(m->refresh_rate + 0.5f);
        }
        {   // (60 a second, sleeping between: a page)
            static uint64_t next;
            uint64_t now = SDL_GetTicksNS();
            if (next > now && next - now < 100000000ull) SDL_DelayNS(next - now);
            next = (next > now && next - now < 100000000ull ? next : now) + 16666667ull;
        }
        frame++;
        const char *pic = NULL;
        if (frame == shot) pic = "build/configure.png", result = 2;
        if (reset >= 0) {
            if (frame == reset) g_restore_dialog = 1;
            if (frame == reset + 30) pic = "build/configure_reset.png";
            if (frame == reset + 40) g_restore_auto = true;
            if (frame == reset + 70) pic = "build/configure_after.png", result = 2;
        }
        page_frame(w, pic);
        if (!result) result = g_config_result.exchange(0);
    }
    g_config = false;
    menu_setup_mode(false);
    settings_save();
    LOG("[configure] saved and closed\n");
    SDL_HideWindow(w);
}

// ---- An error's own window (owner 2026-12-25, build/maqueta-ventanas 10 and 11): this program started again by the one that
// failed (platform.h plat_error_window) as
//   --error-window <start | play | folder> <the reason, as the report says it; folder: which one> <the report's path or ""> [its arguments]
// SDL's software renderer, not Vulkan: the graphics driver may be what failed. false: no window could be shown.
// RECOMP_ERROR_SHOT=<file> (tests): its picture 30 frames in, then closed.
extern "C" void menu_soft_start(SDL_Renderer *r);  // (menu.mm)
extern "C" bool error_run(int argc, char **argv) {
    const char *kind = argc > 2 ? argv[2] : "start", *head = argc > 3 ? argv[3] : "", *report = argc > 4 ? argv[4] : "";
    settings_load();
    if (!SDL_Init(SDL_INIT_VIDEO)) return false;
    SDL_Window *w = SDL_CreateWindow(APP_NAME, 1280, 720, SDL_WINDOW_RESIZABLE | SDL_WINDOW_HIGH_PIXEL_DENSITY);
    SDL_Renderer *r = w ? SDL_CreateRenderer(w, "software") : NULL;
    if (w && !r) r = SDL_CreateRenderer(w, NULL);
    if (!r) { LOG("[error] no window: %s\n", SDL_GetError()); if (w) SDL_DestroyWindow(w); return false; }
    rt_window_icon(w);
    static std::string todo;
    g_err_play = !strcmp(kind, "play");
    g_err_title = g_err_play ? "The game closed because of an error" : "The game couldn't start";
    if (!strcmp(kind, "folder")) {
        g_err_what = "It can't write to its folder";
        todo = std::string(tr("Move it to a folder of yours, for example Documents, and try again.")) + "\n" + head;
        g_err_todo = todo.c_str();
    } else diagnostics_plain(head, &g_err_what, &g_err_todo);
    g_err_report = *report ? report : NULL;
    menu_soft_start(r);
    // (said here: not again at the next start - but with mods on, whose page then can leave them out)
    if (strcmp(kind, "folder") && !mods_in_use()) diagnostics_last_crash_seen();
    g_config_result = 0;
    g_config = true;
    menu_setup_mode(true);
    pads_open();
    const char *shot = getenv("RECOMP_ERROR_SHOT");
    int result = 0, idle = 0;
    for (long frame = 1; !result; frame++) {
        SDL_Event e;
        // (drawn for half a second after anything happens, then only four times a second: nothing moves here)
        bool any = idle > 30 ? SDL_WaitEventTimeout(&e, 250) : SDL_PollEvent(&e);
        for (; any; any = SDL_PollEvent(&e)) {
            idle = 0;
            if (e.type == SDL_EVENT_QUIT || e.type == SDL_EVENT_WINDOW_CLOSE_REQUESTED) result = 2;
            else pad_added(e), menu_handle_event(&e);
        }
        idle++;
        int pw, ph;
        SDL_GetWindowSizeInPixels(w, &pw, &ph);
        SDL_SetRenderDrawColor(r, 0, 0, 0, 255);
        SDL_RenderClear(r);
        menu_render(NULL, (uint32_t)pw, (uint32_t)ph);
        if (shot && frame == 30) {
            if (SDL_Surface *s = SDL_RenderReadPixels(r, NULL)) SDL_SavePNG(s, shot), SDL_DestroySurface(s);
            result = 2;
        }
        SDL_RenderPresent(r);
        if (!result) result = g_config_result.exchange(0);
        SDL_Delay(16);
    }
    SDL_HideWindow(w);
    if (result == 1) {  // (again, as it was started)
#ifdef _WIN32
        _putenv_s("RECOMP_LOG_APPEND", "");
#else
        unsetenv("RECOMP_LOG_APPEND");
#endif
        static char exe[4096];
        std::vector<char *> args;
        if (plat_exe_path(exe, sizeof exe)) {
            args.push_back(exe);
            for (int i = 5; i < argc; i++) args.push_back(argv[i]);
            args.push_back(NULL);
            SDL_Quit();
            plat_exec(args.data());
        }
    }
    return true;
}
