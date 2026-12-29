// Two speed-ups measured against drawing without them, in one run (RECOMP_COMPARE=1: medir-*.bat of the test packages).
//
// The run is cut into blocks of 1.5 s: plain, whole pipelines (exec.c), plain, presents on their own thread (device.c),
// and again. Each block with one of the two is compared with the mean of the plain blocks before and after it, so what
// changes from scene to scene mostly cancels out. The first third of a second of a block isn't counted, and a block with a
// stop of over 100 ms (loading, the window changed) is left out with its comparison.
//
// Log every 30 s ([compare]), the whole run so far: per frame, the plain value, and the difference with its standard error.
#include <math.h>
#include <stdatomic.h>
#include <stdlib.h>
#include <string.h>
#include "../../platform.h"
#include "vk.h"
#include "compare.h"

int g_cmp_mode = -1;             // CMP_*; -1: not measuring
_Atomic int g_cmp_block = -1;    // the block counted now (-1: none, or its start)
_Atomic uint32_t g_cmp_whole_draws;

#define BLOCK_NS 1500000000ull
#define SETTLE_NS 350000000ull
#define RING 8                   // (blocks whose GPU times may still come in)
enum { FRAME, GPU, CPU, PRESENT, SCREEN, SLOW, METRICS };
static const char *const names[METRICS] = {"frame ms", "graphics card ms", "processor ms (all threads)", "render thread in the present ms",
                                           "present to screen ms", "frames over 25 ms, %"};
typedef struct {
    int mode;
    bool bad;
    uint64_t frames, slow, async, whole, dt, cpu, present;
    _Atomic uint64_t gpu, lat, nlat;
} Block;
static Block ring[RING];
typedef struct { bool ok; double m[METRICS]; } Result;
static Result hist[4];           // the last results, newest last: plain, X, plain
static int hist_mode[4];
static struct { double base, sum, sq; int n; } acc[CMP_MODES][METRICS];
static int left_out[CMP_MODES];

void cmp_init(void) {
    const char *e = getenv("RECOMP_COMPARE");
    if (!e || !atoi(e) || g_vk.headless) return;
    g_cmp_mode = CMP_PLAIN;
    LOG("[compare] measuring on %s: blocks of 1.5 s, plain / whole pipelines / plain / presents on their own thread\n", g_vk.props.deviceName);
}
void cmp_gpu(int block, uint64_t ns) {  // (any thread) GPU time of work recorded in that block
    if (block >= 0) atomic_fetch_add(&ring[block % RING].gpu, ns);
}
void cmp_screen(uint64_t ns) {  // (pacing.c's thread) an image reached the screen that long after its present call
    int b = atomic_load(&g_cmp_block);
    if (b >= 0) atomic_fetch_add(&ring[b % RING].lat, ns), atomic_fetch_add(&ring[b % RING].nlat, 1);
}

static Result result_of(const Block *b) {
    Result r = {.ok = !b->bad && b->frames >= 10};
    if (!r.ok) return r;
    double n = (double)b->frames;
    uint64_t nl = atomic_load(&b->nlat);
    r.m[FRAME] = b->dt / n / 1e6;
    r.m[GPU] = atomic_load(&b->gpu) / n / 1e6;
    r.m[CPU] = b->cpu / n / 1e6;
    r.m[PRESENT] = b->present / n / 1e6;
    r.m[SCREEN] = nl ? atomic_load(&b->lat) / (double)nl / 1e6 : NAN;
    r.m[SLOW] = 100.0 * b->slow / n;
    // (the speed-up wasn't really in use: the menu open, no whole pipelines yet)
    if (b->mode == CMP_ASYNC && b->async * 10 < b->frames * 9) r.ok = false;
    if (b->mode == CMP_WHOLE && b->whole < b->frames * 20) r.ok = false;
    return r;
}
static void finish(const Block *b) {
    memmove(hist, hist + 1, 3 * sizeof *hist), memmove(hist_mode, hist_mode + 1, 3 * sizeof *hist_mode);
    hist[3] = result_of(b), hist_mode[3] = b->mode;
    int m = hist_mode[2];
    if (b->mode != CMP_PLAIN || m == CMP_PLAIN) return;
    if (!hist[1].ok || !hist[2].ok || !hist[3].ok) { left_out[m]++; return; }
    for (int i = 0; i < METRICS; i++) {
        double base = (hist[1].m[i] + hist[3].m[i]) / 2, d = hist[2].m[i] - base;
        if (isnan(d)) continue;
        acc[m][i].base += base, acc[m][i].sum += d, acc[m][i].sq += d * d, acc[m][i].n++;
    }
}
static void report(void) {
    static const char *const what[CMP_MODES] = {"", "whole pipelines", "presents on their own thread"};
    for (int m = 1; m < CMP_MODES; m++) {
        LOG("[compare] %s: %d comparisons, %d left out\n", what[m], acc[m][FRAME].n, left_out[m]);
        for (int i = 0; i < METRICS; i++) {
            int n = acc[m][i].n;
            if (n < 2) continue;
            double mean = acc[m][i].sum / n, var = (acc[m][i].sq - n * mean * mean) / (n - 1);
            LOG("[compare]    %-32s plain %7.2f, with it %+.3f (+- %.3f)\n", names[i], acc[m][i].base / n, mean, sqrt(fmax(var, 0) / n));
        }
    }
}

// (render thread, each frame after its present) dt: since the last one; present: in the present; cpu: the process's time
void cmp_frame(uint64_t dt, uint64_t present, uint64_t cpu, bool async) {
    if (g_cmp_mode < 0) return;
    static int block;
    static uint64_t t0, last_report;
    static const int order[4] = {CMP_PLAIN, CMP_WHOLE, CMP_PLAIN, CMP_ASYNC};
    uint64_t now = plat_now_ns();
    if (!t0) { t0 = last_report = now; return; }
    Block *b = &ring[block % RING];
    if (dt > 100000000ull) b->bad = true;
    uint32_t whole = atomic_exchange(&g_cmp_whole_draws, 0);
    if (atomic_load(&g_cmp_block) == block) {
        b->frames++, b->dt += dt, b->cpu += cpu, b->present += present;
        b->slow += dt > 25000000ull, b->async += async, b->whole += whole;
    } else if (now - t0 >= SETTLE_NS) atomic_store(&g_cmp_block, block);  // (from the next frame on)
    if (now - t0 < BLOCK_NS) return;
    atomic_store(&g_cmp_block, -1);
    if (block >= 2) finish(&ring[(block - 2) % RING]);  // (its GPU times are all in by now)
    block++, t0 = now;
    Block *n = &ring[block % RING];
    n->mode = order[block % 4], n->bad = false;
    n->frames = n->slow = n->async = n->whole = n->dt = n->cpu = n->present = 0;
    atomic_store(&n->gpu, 0), atomic_store(&n->lat, 0), atomic_store(&n->nlat, 0);
    g_cmp_mode = n->mode;
    if (now - last_report >= 30000000000ull) last_report = now, report();
}
