// The shaders inside an Unreal Engine 4 .pak (version 4, as Yoshi's Crafted World ships it: not encrypted, zlib blocks).
//
// The pak: a 44-byte footer (magic, version, index offset, index size, SHA-1), the index (mount point, file count, then
// name and entry: offset, compressed size, size, method, SHA-1, blocks, encrypted, block size). Cooked materials
// (.uexp, .umap) and Engine/GlobalShaderCache-*.bin hold each shader as: u32 size, u32 0, u32 packed size, a zlib stream.
// Unpacked, it is "LSLGS" + the stage's letter, a header with the attribute names, u32 code size, code, u32 control size,
// control - code and control as nvnProgramSetShaders gets them. The same shader is in many files: kept once here.
#include <pthread.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "unreal_pak.h"

#ifdef _WIN32
#define seek64 _fseeki64
#else
#include <sys/types.h>
#define seek64 fseeko
#endif

static uint32_t rd32(const uint8_t *p) { uint32_t v; memcpy(&v, p, 4); return v; }
static uint64_t rd64(const uint8_t *p) { uint64_t v; memcpy(&v, p, 8); return v; }

// ---- inflate (RFC 1950 / 1951) into a buffer of the exact size
typedef struct { uint16_t fast[1024], count[16], symbol[288]; } Huff;  // (fast: length << 12 | symbol, codes up to 10 bits)
typedef struct { const uint8_t *in, *end; uint64_t bits; int n; bool bad; } Bits;

