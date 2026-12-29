// Data root and shipped resources (runtime/paths.h).
#include <SDL3/SDL.h>
#include <dirent.h>
#include <errno.h>
#include <limits.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>
#ifdef _WIN32
#include <windows.h>
#endif

#include "gamelib.h"
#include "paths.h"
#include "platform.h"

static char g_root[1024], g_start[1024], g_exe_dir[1024];

#ifdef _WIN32
#define SEP "\\"
static bool is_link(const char *p) {  // symlink or junction
    DWORD a = GetFileAttributesA(p);
    return a != INVALID_FILE_ATTRIBUTES && (a & FILE_ATTRIBUTE_REPARSE_POINT);
}
static bool resolve(const char *p, char *out, size_t n) { return _fullpath(out, p, n) != NULL; }
#define path_eq(a, b) (_stricmp(a, b) == 0)
#else
#define SEP "/"
static bool is_link(const char *p) {
    struct stat st;
    return lstat(p, &st) == 0 && S_ISLNK(st.st_mode);
}
static bool resolve(const char *p, char *out, size_t n) {
    char buf[PATH_MAX];
    if (!realpath(p, buf)) return false;
    snprintf(out, n, "%s", buf);
    return true;
}
#define path_eq(a, b) (strcmp(a, b) == 0)
#endif

static bool is_dir(const char *p) {
    struct stat st;
    return stat(p, &st) == 0 && S_ISDIR(st.st_mode);
}

static bool is_dir_in(const char *dir, const char *rel) {
    char p[1100];
    snprintf(p, sizeof p, "%s" SEP "%s", dir, rel);
    return is_dir(p);
}

static bool exists(const char *p) {
    struct stat st;
    return stat(p, &st) == 0;
}

static void mkdirs(const char *path) {
    char p[1024];
    snprintf(p, sizeof p, "%s", path);
    for (char *c = p + 1; *c; c++)
        if (*c == '/' || *c == '\\') { char s = *c; *c = 0; mkdir(p, 0755); *c = s; }
    mkdir(p, 0755);
}

static bool writable(const char *dir) {
    char t[1100];
    snprintf(t, sizeof t, "%s" SEP ".write_test", dir);
    FILE *f = fopen(t, "wb");
    if (!f) return false;
    fclose(f);
    remove(t);
    return true;
}

void rt_fail(const char *msg, const char *folder) {
    fprintf(stderr, "%s\n", msg);
#ifndef __APPLE__
    plat_error_window("folder", folder, "");  // (only returns if it couldn't start)
#endif
#ifdef __linux__
    plat_error_box(msg);  // (never waits on a hung zenity: runtime/platform/linux.c)
#else
    SDL_ShowSimpleMessageBox(SDL_MESSAGEBOX_ERROR, RT_APP_NAME, msg, NULL);
#endif
    exit(1);
}

static bool g_dev;  // the data root is a source checkout (it has extracted/)
bool rt_dev_mode(void) { return g_dev; }

