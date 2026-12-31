// Yoshi's Crafted World (Unreal Engine 4, main build 7253a3bbe715d092): the runtime's hooks for it (main.c yoshi_boot).
// The main module has almost no symbols (591), so the places below are addresses in that build, found by hand.
#include <math.h>
#include <pthread.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

#include "../platform.h"
#include "../rt.h"
#include "../settings.h"
#include "../hle.h"

GuestFn dispatch_lookup(uint64_t addr);
uint64_t loader_find_symbol(const char *name);
void rt_print_guest_chain(const Cpu *c);

// ---- (debug) RECOMP_FREECHECK=1: UE4's GMalloc (its binned allocator) watched for a block freed twice
// GMalloc's vtable (0x7005b666c0): +0x18 Malloc(size, align), +0x20 Realloc(p, size, align), +0x28 Free(p). The game
// calls them through the vtable, so they pass rt_dispatch, where these wrappers sit (hle_override). A pointer freed
// here is remembered until an allocation hands it out again; freeing it again before that is a double free: logged
// with the guest call chain of both frees. (Calls inside the allocator - Realloc's own Malloc/Free - aren't seen.)
#define YM_MALLOC 0x7000abf434ull
#define YM_REALLOC 0x7000abfde4ull
#define YM_FREE 0x7000ac0464ull

#define FC_BITS 22
#define FC_SIZE (1u << FC_BITS)
#define FC_TOMB 1ull
static uint64_t *g_fc_keys;                 // freed pointers (0: empty, 1: deleted)
static uint64_t *g_fc_lr;                   // the guest lr of the free that put each one there
static pthread_mutex_t g_fc_lock = PTHREAD_MUTEX_INITIALIZER;
static int g_fc_reports;
static __thread int t_fc_depth;  // (inside a hooked call: the allocator's own nested calls aren't counted twice)

static uint32_t fc_hash(uint64_t p) { return (uint32_t)((p >> 4) * 0x9E3779B97F4A7C15ull >> (64 - FC_BITS)); }
static int64_t fc_find(uint64_t p) {
    for (uint32_t h = fc_hash(p), n = 0; n < FC_SIZE; h = (h + 1) & (FC_SIZE - 1), n++) {
        if (!g_fc_keys[h]) return -1;
        if (g_fc_keys[h] == p) return h;
    }
    return -1;
}
static void fc_add(uint64_t p, uint64_t lr) {
    for (uint32_t h = fc_hash(p), n = 0; n < FC_SIZE; h = (h + 1) & (FC_SIZE - 1), n++)
        if (g_fc_keys[h] <= FC_TOMB) { g_fc_keys[h] = p; g_fc_lr[h] = lr; return; }
}
// live GMalloc blocks {pointer, size, lr of the allocation} (pointer 1: deleted), for the memcpy overflow check
static uint64_t (*g_live)[7];  // {p, size, lr, caller lrs (frame chain) x4}
static int64_t live_find(uint64_t p) {
    for (uint32_t h = fc_hash(p), n = 0; n < FC_SIZE; h = (h + 1) & (FC_SIZE - 1), n++) {
        if (!g_live[h][0]) return -1;
        if (g_live[h][0] == p) return h;
    }
    return -1;
}
static uint64_t g_fp_in;  // (the frame pointer at the allocation: x29)
static void live_add(uint64_t p, uint64_t size, uint64_t lr) {
    if (!p) return;
    int64_t i = live_find(p);
    if (i < 0)
        for (uint32_t h = fc_hash(p), n = 0; n < FC_SIZE; h = (h + 1) & (FC_SIZE - 1), n++)
            if (g_live[h][0] <= 1) { i = h; break; }
    if (i < 0) return;
    g_live[i][0] = p, g_live[i][1] = size, g_live[i][2] = lr;
    uint64_t fp = g_fp_in;
    for (int k = 0; k < 4; k++) {
        bool ok = fp >= 0x7000000000ull && fp < 0x7400000000ull && !(fp & 7);
        g_live[i][3 + k] = ok ? *(uint64_t *)(fp + 8) : 0;
        fp = ok ? *(uint64_t *)fp : 0;
    }
}
static void live_del(uint64_t p) {
    int64_t i = p ? live_find(p) : -1;
    if (i >= 0) g_live[i][0] = 1;
}
static void fc_allocated(uint64_t p) {  // (lock held)
    int64_t i = p ? fc_find(p) : -1;
    if (i >= 0) g_fc_keys[i] = FC_TOMB;
}
static void fc_freed(Cpu *c, uint64_t p, const char *what) {  // (lock held)
    if (!p) return;
    int64_t i = fc_find(p);
    if (i < 0) { fc_add(p, c->x[30]); return; }
    if (g_fc_reports++ < 20) {
        LOG("[freecheck] DOUBLE FREE of %llx (%s), first freed from lr %llx; now from:\n", (unsigned long long)p, what,
            (unsigned long long)g_fc_lr[i]);
        rt_print_guest_chain(c);
    }
}

static void ym_malloc(Cpu *c) {
    static GuestFn f;
    if (!f) f = dispatch_lookup(YM_MALLOC);
    uint64_t size = c->x[1], lr = c->x[30];
    static int nzero;
    if (!size && !t_fc_depth && nzero++ < 15) {
        LOG("[freecheck] Malloc(0) from:\n");
        rt_print_guest_chain(c);
    }
    uint64_t fp = c->x[29];
    t_fc_depth++;
    f(c);
    if (--t_fc_depth) return;
    pthread_mutex_lock(&g_fc_lock);
    fc_allocated(c->x[0]);
    g_fp_in = fp;
    live_add(c->x[0], size, lr);
    pthread_mutex_unlock(&g_fc_lock);
}
static void ym_realloc(Cpu *c) {
    static GuestFn f;
    if (!f) f = dispatch_lookup(YM_REALLOC);
    uint64_t old = c->x[1], size = c->x[2];
    Cpu in = *c;  // (the chain of a double free is the caller's)
    // The old block counts as freed before the call: once the call frees it another thread can get it at once, and a
    // mark made afterwards would call that thread's own free a double one.
    if (!t_fc_depth && old) {
        pthread_mutex_lock(&g_fc_lock);
        fc_freed(&in, old, size ? "realloc" : "realloc to 0"), live_del(old);
        pthread_mutex_unlock(&g_fc_lock);
    }
    t_fc_depth++;
    f(c);
    if (--t_fc_depth) return;
    pthread_mutex_lock(&g_fc_lock);
    if (!old || size) {
        fc_allocated(c->x[0]);
        g_fp_in = in.x[29];
        live_add(c->x[0], size, in.x[30]);
    }
    pthread_mutex_unlock(&g_fc_lock);
}
static void ym_free(Cpu *c) {
    static GuestFn f;
    if (!f) f = dispatch_lookup(YM_FREE);
    uint64_t p = c->x[1];
    if (!t_fc_depth) {
        pthread_mutex_lock(&g_fc_lock);
        fc_freed(c, p, "free");
        live_del(p);
        pthread_mutex_unlock(&g_fc_lock);
    }
    t_fc_depth++;
    f(c);
    t_fc_depth--;
}

