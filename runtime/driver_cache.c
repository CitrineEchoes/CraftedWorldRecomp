// NVIDIA's own shader cache and the shader preparation (runtime/driver_cache.h).
#ifndef __APPLE__
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>
#ifdef __linux__
#include <linux/fs.h>
#include <sys/ioctl.h>
#else
#include <windows.h>
#endif

#include <pthread.h>
#include <SDL3/SDL.h>
#include "driver_cache.h"
#include "paths.h"
#include "platform.h"
#include "rt.h"

#ifdef __linux__
#define DIR_VAR "__GL_SHADER_DISK_CACHE_PATH"
#define PREP_DIR "recomp-prep"  // in the driver's folder: the same disk, so moving is a rename
#endif
enum { P = 1500, RESCUE_MIN = 64 << 20, GROWN_MIN = 32 << 20 };

static long long size_of(const char *p) {
    struct stat st;
    return stat(p, &st) == 0 && S_ISREG(st.st_mode) ? (long long)st.st_size : -1;
}
// Another process has it (the driver holds a write lock on both files while it is loaded). Only before this process has
// loaded the driver: closing a file drops this process's own locks on it.
#ifdef _WIN32
static bool in_use(const char *p) {  // (opened for us alone: refused while any other process has it open)
    HANDLE h = CreateFileA(p, GENERIC_READ | GENERIC_WRITE | DELETE, 0, NULL, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL);
    if (h == INVALID_HANDLE_VALUE) return GetLastError() != ERROR_FILE_NOT_FOUND;
    CloseHandle(h);
    return false;
}
#else
static bool in_use(const char *p) {
    int fd = open(p, O_RDWR | O_CLOEXEC);
    if (fd < 0) return errno != ENOENT;
    struct flock l = {.l_type = F_WRLCK, .l_whence = SEEK_SET};
    bool used = fcntl(fd, F_GETLK, &l) != 0 || l.l_type != F_UNLCK;
    close(fd);
    return used;
}
#endif
static bool move_file(const char *from, const char *to) {
#ifdef _WIN32
    return MoveFileExA(from, to, MOVEFILE_REPLACE_EXISTING);
#else
    return rename(from, to) == 0;
#endif
}
static void with_ext(char out[P + 8], const char *stem, const char *ext) { snprintf(out, P + 8, "%s.%s", stem, ext); }
static bool pair_free(const char *stem) {
    char t[P + 8], b[P + 8];
    with_ext(t, stem, "toc"), with_ext(b, stem, "bin");
    return !in_use(t) && !in_use(b);
}

// The pair `from` (.toc: the index, .bin: the data) in the place of `to`. The old index goes first: whatever stops this
// halfway, no index is left beside another's data (without one the driver starts that file again).
static bool pair_move(const char *from, const char *to) {
    char ft[P + 8], fb[P + 8], tt[P + 8], tb[P + 8];
    with_ext(ft, from, "toc"), with_ext(fb, from, "bin"), with_ext(tt, to, "toc"), with_ext(tb, to, "bin");
    if (size_of(ft) < 0) return false;
    if (size_of(fb) >= 0) {
        if (unlink(tt) != 0 && errno != ENOENT) return false;
        if (!move_file(fb, tb)) return false;
    } else if (size_of(tt) >= 0 || size_of(tb) < 0) return false;  // (not one stopped between the two renames)
    return move_file(ft, tt);
}

#ifdef __linux__
static bool copy_file(const char *from, const char *to) {
    int a = open(from, O_RDONLY | O_CLOEXEC), b = a < 0 ? -1 : open(to, O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0644);
    bool ok = b >= 0;
    if (ok && ioctl(b, FICLONE, a) != 0) {  // (a file system that shares the blocks: at once)
        static char buf[1 << 20];
        ssize_t n = 0;
        while (ok && (n = read(a, buf, sizeof buf)) > 0) ok = write(b, buf, (size_t)n) == n;
        ok = ok && n == 0;
    }
    if (a >= 0) close(a);
    if (b >= 0 && close(b) != 0) ok = false;
    return ok;
}
#endif