// Where the installer's "Install the game to" choice is kept (DATA_FOLDER_FILE): Windows next to the exe; Linux in
// $XDG_CONFIG_HOME/<APP_ID> (an AppImage's own folder is read-only), so the game can sit on another drive
// or a handheld PC's SD card. false: not kept on this OS (macOS).
#ifdef __linux__
// The folder the program sits in (portable data, owner 2026-12-09: whatever the app makes stays next to it): an AppImage's own
// folder - the file's, not its read-only mount - else the executable's. Usable before rt_paths_init.
bool rt_program_dir(char *out, size_t n) {
    char exe[1024];
    const char *ai = getenv("APPIMAGE");
    if (ai && *ai == '/') snprintf(out, n, "%s", ai);
    else if (plat_exe_path(exe, sizeof exe)) snprintf(out, n, "%s", exe);
    else return false;
    char *s = strrchr(out, '/');
    if (!s) return false;
    *s = 0;
    return out[0] != 0;
}
static bool program_dir_writable(char *out, size_t n) { return rt_program_dir(out, n) && writable(out); }
#endif
static bool data_folder_file(char *out, size_t n) {
#ifdef _WIN32
    return g_exe_dir[0] && (size_t)snprintf(out, n, "%s" SEP DATA_FOLDER_FILE, g_exe_dir) < n;
#elif defined(__linux__)
    char pd[1024];
    if (program_dir_writable(pd, sizeof pd)) return (size_t)snprintf(out, n, "%s/" DATA_FOLDER_FILE, pd) < n;  // (next to the program)
    const char *xdg = getenv("XDG_CONFIG_HOME"), *home = getenv("HOME");
    if (xdg && *xdg == '/') return (size_t)snprintf(out, n, "%s/" RT_LINUX_DIR "/" DATA_FOLDER_FILE, xdg) < n;
    if (!home || !*home) return false;
    return (size_t)snprintf(out, n, "%s/.config/" RT_LINUX_DIR "/" DATA_FOLDER_FILE, home) < n;
#else
    (void)out, (void)n;
    return false;
#endif
}
// The program's own folder may be renamed or moved with the game's inside it, or beside it: the file keeps the game's folder
// twice, whole (its first line, all that versions up to 0.1.1 read) and from the program's folder (its second).
static bool program_dir(char *out, size_t n) {
#ifdef __linux__
    return rt_program_dir(out, n);
#else
    return g_exe_dir[0] && (size_t)snprintf(out, n, "%s", g_exe_dir) < n;
#endif
}
static size_t parent_len(const char *p) {  // up to the last separator (0: none)
    size_t at = 0;
    for (size_t i = 0; p[i]; i++) if ((p[i] == '/' || p[i] == '\\') && p[i + 1]) at = i;
    return at;
}
static bool same_start(const char *a, const char *b, size_t n) {
#ifdef _WIN32
    return _strnicmp(a, b, n) == 0;
#else
    return strncmp(a, b, n) == 0;
#endif
}
static void from_program(const char *dir, char *out, size_t n) {  // "." / "game" / "../game"; "": neither in it nor beside it
    char pd[1024];
    out[0] = 0;
    if (!program_dir(pd, sizeof pd)) return;
    size_t l = strlen(pd), up = parent_len(pd);
    while (l > 1 && (pd[l - 1] == '/' || pd[l - 1] == '\\')) pd[--l] = 0;
    if (same_start(dir, pd, l) && !dir[l]) snprintf(out, n, ".");
    else if (same_start(dir, pd, l) && (dir[l] == '/' || dir[l] == '\\')) snprintf(out, n, "%s", dir + l + 1);
    else if (up && parent_len(dir) == up && same_start(dir, pd, up)) snprintf(out, n, "..%s", dir + up);
}
static void write_data_folder(const char *file, const char *dir, bool *ok) {
    char rel[1024];
    from_program(dir, rel, sizeof rel);
    FILE *f = fopen(file, "w");
    *ok = f != NULL;
    if (!f) return;
    fprintf(f, "%s\n", dir);
    if (rel[0]) fprintf(f, "%s\n", rel);
    *ok = fclose(f) == 0;
}
static void read_data_folder(char *named, size_t n) {
    char file[1100], whole[1024] = "", rel[1024] = "", pd[1024], c[4][1100] = {{0}};
    named[0] = 0;
    FILE *f = data_folder_file(file, sizeof file) ? fopen(file, "r") : NULL;
    if (!f) return;
    if (!fgets(whole, sizeof whole, f)) whole[0] = 0;
    if (!fgets(rel, sizeof rel, f)) rel[0] = 0;
    fclose(f);
    whole[strcspn(whole, "\r\n")] = 0, rel[strcspn(rel, "\r\n")] = 0;
    if (!whole[0]) return;
    int k = 0;
    if (program_dir(pd, sizeof pd)) {
        bool inside = rel[0] && strncmp(rel, "..", 2);
        if (!strcmp(rel, ".")) snprintf(c[k++], sizeof c[0], "%s", pd);
        else if (inside) snprintf(c[k++], sizeof c[0], "%s" SEP "%s", pd, rel);  // (a copy of the whole folder uses its own game)
        snprintf(c[k++], sizeof c[0], "%s", whole);
        size_t up = parent_len(pd), last = parent_len(whole);
        if (!inside && rel[0] && up) snprintf(c[k++], sizeof c[0], "%.*s%s", (int)up, pd, rel + 2);
        else if (!rel[0] && last) {  // (a file of 0.1.1 or before: the same name in the program's folder, or beside it)
            snprintf(c[k++], sizeof c[0], "%s%s", pd, whole + last);
            if (up) snprintf(c[k++], sizeof c[0], "%.*s%s", (int)up, pd, whole + last);
        }
    } else snprintf(c[k++], sizeof c[0], "%s", whole);
    for (int i = 0; i < k; i++) if (is_dir_in(c[i], "extracted")) { snprintf(named, n, "%s", c[i]); return; }
    for (int i = 0; i < k; i++) if (is_dir(c[i]) && (rel[0] || !strcmp(c[i], whole))) { snprintf(named, n, "%s", c[i]); return; }
    snprintf(named, n, "%s", whole);
}