static inline void fill(Bits *b) {
    while (b->n <= 56 && b->in < b->end) b->bits |= (uint64_t)*b->in++ << b->n, b->n += 8;
}
static inline uint32_t take(Bits *b, int n) {
    if (b->n < n) { fill(b); if (b->n < n) { b->bad = true; return 0; } }
    uint32_t v = (uint32_t)(b->bits & ((1ull << n) - 1));
    b->bits >>= n, b->n -= n;
    return v;
}
static bool huff_make(Huff *h, const uint8_t *len, int n) {
    memset(h->count, 0, sizeof h->count);
    memset(h->fast, 0, sizeof h->fast);
    for (int i = 0; i < n; i++) h->count[len[i]]++;
    h->count[0] = 0;
    uint16_t offs[16], next[16];
    int left = 1, code = 0;
    offs[1] = 0;
    for (int l = 1; l < 16; l++) {
        left = (left << 1) - h->count[l];
        if (left < 0) return false;
        code = (code + (l > 1 ? h->count[l - 1] : 0)) << 1;
        next[l] = (uint16_t)code;
        if (l < 15) offs[l + 1] = (uint16_t)(offs[l] + h->count[l]);
    }
    for (int i = 0; i < n; i++) {
        int l = len[i];
        if (!l) continue;
        h->symbol[offs[l]++] = (uint16_t)i;
        uint32_t c = next[l]++, r = 0;
        if (l > 10) continue;
        for (int k = 0; k < l; k++) r |= (c >> k & 1) << (l - 1 - k);  // (codes come most significant bit first)
        for (; r < 1024; r += 1u << l) h->fast[r] = (uint16_t)(l << 12 | i);
    }
    return true;
}
static inline int huff_get(Bits *b, const Huff *h) {
    if (b->n < 15) fill(b);
    uint16_t f = h->fast[b->bits & 1023];
    if (f) {
        int l = f >> 12;
        if (l > b->n) { b->bad = true; return -1; }
        b->bits >>= l, b->n -= l;
        return f & 0xFFF;
    }
    int code = 0, first = 0, index = 0;
    for (int l = 1; l < 16; l++) {
        code |= (int)take(b, 1);
        if (b->bad) return -1;
        int c = h->count[l];
        if (code - c < first) return h->symbol[index + (code - first)];
        index += c, first = (first + c) << 1, code <<= 1;
    }
    b->bad = true;
    return -1;
}
static bool zlib_unpack(const uint8_t *in, size_t n, uint8_t *out, size_t size) {
    static const uint16_t lbase[] = {3, 4, 5, 6, 7, 8, 9, 10, 11, 13, 15, 17, 19, 23, 27, 31, 35, 43, 51, 59, 67, 83, 99, 115, 131, 163, 195, 227, 258};
    static const uint8_t lext[] = {0, 0, 0, 0, 0, 0, 0, 0, 1, 1, 1, 1, 2, 2, 2, 2, 3, 3, 3, 3, 4, 4, 4, 4, 5, 5, 5, 5, 0};
    static const uint16_t dbase[] = {1, 2, 3, 4, 5, 7, 9, 13, 17, 25, 33, 49, 65, 97, 129, 193, 257, 385, 513, 769, 1025, 1537, 2049, 3073, 4097, 6145, 8193, 12289, 16385, 24577};
    static const uint8_t dext[] = {0, 0, 0, 0, 1, 1, 2, 2, 3, 3, 4, 4, 5, 5, 6, 6, 7, 7, 8, 8, 9, 9, 10, 10, 11, 11, 12, 12, 13, 13};
    static const uint8_t order[] = {16, 17, 18, 0, 8, 7, 9, 6, 10, 5, 11, 4, 12, 3, 13, 2, 14, 1, 15};
    if (n < 6 || (in[0] & 15) != 8 || ((uint32_t)in[0] << 8 | in[1]) % 31 || in[1] & 32) return false;
    Bits b = {.in = in + 2, .end = in + n};
    size_t o = 0;
    for (bool last = false; !last;) {
        last = take(&b, 1);
        uint32_t type = take(&b, 2);
        if (b.bad || type == 3) return false;
        if (!type) {  // stored
            take(&b, b.n & 7);
            uint32_t len = take(&b, 16), inv = take(&b, 16);
            if (b.bad || (len ^ inv) != 0xFFFF) return false;
            b.in -= b.n / 8, b.n = 0, b.bits = 0;
            if ((size_t)(b.end - b.in) < len || size - o < len) return false;
            memcpy(out + o, b.in, len);
            b.in += len, o += len;
            continue;
        }
        Huff lit, dist;
        uint8_t len[320] = {0};
        if (type == 1) {
            memset(len, 8, 144), memset(len + 144, 9, 112), memset(len + 256, 7, 24), memset(len + 280, 8, 8);
            huff_make(&lit, len, 288);
            memset(len, 5, 30);
            huff_make(&dist, len, 30);
        } else {
            int nl = (int)take(&b, 5) + 257, nd = (int)take(&b, 5) + 1, nc = (int)take(&b, 4) + 4;
            if (nl > 286 || nd > 30) return false;
            for (int i = 0; i < nc; i++) len[order[i]] = (uint8_t)take(&b, 3);
            Huff cl;
            if (b.bad || !huff_make(&cl, len, 19)) return false;
            memset(len, 0, sizeof len);
            for (int i = 0; i < nl + nd;) {
                int s = huff_get(&b, &cl), rep = 1, v = s;
                if (b.bad) return false;
                if (s == 16) { if (!i) return false; v = len[i - 1], rep = 3 + (int)take(&b, 2); }
                else if (s == 17) v = 0, rep = 3 + (int)take(&b, 3);
                else if (s == 18) v = 0, rep = 11 + (int)take(&b, 7);
                if (i + rep > nl + nd) return false;
                while (rep--) len[i++] = (uint8_t)v;
            }
            if (!huff_make(&lit, len, nl) || !huff_make(&dist, len + nl, nd)) return false;
        }
        for (;;) {
            int s = huff_get(&b, &lit);
            if (b.bad) return false;
            if (s < 256) { if (o >= size) return false; out[o++] = (uint8_t)s; continue; }
            if (s == 256) break;
            if (s > 285) return false;
            size_t l = lbase[s - 257] + take(&b, lext[s - 257]);
            int d = huff_get(&b, &dist);
            if (b.bad || d > 29) return false;
            size_t back = dbase[d] + take(&b, dext[d]);
            if (b.bad || back > o || l > size - o) return false;
            const uint8_t *from = out + o - back;
            for (size_t i = 0; i < l; i++) out[o + i] = from[i];
            o += l;
        }
    }
    return o == size;
}