// fn(folder of pairs, its path below GLCache, stem) for each index in <dir>/GLCache/<a>/<b>/<stem>.toc
typedef void (*PairFn)(const char *folder, const char *below, const char *stem, void *arg);
static void each_pair(const char *dir, PairFn fn, void *arg) {
    char top[P], sub[P], leaf[P], below[P];
    snprintf(top, sizeof top, "%.1200s/GLCache", dir);
    DIR *d = opendir(top);
    for (struct dirent *e; d && (e = readdir(d));) {
        if (e->d_name[0] == '.' || strlen(e->d_name) > 64) continue;
        snprintf(sub, sizeof sub, "%.1300s/%.64s", top, e->d_name);
        DIR *d2 = opendir(sub);
        for (struct dirent *e2; d2 && (e2 = readdir(d2));) {
            if (e2->d_name[0] == '.' || strlen(e2->d_name) > 64) continue;
            snprintf(leaf, sizeof leaf, "%.1400s/%.64s", sub, e2->d_name);
            snprintf(below, sizeof below, "%.64s/%.64s", e->d_name, e2->d_name);
            char names[32][72];  // (listed first: fn renames in the folder)
            int n = 0;
            DIR *d3 = opendir(leaf);
            for (struct dirent *f; d3 && n < 32 && (f = readdir(d3));) {
                size_t l = strlen(f->d_name);
                if (l > 4 && l < 72 && !strcmp(f->d_name + l - 4, ".toc")) snprintf(names[n++], 72, "%.*s", (int)(l - 4), f->d_name);
            }
            if (d3) closedir(d3);
            for (int i = 0; i < n; i++) fn(leaf, below, names[i], arg);
        }
        if (d2) closedir(d2);
    }
    if (d) closedir(d);
}

#ifdef __linux__
static const char *driver_dir(void) {
    const char *d = getenv(DIR_VAR);
    return d && *d == '/' && strlen(d) < 1024 ? d : NULL;
}
static void prep_dir(char out[P], const char *d) { snprintf(out, P, "%.1100s/" PREP_DIR, d); }

static void make_dirs(const char *root, const char *below) {  // <root>/GLCache/<a>/<b>
    char p[P];
    snprintf(p, sizeof p, "%.1200s/GLCache/%.140s", root, below);
    for (char *c = p + 1; *c; c++) if (*c == '/') { *c = 0; mkdir(p, 0755); *c = '/'; }
    mkdir(p, 0755);
}

// ---- the preparation's process
static void take_copy(const char *folder, const char *below, const char *stem, void *arg) {
    const char *prep = arg;
    char from[P], to[P], f[P + 8], t[P + 8];
    make_dirs(prep, below);
    snprintf(from, sizeof from, "%.1400s/%.72s", folder, stem);
    snprintf(to, sizeof to, "%.1200s/GLCache/%.140s/%.72s", prep, below, stem);
    // (the index before the data: the game's process may be adding to them, and what an index names is there already)
    with_ext(f, from, "toc"), with_ext(t, to, "toc");
    bool ok = copy_file(f, t);
    if (ok) { with_ext(f, from, "bin"), with_ext(t, to, "bin"); ok = copy_file(f, t); }
    if (!ok) { unlink(t); with_ext(t, to, "toc"); unlink(t); }  // (no room: made anew)
}
void rt_driver_cache_prep_child(void) {
    const char *d = driver_dir();
    char prep[P], ours[P];
    struct stat st;
    if (!d) return;
    prep_dir(prep, d);
    if (stat(prep, &st) != 0) {
        if (mkdir(prep, 0755) != 0) { LOG("[drivercache] no folder for the preparation (%s): the driver's usual one\n", strerror(errno)); return; }
        // what is there already isn't compiled again (only in our own folder: another may hold other programs')
        snprintf(ours, sizeof ours, "%.1100s/driver", rt_cache_dir());
        if (!strcmp(ours, d)) each_pair(d, take_copy, prep);
    }
    setenv(DIR_VAR, prep, 1);
    LOG("[drivercache] the preparation's own folder: %s\n", prep);
}

