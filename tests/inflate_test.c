// The game's zlib blocks (runtime/hle/inflate.c) against zlib: whole ones of every size and level, damaged ones, wrong sizes, many threads;
// and the function the game calls, with its own code as the way out. No game files. `make test-inflate`.
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <zlib.h>

#include "../runtime/rt.h"
#include "../runtime/hle/inflate.h"

static _Atomic int fails;
static void ok(bool is, const char *what) { printf("%s: %s\n", is ? "ok" : "FAIL", what), fails += !is; }
#ifndef LOG
void rt_log(const char *f, ...) { (void)f; }
#endif
void yoshi_uncompress(Cpu *c, GuestFn orig);

static void fill(uint8_t *p, size_t n, unsigned seed) {  // runs, repeats and noise
    for (size_t i = 0; i < n;) {
        seed = seed * 1103515245u + 12345u;
        size_t k = (seed >> 16) % 300 + 1;
        for (size_t j = 0; j < k && i < n; j++, i++)
            p[i] = seed >> 30 == 0 ? (uint8_t)seed : seed >> 30 == 1 && i > 5000 ? p[i - 4999] : (uint8_t)((seed = seed * 69069u + 1) >> 24);
    }
}
static void *many(void *a) {
    unsigned seed = (unsigned)(uintptr_t)a;
    static const size_t sizes[] = {1, 2, 15, 16, 17, 100, 5551, 5552, 5553, 65535, 65536, 65537, 262144};
    uint8_t *src = malloc(262144), *out = malloc(262144 + 64), *z = malloc(300000);
    for (int round = 0; round < 40; round++) {
        size_t n = sizes[(size_t)round % (sizeof sizes / sizeof *sizes)];
        fill(src, n, seed + (unsigned)round);
        uLongf zn = 300000;
        compress2(z, &zn, src, n, round % 10);
        memset(out, 0xA5, n + 64);
        bool good = inflate_zlib(z, zn, out, n) && !memcmp(src, out, n);
        for (int i = 0; i < 64; i++) good &= out[n + i] == 0xA5;  // (nothing written past the end)
        if (!good) printf("FAIL: size %zu level %d\n", n, round % 10), fails++;
    }
    free(src), free(out), free(z);
    return NULL;
}
static int g_orig;
static void original(Cpu *c) { g_orig++, c->x[0] = 0x55; }

int main(void) {
    pthread_t t[24];
    for (uintptr_t i = 0; i < 24; i++) pthread_create(&t[i], NULL, many, (void *)(i * 1000 + 1));
    for (int i = 0; i < 24; i++) pthread_join(t[i], NULL);
    ok(!fails, "whole blocks of every size and level, in 24 threads");

    enum { N = 65536 };
    static uint8_t src[N], out[N + 64], z[N * 2], bad[N * 2];
    fill(src, N, 7);
    uLongf zn = sizeof z;
    compress2(z, &zn, src, N, 9);
    int wrong = 0;
    for (size_t i = 0; i < zn; i += zn / 997 + 1) {  // a bit turned anywhere: never taken for good with other bytes
        memcpy(bad, z, zn), bad[i] ^= 1u << (i & 7);
        if (inflate_zlib(bad, zn, out, N) && memcmp(out, src, N)) wrong++;
    }
    ok(!wrong, "damaged blocks refused");
    ok(!inflate_zlib(z, zn, out, N - 1) && !inflate_zlib(z, zn, out, N + 1), "another size than the block's refused");
    ok(!inflate_zlib(z, zn / 2, out, N) && !inflate_zlib(z, 5, out, N) && !inflate_zlib(z, 0, out, N), "cut blocks refused");
    memcpy(bad, z, zn), bad[zn - 1] ^= 1;
    ok(!inflate_zlib(bad, zn, out, N), "a wrong checksum refused");

    static Cpu c;
#define CALL(k, from) (memset(&c, 0, sizeof c), g_orig = 0, c.x[0] = (k), c.x[1] = (uintptr_t)out, c.x[2] = N, c.x[3] = (uintptr_t)(from), c.x[4] = zn, yoshi_uncompress(&c, original))
    memset(out, 0, N), CALL(0x21, z);
    ok(!g_orig && c.x[0] == 1 && !memcmp(out, src, N), "the game's call: libdeflate's answer");
    CALL(1, bad);
    ok(g_orig == 1 && c.x[0] == 0x55 && c.x[1] == (uintptr_t)out && c.x[3] == (uintptr_t)bad, "a damaged one: the game's own code, with the same arguments");
    CALL(2, z);
    ok(g_orig == 1, "another format: the game's own code");

    struct timespec a, b;
    clock_gettime(CLOCK_MONOTONIC, &a);
    for (int i = 0; i < 2000; i++) inflate_zlib(z, zn, out, N);
    clock_gettime(CLOCK_MONOTONIC, &b);
    double mine = (double)(b.tv_sec - a.tv_sec) + (double)(b.tv_nsec - a.tv_nsec) / 1e9;
    for (int i = 0; i < 2000; i++) { uLongf n = N; uncompress(out, &n, z, zn); }
    clock_gettime(CLOCK_MONOTONIC, &a);
    double zl = (double)(a.tv_sec - b.tv_sec) + (double)(a.tv_nsec - b.tv_nsec) / 1e9;
    printf("speed: %.0f MB/s here, %.0f MB/s this system's zlib\n", 2000 * N / mine / 1e6, 2000 * N / zl / 1e6);
    return fails != 0;
}
