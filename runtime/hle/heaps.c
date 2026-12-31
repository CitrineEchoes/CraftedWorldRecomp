#include <stdatomic.h>
// Game heaps (engine limits). The game carves its memory into SDK heaps of fixed sizes: nn::mem::StandardAllocator
// (general), nn::lmem unit heaps (fixed-size blocks: object pools) and frame heaps. A heap that runs out returns
// NULL and the game crashes further on (bushsanity: ~450 actors around Link -> null weak_ptr in f_70010d0f00).
// These wrappers call the SDK's own implementation (loader_find_symbol), log heap creation (RECOMP_LOG_HEAPS=1)
// and every allocation that fails (once per caller), and can grow heaps (heap_scale) - a recomp has memory to spare.
#include <pthread.h>
#ifdef _WIN32
#include <malloc.h>
#endif
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "../hle.h"

uint64_t loader_find_symbol(const char *name);
void guest_call(Cpu *c, uint64_t addr);

static uint64_t orig(const char *name, uint64_t *cache) {
    if (!*cache) *cache = loader_find_symbol(name);
    if (!*cache) FATAL("heaps: no SDK implementation of %s\n", name);
    return *cache;
}

static void fail_once_c(const Cpu *c, const char *what, uint64_t lr, uint64_t size) {
    static uint64_t seen[64];
    static int n;
    for (int i = 0; i < n; i++) if (seen[i] == lr) return;
    if (n < 64) seen[n++] = lr;
    LOG("[heaps] %s FAILED (size %#llx) from lr %llx\n", what, (unsigned long long)size, (unsigned long long)lr);
    if (c) rt_print_guest_chain(c);  // (who wanted it)
}
#define fail_once(what, lr, size) fail_once_c(c, what, lr, size)

#define CALL(sym)                                    \
    do {                                             \
        static uint64_t a_;                          \
        uint64_t lr_ = c->x[30];                     \
        guest_call(c, orig(sym, &a_));               \
        c->x[30] = lr_;                              \
    } while (0)

// Unit heaps are fixed pools (e.g. 256 x 0x50-byte objects per loaded area: bushsanity's extra actors ran out at
// ~450 actors around Link). Every unit heap gets UNIT_SCALE times the units in a buffer of ours (the game's own
// buffer stays unused); freed again in DestroyUnitHeap. RECOMP_UNIT_HEAP_SCALE overrides (1 = the game's sizes).
typedef struct { uint64_t head; void *mem; } UnitBuf;
static UnitBuf g_unit[256];
static pthread_mutex_t g_unit_lock = PTHREAD_MUTEX_INITIALIZER;

// Reboot: our unit-heap buffers (host memory, not in the guest window) go with the game that made them.
RT_ON_RESET(heaps_reset) {
    for (int i = 0; i < 256; i++)
        if (g_unit[i].mem) {
#ifdef _WIN32
            _aligned_free(g_unit[i].mem);
#else
            free(g_unit[i].mem);
#endif
            g_unit[i].mem = NULL;
        }
}

static int unit_scale(void) {
    static int s = -1;
    if (s < 0) { const char *e = ENV("RECOMP_UNIT_HEAP_SCALE"); s = e ? atoi(e) : 4; if (s < 1) s = 1; }
    return s;
}