// ---- the game's process
typedef struct { const char *dir; int moved, used, failed; } Adopt;
static void adopt_pair(const char *folder, const char *below, const char *stem, void *arg) {
    Adopt *a = arg;
    char from[P], to[P], b[P + 8];
    snprintf(from, sizeof from, "%.1400s/%.72s", folder, stem);
    snprintf(to, sizeof to, "%.1200s/GLCache/%.140s/%.72s", a->dir, below, stem);
    if (!pair_free(from) || !pair_free(to)) { a->used++; return; }
    make_dirs(a->dir, below);
    with_ext(b, from, "bin");
    long long mb = size_of(b) >> 20;
    if (pair_move(from, to)) { a->moved++; LOG("[drivercache] the prepared shaders in place: %s, %lld MB\n", stem, mb); }
    else a->failed++;
}
// Until 0.1.1 the preparation ran beside the game's process, which has the driver loaded and its file locked: the driver
// gave the preparation the next name (<name> + 1), which no game start ever opens.
static void rescue_pair(const char *folder, const char *below, const char *stem, void *arg) {
    (void)below;
    Adopt *a = arg;
    char *end, next[P], own[P], b[P + 8], t[P + 8];
    if (strlen(stem) != 16) return;
    unsigned long long v = strtoull(stem, &end, 16);
    if (*end || v == ~0ull) return;
    snprintf(own, sizeof own, "%.1400s/%.72s", folder, stem);
    snprintf(next, sizeof next, "%.1400s/%016llx", folder, v + 1);
    with_ext(b, next, "bin"), with_ext(t, own, "bin");
    long long n = size_of(b), o = size_of(t);
    if (n < RESCUE_MIN || o < 0 || n < 2 * o) return;
    if (!pair_free(own) || !pair_free(next)) { a->used++; return; }
    if (pair_move(next, own)) { a->moved++; LOG("[drivercache] shaders prepared by an earlier version, now found: %s, %lld MB\n", stem, n >> 20); }
    else a->failed++;
}
static bool remove_empty(const char *dir, int depth) {  // (folders only: a file left keeps its own)
    DIR *d = depth < 5 ? opendir(dir) : NULL;
    if (!d) return false;
    for (struct dirent *e; (e = readdir(d));) {
        char p[P];
        if (!strcmp(e->d_name, ".") || !strcmp(e->d_name, "..")) continue;
        snprintf(p, sizeof p, "%.1200s/%.255s", dir, e->d_name);
        remove_empty(p, depth + 1);
    }
    closedir(d);
    return rmdir(dir) == 0;
}
void rt_driver_cache_adopt(void) {
    const char *d = driver_dir();
    char prep[P];
    struct stat st;
    if (!d) return;
    prep_dir(prep, d);
    Adopt a = {.dir = d};
    if (stat(prep, &st) == 0) {
        each_pair(prep, adopt_pair, &a);
        if (!a.used && !a.failed) remove_empty(prep, 0);
    }
    if (!a.moved) each_pair(d, rescue_pair, &a);
    if (a.used) LOG("[drivercache] prepared shaders left for the next start: another process has the driver's files\n");
    if (a.failed) LOG("[drivercache] prepared shaders not moved into place: %s\n", strerror(errno));
}

static void count_pair(const char *folder, const char *below, const char *stem, void *arg) {
    (void)folder, (void)below, (void)stem;
    ++*(int *)arg;
}
bool rt_driver_cache_waiting(void) {
    const char *d = driver_dir();
    char prep[P];
    int n = 0;
    if (!d) return false;
    prep_dir(prep, d);
    each_pair(prep, count_pair, &n);
    return n > 0;
}
void rt_driver_cache_prep_begin(void) {}
void rt_driver_cache_prep_end(void) {}

