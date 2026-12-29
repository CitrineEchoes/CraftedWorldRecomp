// The player's mods: see mods.h.
#include "mods.h"
#include <ctype.h>
#include <dirent.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include <unistd.h>
#include "platform.h"
#include "rt.h"

#define DIR_MODS "mods"
#define OFF_LIST DIR_MODS "/disabled.txt"
enum { MOST_FILES = 200, DEEP = 32, FIND = 4 };  // (each file stays open: Windows' C library has room for 512)

typedef struct { char *host, *path; } Found;  // (path: under romfs; NULL: a .pak on its own)
typedef struct { Mod m; Found *f; int nf; bool paks_only; } Entry;
typedef struct { Entry *e; int n; } List;
static List g_menu, g_start;  // (the menu's; the one the game started with: read by the game's threads, not by the menu's scans)
static bool g_skip;           // (mods_skip)
static atomic_bool g_known;   // (g_start is the running game's)

static char *join(const char *a, const char *b) {
    size_t n = strlen(a) + strlen(b) + 2;
    char *p = malloc(n);
    snprintf(p, n, "%s%s%s", a, *a ? "/" : "", b);
    return p;
}
static bool ends(const char *s, const char *with) {
    size_t n = strlen(s), k = strlen(with);
    return n >= k && !strcasecmp(s + n - k, with);
}
static int by_name(const void *a, const void *b) {
    const char *x = *(char *const *)a, *y = *(char *const *)b;
    int c = strcasecmp(x, y);
    return c ? c : strcmp(x, y);
}
// The names in a folder, sorted, without hidden ones -> how many
static int names_in(const char *dir, char ***out) {
    int n = 0, cap = 0;
    *out = NULL;
    DIR *d = opendir(dir);
    if (!d) return 0;
    for (struct dirent *e; (e = readdir(d));) {
        if (e->d_name[0] == '.') continue;
        if (n == cap) *out = realloc(*out, sizeof **out * (size_t)(cap = cap ? cap * 2 : 16));
        (*out)[n++] = strdup(e->d_name);
    }
    closedir(d);
    if (n) qsort(*out, (size_t)n, sizeof **out, by_name);
    return n;
}
static int kind_of(const char *p) {  // 1 a folder, 2 a file with something in it, 0 neither
    struct stat st;
    if (stat(p, &st)) return 0;
    return S_ISDIR(st.st_mode) ? 1 : S_ISREG(st.st_mode) && st.st_size > 0 ? 2 : 0;
}