bool rt_launcher_data_root(char *root, size_t n) {
    // the folder the installer was told to put the game in (data_folder_file), else the OS's usual place
    char named[1024];
    read_data_folder(named, sizeof named);
#ifdef _WIN32
    snprintf(root, n, "%s", named[0] ? named : g_exe_dir);
#elif defined(__linux__)
    // next to the program (portable); where it can't write: $XDG_DATA_HOME/<APP_ID>, ~/.local/share/...
    const char *xdg = getenv("XDG_DATA_HOME"), *home = getenv("HOME");
    char pd[1024];
    if (named[0]) snprintf(root, n, "%s", named);
    else if (program_dir_writable(pd, sizeof pd)) snprintf(root, n, "%s", pd);
    else if (xdg && *xdg == '/') snprintf(root, n, "%s/" RT_LINUX_DIR, xdg);
    else snprintf(root, n, "%s/.local/share/" RT_LINUX_DIR, home && *home ? home : "/tmp");
#else
    const char *home = getenv("HOME");
    snprintf(root, n, "%s/Library/Application Support/" RT_BUNDLE_ID, home && *home ? home : "/tmp");
#endif
    // Started by RecompLauncher (its recomplauncher.json): everything in the data folder it gives
    // (RECOMPLAUNCHER_DATA, <install>/recompdata), so the launcher moves, backs up and removes it with the game - unless
    // the game is already set up in its usual place (players who installed through the launcher before it passed
    // one): that stays where it is, nothing is moved.
    const char *rl = getenv("RECOMPLAUNCHER_DATA");
    if (!rl || !*rl) return false;
    char main_nso[1100];
    snprintf(main_nso, sizeof main_nso, "%s" SEP "extracted" SEP "exefs" SEP "main", root);
    FILE *f = fopen(main_nso, "rb");
    if (f) return fclose(f), false;
    snprintf(root, n, "%s", rl);
    return true;
}