#else  // Windows
// The driver has its cache in the user's own folder, for every program, and no folder can be given to it. So the file the
// preparation got is the one that grew meanwhile: its name is kept (cache/driver-pair.txt) and at the next start it goes in
// the place of the one before it, which is what a game started alone opens. (The game started again right after a
// preparation finds it already: the process waiting for it, plat_exec, still has the other.)
// RECOMP_DRIVER_CACHE_DIR: the folder with GLCache in it (tests under Proton, where the driver is Linux's).
#define NOTE "driver-pair.txt"
typedef struct { char stem[P]; long long size; } Seen;
static Seen g_seen[64];
static int g_seen_n = -1;

static void all_pairs(PairFn fn, void *arg) {
    static const char *const under[] = {"NVIDIA", "..\\LocalLow\\NVIDIA\\PerDriverVersion"};
    const char *test = getenv("RECOMP_DRIVER_CACHE_DIR"), *local = getenv("LOCALAPPDATA");
    if (test && *test) { each_pair(test, fn, arg); return; }
    for (int i = 0; local && *local && i < 2; i++) {
        char d[P];
        snprintf(d, sizeof d, "%.1000s\\%s", local, under[i]);
        each_pair(d, fn, arg);
    }
}
static void note_path(char out[P]) { snprintf(out, P, "%.1100s/" NOTE, rt_cache_dir()); }
// The file the game opens, among every program's: what was put in place last (rt_shader_files_warm)
static void own_path(char out[P]) { snprintf(out, P, "%.1100s/driver-file.txt", rt_cache_dir()); }
static void own_note(const char *stem) {
    char n[P];
    own_path(n);
    FILE *f = fopen(n, "w");
    if (f) fprintf(f, "%s\n", stem), fclose(f);
}
static void see_pair(const char *folder, const char *below, const char *stem, void *arg) {
    (void)below, (void)arg;
    if (g_seen_n >= 64) return;
    Seen *e = &g_seen[g_seen_n++];
    char b[P + 8];
    snprintf(e->stem, sizeof e->stem, "%.1400s/%.72s", folder, stem);
    with_ext(b, e->stem, "bin");
    e->size = size_of(b);
}
static void grown_pair(const char *folder, const char *below, const char *stem, void *arg) {
    (void)below;
    Seen *best = arg;
    char p[P], b[P + 8];
    snprintf(p, sizeof p, "%.1400s/%.72s", folder, stem);
    with_ext(b, p, "bin");
    long long was = 0, now = size_of(b);
    for (int i = 0; i < g_seen_n; i++) if (!strcmp(g_seen[i].stem, p)) was = g_seen[i].size;
    if (now >= GROWN_MIN && now - was > best->size) best->size = now - was, snprintf(best->stem, sizeof best->stem, "%s", p);
}
void rt_driver_cache_prep_begin(void) {
    g_seen_n = 0;
    all_pairs(see_pair, NULL);
}
void rt_driver_cache_prep_end(void) {
    if (g_seen_n < 0) return;
    Seen best = {.size = 0};  // (any growth: a second preparation may add little to a full file)
    all_pairs(grown_pair, &best);
    g_seen_n = -1;
    if (!best.stem[0]) return;
    char n[P];
    note_path(n);
    FILE *f = fopen(n, "w");
    if (!f) return;
    fprintf(f, "%s\n", best.stem);
    fclose(f);
    LOG("[drivercache] the preparation's file: %s, %lld MB more\n", best.stem, best.size >> 20);
}
bool rt_driver_cache_waiting(void) {
    char n[P];
    note_path(n);
    return size_of(n) > 0;
}
void rt_driver_cache_prep_child(void) {}
void rt_driver_cache_adopt(void) {
    char n[P], from[P] = "", to[P], b[P + 8];
    note_path(n);
    FILE *f = fopen(n, "r");
    if (!f) return;
    if (!fgets(from, sizeof from, f)) from[0] = 0;
    fclose(f);
    from[strcspn(from, "\r\n")] = 0;
    char *name = strrchr(from, '/'), *end;
    unsigned long long v = name && strlen(name + 1) == 16 ? strtoull(name + 1, &end, 16) : 0;
    if (!v || *end) { remove(n); return; }
    snprintf(to, sizeof to, "%.*s/%016llx", (int)(name - from), from, v - 1);
    with_ext(b, to, "bin");
    if (size_of(b) < 0) { own_note(from); remove(n); return; }  // (nothing before it: it is the one the game opens)
    with_ext(b, from, "bin");
    long long mb = size_of(b) >> 20;
    if (mb < 0) { remove(n); return; }
    if (!pair_free(from) || !pair_free(to)) {
        LOG("[drivercache] prepared shaders left for the next start: another process has the driver's files\n");
        return;
    }
    if (pair_move(from, to)) {
        LOG("[drivercache] the prepared shaders in place: %016llx, %lld MB\n", v - 1, mb);
        own_note(to);
        remove(n);
    } else LOG("[drivercache] prepared shaders not moved into place: error %lu (tried again at the next start)\n", GetLastError());
}
#endif