// ---- a .pak of Unreal 4: the last 45 bytes (is the index encrypted, magic, version, where the index is, its size, SHA-1), the index
// (mount point, count, then for each file its name and entry). This game reads versions 1 to 4; another one stops it.
#define PAK_MAGIC 0x5A6F12E1u
static uint32_t u32(const uint8_t *p) { return p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24; }
static uint64_t u64(const uint8_t *p) { return u32(p) | (uint64_t)u32(p + 4) << 32; }
static bool pak_name(const uint8_t *d, uint64_t n, uint64_t *q, char *out, size_t size) {
    if (n - *q < 4) return false;
    int32_t l = (int32_t)u32(d + *q);
    uint64_t len = l < 0 ? 2 * (uint64_t)(-(int64_t)l) : (uint64_t)l;
    *q += 4;
    if (len > n - *q || len > 8192) return false;
    size_t k = 0;
    for (uint64_t i = 0; i < len && k + 1 < size; i += l < 0 ? 2 : 1) if (d[*q + i]) out[k++] = (char)d[*q + i];
    out[k] = 0;
    *q += len;
    return true;
}
static void note_language(Mod *m, const char *name) {  // ".../Localization/Game/<language>/Game.locres"
    const char *l = strstr(name, "/Localization/"), *end = strrchr(name, '/');
    if (!l || !end || !ends(name, ".locres")) return;
    const char *from = end;
    while (from > l && from[-1] != '/') from--;
    char code[24], all[sizeof m->languages + 2], want[28];
    if (end - from < 2 || (size_t)(end - from) >= sizeof code) return;
    snprintf(code, sizeof code, "%.*s", (int)(end - from), from);
    snprintf(all, sizeof all, " %s ", m->languages), snprintf(want, sizeof want, " %s ", code);
    size_t used = strlen(m->languages);
    if (!strstr(all, want) && used + strlen(code) + 2 < sizeof m->languages) snprintf(m->languages + used, sizeof m->languages - used, "%s%s", used ? " " : "", code);
}
static ModState pak_check(const char *host, Mod *m) {
    FILE *f = fopen(host, "rb");
    if (!f) return MOD_DAMAGED;
    uint8_t t[45], *d = NULL;
    ModState s = MOD_DAMAGED;
    struct stat st;
    uint64_t size = fstat(fileno(f), &st) ? 0 : (uint64_t)st.st_size;
    if (size < 45 || fseeko(f, -45, SEEK_END) || fread(t, 1, 45, f) != 45) goto done;
    uint32_t version = u32(t + 5);
    uint64_t at = u64(t + 9), n = u64(t + 17), q = 0;
    if (u32(t + 1) != PAK_MAGIC) {  // (a newer one has more after the version: the magic is further back)
        uint8_t more[260];
        size_t k = size < sizeof more ? (size_t)size : sizeof more;
        if (fseeko(f, -(off_t)k, SEEK_END) || fread(more, 1, k, f) != k) goto done;
        for (size_t i = 0; i + 8 <= k; i++) if (u32(more + i) == PAK_MAGIC && u32(more + i + 4) > 4) s = MOD_VERSION;  // (4 or less: ours, cut short)
        goto done;
    }
    if (version < 1 || version > 4 || t[0]) { s = MOD_VERSION; goto done; }
    if (at > size - 44 || n > size - 44 - at || n < 8 || n > (256u << 20)) goto done;
    if (!(d = malloc((size_t)n)) || fseeko(f, (off_t)at, SEEK_SET) || fread(d, 1, (size_t)n, f) != n) goto done;
    char name[1024];
    if (!pak_name(d, n, &q, name, sizeof name) || n - q < 4) goto done;
    uint32_t files = u32(d + q);
    q += 4;
    for (uint32_t i = 0; i < files; i++) {  // (offset, size, size unpacked, method; version 1: a time; SHA-1; its blocks; encrypted, block size)
        if (!pak_name(d, n, &q, name, sizeof name)) goto done;
        uint64_t head = 28 + (version < 2 ? 8 : 0) + 20;
        if (n - q < head) goto done;
        uint64_t from = u64(d + q), len = u64(d + q + 8);
        uint32_t method = u32(d + q + 24);
        q += head;
        if (from > at || len > at - from) goto done;
        if (version >= 3) {
            if (method) {
                if (n - q < 4 || u32(d + q) > (n - q - 4) / 16) goto done;
                q += 4 + 16ull * u32(d + q);
            }
            if (n - q < 5) goto done;
            if (d[q]) { s = MOD_VERSION; goto done; }
            q += 5;
        }
        note_language(m, name);
        if (ends(name, ".uasset") || ends(name, ".umap") || ends(name, ".ushaderbytecode")) m->graphics = true;
    }
    s = MOD_OK;
done:
    free(d);
    fclose(f);
    return s;
}

