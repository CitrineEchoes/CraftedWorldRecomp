// Yoshi's Crafted World: the capsule machine's eggs fade away just before they stop.
//
// Each egg of the machine (GachaSymbol_C: ten of them, made as the scene begins) plays one of three animations of 4 s and stays
// where it ends: all in the same place, one inside the other. At 16:9 that is just under the picture; a taller one (16:10,
// 4:3) or the wider camera shows them. Their materials are opaque, but the game has the same ones with a dithered fade by the
// distance to the camera (MM_Basic...CameraDepthSimple): an egg about to arrive gets that one with its own textures, fades as it
// rolls and is hidden before it is there; for the game it goes on. RECOMP_YOSHI_EGGS=0: as the game has it. RECOMP_LOG_EGGS=1
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "../rt.h"

#define YE_NAMES 0x700604f9f0ull        // -> the engine's name table: chunks of 16384 names
#define YE_OBJECTS 0x7006207820ull      // -> its objects: 24 bytes each {object, flags, ...}, by the index an object has at +0xc
#define YE_FNAME 0x7000c2e248ull        // FName(this, const char *, 1: made if new)
#define YE_LOAD 0x7000dc8040ull         // StaticLoadObject(class, outer, name, file, flags, sandbox, reconcile)
#define YE_PROCESS_EVENT 0x200          // (an object's table) ProcessEvent(this, function, parameters)
#define YE_CAPSULES 0x388               // GachaSymbolBase's gachaCapsuleMeshArray_: its eggs
#define YE_ROOT (1u << 30)              // (an object's flags: never collected)
#define YE_BEGIN 1.9f                   // s of its animation where an egg begins to fade, and where it is gone: the three of them
#define YE_END 2.4f                     // stop at 3.08, an egg's width further on
#define YE_FAR 1e6f

static uint64_t rd(uint64_t a) { return *(uint64_t *)(uintptr_t)a; }
static uint32_t rd32(uint64_t a) { return *(uint32_t *)(uintptr_t)a; }
static bool obj_ok(uint64_t p) { return p >= 0x7000000000ull && p < 0x7310000000ull && !(p & 7); }
static const char *name_of(uint64_t o) {
    uint32_t i = obj_ok(o) ? rd32(o + 0x18) : 0;
    uint64_t tab = rd(YE_NAMES), chunk = tab && i < 256 * 16384 ? rd(tab + 8 * (i / 16384)) : 0, e = chunk ? rd(chunk + 8 * (i % 16384)) : 0;
    return e ? (const char *)(uintptr_t)(e + 0x10) : "";
}
static uint64_t function_of(uint64_t o, const char *name) {  // (of its class or those it comes from)
    for (uint64_t k = rd(o + 0x10); obj_ok(k); k = rd(k + 0x30))
        for (uint64_t f = rd(k + 0x38); obj_ok(f); f = rd(f + 0x28))
            if (!strcmp(name_of(f), name) && !strcmp(name_of(rd(f + 0x10)), "Function")) return f;
    return 0;
}
typedef struct { _Alignas(16) uint8_t b[32]; } Args;  // (a function's parameters and its answer, as blueprints pass them)
static bool call(Cpu *c, uint64_t o, uint64_t fn, Args *a) {
    if (!fn) return false;
    Cpu keep = *c;
    c->x[0] = o, c->x[1] = fn, c->x[2] = (uint64_t)(uintptr_t)a;
    guest_call(c, rd(rd(o) + YE_PROCESS_EVENT));
    *c = keep;
    return true;
}
static uint64_t arg_obj(const Args *a, int at) { uint64_t v; memcpy(&v, a->b + at, 8); return obj_ok(v) ? v : 0; }

static struct { uint64_t playing, position, visible, material, set_material, make, copy, scalar; } fn;
static uint64_t fading[2];  // the materials with the fade: of MM_BasicSimple, of MM_BasicReflectSimple
static uint64_t length_name, offset_name;
static struct { uint64_t egg, own, mid; enum { YE_WAITING, YE_FALLING, YE_FADING, YE_GONE } is; } eggs[32];
static int log_on;