static char g_cache[1100];
const char *rt_cache_dir(void) { return g_cache; }
const char *rt_cache_path(const char *path) {
    if (!path || strncmp(path, "cache", 5) || (path[5] && path[5] != '/') || !g_cache[0]) return path;
    static __thread char out[4][1400];
    static __thread int at;
    char *o = out[at = (at + 1) & 3];
    snprintf(o, sizeof out[0], "%s%s", g_cache, path + 5);
    return o;
}
static bool copy_file(const char *from, const char *to) {
    FILE *a = fopen(from, "rb"), *b = a ? fopen(to, "wb") : NULL;
    static char buf[1 << 20];
    bool ok = b != NULL;
    for (size_t n; ok && (n = fread(buf, 1, sizeof buf, a)) > 0;) ok = fwrite(buf, 1, n, b) == n;
    if (a) ok &= !ferror(a), fclose(a);
    if (b) ok &= fclose(b) == 0;
    return ok;
}
static bool is_cache(const char *dir) {  // one of ours, with something in it (the data root may be a folder with a "cache" of the player's)
    static const char *const ours[] = {"shaders.pack", "vk_pipelines.bin", "translations.bin", "graphics-pipelines.bin", "drawn_programs.bin",
                                       "prepare.log", "driver"};
    char p[1300];
    if (!is_dir(dir) || is_link(dir)) return false;
    for (size_t i = 0; i < sizeof ours / sizeof *ours; i++) {
        snprintf(p, sizeof p, "%s" SEP "%s", dir, ours[i]);
        if (exists(p)) return true;
    }
    return false;
}
static bool copy_tree(const char *from, const char *to, int depth) {  // every file whole, or false
    DIR *d = depth < 8 ? opendir(from) : NULL;
    if (!d) return false;
    mkdirs(to);
    bool ok = true;
    for (struct dirent *e; ok && (e = readdir(d));) {
        char a[2048], b[2048];
        if (!strcmp(e->d_name, ".") || !strcmp(e->d_name, "..")) continue;
        if ((size_t)snprintf(a, sizeof a, "%s" SEP "%s", from, e->d_name) >= sizeof a ||
            (size_t)snprintf(b, sizeof b, "%s" SEP "%s", to, e->d_name) >= sizeof b) { ok = false; break; }
        if (is_link(a)) continue;
        ok = is_dir(a) ? copy_tree(a, b, depth + 1) : copy_file(a, b);
    }
    closedir(d);
    return ok;
}
static bool move_cache(const char *from, const char *to) {  // (another disk: copied, and only then taken away)
    rmdir(to);  // (made empty by a start before)
    if (!exists(to) && rename(from, to) == 0) { fprintf(stderr, "[paths] shader cache moved from %s\n", from); return true; }
    if (exists(to)) return false;
    char part[1200];
    snprintf(part, sizeof part, "%s.part", to);
    if (is_dir(part) && !is_link(part)) plat_remove_tree(part);
    bool ok = copy_tree(from, part, 0) && rename(part, to) == 0;
    if (ok) plat_remove_tree(from);
    else if (is_dir(part)) plat_remove_tree(part);
    fprintf(stderr, ok ? "[paths] shader cache copied from %s, and taken away there\n" : "[paths] shader cache not moved: it stays in %s\n", from);
    return ok;
}
// The number the system drive's cache has: from the data root's path when it was first set up, then kept in the data root,
// so a folder renamed or moved finds its shaders.
#define CACHE_ID_FILE "cache-id.txt"
static unsigned cache_id(void) {
    char p[1100];
    unsigned id = 0;
    snprintf(p, sizeof p, "%s" SEP CACHE_ID_FILE, g_root);
    FILE *f = fopen(p, "r");
    if (f) {
        bool ok = fscanf(f, "%8x", &id) == 1;
        fclose(f);
        if (ok) return id;
    }
    uint64_t h = 0xcbf29ce484222325ull;
    for (const char *c = g_root; *c; c++) h = (h ^ (uint8_t)*c) * 0x100000001B3ull;
    id = (unsigned)(h ^ h >> 32);
    if (is_dir_in(g_root, "extracted") && (f = fopen(p, "w"))) fprintf(f, "%08x\n", id), fclose(f);
    return id;
}
static bool is_checkout(void) { return is_dir_in(g_root, "runtime" SEP "nvn"); }
static void portable_file(char *out, size_t n) { snprintf(out, n, "%s" SEP PORTABLE_FILE, g_root); }
bool rt_portable(void) {
    char p[1100];
    portable_file(p, sizeof p);
    return exists(p);
}
bool rt_portable_possible(void) { const char *given = getenv("RECOMP_CACHE_DIR"); return !(given && *given) && !is_checkout(); }
static bool g_may_move;  // (the game itself starting, not its helpers beside it: they use the cache where it is)
void rt_paths_may_move(void) { g_may_move = true; }
static void pick_cache(void);
bool rt_set_portable(bool on, bool now) {
    char p[1100];
    portable_file(p, sizeof p);
    if (on && !exists(p)) {
        FILE *f = fopen(p, "w");
        if (!f) return false;
        fprintf(f, "Portable mode: the shader cache is kept in this folder (cache). Without this file it is on the system drive.\n");
        if (fclose(f) != 0) return false;
    } else if (!on && exists(p) && remove(p) != 0) return false;
    if (now) pick_cache();
    return true;
}
static void pick_cache(void) {
    char here[1100], base[1100] = "";
    snprintf(here, sizeof here, "%s" SEP "cache", g_root);
    const char *given = getenv("RECOMP_CACHE_DIR"), *pid = getenv("RECOMP_WAIT_PID");
    if (given && *given) snprintf(g_cache, sizeof g_cache, "%s", given);
    // (a source checkout. Not g_dev: an AppImage on an SD card started by Steam in its own folder is that too)
    else if (is_checkout()) snprintf(g_cache, sizeof g_cache, "%s", here);
    else {
#ifdef _WIN32
        const char *local = getenv("LOCALAPPDATA");
        if (local && *local) snprintf(base, sizeof base, "%s\\" RT_APP_NAME "\\cache", local);
#elif defined(__linux__)
        const char *xdg = getenv("XDG_CACHE_HOME"), *home = getenv("HOME");
        if (xdg && *xdg == '/') snprintf(base, sizeof base, "%s/" RT_LINUX_DIR, xdg);
        else if (home && *home) snprintf(base, sizeof base, "%s/.cache/" RT_LINUX_DIR, home);
#endif
        bool portable = rt_portable();
        char system[1100] = "";
        if (base[0]) {
            if (!portable) mkdirs(base);
            if (is_dir(base) && writable(base)) snprintf(system, sizeof system, "%.1050s" SEP "%08x", base, cache_id());
        }
        const char *want = portable || !system[0] ? here : system, *other = portable ? system : here;
        // (a restart whose old process still ends: its files are open, at the next start then)
        bool move = g_may_move && !(pid && *pid);
        if (want != other && other[0] && !is_cache(want) && is_cache(other) && !(move && move_cache(other, want))) want = other;
        snprintf(g_cache, sizeof g_cache, "%s", want);
    }
    mkdirs(g_cache);
#ifdef __linux__
    {   // the GPU driver's own shader caches too (by default under ~/.cache and ~/.nv): with the rest
        static const char *const names[] = {"__GL_SHADER_DISK_CACHE_PATH", "MESA_SHADER_CACHE_DIR", "CUDA_CACHE_PATH"};  // (NVIDIA; Mesa: AMD, Intel)
        static bool ours[3];
        char d[1200];
        snprintf(d, sizeof d, "%s/driver", g_cache);
        mkdirs(d);
        for (int i = 0; i < 3; i++) if (ours[i] || !getenv(names[i])) setenv(names[i], d, 1), ours[i] = true;
    }
#endif
    fprintf(stderr, "[paths] shader cache: %s%s\n", g_cache, rt_portable() ? " (portable mode)" : "");
}

