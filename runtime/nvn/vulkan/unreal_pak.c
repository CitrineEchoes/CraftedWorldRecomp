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
typedef struct { uint64_t off, size; uint32_t method, nblocks; const uint8_t *blocks; bool global; uint64_t stem; int head; } Entry;  // (blocks: u64 start, end;
// stem: the name without its ending, hashed; head: the file with its names, in Walk.heads, -1: itself)
typedef struct { const uint8_t *p, *end; bool bad; } Cur;
static const uint8_t *cur(Cur *c, uint64_t n) {
    if (c->bad || (uint64_t)(c->end - c->p) < n) { c->bad = true; return NULL; }
    const uint8_t *p = c->p;
    c->p += n;
    return p;
}
static uint32_t cur32(Cur *c) { const uint8_t *p = cur(c, 4); return p ? rd32(p) : 0; }
// A string (length with its final 0; negative: UTF-16). ends: whether it ends with one of the names with shaders
static bool cur_name(Cur *c, bool *wanted, bool *global, bool *head, uint64_t *stem) {
    int32_t n = (int32_t)cur32(c);
    uint64_t bytes = n < 0 ? 2 * (uint64_t)-(int64_t)n : (uint64_t)n;
    const char *s = (const char *)cur(c, bytes);
    if (!s) return false;
    if (wanted) {
        const char *end = n > 0 ? s + n - 1 : s, *dot = end;
        while (dot > s && *dot != '.') dot--;
        *stem = 14695981039346656037ull;
        for (const char *p = s; p < dot; p++) *stem = (*stem ^ (uint8_t)*p) * 1099511628211ull;
        *head = n > 8 && (!memcmp(end - 7, ".uasset", 7) || !memcmp(end - 5, ".umap", 5));
        *wanted = n > 6 && (!memcmp(end - 5, ".uexp", 5) || !memcmp(end - 5, ".umap", 5));
        for (const char *p = s; !*wanted && p + 17 <= end; p++) *wanted = *global = !memcmp(p, "GlobalShaderCache", 17);
    }
    return true;
}