// memcpy / memmove / memset(dst, ., n) into a live GMalloc block past its end: logged with the block's allocation
static void overflow_check(Cpu *c, const char *what) {
    uint64_t dst = c->x[0], n = c->x[2];
    if (c->x[30] == 0x700248659cull && getenv("RECOMP_LOCKMIP")) LOG("[lockmip] copy %#llx\n", (unsigned long long)n);
    if (!n || t_fc_depth) return;
    pthread_mutex_lock(&g_fc_lock);
    for (uint64_t q = dst & ~15ull, k = 0; k < 256; q -= 16, k++) {  // (the block holding dst: up to 4 KB back)
        int64_t i = live_find(q);
        if (i < 0) continue;
        uint64_t end = q + g_live[i][1];
        if (dst < end && dst + n > end && g_fc_reports++ < 20) {
            LOG("[freecheck] OVERFLOW: %s %#llx bytes to %llx, past the end of block %llx (%#llx bytes, allocated via "
                "%llx < %llx < %llx < %llx); from:\n", what, (unsigned long long)n, (unsigned long long)dst,
                (unsigned long long)q, (unsigned long long)g_live[i][1], (unsigned long long)g_live[i][2],
                (unsigned long long)g_live[i][3], (unsigned long long)g_live[i][4], (unsigned long long)g_live[i][5]);
            rt_print_guest_chain(c);
        }
        break;
    }
    pthread_mutex_unlock(&g_fc_lock);
}
#define MEMWRAP(name)                                                                  \
    static uint64_t g_##name##_addr;                                                   \
    static void ym_##name(Cpu *c) {                                                    \
        static GuestFn f;                                                              \
        if (!f) f = dispatch_lookup(g_##name##_addr);                                  \
        overflow_check(c, #name);                                                      \
        f(c);                                                                          \
    }
MEMWRAP(memcpy)
MEMWRAP(memmove)
MEMWRAP(memset)

// the RHI's texture-mip lock (f_70027f5a84): the staging size it computes (0: 16 bytes, which the copy overruns)
#define YM_LOCKMIP 0x70027f5a84ull
static void ym_lockmip(Cpu *c) {
    static GuestFn f;
    if (!f) f = dispatch_lookup(YM_LOCKMIP);
    uint64_t t = c->x[2], mip = c->x[3] & 0xffffffff;
    uint64_t res = *(uint64_t *)(t + 0x68);
    uint32_t fmt = *(uint32_t *)(res + 0x38), flags = *(uint8_t *)(res + 0x3e);
    uint64_t tab = *(uint64_t *)0x7006036a80ull + fmt * 0x28ull;
    uint64_t sizes = *(uint64_t *)(t + 0x120);
    static int n;
    uint32_t w = *(uint32_t *)(t + 0x80), h = *(uint32_t *)(t + 0x84);
    f(c);
    pthread_mutex_lock(&g_fc_lock);
    int64_t li = live_find(c->x[0]);
    uint64_t got = li >= 0 ? g_live[li][1] : 0;
    pthread_mutex_unlock(&g_fc_lock);
    if (n++ < 3000) {
        LOG("[lockmip] staging %#llx bytes for:\n", (unsigned long long)got);
        LOG("[lockmip] tex %llx kind %u fmt %u flags %#x mip %llu %ux%u x%u, block %ux%u %u bytes; sizes %x %x %x %x\n",
            (unsigned long long)t, *(uint32_t *)(t + 0x60), fmt, flags, (unsigned long long)mip, *(uint32_t *)(t + 0x80),
            *(uint32_t *)(t + 0x84), *(uint32_t *)(t + 0x88), *(uint32_t *)(tab + 8), *(uint32_t *)(tab + 0xc),
            *(uint32_t *)(tab + 0x14), sizes ? ((uint32_t *)sizes)[0] : 0, sizes ? ((uint32_t *)sizes)[1] : 0,
            sizes ? ((uint32_t *)sizes)[2] : 0, sizes ? ((uint32_t *)sizes)[3] : 0);
    }
}

// (debug) RECOMP_TEXDEBUG=1: UTexture::UpdateResource calls that leave no resource (Resource at +0x68)
#define YM_UPDATERES 0x7002481adcull
static void ym_updateres(Cpu *c) {
    static GuestFn f;
    if (!f) f = dispatch_lookup(YM_UPDATERES);
    uint64_t t = c->x[0], vt = *(uint64_t *)t;
    f(c);
    static int n, total;
    total++;
    if (getenv("RECOMP_TEXDEBUG")[0] == '2')
        LOG("[tex] UpdateResource(%llx) -> %llx\n", (unsigned long long)t, (unsigned long long)*(uint64_t *)(t + 0x68));
    if (!*(uint64_t *)(t + 0x68) && n++ < 50)
        LOG("[tex] UpdateResource(%llx, vtable %llx, flags %x) left no resource (call %d)\n", (unsigned long long)t,
            (unsigned long long)vt, *(uint32_t *)(t + 8), total);
}

#define YM_CREATERES 0x70024842f0ull  // (UTexture2D::CreateResource: vtable +0x248)
static void ym_createres(Cpu *c) {
    static GuestFn f;
    if (!f) f = dispatch_lookup(YM_CREATERES);
    uint64_t t = c->x[0];
    f(c);
    static int n;
    if (!c->x[0] || getenv("RECOMP_TEXDEBUG")[0] == '2')
        if (n++ < 300) {
            uint64_t pd = *(uint64_t *)(t + 0xe8);
            uint32_t sx = pd ? *(uint32_t *)pd : 0, sy = pd ? *(uint32_t *)(pd + 4) : 0, fmt = pd ? *(uint32_t *)(pd + 0xc) : 0;
            uint32_t mips = pd ? *(uint32_t *)(pd + 0x18) : 0;
            uint8_t sup = *(uint8_t *)(*(uint64_t *)0x7006036a80ull + fmt * 0x28ull + 0x20);
            uint32_t maxdim = **(uint32_t **)0x700603a2c8ull;
            LOG("[tex] CreateResource(%llx) -> %llx: platform data %llx %ux%u fmt %u (supported %u) mips %u (max dim %u)\n",
                (unsigned long long)t, (unsigned long long)c->x[0], (unsigned long long)pd, sx, sy, fmt, sup, mips, maxdim);
        }
}
// What RECOMP_FREECHECK knows of a block: logged (heaps.c: a block given back to the wrong allocator)
void yoshi_describe_block(uint64_t p) {
    if (!g_live) return;
    pthread_mutex_lock(&g_fc_lock);
    int64_t li = live_find(p), fi = fc_find(p);
    if (li >= 0)
        LOG("[freecheck]   %llx: a live GMalloc block of %#llx bytes, allocated via %llx < %llx < %llx < %llx < %llx\n",
            (unsigned long long)p, (unsigned long long)g_live[li][1], (unsigned long long)g_live[li][2],
            (unsigned long long)g_live[li][3], (unsigned long long)g_live[li][4], (unsigned long long)g_live[li][5],
            (unsigned long long)g_live[li][6]);
    else if (fi >= 0)
        LOG("[freecheck]   %llx: a GMalloc block freed from lr %llx\n", (unsigned long long)p, (unsigned long long)g_fc_lr[fi]);
    else LOG("[freecheck]   %llx: not a GMalloc block\n", (unsigned long long)p);
    pthread_mutex_unlock(&g_fc_lock);
}

// ---- The game's resolution (menu: Internal resolution). Unreal draws at the size of the console command
// "r.SetRes 1920x1080f", which the game gives itself (docked; 1280x720 handheld) with a string of its own: with the
// string changed, the engine makes every target at the size asked for - no scaling of ours in between, which its
// lighting didn't take. The size comes from frame_placement (nvn/vulkan/device.c: the setting and the window), and a new
// one is given to the engine on the game's thread, by the function the game uses when the console is docked.
#define YM_SETRES_TEXT 0x7004758e14ull    // UTF-32, 19 characters and the end
#define YM_APPLY_RES 0x700061ca74ull      // (this, handheld): runs the command
#define YM_WEAK_GET 0x7000dd78c0ull       // (weak pointer) -> its object or 0
#define YM_MODE_SLOTS 0x7006051aa0ull     // two {world, the object of the mode} pairs of weak pointers
static _Atomic uint32_t g_ym_want;        // w << 16 | h (0: nothing asked yet)
static uint32_t g_ym_have = 1920u << 16 | 1080;
static bool g_ym_res_ok;

static bool ym_text_write(uint64_t at, const char *old, const char *text) {  // (old: what must be there, from its start)
    uint32_t *t = (uint32_t *)(uintptr_t)at;
    for (int i = 0; old[i]; i++) if (t[i] != (uint8_t)old[i]) return false;
    uintptr_t a = (uintptr_t)t & ~4095ull, e = ((uintptr_t)(t + strlen(text) + 1) + 4095) & ~4095ull;
    if (plat_protect(a, e - a, PLAT_PROT_RW)) return false;
    for (int i = 0;; i++) { t[i] = (uint8_t)text[i]; if (!text[i]) break; }
    return true;
}
static bool ym_set_res_text(int w, int h) {
    char s[32];
    snprintf(s, sizeof s, "r.SetRes %04dx%04df", w, h);  // (always 19 long)
    return strlen(s) == 19 && ym_text_write(YM_SETRES_TEXT, "r.SetRes ", s);
}
// The size the setting asks for now (every frame, any thread)
void yoshi_want_res(double w, double h) {
    extern uint64_t renderer_present_count(void);
    // RECOMP_YOSHI_RES=<w>x<h>[@<frame>][;<w>x<h>@<frame>...] (tests): from that frame on
    int iw = (int)(w / 2 + 0.5) * 2, ih = (int)(h / 2 + 0.5) * 2;
    for (const char *e = getenv("RECOMP_YOSHI_RES"); e && *e;) {
        int ew, eh;
        long from = 0;
        if (sscanf(e, "%dx%d@%ld", &ew, &eh, &from) >= 2 && (long)renderer_present_count() >= from) iw = ew, ih = eh;
        if ((e = strchr(e, ';'))) e++;
    }
    if (iw < 320 || ih < 180 || iw > 7680 || ih > 4320) return;
    atomic_store(&g_ym_want, (uint32_t)iw << 16 | (uint32_t)ih);
}
// ---- The images a second (menu: Frame rate). The game's own function sets the engine to 30 in the title and on the map and
// to 60 in the levels: 60 everywhere, or the menu's higher rate, which is the vsync timer's too (hle/game_fps.c game_fps_hz).
// The engine runs a fixed step of 1 / rate, so the game's speed goes by the rate given here. RECOMP_YOSHI_FPS=0: as the game has it
#define YM_ENGINE 0x7006036ae8ull  // -> GEngine's place
int game_fps_hz(void);
static uint64_t g_ym_rate_this;
static int g_ym_rate;
void yoshi_frame_rate(Cpu *c, GuestFn orig) {  // (this, at 30?)
    static int on = -1;
    if (on < 0) on = !getenv("RECOMP_YOSHI_FPS") || atoi(getenv("RECOMP_YOSHI_FPS"));
    uint64_t self = c->x[0];
    uint8_t want30 = (uint8_t)c->x[1], *f = (uint8_t *)(uintptr_t)self, also = f[0x41];
    if (!on) { orig(c); LOG("[yoshi] the game's rate: %d\n", want30 || also ? 30 : 60); return; }
    c->x[1] = 0, f[0x41] = 0;
    orig(c);
    f[0x40] = want30, f[0x41] = also;  // (what the game asked for: it may look)
    g_ym_rate_this = self, g_ym_rate = game_fps_hz();
    uint64_t at = *(uint64_t *)(uintptr_t)YM_ENGINE, e = at ? *(uint64_t *)(uintptr_t)at : 0;
    if (e && g_ym_rate > 60) {
        *(float *)(uintptr_t)(e + 0x76c) = (float)g_ym_rate;
        if (*(float *)(uintptr_t)(e + 0x764) < g_ym_rate) *(float *)(uintptr_t)(e + 0x764) = (float)g_ym_rate;
    }
    LOG("[yoshi] rate: %d (the game's: %d)\n", g_ym_rate, want30 || also ? 30 : 60);
}

// The engine's step is 1 / FixedFrameRate however long the frame took: a PC that doesn't reach the rate would play in slow
// motion. So the step follows the clock: exactly 1 / rate while the frames keep up, longer once the game has fallen
// behind by more than a frame or two, 1/30 s at most (the game's own step on the map). Nothing is made up for a stop
// (loading). RECOMP_YOSHI_STEP=0: always 1 / rate; RECOMP_LOG_STEP=1: the game's time against the clock's
//
// And nothing but the display paces the game (nvnQueuePresentTexture waits for its refresh). The game switches the engine between
// two modes (GEngine + 0x768, bit 0; its frame function is at 0x70024b9e00):
// - fixed step: it never waits; 1 / GetMaxTickRate is the game's step, and for a rate other than 60 or 30 that is the
//   running average of the frames' time: the step is put there, or the longer one above would not reach the game;
// - free: the step is the clock's, and it sleeps so as not to go over 1 / that average. After the stops of a load its own waits
//   kept the average low (30 for ~15 s with processor and GPU idle), and a limit of just 60 races the display's refresh: with
//   Windows' sleeps, up to 1 ms late, 57 for as long as it lasted. A limit no frame reaches: no wait.
// The average is ours alone (its weight for each new frame: 0). RECOMP_YOSHI_LIMIT=1: as the engine has it
#define YM_DELTA 0x7006036be8ull  // -> the engine's delta (FApp::DeltaTime, s): written once a frame, what the game's time moves by
#define YM_AVERAGE 0xbe0        // (GEngine) s: UpdateRunningAverageDeltaTime writes it, GetMaxTickRate (0x70024c1f10) reads it
#define YM_AVERAGE_WEIGHT 0x770
#define YM_FIXED 0x768          // (bit 0)
#define YM_SMOOTH_MOST 0x764    // the free mode's highest limit
static void ym_step(void) {
    static int on = -1, log, limit = -1;
    if (limit < 0) limit = getenv("RECOMP_YOSHI_LIMIT") && atoi(getenv("RECOMP_YOSHI_LIMIT"));
    if (on < 0) on = !getenv("RECOMP_YOSHI_STEP") || atoi(getenv("RECOMP_YOSHI_STEP")), log = getenv("RECOMP_LOG_STEP") != NULL;
    uint64_t at = *(uint64_t *)(uintptr_t)YM_ENGINE, e = at ? *(uint64_t *)(uintptr_t)at : 0;
    static uint64_t last;
    static double behind, step, real_sum, game_sum;
    static int n, nfree;
    uint64_t now = plat_now_ns();
    double dt = (now - last) / 1e9;
    if (dt < 0.0005) return;  // (asked again in the same frame)
    last = now;
    if (!e || !g_ym_rate) return;
    double base = 1.0 / g_ym_rate;
    bool fixed = *(uint8_t *)(uintptr_t)(e + YM_FIXED) & 1;
    if (step < base) step = base;
    if (dt > 0.1 || !fixed) behind = 0, step = base;
    if (dt <= 0.1) {
        // (what the game's time really moved by: the engine's own delta)
        real_sum += dt, game_sum += **(double **)(uintptr_t)YM_DELTA, n++, nfree += !fixed;
    }
    if (dt <= 0.1 && fixed) {
        behind += dt - step;
        if (behind < 0) behind = 0;
        double over = behind - 1.5 * base;
        if (over <= 0) behind *= 0.99;  // (a late frame now and then: forgotten)
        step = on && over > 0 ? base + over * 0.15 : base;
        if (step > 1.0 / 30) step = 1.0 / 30, behind = fmin(behind, 0.25);
    }
    *(float *)(uintptr_t)(e + 0x76c) = step == base ? (float)g_ym_rate : (float)(1.0 / step);
    if (!limit) {
        *(float *)(uintptr_t)(e + YM_AVERAGE_WEIGHT) = 0;
        *(float *)(uintptr_t)(e + YM_AVERAGE) = fixed ? (float)step : 0.001f;
        if (!fixed) *(float *)(uintptr_t)(e + YM_SMOOTH_MOST) = 1000;
    }
    if (log && real_sum >= 2) {
        LOG("[yoshi] step: %.1f fps of %d, the game at %.1f%% of its speed, %d of %d frames in the free mode\n", n / real_sum, g_ym_rate,
            100 * game_sum / real_sum, nfree, n);
        real_sum = game_sum = 0, n = nfree = 0;
    }
}

// ---- The picture's shape (menu: Aspect ratio). Each camera's view: wider than 16:9 shows more at the sides (the field of view
// is the horizontal one), taller shows more above and below. The engine keeps the camera's shape with bars otherwise.
float game_wide_shape(void);
void game_wide_frame(void);
extern void yoshi_scene_fit(float *v, float *fov);
void yoshi_camera_view(Cpu *c, GuestFn orig) {  // UCameraComponent::GetCameraView(this, dt, FMinimalViewInfo *)
    uint64_t v = c->x[1];
    orig(c);
    float *fov = (float *)(uintptr_t)(v + 0x18), *aspect = (float *)(uintptr_t)(v + 0x28), *ortho = (float *)(uintptr_t)(v + 0x1c);
    static float test = -1;  // RECOMP_YOSHI_FOV=<degrees> (tests; the "Improved Camera" mods: 64, and 80 for ultrawide)
    if (test < 0) test = getenv("RECOMP_YOSHI_FOV") ? (float)atof(getenv("RECOMP_YOSHI_FOV")) : 0;
    static int log = -1;
    if (log < 0) log = getenv("RECOMP_LOG_CAMERA") != NULL;
    static float seen;
    if (log && fabsf(*fov - seen) > 0.5f) seen = *fov, LOG("[yoshi] camera: fov %.2f aspect %.3f\n", *fov, *aspect);
    if (test > 0) *fov = test;
    yoshi_scene_fit((float *)(uintptr_t)v, fov);  // (players 3 and 4 in a scene)
    if (g_settings.wide_view && *fov > 1 && *fov < 120) {  // (Wider camera: the mods' 64 degrees over the levels' 53.3)
        const float r = 3.14159265f / 360;
        *fov = atanf(tanf(*fov * r) * 1.244f) / r;
    }
    float k = game_wide_shape();
    if (k == 1.0f || fabsf(*aspect - 16.0f / 9) > 0.02f) return;
    *aspect *= k;
    if (k > 1 && *fov > 1 && *fov < 170) {
        const float r = 3.14159265f / 360;
        *fov = atanf(tanf(*fov * r) * k) / r, *ortho *= k;
    }
}

// The interface's pieces that cover the picture, made for 16:9 (1280x720 units): at another shape the cardboard curtains
// left a strip of the scene uncovered. UWidget::UpdateRenderTransform(this) puts a widget's transform on screen; for
// these it gets one that covers the whole picture, the widget's own one (which the animations write) left as it is.
#define YM_NAMES 0x700604f9f0ull  // -> the engine's name table: chunks of 16384 names
#define YM_UPDATE_TRANSFORM 0x70019a265cull
static float g_ui_w = 1280, g_ui_h = 720;  // the interface's canvas
void yoshi_canvas(float *w, float *h) { *w = g_ui_w, *h = g_ui_h; }  // (hle/input.c: the touch screen's units too)
static const char *ym_name(uint64_t obj) {
    uint64_t tab = obj ? *(uint64_t *)(uintptr_t)YM_NAMES : 0;
    uint32_t i = tab ? *(uint32_t *)(uintptr_t)(obj + 0x18) : 0;
    uint64_t chunk = tab && i < 256 * 16384 ? ((uint64_t *)(uintptr_t)tab)[i / 16384] : 0;
    uint64_t e = chunk ? ((uint64_t *)(uintptr_t)chunk)[i % 16384] : 0;
    return e ? (const char *)(uintptr_t)(e + 0x10) : "";
}
// COVER: the whole picture, around its middle; BOTTOM: its height, anchored to the picture's bottom edge
// (its cardboard gets the width: STRIP, FLAKE - the title and the figures keep their shape and place; STRIP too: the band of a finished errand, the paper of the capsules won); TAPE: its width.
// The Collection screen, a 16:9 page in the middle: LEFT: to the picture's left edge, CORNER: and its bottom; SIDE: the board under the tabs, its
// height; PAPER: from the tabs to the right edge.
// LOADING: "Loading...", placed from the picture's middle: on the strip of cardboard at the bottom, as BOTTOM puts it, and in the corner.
enum { YM_COVER = 1, YM_COVER_BOTTOM, YM_TAPE, YM_LEFT, YM_CORNER, YM_SIDE, YM_PAPER, YM_LOADING, YM_STRIP, YM_FLAKE,
       YM_HUD_LEFT, YM_HUD_RIGHT, YM_HUD_EDGE_LEFT, YM_HUD_EDGE_RIGHT, YM_RESULT, YM_BAR_TOP, YM_BAR_BOTTOM, YM_BAR_SKIP };
// BAR_*: the scenes' bars: the picture's width, or out of it (the menu's "Cutscene bars"); SKIP: the text to skip the scene, over
// the bottom one: without bars, nearer the edge.
// RESULT: the results' green board, to the sides and the bottom (it has room above), its light band staying behind the flowers.
// The menu's "HUD position", in pictures wider than 16:9. The game keeps a level's counters in a 16:9 box in the middle
// (HUD_LEFT / _RIGHT: the side of it they are on) and its notices at the picture's own edges (HUD_EDGE_*): all of them go
// to the same place between the two. slide: how far a piece's animation moves it out to hide it - hidden, it is past
// the picture's real edge at every position, not in sight beside the box.
static bool ym_guest(uint64_t p) { return p >= 0x7000000000ull && p < 0x7310000000ull && !(p & 7); }
static int ym_cover_kind(uint64_t w, float *slide) {
    static const struct { const char *widget, *in; int kind; float slide; } covers[] = {
        {"LoadingBgGp", "Loading_Short_C", YM_COVER}, {"LoadingBgGp", "Loading_Long_C", YM_COVER_BOTTOM},
        {"LoadingSlideBGGp", "SlideWipe_C", YM_COVER}, {"LoadingTextGp", "Loading_Text_C", YM_LOADING},
        {"TopParts", "Loading_Long_C", YM_STRIP}, {"WhiteParts", "Loading_Long_C", YM_STRIP}, {"BottomParts", "Loading_Long_C", YM_STRIP},
        {"BossTopParts", "Loading_Long_C", YM_STRIP}, {"BossBottomParts", "Loading_Long_C", YM_STRIP},
        {"FlakeParts", "Loading_Long_C", YM_FLAKE},
        {"TapeTop", "DemoLetterBox_C", YM_BAR_TOP}, {"TapeBottom", "DemoLetterBox_C", YM_BAR_BOTTOM}, {"SkipTextGp", "DemoLetterBox_C", YM_BAR_SKIP},
        {"InvalidationBox_1", "Collection_C", YM_TAPE}, {"InvalidationBox_0", "Collection_C", YM_SIDE},
        {"TabGp", "Collection_C", YM_LEFT}, {"ReturnButton", "Collection_C", YM_CORNER},
        {"ChangeMaskGp", "Collection_List_C", YM_PAPER},
        {"ResultWindowImg", "CourseResult2_C", YM_RESULT},
        {"ModelBase", "QuestClear_C", YM_STRIP}, {"GachaPopupBase", "GachaGacha_Result_C", YM_STRIP},
        {"Coin", "CourseWidget_C", YM_HUD_LEFT, 320}, {"score", "CourseWidget_C", YM_HUD_RIGHT, 320}, {"Time", "CourseWidget_C", YM_HUD_RIGHT, 300},
        {"CollectionWindowGp", "CollectionWindow_C", YM_HUD_EDGE_LEFT, 180}, {"ChallengeWindowGp", "BossChallengeWindow_C", YM_HUD_EDGE_LEFT, 180},
        {"HideAndSeekGp", "HideAndSeekWindow_C", YM_HUD_EDGE_RIGHT},
    };
    uint32_t num = *(uint32_t *)(uintptr_t)(w + 0x1c);
    const char *n = ym_name(w);
    char full[64];
    if (num && (n[0] == 'I')) snprintf(full, sizeof full, "%.40s_%u", n, num - 1), n = full;  // (a name's number is kept apart)
    for (size_t i = 0; i < sizeof covers / sizeof *covers; i++) {
        if ((n[0] ^ covers[i].widget[0]) & ~0x20 || strcasecmp(n, covers[i].widget)) continue;  // (the engine's names: any case)
        uint64_t tree = *(uint64_t *)(uintptr_t)(w + 0x20), user = ym_guest(tree) ? *(uint64_t *)(uintptr_t)(tree + 0x20) : 0;
        uint64_t cls = ym_guest(user) ? *(uint64_t *)(uintptr_t)(user + 0x10) : 0;
        if (ym_guest(cls) && !strcmp(ym_name(cls), covers[i].in)) { *slide = covers[i].slide; return covers[i].kind; }
    }
    return 0;
}
#define YM_OBJECTS 0x7006207820ull  // -> the engine's objects: 24 bytes each, by the index an object has at +0xc
static bool ym_alive(uint64_t obj) {
    uint64_t list = *(uint64_t *)(uintptr_t)YM_OBJECTS;
    uint32_t i = *(uint32_t *)(uintptr_t)(obj + 0xc);
    return list && i < *(uint32_t *)(uintptr_t)(YM_OBJECTS + 0xc) && *(uint64_t *)(uintptr_t)(list + 24ull * i) == obj;
}
// RECOMP_LOG_WIDGETS=<class> (tests; *<part>: every class with that in its name): the pieces of that interface class, with their transform and slot, when one of its covers is placed
static void ym_log_widgets(const char *in) {
    uint64_t list = *(uint64_t *)(uintptr_t)YM_OBJECTS;
    uint32_t n = *(uint32_t *)(uintptr_t)(YM_OBJECTS + 0xc);
    for (uint32_t i = 0; list && i < n; i++) {
        uint64_t w = *(uint64_t *)(uintptr_t)(list + 24ull * i);
        uint64_t tree = ym_guest(w) ? *(uint64_t *)(uintptr_t)(w + 0x20) : 0, user = ym_guest(tree) ? *(uint64_t *)(uintptr_t)(tree + 0x20) : 0;
        uint64_t cls = ym_guest(user) ? *(uint64_t *)(uintptr_t)(user + 0x10) : 0;
        if (!ym_guest(cls) || (*in == '*' ? !strstr(ym_name(cls), in + 1) : strcmp(ym_name(cls), in)) || strcmp(ym_name(tree), "WidgetTree")) continue;
        uint64_t slot = *(uint64_t *)(uintptr_t)(w + 0x28), type = *(uint64_t *)(uintptr_t)(w + 0x10);
        char t[512];
        int at = 0;
        const float *f = (const float *)(uintptr_t)(w + 0x90);
        at += snprintf(t + at, sizeof t - at, "move %.1f %.1f scale %.2f %.2f", f[0], f[1], f[2], f[3]);
        if (ym_guest(slot)) {
            uint64_t parent = *(uint64_t *)(uintptr_t)(slot + 0x28), st = *(uint64_t *)(uintptr_t)(slot + 0x10);
            at += snprintf(t + at, sizeof t - at, " | %s in %s |", ym_guest(st) ? ym_name(st) : "?", ym_guest(parent) ? ym_name(parent) : "?");
            for (int k = 0; k < 12; k++) at += snprintf(t + at, sizeof t - at, " %.4g", ((const float *)(uintptr_t)(slot + 0x38))[k]);
        }
        LOG("[widget] %s: %s (%s) %s\n", ym_name(cls), ym_name(w), ym_guest(type) ? ym_name(type) : "?", t);
    }
}
static uint64_t g_covers[32];  // (those seen: put on screen again when the picture's shape changes)
void yoshi_widget_transform(Cpu *c, GuestFn orig) {
    uint64_t w = c->x[0];
    float slide = 0;
    int kind = ym_cover_kind(w, &slide);
    if (!kind) { orig(c); return; }
    int free = -1;
    static int full;
    if (full) for (int i = full = 0; i < 32; i++) if (!ym_alive(g_covers[i])) g_covers[i] = 0;  // (a past level's)
    for (int i = 0; i < 32; i++) {
        if (g_covers[i] == w) { free = -1; break; }
        if (!g_covers[i] && free < 0) free = i;
        if (i == 31 && free < 0) full = 1;
    }
    if (free >= 0) {
        g_covers[free] = w;
        const char *in = getenv("RECOMP_LOG_WIDGETS");
        if (in) ym_log_widgets(in);
    }
    float *t = (float *)(uintptr_t)(w + 0x90), own[4];  // translation, scale
    memcpy(own, t, sizeof own);
    float dx = (g_ui_w - 1280) / 2, dy = (g_ui_h - 720) / 2, k = fmaxf(g_ui_w / 1280, g_ui_h / 720);
    switch (kind) {
    case YM_COVER_BOTTOM: k = g_ui_h / 720, t[1] -= dy / k;  // fall through
    case YM_COVER:
        for (int i = 0; i < 4; i++) t[i] *= k;
        break;
    case YM_FLAKE: t[0] += 95 * (g_ui_w / 1280 - 1);  // (1470 wide from the left edge: its middle is 95 right of the picture's)  fall through
    case YM_STRIP: t[2] *= g_ui_w / 1280; break;
    case YM_BAR_SKIP: if (!g_settings.scene_bars) t[1] += 40; break;  // (its bottom is 64 over the picture's, the bar 56 high)
    case YM_BAR_TOP: case YM_BAR_BOTTOM:
        if (!g_settings.scene_bars) t[1] += kind == YM_BAR_TOP ? -g_ui_h : g_ui_h;  // fall through
    case YM_TAPE: t[0] += dx, t[2] *= g_ui_w / 1280; break;
    case YM_CORNER: t[1] += dy;  // fall through
    case YM_LEFT: t[0] -= dx; break;
    case YM_HUD_LEFT: case YM_HUD_RIGHT: case YM_HUD_EDGE_LEFT: case YM_HUD_EDGE_RIGHT: {
        float side = kind == YM_HUD_LEFT || kind == YM_HUD_EDGE_LEFT ? -1 : 1, at = g_settings.hud_edges / 100.0f;
        float hidden = slide > 0 ? fminf(fmaxf(t[0] * side / slide, 0), 1) : 0;
        at += (1 - at) * hidden;
        t[0] += side * dx * (kind <= YM_HUD_RIGHT ? at : at - 1);
        break;
    }
    case YM_RESULT:  // (1280 x 800, its middle 320 from the 16:9 box's top, the band's 272)
        t[2] *= g_ui_w / 1280, t[1] += 48 * dy / 448, t[3] *= 1 + dy / 448;
        break;
    case YM_SIDE: t[3] *= 1 + 2 * dy / 600; break;  // (600 high)
    case YM_LOADING: t[0] += dx, t[1] += dy - 52 * (g_ui_h / 720 - 1); break;  // (its middle is 52 over the bottom edge at 16:9)
    case YM_PAPER: {  // (it goes from 493 left of the middle to 723 right of it)
        float l = 493 + dx * 1.07f, r = fmaxf(723, g_ui_w / 2);
        t[0] += (r - l) / 2 - 115, t[2] *= (l + r) / 1216;
        break;
    }
    }
    orig(c);
    memcpy(t, own, sizeof own);
}
// The map's menu with its amiibo button disabled, as amiibo aren't supported: greyed like the game's own disabled ones.
// (Not hidden: the cursor stops on disabled buttons too.) The widgets' set-up(this), once a menu is made
#define YM_MENU_VTABLE 0x70058bc598ull      // UIButtonMenuBase
#define YM_BUTTON_DISABLE 0x70006962a8ull   // (button, bool)
void yoshi_menu_set_up(Cpu *c, GuestFn orig) {
    uint64_t w = c->x[0];
    orig(c);
    if (*(uint64_t *)(uintptr_t)w != YM_MENU_VTABLE || strcmp(ym_name(*(uint64_t *)(uintptr_t)(w + 0x10)), "MainMenu2_C")) return;
    uint64_t b = *(uint64_t *)(uintptr_t)(w + 0x3e0);  // (Button_06)
    if (!ym_guest(b)) return;
    Cpu keep = *c;
    c->x[0] = b, c->x[1] = 1;
    guest_call(c, YM_BUTTON_DISABLE);
    *c = keep;
}
static void ym_covers(Cpu *c) {
    static float w = 1280, h = 720;
    static int hud = 100;
    static bool bars = true;
    if (w == g_ui_w && h == g_ui_h && hud == g_settings.hud_edges && bars == g_settings.scene_bars) return;
    w = g_ui_w, h = g_ui_h, hud = g_settings.hud_edges, bars = g_settings.scene_bars;
    Cpu keep = *c;
    for (int i = 0; i < 32; i++) {
        if (!g_covers[i]) continue;
        float slide;
        if (!ym_alive(g_covers[i]) || !ym_cover_kind(g_covers[i], &slide)) { g_covers[i] = 0; continue; }  // (no longer there)
        c->x[0] = g_covers[i];
        guest_call(c, YM_UPDATE_TRANSFORM);
    }
    *c = keep;
}

// ---- The red coins that look golden (RedCoin_Secret_C), red from the start (the menu's "Always show red coins"). The game shows
// them so itself in Mellow Mode: each asks for the mode as it begins, and is told when it changes. With the option, those coins
// alone are told it is on.
#define YM_MELLOW_ASKED 0x70008fd484ull   // OmCourseUtility.IsEnjoyMode as the blueprints call it: (, their frame, the answer)
#define YM_MELLOW 0x7000058c14ull         // (an object of the level) -> Mellow Mode is on
#define YM_COIN_MODE 0x70008a8fdcull      // (a coin, the mode): its BpEvent_OnChangeEnjoyMode
#define YM_COIN_TOLD_0 0x70004a49ecull    // the same, as the game calls it as the mode changes: by vtables only
#define YM_COIN_TOLD_1 0x70004a4b64ull    // (0x368 into the coin)
static bool ym_secret_coin(uint64_t o) {
    uint64_t cls = ym_guest(o) ? *(uint64_t *)(uintptr_t)(o + 0x10) : 0;
    return ym_guest(cls) && !strncmp(ym_name(cls), "RedCoin_Secret", 14);
}
static void ym_mellow_asked(Cpu *c) {
    uint64_t frame = c->x[1], answer = c->x[2];
    dispatch_lookup(YM_MELLOW_ASKED)(c);
    if (!g_settings.show_red_coins || !ym_secret_coin(*(uint64_t *)(uintptr_t)(frame + 0x18))) return;
    // (it asks twice: as it begins - "if not, jump to 434", what makes it golden - and when an egg is aimed at one had before, not ours)
    const uint8_t *code = *(const uint8_t **)(uintptr_t)(frame + 0x20);
    uint32_t to;
    if (!code || code[0] != 7) return;
    memcpy(&to, code + 1, 4);
    if (to == 434) *(uint8_t *)(uintptr_t)answer = 1;
}
static void ym_coin_told_0(Cpu *c) {
    if (g_settings.show_red_coins && ym_secret_coin(c->x[0])) c->x[1] = 1;
    dispatch_lookup(YM_COIN_TOLD_0)(c);
}
static void ym_coin_told_1(Cpu *c) {
    if (g_settings.show_red_coins && ym_secret_coin(c->x[0] - 0x368)) c->x[1] = 1;
    dispatch_lookup(YM_COIN_TOLD_1)(c);
}
static void ym_red_coins(Cpu *c) {  // (the option changed: those of the level are told)
    static bool shown;
    static int first = 1;
    if (first) first = 0, shown = g_settings.show_red_coins;
    if (shown == g_settings.show_red_coins) return;
    shown = g_settings.show_red_coins;
    Cpu keep = *c;
    int told = 0;
    for (uint32_t i = 0; i < *(uint32_t *)(uintptr_t)(YM_OBJECTS + 0xc); i++) {
        uint64_t o = *(uint64_t *)(uintptr_t)(*(uint64_t *)(uintptr_t)YM_OBJECTS + 24ull * i);
        if (!ym_secret_coin(o)) continue;
        uint64_t in = *(uint64_t *)(uintptr_t)(o + 0x20), cls = ym_guest(in) ? *(uint64_t *)(uintptr_t)(in + 0x10) : 0;
        if (!ym_guest(cls) || strcmp(ym_name(cls), "Level")) continue;  // (not the class's own model)
        bool on = shown;
        if (!on) c->x[0] = o, guest_call(c, YM_MELLOW), on = c->x[0] & 1;
        c->x[0] = o, c->x[1] = on;
        guest_call(c, YM_COIN_MODE);
        told++;
    }
    *c = keep;
    LOG("[yoshi] red coins %s: %d told\n", shown ? "shown" : "as the game's", told);
}

// The menus' glove, put on its button: (this, the button's transform on the screen {2x2, x, y}, where). To undo the scale k
// it takes away half its size times (k - 1) where (1 - 1 / k) is right, so it moved up and left as the picture grew: at 4K
// it pointed at the button above. Here always the place it has at 1920x1080, k = 1.5 (a sixth of that half off). Reached by vtables only: this, and two that begin 0x380 into the object
#define YM_GLOVE_PLACE 0x70006980c0ull
#define YM_WIDGET_SIZE 0x70019a609cull  // UWidget::GetDesiredSize
static float g_ui_scale;
static void ym_glove(Cpu *c, uint64_t entry, uint64_t inside) {
    uint64_t w = c->x[0] - inside;
    float t[6], size[2], k = g_ui_scale;
    if (k > 0 && *(uint8_t *)(uintptr_t)(w + 0x38c)) {
        const float *pivot = (const float *)(uintptr_t)(w + 0xac);
        memcpy(t, (const void *)(uintptr_t)c->x[1], sizeof t);
        Cpu keep = *c;
        c->x[0] = w;
        guest_call(c, YM_WIDGET_SIZE);
        memcpy(&size[0], &c->v[0], 4), memcpy(&size[1], &c->v[1], 4);
        *c = keep;
        for (int i = 0; i < 2; i++) t[4 + i] += size[i] * pivot[i] * (k - 1 - (1 - 1 / k) - 1 / 6.0f) * k;
        c->x[1] = (uint64_t)(uintptr_t)t;
    }
    // RECOMP_YOSHI_GLOVES=1 (tests): the opening's gloves, which have no scale of their own to undo (+0x38c)
    static int on = -1, n;
    if (on < 0) on = getenv("RECOMP_YOSHI_GLOVES") != NULL;
    if (on && !*(uint8_t *)(uintptr_t)(w + 0x38c) && n++ % 40 < 4) {
        const float *m = (const float *)(uintptr_t)c->x[1], *at = (const float *)(uintptr_t)c->x[2], *pivot = (const float *)(uintptr_t)(w + 0xac), *slot = (const float *)(uintptr_t)(w + 0x1d0);
        Cpu keep = *c;
        c->x[0] = w;
        guest_call(c, YM_WIDGET_SIZE);
        memcpy(&size[0], &c->v[0], 4), memcpy(&size[1], &c->v[1], 4);
        *c = keep;
        LOG("[glove] %llx scale %.3f, interface %.0f x %.0f: at %.1f %.1f, turn %.3f %.3f %.3f %.3f + %.1f %.1f, size %.1f %.1f, pivot %.2f %.2f, slot", (unsigned long long)w, k, g_ui_w, g_ui_h, at[0], at[1], m[0], m[1], m[2], m[3], m[4], m[5], size[0], size[1], pivot[0], pivot[1]);
        for (int i = 0; i < 10; i++) LOG(" %.2f", slot[i]);
        LOG("\n");
    }
    dispatch_lookup(entry)(c);
}
static void ym_glove_0(Cpu *c) { ym_glove(c, YM_GLOVE_PLACE, 0); }
static void ym_glove_1(Cpu *c) { ym_glove(c, 0x70005f9c30ull, 0); }
static void ym_glove_2(Cpu *c) { ym_glove(c, 0x70005f9c34ull, 0x380); }
static void ym_glove_3(Cpu *c) { ym_glove(c, 0x70006982e4ull, 0x380); }

// Where a point of the scene falls on the picture, by the game's own reckoning (a component of each camera: the matrix at
// +0x120, used by 0x700066e0f8): made for 16:9 whatever the camera's shape, so on a wider picture the opening's gloves were too
// low, and too high on a taller one. The matrix is made anew by its actor's tick and as the game sends it to the players
// (0x700066e9b4, by their tables only): what gives the height is put right after each, once
#define YM_POINT_TICK 0x700066cad8ull
#define YM_POINT_SENT 0x700066e9b4ull
static void ym_point(uint64_t o) {
    static struct { uint64_t of; float m[16]; } done[8];
    static int next;
    float *m = (float *)(uintptr_t)(o + 0x120), k = game_wide_shape();
    int i = 0;
    while (i < 8 && done[i].of != o) i++;
    if (i < 8 && !memcmp(m, done[i].m, sizeof done[i].m)) return;  // (still as we left it)
    if (i == 8) i = next, next = (next + 1) % 8;
    for (int r = 0; r < 4; r++) m[4 * r + 1] *= k;
    done[i].of = o, memcpy(done[i].m, m, sizeof done[i].m);
}
static void ym_point_tick(Cpu *c) {  // (of the actor that has it, +0x368)
    uint64_t o = *(uint64_t *)(uintptr_t)(c->x[0] + 0x368);
    dispatch_lookup(YM_POINT_TICK)(c);
    if (o) ym_point(o);
}
static void ym_point_sent(Cpu *c) { uint64_t o = c->x[0]; dispatch_lookup(YM_POINT_SENT)(c); ym_point(o); }

// The interface's scale in a picture of this size: UUserInterfaceSettings::GetDPIScaleBasedOnSize(this, {w, h}) -> s0. The
// game's own curve goes by the height alone, with steps: at 1280x800 the title's logo ran out of the picture. Here
// always the size it has at 1920x1080, as large as fits both ways.
void yoshi_ui_scale(Cpu *c, GuestFn orig) {
    int w = (int32_t)c->x[1], h = (int32_t)(c->x[1] >> 32);
    static int log = -1, lw, lh;
    if (log < 0) log = getenv("RECOMP_LOG_UI_SCALE") != NULL;
    if (w < 64 || h < 64) { orig(c); return; }
    float s, own = 0;
    if (log && (w != lw || h != lh)) {
        Cpu keep = *c;
        orig(c), memcpy(&own, &c->v[0], 4);
        *c = keep;
    }
    c->x[1] = 1080ull << 32 | 1920;
    orig(c);
    memcpy(&s, &c->v[0], 4);
    s *= fminf(w / 1920.0f, h / 1080.0f);
    g_ui_scale = s;
    g_ui_w = fmaxf(1280, 720.0f * w / h), g_ui_h = fmaxf(720, 1280.0f * h / w);
    c->v[0] = 0, memcpy(&c->v[0], &s, 4);
    if (log && (w != lw || h != lh)) lw = w, lh = h, LOG("[yoshi] interface at %dx%d: %.3f (the game's own %.3f)\n", w, h, s, own);
}

static uint64_t g_ym_pop;
void yoshi_players_boot(void), yoshi_players_frame(Cpu *c);  // (hle/yoshi_players.c)

// ---- The engine's own settings (Unreal's console variables), for the menu's Graphics page. Found by name in the engine's list
// and set as its console sets them, which the game's own changes don't override; the game's value and priority are kept and
// come back when the option does. On the game's thread.
#define YM_CONSOLE_MANAGER 0x7006036bb0ull  // -> the engine's pointer to its IConsoleManager
#define YM_BY_CONSOLE 0x09000000u           // ECVF_SetByConsole: the highest priority
typedef struct { const char *name; uint64_t var; bool on; float want, own; uint32_t flags; } YmVar;
static uint64_t ym_virtual(Cpu *c, uint64_t obj, uint32_t slot) {
    c->x[0] = obj;
    guest_call(c, *(uint64_t *)(uintptr_t)(*(uint64_t *)(uintptr_t)obj + slot));
    return c->x[0];
}
static const uint32_t *ym_text(const char *t, uint32_t *out, int max) {  // (UTF-32)
    int n = 0;
    for (; t[n] && n < max - 1; n++) out[n] = (uint8_t)t[n];
    out[n] = 0;
    return out;
}
static void ym_var_set(Cpu *c, YmVar *v, float value) {
    static uint32_t text[32];
    char t[32];
    snprintf(t, sizeof t, "%g", value);
    c->x[1] = (uint64_t)(uintptr_t)ym_text(t, text, 32), c->x[2] = YM_BY_CONSOLE;
    ym_virtual(c, v->var, 0x68);  // Set(text, priority)
}
static void ym_var(Cpu *c, YmVar *v, bool on, float value) {
    if (on == v->on && (!on || value == v->want)) return;
    Cpu save = *c;
    static uint32_t name[64];
    if (!v->var) {
        uint64_t slot = *(uint64_t *)(uintptr_t)YM_CONSOLE_MANAGER, mgr = slot ? *(uint64_t *)(uintptr_t)slot : 0;
        if (!mgr) return;
        c->x[1] = (uint64_t)(uintptr_t)ym_text(v->name, name, 64);
        v->var = ym_virtual(c, mgr, 0x90);  // FindConsoleVariable
        if (!v->var) { LOG("[yoshi] setting %s: not found\n", v->name); v->on = on, v->want = value; *c = save; return; }
    }
    if (on && !v->on) {
        ym_virtual(c, v->var, 0x78);  // GetFloat
        memcpy(&v->own, &c->v[0], 4);
        v->flags = (uint32_t)ym_virtual(c, v->var, 0x20);  // GetFlags
    }
    ym_var_set(c, v, on ? value : v->own);
    if (!on) c->x[1] = v->flags, ym_virtual(c, v->var, 0x28);  // SetFlags: the game may change it again
    if (on) LOG("[yoshi] setting %s: %g (the game's: %g, flags %x)\n", v->name, value, v->own, v->flags);
    else LOG("[yoshi] setting %s: the game's %g\n", v->name, v->own);
    v->on = on, v->want = value;
    *c = save;
}
// The textures' budget. The engine gives them 600 MB (r.Streaming.PoolSize) and counts in it images that grow with the
// resolution: 434 MB in use at 1080p, 1003 at 6880 x 2880, where nothing was left and textures stayed at their blurriest
// (2026-12-30). So it grows with the picture past 1080p, as far as the GPU has memory to spare: it goes up with over 1 GB
// free and comes down after three seconds below 512 MB. The same with what the game's own heap has free: the textures are
// in it, and with it full the tables the shaders read fall outside, where they can't (spikes out of the characters, polygons
// over the whole picture). At 1080p and below: the game's. RECOMP_TEXTURE_BUDGET=0: always the game's.
#define YM_TEXTURES_IN_USE 0x700681e304ull  // KB, as the engine counts them
#define YM_BUDGET 600
#define YM_BUDGET_PER_MPIXEL 60
static int ym_texture_budget(Cpu *c) {
    extern uint64_t vk_free_memory(void), heaps_free(Cpu *c);
    static int on = -1, more, low;
    static uint32_t size;
    static uint64_t next;  // (once a second: with the memory full a frame can take that long)
    static int told = -1;
    if (on < 0) on = !getenv("RECOMP_TEXTURE_BUDGET") || atoi(getenv("RECOMP_TEXTURE_BUDGET"));
    if (told < 0) told = getenv("RECOMP_LOG_MEMORY") ? 1 : 0;
    if (told) {
        static uint64_t at;
        uint64_t t = plat_now_ns();
        if (t > at) at = t + 2000000000ull, LOG("[yoshi] textures: %d MB in use of %d MB\n", *(int *)(uintptr_t)YM_TEXTURES_IN_USE >> 10, YM_BUDGET + more);
    }
    if (!on) return YM_BUDGET;
    if (size != g_ym_have) size = g_ym_have, next = 0;
    uint64_t now = plat_now_ns();
    if (now < next) return YM_BUDGET + more;
    next = now + 1000000000ull;
    double over = (double)(size >> 16) * (size & 0xFFFF) / 1e6 - 1920 * 1080 / 1e6;
    int want = over > 0 ? (int)(over * YM_BUDGET_PER_MPIXEL) / 64 * 64 : 0, was = more;
    uint64_t card = vk_free_memory() >> 20, heap = want || more ? heaps_free(c) >> 20 : ~0ull;
    int room = (int)(card < heap ? card : heap), used = *(int *)(uintptr_t)YM_TEXTURES_IN_USE >> 10;
    if (more > want) more = want;
    low = room < 512 ? low + 1 : 0;
    // (three seconds of it: at a change of scene the old one's images are there beside the new for a moment)
    if (more && low >= 3) {  // (from what they really take)
        int least = (used < YM_BUDGET + more ? used : YM_BUDGET + more) - YM_BUDGET - (512 - room);
        more = least > 0 ? least / 64 * 64 : 0;
    }
    else if (more < want && room > 1024) more = (more + room - 1024 < want ? more + room - 1024 : want) / 64 * 64;
    if (more != was) LOG("[yoshi] textures' budget: %d MB (%d MB in use, %d MB free in the %s)\n", YM_BUDGET + more, used, room, card < heap ? "GPU's memory" : "game's heap");
    return YM_BUDGET + more;
}
static void ym_settings(Cpu *c) {
    static YmVar dof = {"r.DepthOfFieldQuality"}, bloom = {"r.BloomQuality"}, tone = {"r.Tonemapper.Quality"},
                 sharpen = {"r.Tonemapper.Sharpen"}, dyn = {"r.DynamicResolution.Quality"}, screen = {"r.ScreenPercentage"},
                 shadow = {"r.ShadowQuality"}, shadow_max = {"r.Shadow.MaxResolution"}, shadow_csm = {"r.Shadow.MaxCSMResolution"},
                 shadow_px = {"r.Shadow.TexelsPerPixel"}, shadow_spot = {"r.Shadow.TexelsPerPixelSpotlight"},
                 shadow_point = {"r.Shadow.TexelsPerPixelPointlight"}, aa = {"r.PostProcessAAQuality"},
                 textures = {"r.Streaming.PoolSize"}, blur = {"r.MotionBlurQuality"};  // (0 none .. 4; the game's is 1. How long the trail is, the scene says)
    static const float amounts[] = {0, 0.5f, 1, 2};
    static const float filters[] = {0, 1, 0, 2, 5};  // (YSHADOW_*)
    int sh = g_settings.yoshi_shadows;
    bool big = sh == YSHADOW_SHARP || sh == YSHADOW_SOFT;
    ym_var(c, &dof, g_settings.background_blur == BBLUR_OFF, 0);
    ym_var(c, &bloom, !g_settings.glow, 0);
    int budget = ym_texture_budget(c);
    ym_var(c, &textures, budget != YM_BUDGET, (float)budget);
    ym_var(c, &blur, g_settings.motion_blur != MBLUR_GAME, g_settings.motion_blur == MBLUR_HIGH ? 4 : 0);
    ym_var(c, &aa, g_settings.antialias != AA_FXAA, 0);  // (its FXAA; SMAA is ours, on the finished picture)
    ym_var(c, &tone, !g_settings.vignette, 1);
    ym_var(c, &sharpen, g_settings.sharpen > 0, amounts[g_settings.sharpen & 3]);
    ym_var(c, &dyn, !g_settings.game_dynres, 0);
    ym_var(c, &screen, !g_settings.game_dynres, 100);
    ym_var(c, &shadow, sh != YSHADOW_GAME, filters[sh]);
    ym_var(c, &shadow_max, big, 4096);
    ym_var(c, &shadow_csm, big, 4096);
    ym_var(c, &shadow_px, big, 4);
    ym_var(c, &shadow_spot, big, 4);
    ym_var(c, &shadow_point, big, 4);
    // RECOMP_YOSHI_VARS="<name> <value>;<name> <value>" (tests)
    static YmVar test[16];
    static char names[1024];
    static float values[16];
    static int tests = -1;
    if (tests < 0) {
        tests = 0;
        snprintf(names, sizeof names, "%s", getenv("RECOMP_YOSHI_VARS") ? getenv("RECOMP_YOSHI_VARS") : "");
        for (char *q = names, *r; q && *q && tests < 16; q = r) {
            if ((r = strchr(q, ';'))) *r++ = 0;
            char *sp = strchr(q, ' ');
            if (!sp) continue;
            *sp = 0;
            test[tests].name = q, values[tests++] = (float)atof(sp + 1);
        }
    }
    for (int i = 0; i < tests; i++) ym_var(c, &test[i], true, values[i]);
}
// ---- The winged clouds nobody sees until a Yoshi goes by (SecretHatenaCloudBase), in sight from the start (the menu's "Always
// show hidden clouds"). As with the coins, the game does it in Mellow Mode: a cloud asks for the mode as it begins and is told
// when it changes; it comes and goes with its own animation, one that waits for something else goes on waiting, one that was
// popped stays so.
#define YM_CLOUD_BEGIN 0x70002f8854ull    // (a cloud): its BeginPlay
#define YM_CLOUD_TOLD_0 0x70002f94acull   // (a cloud, the mode)
#define YM_CLOUD_TOLD_1 0x70002f9504ull   // (0x368 into the cloud)
static void ym_cloud_begin(Cpu *c) {
    uint64_t o = c->x[0];
    dispatch_lookup(YM_CLOUD_BEGIN)(c);
    if (!g_settings.show_hidden_clouds) return;
    c->x[0] = o, c->x[1] = 1;
    guest_call(c, YM_CLOUD_TOLD_0);
}
static void ym_cloud_told_0(Cpu *c) {
    if (g_settings.show_hidden_clouds) c->x[1] = 1;
    dispatch_lookup(YM_CLOUD_TOLD_0)(c);
}
static void ym_cloud_told_1(Cpu *c) {
    if (g_settings.show_hidden_clouds) c->x[1] = 1;
    dispatch_lookup(YM_CLOUD_TOLD_1)(c);
}
static void ym_hidden_clouds(Cpu *c) {  // (the option changed: those of the level are told)
    static bool shown;
    static int first = 1;
    if (first) first = 0, shown = g_settings.show_hidden_clouds;
    if (shown == g_settings.show_hidden_clouds) return;
    shown = g_settings.show_hidden_clouds;
    Cpu keep = *c;
    int told = 0;
    for (uint32_t i = 0; i < *(uint32_t *)(uintptr_t)(YM_OBJECTS + 0xc); i++) {
        uint64_t o = *(uint64_t *)(uintptr_t)(*(uint64_t *)(uintptr_t)YM_OBJECTS + 24ull * i);
        uint64_t cls = ym_guest(o) ? *(uint64_t *)(uintptr_t)(o + 0x10) : 0;
        if (!ym_guest(cls) || strncmp(ym_name(cls), "SecretHatenaCloud", 17)) continue;
        uint64_t in = *(uint64_t *)(uintptr_t)(o + 0x20);
        cls = ym_guest(in) ? *(uint64_t *)(uintptr_t)(in + 0x10) : 0;
        if (!ym_guest(cls) || strcmp(ym_name(cls), "Level")) continue;  // (not the class's own model)
        uint64_t body = *(uint64_t *)(uintptr_t)(o + 0x450);  // (its beginning has it told of who touches this: none yet in the level's spare copy)
        if (!ym_guest(body) || *(int *)(uintptr_t)(body + 0x558) <= 0) continue;
        bool on = shown;
        if (!on) c->x[0] = o, guest_call(c, YM_MELLOW), on = c->x[0] & 1;
        c->x[0] = o, c->x[1] = on;
        guest_call(c, YM_CLOUD_TOLD_0);
        told++;
    }
    *c = keep;
    LOG("[yoshi] hidden clouds %s: %d told\n", shown ? "shown" : "as the game's", told);
}
static void ym_pop_message(Cpu *c) {  // nn::oe::TryPopNotificationMessage: the engine asks for messages once a frame
    GuestFn orig = dispatch_lookup(g_ym_pop);
    if (orig) orig(c); else c->x[0] = 0;
    game_wide_frame();
    { extern void heaps_log_free(Cpu *c, bool now); heaps_log_free(c, false); }
    static int rate_on = -1;
    if (rate_on < 0) rate_on = !getenv("RECOMP_YOSHI_FPS") || atoi(getenv("RECOMP_YOSHI_FPS"));
    if (rate_on) ym_step();
    if (g_ym_rate_this && game_fps_hz() != g_ym_rate) {  // (the menu's Frame rate changed)
        Cpu keep = *c;
        c->x[0] = g_ym_rate_this, c->x[1] = *(uint8_t *)(uintptr_t)(g_ym_rate_this + 0x40);
        guest_call(c, 0x700061c61cull);
        *c = keep;
    }
    ym_covers(c);
    ym_red_coins(c);
    ym_hidden_clouds(c);
    yoshi_players_frame(c);
    static int log_at = -1, log_n;  // RECOMP_LOG_WIDGETS_AT=<frame> (tests): RECOMP_LOG_WIDGETS's classes (a comma between) then
    if (log_at < 0) log_at = getenv("RECOMP_LOG_WIDGETS_AT") ? atoi(getenv("RECOMP_LOG_WIDGETS_AT")) : 0;
    if (log_at > 0 && ++log_n == log_at && getenv("RECOMP_LOG_WIDGETS")) {
        char list[512], *at = list, *one;
        snprintf(list, sizeof list, "%s", getenv("RECOMP_LOG_WIDGETS"));
        while ((one = strsep(&at, ","))) LOG("[widget] == %s\n", one), ym_log_widgets(one);
    }
    if (g_ym_res_ok && g_ym_rate_this) ym_settings(c);  // (once the game has its first mode: the engine is ready)
    uint32_t want = atomic_load(&g_ym_want);
    static uint32_t seen;
    static int still;  // (a window being resized: once it has kept its size for a moment)
    if (want != seen) seen = want, still = 0;
    if (!want || want == g_ym_have || ++still < 15 || !g_ym_res_ok) return;
    Cpu save = *c;
    for (int k = 0; k < 2; k++) {
        c->x[0] = YM_MODE_SLOTS + 16ull * k + 8;
        guest_call(c, YM_WEAK_GET);
        uint64_t o = c->x[0];
        if (!o) continue;
        int w = (int)(want >> 16), h = (int)(want & 0xFFFF);
        if (!ym_set_res_text(w, h)) { g_ym_res_ok = false; break; }
        c->x[0] = o, c->x[1] = 0;
        guest_call(c, YM_APPLY_RES);
        g_ym_have = want;
        LOG("[yoshi] resolution: %d x %d\n", w, h);
        break;
    }
    *c = save;
}

void yoshi_boot(void) {
    g_ym_pop = loader_find_symbol("_ZN2nn2oe25TryPopNotificationMessageEPj");
    g_ym_res_ok = g_ym_pop && ym_set_res_text(1920, 1080);
    if (g_ym_res_ok) hle_override(g_ym_pop, ym_pop_message, "nn::oe::TryPopNotificationMessage"), yoshi_players_boot();
    else LOG("[yoshi] resolution: not found in this version, the game's own stays\n");
    if (g_ym_res_ok) {
        hle_override(YM_POINT_TICK, ym_point_tick, "a camera's points on the picture"), hle_override(YM_POINT_SENT, ym_point_sent, "a camera's points on the picture");
        hle_override(YM_MELLOW_ASKED, ym_mellow_asked, "a coin asks for Mellow Mode");
        hle_override(YM_CLOUD_BEGIN, ym_cloud_begin, "a hidden cloud begins");
        hle_override(YM_CLOUD_TOLD_0, ym_cloud_told_0, "a hidden cloud told of Mellow Mode"), hle_override(YM_CLOUD_TOLD_1, ym_cloud_told_1, "a hidden cloud told of Mellow Mode");
        hle_override(YM_COIN_TOLD_0, ym_coin_told_0, "a coin told of Mellow Mode"), hle_override(YM_COIN_TOLD_1, ym_coin_told_1, "a coin told of Mellow Mode");
        hle_override(YM_GLOVE_PLACE, ym_glove_0, "the menus' glove"), hle_override(0x70005f9c30ull, ym_glove_1, "the menus' glove");
        hle_override(0x70005f9c34ull, ym_glove_2, "the menus' glove"), hle_override(0x70006982e4ull, ym_glove_3, "the menus' glove");
    }
    if (getenv("RECOMP_TEXDEBUG")) hle_override(YM_CREATERES, ym_createres, "UTexture2D::CreateResource (texdebug)");
    if (getenv("RECOMP_TEXDEBUG")) hle_override(YM_UPDATERES, ym_updateres, "UTexture::UpdateResource (texdebug)");
    if (getenv("RECOMP_FREECHECK")) {
        g_fc_keys = calloc(FC_SIZE, sizeof *g_fc_keys);
        g_fc_lr = calloc(FC_SIZE, sizeof *g_fc_lr);
        g_live = calloc(FC_SIZE, sizeof *g_live);
        g_memcpy_addr = loader_find_symbol("memcpy");
        g_memmove_addr = loader_find_symbol("memmove");
        g_memset_addr = loader_find_symbol("memset");
        if (g_fc_keys && g_fc_lr && g_live) {
            if (getenv("RECOMP_LOCKMIP")) hle_override(YM_LOCKMIP, ym_lockmip, "RHI lock texture mip (freecheck)");
            if (g_memcpy_addr) hle_override(g_memcpy_addr, ym_memcpy, "memcpy (freecheck)");
            if (g_memmove_addr) hle_override(g_memmove_addr, ym_memmove, "memmove (freecheck)");
            if (g_memset_addr) hle_override(g_memset_addr, ym_memset, "memset (freecheck)");
            hle_override(YM_MALLOC, ym_malloc, "GMalloc::Malloc (freecheck)");
            hle_override(YM_REALLOC, ym_realloc, "GMalloc::Realloc (freecheck)");
            hle_override(YM_FREE, ym_free, "GMalloc::Free (freecheck)");
            LOG("[freecheck] on\n");
        }
    }
}