void rt_paths_program(void) {
    if (!getcwd(g_start, sizeof g_start)) g_start[0] = 0;
    if (plat_exe_path(g_exe_dir, sizeof g_exe_dir)) {
        char *s = strrchr(g_exe_dir, '/'), *b = strrchr(g_exe_dir, '\\');
        if (b > s) s = b;
        if (s) *s = 0;
    }
}

void rt_paths_init(void) {
    rt_paths_program();
    char root[1024];
    bool named_root = false;
    const char *env = getenv("RECOMP_DATA_ROOT");
    if (env && *env) snprintf(root, sizeof root, "%s", env);
    else if (is_dir("extracted")) snprintf(root, sizeof root, "%s", g_start), g_dev = true;  // dev / portable: as before
    else if (g_exe_dir[0] && is_dir_in(g_exe_dir, ".." SEP "extracted"))  // build/<APP_EXE>.exe from a shortcut
        snprintf(root, sizeof root, "%s" SEP "..", g_exe_dir), g_dev = true;
    else {
        const char *rl = getenv("RECOMPLAUNCHER_DATA");
        if (!rt_launcher_data_root(root, sizeof root) && rl && *rl)
            fprintf(stderr, "[paths] RecompLauncher: the game is set up in %s: kept there\n", root);
        named_root = true;
    }
    mkdirs(root);
    char msg[1400];
    if (!is_dir(root) || !writable(root) || chdir(root) != 0) {
#ifdef _WIN32
        snprintf(msg, sizeof msg, RT_APP_NAME " can't write to its folder:\n%s\n\nIt keeps game files, saves and caches "
                 "next to the program. Move its folder somewhere you can write to (e.g. Documents or "
                 "Desktop, not Program Files) and start it again.", root);
#else
        snprintf(msg, sizeof msg, RT_APP_NAME " can't write to its data folder:\n%s", root);
#endif
        rt_fail(msg, root);
    }
    if (!getcwd(g_root, sizeof g_root)) snprintf(g_root, sizeof g_root, "%s", root);
    {   // the chosen folder's file as it should be now: moved since, or written by 0.1.1 (only its first line)
        char file[1100], was[2100] = "", rel[1024], is[2100];
        FILE *f = named_root && g_may_move && data_folder_file(file, sizeof file) ? fopen(file, "r") : NULL;
        if (f) {
            size_t n = fread(was, 1, sizeof was - 1, f);
            was[n] = 0, fclose(f);
            from_program(g_root, rel, sizeof rel);
            snprintf(is, sizeof is, "%s\n%s%s", g_root, rel, rel[0] ? "\n" : "");
            bool ok = true;
            if (is_dir_in(g_root, "extracted") && strcmp(was, is)) write_data_folder(file, g_root, &ok);
        }
    }
    pick_cache();
    fprintf(stderr, "[paths] data: %s\n", g_root);
}