// ---- the walk
#define SEEN (1 << 17)
typedef struct {
    const char *image;
    uint64_t base;
    const Entry *e, *heads;
    int n;
    _Atomic int next, done, failed, unnamed;
    int **list;  // per entry: count, then the shaders' indices
    int **pairs;  // per entry: file_pairs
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
static bool entry_read(Walk *w, FILE *f, const Entry *e, uint8_t **file, size_t *file_cap, uint8_t **in, size_t *in_cap) {
    bool ok = grow(file, file_cap, e->size + 1);
    size_t have = 0;
    if (ok && !e->method) {
        ok = !seek64(f, (long long)(w->base + e->off + 53), SEEK_SET) && fread(*file, 1, e->size, f) == e->size;
        have = e->size;
    }
    for (uint32_t b = 0; ok && e->method && b < e->nblocks; b++) {
        uint64_t from = rd64(e->blocks + 16 * b), to = rd64(e->blocks + 16 * b + 8), left = e->size - have;
        size_t out = left < 65536 ? left : 65536;
        ok = to > from && to - from < (1u << 24) && grow(in, in_cap, to - from) && !seek64(f, (long long)(w->base + from), SEEK_SET) &&
             fread(*in, 1, to - from, f) == to - from && zlib_unpack(*in, to - from, *file + have, out);
        have += out;
    }
    return ok && have == e->size;
}

// ---- which vertex shaders a material's fragment shader is drawn with, by the engine's names
// A material's file holds each shader with its type (TBasePassPS..., TShadowDepthVS...) and, 28 bytes before it, the mesh
// type it is for (FLocalVertexFactory...; none: a material drawn by the engine's own passes): both as {index into the
// names of the .uasset, 0}, last before the code. The engine draws a fragment type with the vertex type of the same name,
// for the same mesh type.
enum { NAME_VS = 1, NAME_PS = 2, NAME_GS = 4, NAME_MESH = 8 };
typedef struct { const char **at; uint8_t *is; uint32_t n; } Names;  // (into the header's bytes: each ends with a 0)
typedef struct { int shader, kind, type, mesh; uint32_t varyings; } Named;
static bool names_read(Names *m, const uint8_t *d, size_t size) {
    Cur c = {d, d + size, false};
    const uint8_t *h = cur(&c, 20);
    if (!h || rd32(h) != 0x9E2A83C1) return false;
    cur(&c, 20 * (uint64_t)cur32(&c));  // (versions)
    cur32(&c);
    if (!cur_name(&c, NULL, NULL, NULL, NULL)) return false;
    cur32(&c);
    uint32_t n = cur32(&c), at = cur32(&c);
    if (c.bad || at > size || n > (size - at) / 9) return false;
    m->at = calloc((size_t)n + 1, sizeof *m->at), m->is = calloc((size_t)n + 1, 1);
    if (!m->at || !m->is) return false;
    c.p = d + at;
    for (uint32_t i = 0; i < n; i++) {
        int32_t l = (int32_t)cur32(&c);
        const char *s = (const char *)cur(&c, l < 0 ? 2 * (uint64_t)-(int64_t)l : (uint64_t)l);
        cur32(&c);
        if (c.bad) return false;
        m->at[i] = l > 0 && !s[l - 1] ? s : "";
        if (strstr(m->at[i], "VertexFactory")) m->is[i] = NAME_MESH;
        else if (*m->at[i] == 'F' || *m->at[i] == 'T')
            m->is[i] = (strstr(m->at[i], "VS") ? NAME_VS : 0) | (strstr(m->at[i], "PS") ? NAME_PS : 0) | (strstr(m->at[i], "GS") ? NAME_GS : 0);
    }
    m->n = n;
    return true;
}
static void shader_names(const Names *m, const uint8_t *g, size_t size, Named *o) {
    int want = o->kind == UPAK_VS ? NAME_VS : o->kind == UPAK_FS ? NAME_PS : 0;
    if (!m->n || !want || size < 36) return;
    for (size_t q = size - 8; q >= 28; q--) {
        uint32_t i = rd32(g + q);
        if (!i || i >= m->n || rd32(g + q + 4) || !(m->is[i] & want)) continue;
        uint32_t v = rd32(g + q - 28);
        o->type = (int)i;
        if (v < m->n && !rd32(g + q - 24) && m->is[v] == NAME_MESH) o->mesh = (int)v;
        return;
    }
}
// Whether vs is the vertex type the engine draws the fragment type ps with
static bool type_match(const char *ps, const char *vs) {
    char want[256];
    const char *t;
    if (!strcmp(ps, "FDepthOnlyPS")) return !strcmp(vs, "TDepthOnlyVS<false>") || !strcmp(vs, "TDepthOnlyVSfalse");
    if (!strncmp(ps, "TShadowDepthPSPixelShadowDepth_", 31)) {
        t = ps + 31;  // (the directional light's: its vertex shader outputs the depth)
        bool flat = !strncmp(t, "NonPerspectiveCorrect", 21);
        snprintf(want, sizeof want, "%s%s", flat ? "OutputDepth" : "", flat ? t + 21 : t);
        if (!strncmp(vs, "TShadowDepthVSForGSVertexShadowDepth_", 37)) return !strcmp(vs + 37, want);
        return !strncmp(vs, "TShadowDepthVSVertexShadowDepth_", 32) && !strcmp(vs + 32, want);
    }
    if (!(t = strstr(ps, "PS"))) return false;
    size_t l = strlen(ps);
    if (l >= 2 && !strcmp(ps + l - 2, "PS")) t = ps + l - 2;
    snprintf(want, sizeof want, "%.*sVS%s", (int)(t - ps), ps, t + 2);
    l = strlen(want);
    if (!strncmp(ps, "TBasePassPS", 11) && l > 8 && !strcmp(want + l - 8, "Skylight")) want[l - 8] = 0;
    return !strcmp(want, vs);
}
// {n, then n times: fragment, vertex or -1}. By its names where they tell; where no vertex type has the name, any of the
// same mesh type and pass; where there is none at all, the engine's own (exec.c pc_scan_pak).
static int *file_pairs(const Names *m, const Named *s, int n) {
    int *out = NULL, k = 0, cap = 0;
    for (int i = 0; i < n; i++) {
        if (s[i].kind != UPAK_FS || !s[i].varyings || s[i].type < 0) continue;
        const char *ps = m->at[s[i].type], *pass = strstr(ps, "ShadowDepth") ? "ShadowDepth" : strstr(ps, "BasePass") ? "BasePass" : "";
        bool any = false;
        for (int how = 0; how < 3 && !any; how++)
            for (int j = 0; j < n && (how < 2 || !any); j++) {
                int vs = -1;
                if (how < 2) {
                    if (s[j].kind != UPAK_VS || s[j].type < 0 || s[j].mesh != s[i].mesh) continue;
                    const char *v = m->at[s[j].type];
                    if (how ? strstr(v, "PositionOnly") || !strstr(v, pass) : !type_match(ps, v)) continue;
                    any = true;
                    if (!(s[i].varyings & ~s[j].varyings)) continue;
                    vs = s[j].shader;
                } else any = true;
                bool seen = false;
                for (int q = 0; q < k && !seen; q++) seen = out[1 + 2 * q] == s[i].shader && out[2 + 2 * q] == vs;
                if (seen) continue;
                if (k == cap) {
                    int *more = realloc(out, sizeof *out * (size_t)(1 + 2 * (cap = cap ? cap * 2 : 32)));
                    if (!more) { if (out) out[0] = k; return out; }
                    out = more;
                }
                out[1 + 2 * k] = s[i].shader, out[2 + 2 * k++] = vs;
            }
    }
    if (out) out[0] = k;
    return out;
}
static const UpakShader *pairs_of;  // (pairs_cmp; upak_read_shaders is not called twice at a time)
static uint32_t pair_left(const int *p) { return p[1] < 0 ? 0 : pairs_of[p[0]].varyings & ~pairs_of[p[1]].varyings; }
static int pairs_cmp(const void *a, const void *b) {
    const int *x = a, *y = b;
    uint32_t p = pair_left(x), q = pair_left(y);
    return x[0] != y[0] ? (x[0] < y[0] ? -1 : 1) : p != q ? (p < q ? -1 : 1) : (x[1] > y[1]) - (x[1] < y[1]);
}
static void pairs_once(UpakShaders *u) {  // (what a vertex shader leaves out makes the version: one pair for each)
    int n = 0;
    pairs_of = u->shaders;
    qsort(u->pairs, (size_t)u->npairs, sizeof *u->pairs, pairs_cmp);
    for (int i = 0; i < u->npairs; i++)
        if (!n || u->pairs[i][0] != u->pairs[n - 1][0] || pair_left(u->pairs[i]) != pair_left(u->pairs[n - 1])) memcpy(u->pairs[n++], u->pairs[i], sizeof *u->pairs);
    u->npairs = n;
}
static int entry_cmp(const void *a, const void *b) {
    const Entry *x = a, *y = b;
    return x->stem < y->stem ? -1 : x->stem > y->stem;
}

static void *walk_worker(void *arg) {
    Walk *w = arg;
    FILE *f = fopen(w->image, "rb");
    uint8_t *in = NULL, *file = NULL, *one = NULL, *head = NULL;
    size_t in_cap = 0, file_cap = 0, one_cap = 0, head_cap = 0;
    if (!f) atomic_store(&w->failed, 1);
    for (int i; f && !atomic_load(&w->failed) && (i = atomic_fetch_add(&w->next, 1)) < w->n; atomic_fetch_add(&w->done, 1)) {
        const Entry *e = &w->e[i];
        size_t have = e->size;
        if (!entry_read(w, f, e, &file, &file_cap, &in, &in_cap)) { atomic_store(&w->failed, 1); break; }
        int *list = NULL, n = 0, cap = 0;
        Named *named = NULL;  // (each shader of the list, with its names)
        Names names = {0};
        bool read_names = false;
        size_t after = 0;  // (the end of the shader before)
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
                if (more) list = more;
                Named *nm = realloc(named, sizeof *named * (size_t)cap);
                if (nm) named = nm;
                if (!more || !nm) break;
            }
            if (!read_names) {  // (the first shader of the file)
                read_names = true;
                const Entry *h = e->head >= 0 ? &w->heads[e->head] : NULL;
                if (!e->global && (!h || !entry_read(w, f, h, &head, &head_cap, &in, &in_cap) || !names_read(&names, head, h->size)))
                    atomic_fetch_add(&w->unnamed, 1);
            }
            int k = shader_keep(w, &s);
            if (k >= 0) {
                list[++n] = k;
                named[n - 1] = (Named){.shader = k, .kind = s.kind, .varyings = s.varyings, .type = -1, .mesh = -1};
                shader_names(&names, file + after, (size_t)(z - file) - after, &named[n - 1]);
            }
            p += packed - 1;
            after = (size_t)(z - file) + packed;
        }
        if (list) list[0] = n;
        w->list[i] = list;
        if (names.n) w->pairs[i] = file_pairs(&names, named, n);
        free(named), free(names.at), free(names.is);
    }
    if (f) fclose(f);
    free(in), free(file), free(one), free(head);
    return NULL;
}