// ---- the index
typedef struct { uint64_t off, size; uint32_t method, nblocks; const uint8_t *blocks; } Entry;  // (blocks: u64 start, end)
typedef struct { const uint8_t *p, *end; bool bad; } Cur;
static const uint8_t *cur(Cur *c, uint64_t n) {
    if (c->bad || (uint64_t)(c->end - c->p) < n) { c->bad = true; return NULL; }
    const uint8_t *p = c->p;
    c->p += n;
    return p;
}
static uint32_t cur32(Cur *c) { const uint8_t *p = cur(c, 4); return p ? rd32(p) : 0; }
// A string (length with its final 0; negative: UTF-16). ends: whether it ends with one of the names with shaders
static bool cur_name(Cur *c, bool *wanted) {
    int32_t n = (int32_t)cur32(c);
    uint64_t bytes = n < 0 ? 2 * (uint64_t)-(int64_t)n : (uint64_t)n;
    const char *s = (const char *)cur(c, bytes);
    if (!s) return false;
    if (wanted) {
        const char *end = n > 0 ? s + n - 1 : s;
        *wanted = n > 6 && (!memcmp(end - 5, ".uexp", 5) || !memcmp(end - 5, ".umap", 5));
        for (const char *p = s; !*wanted && p + 17 <= end; p++) *wanted = !memcmp(p, "GlobalShaderCache", 17);
    }
    return true;
}

// ---- the walk
#define SEEN (1 << 17)
typedef struct {
    const char *image;
    uint64_t base;
    const Entry *e;
    int n;
    _Atomic int next, done, failed;
    int **list;  // per entry: count, then the shaders' indices
    pthread_mutex_t lock;
    UpakShader *s;
    int count, cap;
    int seen[SEEN];  // (index + 1)
    long copies;
} Walk;

static uint64_t hash_bytes(const uint8_t *p, size_t n) {
    uint64_t h = 0xcbf29ce484222325ull ^ n;
    for (; n >= 8; n -= 8, p += 8) { h = (h ^ rd64(p)) * 0x9E3779B97F4A7C15ull; h ^= h >> 29; }
    for (; n; n--, p++) h = (h ^ *p) * 0x100000001B3ull;
    return h ^ h >> 32;
}

static bool shader_parse(const uint8_t *d, uint32_t n, UpakShader *s) {
    if (n < 0x60 || memcmp(d, "LSLGS", 5)) return false;
    switch (d[5]) {
    case 'V': s->kind = UPAK_VS; break;
    case 'P': s->kind = UPAK_FS; break;
    case 'G': s->kind = UPAK_GS; break;
    case 'C': s->kind = UPAK_CS; break;
    default: return false;
    }
    // the code: a size after which the control's size and magic follow, the control reaching the end
    for (uint32_t at = 8; at + 12 < n; at++) {
        uint32_t size = rd32(d + at);
        if (size < 0x50 || size > n - at - 12 || rd32(d + at + 4 + size + 4) != 0x98761234) continue;
        uint32_t ctl = at + 4 + size + 4, ctl_size = rd32(d + ctl - 4);
        if (ctl_size < 0x704 || ctl_size > n - ctl) continue;
        if (s->kind != UPAK_CS && rd32(d + at + 4) != 0x12345678) continue;
        s->code = d + at + 4, s->code_size = size;
        s->ctl = d + ctl, s->ctl_size = ctl_size;
        s->varyings = 0;
        if (s->kind == UPAK_CS) return true;
        const uint8_t *sph = s->code + 0x30;  // (vertex: 4 bits a varying written, from 0x36; fragment: 8 a varying read, from 0x18)
        for (int a = 0; a < 32; a++) {
            bool on = s->kind == UPAK_FS ? sph[0x18 + a] != 0 : (sph[0x36 + a / 2] >> (a & 1 ? 4 : 0) & 15) != 0;
            if (on) s->varyings |= 1u << a;
        }
        return true;
    }
    return false;
}

