// See nup.h.
#ifndef _WIN32
#include <sys/types.h>
#endif
#include "nup.h"

#include "nxcrypto.h"
#include "platform.h"  // (Windows: POSIX mkdir)

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <zstd.h>

enum { SUPER = 0x80, TOC_HEAD = 0x30, PACKAGE = 0x40, DIR_REC = 0x18, FILE_REC = 0x50, BUF = 1 << 20 };
#define NONE 0xFFFFFFFFu
#define TOC_MAX (512u << 20)  // (a table of contents is a few MB)

struct Nup {
    FILE *f;
    uint64_t size, blob;
    uint8_t *toc;
    uint32_t packages, dirs, files, slots;
    const uint8_t *pk, *dr, *fl, *ch, *names;
    uint64_t names_size;
    uint8_t *in, *out;
    ZSTD_DCtx *z;
    RomfsEntry *list;     // nup_romfs
    uint32_t *list_file;
    int nlist, clist;
    uint32_t *seen;       // the walk that last came by each folder: one that holds itself, or is in two places, is refused
    uint32_t walk;
};

static uint32_t le32(const uint8_t *p) { return (uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24; }
static uint64_t le64(const uint8_t *p) { return le32(p) | (uint64_t)le32(p + 4) << 32; }

static bool seek_to(FILE *f, uint64_t off) {
#ifdef _WIN32
    return _fseeki64(f, (long long)off, SEEK_SET) == 0;
#else
    return fseeko(f, (off_t)off, SEEK_SET) == 0;
#endif
}
static uint64_t file_size(FILE *f) {
#ifdef _WIN32
    long long n = _fseeki64(f, 0, SEEK_END) == 0 ? _ftelli64(f) : -1;
#else
    long long n = fseeko(f, 0, SEEK_END) == 0 ? (long long)ftello(f) : -1;
#endif
    return n < 0 ? 0 : (uint64_t)n;
}

bool nup_is(const char *path) {
    struct stat st;
    if (stat(path, &st) != 0 || !S_ISREG(st.st_mode)) return false;
    uint8_t m[4] = {0};
    FILE *f = fopen(path, "rb");
    if (!f) return false;
    bool ok = fread(m, 1, 4, f) == 4 && !memcmp(m, "NUP\x01", 4);
    fclose(f);
    return ok;
}

void nup_close(Nup *n) {
    if (!n) return;
    if (n->f) fclose(n->f);
    for (int i = 0; i < n->nlist; i++) free((char *)n->list[i].path);
    if (n->z) ZSTD_freeDCtx(n->z);
    free(n->list), free(n->list_file), free(n->seen), free(n->in), free(n->out), free(n->toc), free(n);
}

// A name as a file's or a folder's: never a way out of the folder it is written in, nor one Windows can't write
static bool name_ok(const uint8_t *s, uint32_t len) {
    if (!len || len > 255 || (s[0] == '.' && (len == 1 || (len == 2 && s[1] == '.')))) return false;
    for (uint32_t i = 0; i < len; i++) if (s[i] < 0x20 || strchr("/\\:*?\"<>|", s[i])) return false;
    return s[len - 1] != '.' && s[len - 1] != ' ';
}

Nup *nup_open(const char *path, char *why, size_t why_size) {
    #define FAIL(...) do { if (why) snprintf(why, why_size, __VA_ARGS__); nup_close(n); return NULL; } while (0)
    Nup *n = calloc(1, sizeof *n);
    if (!n) return NULL;
    uint8_t h[SUPER], sum[32];
    if (!(n->f = fopen(path, "rb"))) FAIL("can't open it");
    n->size = file_size(n->f);
    if (!seek_to(n->f, 0) || fread(h, 1, SUPER, n->f) != SUPER || memcmp(h, "NUP\x01", 4)) FAIL("not a .nup file");
    uint32_t head = h[4] | h[5] << 8;
    uint64_t toc = le64(h + 8), ts = le64(h + 0x10);
    n->blob = le64(h + 0x38), n->packages = le32(h + 0x48);
    if (head < SUPER || toc != head || le32(h + 0x4C) || !n->packages) FAIL("a header this version can't read");
    if (le64(h + 0x40) != n->size) FAIL("incomplete: %llu bytes of %llu", (unsigned long long)n->size, (unsigned long long)le64(h + 0x40));
    if (ts < TOC_HEAD || ts > TOC_MAX || n->blob < toc + ts || n->blob > n->size) FAIL("damaged header");
    if (!(n->toc = malloc((size_t)ts)) || !(n->in = malloc(BUF)) || !(n->out = malloc(BUF)) || !(n->z = ZSTD_createDCtx())) FAIL("no memory");
    if (!seek_to(n->f, toc) || fread(n->toc, 1, (size_t)ts, n->f) != ts) FAIL("can't read it");
    nx_sha256(n->toc, (size_t)ts, sum);
    if (memcmp(sum, h + 0x18, 32)) FAIL("damaged: its table of contents");
    const uint8_t *t = n->toc;
    uint64_t nd = le64(t + 8), nf = le64(t + 0x10), no = le64(t + 0x18), ns = le64(t + 0x20);
    if (memcmp(t, "TOC\x01", 4) || le32(t + 4) != n->packages) FAIL("damaged table of contents");
    if (nd > ts / DIR_REC || nf > ts / FILE_REC || n->packages > ts / PACKAGE || no > ts || ns > ts - no) FAIL("damaged table of contents");
    uint64_t ch = TOC_HEAD + (uint64_t)n->packages * PACKAGE + nd * DIR_REC + nf * FILE_REC;
    if (ch > ts) FAIL("damaged table of contents");
    n->pk = t + TOC_HEAD, n->dr = n->pk + (size_t)n->packages * PACKAGE, n->fl = n->dr + nd * DIR_REC, n->ch = t + ch;
    n->dirs = (uint32_t)nd, n->files = (uint32_t)nf, n->names = t + no, n->names_size = ns;
    n->slots = (uint32_t)(((no >= ch ? no : ts) - ch) / 4);
    for (uint32_t i = 0; i < n->dirs; i++) {
        const uint8_t *d = n->dr + (size_t)i * DIR_REC;
        if ((uint64_t)le32(d) + le32(d + 4) > ns || (uint64_t)le32(d + 8) + le32(d + 12) > n->slots) FAIL("damaged folder table");
    }
    for (uint32_t i = 0; i < n->files; i++) {
        const uint8_t *f = n->fl + (size_t)i * FILE_REC;
        uint64_t size = le64(f + 8), at = le64(f + 0x10), stored = le64(f + 0x18);
        if ((uint64_t)le32(f) + le32(f + 4) > ns) FAIL("damaged file table");
        if (f[0x40] > 1) FAIL("a compression this version can't read");
        if (size && (at < n->blob || at > n->size || stored > n->size - at || !stored)) FAIL("damaged file table");
        if (!f[0x40] && size != stored) FAIL("damaged file table");
    }
    for (uint32_t i = 0; i < n->packages; i++) {
        const uint8_t *p = n->pk + (size_t)i * PACKAGE;
        for (int k = 0; k < 3; k++) {
            uint32_t d = le32(p + 8 + 4 * k);
            if (d >= n->dirs && !(k && d == NONE)) FAIL("damaged package table");
        }
    }
    if (!(n->seen = calloc(n->dirs ? n->dirs : 1, sizeof *n->seen))) FAIL("no memory");
    return n;
    #undef FAIL
}

int nup_packages(const Nup *n) { return n->packages > 64 ? 64 : (int)n->packages; }

// The whole of a file, in order, to sink (limit: only its first bytes, without its hash)
static bool read_file(Nup *n, uint32_t i, RomfsSink sink, void *ctx, uint64_t limit) {
    const uint8_t *f = n->fl + (size_t)i * FILE_REC;
    uint64_t size = le64(f + 8), left = le64(f + 0x18), done = 0;
    NxSha sha;
    nx_sha_init(&sha);
    if (size && !seek_to(n->f, le64(f + 0x10))) return false;
    if (!f[0x40]) {
        while (done < size && done < limit) {
            size_t want = size - done < BUF ? (size_t)(size - done) : BUF;
            if (fread(n->in, 1, want, n->f) != want) return false;
            nx_sha_add(&sha, n->in, want);
            if (!sink(ctx, n->in, want)) return false;
            done += want;
        }
    } else {
        ZSTD_DCtx_reset(n->z, ZSTD_reset_session_and_parameters);
        size_t r = 1;
        ZSTD_inBuffer in = {n->in, 0, 0};
        while (r && done < limit) {
            if (in.pos == in.size && left) {
                size_t want = left < BUF ? (size_t)left : BUF;
                if (fread(n->in, 1, want, n->f) != want) return false;
                left -= want, in.size = want, in.pos = 0;
            }
            ZSTD_outBuffer out = {n->out, BUF, 0};
            size_t before = in.pos;
            r = ZSTD_decompressStream(n->z, &out, &in);
            if (ZSTD_isError(r) || out.pos > size - done) return false;
            if (!out.pos && in.pos == before && !left && r) return false;  // (cut short)
            nx_sha_add(&sha, n->out, out.pos);
            if (out.pos && !sink(ctx, n->out, out.pos)) return false;
            done += out.pos;
        }
    }
    if (done < size) return done >= limit;
    uint8_t sum[32];
    nx_sha_end(&sha, sum);
    return !memcmp(sum, f + 0x20, 32);
}

static uint32_t find_file(const Nup *n, uint32_t dir, const char *name) {
    if (dir == NONE) return NONE;
    const uint8_t *d = n->dr + (size_t)dir * DIR_REC;
    size_t len = strlen(name);
    for (uint32_t k = 0; k < le32(d + 12); k++) {
        uint32_t id = le32(n->ch + (size_t)(le32(d + 8) + k) * 4);
        if (id < n->dirs || id - n->dirs >= n->files) continue;
        const uint8_t *f = n->fl + (size_t)(id - n->dirs) * FILE_REC;
        if (le32(f + 4) == len && !memcmp(n->names + le32(f), name, len)) return id - n->dirs;
    }
    return NONE;
}
static uint32_t dir_of(const Nup *n, int package, int at) { return le32(n->pk + (size_t)package * PACKAGE + at); }

typedef struct { uint8_t *out; size_t size, n; } Head;
static bool head_sink(void *ctx, const void *data, size_t n) {
    Head *h = ctx;
    size_t k = n < h->size - h->n ? n : h->size - h->n;
    memcpy(h->out + h->n, data, k);
    h->n += k;
    return true;
}
bool nup_main_header(Nup *n, int package, uint8_t *out, size_t size) {
    uint32_t f = find_file(n, dir_of(n, package, 0xC), "main");
    Head h = {out, size, 0};
    return f != NONE && read_file(n, f, head_sink, &h, size) && h.n == size;
}
bool nup_has_exefs(const Nup *n, int package, const char *name) { return find_file(n, dir_of(n, package, 0xC), name) != NONE; }

static bool walk(Nup *n, uint32_t dir, const char *path, int depth) {
    if (depth > 32 || n->seen[dir] == n->walk) return false;
    n->seen[dir] = n->walk;
    const uint8_t *d = n->dr + (size_t)dir * DIR_REC;
    for (uint32_t k = 0; k < le32(d + 12); k++) {
        uint32_t id = le32(n->ch + (size_t)(le32(d + 8) + k) * 4);
        bool folder = id < n->dirs;
        if (!folder && id - n->dirs >= n->files) return false;
        const uint8_t *e = folder ? n->dr + (size_t)id * DIR_REC : n->fl + (size_t)(id - n->dirs) * FILE_REC;
        const uint8_t *name = n->names + le32(e);
        uint32_t len = le32(e + 4);
        if (len && name[0] == '.' && !(len == 1 || (len == 2 && name[1] == '.'))) continue;  // (hidden: not the game's)
        if (!name_ok(name, len)) return false;
        size_t pl = strlen(path);
        char *p = malloc(pl + len + 3);
        if (!p) return false;
        snprintf(p, pl + len + 3, "%s%s%.*s", path, pl ? "/" : "", (int)len, (const char *)name);
        if (folder) {
            int before = n->nlist;
            bool ok = walk(n, id, p, depth + 1);
            if (!ok || n->nlist != before) {
                free(p);
                if (!ok) return false;
                continue;
            }
            strcat(p, "/");  // (an empty folder is in the image too: romfs_build.h RomfsEntry)
        }
        if (n->nlist == n->clist) {
            int c = n->clist ? n->clist * 2 : 1024;
            RomfsEntry *l = realloc(n->list, sizeof *l * (size_t)c);
            if (l) n->list = l;
            uint32_t *f = realloc(n->list_file, sizeof *f * (size_t)c);
            if (f) n->list_file = f;
            if (!l || !f) { free(p); return false; }
            n->clist = c;
        }
        n->list_file[n->nlist] = folder ? NONE : id - n->dirs;
        n->list[n->nlist++] = (RomfsEntry){p, 0, folder ? 0 : le64(e + 8)};
    }
    return true;
}
int nup_romfs(Nup *n, int package, const RomfsEntry **files) {
    for (int i = 0; i < n->nlist; i++) free((char *)n->list[i].path);
    n->nlist = 0, n->walk++;
    uint32_t d = dir_of(n, package, 0x10);
    if (d == NONE || !walk(n, d, "", 0)) return 0;
    *files = n->list;
    return n->nlist;
}
bool nup_romfs_read(void *ctx, int i, RomfsSink sink, void *sink_ctx) {
    Nup *n = ctx;
    return i >= 0 && i < n->nlist && n->list_file[i] != NONE && read_file(n, n->list_file[i], sink, sink_ctx, UINT64_MAX);
}

static bool file_sink(void *ctx, const void *data, size_t n) { return fwrite(data, 1, n, (FILE *)ctx) == n; }
bool nup_extract_exefs(Nup *n, int package, const char *dir, char *why, size_t why_size) {
    uint32_t dd = dir_of(n, package, 0xC);
    if (dd == NONE) return false;
    mkdir(dir, 0755);
    const uint8_t *d = n->dr + (size_t)dd * DIR_REC;
    for (uint32_t k = 0; k < le32(d + 12); k++) {
        uint32_t id = le32(n->ch + (size_t)(le32(d + 8) + k) * 4);
        if (id < n->dirs) continue;  // (exefs has no folders)
        if (id - n->dirs >= n->files) return false;
        const uint8_t *f = n->fl + (size_t)(id - n->dirs) * FILE_REC, *name = n->names + le32(f);
        uint32_t len = le32(f + 4);
        if (len && name[0] == '.') continue;
        if (!name_ok(name, len)) { snprintf(why, why_size, "a file name that can't be used"); return false; }
        char p[2048];
        if ((size_t)snprintf(p, sizeof p, "%s/%.*s", dir, (int)len, (const char *)name) >= sizeof p) return false;
        FILE *out = fopen(p, "wb");
        bool ok = out && read_file(n, id - n->dirs, file_sink, out, UINT64_MAX);
        if (out && fclose(out) != 0) ok = false;
        if (!ok) { snprintf(why, why_size, "%.*s is damaged, or the disk is full", (int)len, (const char *)name); return false; }
    }
    return true;
}