bool upak_read_shaders(const char *image, uint64_t off, uint64_t size, int threads, void (*progress)(int permille), UpakShaders *out) {
    memset(out, 0, sizeof *out);
    const char *why = "not readable";
    uint8_t foot[44], *index = NULL;
    Entry *e = NULL, *heads = NULL;
    Walk *w = NULL;
    int n = 0, nheads = 0;
    FILE *f = fopen(image, "rb");
    if (!f || size < 44 || seek64(f, (long long)(off + size - 44), SEEK_SET) || fread(foot, 1, 44, f) != 44) goto done;
    uint64_t ioff = rd64(foot + 8), isize = rd64(foot + 16);
    why = "not a pak of version 4";
    if (rd32(foot) != 0x5A6F12E1 || rd32(foot + 4) != 4) goto done;
    why = "its index isn't readable";
    if (isize > (256u << 20) || ioff > size || isize > size - ioff || !(index = malloc(isize)) || seek64(f, (long long)(off + ioff), SEEK_SET) ||
        fread(index, 1, isize, f) != isize) goto done;
    Cur c = {index, index + isize, false};
    cur_name(&c, NULL, NULL, NULL, NULL);
    uint32_t files = cur32(&c);
    if (c.bad || files > (1u << 22) || !(e = malloc(sizeof *e * (files ? files : 1))) || !(heads = malloc(sizeof *e * (files ? files : 1)))) goto done;
    for (uint32_t i = 0; i < files; i++) {
        bool wanted = false, global = false, head = false;
        uint64_t stem = 0;
        cur_name(&c, &wanted, &global, &head, &stem);
        const uint8_t *h = cur(&c, 48);
        if (!h) goto done;
        Entry x = {.off = rd64(h), .size = rd64(h + 16), .method = rd32(h + 24), .global = global, .stem = stem, .head = -1};
        if (x.method) x.nblocks = cur32(&c), x.blocks = cur(&c, 16 * (uint64_t)x.nblocks);
        const uint8_t *t = cur(&c, 5);
        if (!t) goto done;
        // (a file's names are in the .uasset or .umap of the same name)
        if (head && !t[0] && x.method <= 1 && (!x.method || rd32(t + 1) == 65536 || x.nblocks <= 1) && x.size <= (1u << 30) && x.off <= size) heads[nheads++] = x;
        if (!wanted) continue;
        why = "encrypted, or packed another way";
        if (t[0] || x.method > 1 || (x.method && rd32(t + 1) != 65536 && x.nblocks > 1)) goto done;
        why = "its index isn't readable";
        if (x.size > (1u << 30) || x.off > size || (!x.method && x.size > size - x.off)) goto done;
        if (x.size >= 0x60) e[n++] = x;
    }
    why = "out of memory";
    if (!(w = calloc(1, sizeof *w)) || !(w->list = calloc((size_t)(n ? n : 1), sizeof *w->list)) ||
        !(w->pairs = calloc((size_t)(n ? n : 1), sizeof *w->pairs))) goto done;
    qsort(heads, (size_t)nheads, sizeof *heads, entry_cmp);
    w->heads = heads;
    for (int i = 0; i < n; i++) {
        const Entry *h = nheads ? bsearch(&e[i], heads, (size_t)nheads, sizeof *heads, entry_cmp) : NULL;
        e[i].head = h ? (int)(h - heads) : -1;
    }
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
    out->shaders = w->s, out->count = w->count, out->copies = w->copies, out->unnamed = atomic_load(&w->unnamed);
    int npairs = 0;
    for (int i = 0; i < n; i++) if (w->pairs[i]) npairs += w->pairs[i][0];
    out->pairs = malloc(sizeof *out->pairs * (size_t)(npairs + 1));
    for (int i = 0; out->pairs && i < n; i++)
        for (int k = 0; w->pairs[i] && k < w->pairs[i][0]; k++)
            memcpy(out->pairs[out->npairs++], w->pairs[i] + 1 + 2 * k, sizeof *out->pairs);
    if (out->pairs) pairs_once(out);
    long total = 0;
    int holding = 0;
    for (int i = 0; i < n; i++) if (w->list[i]) total += w->list[i][0], holding++;
    out->of_file = malloc(sizeof(int) * (size_t)(total + 1)), out->file_start = calloc((size_t)holding + 1, sizeof(int));
    out->global = calloc((size_t)holding + 1, sizeof(bool));
    for (int i = 0; out->of_file && out->file_start && out->global && i < n; i++) {
        if (!w->list[i]) continue;
        int at = out->file_start[out->files], k = w->list[i][0];
        memcpy(out->of_file + at, w->list[i] + 1, sizeof(int) * (size_t)k);
        out->global[out->files] = e[i].global;
        out->file_start[++out->files] = at + k;
    }
    if (!atomic_load(&w->failed) && out->of_file && out->file_start && out->global && out->pairs) why = "";
done:
    snprintf(out->error, sizeof out->error, "%s", why);
    if (w) {
        for (int i = 0; w->list && i < n; i++) free(w->list[i]);
        for (int i = 0; w->pairs && i < n; i++) free(w->pairs[i]);
        free(w->pairs);
        if (w->list) pthread_mutex_destroy(&w->lock);
        free(w->list);
        free(w);
    }
    free(e);
    free(heads);
    free(index);
    if (f) fclose(f);
    return !out->error[0];
}

void upak_free(UpakShaders *s) {
    for (int i = 0; i < s->count; i++) free(s->shaders[i].mem);
    free(s->shaders), free(s->of_file), free(s->file_start), free(s->global), free(s->pairs);
    memset(s, 0, sizeof *s);
}