static int shader_keep(Walk *w, const UpakShader *s) {  // -> its index, -1: no memory
    uint64_t h = hash_bytes(s->code, s->code_size);
    h = (h ^ hash_bytes(s->ctl, s->ctl_size < 0x758 ? s->ctl_size : 0x758)) * 0x9E3779B97F4A7C15ull | 1;
    pthread_mutex_lock(&w->lock);
    w->copies++;
    uint32_t at = (uint32_t)(h >> 40) & (SEEN - 1);
    while (w->seen[at] && w->s[w->seen[at] - 1].hash != h) at = (at + 1) & (SEEN - 1);
    int i = w->seen[at] - 1;
    if (i < 0 && w->count < SEEN / 2) {
        if (w->count == w->cap) {
            int cap = w->cap ? w->cap * 2 : 4096;
            UpakShader *more = realloc(w->s, sizeof *more * (size_t)cap);
            if (more) w->s = more, w->cap = cap;
        }
        uint8_t *mem = w->count < w->cap ? malloc((size_t)s->code_size + s->ctl_size) : NULL;
        if (mem) {
            memcpy(mem, s->code, s->code_size);
            memcpy(mem + s->code_size, s->ctl, s->ctl_size);
            i = w->count++;
            w->s[i] = *s;
            w->s[i].mem = mem, w->s[i].code = mem, w->s[i].ctl = mem + s->code_size, w->s[i].hash = h;
            w->seen[at] = i + 1;
        }
    }
    pthread_mutex_unlock(&w->lock);
    return i;
}

static bool grow(uint8_t **p, size_t *cap, size_t want) {
    if (want <= *cap) return true;
    uint8_t *m = realloc(*p, want + want / 4);
    if (!m) return false;
    *p = m, *cap = want + want / 4;
    return true;
}
static void *walk_worker(void *arg) {
    Walk *w = arg;
    FILE *f = fopen(w->image, "rb");
    uint8_t *in = NULL, *file = NULL, *one = NULL;
    size_t in_cap = 0, file_cap = 0, one_cap = 0;
    if (!f) atomic_store(&w->failed, 1);
    for (int i; f && !atomic_load(&w->failed) && (i = atomic_fetch_add(&w->next, 1)) < w->n; atomic_fetch_add(&w->done, 1)) {
        const Entry *e = &w->e[i];
        bool ok = grow(&file, &file_cap, e->size + 1);
        size_t have = 0;
        if (ok && !e->method) {
            ok = !seek64(f, (long long)(w->base + e->off + 53), SEEK_SET) && fread(file, 1, e->size, f) == e->size;
            have = e->size;
        }
        for (uint32_t b = 0; ok && e->method && b < e->nblocks; b++) {
            uint64_t from = rd64(e->blocks + 16 * b), to = rd64(e->blocks + 16 * b + 8), left = e->size - have;
            size_t out = left < 65536 ? left : 65536;
            ok = to > from && to - from < (1u << 24) && grow(&in, &in_cap, to - from) && !seek64(f, (long long)(w->base + from), SEEK_SET) &&
                 fread(in, 1, to - from, f) == to - from && zlib_unpack(in, to - from, file + have, out);
            have += out;
        }
        if (!ok || have != e->size) { atomic_store(&w->failed, 1); break; }
        int *list = NULL, n = 0, cap = 0;
        for (size_t p = 12; p + 8 < have; p++) {
            const uint8_t *z = memchr(file + p, 0x78, have - p);
            if (!z) break;
            p = (size_t)(z - file);
            uint32_t size = rd32(z - 12), packed = rd32(z - 4);
            if (rd32(z - 8) || size < 0x60 || size > (1u << 24) || packed < 8 || packed > have - p) continue;
            UpakShader s;
            if (!grow(&one, &one_cap, size) || !zlib_unpack(z, packed, one, size) || !shader_parse(one, size, &s)) continue;
            if (n + 1 >= cap) {
                int *more = realloc(list, sizeof *list * (size_t)(cap = cap ? cap * 2 : 64));
                if (!more) break;
                list = more;
            }
            int k = shader_keep(w, &s);
            if (k >= 0) list[++n] = k;
            p += packed - 1;
        }
        if (list) list[0] = n;
        w->list[i] = list;
    }
    if (f) fclose(f);
    free(in), free(file), free(one);
    return NULL;
}