const char *rt_data_root(void) { return g_root; }

bool rt_set_data_root(const char *dir) {
    char cur[1024];
    if (!getcwd(cur, sizeof cur)) return false;
    mkdirs(dir);
    if (!is_dir(dir) || !writable(dir) || chdir(dir) != 0) return false;
    char now[1024];
    if (!getcwd(now, sizeof now)) { if (chdir(cur)) {} return false; }
    char file[1100];
    if (data_folder_file(file, sizeof file)) {
#ifdef _WIN32
        bool usual = strcmp(now, g_exe_dir) == 0;  // (back to the program's own folder)
#else
        bool usual = false;
#endif
        if (usual) {
            remove(file);
        } else {
            char dir[1100];
            snprintf(dir, sizeof dir, "%s", file);
            char *s = strrchr(dir, '/'), *b = strrchr(dir, '\\');
            if (b > s) s = b;
            if (s) *s = 0, mkdirs(dir);
            bool ok;
            write_data_folder(file, now, &ok);
            if (!ok) { if (chdir(cur)) {} return false; }
        }
    }
    snprintf(g_root, sizeof g_root, "%s", now);
    g_dev = false;
    pick_cache();
    fprintf(stderr, "[paths] data: %s (chosen in the installer)\n", g_root);
    return true;
}

bool rt_resource(const char *name, const char *dev_rel, char *out, size_t n) {
    char c[4][1100] = {{0}};
    if (name) {
        snprintf(c[0], sizeof c[0], "%s" SEP "%s", g_exe_dir, name);
        snprintf(c[1], sizeof c[1], "%s" SEP ".." SEP "Resources" SEP "%s", g_exe_dir, name);  // .app/Contents/Resources
    }
    if (dev_rel) {
        snprintf(c[2], sizeof c[2], "%s" SEP "%s", g_start, dev_rel);
        snprintf(c[3], sizeof c[3], "%s" SEP ".." SEP "%s", g_exe_dir, dev_rel);  // build/<APP_EXE> -> repo root
    }
    for (int i = 0; i < 4; i++)
        if (c[i][0] && exists(c[i])) return (size_t)snprintf(out, n, "%s", c[i]) < n;  // (as is: a venv python must stay a link)
    return false;
}