// nn::lmem::CreateUnitHeap(void *addr, size_t size, size_t unit, int align, int opt, HeapHead *head)
HLE_FUNC("_ZN2nn4lmem14CreateUnitHeapEPvmmiiPNS0_6detail8HeapHeadE", heap_create_unit) {
    uint64_t lr = c->x[30], size = c->x[1], unit = c->x[2];
    int k = unit_scale();
    void *mem = NULL;
    if (k > 1 && unit) {
        uint64_t big = size * (uint64_t)k;
#ifdef _WIN32
        mem = _aligned_malloc(big, 0x1000);
        if (mem) {
#else
        if (posix_memalign(&mem, 0x1000, big) == 0) {
#endif
            memset(mem, 0, big);
            c->x[0] = (uint64_t)(uintptr_t)mem;
            c->x[1] = big;
        } else {
            mem = NULL;
        }
    }
    uint64_t head = c->x[5];
    CALL("_ZN2nn4lmem14CreateUnitHeapEPvmmiiPNS0_6detail8HeapHeadE");
    if (mem) {
        pthread_mutex_lock(&g_unit_lock);
        for (int i = 0; i < 256; i++)
            if (!g_unit[i].mem) { g_unit[i].head = c->x[0] ? c->x[0] : head; g_unit[i].mem = mem; break; }
        pthread_mutex_unlock(&g_unit_lock);
    }
    if (ENV("RECOMP_LOG_HEAPS"))
        LOG("[heaps] unit heap %#llx bytes, unit %#llx (%llu units, x%d) from lr %llx -> %llx\n", (unsigned long long)size,
            (unsigned long long)unit, unit ? (unsigned long long)(size / unit) : 0ull, mem ? k : 1, (unsigned long long)lr,
            (unsigned long long)c->x[0]);
}

HLE_FUNC("_ZN2nn4lmem15DestroyUnitHeapEPNS0_6detail8HeapHeadE", heap_destroy_unit) {
    uint64_t head = c->x[0];
    CALL("_ZN2nn4lmem15DestroyUnitHeapEPNS0_6detail8HeapHeadE");
    pthread_mutex_lock(&g_unit_lock);
    for (int i = 0; i < 256; i++)
        if (g_unit[i].mem && g_unit[i].head == head) {
#ifdef _WIN32
            _aligned_free(g_unit[i].mem);
#else
            free(g_unit[i].mem);
#endif
            g_unit[i].mem = NULL;
            break;
        }
    pthread_mutex_unlock(&g_unit_lock);
}

HLE_FUNC("_ZN2nn4lmem20AllocateFromUnitHeapEPNS0_6detail8HeapHeadE", heap_alloc_unit) {
    uint64_t lr = c->x[30], head = c->x[0];
    CALL("_ZN2nn4lmem20AllocateFromUnitHeapEPNS0_6detail8HeapHeadE");
    if (!c->x[0]) fail_once("unit heap allocation", lr, head);
}

// nn::lmem::CreateFrameHeap(void *addr, size_t size, int opt)
HLE_FUNC("_ZN2nn4lmem15CreateFrameHeapEPvmi", heap_create_frame) {
    uint64_t lr = c->x[30], size = c->x[1];
    CALL("_ZN2nn4lmem15CreateFrameHeapEPvmi");
    if (ENV("RECOMP_LOG_HEAPS"))
        LOG("[heaps] frame heap %#llx bytes from lr %llx\n", (unsigned long long)size, (unsigned long long)lr);
}

HLE_FUNC("_ZN2nn4lmem21AllocateFromFrameHeapEPNS0_6detail8HeapHeadEmi", heap_alloc_frame) {
    uint64_t lr = c->x[30], size = c->x[1];
    CALL("_ZN2nn4lmem21AllocateFromFrameHeapEPNS0_6detail8HeapHeadEmi");
    if (!c->x[0]) fail_once("frame heap allocation", lr, size);
}

// (debug) StandardAllocator regions, to catch a block handed out outside its allocator's memory (RECOMP_LOG_HEAPS)
static struct { uint64_t self, lo, hi; } g_std[16];
static void std_note(uint64_t self, uint64_t lo, uint64_t size) {
    for (int i = 0; i < 16; i++)
        if (!g_std[i].self || g_std[i].self == self) { g_std[i].self = self; g_std[i].lo = lo; g_std[i].hi = lo + size; return; }
}
static void std_check(const char *what, uint64_t self, uint64_t p, uint64_t size, uint64_t lr) {
    if (!p) return;
    for (int i = 0; i < 16; i++)
        if (g_std[i].self == self) {
            if (p < g_std[i].lo || p + size > g_std[i].hi) {
                static int n;
                if (n++ < 20)
                    LOG("[heaps] %s %#llx bytes -> %llx OUTSIDE its allocator [%llx, %llx) from lr %llx\n", what,
                        (unsigned long long)size, (unsigned long long)p, (unsigned long long)g_std[i].lo,
                        (unsigned long long)g_std[i].hi, (unsigned long long)lr);
            }
            return;
        }
}

// (debug) RECOMP_STDCHECK=1: overlapping blocks from the big StandardAllocator (the game's heap). A bitmap of its
// 16-byte granules marks every live block: a block handed out over a live one is logged (both callers), and so is a
// free of a pointer that isn't a live block. The block's size is kept by pointer.
static uint8_t *g_ov_bits;
static uint64_t g_ov_self, g_ov_lo, g_ov_hi;
static uint64_t (*g_ov_map)[3];  // {pointer, size, lr}; pointer 1: deleted
#define OV_MAPBITS 22
static pthread_mutex_t g_ov_lock = PTHREAD_MUTEX_INITIALIZER;
static int g_ov_reports;
static uint32_t ov_hash(uint64_t p) { return (uint32_t)((p >> 4) * 0x9E3779B97F4A7C15ull >> (64 - OV_MAPBITS)); }
static int64_t ov_find(uint64_t p) {
    for (uint32_t h = ov_hash(p), n = 0; n < (1u << OV_MAPBITS); h = (h + 1) & ((1u << OV_MAPBITS) - 1), n++) {
        if (!g_ov_map[h][0]) return -1;
        if (g_ov_map[h][0] == p) return h;
    }
    return -1;
}
static void ov_init(uint64_t self, uint64_t lo, uint64_t size) {
    if (!ENV("RECOMP_STDCHECK") || g_ov_self || size < (1ull << 30)) return;
    g_ov_bits = calloc(size / 16 / 8 + 1, 1);
    g_ov_map = calloc(1u << OV_MAPBITS, sizeof *g_ov_map);
    if (!g_ov_bits || !g_ov_map) return;
    g_ov_self = self, g_ov_lo = lo, g_ov_hi = lo + size;
    LOG("[stdcheck] watching [%llx, %llx)\n", (unsigned long long)lo, (unsigned long long)(lo + size));
}
static void ov_alloc(uint64_t self, uint64_t p, uint64_t size, uint64_t lr) {
    if (self != g_ov_self || !g_ov_self || !p || p < g_ov_lo || p >= g_ov_hi) return;
    if (!size) size = 1;
    pthread_mutex_lock(&g_ov_lock);
    uint64_t a = (p - g_ov_lo) / 16, b = (p + size - g_ov_lo + 15) / 16;
    for (uint64_t g = a; g < b; g++)
        if (g_ov_bits[g >> 3] & (1u << (g & 7))) {
            if (g_ov_reports++ < 20) {
                uint64_t q = g_ov_lo + g * 16, owner = 0, osize = 0, olr = 0;  // (the live block there: search back)
                for (uint64_t k = q; k >= g_ov_lo && k + 0x100000 > q; k -= 16) {
                    int64_t i = ov_find(k);
                    if (i >= 0 && k + g_ov_map[i][1] > q) { owner = k, osize = g_ov_map[i][1], olr = g_ov_map[i][2]; break; }
                }
                LOG("[stdcheck] OVERLAP: %llx +%#llx (lr %llx) over live %llx +%#llx (lr %llx)\n", (unsigned long long)p,
                    (unsigned long long)size, (unsigned long long)lr, (unsigned long long)owner, (unsigned long long)osize,
                    (unsigned long long)olr);
            }
            break;
        }
    for (uint64_t g = a; g < b; g++) g_ov_bits[g >> 3] |= (uint8_t)(1u << (g & 7));
    for (uint32_t h = ov_hash(p), n = 0; n < (1u << OV_MAPBITS); h = (h + 1) & ((1u << OV_MAPBITS) - 1), n++)
        if (g_ov_map[h][0] <= 1) { g_ov_map[h][0] = p, g_ov_map[h][1] = size, g_ov_map[h][2] = lr; break; }
    pthread_mutex_unlock(&g_ov_lock);
}
static uint64_t ov_free(uint64_t self, uint64_t p, uint64_t lr) {  // (the freed block's size, 0 if unknown)
    if (self != g_ov_self || !g_ov_self || !p || p < g_ov_lo || p >= g_ov_hi) return 0;
    pthread_mutex_lock(&g_ov_lock);
    int64_t i = ov_find(p);
    uint64_t size = 0;
    if (i < 0) {
        if (g_ov_reports++ < 20)
            LOG("[stdcheck] free of %llx, not a live block, from lr %llx\n", (unsigned long long)p, (unsigned long long)lr);
    } else {
        size = g_ov_map[i][1];
        g_ov_map[i][0] = 1;
        uint64_t a = (p - g_ov_lo) / 16, b = (p + size - g_ov_lo + 15) / 16;
        for (uint64_t g = a; g < b; g++) g_ov_bits[g >> 3] &= (uint8_t)~(1u << (g & 7));
    }
    pthread_mutex_unlock(&g_ov_lock);
    return size;
}

// nn::mem::StandardAllocator::Initialize(void *addr, size_t size[, bool])
// ---- More memory than the console has
// The game's heap is the console's 3.2 GB, and its screen-sized images grow with the internal resolution: 3840 x 2400
// needed over 1.5 GB more, and at a change of resolution the new images are made before the old ones are given back - the
// game stopped with "Ran out of memory" (owner 2026-12-23, resolution raised in the title). So the blocks only its code
// uses go in a range of ours after the heap (rt.h EXTRA_BASE), which leaves the heap to the graphics: the GPU's
// shaders read the game's memory there and nowhere else. All graphics memory is asked for by the engine's NVN module
// (GPU_CODE; its pools hold images and, used again later, vertices and shaders: which it will be isn't known then).
// Only when the heap has no room left does a graphics block go outside too, where the game would stop otherwise.
// A resolution's images, and at a change of scene the old ones beside the new: over 4 GB at 6880 x 2880 and at 7680 x 4320
// (200 % of 3440x1440 and of 4K: the game closed itself on leaving the title, a user's report 2026-12-29). What the game
// gives back goes back to the system, or a PC would keep the largest it ever had. With no room left the game would end
// itself without a word: it stops with our error window instead.
// The large blocks for images go outside from the start (yoshi_gpu_memory below): at 200 % they filled the heap, and tables
// the shaders read by address fell outside, where they can't (2026-12-30).
// RECOMP_EXTRA_HEAP=0: as on the console. RECOMP_EXTRA_MAX=<MB> (tests): less room.
#define GPU_CODE_LO 0x70027d0000ull
#define GPU_CODE_HI 0x7002810000ull
#define EXTRA_PAGE 0x10000ull
#define EXTRA_PAGES (uint32_t)(EXTRA_SIZE / EXTRA_PAGE)
#define EXTRA_MIN (256ull << 10)  // blocks from this size on
#define EXTRA_IMAGES 2
#define EXTRA_GIVE_BACK (4ull << 20)  // from this size on they go back to the system (the small ones come and go)
#define IMAGES_OUTSIDE (16ull << 20)
static uint64_t g_big_heap;
static uint32_t *g_extra_len;      // a block's pages, at its first one
static uint8_t *g_extra_used;      // (EXTRA_IMAGES at the first page of a block only images may use)
static uint64_t g_extra_bytes, g_extra_most;
static pthread_mutex_t g_extra_lock = PTHREAD_MUTEX_INITIALIZER;
static __thread bool t_image_block;  // (yoshi_gpu_memory is making a block for images)
static bool extra_has(uint64_t p) { return p >= EXTRA_BASE && p < EXTRA_BASE + EXTRA_SIZE; }
static uint64_t extra_size_of(uint64_t p) {
    pthread_mutex_lock(&g_extra_lock);
    uint64_t n = g_extra_len ? g_extra_len[(p - EXTRA_BASE) / EXTRA_PAGE] * EXTRA_PAGE : 0;
    pthread_mutex_unlock(&g_extra_lock);
    return n;
}
static void extra_free(uint64_t p);
static uint64_t extra_alloc(uint64_t size, uint64_t align) {
    uint32_t need = (uint32_t)((size + EXTRA_PAGE - 1) / EXTRA_PAGE), step = align > EXTRA_PAGE ? (uint32_t)(align / EXTRA_PAGE) : 1;
    if (!need || size > EXTRA_SIZE) return 0;
    static uint32_t pages;
    if (!pages) {
        const char *e = getenv("RECOMP_EXTRA_MAX");
        uint64_t most = e && atoi(e) > 0 ? (uint64_t)atoi(e) << 20 : EXTRA_SIZE;
        pages = (uint32_t)((most < EXTRA_SIZE ? most : EXTRA_SIZE) / EXTRA_PAGE);
    }
    uint64_t at = 0;
    pthread_mutex_lock(&g_extra_lock);
    if (!g_extra_len) g_extra_len = calloc(EXTRA_PAGES, sizeof *g_extra_len), g_extra_used = calloc(EXTRA_PAGES, 1);
    for (uint32_t i = 0; g_extra_len && g_extra_used && i + need <= pages;) {
        uint32_t k = 0;
        while (k < need && !g_extra_used[i + k]) k++;
        if (k == need) {
            memset(g_extra_used + i, 1, need);
            if (t_image_block) g_extra_used[i] = EXTRA_IMAGES;
            g_extra_len[i] = need, at = EXTRA_BASE + i * EXTRA_PAGE;
            g_extra_bytes += need * EXTRA_PAGE;
            if (g_extra_bytes > g_extra_most) g_extra_most = g_extra_bytes;
            break;
        }
        k += g_extra_len[i + k] ? g_extra_len[i + k] : 1;  // (past the used block)
        i = (i + k + step - 1) / step * step;
    }
    uint64_t total = g_extra_bytes;
    pthread_mutex_unlock(&g_extra_lock);
    if (at && !plat_commit(at, need * EXTRA_PAGE)) { extra_free(at); return 0; }  // (Windows: RAM and page file full)
    static uint64_t told;
    if (at && total > told + (256ull << 20)) {
        told = total;
        LOG("[heaps] %llu MB outside the game's heap\n", (unsigned long long)(total >> 20));
    }
    return at;
}
static void extra_free(uint64_t p) {
    uint32_t i = (uint32_t)((p - EXTRA_BASE) / EXTRA_PAGE);
    pthread_mutex_lock(&g_extra_lock);
    uint32_t n = g_extra_len ? g_extra_len[i] : 0;
    pthread_mutex_unlock(&g_extra_lock);
    if (n * EXTRA_PAGE >= EXTRA_GIVE_BACK) plat_decommit(p, n * EXTRA_PAGE);  // (before anyone else can have it)
    pthread_mutex_lock(&g_extra_lock);
    if (n) {
        memset(g_extra_used + i, 0, g_extra_len[i]);
        g_extra_bytes -= g_extra_len[i] * EXTRA_PAGE;
        g_extra_len[i] = 0;
    }
    pthread_mutex_unlock(&g_extra_lock);
}
static void extra_reset(void) {  // (the game started again: its memory is new)
    pthread_mutex_lock(&g_extra_lock);
    if (g_extra_len) memset(g_extra_len, 0, EXTRA_PAGES * sizeof *g_extra_len);
    if (g_extra_used) memset(g_extra_used, 0, EXTRA_PAGES);
    g_extra_bytes = 0;
    pthread_mutex_unlock(&g_extra_lock);
}
// RECOMP_LOG_MEMORY=2: each large block and who asks for it (the guest's return addresses)
static void big_log(Cpu *c, uint64_t size, uint64_t align, uint64_t at) {
    static int on = -1;
    if (on < 0) on = getenv("RECOMP_LOG_MEMORY") && atoi(getenv("RECOMP_LOG_MEMORY")) == 2;
    if (!on) return;
    char s[200]; int n = 0;
    uint64_t fp = c->x[29], ret = c->x[30];
    for (int i = 0; i < 9 && ret; i++) {
        n += snprintf(s + n, sizeof s - n, " %llx", (unsigned long long)ret);
        if (fp < GUEST_LO || fp >= GUEST_HI || (fp & 7)) break;
        uint64_t next = ((uint64_t *)(uintptr_t)fp)[0];
        ret = ((uint64_t *)(uintptr_t)fp)[1];
        if (next <= fp) break;
        fp = next;
    }
    LOG("[big] %llx size %#llx align %#llx by%s\n", (unsigned long long)at, (unsigned long long)size, (unsigned long long)align, s);
}
static bool extra_on(uint64_t self) {
    static int on = -1;
    if (on < 0) on = !getenv("RECOMP_EXTRA_HEAP") || atoi(getenv("RECOMP_EXTRA_HEAP"));
    return on && self && self == g_big_heap;
}
static bool for_gpu(Cpu *c) {  // (asked for from there, through the engine's own allocator)
    uint64_t fp = c->x[29];
    for (int i = 0; i < 4; i++) {
        if (fp < GUEST_LO || fp >= GUEST_HI || (fp & 7)) return true;  // (not known: in the heap, as before)
        uint64_t ret = ((uint64_t *)(uintptr_t)fp)[1];
        if (ret >= GPU_CODE_LO && ret < GPU_CODE_HI) return true;
        fp = ((uint64_t *)(uintptr_t)fp)[0];
    }
    return false;
}
// The engine keeps blocks given back and hands them out again for a request of the very same size, whoever asks: a size
// the graphics ask for too stays in the heap (seen: seven of its 256 KB buffers in a block that had been a file's). The
// first ones are its usual pools' (256 KB, 2 MB and 4 MB, and the allocator's 64 KB); the rest, as they are asked for.
static bool gpu_size(uint64_t size, bool add) {
    static _Atomic uint32_t seen[4096] = {0};
    uint32_t v = (uint32_t)((size + 0xffff) >> 16), s = v * 0x9E3779B1u >> 20;
    if (v == 5 || v == 0x21 || v == 0x41) return true;
    for (int k = 0; k < 32; k++, s = (s + 1) & 4095) {
        uint32_t e = atomic_load(&seen[s]);
        if (e == v) return true;
        if (!e) {
            if (!add) return false;
            if (atomic_compare_exchange_strong(&seen[s], &e, v) || e == v) return true;
        }
    }
    return false;
}
static bool extra_wanted(Cpu *c, uint64_t self, uint64_t size) {
    static uint64_t min;  // (RECOMP_EXTRA_MIN=<KB>)
    if (!min) min = getenv("RECOMP_EXTRA_MIN") ? strtoull(getenv("RECOMP_EXTRA_MIN"), NULL, 10) << 10 : EXTRA_MIN;
    if (size < min || !extra_on(self)) return false;
    if (t_image_block) return size > IMAGES_OUTSIDE;
    bool gpu = for_gpu(c);
    return !gpu_size(size, gpu) && !gpu;
}
uint64_t heaps_extra_bytes(void) { return g_extra_bytes; }
// The engine's graphics memory (its NVN module's f_70027fb2c0: pool, size, alignment, kind -> a piece of a block of the
// pool's, the first with room, or of a new one). Images and the tables its shaders read share the blocks. The same here,
// but an image of over 16 MB goes in a block outside the game's heap, and tables never do in one of those: the GPU draws
// images from memory of its own, the tables it reads from the heap. Over 16 MB because the engine keeps smaller blocks
// given back and hands them out again to whoever asks for that size (f_7000adf3dc). RECOMP_IMAGES_OUTSIDE=0: as the engine's.
#define YM_MUTEX_TRY 0x7003237408ull
#define YM_MUTEX_LOCK 0x7003237418ull
#define YM_MUTEX_UNLOCK 0x7003237428ull
#define YM_NEW_BLOCK 0x7002802b8cull  // (pool, size) -> block; its memory: +0x50 -> +0x108
#define YM_PIECE 0x7002802ebcull      // (block, size, alignment, the pool's smallest piece, kind) -> piece
#define GM(type, p, off) (*(type *)(uintptr_t)((p) + (off)))
static bool image_block(uint64_t block) {
    uint64_t made = GM(uint64_t, block, 0x50), p = made ? GM(uint64_t, made, 0x108) : 0;
    return extra_has(p) && g_extra_used && g_extra_used[(p - EXTRA_BASE) / EXTRA_PAGE] == EXTRA_IMAGES;
}
void yoshi_gpu_memory(Cpu *c, GuestFn original) {
    static int on = -1;
    if (on < 0) on = !getenv("RECOMP_IMAGES_OUTSIDE") || atoi(getenv("RECOMP_IMAGES_OUTSIDE"));
    if (!on || !extra_on(g_big_heap)) { original(c); return; }
    Cpu keep = *c;
    uint64_t pool = c->x[0], lock = pool + 0xc8, piece = 0;
    uint32_t size = (uint32_t)c->x[1], align = (uint32_t)c->x[2], least = GM(uint32_t, pool, 0x28), kind = (uint32_t)c->x[3];
    if (align < least) align = least;
    uint32_t whole = (size + align - 1) & -align;
    bool image = kind >= 3 && kind <= 5, large = image && whole > IMAGES_OUTSIDE;
    c->x[0] = lock, guest_call(c, YM_MUTEX_TRY);
    if (!(c->x[0] & 1)) c->x[0] = lock, guest_call(c, YM_MUTEX_LOCK);
    GM(uint64_t, pool, 8) += size, GM(uint64_t, pool, 0x10) += whole - size;
    GM(uint64_t, pool, 0x18)++, GM(uint64_t, pool, 0x20)++;
    uint64_t block = 0, list = GM(uint64_t, pool, 0xb0);
    int count = GM(int, pool, 0xb8);
    for (int i = 0; i < count && !block; i++) {
        uint64_t b = GM(uint64_t, list, 8ull * i);
        if (!b || (image ? large && !image_block(b) : image_block(b))) continue;
        for (uint64_t room = GM(uint64_t, b, 0x40); room; room = GM(uint64_t, room, 8)) {
            uint32_t at = GM(uint32_t, room, 0);
            if ((uint64_t)(((at + align - 1) & -align) - at) + whole <= GM(uint32_t, room, 4)) { block = b; break; }
        }
    }
    if (!block) {
        t_image_block = large;
        c->x[0] = pool, c->x[1] = whole, guest_call(c, YM_NEW_BLOCK);
        t_image_block = false;
        block = c->x[0];
    }
    if (block) {
        c->x[0] = block, c->x[1] = whole, c->x[2] = align, c->x[3] = least, c->x[4] = kind;
        guest_call(c, YM_PIECE), piece = c->x[0];
    }
    c->x[0] = lock, guest_call(c, YM_MUTEX_UNLOCK);
    *c = keep;
    c->x[0] = piece;
}
static void extra_full(uint64_t size) {
    FATAL("the game's memory is full: %llu MB more asked for, %llu MB in use outside its heap, %llu MB of RAM free\n",
          (unsigned long long)(size >> 20), (unsigned long long)(g_extra_bytes >> 20), (unsigned long long)(plat_available_ram() >> 20));
}
HLE_FUNC("_ZNK2nn3mem17StandardAllocator9GetSizeOfEPKv", heap_std_size_of) {
    if (extra_has(c->x[1])) { c->x[0] = extra_size_of(c->x[1]); return; }
    CALL("_ZNK2nn3mem17StandardAllocator9GetSizeOfEPKv");
}
HLE_FUNC("_ZN2nn3mem17StandardAllocator10InitializeEPvm", heap_std_init) {
    if (c->x[2] >= 512ull << 20) g_big_heap = c->x[0], extra_reset();
    uint64_t lr = c->x[30], addr = c->x[1], size = c->x[2];
    uint64_t self = c->x[0];
    CALL("_ZN2nn3mem17StandardAllocator10InitializeEPvm");
    std_note(self, addr, size);
    ov_init(self, addr, size);
    if (ENV("RECOMP_LOG_HEAPS"))
        LOG("[heaps] standard allocator %#llx bytes at %llx from lr %llx\n", (unsigned long long)size,
            (unsigned long long)addr, (unsigned long long)lr);
}

HLE_FUNC("_ZN2nn3mem17StandardAllocator10InitializeEPvmb", heap_std_init_b) {
    if (c->x[2] >= 512ull << 20) g_big_heap = c->x[0], extra_reset();
    uint64_t lr = c->x[30], addr = c->x[1], size = c->x[2];
    uint64_t self = c->x[0];
    CALL("_ZN2nn3mem17StandardAllocator10InitializeEPvmb");
    std_note(self, addr, size);
    ov_init(self, addr, size);
    if (ENV("RECOMP_LOG_HEAPS"))
        LOG("[heaps] standard allocator %#llx bytes (b) at %llx from lr %llx\n", (unsigned long long)size,
            (unsigned long long)addr, (unsigned long long)lr);
}

HLE_FUNC("_ZN2nn3mem17StandardAllocator8AllocateEm", heap_std_alloc) {
    uint64_t lr = c->x[30], size = c->x[1], self = c->x[0];
    uint64_t align = 0;
    if (extra_wanted(c, self, size)) {
        uint64_t p = extra_alloc(size, align);
        if (p) { big_log(c, size, align, p); c->x[0] = p; return; }
    }
    CALL("_ZN2nn3mem17StandardAllocator8AllocateEm");
    if (!c->x[0] && size && extra_on(self) && (c->x[0] = extra_alloc(size, align))) {
        static int n;
        if (n++ < 20) LOG("[heaps] the game's heap is full: a block of %llu KB outside it\n", (unsigned long long)(size >> 10));
        return;
    }
    std_check("standard allocation", self, c->x[0], size, lr);
    ov_alloc(self, c->x[0], size, lr);
    if (!c->x[0] && size) fail_once("standard allocation", lr, size);
    if (!c->x[0] && size && extra_on(self)) extra_full(size);
}

HLE_FUNC("_ZN2nn3mem17StandardAllocator8AllocateEmm", heap_std_alloc_a) {
    uint64_t lr = c->x[30], size = c->x[1], self = c->x[0];
    uint64_t align = c->x[2];
    if (extra_wanted(c, self, size)) {
        uint64_t p = extra_alloc(size, align);
        if (p) { big_log(c, size, align, p); c->x[0] = p; return; }
    }
    CALL("_ZN2nn3mem17StandardAllocator8AllocateEmm");
    if (!c->x[0] && size && extra_on(self) && (c->x[0] = extra_alloc(size, align))) {
        static int n;
        if (n++ < 20) LOG("[heaps] the game's heap is full: a block of %llu KB outside it\n", (unsigned long long)(size >> 10));
        return;
    }
    std_check("standard allocation (aligned)", self, c->x[0], size, lr);
    ov_alloc(self, c->x[0], size, lr);
    if (!c->x[0] && size) fail_once("standard allocation (aligned)", lr, size);
    if (!c->x[0] && size && extra_on(self)) extra_full(size);
}

// nn::mem::StandardAllocator::Reallocate(void *p, size_t size): only checked (RECOMP_LOG_HEAPS's range check)
HLE_FUNC("_ZN2nn3mem17StandardAllocator10ReallocateEPvm", heap_std_realloc) {
    uint64_t lr = c->x[30], size = c->x[2], self = c->x[0], old = c->x[1];
    if (extra_has(old)) {  // (a new block, the old one's contents in it)
        uint64_t have = extra_size_of(old), p = size ? extra_alloc(size, 0) : 0;
        if (p) memcpy((void *)(uintptr_t)p, (void *)(uintptr_t)old, have < size ? have : size);
        if (p || !size) extra_free(old);
        c->x[0] = p;
        return;
    }
    uint64_t old_size = ov_free(self, old, lr);
    CALL("_ZN2nn3mem17StandardAllocator10ReallocateEPvm");
    std_check("standard reallocation", self, c->x[0], size, lr);
    if (c->x[0]) ov_alloc(self, c->x[0], size, lr);
    else if (old && old_size) ov_alloc(self, old, old_size, lr);  // (failed: the old block stays)
    if (!c->x[0] && size) fail_once("standard reallocation", lr, size);
}

// nn::mem::StandardAllocator::Free(void *p): RECOMP_STDCHECK's bookkeeping (cleared before the block is given back)
HLE_FUNC("_ZN2nn3mem17StandardAllocator4FreeEPv", heap_std_free) {
    if (extra_has(c->x[1])) { extra_free(c->x[1]); return; }
    for (int i = 0; i < 16 && c->x[1]; i++)  // (a block of another allocator given back to this one: who)
        if (g_std[i].self == c->x[0] && (c->x[1] < g_std[i].lo || c->x[1] >= g_std[i].hi)) {
            static int n;
            if (n++ < 10) {
                LOG("[heaps] Free(%llx) on the allocator of [%llx, %llx): not its block; from:\n", (unsigned long long)c->x[1],
                    (unsigned long long)g_std[i].lo, (unsigned long long)g_std[i].hi);
                rt_print_guest_chain(c);
                LOG("[heaps]   its first words: %016llx %016llx\n", (unsigned long long)*(uint64_t *)(uintptr_t)c->x[1],
                    (unsigned long long)*(uint64_t *)(uintptr_t)(c->x[1] + 8));
                extern void yoshi_describe_block(uint64_t p);
                yoshi_describe_block(c->x[1]);
            }
            break;
        }
    ov_free(c->x[0], c->x[1], c->x[30]);
    CALL("_ZN2nn3mem17StandardAllocator4FreeEPv");
}

// What the game's own heap has free, in bytes (for the textures' budget, yoshi.c). RECOMP_HEAP_LESS=<MB> (tests): that much less.
uint64_t heaps_free(Cpu *c) {
    static uint64_t a_free;
    static int64_t less = -1;
    if (less < 0) less = getenv("RECOMP_HEAP_LESS") ? (int64_t)atoi(getenv("RECOMP_HEAP_LESS")) << 20 : 0;
    if (!a_free) a_free = loader_find_symbol("_ZNK2nn3mem17StandardAllocator16GetTotalFreeSizeEv");
    if (!a_free || !g_big_heap) return ~0ull;  // (not known: no limit from here)
    Cpu keep = *c;
    c->x[0] = g_big_heap, guest_call(c, a_free);
    uint64_t f = c->x[0];
    *c = keep;
    return f > (uint64_t)less ? f - (uint64_t)less : 0;
}

// (debug) RECOMP_LOG_MEMORY=1: what the game's own heap (its largest StandardAllocator) has free, and its largest free
// piece, every so many calls (yoshi.c: once a frame)
void heaps_log_free(Cpu *c, bool now) {
    static int on = -1, n;
    static uint64_t a_free, a_max;
    if (on < 0) on = getenv("RECOMP_LOG_MEMORY") != NULL;
    if (!on || !g_big_heap || (!now && ++n % 30)) return;
    if (!a_free) a_free = loader_find_symbol("_ZNK2nn3mem17StandardAllocator16GetTotalFreeSizeEv");
    if (!a_max) a_max = loader_find_symbol("_ZNK2nn3mem17StandardAllocator18GetAllocatableSizeEv");
    Cpu keep = *c;
    uint64_t f = 0, m = 0;
    if (a_free) c->x[0] = g_big_heap, guest_call(c, a_free), f = c->x[0];
    if (a_max) c->x[0] = g_big_heap, guest_call(c, a_max), m = c->x[0];
    *c = keep;
    extern uint64_t renderer_present_count(void);
    LOG("[memory] frame %llu: %llu MB free, largest %llu MB, outside it %llu MB (at most %llu)\n", (unsigned long long)renderer_present_count(), (unsigned long long)(f >> 20), (unsigned long long)(m >> 20), (unsigned long long)(g_extra_bytes >> 20), (unsigned long long)(g_extra_most >> 20));
}