bool upak_read_shaders(const char *image, uint64_t off, uint64_t size, int threads, void (*progress)(int permille), UpakShaders *out) {
    memset(out, 0, sizeof *out);
    const char *why = "not readable";
    uint8_t foot[44], *index = NULL;
    Entry *e = NULL;
    Walk *w = NULL;
    int n = 0;
    FILE *f = fopen(image, "rb");
    if (!f || size < 44 || seek64(f, (long long)(off + size - 44), SEEK_SET) || fread(foot, 1, 44, f) != 44) goto done;
    uint64_t ioff = rd64(foot + 8), isize = rd64(foot + 16);
    why = "not a pak of version 4";
    if (rd32(foot) != 0x5A6F12E1 || rd32(foot + 4) != 4) goto done;
    why = "its index isn't readable";
    if (isize > (256u << 20) || ioff > size || isize > size - ioff || !(index = malloc(isize)) || seek64(f, (long long)(off + ioff), SEEK_SET) ||
        fread(index, 1, isize, f) != isize) goto done;
    Cur c = {index, index + isize, false};
    cur_name(&c, NULL);
    uint32_t files = cur32(&c);
    if (c.bad || files > (1u << 22) || !(e = malloc(sizeof *e * (files ? files : 1)))) goto done;
    for (uint32_t i = 0; i < files; i++) {
        bool wanted = false;
        cur_name(&c, &wanted);
        const uint8_t *h = cur(&c, 48);
        if (!h) goto done;
        Entry x = {.off = rd64(h), .size = rd64(h + 16), .method = rd32(h + 24)};
        if (x.method) x.nblocks = cur32(&c), x.blocks = cur(&c, 16 * (uint64_t)x.nblocks);
        const uint8_t *t = cur(&c, 5);
        if (!t) goto done;
        if (!wanted) continue;
        why = "encrypted, or packed another way";
        if (t[0] || x.method > 1 || (x.method && rd32(t + 1) != 65536 && x.nblocks > 1)) goto done;
        why = "its index isn't readable";
        if (x.size > (1u << 30) || x.off > size || (!x.method && x.size > size - x.off)) goto done;
        if (x.size >= 0x60) e[n++] = x;
    }
    why = "out of memory";
    if (!(w = calloc(1, sizeof *w)) || !(w->list = calloc((size_t)(n ? n : 1), sizeof *w->list))) goto done;
    w->image = image, w->base = off, w->e = e, w->n = n;
    pthread_mutex_init(&w->lock, NULL);
    pthread_t th[64];
    int started = 0;
    if (threads > 64) threads = 64;
    while (started < threads && !pthread_create(&th[started], NULL, walk_worker, w)) started++;
    if (!started) walk_worker(w);
    for (int i = 0; i < started; i++) {
        if (progress) progress(n ? (int)(1000ll * atomic_load(&w->done) / n) : 1000);
        pthread_join(th[i], NULL);
    }
    why = "a file in it isn't readable";
    out->shaders = w->s, out->count = w->count, out->copies = w->copies;
    long total = 0;
    int holding = 0;
    for (int i = 0; i < n; i++) if (w->list[i]) total += w->list[i][0], holding++;
    out->of_file = malloc(sizeof(int) * (size_t)(total + 1)), out->file_start = calloc((size_t)holding + 1, sizeof(int));
    for (int i = 0; out->of_file && out->file_start && i < n; i++) {
        if (!w->list[i]) continue;
        int at = out->file_start[out->files], k = w->list[i][0];
        memcpy(out->of_file + at, w->list[i] + 1, sizeof(int) * (size_t)k);
        out->file_start[++out->files] = at + k;
    }
    if (!atomic_load(&w->failed) && out->of_file && out->file_start) why = "";
done:
    snprintf(out->error, sizeof out->error, "%s", why);
    if (w) {
        for (int i = 0; w->list && i < n; i++) free(w->list[i]);
        if (w->list) pthread_mutex_destroy(&w->lock);
        free(w->list);
        free(w);
    }
    free(e);
    free(index);
    if (f) fclose(f);
    return !out->error[0];
}

void upak_free(UpakShaders *s) {
    for (int i = 0; i < s->count; i++) free(s->shaders[i].mem);
    free(s->shaders), free(s->of_file), free(s->file_start);
    memset(s, 0, sizeof *s);
}