// ---- game files
// What the setup (runtime/ui/launcher.mm) creates in extracted/, plus what older versions' extraction and manual
// extractions left there (never read at run time).
static const char *const GAME_FILES[] = {"exefs", "romfs", "romfs.bin", GAMELIB_NAME, GAMELIB_NAME ".id", ".gamebuild",
                                         ".gamecache", ".gamecache.new",  // (gamebuild.c: compiled files kept between builds)
                                         ".extract", "extract.log", "xci_secure", "nso_raw", "update_pfs", ".DS_Store"};

// game_dir must be <data root>/extracted, a real folder (a dev worktree's symlinked extracted/ is refused)
static bool game_dir_ok(const char *game_dir) {
    char want[1100], got[1100];
    snprintf(want, sizeof want, "%s" SEP "extracted", g_root);
    if (!g_root[0] || is_link(game_dir) || !resolve(game_dir, got, sizeof got)) return false;
    return path_eq(want, got);
}

bool rt_remove_game_file(const char *game_dir, const char *name) {
    bool known = false;
    for (size_t i = 0; i < sizeof GAME_FILES / sizeof *GAME_FILES; i++) known |= !strcmp(name, GAME_FILES[i]);
    if (!known || !game_dir_ok(game_dir)) {
        fprintf(stderr, "[paths] refusing to delete %s/%s (not app-created game files in the data root)\n", game_dir, name);
        return false;
    }
    char p[1100];
    snprintf(p, sizeof p, "%s" SEP "%s", game_dir, name);
    if (!exists(p) && !is_link(p)) return true;
    if (is_link(p)) {
        fprintf(stderr, "[paths] refusing to delete %s (a link)\n", p);
        return false;
    }
    return is_dir(p) ? plat_remove_tree(p) : remove(p) == 0;  // (plat_remove_tree doesn't follow links inside)
}

bool rt_remove_game_files(const char *game_dir) {
    if (!game_dir_ok(game_dir)) {
        fprintf(stderr, "[paths] refusing to delete game files in %s (not <data root>/extracted)\n", game_dir);
        return false;
    }
    bool ok = true;
    // (not the compiled files kept between builds: a setup run again - RecompLauncher's setup step after an update -
    // copies the same game files, and each kept object is only used for the same source; gamebuild.c drops them itself
    // after a build that failed)
    for (size_t i = 0; i < sizeof GAME_FILES / sizeof *GAME_FILES; i++)
        if (strncmp(GAME_FILES[i], ".gamecache", 10)) ok &= rt_remove_game_file(game_dir, GAME_FILES[i]);
    rmdir(game_dir);  // only if empty: anything else in there stays
    return ok;
}

static unsigned long long tree_size(const char *p) {
    struct stat st;
    if (is_link(p) || stat(p, &st) != 0) return 0;
    if (!S_ISDIR(st.st_mode)) return (unsigned long long)st.st_size;
    unsigned long long n = 0;
    DIR *d = opendir(p);
    if (d) {
        struct dirent *e;
        while ((e = readdir(d))) {
            if (!strcmp(e->d_name, ".") || !strcmp(e->d_name, "..")) continue;
            char c[2048];
            snprintf(c, sizeof c, "%s" SEP "%s", p, e->d_name);
            n += tree_size(c);
        }
        closedir(d);
    }
    return n;
}

unsigned long long rt_game_files_size(const char *game_dir) {
    unsigned long long n = 0;
    char p[1100];
    for (size_t i = 0; i < sizeof GAME_FILES / sizeof *GAME_FILES; i++) {
        snprintf(p, sizeof p, "%s" SEP "%s", game_dir, GAME_FILES[i]);
        n += tree_size(p);
    }
    return n;
}

// Window / Dock icon: icon.png shipped next to the exe or in the .app (a source build: docs/icon).
void rt_window_icon(SDL_Window *w) {
    char p[1100];
    if (!rt_resource("icon.png", "docs/icon/icon_512.png", p, sizeof p)) return;
    SDL_Surface *s = SDL_LoadPNG(p);
    if (s) SDL_SetWindowIcon(w, s), SDL_DestroySurface(s);
}