// ---- what a folder of mods/ has
static void add(Entry *e, char *host, char *path) {
    e->f = realloc(e->f, sizeof *e->f * (size_t)(e->nf + 1));
    e->f[e->nf++] = (Found){host, path};
}
static void tree(Entry *e, const char *dir, const char *path, int depth) {  // (all under romfs)
    char **n;
    int k = depth < DEEP ? names_in(dir, &n) : 0;
    for (int i = 0; i < k; i++) {
        char *h = join(dir, n[i]), *p = join(path, n[i]);
        int kind = kind_of(h);
        if (kind == 1) tree(e, h, p, depth + 1);
        if (kind == 2 && e->nf <= MOST_FILES) add(e, h, p);
        else free(h), free(p);
        free(n[i]);
    }
    if (k) free(n);
}
static bool find_romfs(Entry *e, const char *dir, int depth) {
    char **n;
    bool found = false;
    int k = names_in(dir, &n);
    for (int i = 0; i < k; i++) {
        char *h = join(dir, n[i]);
        int kind = kind_of(h);
        if (kind == 1 && !strcasecmp(n[i], "romfs")) tree(e, h, "", 0), found = true;
        else if (kind == 1 && !strcasecmp(n[i], "exefs")) e->m.code = true;
        else if (kind == 1 && depth < FIND) found |= find_romfs(e, h, depth + 1);
        else if (kind == 2 && (ends(n[i], ".ips") || ends(n[i], ".pchtxt"))) e->m.code = true;
        free(h), free(n[i]);
    }
    if (k) free(n);
    return found;
}
static void find_paks(Entry *e, const char *dir, int depth) {
    char **n;
    int k = names_in(dir, &n);
    for (int i = 0; i < k; i++) {
        char *h = join(dir, n[i]);
        int kind = kind_of(h);
        if (kind == 1 && depth < FIND) find_paks(e, h, depth + 1);
        if (kind == 2 && ends(n[i], ".pak") && e->nf <= MOST_FILES) add(e, h, NULL);
        else free(h);
        free(n[i]);
    }
    if (k) free(n);
}
static void forget(List *l) {
    for (int i = 0; i < l->n; i++) {
        for (int k = 0; k < l->e[i].nf; k++) free(l->e[i].f[k].host), free(l->e[i].f[k].path);
        free(l->e[i].f);
    }
    free(l->e);
    *l = (List){0};
}
static bool used(const Mod *m) { return m->on && m->state == MOD_OK; }
static bool is_off(const char *name) {
    FILE *f = fopen(OFF_LIST, "rb");
    char line[300];
    bool off = false;
    if (!f) return false;
    while (!off && fgets(line, sizeof line, f)) {
        line[strcspn(line, "\r\n")] = 0;
        const char *l = !strncmp(line, "\xef\xbb\xbf", 3) ? line + 3 : line;  // (Notepad's mark)
        off = !strcmp(l, name);
    }
    fclose(f);
    return off;
}
static int scan(List *l) {
    forget(l);
    char **n;
    int k = names_in(DIR_MODS, &n);
    for (int i = 0; i < k; i++) {
        char *h = join(DIR_MODS, n[i]);
        int kind = kind_of(h);
        if ((kind == 1 || (kind == 2 && ends(n[i], ".pak"))) && strlen(n[i]) < sizeof l->e->m.name) {
            Entry e = {0};
            snprintf(e.m.name, sizeof e.m.name, "%s", n[i]);
            e.m.on = !is_off(n[i]);
            if (kind == 2) add(&e, strdup(h), NULL);
            else if (!find_romfs(&e, h, 0)) find_paks(&e, h, 0);
            e.m.files = e.nf;
            e.m.state = e.nf > MOST_FILES ? MOD_TOO_MANY : e.nf ? MOD_OK : e.m.code ? MOD_CODE : MOD_EMPTY;
            for (int q = 0; q < e.nf && e.m.state == MOD_OK; q++) {
                if (ends(e.f[q].host, ".pak")) e.m.state = pak_check(e.f[q].host, &e.m);
                else if (ends(e.f[q].host, ".uasset") || ends(e.f[q].host, ".umap")) e.m.graphics = true;
            }
            l->e = realloc(l->e, sizeof *l->e * (size_t)(l->n + 1));
            l->e[l->n++] = e;
        }
        free(h), free(n[i]);
    }
    if (k) free(n);
    return l->n;
}
int mods_scan(void) { return scan(&g_menu); }
const Mod *mods_get(int i) { return i >= 0 && i < g_menu.n ? &g_menu.e[i].m : NULL; }
bool mods_changed(void) {
    if (!g_known) return false;
    int now = 0, then = 0;
    for (int i = 0; i < g_start.n; i++) then += used(&g_start.e[i].m);
    for (int i = 0; i < g_menu.n; i++) {
        if (!used(&g_menu.e[i].m)) continue;
        int k = 0;
        while (k < g_start.n && !(used(&g_start.e[k].m) && !strcmp(g_start.e[k].m.name, g_menu.e[i].m.name))) k++;
        if (k == g_start.n) return true;
        now++;
    }
    return now != then;
}

