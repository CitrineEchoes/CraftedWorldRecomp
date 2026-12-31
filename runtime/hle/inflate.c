// The game's files come packed in zlib blocks, and the game unpacks them with its own zlib (1.2.5, one byte at a time once
// recompiled): the main thread waited for that at the start, on the map and in levels. libdeflate (third_party/libdeflate, only its
// unpacking) does it instead; a block it can't take goes to the game's own code, as before.
// RECOMP_INFLATE=0: always the game's; =check: both, compared; =fail (tests): libdeflate refuses every third block
#include <stdatomic.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include "../../third_party/libdeflate/libdeflate.h"
#include "../hle.h"
#include "../rt.h"
#include "inflate.h"

static uint32_t adler32(const uint8_t *p, size_t n) {
    uint32_t a = 1, b = 0;
    while (n) {
        size_t k = n < 5552 ? n : 5552;  // (the most without b passing 32 bits)
        n -= k;
        for (; k >= 16; k -= 16, p += 16) {
            uint32_t s = 0, t = 0;
            for (int i = 0; i < 16; i++) s += p[i], t += (uint32_t)(16 - i) * p[i];
            b += 16 * a + t, a += s;
        }
        while (k--) a += *p++, b += a;
        a %= 65521, b %= 65521;
    }
    return b << 16 | a;
}

// The decompressors not in use (11 KB each): a thread takes one and puts it back, so there are as many as threads at once
static _Atomic(struct libdeflate_decompressor *) g_free[16];

bool inflate_zlib(const void *in, size_t in_size, void *out, size_t size) {
    const uint8_t *p = in;
    // (deflate, a window of 32 KB at most, no preset dictionary, and the check of the two bytes)
    if (!p || !out || in_size < 6 || (p[0] & 15) != 8 || p[0] >> 4 > 7 || p[1] & 32 || (p[0] << 8 | p[1]) % 31) return false;
    struct libdeflate_decompressor *d = NULL;
    for (int i = 0; i < 16 && !d; i++) d = atomic_exchange(&g_free[i], NULL);
    if (!d && !(d = libdeflate_alloc_decompressor())) return false;
    size_t used = 0;
    enum libdeflate_result r = libdeflate_deflate_decompress_ex(d, p + 2, in_size - 6, out, size, &used, NULL);
    for (int i = 0; i < 16 && d; i++) {
        struct libdeflate_decompressor *none = NULL;
        if (atomic_compare_exchange_strong(&g_free[i], &none, d)) d = NULL;
    }
    libdeflate_free_decompressor(d);
    if (r != LIBDEFLATE_SUCCESS) return false;
    const uint8_t *e = p + 2 + used;
    return ((uint32_t)e[0] << 24 | e[1] << 16 | e[2] << 8 | e[3]) == adler32(out, size);
}

// FCompression::UncompressMemory(flags, out, its size, in, its size, padded, window bits) -> bool; flags' low four bits: 1 zlib
void yoshi_uncompress(Cpu *c, GuestFn orig) {
    enum { OFF, ON, CHECK, FAIL };
    static _Atomic int mode = -1;
    int m = atomic_load_explicit(&mode, memory_order_relaxed);
    if (m < 0) {
        const char *e = getenv("RECOMP_INFLATE");
        m = !e || !*e ? ON : !strcmp(e, "check") ? CHECK : !strcmp(e, "fail") ? FAIL : atoi(e) ? ON : OFF;
        atomic_store(&mode, m);
        LOG("[inflate] the game's files unpacked by %s\n", m == OFF ? "the game's own code" : m == CHECK ? "libdeflate and the game's own code, compared" : "libdeflate");
    }
    uint32_t kind = (uint32_t)c->x[0] & 15, size = (uint32_t)c->x[2], packed = (uint32_t)c->x[4];
    void *out = (void *)(uintptr_t)c->x[1];
    const void *in = (const void *)(uintptr_t)c->x[3];
    static _Atomic unsigned blocks, refused;
    if (m == OFF || kind != 1 || !size || (int32_t)size < 0 || (int32_t)packed < 0) { orig(c); return; }
    unsigned n = atomic_fetch_add_explicit(&blocks, 1, memory_order_relaxed) + 1;
    if (m == CHECK) {
        uint8_t *mine = malloc(size);
        bool ok = mine && inflate_zlib(in, packed, mine, size);  // (before the game's: the two buffers could be one)
        orig(c);
        static _Atomic unsigned differ;
        if (ok != ((uint32_t)c->x[0] & 1) || (ok && memcmp(mine, out, size)))
            LOG("[inflate] block %u DIFFERS (%u -> %u bytes; %u so far)\n", n, packed, size, atomic_fetch_add(&differ, 1) + 1);
        if (n % 1000 == 0) LOG("[inflate] %u blocks compared, %u differ\n", n, atomic_load(&differ));
        free(mine);
        return;
    }
    if (!(m == FAIL && n % 3 == 0) && inflate_zlib(in, packed, out, size)) { c->x[0] = 1; return; }
    if (atomic_fetch_add(&refused, 1) < 8) LOG("[inflate] a block of %u -> %u bytes left to the game's own code\n", packed, size);
    orig(c);
}