// ---- the prepared shaders in memory (rt_shader_files_warm)
typedef struct { uint64_t left, read; int files; } Warm;
static void warm_file(const char *path, Warm *w) {
    enum { STEP = 1 << 20 };
    static char buf[STEP];
    uint64_t n = 0;
#ifdef _WIN32
    HANDLE h = CreateFileA(path, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, NULL, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL);
    if (h == INVALID_HANDLE_VALUE) return;
    for (DWORD got; w->left >= STEP && ReadFile(h, buf, STEP, &got, NULL) && got; n += got, w->left -= got) SDL_DelayNS(500000);
    CloseHandle(h);
#else
    // Never closed: closing it would drop the locks the driver, in this same process, holds on its file (as in_use says)
    int fd = open(path, O_RDONLY | O_CLOEXEC);
    if (fd < 0) return;
    for (ssize_t got; w->left >= STEP && (got = pread(fd, buf, STEP, (off_t)n)) > 0; n += (uint64_t)got, w->left -= (uint64_t)got) SDL_DelayNS(500000);
#endif
    if (n) w->read += n, w->files++;
}
#ifdef __linux__
static void warm_pair(const char *folder, const char *below, const char *stem, void *arg) {
    (void)below;
    char p[P], f[P + 8];
    snprintf(p, sizeof p, "%.1400s/%.72s", folder, stem);
    with_ext(f, p, "toc"), warm_file(f, arg);
    with_ext(f, p, "bin"), warm_file(f, arg);
}
static void warm_driver(Warm *w) {
    const char *d = driver_dir();
    char ours[P];
    snprintf(ours, sizeof ours, "%.1100s/driver", rt_cache_dir());
    if (d && !strcmp(ours, d)) each_pair(d, warm_pair, w);  // (only our own folder: another holds other programs' too)
}
#else
static void warm_driver(Warm *w) {
    char n[P], stem[P] = "", b[P + 8];
    own_path(n);
    FILE *f = fopen(n, "r");
    if (!f) return;
    if (!fgets(stem, sizeof stem, f)) stem[0] = 0;
    fclose(f);
    stem[strcspn(stem, "\r\n")] = 0;
    if (!stem[0]) return;
    with_ext(b, stem, "toc"), warm_file(b, w);
    with_ext(b, stem, "bin"), warm_file(b, w);
}
#endif
static void *warm_thread(void *arg) {
    (void)arg;
    SDL_SetCurrentThreadPriority(SDL_THREAD_PRIORITY_LOW);
    uint64_t t0 = SDL_GetTicksNS(), ram = plat_available_ram();
    Warm w = {.left = ram ? ram / 4 : 1ull << 30};
    warm_driver(&w);
    char pack[P];
    snprintf(pack, sizeof pack, "%.1100s/shaders.pack", rt_cache_dir());
    warm_file(pack, &w);
    LOG("[drivercache] prepared shaders read into memory: %llu MB of %d files in %.1f s\n", (unsigned long long)(w.read >> 20), w.files,
        (double)(SDL_GetTicksNS() - t0) / 1e9);
    return NULL;
}
void rt_shader_files_warm(void) {
    const char *e = getenv("RECOMP_WARM_SHADER_FILES");
    pthread_t t;
    if (!(e && !atoi(e)) && pthread_create(&t, NULL, warm_thread, NULL) == 0) pthread_detach(t);
}
#endif