bool mods_set(int i, bool on) {
    if (i < 0 || i >= g_menu.n) return false;
    // (the names of mods that aren't there now go: one put back is on, as a new one is)
    FILE *f = fopen(OFF_LIST ".new", "wb");
    if (!f) return false;
    bool ok = true;
    for (int k = 0; k < g_menu.n; k++) if (!(k == i ? on : g_menu.e[k].m.on)) ok &= fprintf(f, "%s\n", g_menu.e[k].m.name) > 0;
    ok &= fclose(f) == 0;
#ifdef _WIN32
    if (ok) remove(OFF_LIST);  // (its rename doesn't replace)
#endif
    if (!ok || rename(OFF_LIST ".new", OFF_LIST)) { remove(OFF_LIST ".new"); return false; }
    g_menu.e[i].m.on = on;
    return true;
}

static bool left_out(void) {
    const char *e = getenv("RECOMP_MODS");
    return g_skip || (e && !atoi(e));
}
void mods_skip(void) { g_skip = true; }
bool mods_in_use(void) {
    List l = {0};
    bool any = false;
    if (left_out()) return false;
    scan(&l);
    for (int i = 0; i < l.n; i++) any |= used(&l.e[i].m);
    forget(&l);
    return any;
}
bool mods_any(void) {
    g_known = false;
    if (left_out()) {
        LOG("[mods] left out this time\n");
        forget(&g_start);
        g_known = true;
        return false;
    }
    static const char *const what[] = {"on", "nothing the game can use", "only code (exefs): not supported", "its .pak is damaged",
                                       "its .pak is for another version of Unreal, or encrypted", "too many files"};
    bool any = false;
    scan(&g_start);
    for (int i = 0; i < g_start.n; i++) {
        const Mod *m = &g_start.e[i].m;
        any |= used(m);
        LOG("[mods] %s: %s%s; %d file%s%s%s%s\n", m->name, m->on || m->state != MOD_OK ? what[m->state] : "off", m->code && m->state == MOD_OK ? ", its code left out" : "",
            m->files, m->files == 1 ? "" : "s", m->languages[0] ? "; texts: " : "", m->languages, m->graphics ? "; models, materials or levels" : "");
    }
    g_known = true;
    return any;
}

const ModFile *mods_files(const char *const *own, int nown, int *n) {
    static ModFile *all;
    static int nall;
    for (int i = 0; i < nall; i++) free(all[i].path);
    free(all);
    all = NULL, nall = *n = 0;
    // Beside the game's own .pak, "<name>_<number>_P.pak": Unreal reads those with _P over the others, and of two of them
    // the one whose name sorts later, or has the higher number (its versions differ)
    const char *pak = NULL;
    for (int i = 0; i < nown && !pak; i++) if (ends(own[i], ".pak")) pak = own[i];
    int paks = 0;
    for (int i = 0; i < g_start.n; i++) {
        const Entry *e = &g_start.e[i];
        for (int k = 0; k < e->nf && used(&e->m); k++) {
            char path[1200];
            const char *is = NULL;
            for (int q = 0; q < nown && !is && e->f[k].path; q++) if (!strcasecmp(own[q], e->f[k].path)) is = own[q];
            if (is) snprintf(path, sizeof path, "%s", is);
            else if (ends(e->f[k].host, ".pak") && pak) snprintf(path, sizeof path, "%.*s_%03d_P.pak", (int)strlen(pak) - 4, pak, ++paks);
            else if (e->f[k].path) snprintf(path, sizeof path, "%s", e->f[k].path);
            else continue;
            int at = 0;
            while (at < nall && strcmp(all[at].path, path)) at++;
            if (at < nall) { LOG("[mods] %s: %s has it too, and is used\n", path, e->m.name), all[at].host = e->f[k].host; continue; }
            if (nall == MOST_FILES) { LOG("[mods] too many files: the rest left out\n"); break; }
            all = realloc(all, sizeof *all * (size_t)(nall + 1));
            all[nall++] = (ModFile){strdup(path), e->f[k].host};
        }
    }
    *n = nall;
    return all;
}