static uint64_t load_material(Cpu *c, uint64_t meta, const char *name) {
    static uint32_t text[256];  // (the engine's characters are 32 bits)
    char path[256];
    int n = snprintf(path, sizeof path, "/Game/Assets/StandardAssets/Materials/MasterMaterials/Simple/%s.%s", name, name);
    for (int i = 0; i <= n; i++) text[i] = (uint8_t)path[i];
    Cpu keep = *c;
    c->x[0] = meta, c->x[1] = 0, c->x[2] = (uint64_t)(uintptr_t)text, c->x[3] = c->x[4] = c->x[5] = 0, c->x[6] = 1;
    guest_call(c, YE_LOAD);
    uint64_t m = c->x[0];
    *c = keep;
    if (!obj_ok(m) || strcmp(name_of(m), name)) return 0;
    *(uint32_t *)(uintptr_t)(rd(YE_OBJECTS) + 24ull * rd32(m + 0xc) + 8) |= YE_ROOT;  // (nothing else of the game's holds it)
    return m;
}
static uint64_t master_of(uint64_t m) {  // (a material instance's parent, up to the Material)
    for (int i = 0; i < 8 && obj_ok(m); i++, m = rd(m + 0x78)) if (!strcmp(name_of(rd(m + 0x10)), "Material")) return m;
    return 0;
}
static bool ready(Cpu *c, uint64_t egg) {  // (once, as the first machine's scene begins)
    static int state;
    if (state) return state > 0;
    state = -1;
    fn.playing = function_of(egg, "IsPlaying"), fn.position = function_of(egg, "GetPosition"), fn.visible = function_of(egg, "SetVisibility"), fn.material = function_of(egg, "GetMaterial");
    fn.set_material = function_of(egg, "SetMaterial"), fn.make = function_of(egg, "CreateDynamicMaterialInstance");
    Args a = {0};
    if (!fn.playing || !fn.position || !fn.visible || !fn.set_material || !fn.make || !call(c, egg, fn.material, &a)) goto no;
    uint64_t master = master_of(arg_obj(&a, 8));
    if (!master) goto no;
    fading[0] = load_material(c, rd(master + 0x10), "MM_BasicCameraDepthSimple");
    fading[1] = load_material(c, rd(master + 0x10), "MM_BasicReflectCameraDepthSimple");
    if (!fading[0] || !fading[1]) goto no;
    Cpu keep = *c;
    c->x[0] = (uint64_t)(uintptr_t)&length_name, c->x[1] = (uint64_t)(uintptr_t)"fadeLength", c->x[2] = 1, guest_call(c, YE_FNAME);
    c->x[0] = (uint64_t)(uintptr_t)&offset_name, c->x[1] = (uint64_t)(uintptr_t)"fadeOffset", c->x[2] = 1, guest_call(c, YE_FNAME);
    *c = keep;
    state = 1;
    if (log_on) LOG("[eggs] ready\n");
    return true;
no:
    LOG("[eggs] the capsule machine is not as expected: its eggs stay as the game has them\n");
    return false;
}
static void scalar(Cpu *c, uint64_t mid, uint64_t name, float v) {
    Args a = {0};
    memcpy(a.b, &name, 8), memcpy(a.b + 8, &v, 4);
    call(c, mid, fn.scalar, &a);
}
static void set_opacity(Cpu *c, uint64_t mid, float v) {  // (the fade is (distance - offset) / length: with both this large, the same all over)
    scalar(c, mid, length_name, YE_FAR), scalar(c, mid, offset_name, -v * YE_FAR);
}
static uint64_t fading_material(Cpu *c, uint64_t egg, uint64_t own) {  // (put on the egg)
    uint64_t master = master_of(own), with = !strcmp(name_of(master), "MM_BasicSimple") ? fading[0] : !strcmp(name_of(master), "MM_BasicReflectSimple") ? fading[1] : 0;
    if (!with) return 0;
    Args a = {0};
    memcpy(a.b + 8, &with, 8);
    call(c, egg, fn.make, &a);
    uint64_t mid = arg_obj(&a, 16);
    if (!mid) return 0;
    if (!fn.copy) fn.copy = function_of(mid, "K2_CopyMaterialInstanceParameters"), fn.scalar = function_of(mid, "SetScalarParameterValue");
    a = (Args){0}, memcpy(a.b, &own, 8);
    if (fn.scalar && call(c, mid, fn.copy, &a)) return mid;
    return 0;
}
static void put_back(Cpu *c, uint64_t egg, uint64_t own) {
    Args a = {0};
    memcpy(a.b + 8, &own, 8);
    call(c, egg, fn.set_material, &a);
}
static void show(Cpu *c, uint64_t egg, bool on) {
    Args a = {{on}};
    call(c, egg, fn.visible, &a);
}
void yoshi_eggs_begin(void) { memset(eggs, 0, sizeof eggs); }  // (a visit to a machine)
void yoshi_eggs_tick(Cpu *c, uint64_t machine) {  // (the machine's own tick, once a frame)
    static int on = -1;
    if (on < 0) on = !getenv("RECOMP_YOSHI_EGGS") || atoi(getenv("RECOMP_YOSHI_EGGS")), log_on = getenv("RECOMP_LOG_EGGS") != NULL;
    uint64_t list = rd(machine + YE_CAPSULES), objects = rd(YE_OBJECTS);
    uint32_t n = rd32(machine + YE_CAPSULES + 8);
    if (!on || !objects || !list || n > 32) return;
    for (uint32_t i = 0; i < n; i++) {
        uint64_t egg = rd(list + 8ull * i);
        uint32_t at = obj_ok(egg) ? rd32(egg + 0xc) : 0;
        if (!at || at >= rd32(YE_OBJECTS + 0xc) || rd(objects + 24ull * at) != egg || strcmp(name_of(rd(egg + 0x10)), "SkeletalMeshComponent")) continue;
        if (!ready(c, egg)) return;
        if (eggs[i].egg != egg) memset(&eggs[i], 0, sizeof eggs[i]), eggs[i].egg = egg;
        Args a = {0};
        call(c, egg, fn.playing, &a);
        bool playing = a.b[0] & 1;
        float at_s;
        a = (Args){0};
        call(c, egg, fn.position, &a), memcpy(&at_s, a.b, 4);
        if (playing && at_s < YE_BEGIN && eggs[i].is != YE_FALLING) {  // (the game uses it, or again: as it had it)
            if (eggs[i].is == YE_FADING) put_back(c, egg, eggs[i].own);
            if (eggs[i].is == YE_GONE) show(c, egg, true);
            eggs[i].is = YE_FALLING;
        } else if (at_s >= YE_BEGIN && eggs[i].is == YE_FALLING) {
            a = (Args){0};
            call(c, egg, fn.material, &a);
            eggs[i].own = arg_obj(&a, 8), eggs[i].mid = eggs[i].own ? fading_material(c, egg, eggs[i].own) : 0;
            eggs[i].is = YE_FADING;
            if (log_on) LOG("[eggs] %u fades: %s%s\n", i, name_of(eggs[i].own), eggs[i].mid ? "" : ", at once");
        }
        if (eggs[i].is != YE_FADING) continue;
        if (at_s < YE_END) {
            if (eggs[i].mid) set_opacity(c, eggs[i].mid, (YE_END - at_s) / (YE_END - YE_BEGIN));
            continue;
        }
        show(c, egg, false);
        if (eggs[i].own) put_back(c, egg, eggs[i].own);
        eggs[i].is = YE_GONE;
        if (log_on) LOG("[eggs] %u gone at %.2f\n", i, at_s);
    }
}
