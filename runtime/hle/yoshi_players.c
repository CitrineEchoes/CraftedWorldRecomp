// Yoshi's Crafted World with two players: the button icons of each one's own controller.
//
// In a level the game makes one icon widget a player ("press this to eat", over that player's Yoshi): each Yoshi's
// TutorialIconCtrlComponent has its own. Player 2's gets its letters from the icon font's second set, drawn for player 2's
// controller (nvn/yoshi_glyphs.c: the character + 0x1000, which the game has no text with).
// The help blocks' messages are one for both: the first set, drawn for the player who hit the block while it is open.
#include "../input_bind.h"
#include <uchar.h>
#include <stdio.h>
#include <math.h>
#include <stdlib.h>
#include <string.h>

#include "../input_players.h"
#include "../settings.h"
#include "../nvn/kbprompts.h"
#include "../rt.h"

#define YP_NAMES 0x700604f9f0ull       // -> the engine's name table: chunks of 16384 names
#define YP_OBJECTS 0x7006207820ull     // -> its objects: 24 bytes each, by the index an object has at +0xc
#define YP_ENGINE 0x7006036ae8ull      // -> GEngine's place
#define YP_SET_TEXT 0x70006e80ecull    // UOmTextBlock::SetText(this, const FText &)
#define YP_TEXT_STRING 0x7000b00e7cull // FText::ToString(this) -> const FString &
#define YP_STRING_TEXT 0x70020a6a5cull // FText from (const FString &), returned at x8
#define YP_PLAYER 0x7000616248ull      // (an object of the level, EPlayerID: 1, 2) -> that player's Yoshi
#define YP_ICON_CTRL 0x938             // a Yoshi's TutorialIconCtrlComponent
#define YP_CONTROLLER 0x3a0            // a Yoshi's OmPlayerController (APawn::Controller)
#define YP_ICON_WIDGET 0xf8            // its icon (a weak pointer: the object's index, a serial number)
#define YP_BLOCK_VTABLE 0x700577f768ull // AMessageBoxBase: a help block
#define YP_BLOCK_TICK 0x7000370ad4ull
#define YP_BLOCK_OPEN 0x490            // its message is on screen
#define YP_DEATH_BEGINS 0x7000158238ull // (a Yoshi's death, as it begins: a virtual)
#define YP_OTHER_ABOUT 0x70004c2e8cull
#define YP_EGG_BEGINS 0x7000a451d4ull // (a Yoshi's OnBeginWingEgg, as the engine calls it)
#define YP_ACTOR_EVENT 0x7001cb4bc8ull // AActor::ProcessEvent(this, function, parameters)

static uint64_t rd(uint64_t a) { return *(uint64_t *)(uintptr_t)a; }
static uint32_t rd32(uint64_t a) { return *(uint32_t *)(uintptr_t)a; }
static bool obj_ok(uint64_t p) { return p >= 0x7000000000ull && p < 0x7310000000ull && !(p & 7); }
static const char *text_of(uint32_t i) {  // (an FName's)
    uint64_t tab = rd(YP_NAMES), chunk = tab && i < 256 * 16384 ? rd(tab + 8 * (i / 16384)) : 0;
    uint64_t e = chunk ? rd(chunk + 8 * (i % 16384)) : 0;
    return e ? (const char *)(uintptr_t)(e + 0x10) : "";
}
static const char *name_of(uint64_t o) {
    uint32_t i = obj_ok(o) ? rd32(o + 0x18) : 0;
    return i ? text_of(i) : "";
}
static uint64_t outer(uint64_t o) { uint64_t p = obj_ok(o) ? rd(o + 0x20) : 0; return obj_ok(p) ? p : 0; }
static const char *class_of(uint64_t o) { return obj_ok(o) ? name_of(rd(o + 0x10)) : ""; }
static bool alive(uint64_t o) {
    uint64_t list = rd(YP_OBJECTS);
    uint32_t i = rd32(o + 0xc);
    return list && i < rd32(YP_OBJECTS + 0xc) && rd(list + 24ull * i) == o;
}
static const char *alive_name(uint64_t o) { return alive(o) ? class_of(o) : ""; }  // (its class; "": not an object)
static int log_on(void) {
    static int on = -1;
    if (on < 0) on = getenv("RECOMP_LOG_PLAYERS") != NULL;
    return on;
}
static uint64_t player(Cpu *c, uint64_t in_level, int id) {
    Cpu keep = *c;
    c->x[0] = in_level, c->x[1] = (uint64_t)id;
    guest_call(c, YP_PLAYER);
    uint64_t y = c->x[0];
    *c = keep;
    return obj_ok(y) ? y : 0;
}

// ---------------------------------------------------------------- a level's icons
// `text` with its icons' characters from the second set (0: it has none). Each kept: they are a few
uint32_t yoshi_second_char(uint32_t ch);  // (nvn/yoshi_glyphs.c)
static int g_kept;
static uint64_t second_set(Cpu *c, uint64_t text) {
    static struct { uint32_t s[32]; uint64_t text[3]; } kept[16];
    Cpu keep = *c;
    c->x[0] = text;
    guest_call(c, YP_TEXT_STRING);
    uint64_t str = c->x[0], out = 0;
    *c = keep;
    if (!str || !rd(str)) return 0;
    uint32_t s[32], len = rd32(str + 8);  // (the characters and the 0 at their end)
    if (len < 2 || len > 32) return 0;
    bool any = false;
    for (uint32_t i = 0; i < len; i++) {
        s[i] = rd32(rd(str) + 4 * i);
        uint32_t own = s[i];
        any |= (s[i] = yoshi_second_char(own)) != own;
    }
    if (!any) return 0;
    for (int i = 0; i < g_kept; i++)
        if (!memcmp(kept[i].s, s, 4 * len)) return (uint64_t)(uintptr_t)kept[i].text;
    if (g_kept == 16) return 0;
    memcpy(kept[g_kept].s, s, 4 * len);
    static struct { uint64_t data; uint32_t num, max; } arg;
    arg.data = (uint64_t)(uintptr_t)kept[g_kept].s, arg.num = arg.max = len;
    c->x[0] = (uint64_t)(uintptr_t)&arg, c->x[8] = out = (uint64_t)(uintptr_t)kept[g_kept].text;
    guest_call(c, YP_STRING_TEXT);
    *c = keep;
    g_kept++;
    if (log_on()) LOG("[players] player 2's icon: U+%X\n", s[0]);
    return out;
}
// RECOMP_YOSHI_BLOCK=<frame>:<player>:<dx>:<dz>,... (tests): a help block brought to that player's Yoshi
static uint64_t world(void);
static void test_block(Cpu *c) {
    static const char *spec = "";
    static int n;
    if (spec && !*spec) spec = getenv("RECOMP_YOSHI_BLOCK");
    if (!spec) return;
    n++;
    for (const char *s = spec; s; s = strchr(s, ',') ? strchr(s, ',') + 1 : NULL) {
        int f, id;
        float dx, dz, at[3], xyz[3], best = 1e30f;
        if (sscanf(s, "%d:%d:%f:%f", &f, &id, &dx, &dz) != 4 || f != n) continue;
        uint64_t w = world(), y = w ? player(c, w, id) : 0, block = 0;
        if (!y) { LOG("[players] no player %d\n", id); continue; }
        memcpy(xyz, (void *)(uintptr_t)(rd(y + 0x160) + 0x15c), sizeof xyz);
        for (uint32_t i = 0; i < rd32(YP_OBJECTS + 0xc); i++) {
            uint64_t o = rd(rd(YP_OBJECTS) + 24ull * i);
            if (!obj_ok(o) || rd(o) != YP_BLOCK_VTABLE || !strncmp(name_of(o), "Default__", 9) || !obj_ok(rd(o + 0x160))) continue;
            memcpy(at, (void *)(uintptr_t)(rd(o + 0x160) + 0x15c), sizeof at);
            float d = (at[0] - xyz[0]) * (at[0] - xyz[0]) + (at[1] - xyz[1]) * (at[1] - xyz[1]);
            LOG("[players] block %d at %.0f %.0f %.0f\n", rd32(o + 0x480) & 255, at[0], at[1], at[2]);
            if (outer(outer(o)) && d < best) best = d, block = o;
        }
        LOG("[players] player %d at %.0f %.0f %.0f\n", id, xyz[0], xyz[1], xyz[2]);
        if (!block) continue;
        xyz[0] += dx, xyz[2] += dz;
        Cpu keep = *c;
        for (int k = 0; k < 3; k++) c->v[k] = 0, memcpy(&c->v[k], &xyz[k], 4);
        c->x[0] = block, c->x[1] = 0, c->x[2] = 0, c->x[3] = 1;
        guest_call(c, 0x7001cc6f90ull);  // AActor::SetActorLocation
        memcpy(at, (void *)(uintptr_t)(rd(block + 0x160) + 0x15c), sizeof at);
        LOG("[players] block %d now at %.0f %.0f %.0f (%d)\n", rd32(block + 0x480) & 255, at[0], at[1], at[2], (int)c->x[0] & 1);
        *c = keep;
    }
}
// RECOMP_YOSHI_OBJECTS=<frame>:<part of a class's name>,... (tests): the engine's objects of those classes
static void test_objects(void) {
    static int n;
    const char *spec = getenv("RECOMP_YOSHI_OBJECTS");
    if (!spec) return;
    n++;
    for (const char *s = spec; s; s = strchr(s, ',') ? strchr(s, ',') + 1 : NULL) {
        int f;
        char part[64];
        if (sscanf(s, "%d:%63[^,]", &f, part) != 2 || f != n) continue;
        for (uint32_t i = 0; i < rd32(YP_OBJECTS + 0xc); i++) {
            uint64_t o = rd(rd(YP_OBJECTS) + 24ull * i);
            if (!obj_ok(o) || !strstr(class_of(o), part) || !strncmp(name_of(o), "Default__", 9)) continue;
            LOG("[objects] %d %s: %s in %s in %s at %llx\n", n, class_of(o), name_of(o), name_of(outer(o)), name_of(outer(outer(o))), (unsigned long long)o);
            if (getenv("RECOMP_YOSHI_LISTS"))  // (its lists of 2 to 8: which are of the players?)
                for (uint32_t f = 0x28; f < 0x800; f += 8) {
                    uint64_t at = rd(o + f), size = rd(o + f + 8);
                    uint32_t len = (uint32_t)size, room = (uint32_t)(size >> 32);
                    if (at >> 32 != o >> 32 || at & 7 || len < 2 || len > 8 || room < len || room > 64) continue;
                    LOG("[list] %s +%x: %u of %u:", class_of(o), f, len, room);
                    for (int k = 0; k < 12; k++) LOG(" %08x", rd32(at + 4 * k));
                    LOG("\n");
                }
            if (!strcmp(name_of(outer(o)), "PersistentLevel") && obj_ok(rd(o + 0x160))) {  // (an actor: where its root is)
                float at[3];
                memcpy(at, (void *)(uintptr_t)(rd(o + 0x160) + 0x190), sizeof at);
                LOG("[place] %s %s: %.0f %.0f %.0f\n", class_of(o), name_of(o), at[0], at[1], at[2]);
            }
        }
    }
}
// RECOMP_YOSHI_WIDGETS=<frame>:<class>,... (tests): the widgets within those user widgets, each with its parent and its slot
static void test_widgets(void) {
    static int n;
    const char *spec = getenv("RECOMP_YOSHI_WIDGETS");
    if (!spec) return;
    n++;
    for (const char *s = spec; s; s = strchr(s, ',') ? strchr(s, ',') + 1 : NULL) {
        int f;
        char part[64];
        if (sscanf(s, "%d:%63[^,]", &f, part) != 2 || f != n) continue;
        bool users = !strcmp(part, "?");  // ("?": which user widgets there are)
        for (uint32_t i = 0; i < rd32(YP_OBJECTS + 0xc); i++) {
            uint64_t o = rd(rd(YP_OBJECTS) + 24ull * i), tree = obj_ok(o) ? outer(o) : 0, user = tree ? outer(tree) : 0;
            if (!user || strcmp(class_of(tree), "WidgetTree") || strstr(class_of(user), "Blueprint") || strstr(class_of(user), "Class")) continue;
            if (users) {
                static uint64_t last;
                if (user != last && !strncmp(name_of(outer(user)), "OmInst", 6)) LOG("[user] %d %s %llx\n", n, class_of(user), (unsigned long long)user);
                last = user;
                continue;
            }
            if (strcmp(class_of(user), part)) continue;
            uint64_t slot = rd(o + 0x28);
            LOG("[wtree] %d %llx %s: %s %s %llx in %s, slot %s", n, (unsigned long long)user, class_of(user), class_of(o), name_of(o), (unsigned long long)o, obj_ok(slot) ? name_of(rd(slot + 0x28)) : "-", class_of(slot));
            if (obj_ok(slot)) { LOG(" "); for (int k = 0; k < 10; k++) { float v; memcpy(&v, (void *)(uintptr_t)(slot + 0x38 + 4ull * k), 4); LOG(" %.4g", v); } }
            for (int k = 0; strstr(class_of(o), "Image") && k < 0x100; k += 8) {  // (its picture; a material's values)
                uint64_t m = rd(o + 0xf8 + (uint64_t)k);
                if (!obj_ok(m) || !alive(m)) continue;
                LOG(" +%x %s %s", 0xf8 + k, class_of(m), name_of(m));
                if (strcmp(class_of(m), "MaterialInstanceDynamic")) continue;
                LOG(" of %s", name_of(rd(m + 0x78)));
                for (uint32_t v = 0; v < rd32(m + 0xb8 + 8) && v < 8; v++) {
                    uint64_t e = rd(m + 0xb8) + 40ull * v;
                    const float *x = (float *)(uintptr_t)(e + 8);
                    LOG(" {%s %.3f %.3f %.3f %.3f}", text_of(rd32(e)), x[0], x[1], x[2], x[3]);
                }
                for (uint32_t v = 0; v < rd32(m + 0xa8 + 8) && v < 8; v++) {
                    uint64_t e = rd(m + 0xa8) + 32ull * v;
                    LOG(" {%s", text_of(rd32(e)));
                    LOG(" %s", name_of(rd(e + 8)));
                    LOG("}");
                }
            }
            LOG("\n");
        }
    }
}
// (tests) A Yoshi runs along one of the level's paths (MapPath_C, a straight piece from its actor's place): it is put on the
// nearest one of that number, as a bus's SetPlayerToDestinationPath does
static void test_path(Cpu *c, uint64_t yoshi, int number, const float *at) {
    char name[40];
    uint64_t best = 0;
    float dist = 0;
    snprintf(name, sizeof name, "BPMapPath_Spawned%d", number);
    for (uint32_t i = 0; i < rd32(YP_OBJECTS + 0xc); i++) {
        uint64_t o = rd(rd(YP_OBJECTS) + 24ull * i);
        float p[3];
        if (!obj_ok(o) || strcmp(class_of(o), "MapPath_C") || strcmp(name_of(o), name) || !obj_ok(rd(o + 0x160))) continue;
        memcpy(p, (void *)(uintptr_t)(rd(o + 0x160) + 0x190), sizeof p);
        if (!p[0] && !p[1] && !p[2]) continue;  // (the level's copy that is not in play)
        float d = __builtin_sqrtf((p[0] - at[0]) * (p[0] - at[0]) + (p[1] - at[1]) * (p[1] - at[1]));
        if (!best || d < dist) best = o, dist = d;
    }
    Cpu keep = *c;
    c->x[0] = yoshi, guest_call(c, 0x70004b7688ull);
    uint64_t on = c->x[0];
    if (best && obj_ok(on)) {
        c->x[0] = on, c->x[1] = best, c->x[2] = 0, c->v[0] = 0, memcpy(&c->v[0], &dist, 4);
        guest_call(c, 0x700049d944ull);
    }
    *c = keep;
    LOG("[at] on %s: %s, %.0f along it\n", name, best && obj_ok(on) ? "yes" : "NO", dist);
}
// RECOMP_YOSHI_REFS=<frame>:<part of a class's name>,... (tests): who has those objects: a pointer, a weak pointer or a list
static void test_refs(void) {
    static int n;
    const char *spec = getenv("RECOMP_YOSHI_REFS");
    if (!spec) return;
    n++;
    for (const char *s = spec; s; s = strchr(s, ',') ? strchr(s, ',') + 1 : NULL) {
        int f, many = 0;
        char part[64];
        uint64_t what[16];
        if (sscanf(s, "%d:%63[^,]", &f, part) != 2 || f != n) continue;
        uint32_t all = rd32(YP_OBJECTS + 0xc), size_at = 0;
        for (uint32_t i = 0; i < all && !size_at; i++) {  // (where a class has its objects' size: PlayerInputSyncComponent's is 0x178)
            uint64_t o = rd(rd(YP_OBJECTS) + 24ull * i);
            if (obj_ok(o) && !strcmp(class_of(o), "PlayerInputSyncComponent"))
                for (uint32_t at = 0x28; at < 0x100 && !size_at; at += 4) if (rd32(rd(o + 0x10) + at) == 0x178) size_at = at;
        }
        LOG("[refs] sizes at +0x%x\n", size_at);
        if (!size_at) continue;
        for (uint32_t i = 0; i < all && many < 16; i++) {
            uint64_t o = rd(rd(YP_OBJECTS) + 24ull * i);
            if (obj_ok(o) && !strcmp(class_of(o), part) && strncmp(name_of(o), "Default__", 9) && !strstr(name_of(o), "Archetype")) what[many++] = o;
        }
        for (int k = 0; k < many; k++) LOG("[refs] %s %d: %llx, table %llx\n", part, k, (unsigned long long)what[k], (unsigned long long)rd(what[k]));
        for (uint32_t i = 0; i < all; i++) {
            uint64_t o = rd(rd(YP_OBJECTS) + 24ull * i), cls = obj_ok(o) ? rd(o + 0x10) : 0;
            if (!obj_ok(cls)) continue;
            uint32_t size = rd32(cls + size_at);
            if (size < 0x30 || size > 0x3000) continue;
            for (uint32_t at = 0x28; at + 8 <= size; at += 8) {
                uint64_t v = rd(o + at);
                for (int k = 0; k < many; k++) {
                    if (v == what[k]) LOG("[refs] %s %d: %s %s +0x%x\n", part, k, class_of(o), name_of(o), at);
                    else if ((uint32_t)v == rd32(what[k] + 0xc) && v >> 32 && v >> 32 < 0x10000000) LOG("[refs] %s %d: weak, %s %s +0x%x\n", part, k, class_of(o), name_of(o), at);
                }
                uint32_t num = at + 16 <= size ? rd32(o + at + 8) : 0, max = num ? rd32(o + at + 12) : 0;
                if (!obj_ok(v) || !num || num > 8 || max < num || max > 64) continue;
                for (uint32_t j = 0; j < num; j++)
                    for (int k = 0; k < many; k++) if (rd(v + 8ull * j) == what[k]) LOG("[refs] %s %d: %s %s list +0x%x [%u of %u]\n", part, k, class_of(o), name_of(o), at, j, num);
            }
        }
    }
}
// The level on screen: the engine's viewport's world
static uint64_t world(void) {
    static uint32_t view_at, world_at;  // (their places in the engine and in the viewport)
    uint64_t at = rd(YP_ENGINE), e = at ? rd(at) : 0, list = rd(YP_OBJECTS);
    if (!e || !list) return 0;
    if (!world_at) {
        static int wait;
        if (wait++ % 60) return 0;
        for (uint32_t i = 0; i < rd32(YP_OBJECTS + 0xc) && !world_at; i++) {
            uint64_t o = rd(list + 24ull * i);
            if (!obj_ok(o) || strcmp(class_of(o), "World")) continue;
            for (uint32_t v = 0x28; v < 0x1000 && !world_at; v += 8) {
                uint64_t view = rd(e + v);
                if (!obj_ok(view) || !strstr(alive_name(view), "ViewportClient")) continue;
                for (uint32_t w = 0x28; w < 0x200 && !world_at; w += 8) if (rd(view + w) == o) view_at = v, world_at = w;
            }
        }
        if (!world_at) return 0;
        if (log_on()) LOG("[players] viewport +0x%x, world +0x%x\n", view_at, world_at);
    }
    uint64_t view = rd(e + view_at);
    return obj_ok(view) ? rd(view + world_at) : 0;
}
// RECOMP_YOSHI_PLAYERS=<frame>:<how many>,... (the study of a 3-4 player mode, tests only): in a level, more local players
// than the game's two. Its own way (0x700003e3e8, which stops at 2 and gives the third no EPlayerID), one player a time:
// the level's game mode gets the new player's line in its table of EPlayerIDs, then the engine's CreateLocalPlayer, the
// player's id and its controller
static uint64_t object_of(const char *part) {
    for (uint32_t i = 0; i < rd32(YP_OBJECTS + 0xc); i++) {
        uint64_t o = rd(rd(YP_OBJECTS) + 24ull * i);
        if (obj_ok(o) && strstr(class_of(o), part) && strncmp(name_of(o), "Default__", 9)) return o;
    }
    return 0;
}
// A list of the game's (pointer, how many, room) made `n` long in the game's own memory, so that it can free it: the new
// entries are copies of the first. False when it is empty or already that long
static bool grow(Cpu *c, uint64_t list, uint32_t size, uint32_t n) {
    uint32_t have = rd32(list + 8);
    if (!have || have >= n) return false;
    Cpu keep = *c;
    if (rd32(list + 12) < n) {
        c->x[0] = rd(list), c->x[1] = (uint64_t)size * n, c->x[2] = 0;
        guest_call(c, 0x7000ac5fe8ull);  // FMemory::Realloc
        *(uint64_t *)(uintptr_t)list = c->x[0], *(uint32_t *)(uintptr_t)(list + 12) = n;
    }
    *c = keep;
    for (uint32_t k = have; k < n; k++) memcpy((void *)(uintptr_t)(rd(list) + (uint64_t)size * k), (void *)(uintptr_t)rd(list), size);
    *(uint32_t *)(uintptr_t)(list + 8) = n;
    return true;
}
static void yoshi_text(uint64_t name, char *s, size_t room) { snprintf(s, room, "%s %u", text_of((uint32_t)name), (uint32_t)(name >> 32)); }
// The save has two players' choices of a Yoshi (24 bytes each: at +0x28, how many at +0x30): two more, each with the first
// Yoshi nobody else has. (yoshis: pointers at +0x28, how many at +0x30, an id at +0x28 in each)
static void test_choices(Cpu *c, uint64_t yoshis, uint64_t save) {
    uint32_t have = rd32(save + 0x30);
    LOG("[3p] %u Yoshis, %u choices in the save\n", rd32(yoshis + 0x30), have);
    if (!grow(c, save + 0x28, 24, 4)) return;
    uint64_t (*choice)[3] = (uint64_t (*)[3])(uintptr_t)rd(save + 0x28);
    for (uint32_t k = have; k < 4; k++) {
        bool found = false;
        for (int own = 1; own >= 0 && !found; own--) for (uint32_t i = 0; i < rd32(yoshis + 0x30) && !found; i++) {
            uint64_t y = rd(rd(rd(yoshis + 0x28) + 8ull * i) + 0x28);
            char s[64];
            yoshi_text(y, s, sizeof s);
            bool used = false;
            for (uint32_t j = 0; j < k; j++) used |= choice[j][0] == y;
            if (!used && (!own || (k >= 2 && !strcmp(s, g_settings.p34_yoshis[k - 2])))) choice[k][0] = y, found = true;
        }
        LOG("[3p] player %u: Yoshi %s %u\n", k + 1, text_of((uint32_t)choice[k][0]), (uint32_t)(choice[k][0] >> 32));
    }
}
// The level's camera keeps a record of 0x90 bytes a player (at +0x1e0: its manager, EPlayerID at +8, the Yoshi at +0xc,
// weak), made for two and gone through for as many as there are: the rules' camera (weak, +0x374) -> its component +0x408
static void test_records(Cpu *c) {
    uint64_t rule = object_of("NormalGameRule");
    uint32_t i = rule ? rd32(rule + 0x374) : 0;
    uint64_t cam = i && i < rd32(YP_OBJECTS + 0xc) ? rd(rd(YP_OBJECTS) + 24ull * i) : 0, o = obj_ok(cam) ? rd(cam + 0x408) : 0;
    if (!obj_ok(o)) { LOG("[3p] no camera\n"); return; }
    uint32_t have = rd32(o + 0x1e8);
    LOG("[3p] camera %s, %s: %u records\n", class_of(cam), class_of(o), have);
    if (!grow(c, o + 0x1e0, 0x90, 4)) return;
    uint8_t (*rec)[0x90] = (uint8_t (*)[0x90])(uintptr_t)rd(o + 0x1e0);
    for (uint32_t k = have; k < 4; k++) {
        rec[k][8] = (uint8_t)(k + 1);
        memset(rec[k] + 0xc, 255, 4), memset(rec[k] + 0x10, 0, 4);
    }
}
// The level's state keeps each player's life in a list of two (8 bytes each: at +0x618, how many at +0x620). A player it has no
// line for has life 0: it is drawn standing, reads its controller, and may not take a step because the game has it as dead
static void test_lives(Cpu *c, uint64_t w) {
    uint64_t state, watch;
    { Cpu keep = *c; c->x[0] = w, guest_call(c, 0x70000582a0ull), state = c->x[0]; *c = keep; }
    if (!obj_ok(state)) { LOG("[3p] no level state\n"); return; }
    LOG("[3p] %s: %u lives, %u places to start, %u numbers of them\n", class_of(state), rd32(state + 0x620), rd32(state + 0x5a0), rd32(state + 0x5b0));
    if (!getenv("RECOMP_YOSHI_NO_LIVES")) grow(c, state + 0x618, 8, 4);
    grow(c, state + 0x598, 8, 4), grow(c, state + 0x5a8, 4, 4);
    // The game's watch over the controllers has a list of two as well (+0x70, 16 bytes each), and goes through it for as many
    // players as there are: past its end, a controller is "gone" and after 5 s the menu of the number of players opens
    { Cpu keep = *c; c->x[0] = w, guest_call(c, 0x700061c5a4ull), watch = c->x[0]; *c = keep; }
    watch = obj_ok(watch) ? rd(watch + 0x90) : 0;
    if (!obj_ok(watch)) { LOG("[3p] no watch over the controllers\n"); return; }
    LOG("[3p] %u controllers watched, on %u\n", rd32(watch + 0x78), rd32(watch + 0x44) >> 8 & 0xff);
    if (!getenv("RECOMP_YOSHI_NO_WATCH")) grow(c, watch + 0x70, 16, 4);
}
// What players 1 and 2 have the same and player 3 has otherwise, in `what` (the same object of each): pointers by their class
static void test_differ(const char *what, const uint64_t o[3], uint32_t size) {
    if (!obj_ok(o[0]) || !obj_ok(o[1]) || !obj_ok(o[2])) { LOG("[diff] %s: %llx %llx %llx\n", what, (unsigned long long)o[0], (unsigned long long)o[1], (unsigned long long)o[2]); return; }
    LOG("[diff] == %s: %s, %s, %s\n", what, class_of(o[0]), class_of(o[1]), class_of(o[2]));
    for (uint32_t at = 0x28; at < size; at += 8) {
        uint64_t v[3];
        const char *k[3];
        for (int i = 0; i < 3; i++) v[i] = rd(o[i] + at), k[i] = obj_ok(v[i]) ? "pointer" : "";
        if (*k[0] || *k[1] || *k[2]) {
            if (k[0] == k[1] && k[1] == k[2]) continue;
            if (!*k[0] != !*k[1]) continue;
            LOG("[diff] %s +0x%x: %llx %llx %llx\n", what, at, (unsigned long long)v[0], (unsigned long long)v[1], (unsigned long long)v[2]);
        } else for (int h = 0; h < 2; h++) {
            uint32_t w[3];
            for (int i = 0; i < 3; i++) w[i] = (uint32_t)(v[i] >> 32 * h);
            if (w[0] == w[1] && w[2] != w[0]) LOG("[diff] %s +0x%x: %x, 3: %x\n", what, at + 4 * h, w[0], w[2]);
        }
    }
}
// The questions the game asks before a Yoshi may jump or walk, asked for each player (tests)
static void test_gates(Cpu *c, int n) {
    static const struct { const char *what; uint32_t virt; uint64_t fn; uint64_t arg; } q[] = {
        { "virtual 940(1)", 0x940, 0, 1 }, { "virtual 938", 0x938, 0, 0 }, { "virtual 928", 0x928, 0, 0 }, { "locked 4b7738", 0, 0x70004b7738ull, 0 },
        { "4bbb78", 0, 0x70004bbb78ull, 0 }, { "4bf95c", 0, 0x70004bf95cull, 0 }, { "4bfa84(0)", 0, 0x70004bfa84ull, 0 }, { "in the air 4bc750", 0, 0x70004bc750ull, 0 },
        { "move input 4c0550", 0, 0x70004c0550ull, 0 }, { "jump key 4c0a74(1)", 0, 0x70004c0a74ull, 1 }, { "may jump 4f3fa4(3)", 0, 0x70004f3fa4ull, 3 },
        { "may act 4f42f4(3)", 0, 0x70004f42f4ull, 3 } };
    uint64_t y[3];
    for (int i = 0; i < 3; i++) if (!obj_ok(y[i] = player(c, world(), i + 1))) return;
    for (unsigned k = 0; k < sizeof q / sizeof *q; k++) {
        unsigned r[3];
        for (int i = 0; i < 3; i++) {
            Cpu keep = *c;
            c->x[0] = y[i], c->x[1] = q[k].arg, c->x[2] = 0;
            guest_call(c, q[k].fn ? q[k].fn : rd(rd(y[i]) + q[k].virt));
            r[i] = (unsigned)c->x[0] & 1;
            *c = keep;
        }
        LOG("[gate] %d %-22s %u %u %u%s\n", n, q[k].what, r[0], r[1], r[2], r[0] == r[1] && r[1] != r[2] ? "   <-- 3" : "");
    }
    for (int i = 0; i < 3; i++) {
        float d[8];
        memcpy(d, (void *)(uintptr_t)(y[i] + 0x940), sizeof d);
        LOG("[gate] %d player %d: 940 %.2f %.2f right %.2f %.2f %.2f forward %.2f %.2f %.2f, af8 %02x 9b8 %02x 9d8 %02x\n", n, i + 1, d[0], d[1], d[2], d[3], d[4], d[5], d[6], d[7],
            rd32(y[i] + 0xaf8) & 0xff, rd32(y[i] + 0x9b8) & 0xff, rd32(y[i] + 0x9d8) & 0xff);
    }
}
static void test_compare(Cpu *c) {
    uint64_t y[3], pc[3], in[3], lp[3], ic[3];
    for (int i = 0; i < 3; i++) {
        y[i] = player(c, world(), i + 1);
        if (!y[i]) return;
        pc[i] = rd(y[i] + YP_CONTROLLER), in[i] = rd(y[i] + 0x910), lp[i] = rd(pc[i] + 0x3c8);
        ic[i] = rd(y[i] + 0x158);
    }
    // (each object the Yoshi or its controller has: its class's size is where the input component's class has 0x178)
    uint32_t size_at = 0;
    for (uint32_t at = 0x28; at < 0x100 && !size_at; at += 4) if (rd32(rd(in[0] + 0x10) + at) == 0x178) size_at = at;
    LOG("[diff] sizes at +0x%x\n", size_at);
    for (int from = 0; from < 2 && size_at; from++)
        for (uint32_t at = 0x28; at < (from ? 0x6d0u : 0xd00u); at += 8) {
            uint64_t o[3];
            bool own = true;
            for (int i = 0; i < 3; i++) {
                uint64_t of = from ? pc[i] : y[i];
                o[i] = rd(of + at), own = own && obj_ok(o[i]) && alive(o[i]) && outer(o[i]) == of;
            }
            if (!own || rd(o[0] + 0x10) != rd(o[2] + 0x10)) continue;
            uint32_t size = rd32(rd(o[0] + 0x10) + size_at);
            char name[80];
            snprintf(name, sizeof name, "%s+%x %s", from ? "pc" : "y", at, class_of(o[0]));
            if (strstr(name, "Mesh") || strstr(name, "Particle") || strstr(name, "Sound")) continue;
            test_differ(name, o, size < 0x2000 ? size : 0x2000);
        }
    test_differ("yoshi", y, 0xd00), test_differ("controller", pc, 0x6d0), test_differ("sync", in, 0x178);
    test_differ("local", lp, 0x1d0), test_differ("yoshi's +0x158", ic, 0x140);
}
static uint64_t game_of(Cpu *c, uint64_t w) {  // (the world's UOmGameInstance)
    Cpu keep = *c;
    c->x[0] = w, guest_call(c, 0x70006167acull);
    uint64_t game = c->x[0];
    *c = keep;
    return game;
}
static int players_want;  // (how many players a level shall have; 0: the game's own)
static uint64_t extras_in;   // (the level where players 3 and 4 are or have been: what was made for them there is hidden, not forgotten)
static uint64_t players_in;  // (the level that has them; 0: one just set up. A level begun again can have the old one's address)
// A level is set up for two: begun with more local players, the third and fourth get EPlayerID 0 and no Yoshi, and what goes
// through all players as it begins (the starting tape: 0x70004759ac) falls over the missing one. So before a game mode sets up
// its players (its virtual), the game's own function leaves two; the rest come back in the level's course
static const uint64_t mode_setup[3] = { 0x70001bbfa8ull, 0x7000582968ull, 0x700064dcc4ull };
// How many: those who joined on the players' screen (hle/input_players.c) and have a controller, as each level is set up
static int players_chosen(Cpu *c) {
    if (getenv("RECOMP_YOSHI_PLAYERS")) return players_want;  // (a test says)
    uint64_t game = game_of(c, c->x[0]);
    bool two = obj_ok(game) && (int)rd32(game + 0x40) >= 2;  // (the game itself is with two: not on the title, nor for one player)
    int more = input_extra_begin(two ? input_extra_wanted() : 0);
    if (more) LOG("[3p] the level is for %d players\n", 2 + more);
    return more ? 2 + more : 0;
}
static void setup_two(Cpu *c, int which) {
    players_in = extras_in = 0;
    int before = players_want;
    players_want = players_chosen(c);
    if (players_want > 2 || before > 2) {
        uint64_t mode = c->x[0], game = game_of(c, mode);
        LOG("[3p] a level is set up: %d local players\n", obj_ok(game) ? (int)rd32(game + 0x40) : -1);
        if (obj_ok(game) && (int)rd32(game + 0x40) > 2) {
            Cpu keep = *c;
            c->x[0] = game, c->x[1] = 2, c->x[2] = 0;
            guest_call(c, 0x700003e3e8ull);
            *c = keep;
            LOG("[3p] now %d\n", (int)rd32(game + 0x40));
        }
    }
    GuestFn own = dispatch_lookup(mode_setup[which]);
    if (own) own(c);
}
static void setup_course(Cpu *c) { setup_two(c, 0); }
static void setup_other(Cpu *c) { setup_two(c, 1); }
static void setup_base(Cpu *c) { setup_two(c, 2); }
// A Yoshi out of life: the game asks whether it is the last one (0x70001583b8: are players 1 and 2 dead or in their eggs?)
// and marks its death as the game's end (+0x12c; the Yoshi's virtual +0x9f0). Not while player 3 or 4 is about: both undone
static uint64_t ask(Cpu *c, uint64_t fn, uint64_t a, uint64_t b) {
    Cpu keep = *c;
    c->x[0] = a, c->x[1] = b, c->x[2] = 0;
    guest_call(c, fn);
    uint64_t v = c->x[0];
    *c = keep;
    return v;
}
static void death_begins(Cpu *c) {
    uint64_t death = c->x[0];
    dispatch_lookup(YP_DEATH_BEGINS)(c);
    if (players_want < 3 || !(*(uint8_t *)(uintptr_t)(death + 0x12c) & 1)) return;
    uint64_t dead = ask(c, 0x7000dd78c0ull, death + 0xf8, 0), w = world();
    for (int id = 3; id <= 4 && w && obj_ok(dead); id++) {
        uint64_t y = player(c, w, id);
        if (!y || y == dead || ask(c, rd(rd(y) + 0x940), y, 0) & 1 || ask(c, 0x70004b1618ull, y, 1) & 1) continue;  // (dead, in its egg)
        *(uint8_t *)(uintptr_t)(death + 0x12c) &= (uint8_t)~1u;
        ask(c, rd(rd(dead) + 0x9f0), dead, 0);
        LOG("[3p] a Yoshi died, player %d is still there: no game over\n", id);
        return;
    }
    LOG("[3p] the last Yoshi died\n");
}
// Whom a winged egg flies to: the nearest other player (this, w1, only those about?, s0: how far at most, below 0: any), of
// players 1 and 2 (0x70004c2a7c: tools/gen.py wraps it). Players 3 and 4 too
static bool about(Cpu *c, uint64_t y) { return ask(c, rd(rd(y) + 0x970), y, 0) & 1; }
void yoshi_nearest_player(Cpu *c, GuestFn orig) {
    uint64_t self = c->x[0], w = 0;
    bool active = c->x[2] & 1;
    float far, a[2], b[2];
    memcpy(&far, &c->v[0], 4);
    orig(c);
    if (players_want < 3 || !obj_ok(self) || !obj_ok(rd(self + 0x160)) || !(w = world())) return;
    uint64_t best = c->x[0];
    float least = 1e30f;
    memcpy(a, (void *)(uintptr_t)(rd(self + 0x160) + 0x190), sizeof a);
    if (obj_ok(best) && obj_ok(rd(best + 0x160))) {
        memcpy(b, (void *)(uintptr_t)(rd(best + 0x160) + 0x190), sizeof b);
        least = (b[0] - a[0]) * (b[0] - a[0]) + (b[1] - a[1]) * (b[1] - a[1]);
    }
    for (int id = 3; id <= 4; id++) {
        uint64_t y = player(c, w, id);
        if (!y || y == self || !obj_ok(rd(y + 0x160)) || (active && !about(c, y))) continue;
        memcpy(b, (void *)(uintptr_t)(rd(y + 0x160) + 0x190), sizeof b);
        float d = (b[0] - a[0]) * (b[0] - a[0]) + (b[1] - a[1]) * (b[1] - a[1]);
        if (d < least && (far < 0 || d <= far * far)) least = d, best = y;
    }
    c->x[0] = best;
}
// The EPlayerID of the player with that index: the game's loops over the players know two (tools/gen.py YOSHI_PLAYER_IDS)
uint32_t yoshi_player_id(uint32_t index) {
    return index < (players_want > 2 ? (uint32_t)players_want : 2u) ? index + 1 : 0;
}
// "The other player" of one (its EPlayerID): 2 for 1, 1 for any other - who may climb on whom, and who is carried (tools/gen.py
// YOSHI_OTHER_PLAYERS). With 3 or 4: the one it carries or is on, else the nearest that is about, else the nearest
static uint8_t landed_on[5];  // (each player's: on whom it wants to climb)
#define YP_WISHES(y) (rd32((y) + 0xe6c) & 4)  // (the Yoshi will climb on another at its next step)
uint32_t yoshi_other_player(Cpu *c, uint32_t id) {
    uint64_t w, self;
    uint32_t two = id == 1 ? 2 : 1;
    if (players_want < 3 || !(w = world()) || !(self = player(c, w, (int)id)) || !obj_ok(rd(self + 0x160))) return two;
    uint64_t with = ask(c, 0x70004bbbecull, self, 0);  // (who carries it)
    if (!with) with = ask(c, 0x70004c2790ull, self, 0);  // (whom it carries)
    if (!with && id <= 4 && landed_on[id] && YP_WISHES(self) && player(c, w, landed_on[id])) return landed_on[id];
    uint32_t best = 0;
    float least = 0, a[3], b[3];
    bool active = false;
    memcpy(a, (void *)(uintptr_t)(rd(self + 0x160) + 0x190), sizeof a);
    for (uint32_t i = 1; i <= 4; i++) {
        uint64_t y = i == id ? 0 : player(c, w, (int)i);
        if (!y || !obj_ok(rd(y + 0x160))) continue;
        if (y == with) return i;
        memcpy(b, (void *)(uintptr_t)(rd(y + 0x160) + 0x190), sizeof b);
        float d = (b[0] - a[0]) * (b[0] - a[0]) + (b[1] - a[1]) * (b[1] - a[1]) + (b[2] - a[2]) * (b[2] - a[2]);
        bool on = about(c, y);
        if (!best || (on && !active) || (on == active && d < least)) best = i, least = d, active = on;
    }
    return best ? best : two;
}
// What keeps the Yoshis from going through one another, and sees who lands on whom, knows of one pair: here it goes over every two
#define YP_PAIR_TICK 0x7000136310ull
static void pair_tick(Cpu *c) {
    uint64_t keeper = c->x[0], w = players_want > 2 ? world() : 0, y[5] = { 0 };
    if (!w) { dispatch_lookup(YP_PAIR_TICK)(c); return; }
    Cpu keep = *c;
    guest_call(c, 0x700064fb18ull);  // (its actor's own tick)
    *c = keep;
    uint64_t was[2] = { rd(keeper + 0x434), rd(keeper + 0x43c) };
    for (int i = 1; i <= 4; i++) {
        y[i] = player(c, w, i);
        if (!y[i] || !obj_ok(rd(y[i] + 0x160)) || !about(c, y[i])) y[i] = 0;
        if (!y[i] || !YP_WISHES(y[i])) landed_on[i] = 0;
    }
    for (int i = 1; i < 4; i++) for (int k = i + 1; k <= 4; k++) {
        if (!y[i] || !y[k]) continue;
        bool a = YP_WISHES(y[i]), b = YP_WISHES(y[k]);
        ask(c, 0x7000dd7608ull, keeper + 0x434, y[i]), ask(c, 0x7000dd7608ull, keeper + 0x43c, y[k]);  // (FWeakObjectPtr's =)
        ask(c, 0x7000136334ull, keeper, 0);
        if (!a && YP_WISHES(y[i])) landed_on[i] = (uint8_t)k;
        if (!b && YP_WISHES(y[k])) landed_on[k] = (uint8_t)i;
    }
    *(uint64_t *)(uintptr_t)(keeper + 0x434) = was[0], *(uint64_t *)(uintptr_t)(keeper + 0x43c) = was[1];
    *c = keep;
}
// A level's goal: where one of them lands (x0 the scene's landing point, w1 which, w2 of how many, x8 the FTransform): apart for exactly two,
// else all in the middle. In a row, a little closer than two
void yoshi_goal_place(Cpu *c, GuestFn orig) {
    uint64_t point = c->x[0], out = c->x[8];
    int which = (int32_t)c->x[1], many = (int32_t)c->x[2];
    orig(c);
    if (players_want < 3 || many < 3 || which < 0 || which >= many) return;
    float end[2][3], at[3];
    Cpu keep = *c;
    for (int i = 0; i < 2; i++) {  // (the two places of two players)
        c->x[0] = point, c->x[1] = (uint64_t)i, c->x[2] = 2, c->x[8] = out;
        orig(c);
        memcpy(end[i], (void *)(uintptr_t)(out + 0x10), sizeof end[i]);
        *c = keep;
    }
    float f = 0.82f * (float)(many - 1 - 2 * which);  // (more, and the stars at the sides cover the first and the last)
    for (int k = 0; k < 3; k++) at[k] = (end[0][k] + end[1][k]) / 2 + (end[0][k] - end[1][k]) / 2 * f;
    memcpy((void *)(uintptr_t)(out + 0x10), at, sizeof at);
}
// "Is another player about?" (a virtual of the Yoshi, of players 1 and 2)
static void other_about(Cpu *c) {
    uint64_t self = c->x[0], w;
    dispatch_lookup(YP_OTHER_ABOUT)(c);
    if (c->x[0] & 1 || players_want < 3 || !(w = world())) return;
    for (int id = 3; id <= 4; id++) {
        uint64_t y = player(c, w, id);
        if (y && y != self && about(c, y)) { c->x[0] = 1; return; }
    }
}
// A Yoshi gets into its winged egg: with "the other" player in one already the game stops the level (its lock no. 6, all but this
// egg). Not while anybody is about
static void egg_begins(Cpu *c) {
    uint64_t self = c->x[0], w;
    if (getenv("RECOMP_YOSHI_EGGWATCH")) LOG("[egg] %s begins\n", name_of(self)), rt_print_guest_chain(c);
    dispatch_lookup(YP_EGG_BEGINS)(c);
    if (players_want < 3 || !obj_ok(self) || !(w = world())) return;
    for (int id = 1; id <= 4; id++) {
        uint64_t y = player(c, w, id);
        if (!y || y == self || !about(c, y)) continue;
        Cpu keep = *c;
        c->x[0] = self, c->x[1] = 0, c->x[2] = 6, c->x[3] = 0;
        guest_call(c, 0x70006170a4ull);
        *c = keep;
        return;
    }
}
// The level's interface has a life gauge (with the player's arrow: J3 and J4 are the game's own) and a counter's balloon for two (a list at +0x480, weak pointers): two
// more, made as its own set-up makes them (0x700050ef24). A Yoshi looks for its own as it is made
static void test_gauges(Cpu *c, uint64_t w) {
    uint64_t ui = ask(c, 0x7000058454ull, w, 0);
    if (!obj_ok(ui)) { LOG("[3p] no interface\n"); return; }
    uint32_t have = rd32(ui + 0x488);
    if (!grow(c, ui + 0x480, 16, 4)) { LOG("[3p] %u gauges already\n", have); return; }
    uint64_t in = ask(c, rd(rd(ui) + 0x140), ui, 0);
    for (uint32_t k = have; k < 4; k++) {
        uint64_t at = rd(ui + 0x480) + 16ull * k;
        ((uint64_t *)(uintptr_t)at)[0] = ((uint64_t *)(uintptr_t)at)[1] = 0xffffffffull;  // (none)
        Cpu keep = *c;
        c->x[0] = ui + 0x4a0, c->x[1] = in, c->x[2] = rd(ui + 0x380);
        guest_call(c, 0x700051e134ull);
        uint64_t gauge = c->x[0];
        c->x[0] = ui + 0x4a0, c->x[1] = in, c->x[2] = rd(ui + 0x390);
        guest_call(c, 0x700051e234ull);
        uint64_t balloon = c->x[0];
        *c = keep;
        LOG("[3p] player %u: %s, %s\n", k + 1, class_of(gauge), class_of(balloon));
        if (obj_ok(gauge)) {
            ask(c, 0x7000dd7608ull, at, gauge), ask(c, rd(rd(gauge) + 0x468), gauge, 0x14);
            uint64_t icon = ask(c, 0x7000dd78c0ull, gauge + 0x3d0, 0);
            if (obj_ok(icon)) ask(c, 0x700052938cull, icon, k + 1);
        }
        if (obj_ok(balloon)) ask(c, 0x7000dd7608ull, at + 8, balloon), ask(c, 0x700050fcd4ull, balloon, 0);
        // (then on the screen, the gauge over the balloon, and what may hide each: 0x700050f730)
        static const uint8_t why[] = { 9, 0xb, 1, 6, 3 };
        for (int g = 0; g < 2; g++) {
            uint64_t o = g ? gauge : balloon;
            if (!obj_ok(o)) continue;
            ask(c, 0x70019c3494ull, o, (uint64_t)g);
            ask(c, 0x70006e99b4ull, o, 0);  // (hidden until its player's own code shows it)
            for (int i = 0; i < (g ? 5 : 3); i++) {
                Cpu mid = *c;
                c->x[0] = o, c->x[1] = why[i], c->x[2] = 1;
                guest_call(c, 0x70006aa89cull);
                *c = mid;
            }
        }
    }
}
// The vibration manager's list, a player each, of two (8 bytes at +0x70: on or off, the strength): with 3 and 4 in it, and
// their controllers' vibration switched on in the engine, as the game does for 1 and 2 (it only passes on a change). How
// strong is Accessibility's business (hle/input.c)
static void vibration_on(Cpu *c, uint64_t w, int players) {
    Cpu keep = *c;
    c->x[0] = w, guest_call(c, 0x70006f66a0ull);
    uint64_t m = c->x[0];
    if (obj_ok(m) && grow(c, m + 0x70, 8, 4))
        for (int id = 3; id <= players; id++) {
            uint64_t line = rd(m + 0x70) + 8ull * (uint64_t)(id - 1);
            float one = 1, none = -1;
            *(uint8_t *)(uintptr_t)line = 0, memcpy((void *)(uintptr_t)(line + 4), &none, 4);
            c->x[0] = m, c->x[1] = (uint64_t)id, c->x[2] = 1, guest_call(c, 0x70006f6cd8ull);
            c->x[0] = m, c->x[1] = (uint64_t)id, c->v[0] = 0, memcpy(&c->v[0], &one, 4), guest_call(c, 0x70006f6ddcull);
            LOG("[3p] player %d's vibration: %d\n", id, rd32(line) & 0xff);
        }
    *c = keep;
}
static bool joining;  // (in the pause menu, in the middle of a level)
static void add_players(Cpu *c, int want) {
    uint64_t mode = object_of("CourseGameMode"), w = world(), game = 0;
    { Cpu keep = *c; if (w) c->x[0] = w, guest_call(c, 0x70006167acull), game = c->x[0]; *c = keep; }  // (its UOmGameInstance)
    LOG("[3p] game %llx %s, mode %llx %s\n", (unsigned long long)game, class_of(game), (unsigned long long)mode, class_of(mode));
    if (!game || !mode || !w || (int)rd32(game + 0x40) >= want) return;
    uint64_t ctx = rd(game + 0x30), view = ctx ? rd(ctx + 0x238) : 0;
    {
        Cpu keep = *c;
        c->x[0] = w, guest_call(c, 0x7000616868ull);
        uint64_t data = c->x[0], yoshis;
        guest_call(c, 0x7000018650ull), yoshis = c->x[0];
        c->x[0] = data, guest_call(c, 0x7000019b94ull);
        test_choices(c, yoshis, c->x[0]);
        *c = keep;
    }
    test_records(c);
    test_lives(c, w);
    if (!getenv("RECOMP_YOSHI_NO_GAUGES")) test_gauges(c, w);
    {   // (the engine reads two controllers: its console variable, as the game's own start sets it)
        static uint32_t text[32];
        static struct { uint64_t data; uint32_t num, max; } arg;
        const char *cmd = "npad.MaxControllers 4";
        for (arg.num = 0; cmd[arg.num]; arg.num++) text[arg.num] = (uint32_t)cmd[arg.num];
        text[arg.num++] = 0, arg.max = arg.num, arg.data = (uint64_t)(uintptr_t)text;
        Cpu keep = *c;
        c->x[0] = w, c->x[1] = (uint64_t)(uintptr_t)&arg, c->x[2] = 0;
        guest_call(c, 0x700209d890ull);
        *c = keep;
    }
    LOG("[3p] %u local players, the viewport's limit %d\n", rd32(game + 0x40), view ? (int)rd32(view + 0x70) : -1);
    if (view && (int)rd32(view + 0x70) < 4) *(uint32_t *)(uintptr_t)(view + 0x70) = 4;
    Cpu keep = *c;
    for (int k = (int)rd32(game + 0x40); k < want; k++) {
        uint64_t map = mode + 0x420;  // (an array of 3 bytes: host, its player's number, EPlayerID)
        int have = (int)rd32(map + 8), at = 0;
        while (at < have && (*(uint8_t *)(uintptr_t)(rd(map) + 3ull * (uint64_t)at) || *(uint8_t *)(uintptr_t)(rd(map) + 3ull * (uint64_t)at + 1) != k)) at++;
        if (at == have) {  // (a level begun with more than two has its line already, with EPlayerID 0)
            *(uint32_t *)(uintptr_t)(map + 8) = (uint32_t)at + 1;
            if (at >= (int)rd32(map + 0xc)) c->x[0] = map, c->x[1] = (uint64_t)at, guest_call(c, 0x700066188cull);
        }
        uint8_t *line = (uint8_t *)(uintptr_t)(rd(map) + 3ull * (uint64_t)at);
        line[0] = 0, line[1] = (uint8_t)k, line[2] = (uint8_t)(k + 1);
        static uint64_t err[2], url[2];
        memset(err, 0, sizeof err), memset(url, 0, sizeof url);
        c->x[0] = game, c->x[1] = (uint64_t)k, c->x[2] = (uint64_t)(uintptr_t)err, c->x[3] = 0;
        guest_call(c, 0x7001fe278cull);
        uint64_t p = c->x[0];
        LOG("[3p] CreateLocalPlayer %d: %llx %s\n", k, (unsigned long long)p, p ? class_of(p) : "");
        if (!p) break;
        *(uint8_t *)(uintptr_t)(p + 0x1c8) = (uint8_t)(k + 1);
        c->x[0] = p, c->x[1] = (uint64_t)(uintptr_t)url, c->x[2] = (uint64_t)(uintptr_t)err, c->x[3] = w;
        guest_call(c, rd(rd(p) + 0x270));  // SpawnPlayActor
        uint64_t pc = rd(p + 0x30);
        uint64_t y1, y = player(c, w, k + 1);  // (they all start at player 1's place, one inside another: apart)
        if (y && obj_ok(rd(y + 0x160))) {
            float at[3];
            memcpy(at, (void *)(uintptr_t)(rd(y + 0x160) + 0x15c), sizeof at);
            if (joining && (y1 = player(c, w, 1)) && obj_ok(rd(y1 + 0x160))) memcpy(at, (void *)(uintptr_t)(rd(y1 + 0x160) + 0x190), sizeof at);
            else at[0] += 200.0f * (float)(k - 1);
            at[2] += 50;
            Cpu mid = *c;
            for (int v = 0; v < 3; v++) c->v[v] = 0, memcpy(&c->v[v], &at[v], 4);
            c->x[0] = y, c->x[1] = c->x[2] = 0, c->x[3] = 1;
            guest_call(c, 0x7001cc6f90ull);
            *c = mid;
        }
        LOG("[3p] SpawnPlayActor: %d, controller %s, pawn %s\n", (int)c->x[0] & 1, class_of(pc), obj_ok(pc) ? class_of(rd(pc + 0x388)) : "");
    }
    vibration_on(c, w, (int)rd32(game + 0x40));
    if (getenv("RECOMP_YOSHI_SWAP") && rd32(game + 0x40) >= 3) {  // (controllers 2 and 3 change places)
        uint64_t list = rd(game + 0x38);
        *(uint32_t *)(uintptr_t)(rd(list + 8) + 0x108) = 2, *(uint32_t *)(uintptr_t)(rd(list + 16) + 0x108) = 1;
    }
    *c = keep;
}
// The game's vibration: which controller is this player's (the game: 1 and 2 from its list, any other none, so players 3 and 4
// never felt a thing), and a vibration for all players (player 0), which the game gives to 1 and 2
void yoshi_vibration_controller(Cpu *c, GuestFn orig) {
    uint32_t id = (uint32_t)c->x[1] & 0xff;
    if ((id == 3 || id == 4) && input_extra_in_level((int)id - 1)) { c->x[0] = id - 1; return; }
    orig(c);
}
void yoshi_vibration_players(Cpu *c, GuestFn orig) {  // (the manager, EPlayerID, what to do for each)
    const uint64_t manager = c->x[0], each = c->x[2];
    const bool all = !((uint32_t)c->x[1] & 0xff);
    static int log = -1;
    if (log < 0) log = getenv("RECOMP_LOG_RUMBLE") != NULL;
    if (log) LOG("[3p] vibration for player %u (0: all), what %llx (from %llx)\n", (unsigned)c->x[1] & 0xff, (unsigned long long)rd(each), (unsigned long long)c->x[30]);
    orig(c);
    for (int id = 3; all && id <= 4; id++)
        if (input_extra_in_level(id - 1)) c->x[0] = manager, c->x[1] = (uint64_t)id, c->x[2] = each, orig(c);
}
// What the game keeps of each player in lists made for two (TArray::SetNum(2)), and goes through for as many as play: as long as
// four from the start, with the first's fresh values. tools/gen.py wraps the functions that make them
// (always: they can join in the pause menu of a level begun with fewer; the game itself has room for player 2 while one plays)
static bool players_test(void) { return true; }
// The game's watch over the players' controllers (0x700061e9d4, tools/gen.py: every frame, playing or paused; s0: the time since the
// last): it asks for one that has been gone for 5 seconds, where it may (+0x2c), but only knows players 1 and 2. The same for 3
// and 4: the players' screen. Cancelled: not asked again until another one is lost
#define WATCH_MAY 0x2c
#define WATCH_STATE 0x48  // (0: nothing asked)
void yoshi_controllers_watch(Cpu *c, GuestFn orig) {
    uint64_t watch = c->x[0];
    float dt;
    memcpy(&dt, &c->v[0], 4);
    orig(c);
    static float gone;
    static int refused;
    int missing = input_extra_missing();
    refused &= missing;
    // (player 2's gone too: the game's own turn, and everybody joins again there)
    if (!(missing & ~refused) || !input_p2_id()) { gone = 0; return; }
    if (dt > 0 && dt < 1) gone += dt;
    if (gone < 5 || !*(uint8_t *)(uintptr_t)(watch + WATCH_MAY) || rd32(watch + WATCH_STATE)) return;
    gone = 0;
    LOG("[players] player %d's controller is gone: asked for\n", missing & ~refused & 1 ? 3 : 4);
    if (!input_players_screen()) refused = missing;
}
// "2 players" where the game asks how many (0x7000585288, tools/gen.py: that window's texts): the button that opens the
// players' screen, for 2 to 4
static void players_texts(Cpu *c);
void yoshi_players_text(Cpu *c, GuestFn orig) {
    players_texts(c);
    orig(c);
}
// The camera's target: where it looks at for each (+0x240; the EPlayerID first; 0x70000fda5c)
void yoshi_camera_target(Cpu *c, GuestFn orig) {
    uint64_t list = c->x[0] + 0x240;
    orig(c);
    if (!players_test() || !grow(c, list, 0x58, 4)) return;
    for (uint32_t k = 2; k < 4; k++) *(uint8_t *)(uintptr_t)(rd(list) + 0x58 * k) = (uint8_t)(k + 1);
}
// The nearest and farthest of them (+0x128; 0x70000fe660)
void yoshi_camera_range(Cpu *c, GuestFn orig) {
    uint64_t list = c->x[0] + 0x128;
    orig(c);
    if (players_test()) grow(c, list, 0x40, 4);
}
// A component's (+0x100; 0x70001e6088: its BeginPlay)
void yoshi_begin_1e6088(Cpu *c, GuestFn orig) {
    uint64_t list = c->x[0] + 0x100;
    orig(c);
    if (players_test()) grow(c, list, 0x30, 4);
}
// What the last boss's level has for players 1 and 2 by their EPlayerID (w1): where each comes back (0x70002722d4) and on which path
// (0x7000272398). Without a look at whether there is one: player 3 has the first's, player 4 the second's
void yoshi_own_or_first(Cpu *c, GuestFn orig) {
    uint32_t id = (uint32_t)c->x[1] & 255;
    if (players_test() && id > 2 && id <= 4) c->x[1] = id - 2;
    orig(c);
}
// The solar car: three lists of marks (0x7000431f0c)
void yoshi_solar_car(Cpu *c, GuestFn orig) {
    uint64_t car = c->x[0];
    orig(c);
    if (players_test())
        for (uint64_t list = car + 0x750; list <= car + 0x770; list += 0x10) grow(c, list, 1, 4);
}
// A scene (ADemoPlayerBase, a level sequence) has two Yoshis of its own, actors of its sublevel that the sequence moves; the
// players' stay hidden. For each it makes a model controller (+0x5c8, how many at +0x5d0: the colour, the shoes), emptied as
// the scene ends. Players 3 and 4 get a copy of the second's and the first's: an actor with the same mesh that takes its pose
// and its place, set off along the row by as much as there is between the scene's own two
typedef struct { uint64_t demo, from[2], copy[2], aside; float way[2], u[2], gap, eye[3], was[2]; int by[2], as[2]; bool begun, placed, left; } SceneCopies;
static SceneCopies scenes[4];
#define SCENE_NEAR 500.0f  // (a close shot is made for those of the scene: the copies would stand in its way)
// (after 0x7000625d70, which finds the scene's Yoshis: tools/gen.py wraps it)
static void scene_note(uint64_t demo) {
    SceneCopies *s = NULL;
    for (int i = 0; i < 4; i++) if (scenes[i].demo == demo) s = &scenes[i];
    for (int i = 0; i < 4 && !s; i++) if (!scenes[i].demo) s = &scenes[i];
    if (!s) return;
    if (s->demo) s->begun = false;  // (begun again: its old copies go first, scene_frame)
    else memset(s, 0, sizeof *s), s->demo = demo;
}
void yoshi_scene_begins(Cpu *c, GuestFn orig) {
    uint64_t demo = c->x[0];
    orig(c);
    if (players_want > 2) scene_note(demo);
}
static void scenes_find(void) {  // (those that go on already as players 3 and 4 come)
    for (uint32_t i = 0; i < rd32(YP_OBJECTS + 0xc); i++) {
        uint64_t o = rd(rd(YP_OBJECTS) + 24ull * i);
        if (obj_ok(o) && !strcmp(class_of(o), "DemoPlayer_C") && !strcmp(name_of(outer(o)), "PersistentLevel") && rd32(o + 0x5d0)) scene_note(o);
    }
}
static void scene_ends(Cpu *c, SceneCopies *s) {
    for (int k = 0; k < 2; k++)
        if (s->copy[k] && alive(s->copy[k]) && !strcmp(class_of(s->copy[k]), "SkeletalMeshActor")) ask(c, rd(rd(s->copy[k]) + 0x2c8), s->copy[k], 0);
    memset(s, 0, sizeof *s);
}
// The wings of the relaxed mode (the save's +0x61): as the scene's own have them (0x7000627b88), beating with its animation
// (+0x490), each at its own moment; elsewhere (list 0) with the beat of those of the one copied
static void copy_wings(Cpu *c, uint64_t demo, uint64_t from, uint64_t list, uint64_t save, uint64_t ctrl, int id) {
    if (!(*(uint8_t *)(uintptr_t)(save + 0x61) & 1)) return;
    ask(c, 0x700052ecd0ull, ctrl, 1);
    uint64_t wings = rd(ctrl + 0x48), beat = list ? rd(demo + 0x490) : 0;
    if (!obj_ok(wings)) return;
    if (obj_ok(beat)) {
        Cpu keep = *c;
        c->x[0] = wings, c->x[1] = beat, c->x[2] = 1, guest_call(c, 0x7001ef8344ull);  // PlayAnimation
        c->x[0] = beat, guest_call(c, rd(rd(beat) + 0x280));  // (its length)
        float at;
        memcpy(&at, &c->v[0], 4), at *= id == 3 ? 0.35f : 0.7f;
        *c = keep;
        c->x[0] = wings, c->x[1] = 1, c->v[0] = 0, memcpy(&c->v[0], &at, 4), guest_call(c, 0x7001ef8688ull);  // SetPosition
        *c = keep;
        return;
    }
    for (uint32_t i = 0; i < rd32(YP_OBJECTS + 0xc); i++) {
        uint64_t o = rd(rd(YP_OBJECTS) + 24ull * i);
        if (!obj_ok(o) || o == ctrl || strcmp(class_of(o), "CustomYoshiModelController") || ask(c, 0x7000dd78c0ull, o + 0x28, 0) != from) continue;
        if (obj_ok(rd(o + 0x48))) ask(c, 0x7001efc5b4ull, wings, rd(o + 0x48));  // SetMasterPoseComponent
        return;
    }
}
// (from: the mesh component copied; kind: the class of the copy's actor; list: where the colour's controller is kept, 0: nowhere)
static uint64_t scene_copy(Cpu *c, uint64_t demo, uint64_t from, uint64_t kind, uint64_t list, int id) {
    static _Alignas(16) float at[12];
    memcpy(at, (void *)(uintptr_t)(from + 0x180), sizeof at);
    Cpu keep = *c;
    c->x[0] = demo, c->x[1] = kind, c->x[2] = (uint64_t)(uintptr_t)at, c->x[3] = 1, c->x[4] = 0;
    guest_call(c, 0x7001fec30cull);  // BeginDeferredActorSpawnFromClass (always spawned)
    uint64_t copy = c->x[0];
    if (obj_ok(copy)) c->x[0] = copy, c->x[1] = (uint64_t)(uintptr_t)at, guest_call(c, 0x7001fe9034ull);  // FinishSpawningActor
    uint64_t mesh = obj_ok(copy) ? rd(copy + 0x160) : 0;
    *c = keep;
    if (!obj_ok(mesh)) return 0;
    *(uint8_t *)(uintptr_t)(mesh + 0x2a9) |= *(uint8_t *)(uintptr_t)(from + 0x2a9) & 0x20;  // (only what captures a scene sees it)
    c->x[0] = mesh, c->x[1] = rd(from + 0x6b8), c->x[2] = 1;
    guest_call(c, rd(rd(mesh) + 0x860));  // SetSkeletalMesh
    *c = keep;
    ask(c, 0x7001efc5b4ull, mesh, from);  // SetMasterPoseComponent
    // its colour: the scene's own way (0x7000627b88), with the player's choice in the save {Yoshi, accessory}
    uint64_t save;
    c->x[0] = demo, guest_call(c, 0x7000616868ull), guest_call(c, 0x7000019b94ull), save = c->x[0];
    *c = keep;
    if (rd32(save + 0x30) < (uint32_t)id) return copy;
    static uint64_t choice[2], weak[2];
    memcpy(choice, (void *)(uintptr_t)(rd(save + 0x28) + 24ull * (uint64_t)(id - 1)), sizeof choice);
    guest_call(c, 0x70007f2358ull);  // (the controllers' class)
    c->x[0] = c->x[0], c->x[1] = demo;
    for (int r = 2; r < 8; r++) c->x[r] = 0;
    uint64_t sp = c->sp;
    c->sp -= 16, *(uint64_t *)(uintptr_t)c->sp = 0;
    guest_call(c, 0x7000dcae8cull);  // (NewObject)
    uint64_t ctrl = c->x[0];
    c->sp = sp, *c = keep;
    if (!obj_ok(ctrl)) return copy;
    if (list) {
        uint32_t n = rd32(list + 8);
        *(uint32_t *)(uintptr_t)(list + 8) = n + 1;
        if (n >= rd32(list + 12)) c->x[0] = list, c->x[1] = n, guest_call(c, 0x7000525af0ull), *c = keep;
        *(uint64_t *)(uintptr_t)(rd(list) + 8ull * n) = ctrl;
    }
    weak[0] = weak[1] = 0xffffffffull;
    ask(c, 0x7000dd7608ull, (uint64_t)(uintptr_t)weak, mesh);
    ask(c, 0x700052e650ull, ctrl, (uint64_t)(uintptr_t)weak);
    ask(c, 0x700052eba0ull, ctrl, (uint64_t)(uintptr_t)choice);
    choice[1] = 0;
    ask(c, 0x700052ed44ull, ctrl, (uint64_t)(uintptr_t)&choice[1]);
    copy_wings(c, demo, from, list, save, ctrl, id);
    return copy;
}
static void scene_other(Cpu *c, uint64_t demo, uint64_t ctrl) {  // (the first Yoshi that none of the save's choices has)
    static uint64_t choice[2];
    uint64_t yoshis, save;
    Cpu keep = *c;
    c->x[0] = demo, guest_call(c, 0x7000616868ull);
    uint64_t data = c->x[0];
    guest_call(c, 0x7000018650ull), yoshis = c->x[0];
    c->x[0] = data, guest_call(c, 0x7000019b94ull), save = c->x[0];
    *c = keep;
    for (uint32_t i = 0; i < rd32(yoshis + 0x30); i++) {
        choice[0] = rd(rd(rd(yoshis + 0x28) + 8ull * i) + 0x28), choice[1] = 0;
        bool used = false;
        for (uint32_t k = 0; k < rd32(save + 0x30); k++) used |= rd(rd(save + 0x28) + 24ull * k) == choice[0];
        if (used) continue;
        ask(c, 0x700052eba0ull, ctrl, (uint64_t)(uintptr_t)choice);
        return;
    }
}
static uint64_t player_choice(Cpu *c, int id, uint64_t *yoshis);
static bool scene_seen(Cpu *c, uint64_t mesh) { return !(*(uint8_t *)(uintptr_t)(outer(mesh) + 0x84) & 1) && ask(c, rd(rd(mesh) + 0x438), mesh, 0) & 1; }
static void scene_frame(Cpu *c) {
    for (int i = 0; i < 4; i++) {
        SceneCopies *s = &scenes[i];
        if (!s->demo) continue;
        if (!alive(s->demo) || !rd32(s->demo + 0x5d0)) { scene_ends(c, s); continue; }
        if (!s->begun) {
            uint64_t demo = s->demo;
            scene_ends(c, s);
            s->demo = demo, s->begun = true;
            uint32_t n = rd32(demo + 0x5d0);
            LOG("[3p] a scene with %u Yoshis\n", n);
        }
        const char *what = obj_ok(rd(s->demo + 0x388)) ? name_of(rd(s->demo + 0x388)) : "";
        if (!s->copy[0] && !s->left && (strstr(what, "_ST_") || strstr(what, "_ED_"))) s->left = true, LOG("[3p] %s: the story's, for two\n", what);  // (owner 2026-12-27)
        if (!s->copy[0]) {  // (as two of its Yoshis show; a third is one of the village, who comes for the gem: in a colour nobody plays)
            uint32_t n = rd32(s->demo + 0x5d0);
            uint64_t pair[2] = { 0 };
            int many = 0;
            for (uint32_t k = 0; k < n && n <= 4 && !s->left; k++) {
                uint64_t from = ask(c, 0x7000dd78c0ull, rd(rd(s->demo + 0x5c8) + 8ull * k) + 0x28, 0);
                if (!obj_ok(from) || !obj_ok(rd(from + 0x6b8)) || strcmp(class_of(outer(from)), "SkeletalMeshActor") || !scene_seen(c, from)) continue;
                if (many < 2) pair[many] = from;
                else if (many == 2) s->aside = rd(rd(s->demo + 0x5c8) + 8ull * k);  // (its controller)
                many++;
            }
            if (many != 2 && many != 3) { s->aside = 0; continue; }
            for (int k = 0; k < 2; k++) s->from[k] = pair[1 - k];
            for (int k = 0; k < (players_want > 3 ? 2 : 1); k++) {
                s->copy[k] = scene_copy(c, s->demo, pair[1 - k], rd(outer(pair[1 - k]) + 0x10), s->demo + 0x5c8, k + 3);
                LOG("[3p] player %d's in it: %s\n", k + 3, class_of(s->copy[k]));
            }
            if (!s->copy[0] || (players_want > 3 && !s->copy[1])) s->left = true;
            if (s->aside && !s->left) scene_other(c, s->demo, s->aside);
        }
        if (!s->copy[0]) continue;
        if (!alive(s->copy[0]) || (s->copy[1] && !alive(s->copy[1])) || !alive(s->from[0]) || !alive(s->from[1])) { s->copy[0] = s->copy[1] = 0, s->left = true; continue; }
        bool seen[2] = { scene_seen(c, s->from[0]), scene_seen(c, s->from[1]) };
        const float *a = (float *)(uintptr_t)(s->from[1] + 0x190), *b = (float *)(uintptr_t)(s->from[0] + 0x190);  // (the first's, the second's)
        Cpu keep = *c;
        c->x[0] = s->demo, c->x[1] = 0, guest_call(c, 0x7001feb240ull);  // GetPlayerCameraManager
        uint64_t cam = obj_ok(c->x[0]) ? c->x[0] : 0;
        float eye[3] = { 0 };
        if (cam) { guest_call(c, 0x70022a1aa0ull); for (int v = 0; v < 3; v++) memcpy(&eye[v], &c->v[v], 4); }
        *c = keep;
        if (getenv("RECOMP_YOSHI_FAR")) {  // (tests: where the scene's two are, picture by picture)
            static int nf;
            if (nf++ % 6 == 0) LOG("[gap] %d kind %d %s: a %.0f %.0f b %.0f %.0f eye %.0f %.0f %.0f seen %d %d\n", nf, rd32(s->demo + 0x390), obj_ok(rd(s->demo + 0x388)) ? name_of(rd(s->demo + 0x388)) : "-",
                a[0], a[1], b[0], b[1], eye[0], eye[1], eye[2], seen[0], seen[1]);
        }
        if (!s->placed && seen[0] && seen[1]) {
            float dx = b[0] - a[0], dy = b[1] - a[1], d = sqrtf(dx * dx + dy * dy);
            if (d > 1 && cam) {
                float ux = dx / d, uy = dy / d;
                // One row: 3 beside the first and 4 beside the second; both behind the last one where they go along it (the gem
                // comes down before the first)
                const float *q = (float *)(uintptr_t)(s->from[1] + 0x180);
                float along = ux * 2 * (q[0] * q[1] - q[3] * q[2]) + uy * (1 - 2 * (q[0] * q[0] + q[2] * q[2]));  // (a figure looks to its Y)
                for (int k = 0; k < 2; k++) {
                    s->by[k] = along > 0.6f ? 0 : along < -0.6f ? 1 : k;  // (beside the first or the second)
                    s->way[k] = (s->by[k] ? 1 : -1) * (fabsf(along) <= 0.6f ? 1 : (float)(k + 1));
                }
                // (in a row that goes along they do as the second does; side by side, 4 as the first: owner 2026-12-27)
                s->as[0] = 0, s->as[1] = fabsf(along) > 0.6f ? 0 : 1;
                if (s->copy[1] && !s->as[1]) ask(c, 0x7001efc5b4ull, rd(s->copy[1] + 0x160), s->from[0]);  // SetMasterPoseComponent
                s->u[0] = ux, s->u[1] = uy, s->gap = fmaxf(180, fminf(d, 450)), memcpy(s->was, b, 8), memcpy(s->eye, eye, 12);
                s->placed = true;
                LOG("[3p] the scene's Yoshis: %.0f %.0f %.0f, %.0f %.0f %.0f; seen from %.0f %.0f %.0f; %.2f along the row\n", a[0], a[1], a[2], b[0], b[1], b[2], eye[0], eye[1], eye[2], along);
            }
        }
        if (s->placed) {
            // The same space between all (owner 2026-12-27): what there is between the scene's two, who don't walk at once. It is
            // taken as the shot changes; within one, only as the second walks and by less than its steps, or the others would slide
            float dx = b[0] - a[0], dy = b[1] - a[1], d = sqrtf(dx * dx + dy * dy), step = hypotf(b[0] - s->was[0], b[1] - s->was[1]);
            bool cut = fabsf(eye[0] - s->eye[0]) + fabsf(eye[1] - s->eye[1]) + fabsf(eye[2] - s->eye[2]) > 60;
            memcpy(s->was, b, 8), memcpy(s->eye, eye, 12);
            if (d > 100) {
                float want = fmaxf(180, fminf(d, 450)), most = step * 0.4f;
                if (cut) s->gap = want, s->u[0] = dx / d, s->u[1] = dy / d;
                else s->gap += fmaxf(-most, fminf(want - s->gap, most));
            }
        }
        for (int k = 0; k < 2 && s->copy[k]; k++) {
            uint64_t mesh = rd(s->copy[k] + 0x160);
            static _Alignas(16) float at[12];
            memcpy(at, (void *)(uintptr_t)(s->from[s->placed ? s->as[k] : k] + 0x180), sizeof at);
            for (int v = 0; v < 3; v++) at[4 + v] = (s->by[k] ? b : a)[v] + (v < 2 ? s->u[v] * s->gap * s->way[k] : 0);
            float ex = at[4] - eye[0], ey = at[5] - eye[1], ez = at[6] - eye[2], far = sqrtf(ex * ex + ey * ey + ez * ez);
            static int nlog;
            if (getenv("RECOMP_YOSHI_FAR") && nlog++ % 60 == 0) LOG("[far] %.0f\n", far);
            c->x[0] = mesh, c->x[1] = (uint64_t)(uintptr_t)at, c->x[2] = c->x[3] = 0, c->x[4] = 1;
            guest_call(c, 0x7001ef03d8ull);  // SetWorldTransform
            *c = keep;
            ask(c, rd(rd(s->copy[k]) + 0x2c0), s->copy[k], !(s->placed && seen[s->as[k]] && far > SCENE_NEAR));  // SetActorHiddenInGame
        }
    }
}
// RECOMP_YOSHI_COSTUME=<name>[,<name>...]|? (tests): all four wear that costume (one each, if so many); ?: the game's costumes
static void test_costume(Cpu *c) {
    static const char *spec;
    static int n;
    if (!n++) spec = getenv("RECOMP_YOSHI_COSTUME");
    if (!spec || n % 30 || !world()) return;
    uint64_t data = ask(c, 0x7000616868ull, world(), 0), save = obj_ok(data) ? ask(c, 0x7000019b94ull, data, 0) : 0;
    if (*spec == '?') {
        static bool told;
        for (uint32_t i = 0; !told && n > 1140 && i < rd32(YP_OBJECTS + 0xc); i++) {
            uint64_t t = rd(rd(YP_OBJECTS) + 24ull * i);  // (a UDataTable: its rows +0x30, {FName, row, hash} each)
            if (!obj_ok(t) || !strstr(class_of(t), "DataTable") || !strstr(name_of(t), "ccessor") || !obj_ok(rd(t + 0x30))) continue;
            LOG("[costume] %s %s: %u rows\n", class_of(t), name_of(t), rd32(t + 0x38));
            for (uint32_t k = 0; k < rd32(t + 0x38) && k < 400; k++) LOG("[costume] %s_%d\n", text_of(rd32(rd(t + 0x30) + 24ull * k)), (int)rd32(rd(t + 0x30) + 24ull * k + 4) - 1);
        }
        if (n > 1140) {
            told = true;
        }
        return;
    }
    if (!obj_ok(save) || rd32(save + 0x30) < 1) return;
    char list[256], *at = list, *one[4] = { 0 };
    int many = 0;
    snprintf(list, sizeof list, "%s", spec);
    while (many < 4 && (one[many] = strsep(&at, ","))) many++;
    for (uint32_t k = 0; k < rd32(save + 0x30) && k < 4; k++) {
        static uint64_t name[4];
        if (!name[k]) {
            Cpu keep = *c;
            c->x[0] = (uint64_t)(uintptr_t)&name[k], c->x[1] = (uint64_t)(uintptr_t)one[k % (uint32_t)many], c->x[2] = 1;
            guest_call(c, 0x7000c2e248ull);  // (FName)
            *c = keep;
        }
        uint64_t *choice = (uint64_t *)(uintptr_t)(rd(save + 0x28) + 24ull * k);
        if (choice[1] != name[k]) LOG("[costume] player %u: %s_%d %llx -> %s\n", k + 1, text_of((uint32_t)choice[1]), (int)(choice[1] >> 32) - 1, (unsigned long long)choice[2], one[k % (uint32_t)many]), choice[1] = name[k];
    }
}
// A scene's camera, made for two: with players 3 and 4 in the scene and both of its own in the picture, it turns to the four
// and opens, as little as it takes, so that none is cut (hle/yoshi.c yoshi_camera_view; v: place, pitch / yaw / roll)
void yoshi_scene_fit(float *v, float *fov) {
    static float eye[3];
    static bool on;  // (the last picture was so)
    bool same = on && fabsf(v[0] - eye[0]) + fabsf(v[1] - eye[1]) + fabsf(v[2] - eye[2]) < 60;  // (the same shot goes on)
    on = false, memcpy(eye, v, sizeof eye);
    if (players_want < 3 || *fov < 5 || *fov > 120) return;
    const float rad = 3.14159265f / 180;
    float cy = cosf(v[4] * rad), sy = sinf(v[4] * rad), cp = cosf(v[3] * rad), sp = sinf(v[3] * rad), T = tanf(*fov * rad / 2);
    for (int i = 0; i < (int)(sizeof scenes / sizeof *scenes); i++) {
        SceneCopies *s = &scenes[i];
        if (!s->demo || !s->placed || s->left || !s->copy[0] || !alive(s->copy[0]) || !alive(s->from[0]) || !alive(s->from[1])) continue;
        float lo = 0, hi = 0, middle = 0;  // (of the scene's own two)
        bool in = true;
        for (int k = 0; k < 4 && in; k++) {
            uint64_t mesh = k < 2 ? s->from[k] : s->copy[k - 2] && alive(s->copy[k - 2]) ? rd(s->copy[k - 2] + 0x160) : 0;
            if (!mesh) continue;
            if (*(uint8_t *)(uintptr_t)(outer(mesh) + 0x84) & 1) { in = false; break; }  // (hidden)
            const float *p = (float *)(uintptr_t)(mesh + 0x190);
            float dx = p[0] - v[0], dy = p[1] - v[1], dz = p[2] + 60 - v[2];
            float ahead = (dx * cy + dy * sy) * cp + dz * sp, side = dy * cy - dx * sy;
            if (ahead < 80) { in = false; break; }
            float t = side / ahead, half = 150 / ahead;  // (its width, with the tail and the wings)
            if (k < 2 && fabsf(t) > (same ? T * 2.5f : T)) in = false;
            if (k < 2) middle += t / 2;
            if (t - half < lo) lo = t - half;
            if (t + half > hi) hi = t + half;
        }
        // (a boss's arrival, BP_ST_Master, as the game shows it: the row goes on out of the picture. Its end with the gem,
        // BP_ED_Master, shows all; another scene, if the two are in the middle. Owner 2026-12-27)
        const char *what = obj_ok(rd(s->demo + 0x388)) ? name_of(rd(s->demo + 0x388)) : "";
        bool all = strstr(what, "_ED_") || (!strstr(what, "_ST_") && fabsf(middle) <= T * (same ? 0.5f : 0.35f));
        if (!in || !all || (lo >= -T && hi <= T)) continue;
        if (lo > -T * 0.85f) lo = -T * 0.85f;  // (what the picture had on the other side stays in, but for a little)
        if (hi < T * 0.85f) hi = T * 0.85f;
        float a0 = atanf(lo), a1 = atanf(hi), half = (a1 - a0) / 2, most = atanf(T * 1.6f);
        if (half < *fov * rad / 2) half = *fov * rad / 2;
        if (half > most) half = most;
        v[4] += (a0 + a1) / 2 / rad, *fov = 2 * half / rad, on = true;
        return;
    }
}
// ---------------------------------------------------------------- the screens that show each player (tests)
// The results, the pause menu and "game over" are drawn for two: what each shows of the second (a face, an arrow, the hearts) is
// copied for players 3 and 4, with all inside it, in the colours of their Yoshis and with their own hearts. What the game moves,
// hides or fades of the original its copies do too
#define W_SLOT 0x28
#define W_TRANSFORM 0x90   // (place, scale, shear, angle, pivot: 0x24 bytes)
#define W_VISIBILITY 0xb7
#define P_SLOTS 0xf8       // a panel's slots
#define S_PARENT 0x28      // a slot's panel,
#define S_CONTENT 0x30     // what is in it
#define IMAGE_PICTURE 0x140
#define IMAGE_COLOUR 0x170
typedef struct { uint64_t from, copy; int id, shown, last, still; } WidgetCopy;
static WidgetCopy copies[256];
static int copies_n;
static uint32_t name_id(Cpu *c, const char *text) {  // (an FName's number)
    static uint64_t out;
    Cpu keep = *c;
    c->x[0] = (uint64_t)(uintptr_t)&out, c->x[1] = (uint64_t)(uintptr_t)text, c->x[2] = 1;
    guest_call(c, 0x7000c2e248ull);
    *c = keep;
    return (uint32_t)out;
}
static uint64_t new_like(Cpu *c, uint64_t from) {  // (NewObject with `from` as its template)
    Cpu keep = *c;
    c->x[0] = rd(from + 0x10), c->x[1] = outer(from), c->x[2] = c->x[3] = c->x[4] = 0, c->x[5] = from, c->x[6] = c->x[7] = 0;
    c->sp -= 16, *(uint64_t *)(uintptr_t)c->sp = 0;
    guest_call(c, 0x7000dcae8cull);
    uint64_t o = c->x[0];
    *c = keep;
    return obj_ok(o) ? o : 0;
}
static uint64_t player_choice(Cpu *c, int id, uint64_t *yoshis) {  // (-> its Yoshi's FName in the save)
    uint64_t w = world(), save, y;
    if (!w) return 0;
    Cpu keep = *c;
    c->x[0] = w, guest_call(c, 0x7000616868ull);
    uint64_t data = c->x[0];
    guest_call(c, 0x7000018650ull), y = c->x[0];
    c->x[0] = data, guest_call(c, 0x7000019b94ull), save = c->x[0];
    *c = keep;
    if (yoshis) *yoshis = y;
    return rd32(save + 0x30) >= (uint32_t)id ? rd(save + 0x28) + 24ull * (uint64_t)(id - 1) : 0;
}
static bool painted(uint64_t image) {  // (the game has given it a player's colours)
    return obj_ok(rd(image + IMAGE_PICTURE)) && !strcmp(class_of(rd(image + IMAGE_PICTURE)), "MaterialInstanceDynamic");
}
static void widget_paint(Cpu *c, uint64_t image, int id) {
    uint64_t yoshis = 0, choice = player_choice(c, id, &yoshis);
    if (!choice) return;
    *(uint64_t *)(uintptr_t)(image + IMAGE_PICTURE) = rd(rd(image + IMAGE_PICTURE) + 0x78);  // (its own material, not the original's)
    uint64_t m = ask(c, 0x70006e33f8ull, image, 0);
    if (obj_ok(m)) ask(c, 0x70006ea4d4ull, m, ask(c, 0x700003ca28ull, yoshis, choice));
}
static uint32_t slot_bytes(uint64_t slot) {  // (how much of a slot, from +0x38, says where its widget goes)
    const char *k = class_of(slot);
    return !strcmp(k, "CanvasPanelSlot") ? 0x30 : !strcmp(k, "HorizontalBoxSlot") || !strcmp(k, "VerticalBoxSlot") ? 0x1a : 0x12;
}
static uint64_t widget_copy(Cpu *c, uint64_t from, int id) {
    static uint32_t icon_class;
    uint64_t o;
    if (!icon_class) icon_class = name_id(c, "PlayerIcon_C");
    if (copies_n == 256) return 0;
    const char *k = class_of(from);
    bool user = obj_ok(rd(from + 0x10)) && rd32(rd(from + 0x10) + 0x18) == icon_class;
    if (user) {  // (the arrow with the player's number: made as the game makes one, and told whose it is)
        Cpu keep = *c;
        c->x[0] = rd(from + 0x10), c->x[1] = 0, c->x[2] = world(), c->x[3] = 0;
        guest_call(c, 0x70019c8398ull);
        o = c->x[0];
        *c = keep;
        if (!obj_ok(o)) return 0;
        ask(c, 0x700052938cull, o, (uint64_t)id);
    } else {
        if (strlen(k) > 2 && !strcmp(k + strlen(k) - 2, "_C")) return 0;  // (another made of several: an accessory's hearts)
        if (!(o = new_like(c, from))) return 0;
        *(uint64_t *)(uintptr_t)(o + W_SLOT) = 0;
    }
    copies[copies_n++] = (WidgetCopy){ .from = from, .copy = o, .id = id, .shown = -1 };
    if (strstr(k, "Image") && painted(from)) widget_paint(c, o, id);
    if (user || strstr(k, "Image") || strstr(k, "Text") || !strcmp(k, "Spacer")) return o;
    if (!strstr(k, "Canvas") && !strstr(k, "Box") && strcmp(k, "Overlay")) return o;
    *(uint32_t *)(uintptr_t)(o + P_SLOTS + 8) = 0;
    for (uint32_t i = 0; i < rd32(from + P_SLOTS + 8); i++) {
        uint64_t s = rd(rd(from + P_SLOTS) + 8ull * i), in = obj_ok(s) ? rd(s + S_CONTENT) : 0, p = obj_ok(in) ? widget_copy(c, in, id) : 0;
        if (!p) continue;
        uint64_t t = ask(c, 0x7001970f48ull, o, p);  // AddChild
        if (obj_ok(t)) memcpy((void *)(uintptr_t)(t + 0x38), (void *)(uintptr_t)(s + 0x38), slot_bytes(s));
    }
    return o;
}
static uint64_t inside(uint64_t top, uint32_t name) {  // (the widget above `top`, or itself, with that name)
    for (int i = 0; i < 8 && obj_ok(top); i++) {
        if (rd32(top + 0x18) == name) return top;
        uint64_t s = rd(top + W_SLOT);
        top = obj_ok(s) ? rd(s + S_PARENT) : 0;
    }
    return 0;
}
static uint64_t panel_of(uint64_t w) { uint64_t s = rd(w + W_SLOT); return obj_ok(s) ? rd(s + S_PARENT) : 0; }
static bool copied(uint64_t w) {
    for (int i = 0; i < copies_n; i++) if (copies[i].from == w) return true;
    return false;
}
static void widget_scale(Cpu *c, uint64_t w, float k) {  // (about the middle of its left side)
    Cpu keep = *c;
    float v[2] = { 0, 0.5f };
    for (int i = 0; i < 2; i++) c->v[i] = 0, memcpy(&c->v[i], &v[i], 4);
    c->x[0] = w, guest_call(c, 0x70019a2da8ull);  // SetRenderTransformPivot
    for (int i = 0; i < 2; i++) c->v[i] = 0, memcpy(&c->v[i], &k, 4);
    c->x[0] = w, guest_call(c, 0x70019a2d7cull);  // SetRenderScale
    *c = keep;
}
// Two copies of what is in a row, at its end
static void row_copies(Cpu *c, uint64_t w) {
    uint64_t row = panel_of(w), s = rd(w + W_SLOT);
    LOG("[3p] a row of %s, each takes %s\n", class_of(s), *(uint8_t *)(uintptr_t)(s + 0x4c) ? "an equal part" : "its own size");
    for (int id = 3; id <= 4; id++) {  // (both: who is not there is hidden, and the row closes up)
        uint64_t o = widget_copy(c, w, id), t = o ? ask(c, 0x7001970f48ull, row, o) : 0;
        if (!obj_ok(t)) continue;
        Cpu keep = *c;
        for (int i = 0; i < 4; i++) c->v[i] = 0, memcpy(&c->v[i], (void *)(uintptr_t)(s + 0x38 + 4ull * i), 4);
        c->x[0] = t, guest_call(c, 0x70019817e0ull);  // SetPadding
        *c = keep;
        ask(c, 0x70019818c4ull, t, s + 0x48);  // SetSize
        ask(c, 0x7001981a78ull, t, *(uint8_t *)(uintptr_t)(s + 0x50)), ask(c, 0x7001981a8cull, t, *(uint8_t *)(uintptr_t)(s + 0x51));
    }
    uint64_t user = outer(outer(w));
    LOG("[3p] %s: %s for players 3 and 4 (%s of %s %s)\n", class_of(user), name_of(w), name_of(user), class_of(outer(user)), name_of(outer(user)));
}
// One for a player in a canvas, set off from the original's place
static void canvas_place(Cpu *c, uint64_t w, float dx, float size) {  // (in its canvas: moved so far; that size, 0: its own)
    static _Alignas(16) float at[12];
    uint64_t s = rd(w + W_SLOT);
    memcpy(at, (void *)(uintptr_t)(s + 0x38), 0x28);
    at[0] += dx;
    if (size) at[2] = at[3] = size;
    ask(c, 0x70019714b0ull, s, (uint64_t)(uintptr_t)at);
}
static void canvas_copy(Cpu *c, uint64_t w, int id, float dx, float dy) {
    uint64_t s = rd(w + W_SLOT), o = widget_copy(c, w, id), t = o ? ask(c, 0x7001970f48ull, panel_of(w), o) : 0;
    if (!obj_ok(t)) return;
    static _Alignas(16) float at[12];
    memcpy(at, (void *)(uintptr_t)(s + 0x38), 0x28);
    at[0] += dx, at[1] += dy;
    ask(c, 0x70019714b0ull, t, (uint64_t)(uintptr_t)at);  // SetLayout
    LOG("[3p] %s: %s for player %d\n", class_of(outer(outer(w))), name_of(w), id);
}
static void set_text(Cpu *c, uint64_t w, const char *text) {
    static uint32_t s[32];
    static struct { uint64_t data; uint32_t num, max; } arg;
    static uint64_t out[3];
    for (arg.num = 0; text[arg.num] && arg.num < 31; arg.num++) s[arg.num] = (uint32_t)text[arg.num];
    s[arg.num++] = 0, arg.max = arg.num, arg.data = (uint64_t)(uintptr_t)s;
    Cpu keep = *c;
    c->x[0] = (uint64_t)(uintptr_t)&arg, c->x[8] = (uint64_t)(uintptr_t)out;
    guest_call(c, YP_STRING_TEXT);
    c->x[0] = w, c->x[1] = (uint64_t)(uintptr_t)out;
    guest_call(c, YP_SET_TEXT);
    *c = keep;
}
static void text_ascii(Cpu *c, uint64_t w, char *s, uint32_t room) {  // (what a text piece says)
    Cpu keep = *c;
    c->x[0] = w + 0x128, guest_call(c, YP_TEXT_STRING);
    uint64_t str = c->x[0];
    *c = keep;
    memset(s, 0, room);
    if (str && rd(str)) for (uint32_t i = 0; i < rd32(str + 8) && i < room - 1; i++) s[i] = (char)rd32(rd(str) + 4ull * i);
}
static bool text_numbers(Cpu *c, uint64_t w, int *a, int *b) {  // ("10/20")
    char s[16];
    text_ascii(c, w, s, sizeof s);
    return sscanf(s, "%d/%d", a, b) == 2;
}
static int player_life(Cpu *c, int id) {
    uint64_t w = world(), state = w ? ask(c, 0x70000582a0ull, w, 0) : 0;
    return obj_ok(state) && rd32(state + 0x620) >= (uint32_t)id ? (int)rd32(rd(state + 0x618) + 8ull * (uint64_t)(id - 1)) : -1;
}
// The pause menu shows the Yoshis of two (its own object: the widget's +0x4e0; +0x188 what each does as their number changes, 0xe0
// bytes each: 0 nothing, 2 comes in, 3 goes, 4 stays and says goodbye; +0xfc how many). They are the game's alone: players 3 and 4
// are icons in a row under them (owner 2026-12-27; models of their own had to move the game's two). As one of these leaves, for the
// menu nobody does: its goodbye (a montage in its settings, +0x78) is played here, by what animates each of the two (+0x50)
#define YP_PAUSE_TICK 0x7000555730ull  // (the menu's widget, s0: its tick, by its table only)
static struct { uint64_t menu; int stay; float bye; bool ticked; } front;
#define YP_PAUSE_PLAY 0x700054bcacull  // (what animates it, the montage, how: {2 flags, blend in, out, rate, from})
static uint64_t weak_get(Cpu *c, uint64_t at);
static float gone_length(Cpu *c, uint64_t montage) {
    Cpu keep = *c;
    float t = 0;
    c->x[0] = montage, guest_call(c, rd(rd(montage) + 0x280));
    memcpy(&t, &c->v[0], 4);
    *c = keep;
    return t > 0 && t < 10 ? t : 1;
}
static uint64_t pause_set(Cpu *c, uint64_t menu) {  // (its settings)
    uint64_t set = weak_get(c, menu + 0x74), kind = set ? 0 : ask(c, 0x70007be754ull, 0, 0);
    return set ? set : obj_ok(kind) ? rd(kind + 0xf8) : 0;
}
static void pause_gone(Cpu *c, uint64_t menu, float dt) {
    if (rd32(menu + 0x190) != 2 || !rd(menu + 0x188)) return;
    const uint64_t state = rd(menu + 0x188);
    const bool busy = rd32(state) || rd32(state + 0xe0);
    if (busy) front.bye = 0;
    if (front.bye > 0 && (front.bye -= dt) <= 0)  // the goodbye is over: at its first step the menu starts its walk on the spot again
        *(uint32_t *)(uintptr_t)(state + 8) = *(uint32_t *)(uintptr_t)(state + 0xe8) = 0;
    const uint32_t step = rd32(menu + 0x30);
    if (step >= 3 && step <= 7) return;  // (the players' screen, and until the menu itself knows how many)
    const int stay = rd32(menu + 0xfc) < 2 ? 1 : 2 + input_extra_wanted(), before = front.stay;
    if (stay == before) return;
    front.stay = stay;
    if (busy || stay < 2 || stay > before) return;
    const uint64_t set = pause_set(c, menu), bye = set ? rd(set + 0x78) : 0;
    LOG("[3p] the pause menu: from %d to %d players, goodbye %s\n", before, stay, obj_ok(bye) ? name_of(bye) : "none");
    static _Alignas(16) struct { uint8_t flag[4]; float how[4]; } play;
    memcpy(play.how, (void *)(uintptr_t)0x700474c8e0ull, 16);  // (as the menu's tick does)
    for (int k = 0; k < 2 && obj_ok(bye); k++) {
        uint64_t by = weak_get(c, state + 0xe0ull * (uint64_t)k + 0x50);
        if (!by) continue;
        Cpu keep = *c;
        c->x[0] = by, c->x[1] = bye, c->x[2] = (uint64_t)(uintptr_t)&play, guest_call(c, YP_PAUSE_PLAY);
        *c = keep;
        front.bye = fmaxf(0.1f, gone_length(c, bye) - 0.25f);
    }
}
// The number of players chosen in the pause menu of a level (its step 6, +0x30; how many: +0x19c). The game's own function for it
// (0x700003e3e8) knows two, and took both extra players away. So for that step the level has two for it, and here goes only who
// left, as the game takes its second away, and comes who joined. While paused the game keeps the players there were in a list
// (+0x290) and, as it goes on, has them all back and goes down to two again: who left leaves that list too
#define YP_EGG_OUT 0x7000142880ull  // (a Yoshi's winged egg component +0x908, where, 0, 0)
static int apart_wait;  // (players_apart: for how long yet)
#define YP_PAUSE_STEP(menu) rd32((menu) + 0x30)
static void level_players(Cpu *c, uint64_t w, uint64_t game, int want) {
    int have = (int)rd32(game + 0x40), kept = (int)rd32(game + 0x298);
    LOG("[3p] in the level: %d players (%d kept), now %d\n", have, kept, want);
    for (; want >= 2 && have >= 2 && have < kept && have < (int)rd32(game + 0x44); have++)  // (one player chosen in this same pause: those there were)
        *(uint64_t *)(uintptr_t)(rd(game + 0x38) + 8ull * (uint64_t)have) = rd(rd(game + 0x290) + 8ull * (uint64_t)have), *(uint32_t *)(uintptr_t)(game + 0x40) = (uint32_t)have + 1;
    for (int k = have - 1; k >= 2 && k >= want; k--) {
        uint64_t p = rd(rd(game + 0x38) + 8ull * (uint64_t)k), pc = obj_ok(p) ? rd(p + 0x30) : 0, y = obj_ok(pc) ? rd(pc + 0x370) : 0;
        if (!obj_ok(p)) break;
        for (int i = 1; i <= 4; i++) if (i == k + 1 || landed_on[i] == k + 1) landed_on[i] = 0;
        ask(c, 0x7001fe1450ull, game, p);  // RemoveLocalPlayer
        if (obj_ok(y) && alive(y)) {
            Cpu keep = *c;
            c->x[0] = y, c->x[1] = 0, c->x[2] = 1, guest_call(c, 0x7001cb5728ull);  // Destroy
            *c = keep;
        }
        LOG("[3p] player %d leaves the level: %d left\n", k + 1, (int)rd32(game + 0x40));
    }
    if (want >= 2 && kept > want) *(uint32_t *)(uintptr_t)(game + 0x298) = (uint32_t)want;
    if (want < 3 && players_want < 3) return;
    players_want = want > 2 ? want : 0;
    input_extra_begin(want > 2 ? want - 2 : 0);
    players_in = extras_in = w, apart_wait = 0;
    if (want > (int)rd32(game + 0x40) && (int)rd32(game + 0x40) >= 2) {
        joining = true, add_players(c, want), joining = false, scenes_find();
    }
    if (want < 2) return;
    bool any = false;
    uint64_t first = player(c, w, 1);
    for (int i = 1; i <= 4; i++) { uint64_t y = player(c, w, i); any |= y && about(c, y); }
    if (!any && first && obj_ok(rd(first + 0x160)) && ask(c, 0x70004b1618ull, first, 1) & 1) {  // (all the others wait in their eggs, and the one who played has left)
        static _Alignas(16) float at[4];
        memcpy(at, (void *)(uintptr_t)(rd(first + 0x160) + 0x190), 12);
        Cpu keep = *c;
        c->x[0] = rd(first + 0x908), c->x[1] = (uint64_t)(uintptr_t)at, c->x[2] = c->x[3] = 0, guest_call(c, YP_EGG_OUT);
        *c = keep;
        LOG("[3p] nobody was about: player 1 out of the egg\n");
    }
}
static void pause_tick(Cpu *c) {
    const uint64_t menu = rd(c->x[0] + 0x4e0);
    float dt;
    memcpy(&dt, &c->v[0], 4);
    uint64_t w = menu && YP_PAUSE_STEP(menu) == 6 ? world() : 0, game = w && object_of("CourseGameMode") ? game_of(c, w) : 0;
    const int have = obj_ok(game) ? (int)rd32(game + 0x40) : 0, pick = have ? (int)rd32(menu + 0x19c) : 0;
    const bool two = pick >= 2 && have > 2;
    if (two) *(uint32_t *)(uintptr_t)(game + 0x40) = 2;
    dispatch_lookup(YP_PAUSE_TICK)(c);
    if (two && rd32(game + 0x40) == 2) *(uint32_t *)(uintptr_t)(game + 0x40) = (uint32_t)have;
    if (have && YP_PAUSE_STEP(menu) != 6) level_players(c, w, game, pick < 2 ? 1 : 2 + input_extra_wanted());
    if (!menu || !obj_ok(menu)) return;
    if (menu != front.menu) memset(&front, 0, sizeof front), front.menu = menu;
    pause_gone(c, menu, dt > 0 && dt < 0.1f ? dt : 1 / 60.0f), front.ticked = true;
}
// Players 3 and 4 in the pause menu: for each its arrow, its Yoshi's face and its hearts, copies of what the menu has for player 2, in
// a row under the two Yoshis (in the menu's canvas of 1280 x 720 from its middle; the two's own part: 320, 60 and 460 x 560)
static struct { uint64_t canvas, slot[2][3]; int row; } icons;
static uint64_t icon_piece(Cpu *c, uint64_t from, int id) {
    uint64_t o = widget_copy(c, from, id), s = o ? ask(c, 0x7001970f48ull, icons.canvas, o) : 0;  // (AddChild)
    return obj_ok(s) ? s : 0;
}
static void icons_make(Cpu *c, uint64_t column) {  // (player 2's, FrontPlayer_01)
    static uint32_t hearts, face;
    if (!hearts) hearts = name_id(c, "HeartNumGp_01"), face = name_id(c, "YoshiIcon_01");
    uint64_t user = outer(outer(column)), arrow = 0, count = 0, yoshi = 0;
    for (uint32_t i = 0; i < rd32(YP_OBJECTS + 0xc); i++) {
        uint64_t o = rd(rd(YP_OBJECTS) + 24ull * i), in = obj_ok(o) ? outer(outer(o)) : 0;
        if (!in) continue;
        if (in == user && rd32(o + 0x18) == hearts) count = o;
        else if (in == user && !strcmp(class_of(o), "PlayerIcon_C") && strstr(name_of(o), "_01")) arrow = o;
        else if (rd32(o + 0x18) == face && !strcmp(class_of(in), "CourseInformationParts_C") && painted(o)) yoshi = o;
    }
    if (!count || !yoshi || copied(count)) return;  // (the level's card, with the face, comes a little later)
    uint64_t own = panel_of(panel_of(column));  // (the row, FrontPlayerGp)
    memset(&icons, 0, sizeof icons);
    icons.canvas = obj_ok(own) ? panel_of(own) : 0;
    if (!icons.canvas || strcmp(class_of(icons.canvas), "OmCanvasPanel")) { LOG("[3p] the pause menu: no room for the icons\n"); icons.canvas = 0; return; }
    for (int k = 0; k < 2; k++) {
        if (arrow) icons.slot[k][0] = icon_piece(c, arrow, k + 3);
        if (yoshi) icons.slot[k][1] = icon_piece(c, yoshi, k + 3);
        if (count) icons.slot[k][2] = icon_piece(c, count, k + 3);
    }
    LOG("[3p] the pause menu's icons for players 3 and 4: arrow %d, face %d, hearts %d\n", arrow != 0, yoshi != 0, count != 0);
}
static void icons_place(Cpu *c, int here) {
    if (!icons.canvas || here < 3 || icons.row == here || !alive(icons.canvas)) return;
    icons.row = here;
    static const float x[3] = { -80, -40, 36 }, w[3] = { 37, 54, 104 }, h[3] = { 41, 54, 36 };
    for (int k = 0; k < 2; k++) for (int i = 0; i < 3; i++) {
        if (!icons.slot[k][i]) continue;
        static _Alignas(16) float at[12];
        memset(at, 0, sizeof at);
        at[0] = 320 + ((float)k - (float)(here - 3) / 2) * 232 + x[i], at[1] = 331, at[2] = w[i], at[3] = h[i];
        for (int v = 4; v < 10; v++) at[v] = 0.5f;  // (from the middle, by its middle)
        ask(c, 0x70019714b0ull, icons.slot[k][i], (uint64_t)(uintptr_t)at);  // SetLayout
    }
}
static void screens_find(Cpu *c) {
    static uint32_t face, heart, gone, gone_back, gone2, front_id;
    if (!face) {
        face = name_id(c, "YoshiIcon_01"), heart = name_id(c, "HeartGp_01"), gone = name_id(c, "GameOverImage_00");
        gone_back = name_id(c, "GameOverImage_00_revival"), gone2 = name_id(c, "GameOverImage_02Gp"), front_id = name_id(c, "FrontPlayer_01");
    }
    uint64_t list = rd(YP_OBJECTS);
    for (uint32_t i = 0; i < rd32(YP_OBJECTS + 0xc); i++) {
        uint64_t o = rd(list + 24ull * i);
        if (!obj_ok(o)) continue;
        uint32_t n = rd32(o + 0x18);
        if (players_want < 3) continue;  // (they have left: nothing more is made for them)
        if (n != face && n != gone && n != gone_back && n != gone2 && n != front_id) continue;
        uint64_t tree = outer(o), user = tree ? outer(tree) : 0;
        if (!user || strcmp(class_of(tree), "WidgetTree") || strstr(class_of(user), "Class") || !panel_of(o)) continue;
        if (!strcmp(name_of(user), "WidgetArchetype")) continue;  // (what the game makes each such screen from: they would come with copies already)
        if (n == face) {
            uint64_t g = painted(o) ? inside(o, heart) : 0;
            if (!g || copied(g)) continue;
            row_copies(c, g);
            bool big = !strcmp(class_of(user), "CourseResultParts_C");
            uint64_t whole = panel_of(g);
            widget_scale(c, whole, big ? 0.62f : 0.7f);
            if (!big && !strcmp(class_of(rd(whole + W_SLOT)), "OverlaySlot")) {  // (what it no longer takes is not kept for it)
                float v[4] = { 0, 0, -156, 0 };
                memcpy(v, (void *)(uintptr_t)(rd(whole + W_SLOT) + 0x38), 8);
                Cpu keep = *c;
                for (int k = 0; k < 4; k++) c->v[k] = 0, memcpy(&c->v[k], &v[k], 4);
                c->x[0] = rd(whole + W_SLOT), guest_call(c, 0x700198c918ull);  // SetPadding
                *c = keep;
            }
        } else if (n == front_id) {
            if (panel_of(panel_of(panel_of(o))) != icons.canvas) icons_make(c, o);
        } else if (n == gone2) {
            uint64_t s = rd32(o + P_SLOTS + 8) ? rd(rd(o + P_SLOTS)) : 0, in = obj_ok(s) ? rd(s + S_CONTENT) : 0;
            if (in && painted(in) && !copied(o) && players_want > 3) {  // (each pair side by side, smaller)
                for (uint32_t k = 0; k < rd32(o + P_SLOTS + 8); k++) canvas_place(c, rd(rd(rd(o + P_SLOTS) + 8ull * k) + S_CONTENT), 0, 140);
                canvas_copy(c, o, 4, 72, 0), canvas_place(c, o, -58, 0);
            }
        } else if (painted(o) && !copied(o)) canvas_place(c, o, 0, 140), canvas_copy(c, o, 3, 58, 0), canvas_place(c, o, -72, 0);
    }
}
static void screens_frame(Cpu *c) {
    static int wait;
    if (players_want < 3 && !(extras_in && world() == extras_in)) { copies_n = 0, memset(&icons, 0, sizeof icons), front.ticked = false; return; }
    int n = 0;
    for (int i = 0; i < copies_n; i++) {
        WidgetCopy *p = &copies[i];
        if (!alive(p->from) || !alive(p->copy)) continue;  // (gone with its screen)
        copies[n++] = *p;
    }
    copies_n = n;
    if (wait++ % 8 == 0) screens_find(c);
    const int here = front.ticked && front.stay ? front.stay : players_want > 2 ? players_want : 2;  // (the pause menu: whom it has by now)
    front.ticked = false;
    icons_place(c, here);
    for (int i = 0; i < copies_n; i++) {
        WidgetCopy *p = &copies[i];
        if (memcmp((void *)(uintptr_t)(p->from + W_TRANSFORM), (void *)(uintptr_t)(p->copy + W_TRANSFORM), 0x1c)) {
            Cpu keep = *c;
            memcpy((void *)(uintptr_t)(p->copy + W_TRANSFORM), (void *)(uintptr_t)(p->from + W_TRANSFORM), 0x24);
            c->x[0] = p->copy, guest_call(c, 0x70019a265cull);
            *c = keep;
        }
        uint8_t v = p->id > here ? 1 : *(uint8_t *)(uintptr_t)(p->from + W_VISIBILITY);  // (1: takes no room)
        if (v != *(uint8_t *)(uintptr_t)(p->copy + W_VISIBILITY)) ask(c, rd(rd(p->copy) + 0x248), p->copy, v);
        if (!strcmp(class_of(p->from), "OmImage") && memcmp((void *)(uintptr_t)(p->from + IMAGE_COLOUR), (void *)(uintptr_t)(p->copy + IMAGE_COLOUR), 16)) {
            Cpu keep = *c;
            for (int k = 0; k < 4; k++) c->v[k] = 0, memcpy(&c->v[k], (void *)(uintptr_t)(p->from + IMAGE_COLOUR + 4ull * k), 4);
            c->x[0] = p->copy, guest_call(c, 0x70006e35a4ull);  // SetColorAndOpacity
            *c = keep;
        }
        if (!strcmp(class_of(p->from), "PlayerIcon_C") && rd32(p->copy + 0x330) != rd32(p->copy + 0x35c) && p->still++ % 16 == 0) ask(c, 0x700052938cull, p->copy, (uint64_t)p->id);  // (it knows its pieces, and who it is of, from when it is on the screen)
        if (!strstr(class_of(p->from), "TextBlock")) continue;
        int a, b, life = player_life(c, p->id);
        if (life < 0 || !text_numbers(c, p->from, &a, &b)) continue;
        p->still = p->last == a ? p->still + 1 : 0, p->last = a;  // (the results count up: theirs with the second's)
        int show = p->still > (a ? 90 : 400) || life < a ? life : a;
        if (show == p->shown) continue;
        char t[16];
        snprintf(t, sizeof t, "%d/%d", show, b);
        set_text(c, p->copy, t), p->shown = show;
    }
}
// The map starts a level (w1: its course's FName, first in what it wants of it; 0x7000045078, tools/gen.py wraps it).
// RECOMP_YOSHI_LEVEL=<course> (tests): that one instead; "?" lists them (course, number, map)
void yoshi_start_course(Cpu *c, GuestFn orig) {
    const char *l = getenv("RECOMP_YOSHI_LEVEL");
    if (l && *l == '?') {
        Cpu keep = *c;
        guest_call(c, 0x7000616868ull);
        guest_call(c, 0x7000018424ull);  // (the table of courses)
        uint64_t table = c->x[0];
        *c = keep;
        for (uint32_t i = 0; obj_ok(table) && i < rd32(table + 0x30); i++) {
            uint64_t row = rd(rd(table + 0x28) + 8ull * i);
            LOG("[course] %s_%d %s\n", text_of(rd32(row + 0x28)), (int)rd32(row + 0x2c) - 1, text_of(rd32(row + 0x38)));
        }
    } else if (l && c->x[1]) {
        Cpu keep = *c;
        c->x[0] = keep.x[1], c->x[1] = (uint64_t)(uintptr_t)l, c->x[2] = 1;
        guest_call(c, 0x7000c2e248ull);  // (FName)
        *c = keep;
        LOG("[level] %s\n", l);
    }
    orig(c);
}
// The level has its interface with the two gauges, its camera with its two records and its state with their lives
static bool level_ready(Cpu *c, uint64_t w) {
    static int wait;
    static uint64_t rule;
    uint64_t ui = ask(c, 0x7000058454ull, w, 0), state = ask(c, 0x70000582a0ull, w, 0);
    if (!obj_ok(ui) || rd32(ui + 0x488) < 2 || !obj_ok(state) || rd32(state + 0x620) < 2) return false;
    if (!obj_ok(rule) || !alive(rule) || !strstr(class_of(rule), "NormalGameRule")) {
        rule = 0;
        if (wait++ % 4) return false;
        if (!(rule = object_of("NormalGameRule"))) return object_of("CourseGameMode") != 0;  // (a level with a camera of another kind)
    }
    uint32_t i = rd32(rule + 0x374);
    uint64_t cam = i && i < rd32(YP_OBJECTS + 0xc) ? rd(rd(YP_OBJECTS) + 24ull * i) : 0, o = obj_ok(cam) ? rd(cam + 0x408) : 0;
    return obj_ok(o) && rd32(o + 0x1e8) >= 2;
}
static void test_put(Cpu *c, uint64_t y, uint64_t path, float d, const float *at);
// Players 3 and 4 come in the winged egg of who joins late: it falls from above player 1 for a second and opens as the curtain
// is already up. So as a level begins they are let out at once, behind the curtain, and held a moment where they begin (it
// throws them up)
static void players_out(Cpu *c, uint64_t y[4], int many, const float to[4][3], const float *along, uint64_t path) {
    static uint64_t in;
    static int held;
    if (in != players_in) in = players_in, held = 0;
    static float place[4][3], far[4];
    if (held > 30) return;
    if (!held) memcpy(place, to, sizeof place), memcpy(far, along, sizeof far);
    for (int k = 2; k < many; k++) {  // (the first two stay where the game has them)
        if (!held && ask(c, 0x70004b1618ull, y[k], 1) & 1) {
            float at[4] = { place[k][0], place[k][1], place[k][2], 0 };
            Cpu keep = *c;
            c->x[0] = rd(y[k] + 0x908), c->x[1] = (uint64_t)(uintptr_t)at, c->x[2] = c->x[3] = 0;
            guest_call(c, YP_EGG_OUT);
            *c = keep;
            LOG("[3p] player %d out of the egg\n", k + 1);
        }
        test_put(c, y[k], path, far[k], place[k]);
    }
    held++;
}
// As a level begins the game puts players 3 and 4 at one place, one inside the other: then in a row behind the first two, as
// far as those are from each other (no path left there: before the first), as they have stood there for half a second and while
// nobody has gone anywhere. A Yoshi walks along a path (its component +0x8b0: the path +0x138, how far along it +0x140), and
// goes back to its place on it if only moved
static void players_apart(Cpu *c, uint64_t w, int many) {
    static int still;
    static float first[2];  // (where the first two stand)
    if (!apart_wait) return;
    apart_wait--;
    for (int k = 2; k < 4; k++) {  // (they play already: left where they go)
        uint64_t state[5] = { 0 };
        if (input_extra_state(k, state, false) && (state[1] & 0xffff || state[1] >> 16 & 0xf)) { apart_wait = 0; return; }
    }
    float at[4][3], far[2];
    uint64_t y[4], path[2];
    for (int k = 0; k < many; k++) {
        y[k] = player(c, w, k + 1);
        if (!y[k] || !obj_ok(rd(y[k] + 0x160)) || !obj_ok(rd(y[k] + 0x8b0))) return;
        memcpy(at[k], (void *)(uintptr_t)(rd(y[k] + 0x160) + 0x190), sizeof at[k]);
    }
    for (int k = 0; k < 2; k++) path[k] = rd(rd(y[k] + 0x8b0) + 0x138), memcpy(&far[k], (void *)(uintptr_t)(rd(y[k] + 0x8b0) + 0x140), 4);
    bool ways = obj_ok(path[0]) && path[0] == path[1] && fabsf(far[0] - far[1]) >= 50;  // (the first two stand on one path, apart)
    float to[4][3] = { 0 }, along[4] = { far[0], far[1] };
    for (int k = 0; k < 2; k++) memcpy(to[k], at[k], sizeof to[k]);
    for (int k = 2, before = 0; ways && k < many; k++) {
        float f = (float)(k - 1), d = far[1] + (far[1] - far[0]) * f;
        bool ahead = d < 20;  // (as far from each other as the first two are, even if player 4 begins off the screen: owner 2026-12-27)
        if (ahead) f = (float)++before, d = far[0] + (far[0] - far[1]) * f;
        for (int v = 0; v < 3; v++) to[k][v] = ahead ? at[0][v] + (at[0][v] - at[1][v]) * f : at[1][v] + (at[1][v] - at[0][v]) * f;
        to[k][2] = (at[0][2] > at[1][2] ? at[0][2] : at[1][2]) + 5, along[k] = d;
    }
    if (ways) players_out(c, y, many, to, along, path[0]);
    bool one = false;  // (two of them in one place, a later one among them)
    for (int k = 2; k < many; k++)
        for (int j = many > 3 ? 2 : 0; j < k; j++) one |= fabsf(at[k][0] - at[j][0]) <= 40 && fabsf(at[k][1] - at[j][1]) <= 40;
    if (!one || fabsf(at[0][0] - first[0]) > 1 || fabsf(at[1][0] - first[1]) > 1) {
        still = 0, first[0] = at[0][0], first[1] = at[1][0];
        return;
    }
    if (still++ < 30) return;
    still = 0;
    LOG("[3p] players 1 and 2 on %s, %s, %.0f and %.0f along it\n", obj_ok(path[0]) ? name_of(path[0]) : "-", obj_ok(path[1]) ? name_of(path[1]) : "-", far[0], far[1]);
    for (int k = 2; ways && k < many; k++) {
        test_put(c, y[k], path[0], along[k], to[k]);
        LOG("[3p] player %d apart, at %.0f %.0f %.0f, %.0f along\n", k + 1, to[k][0], to[k][1], to[k][2], along[k]);
    }
}
static void test_players(Cpu *c) {
    static int n, steady;
    const char *spec = getenv("RECOMP_YOSHI_PLAYERS");
    if (!spec && players_want < 3) return;
    n++;
    for (const char *s = spec; s; s = strchr(s, ',') ? strchr(s, ',') + 1 : NULL) {
        int f, want;
        if (sscanf(s, "%d:%d", &f, &want) != 2 || f != n || want > 4) continue;
        add_players(c, players_want = want), players_in = world(), scenes_find();
    }
    if (players_want > 2 && world() != players_in) {  // (another level: as it is ready for them, the others come too)
        static int enough;
        if (!enough) enough = getenv("RECOMP_YOSHI_WAIT") ? atoi(getenv("RECOMP_YOSHI_WAIT")) : 2;
        uint64_t w = world();
        steady = w && player(c, w, 1) && player(c, w, 2) && level_ready(c, w) ? steady + 1 : 0;
        if (steady >= enough) {
            steady = 0, players_in = w;
            if (object_of("CourseGameMode")) LOG("[3p] %d: another level, %d players\n", n, players_want), add_players(c, players_want), scenes_find(), extras_in = w, apart_wait = 700;
        }
    }
    if (players_want > 2 && world() && world() == players_in) players_apart(c, world(), players_want);
    if (!spec) return;
    if (n == 2300 && getenv("RECOMP_YOSHI_UNLOCK") && world()) {  // (the game's locks of all players' controls, by reason)
        Cpu keep = *c;
        for (uint64_t why = 0; why < 8; why++) {
            c->x[0] = world(), c->x[1] = why, c->x[2] = 0, guest_call(c, 0x7000058cdcull);
            c->x[0] = world(), c->x[1] = why, c->x[2] = 0, guest_call(c, 0x7000058d8cull);
        }
        *c = keep;
        LOG("[3p] unlocked\n");
    }
    if (getenv("RECOMP_YOSHI_DIFF") && n == atoi(getenv("RECOMP_YOSHI_DIFF")) && world()) test_compare(c);
    // RECOMP_YOSHI_CALL=<frame>:<class>:[v]<hex>,...: that function (v: that place in its table) of the level's first such actor
    for (const char *l = getenv("RECOMP_YOSHI_CALL"); l; l = strchr(l, ',') ? strchr(l, ',') + 1 : NULL) {
        int f;
        char part[64], what[32];
        if (sscanf(l, "%d:%63[^:]:%31[^,]", &f, part, what) != 3 || f != n || !world()) continue;
        for (uint32_t i = 0; i < rd32(YP_OBJECTS + 0xc); i++) {
            uint64_t o = rd(rd(YP_OBJECTS) + 24ull * i);
            if (!obj_ok(o) || strcmp(class_of(o), part) || strcmp(name_of(outer(o)), "PersistentLevel")) continue;
            uint64_t fn = strtoull(what + (*what == 'v'), NULL, 16);
            LOG("[call] %d: %s %s\n", n, class_of(o), what);
            ask(c, *what == 'v' ? rd(rd(o) + fn) : fn, o, 0);
            break;
        }
    }
    for (const char *l = getenv("RECOMP_YOSHI_AT"); l; l = strchr(l, ',') ? strchr(l, ',') + 1 : NULL) {  // <frame>:<player>:<x>:<y>:<z>[:<path>],... (put there)
        int f, id, path = 0;
        float at[3];
        uint64_t y;
        if (sscanf(l, "%d:%d:%f:%f:%f:%d", &f, &id, &at[0], &at[1], &at[2], &path) < 5 || f != n || !world() || !(y = player(c, world(), id))) continue;
        Cpu keep = *c;
        for (int v = 0; v < 3; v++) c->v[v] = 0, memcpy(&c->v[v], &at[v], 4);
        c->x[0] = y, c->x[1] = c->x[2] = 0, c->x[3] = 1;
        guest_call(c, 0x7001cc6f90ull);
        *c = keep;
        LOG("[at] %d: player %d put at %.0f %.0f %.0f\n", n, id, at[0], at[1], at[2]);
        if (path) test_path(c, y, path, at);
    }
    for (const char *l = getenv("RECOMP_YOSHI_LIFE"); l; l = strchr(l, ',') ? strchr(l, ',') + 1 : NULL) {  // <frame>:<player>:<life>,... (below 0: moved so far to the right)
        int f, id, life;
        uint64_t y;
        if (sscanf(l, "%d:%d:%d", &f, &id, &life) != 3 || f != n || !(y = player(c, world(), id))) continue;
        Cpu keep = *c;
        if (life < 0 && obj_ok(rd(y + 0x160))) {  // (-1500: moved 1500 to the right, to an enemy)
            float at[3];
            memcpy(at, (void *)(uintptr_t)(rd(y + 0x160) + 0x15c), sizeof at);
            at[0] -= (float)life, at[2] += 20;
            for (int v = 0; v < 3; v++) c->v[v] = 0, memcpy(&c->v[v], &at[v], 4);
            c->x[0] = y, c->x[1] = c->x[2] = 0, c->x[3] = 1;
            guest_call(c, 0x7001cc6f90ull);
            *c = keep;
            LOG("[life] %d: player %d moved\n", n, id);
            continue;
        }
        c->x[0] = y, c->x[1] = (uint64_t)life, c->x[2] = 1, c->x[3] = 3;
        guest_call(c, rd(rd(y) + 0x960));
        *c = keep;
        LOG("[life] %d: player %d set to %d\n", n, id, life);
    }
    if (getenv("RECOMP_YOSHI_GATES") && (n == 2330 || n == 2410) && world()) test_gates(c, n);
    {   // RECOMP_YOSHI_PLACEWATCH=<frame>:<player>: who moves that Yoshi from then on (RECOMP_HWWATCH_CHAIN=1, RECOMP_HWWATCH_MAX)
        extern void hwwatch_here(uint64_t, uint64_t);
        const char *w = getenv("RECOMP_YOSHI_PLACEWATCH");
        int f, id;
        uint64_t y = w && sscanf(w, "%d:%d", &f, &id) == 2 && f == n && world() ? player(c, world(), id) : 0;
        if (w && strstr(w, ":base") && n >= f && n < f + 200) {  // ("<frame>:1:base": the point the camera follows)
            static uint64_t root, last;
            if (!root) {
                for (uint32_t i = 0; i < rd32(YP_OBJECTS + 0xc); i++) {
                    uint64_t o = rd(rd(YP_OBJECTS) + 24ull * i);
                    if (obj_ok(o) && !strcmp(class_of(o), "CameraBasePoint_C") && !strcmp(name_of(outer(o)), "PersistentLevel")) root = rd(o + 0x160);
                }
                if (root) hwwatch_here(root + 0x190, 0);
            }
            float *e = (float *)(uintptr_t)(root + 0x190);
            if (root && last != rd(root + 0x190)) last = rd(root + 0x190), LOG("[base] %d: %g %g %g\n", n, e[0], e[1], e[2]);
        }
        bool cam = w && strstr(w, ":cam");  // ("<frame>:<player>:cam": the camera instead)
        if (y && !cam && !strstr(w, ":base")) hwwatch_here(rd(y + 0x160) + 0x190, 0);
        if (cam && n >= f && n < f + 40 && world() && (y = player(c, world(), 2))) {
            uint64_t view = ask(c, 0x70004b9dccull, y, 0), at = view ? ask(c, 0x700064edf4ull, view, 0) : 0;
            float *e = (float *)(uintptr_t)at;
            if (at) LOG("[cam] %d: %s at %g %g %g (%llx)\n", n, class_of(view), e[0], e[1], e[2], (unsigned long long)at);
            if (at && n == f) hwwatch_here(at & ~7ull, 0);
        }
        if (w && sscanf(w, "%d:%d", &f, &id) == 2 && n >= f && n < f + 40 && world() && (y = player(c, world(), id))) {
            uint64_t egg = ask(c, 0x7000dd78c0ull, rd(y + 0x908) + 0x120, 0);
            if (obj_ok(egg)) {
                uint64_t to = ask(c, 0x7000dd78c0ull, egg + 0x510, 0);
                float *e = (float *)(uintptr_t)egg;
                LOG("[egg] %d: mode %d step %d flags %02x to %s; 4d8 %g %g %g %g; at %g %g %g v %g %g %g %g %g %g 50c %g\n", n, rd32(egg + 0x4d0) & 255, rd32(egg + 0x4d4), rd32(egg + 0x5d8) & 255, obj_ok(to) ? name_of(to) : "-",
                    e[0x4d8 / 4], e[0x4dc / 4], e[0x4e0 / 4], e[0x4e4 / 4], e[0x4e8 / 4], e[0x4ec / 4], e[0x4f0 / 4], e[0x4f4 / 4], e[0x4f8 / 4], e[0x4fc / 4], e[0x500 / 4], e[0x504 / 4], e[0x508 / 4], e[0x50c / 4]);
            }
        }
    }
    if (n > 2200 && n % 20 == 0 && world())  // (each player's direction and keys, as the input component has them)
        for (int id = 1; id <= 4; id++) {
            uint64_t y = player(c, world(), id), in = y ? rd(y + 0x910) : 0;
            float d[2];
            if (!obj_ok(in)) continue;
            memcpy(d, (void *)(uintptr_t)(in + 0x150), sizeof d);
            uint64_t mv = rd(y + 0x3d0), root = rd(y + 0x160), act = rd(y + 0xb28);
            float at[3], v[3], accel[3];
            memcpy(at, (void *)(uintptr_t)(root + 0x190), sizeof at);
            memcpy(v, (void *)(uintptr_t)(mv + 0x104), sizeof v), memcpy(accel, (void *)(uintptr_t)(mv + 0x288), sizeof accel);
            uint64_t wing = rd(y + 0x908), egg = 0;  // (the winged egg it is in: a weak pointer of its component)
            { Cpu keep = *c; c->x[0] = wing + 0x120, guest_call(c, 0x7000dd78c0ull), egg = c->x[0]; *c = keep; }
            if (egg && n % 40 == 0) LOG("[egg] %d %d: egg %llx %s mode %d weak %x %x e6c %02x\n", n, id, (unsigned long long)egg, obj_ok(egg) ? class_of(egg) : "", obj_ok(egg) ? rd32(egg + 0x4d0) & 0xff : -1,
                rd32(wing + 0x120), rd32(wing + 0x124), rd32(y + 0xe6c) & 0xff);
            if (n % 40 == 0) {
                uint64_t life = rd(y + 0x8f8), arrows = rd(y + 0x900), who = obj_ok(egg) ? ask(c, 0x7000dd78c0ull, egg + 0x510, 0) : 0;
                uint64_t gauge = ask(c, 0x7000dd78c0ull, life + 0xf0, 0), arrow = ask(c, 0x7000dd78c0ull, arrows + 0xf0, 0);
                LOG("[ui] %d %d: gauge %llx of player %d, arrow %llx of player %d, idle %.1f of %.1f flags %02x %02x %02x %02x bits %x about %d\n", n, id, (unsigned long long)gauge, rd32(life + 0x120) & 255,
                    (unsigned long long)arrow, rd32(arrows + 0x150) & 255, *(float *)(uintptr_t)(life + 0x114), *(float *)(uintptr_t)(life + 0x118), rd32(life + 0x100) & 255, rd32(life + 0x121) & 255,
                    rd32(life + 0x18d) & 255, rd32(life + 0x18e) & 255, rd32(life + 0x188), (int)about(c, y));
                if (obj_ok(egg) && id == 2 && getenv("RECOMP_YOSHI_EGGWATCH")) {
                    extern void hwwatch_here(uint64_t, uint64_t);
                    hwwatch_here(egg + 0x30, 0xffull << 56);
                }
                if (obj_ok(egg)) {
                    float *e = (float *)(uintptr_t)(egg + 0x4e8);
                    LOG("[ui] %d %d: egg to %s %llx, at %.0f %.0f %.0f, v %.2f %.2f %.2f a %.2f %.2f %.2f, 5d8 %02x step %d, 13c %x tick %x %x %x %x\n", n, id, obj_ok(who) ? name_of(who) : "nobody", (unsigned long long)who, e[0], e[1], e[2], e[3], e[4], e[5], e[6], e[7], e[8],
                        rd32(egg + 0x5d8) & 255, rd32(egg + 0x4d4), rd32(egg + 0x13c), rd32(egg + 0x28), rd32(egg + 0x2c), rd32(egg + 0x30), rd32(egg + 0x34));
                }
            }
            if (getenv("RECOMP_YOSHI_HATCH") && n == 2280 && id > 2 && egg) {  // (out of the egg, the game's own way)
                float *where = (float *)(uintptr_t)(rd(y + 0x160) + 0x190);
                Cpu keep = *c;
                c->x[0] = wing, c->x[1] = (uint64_t)(uintptr_t)where, c->x[2] = 0, c->x[3] = 0;
                guest_call(c, 0x7000142880ull);
                *c = keep;
                LOG("[egg] %d %d: out\n", n, id);
            }
            LOG("[mv] %d %d: at %.0f %.0f %.0f state %x mode %x life %d v %.0f %.0f %.0f a %.0f %.0f %.0f\n", n, id, at[0], at[1], at[2], rd32(act + 0x140) & 0xffff, rd32(mv + 0x1a4), (int)rd32(rd(y + 0x8f8) + 0x11c), v[0], v[1], v[2], accel[0], accel[1], accel[2]);
            if (getenv("RECOMP_YOSHI_INPUTS")) LOG("[3p] %d input %d: %.2f %.2f keys %08x samples %u locker %llx role %x controller's pawn %d\n", n, id, d[0], d[1], rd32(in + 0x170), rd32(in + 0x120),
                (unsigned long long)rd(rd(y + 0x8b8) + 0x110), rd32(y + 0x110) & 0xff, rd(rd(y + YP_CONTROLLER) + 0x380) == y);
        }
    if (n % 120 == 0 && world())
        for (int id = 1; id <= 4; id++) {
            uint64_t y = player(c, world(), id);
            float at[3] = {0};
            if (!y) continue;
            if (obj_ok(rd(y + 0x160))) memcpy(at, (void *)(uintptr_t)(rd(y + 0x160) + 0x15c), sizeof at);
            LOG("[3p] %d: player %d %s, controller number %d, at %.0f %.0f %.0f\n", n, id, name_of(y),
                obj_ok(rd(y + YP_CONTROLLER)) && obj_ok(rd(rd(y + YP_CONTROLLER) + 0x3c8)) ? (int)rd32(rd(rd(y + YP_CONTROLLER) + 0x3c8) + 0x108) : -1, at[0], at[1], at[2]);
        }
}
// RECOMP_YOSHI_SHOW=<frame>:<list file> (tests, build/shader-study/screens.sh): the game's screens one after another over whatever is on
// screen, every piece of each made visible and at rest, a picture of each (build/show_<name>.png) and its large images listed. The file:
// a line each, "UI/Game/CourseResult2"
#define SHOW_FRAMES 44
static uint64_t show_class(Cpu *c, const char *path) {
    static uint32_t name[256];  // (the engine's characters are 32 bits)
    static uint64_t meta;
    char text[256];
    const char *leaf = strrchr(path, '/') ? strrchr(path, '/') + 1 : path;
    int len = snprintf(text, sizeof text, "/Game/Blueprints/%s.%s_C", path, leaf);
    if (len >= 255) return 0;
    for (int i = 0; i <= len; i++) name[i] = (uint8_t)text[i];
    for (uint32_t i = 0; !meta && i < rd32(YP_OBJECTS + 0xc); i++) {
        uint64_t o = rd(rd(YP_OBJECTS) + 24ull * i);
        if (obj_ok(o) && !strcmp(class_of(o), "Class") && !strcmp(name_of(o), "WidgetBlueprintGeneratedClass")) meta = o;
    }
    if (!meta) return 0;
    Cpu keep = *c;
    c->x[0] = meta, c->x[1] = 0, c->x[2] = (uint64_t)(uintptr_t)name, c->x[3] = c->x[4] = c->x[5] = 0, c->x[6] = 1;
    guest_call(c, 0x7000dc8040ull);  // StaticLoadObject
    uint64_t k = c->x[0];
    *c = keep;
    return obj_ok(k) ? k : 0;
}
// The map has two Yoshis (WorldMapYoshi_C) and no room for more. With three or four players a row low in the middle has
// those two, who are not on it (only them: owner 2026-12-27): the game's own paper face of a Yoshi (its marker on the map seen from afar) in each one's colours, and at its corner
// the number the game's gloves have. The face is cut out of white paper: copies of it in white, a little off (owner 2026-12-27)
#define MAP_EDGE 12
#define MAP_FAR 12000
static struct { uint64_t world, yoshi, card, face[4]; int open, wait, players, made; bool left, seen; } map_line;
static void render_scale(Cpu *c, uint64_t w, float x, float y) {
    Cpu keep = *c;
    float v[2] = { x, y };
    c->v[0] = c->v[1] = 0, c->x[0] = w, guest_call(c, 0x70019a2da8ull);  // SetRenderTransformPivot (its corner: its pieces are about it)
    for (int i = 0; i < 2; i++) c->v[i] = 0, memcpy(&c->v[i], &v[i], 4);
    c->x[0] = w, guest_call(c, 0x70019a2d7cull);  // SetRenderScale
    *c = keep;
}
static void middle_scale(Cpu *c, uint64_t w, float x, float y) {  // (about its middle)
    Cpu keep = *c;
    float v[2] = { x, y };
    for (int i = 0; i < 2; i++) c->v[i] = 0, memcpy(&c->v[i], &v[i], 4);
    c->x[0] = w, guest_call(c, 0x70019a2d7cull);  // SetRenderScale
    *c = keep;
}
static uint64_t map_piece(Cpu *c, uint64_t face, uint64_t canvas, int id, float dx, float dy) {  // (one more of the face's picture)
    static _Alignas(16) float at[12];
    uint64_t o = new_like(c, face);
    if (!o) return 0;
    if (painted(o)) *(uint64_t *)(uintptr_t)(o + IMAGE_PICTURE) = rd(rd(o + IMAGE_PICTURE) + 0x78);  // (a material of its own)
    *(uint64_t *)(uintptr_t)(o + W_SLOT) = 0;
    if (id) {
        uint64_t yoshis = 0, choice = player_choice(c, id, &yoshis), m = ask(c, 0x70006e33f8ull, o, 0);
        if (choice && obj_ok(m)) ask(c, 0x70006ea4d4ull, m, ask(c, 0x700003ca28ull, yoshis, choice));
    } else {
        static const char *const part[3] = { "Color_Body", "Color_Shoes", "Color_Extention" };
        uint64_t m = ask(c, 0x70006e33f8ull, o, 0);
        for (int k = 0; k < 3 && obj_ok(m); k++) {
            Cpu keep = *c;
            float one = 1;
            c->x[0] = m, c->x[1] = name_id(c, part[k]);
            for (int v = 0; v < 4; v++) c->v[v] = 0, memcpy(&c->v[v], &one, 4);
            guest_call(c, 0x700212a170ull);  // SetVectorParameterValue
            *c = keep;
        }
    }
    uint64_t s = ask(c, 0x7001970f48ull, canvas, o);  // AddChild
    if (!obj_ok(s)) return 0;
    memset(at, 0, sizeof at);
    at[0] = dx, at[1] = dy, at[2] = at[3] = 96;
    for (int v = 4; v < 10; v++) at[v] = 0.5f;
    ask(c, 0x70019714b0ull, s, (uint64_t)(uintptr_t)at);  // SetLayout
    middle_scale(c, o, -1, 1);  // (it looks to the right)
    return o;
}
static uint64_t map_object(const char *kind) {
    for (uint32_t i = 0; i < rd32(YP_OBJECTS + 0xc); i++) {
        uint64_t o = rd(rd(YP_OBJECTS) + 24ull * i);
        if (obj_ok(o) && !strcmp(class_of(o), kind) && strncmp(name_of(o), "Default__", 9)) return o;
    }
    return 0;
}
static uint64_t map_badge(Cpu *c, uint64_t canvas, int id) {  // (J1, J2...: a glove's label, round, with a white edge)
    static const float tint[2][3] = { { 0.03f, 0.35f, 1.0f }, { 1.0f, 0.62f, 0.0f } };  // (3's and 4's, as in hand_labels)
    static _Alignas(16) float at[12];
    uint64_t from = 0, one = 0;  // (one: "J1", in the game's language)
    for (uint32_t i = 0; i < rd32(YP_OBJECTS + 0xc) && !(from && one); i++) {
        uint64_t o = rd(rd(YP_OBJECTS) + 24ull * i);
        if (!obj_ok(o) || strcmp(class_of(outer(outer(o))), "3DAreaHandCursor_C") || !(ask(c, 0x70019c4d18ull, outer(outer(o)), 0) & 1)) continue;  // (the one in use)
        if (!strcmp(name_of(o), id == 2 ? "P2Gp" : "P1Gp")) from = o;
        if (!strcmp(name_of(o), "PlayerNumText_00")) one = o;
    }
    if (!from) return 0;
    int before = copies_n;
    uint64_t o = widget_copy(c, from, id), s = o ? ask(c, 0x7001970f48ull, canvas, o) : 0;  // (AddChild)
    copies_n = before;
    if (!obj_ok(s)) return 0;
    memset(at, 0, sizeof at);
    at[0] = -26, at[1] = 23, at[2] = at[3] = 44;
    for (int v = 4; v < 10; v++) at[v] = 0.5f;
    ask(c, 0x70019714b0ull, s, (uint64_t)(uintptr_t)at);  // SetLayout
    for (uint32_t i = 0; i < rd32(o + P_SLOTS + 8); i++) {
        uint64_t in = rd(rd(o + P_SLOTS) + 8ull * i), w = rd(in + S_CONTENT);
        if (strstr(class_of(w), "Image")) {
            memset(at, 0, sizeof at), at[6] = at[7] = 1, at[8] = at[9] = 0.5f;
            for (int v = 0; v < 4; v++) at[v] = 4;
            ask(c, 0x70019714b0ull, in, (uint64_t)(uintptr_t)at);
            if (id > 2) for (int k = 0; k < 2; k++) memcpy((void *)(uintptr_t)(w + (k ? 0x1e8 : 0x118)), tint[id - 3], 12);
        } else if (id > 1 && strstr(class_of(w), "Text")) {
            char text[16] = "";
            if (one) text_ascii(c, one, text, sizeof text);
            for (char *q = text; *q; q++) if (*q == '1') *q = (char)('0' + id);
            set_text(c, w, *text ? text : (const char *[]){ "2", "3", "4" }[id - 2]);
        }
        ask(c, rd(rd(w) + 0x248), w, 3);
    }
    ask(c, rd(rd(o) + 0x248), o, 3), middle_scale(c, o, 0.95f, 0.95f);
    return o;
}
static uint64_t map_face(Cpu *c, int id) {
    uint64_t kind = object_of("WorldMapCharaCursorOverallView_C");
    if (!kind) return 0;
    kind = rd(kind + 0x10);
    Cpu keep = *c;
    c->x[0] = kind, c->x[1] = 0, c->x[2] = world(), c->x[3] = 0;
    guest_call(c, 0x70019c8398ull);  // CreateWidget
    uint64_t w = obj_ok(c->x[0]) ? c->x[0] : 0, disc = 0, face = 0;
    *c = keep;
    if (!w) return 0;
    for (uint32_t i = 0; i < rd32(YP_OBJECTS + 0xc); i++) {
        uint64_t o = rd(rd(YP_OBJECTS) + 24ull * i);
        if (!obj_ok(o) || !strstr(class_of(o), "Image") || outer(outer(o)) != w) continue;
        if (!strcmp(name_of(o), "CharacterBase")) disc = o; else face = o;
    }
    uint64_t canvas = disc ? panel_of(disc) : 0;
    if (!face || !canvas) return 0;
    uint64_t shade = map_piece(c, face, canvas, 0, 4, 7);
    static const float dark[4] = { 0, 0, 0, 0.3f }, white[4] = { 1, 1, 1, 1 };
    if (shade) for (int k = 0; k < 2; k++) memcpy((void *)(uintptr_t)(shade + (k ? 0x1e8 : 0x118)), dark, 16);
    for (int k = 0; k < MAP_EDGE; k++) map_piece(c, face, canvas, 0, 3.6f * cosf(6.2832f * (float)k / MAP_EDGE), 3.6f * sinf(6.2832f * (float)k / MAP_EDGE));
    map_piece(c, face, canvas, id, 0, 0);
    static _Alignas(16) float at[12];
    uint64_t edge = new_like(c, disc), s;  // (the badge's white edge)
    if (edge) *(uint64_t *)(uintptr_t)(edge + W_SLOT) = 0;
    if (edge && obj_ok(s = ask(c, 0x7001970f48ull, canvas, edge))) {
        memset(at, 0, sizeof at), at[0] = -26, at[1] = 23, at[2] = at[3] = 43;
        for (int v = 4; v < 10; v++) at[v] = 0.5f;
        ask(c, 0x70019714b0ull, s, (uint64_t)(uintptr_t)at);
        for (int k = 0; k < 2; k++) memcpy((void *)(uintptr_t)(edge + (k ? 0x1e8 : 0x118)), white, 16);
    }
    if (!map_badge(c, canvas, id)) LOG("[3p] the map: no number for player %d\n", id);
    ask(c, rd(rd(disc) + 0x248), disc, 1), ask(c, rd(rd(face) + 0x248), face, 1);  // (SetVisibility: collapsed)
    ask(c, rd(rd(w) + 0x248), w, 1);
    ask(c, 0x70019c3494ull, w, (uint64_t)(uint32_t)-20);  // AddToViewport (under the map's own signs and its menus)
    return w;
}
static void map_place(Cpu *c, int k, int players) {
    static const float anchors[4] = { 0.5f, 1, 0.5f, 1 };
    uint64_t f = map_line.face[k];
    float x = ((float)(k - 2) - (float)(players - 3) / 2) * 76, y = -50;
    render_scale(c, f, 0.82f, 0.82f);
    Cpu keep = *c;
    c->v[0] = 0, c->v[1] = 0, memcpy(&c->v[0], &x, 4), memcpy(&c->v[1], &y, 4);
    c->x[0] = f, c->x[1] = 0, guest_call(c, 0x70019c4e58ull);  // SetPositionInViewport
    *c = keep;
    memcpy((void *)(uintptr_t)(f + 0x1d0), anchors, sizeof anchors);  // (from the middle of the picture's lower side)
}
static void map_frame(Cpu *c) {
    int want = 2 + input_extra_wanted();
    if (getenv("RECOMP_YOSHI_PLAYERS") && players_want > want) want = players_want;
    if (want > 4) want = 4;
    uint64_t w = world();
    if (!w || !strstr(name_of(w), "WorldMap")) { map_line.world = 0; return; }
    if (w != map_line.world) memset(&map_line, 0, sizeof map_line), map_line.world = w;
    if (map_line.left) return;
    for (int k = 0; k < 4; k++) if (map_line.face[k] && !alive(map_line.face[k])) memset(&map_line, 0, sizeof map_line), map_line.world = w;
    // Another number of players: all made anew, at once. The animation of a hidden one stands still, and it came back out of step
    if (map_line.face[2] && want > 2 && want != map_line.made) {
        for (int k = 2; k < 4; k++) ask(c, rd(rd(map_line.face[k]) + 0x250), map_line.face[k], 0), map_line.face[k] = 0;  // RemoveFromParent
        map_line.wait = 0, map_line.players = 0, map_line.seen = false;
    }
    if (!map_line.face[2]) {
        if (want < 3 || map_line.wait++ % 20 || !(map_line.yoshi = object_of("WorldMapYoshi_C"))) return;
        uint64_t yoshis, save;
        player_choice(c, 1, &yoshis);
        save = ask(c, 0x7000019b94ull, ask(c, 0x7000616868ull, w, 0), 0);
        test_choices(c, yoshis, save);
        for (int k = 2; k < 4; k++) if (!(map_line.face[k] = map_face(c, k + 1))) { LOG("[3p] the map: no face for player %d\n", k + 1), map_line.left = true; break; }
        map_line.made = want;
        LOG("[3p] the map: a row for %d players\n", want);
        if (map_line.left) { for (int k = 0; k < 4; k++) if (map_line.face[k]) ask(c, rd(rd(map_line.face[k]) + 0x248), map_line.face[k], 1); return; }
    }
    if (!map_line.card || !alive(map_line.card)) map_line.card = map_object("WorldMapCourseInfo");
    // A level's card goes where the row is. It is open when a course is chosen (+0xd8) and both of the title's strips (+0x58,
    // +0x78) are away; on the way between two areas they are too, but no course is chosen
    uint64_t card = map_line.card;
    bool open = card && *(uint8_t *)(uintptr_t)(card + 0x140) && rd32(card + 0xd8) && !rd(card + 0x58) && !rd(card + 0x78);
    map_line.open = open ? map_line.open + 1 : 0;
    bool seen = want > 2 && map_line.open < 8;
    // The map from afar has its own help there: the camera is far from the Yoshis
    if (seen && alive(map_line.yoshi) && obj_ok(rd(map_line.yoshi + 0x160))) {
        const float *at = (float *)(uintptr_t)(rd(map_line.yoshi + 0x160) + 0x190);
        Cpu keep = *c;
        float eye[3], d = 0;
        c->x[0] = w, c->x[1] = 0, guest_call(c, 0x7001feb240ull);  // GetPlayerCameraManager
        bool ok = obj_ok(c->x[0]);
        if (ok) { guest_call(c, 0x70022a1aa0ull); for (int v = 0; v < 3; v++) memcpy(&eye[v], &c->v[v], 4), d += (eye[v] - at[v]) * (eye[v] - at[v]); }
        *c = keep;
        d = sqrtf(d);
        static int nf;
        if (getenv("RECOMP_YOSHI_FAR") && nf++ % 30 == 0) LOG("[face] camera %.0f away\n", d);
        if (ok && d > MAP_FAR) seen = false;
    }
    for (int k = 2; k < 4; k++) if (!(ask(c, 0x70019c4d18ull, map_line.face[k], 0) & 1)) {  // (IsInViewport: a scene that ends takes away all that is there)
        ask(c, 0x70019c3494ull, map_line.face[k], (uint64_t)(uint32_t)-20), map_line.players = 0;
    }
    if (seen == map_line.seen && want == map_line.players) return;
    map_line.seen = seen, map_line.players = want;
    for (int k = 2; k < 4; k++) {
        if (k < want) map_place(c, k, want);
        ask(c, rd(rd(map_line.face[k]) + 0x248), map_line.face[k], seen && k < want ? 3 : 1);  // (3: seen, not to be touched)
    }
}
static void test_show(Cpu *c) {
    static int n, start = -1, at;
    static char list[200], now[128];
    static FILE *f;
    static uint64_t shown;
    if (start < 0) {
        const char *spec = getenv("RECOMP_YOSHI_SHOW");
        start = 0;
        if (spec && sscanf(spec, "%d:%199s", &start, list) == 2) f = fopen(list, "r");
    }
    if (!f || ++n < start || !world()) return;
    int step = at++ % SHOW_FRAMES;
    if (!step) {
        if (shown && alive(shown)) ask(c, rd(rd(shown) + 0x250), shown, 0);  // RemoveFromParent
        shown = 0;
        if (!fgets(now, sizeof now, f)) { LOG("[show] done\n"); fclose(f), f = NULL; return; }
        now[strcspn(now, "\r\n")] = 0;
        LOG("[show] %s\n", now);
        uint64_t k = show_class(c, now);
        if (!k) { LOG("[show] %s: not there\n", now); return; }
        Cpu keep = *c;
        c->x[0] = k, c->x[1] = 0, c->x[2] = world(), c->x[3] = 0;
        guest_call(c, 0x70019c8398ull);  // CreateWidget
        shown = obj_ok(c->x[0]) ? c->x[0] : 0;
        *c = keep;
        if (shown) ask(c, 0x70019c3494ull, shown, 5000);  // AddToViewport
        return;
    }
    if (!shown || !alive(shown)) return;
    ask(c, rd(rd(shown) + 0x248), shown, 4);
    for (uint32_t i = 0; i < rd32(YP_OBJECTS + 0xc); i++) {
        uint64_t o = rd(rd(YP_OBJECTS) + 24ull * i);
        if (!obj_ok(o) || outer(outer(o)) != shown || strcmp(class_of(outer(o)), "WidgetTree")) continue;
        float *t = (float *)(uintptr_t)(o + 0x90);
        if (step == SHOW_FRAMES - 2 && !strcmp(class_of(rd(o + W_SLOT)), "CanvasPanelSlot")) {
            const float *v = (const float *)(uintptr_t)(rd(o + W_SLOT) + 0x38);
            if (strstr(class_of(o), "Image") && (v[2] >= 1000 || v[3] >= 700 || v[6] - v[4] > 0.5f || v[7] - v[5] > 0.5f))
                LOG("[show] %s: %s in %s, %.0f %.0f size %.0f %.0f anchors %.2f %.2f %.2f %.2f align %.2f %.2f\n", class_of(shown), name_of(o),
                    name_of(panel_of(o)), v[0], v[1], v[2], v[3], v[4], v[5], v[6], v[7], v[8], v[9]);
        }
        ask(c, rd(rd(o) + 0x248), o, 4);  // SetVisibility
        t[0] = t[1] = 0, t[2] = t[3] = 1;
        ask(c, 0x70019a265cull, o, 0);
    }
    if (step == SHOW_FRAMES - 22) {
        extern char g_window_shot_request[256];
        const char *leaf = strrchr(now, '/') ? strrchr(now, '/') + 1 : now;
        snprintf(g_window_shot_request, sizeof g_window_shot_request, "build/show_%s.png", leaf);
    }
}
// The two texts that say "two" of the players, 2-4 in every language: the title's window (as "2 players") and the question at
// the opening's end ("How many Yoshis should go?": "Two"). Changed in the game's own table of texts, which a change of the
// language fills again: looked at when a scene begins and when that window asks for its texts.
static void players_texts(Cpu *c) {
    static const struct { const char32_t *two, *four; } words[] = {
        {U"2", U"2-4"}, {U"\uff12", U"\uff12\uff0d\uff14"}, {U"Two", U"2-4"}, {U"Dos", U"2-4"}, {U"Dois", U"2-4"}, {U"Deux", U"2-4"}, {U"Due", U"2-4"},
        {U"Zwei", U"2-4"}, {U"Twee", U"2-4"}, {U"\u0414\u0432\u0430", U"2-4"},  // (Два)
        {U"\u3075\u305f\u308a", U"2-4\u4eba"}, {U"\ub458\uc774\uc11c", U"2-4\uba85\uc774\uc11c"},  // (ふたり, 둘이서)
        {U"\u53cc\u4eba", U"2-4\u4eba"}, {U"\u96d9\u4eba", U"2-4\u4eba"},  // (双人, 雙人)
    };
    static const char *const keys[] = {"playernumselect_mode_01", "demo_opening_00_choice_player_two"};
    for (int k = 0; k < 2; k++) {
        static char32_t key[48];
        static struct { uint64_t data; uint32_t num, max; } arg;
        static uint64_t text[3];
        uint32_t n = 0;
        do key[n] = (unsigned char)keys[k][n]; while (keys[k][n++]);
        arg.data = (uint64_t)(uintptr_t)key, arg.num = arg.max = n;
        Cpu keep = *c;
        c->x[0] = (uint64_t)(uintptr_t)&arg, c->x[8] = (uint64_t)(uintptr_t)text;
        guest_call(c, 0x7000691764ull);  // (the game's text of a key)
        c->x[0] = (uint64_t)(uintptr_t)text, guest_call(c, YP_TEXT_STRING);
        uint64_t str = c->x[0];  // (the table's own string: its characters and the 0 at their end)
        *c = keep;
        uint32_t len = str && rd(str) ? rd32(str + 8) : 0;
        char32_t now[64];
        if (len < 2 || len > 56) continue;
        memcpy(now, (void *)(uintptr_t)rd(str), 4 * len);
        for (size_t i = 0; i < sizeof words / sizeof *words; i++) {
            uint32_t two = 0, four = 0;
            while (words[i].two[two]) two++;
            while (words[i].four[four]) four++;
            if (len <= two || memcmp(now, words[i].two, 4 * two) || (two == 1 && (now[1] == '-' || now[1] == 0xff0d))) continue;
            uint32_t to = len - two + four;
            memmove(now + four, now + two, 4 * (len - two)), memcpy(now, words[i].four, 4 * four);
            if (rd32(str + 12) < to) {
                c->x[0] = rd(str), c->x[1] = 4ull * to, c->x[2] = 0;
                guest_call(c, 0x7000ac5fe8ull);  // FMemory::Realloc
                *(uint64_t *)(uintptr_t)str = c->x[0], *(uint32_t *)(uintptr_t)(str + 12) = to;
                *c = keep;
            }
            memcpy((void *)(uintptr_t)rd(str), now, 4 * to), *(uint32_t *)(uintptr_t)(str + 8) = to;
            break;
        }
        if (log_on()) {
            char out[200];
            int o = 0;
            for (uint32_t i = 0; i < 56 && now[i] && o < 190; i++) {
                uint32_t ch = now[i];
                if (ch < 0x80) out[o++] = (char)ch;
                else if (ch < 0x800) out[o++] = (char)(0xc0 | ch >> 6), out[o++] = (char)(0x80 | (ch & 63));
                else out[o++] = (char)(0xe0 | ch >> 12), out[o++] = (char)(0x80 | (ch >> 6 & 63)), out[o++] = (char)(0x80 | (ch & 63));
            }
            out[o] = 0;
            LOG("[players] %s: %s\n", keys[k], out);
        }
    }
}
// The title, a level being played, or anything else (the map, menus, a paused level): for the mouse and the touch screen
static void where_frame(Cpu *c) {
    static int wait, was = -1;
    static uint64_t was_w;
    static uint32_t was_kinds;
    if (wait++ % 4) return;
    uint64_t w = world(), state = w ? ask(c, 0x70000582a0ull, w, 0) : 0;
    // (the game's own pauses, UPauseManager +0x370: a bit per EPauseKind - 0 the pause menu, 6 game over, 7 a message)
    uint64_t pauses = obj_ok(state) ? ask(c, 0x7000616584ull, w, 0) : 0;
    uint32_t kinds = obj_ok(pauses) ? rd32(pauses + 0x370) : 0;
    int where = YOSHI_MENUS;
    if (w && strstr(name_of(w), "Title")) where = YOSHI_TITLE;
    else if (obj_ok(state) && player(c, w, 1) && !(kinds & (1u << 0 | 1u << 6 | 1u << 7))) where = YOSHI_PLAYING;
    input_yoshi_where(where);
    if (log_on() && (where != was || w != was_w || kinds != was_kinds)) LOG("[players] where: %s (%s, pauses %x)\n", where == YOSHI_TITLE ? "title" : where == YOSHI_PLAYING ? "playing" : "menus", w ? name_of(w) : "-", kinds);
    if (w && w != was_w) players_texts(c);
    was = where, was_w = w, was_kinds = kinds;
}
extern uint64_t renderer_present_count(void);
// RECOMP_YOSHI_ONTO=<frame>:<player>:<player>,... (tests): the first is put above the second; who carries whom is logged
static void test_put(Cpu *c, uint64_t y, uint64_t path, float d, const float *at) {
    Cpu keep = *c;
    for (int v = 0; v < 3; v++) c->v[v] = 0, memcpy(&c->v[v], &at[v], 4);
    c->x[0] = y, c->x[1] = c->x[2] = 0, c->x[3] = 1;
    guest_call(c, 0x7001cc6f90ull);
    *c = keep;
    c->x[0] = rd(y + 0x8b0), c->x[1] = path, c->x[2] = 0, c->v[0] = 0, memcpy(&c->v[0], &d, 4);
    guest_call(c, 0x700049d944ull);
    *c = keep;
}
static void test_onto(Cpu *c) {
    const char *l = getenv("RECOMP_YOSHI_ONTO");
    uint64_t w = l ? world() : 0, y[5] = {0};
    if (!w) return;
    int n = (int)renderer_present_count(), f, a, b;
    static uint32_t was;
    uint32_t now = 0;
    for (int i = 1; i <= 4; i++) y[i] = player(c, w, i);
    for (int i = 1; i <= 4; i++) {
        uint64_t p = y[i] ? ask(c, 0x70004bbbecull, y[i], 0) : 0;
        for (int k = 1; k <= 4; k++) if (p && p == y[k]) now |= (uint32_t)k << (4 * i);
    }
    if (now != was) for (int i = 1; i <= 4; i++) if ((now ^ was) >> (4 * i) & 7) LOG("[ride] %d: player %d is on %u\n", n, i, now >> (4 * i) & 7);
    was = now;
    static int done, parted;
    for (; l; l = strchr(l, ',') ? strchr(l, ',') + 1 : NULL) {
        if (sscanf(l, "%d:%d:%d", &f, &a, &b) == 3 && n >= f - 100 && n < f - 20) {  // (first all get off, each held in a place of its own)
            bool off = f - 100 > parted;
            if (off) parted = f - 100;
            if (n == f - 21) for (int i = 1; i <= 4; i++) if (y[i]) { const float *q = (const float *)(uintptr_t)(rd(y[i] + 0x160) + 0x190); LOG("[ride] held %d: %.0f %.0f %.0f other %u\n", i, q[0], q[1], q[2], yoshi_other_player(c, (uint32_t)i)); }
            for (int i = 1; i <= 4; i++) if (y[i] && rd(y[i] + 0x930)) {
                if (off) { ask(c, 0x700013e480ull, rd(y[i] + 0x930), 0); continue; }
                static float base[3], along;
                static uint64_t path;
                if (!path) path = rd(rd(y[1] + 0x8b0) + 0x138), along = *(float *)(uintptr_t)(rd(y[1] + 0x8b0) + 0x140), memcpy(base, (void *)(uintptr_t)(rd(y[1] + 0x160) + 0x190), 12);
                float d = 240.0f * (float)(i - 1), at[3] = { base[0] + d, base[1], base[2] + 40 };
                test_put(c, y[i], path, along + d, at);
            }
        }
        if (sscanf(l, "%d:%d:%d", &f, &a, &b) != 3 || f <= done || n < f || a < 1 || a > 4 || b < 1 || b > 4 || !y[a] || !y[b]) continue;
        done = f;
        float at[3];
        memcpy(at, (void *)(uintptr_t)(rd(y[b] + 0x160) + 0x190), sizeof at), at[2] += 260;
        test_put(c, y[a], rd(rd(y[b] + 0x8b0) + 0x138), *(float *)(uintptr_t)(rd(y[b] + 0x8b0) + 0x140), at);
        LOG("[ride] %d: player %d put above %d\n", n, a, b);
    }
}
// The opening's scene where each player chooses a Yoshi (OpYoshiSelectSceneBase). It goes through its players (+0x3f8) with no
// limit of its own, but its screen has two gloves and two arrows, its gloves the labels "P1Gp" and "P2Gp", and it reads two
// controllers: with three or four joined, all of them get theirs as the choice begins. Players 3 and 4 have no controller of
// the engine's there: theirs is read from ours, as the game's own class for menus would give it
#define YP_OPENING_TICK 0x7000609948ull
#define YP_OPENING_ENDS 0x7000609880ull   // EndPlay
#define YP_MENU_PRESSED 0x700068f684ull   // (the menus' input, which of its players): the buttons just pressed
#define YP_MENU_HELD 0x700068f6acull      // held,
#define YP_MENU_LEFT 0x700068f6d4ull      // let go,
#define YP_MENU_REPEAT 0x700068f6fcull    // pressed, and again while held
#define YP_OPENING_MOST 4
extern bool menu_input_captured(void);
static uint64_t choice_demo;
static int choice_players;  // (more than 2: while the choice has them)
static struct { uint32_t is[4]; int frames; } choice_pad[2];
static void test_choice(Cpu *c);
static uint64_t weak_get(Cpu *c, uint64_t at) { return ask(c, 0x7000dd77b0ull, at, 0) & 1 ? ask(c, 0x7000dd78c0ull, at, 0) : 0; }
static uint64_t ask3(Cpu *c, uint64_t fn, uint64_t a, uint64_t b, uint64_t d) {
    Cpu keep = *c;
    c->x[0] = a, c->x[1] = b, c->x[2] = d, guest_call(c, fn);
    uint64_t r = c->x[0];
    *c = keep;
    return r;
}
// A glove's or an arrow's class, the way the screen makes its own; put in its list and hidden until it is needed
static uint64_t choice_widget(Cpu *c, uint64_t scr, uint64_t make, uint32_t kind, uint32_t list, int i, int z) {
    uint64_t w = ask3(c, make, scr + 0x460, ask(c, rd(rd(scr) + 0x140), scr, 0), rd(scr + kind));
    if (!obj_ok(w)) return 0;
    ask(c, 0x7000dd7608ull, rd(scr + list) + 8ull * (uint64_t)i, w);
    ask3(c, 0x70006bc394ull, scr + 0x460, w, (uint64_t)z);
    ask(c, 0x70019c3494ull, w, (uint64_t)z);  // AddToViewport
    ask(c, 0x70006b0894ull, w, 0);
    return w;
}
static void choice_pads(Cpu *c, uint64_t in, int want) {  // (the menus' input: pointer +8, how many +0x10, 0xf0 bytes a player)
    int have = (int)rd32(in + 0x10);
    if (have >= want || !grow(c, in + 8, 0xf0, (uint32_t)want)) return;
    for (int i = have; i < want; i++) {
        uint8_t *e = (uint8_t *)(uintptr_t)(rd(in + 8) + 0xf0ull * (uint64_t)i);
        memset(e, 0, 0x24), memset(e + 0xe8, 0, 8), e[0xd4] = (uint8_t)(i + 1);
    }
}
// A glove's labels ("P1Gp": a tinted disc and its text "J1", "P2Gp") are in a list, one for each player: two more, copies of the
// first with the player's number and a colour of their own
static void hand_labels(Cpu *c, uint64_t hand) {
    static const float tint[2][3] = { { 0.03f, 0.35f, 1.0f }, { 1.0f, 0.62f, 0.0f } };  // (the first ones' are green and red)
    uint64_t one = rd32(hand + 0x410) == 2 ? weak_get(c, rd(hand + 0x408) + 8) : 0, row = one ? panel_of(one) : 0;
    if (!row || !grow(c, hand + 0x408, 16, 4)) return;
    for (int id = 3; id <= 4; id++) {
        int before = copies_n;
        canvas_copy(c, one, id, 0, 0);
        uint64_t o = copies_n > before ? copies[before].copy : 0;
        copies_n = before;  // (the game shows and hides it itself)
        ask(c, 0x7000dd7608ull, rd(hand + 0x408) + 16ull * (uint64_t)(id - 1) + 8, o);
        if (!o) continue;
        ask(c, 0x70006e99b4ull, o, 0);
        for (uint32_t i = 0; i < rd32(o + P_SLOTS + 8); i++) {
            uint64_t w = rd(rd(rd(o + P_SLOTS) + 8ull * i) + S_CONTENT);
            if (strstr(class_of(w), "Image")) for (int k = 0; k < 2; k++) memcpy((void *)(uintptr_t)(w + (k ? 0x1e8 : 0x118)), tint[id - 3], 12);
            if (strstr(class_of(w), "Text")) {
                char t[16];
                text_ascii(c, w, t, sizeof t);
                for (char *p = t; *p; p++) if (*p == '1') *p = (char)('0' + id);
                set_text(c, w, *t ? t : id == 3 ? "3" : "4");
            }
        }
    }
}
static void choice_more(Cpu *c, uint64_t demo, int want) {
    uint64_t scr = weak_get(c, demo + 0x3b8), yoshis, save, choice = player_choice(c, 1, &yoshis);
    if (!scr || !choice || rd32(scr + 0x3f8) < 2 || rd32(scr + 0x430) < 2 || rd32(scr + 0x410) < 2 || rd32(demo + 0x418) < 2) return;
    save = ask(c, 0x7000019b94ull, ask(c, 0x7000616868ull, world(), 0), 0);
    test_choices(c, yoshis, save);
    if (rd32(scr + 0x3f8) == 2) {
        if (!grow(c, scr + 0x3f0, 8, YP_OPENING_MOST) || !grow(c, scr + 0x408, 8, YP_OPENING_MOST) || !grow(c, scr + 0x428, 8, YP_OPENING_MOST)) return;
        for (int i = 0; i < YP_OPENING_MOST; i++) {
            if (i >= 2) {
                *(uint64_t *)(uintptr_t)(rd(scr + 0x408) + 8ull * (uint64_t)i) = 0xffffffffull;  // (no selector yet)
                uint64_t hand = choice_widget(c, scr, 0x70005ccfa8ull, 0x370, 0x3f0, i, 0x67);
                uint64_t arrow = choice_widget(c, scr, 0x7000610468ull, 0x380, 0x428, i, 0x65);
                if (hand) ask(c, 0x7000698580ull, hand, 0);
                if (!hand || !arrow) LOG("[3p] the opening: player %d has no %s\n", i + 1, hand ? "arrow" : "glove");
            }
            uint64_t hand = weak_get(c, rd(scr + 0x3f0) + 8ull * (uint64_t)i);
            if (hand) hand_labels(c, hand);
        }
    }
    grow(c, demo + 0x410, 1, YP_OPENING_MOST);
    memset((void *)(uintptr_t)rd(demo + 0x410), 0, rd32(demo + 0x418));
    choice_pads(c, ask(c, 0x700058bee0ull, demo, 0), YP_OPENING_MOST);
    memset(choice_pad, 0, sizeof choice_pad);
    for (int k = 0; k < 2; k++) choice_pad[k].is[1] = ~0u;  // (what is held as it begins isn't a press)
    *(uint32_t *)(uintptr_t)(demo + 0x3f8) = (uint32_t)want;
    choice_players = want;
    LOG("[3p] the opening: %d players choose\n", want);
}
// (the menus' bits: 0x10 A, 0x20 B, 1 up, 2 down, 4 left, 8 right)
static void choice_read(void) {
    for (int k = 0; k < 2; k++) {
        uint64_t s[5] = { 0 };
        uint32_t now = 0;
        if (input_extra_read(2 + k, s, menu_input_captured())) {
            uint64_t b = s[1];
            now = (b & 1 ? 0x10 : 0) | (b & 2 ? 0x20 : 0) | (b & (1ull << 13 | 1ull << 17) ? 1 : 0) | (b & (1ull << 15 | 1ull << 19) ? 2 : 0)
                | (b & (1ull << 12 | 1ull << 16) ? 4 : 0) | (b & (1ull << 14 | 1ull << 18) ? 8 : 0);
        }
        uint32_t *is = choice_pad[k].is, was = is[1];
        choice_pad[k].frames = now == was ? choice_pad[k].frames + 1 : 0;
        is[0] = now & ~was, is[1] = now, is[2] = was == ~0u ? 0 : was & ~now;
        is[3] = is[0] | (choice_pad[k].frames >= 24 && choice_pad[k].frames % 8 == 0 ? now & 15 : 0);
    }
}
static bool choice_input(Cpu *c, int what) {
    if (choice_players <= 2 || (int)c->x[1] < 2 || (int)c->x[1] >= (int)rd32(c->x[0] + 0x10)) return false;
    int id = *(uint8_t *)(uintptr_t)(rd(c->x[0] + 8) + 0xf0ull * (uint32_t)c->x[1] + 0xd4);
    if (id != 3 && id != 4) return false;
    c->x[0] = choice_pad[id - 3].is[what];
    return true;
}
static void menu_pressed(Cpu *c) { if (!choice_input(c, 0)) dispatch_lookup(YP_MENU_PRESSED)(c); }
static void menu_held(Cpu *c) { if (!choice_input(c, 1)) dispatch_lookup(YP_MENU_HELD)(c); }
static void menu_left(Cpu *c) { if (!choice_input(c, 2)) dispatch_lookup(YP_MENU_LEFT)(c); }
static void menu_repeat(Cpu *c) { if (!choice_input(c, 3)) dispatch_lookup(YP_MENU_REPEAT)(c); }
// Where a chosen Yoshi goes: the scene has one place for one player and two for two; for more, a row through the same line
static void choice_place(uint64_t a) {
    int id = *(uint8_t *)(uintptr_t)(a + 0x840);
    float *p = (float *)(uintptr_t)(a + 0x844);
    if (!*(uint8_t *)(uintptr_t)(a + 0x828) || id < 1 || id > choice_players || p[0] || p[1] || p[2]) return;
    p[0] = choice_players == 3 ? (float[]){ -255, 15, 285 }[id - 1] : (float[]){ -360, -120, 120, 360 }[id - 1], p[1] = 543;
}
static void choice_event(Cpu *c, uint64_t a) {
    for (uint32_t i = 0; i < rd32(choice_demo + 0x3e0); i++) if (rd(rd(rd(choice_demo + 0x3d8) + 8ull * i) + 0x370) == a) {
        if (getenv("RECOMP_YOSHI_CHOICE") && !strstr(name_of(c->x[1]), "ReceiveTick") && !strstr(name_of(c->x[1]), "IsBeing")) LOG("[choice] %s: %s\n", name_of(a), name_of(c->x[1]));
        choice_place(a);
    }
}
// The scene ends: what each player's selector has (+0xf0) goes to the save, which the game does for as many as it has room for
static void opening_ends(Cpu *c) {
    uint64_t demo = c->x[0];
    if (choice_players > 2 && demo == choice_demo) {
        for (int k = 2; k < choice_players && k < (int)rd32(demo + 0x3d0); k++) {
            yoshi_text(rd(rd(rd(demo + 0x3c8) + 8ull * (uint64_t)k) + 0xf0), g_settings.p34_yoshis[k - 2], sizeof g_settings.p34_yoshis[0]);
            LOG("[3p] player %d chose Yoshi %s\n", k + 1, g_settings.p34_yoshis[k - 2]);
        }
        settings_save();
    }
    choice_players = 0, choice_demo = 0;
    dispatch_lookup(YP_OPENING_ENDS)(c);
}
// They go: the game has each run to the same point, the farthest one the fastest, so that a row of four ends in a heap. All at
// player 1's pace instead, as far from one another as they stood, until they are out of the picture
static void choice_run(Cpu *c, uint32_t state) {
    static float stood[4];
    uint64_t root[4] = { 0 }, who[4] = { 0 };
    if (choice_players <= 2 || state < 5) return;
    for (uint32_t i = 0; i < rd32(choice_demo + 0x3e0); i++) {
        uint64_t a = rd(rd(rd(choice_demo + 0x3d8) + 8ull * i) + 0x370);
        int id = obj_ok(a) && *(uint8_t *)(uintptr_t)(a + 0x828) ? *(uint8_t *)(uintptr_t)(a + 0x840) : 0;
        if (id >= 1 && id <= 4 && obj_ok(rd(a + 0x160))) who[id - 1] = a, root[id - 1] = rd(a + 0x160);
    }
    if (!root[0]) return;
    float x = *(float *)(uintptr_t)(root[0] + 0x190);
    if (state == 5) { for (int k = 0; k < 4; k++) if (root[k]) stood[k] = *(float *)(uintptr_t)(root[k] + 0x190); return; }
    if (state != 6 || x < stood[0] + 1 || x > 1100) return;
    for (int k = 1; k < choice_players; k++) if (root[k]) {
        float at[3];
        memcpy(at, (void *)(uintptr_t)(root[k] + 0x190), sizeof at);
        at[0] = x + stood[k] - stood[0];
        Cpu keep = *c;
        for (int v = 0; v < 3; v++) c->v[v] = 0, memcpy(&c->v[v], &at[v], 4);
        c->x[0] = who[k], c->x[1] = 0, c->x[2] = 0, c->x[3] = 1;
        guest_call(c, 0x7001cc6f90ull);  // AActor::SetActorLocation
        *c = keep;
    }
}
static void opening_tick(Cpu *c) {
    choice_demo = c->x[0];
    uint32_t state = rd32(choice_demo + 0x39c), step = rd32(choice_demo + 0x3a4), *players = (uint32_t *)(uintptr_t)(choice_demo + 0x3f8);
    int want = 2 + input_extra_wanted();
    if (want > YP_OPENING_MOST) want = YP_OPENING_MOST;
    if (state == 4 && step == 0 && *players == 2 && want > 2) choice_more(c, choice_demo, want);
    if (state <= 3) {  // (the question again, or not yet)
        if (*players > 2) {
            uint64_t scr = weak_get(c, choice_demo + 0x3b8);
            for (uint32_t i = 2; scr && i < *players; i++) for (int k = 0; k < 2; k++) {
                uint32_t list = k ? 0x428 : 0x3f0;
                uint64_t w = i < rd32(scr + list + 8) ? weak_get(c, rd(scr + list) + 8ull * i) : 0;
                if (w) ask(c, 0x70006b0894ull, w, 0);
            }
            *players = 2;
        }
        choice_players = 0;
    }
    if (choice_players > 2) choice_read();
    choice_run(c, state);
    test_choice(c);
    static uint32_t was;
    uint32_t now = state << 8 | step;
    if (now != was && log_on()) LOG("[3p] the opening: step %u %u, %u players\n", now >> 8, now & 255, *players);
    was = now;
    dispatch_lookup(YP_OPENING_TICK)(c);
}
// RECOMP_YOSHI_CHOICE=1 (tests): what the opening's choice of Yoshis has
static void test_choice(Cpu *c) {
    static int wait, on = -1;
    static bool done;
    if (on < 0) on = getenv("RECOMP_YOSHI_CHOICE") != NULL;
    if (!on) return;
    {
        uint64_t in = ask(c, 0x700058bee0ull, choice_demo, 0);
        static uint32_t last[2][4];
        for (uint32_t i = 0; in && i < 1 && i < rd32(in + 0x10); i++) if (memcmp(last[i], (void *)(uintptr_t)(rd(in + 8) + 0xf0ull * i), 16)) {
            memcpy(last[i], (void *)(uintptr_t)(rd(in + 8) + 0xf0ull * i), 16);
            LOG("[choice] input %u: %x %x %x %x\n", i, last[i][0], last[i][1], last[i][2], last[i][3]);
        }
    }
    static int nw;
    if (rd32(choice_demo + 0x39c) >= 5 && nw++ % 5 == 0) {  // (they go: where each is, and the camera's place)
        for (uint32_t i = 0; i < rd32(choice_demo + 0x3e0); i++) {
            uint64_t a = rd(rd(rd(choice_demo + 0x3d8) + 8ull * i) + 0x370), r = a ? rd(a + 0x160) : 0;
            const float *p = (const float *)(uintptr_t)(r + 0x190), *q = (const float *)(uintptr_t)(a + 0x844);
            if (r && *(uint8_t *)(uintptr_t)(a + 0x828)) LOG("[go] %d state %u %u: player %d %.0f %.0f %.0f (place %.0f %.0f %.0f) hidden %d\n", nw, rd32(choice_demo + 0x39c), rd32(choice_demo + 0x3a4), *(uint8_t *)(uintptr_t)(a + 0x840), p[0], p[1], p[2], q[0], q[1], q[2], *(uint8_t *)(uintptr_t)(a + 0x84) & 1);
        }
    }
    if (done || wait++ % 4) return;
    uint64_t demo = obj_ok(choice_demo) && rd32(choice_demo + 0x39c) == 4 && rd32(choice_demo + 0x3a4) == 1 && rd32(choice_demo + 0x3d0) ? choice_demo : 0;
    if (!demo) return;
    done = true;
    uint64_t in = ask(c, 0x700058bee0ull, demo, 0), scr = weak_get(c, demo + 0x3b8), loc = weak_get(c, demo + 0x3c0);
    LOG("[choice] %s %llx players %u shown %u selectors %u yoshis %u input %llx\n", class_of(demo), (unsigned long long)demo, rd32(demo + 0x3f8), rd32(demo + 0x418), rd32(demo + 0x3d0), rd32(demo + 0x3e0), (unsigned long long)in);
    for (int v = 0x10; in && v <= 0x80; v += 8) LOG("[choice] input +%x: %llx\n", v, (unsigned long long)rd(rd(in) + v));
    uint64_t sel = rd(rd(demo + 0x3c8));
    for (int v = 0x230; sel && v <= 0x288; v += 8) LOG("[choice] %s +%x: %llx\n", class_of(sel), v, (unsigned long long)rd(rd(sel) + v));
    LOG("[choice] screen %s, hands %u, +408 %u, +428 %u, +440 %u, locator %s +390 %s +3a0 %u\n", class_of(scr), rd32(scr + 0x3f8), rd32(scr + 0x410), rd32(scr + 0x430), rd32(scr + 0x448), class_of(loc), class_of(weak_get(c, loc + 0x390)), rd32(loc + 0x3a0));
    for (uint32_t i = 0; i < rd32(scr + 0x3f8); i++) {
        uint64_t h = weak_get(c, rd(scr + 0x3f0) + 8ull * i);
        LOG("[choice] hand %u: %s %s in %s (%s), labels %u\n", i, class_of(h), name_of(h), name_of(panel_of(h)), class_of(panel_of(h)), h ? rd32(h + 0x410) : 0);
        for (uint32_t k = 0; h && k < rd32(h + 0x410) && k < 8; k++) {
            uint64_t l = weak_get(c, rd(h + 0x408) + 16ull * k + 8);
            LOG("[choice]   label %u: %x %s %s\n", k, rd32(rd(h + 0x408) + 16ull * k), class_of(l), name_of(l));
        }
    }
    for (uint32_t i = 0; i < rd32(scr + 0x430); i++) { uint64_t h = weak_get(c, rd(scr + 0x428) + 8ull * i); LOG("[choice] cursor %u: %s %s in %s (%s)\n", i, class_of(h), name_of(h), name_of(panel_of(h)), class_of(panel_of(h))); }
    for (uint32_t i = 0; i < rd32(loc + 0x3a0); i++) {
        uint64_t a = weak_get(c, rd(loc + 0x398) + 8ull * i), r = a ? rd(a + 0x160) : 0;
        const float *p = (const float *)(uintptr_t)(r + 0x190);
        if (r) LOG("[choice] place %u: %.0f %.0f %.0f\n", i, p[0], p[1], p[2]);
    }
    for (uint32_t i = 0; i < rd32(demo + 0x3e0); i++) {
        uint64_t a = rd(rd(rd(demo + 0x3d8) + 8ull * i) + 0x370), r = a ? rd(a + 0x160) : 0;
        const float *p = (const float *)(uintptr_t)(r + 0x190);
        if (r) LOG("[choice] yoshi %u: %s %.0f %.0f %.0f\n", i, name_of(a), p[0], p[1], p[2]);
    }
    for (uint32_t i = 0; i < rd32(YP_OBJECTS + 0xc); i++) {
        uint64_t o = rd(rd(YP_OBJECTS) + 24ull * i);
        if (obj_ok(o) && scr && outer(outer(o)) == scr) LOG("[choice]   %s %s in %s\n", class_of(o), name_of(o), name_of(panel_of(o)));
    }
}
// Once a frame, on the game's thread: player 2's icon shows letters of the second set
// How many controllers the engine reads (a console variable of its, 4 as it starts: *limit; 0x7002cab184 leaves the others out). The
// game makes it 2 as it asks for the players' screen: chosen again in the pause menu of a level, players 3 and 4 who stayed were no
// longer read (seen 2026-12-27)
static void controllers_read(void) {
    const uint64_t limit = players_want > 2 ? rd(0x7007152c80ull) : 0;
    if (!limit || limit & 3 || rd32(limit) >= 4) return;
    LOG("[3p] the engine read %u controllers: 4\n", rd32(limit));
    *(uint32_t *)(uintptr_t)limit = 4;
}
void yoshi_players_frame(Cpu *c) {
    static uint64_t icon, text, seen;  // (the widget, its letter's text piece and what that had)
    static int wait;
    test_block(c);
    test_objects();
    test_widgets();
    test_show(c);
    test_refs();
    test_onto(c);
    test_players(c);
    controllers_read();
    scene_frame(c);
    test_costume(c);
    map_frame(c);
    screens_frame(c);
    where_frame(c);
    uint64_t w = input_p2_assigned() ? world() : 0, y = w ? player(c, w, 2) : 0, ctrl = y ? rd(y + YP_ICON_CTRL) : 0;
    uint32_t n = rd32(YP_OBJECTS + 0xc), index = obj_ok(ctrl) ? rd32(ctrl + YP_ICON_WIDGET) : n;
    uint64_t now = index && index < n ? rd(rd(YP_OBJECTS) + 24ull * index) : 0;
    if (!obj_ok(now) || strcmp(class_of(now), "TutorialButton_C")) { icon = text = 0; return; }
    if (now != icon || !text || !alive(text) || outer(outer(outer(outer(text)))) != now) {
        if (now == icon && wait-- > 0) return;
        icon = now, text = seen = 0, wait = 30;
        for (uint32_t i = 0; i < n && !text; i++) {
            uint64_t o = rd(rd(YP_OBJECTS) + 24ull * i);
            if (obj_ok(o) && !strcmp(name_of(o), "PadButtonText") && outer(outer(outer(outer(o)))) == now) text = o;
        }
        if (log_on()) LOG("[players] player 2's icon: %s\n", text ? "found" : "without its text");
        if (!text) return;
    }
    if (rd(text + 0x128) == seen) return;
    Cpu keep = *c;
    uint64_t t = second_set(c, text + 0x128);
    if (t) c->x[0] = text, c->x[1] = t, guest_call(c, YP_SET_TEXT);
    *c = keep;
    seen = rd(text + 0x128);
}

// ---------------------------------------------------------------- the help blocks
static uint64_t g_hit_block, g_open_block;
static int g_hit_player;
// Whose hit it is: by whom it was made is that player's controller (of what they threw too), else the one who made it
static int whose(Cpu *c, uint64_t block, uint64_t causer, uint64_t by) {
    for (int id = 1; id <= 2; id++) {
        uint64_t y = player(c, block, id);
        if (y && ((by && rd(y + YP_CONTROLLER) == by) || causer == y || outer(causer) == y)) return id;
    }
    return 0;
}
void yoshi_eggs_begin(void);
void yoshi_eggs_tick(Cpu *c, uint64_t machine);
static void actor_event(Cpu *c) {
    GuestFn orig = dispatch_lookup(YP_ACTOR_EVENT);
    uint64_t a = c->x[0], p = c->x[2];
    if (choice_players > 2 && strstr(class_of(a), "Yoshi")) choice_event(c, a);
    if (rd(a) == YP_BLOCK_VTABLE && p && strstr(name_of(c->x[1]), "damageReceiver")) {
        // (the component, the causer, the damage, by whom, its type)
        int id = whose(c, a, rd(p + 8), rd(p + 0x18));
        if (log_on()) LOG("[players] a help block hit by player %d (%s, %s): %s\n", id, name_of(rd(p + 8)), name_of(rd(p + 0x18)), name_of(c->x[1]));
        if (id) g_hit_block = a, g_hit_player = id;
    }
    static uint32_t machine;  // (the capsule machine's class, by its name: hle/yoshi_eggs.c)
    uint64_t k = rd(a + 0x10);
    uint32_t kind = rd32(k + 0x18);
    if (!machine && !strcmp(name_of(k), "GachaSymbol_C")) machine = kind;
    bool eggs = machine && kind == machine && !strcmp(name_of(c->x[1]), "ReceiveTick");
    if (machine && kind == machine && !strcmp(name_of(c->x[1]), "ReceiveBeginPlay")) yoshi_eggs_begin();
    orig(c);
    if (eggs) yoshi_eggs_tick(c, a);
}
static void block_tick(Cpu *c) {
    uint64_t a = c->x[0];
    dispatch_lookup(YP_BLOCK_TICK)(c);
    bool open = *(uint8_t *)(uintptr_t)(a + YP_BLOCK_OPEN);
    if (open && g_open_block != a) {
        g_open_block = a;
        int id = g_hit_block == a ? g_hit_player : 1;
        kbprompts_message_player(id);
        if (log_on()) LOG("[players] a message for player %d\n", id);
    } else if (!open && g_open_block == a) {
        g_open_block = 0;
        kbprompts_message_player(1);
        if (log_on()) LOG("[players] the message closed\n");
    }
}

void yoshi_players_boot(void) {
    g_kept = 0, g_hit_block = g_open_block = 0;  // ("Restart game": the texts went with the game's memory)
    kbprompts_message_player(1);
    hle_override(YP_ACTOR_EVENT, actor_event, "AActor::ProcessEvent");
    hle_override(YP_BLOCK_TICK, block_tick, "AMessageBoxBase::Tick");
    players_want = 0, players_in = 0, memset(scenes, 0, sizeof scenes);
    {   // (nothing of theirs is done while two play)
        hle_override(YP_DEATH_BEGINS, death_begins, "a Yoshi's death begins (3-4 players)");
        hle_override(YP_OTHER_ABOUT, other_about, "is another player about? (3-4 players)");
        hle_override(YP_OPENING_TICK, opening_tick, "the opening's choice of Yoshis (3-4 players)");
        choice_players = 0, choice_demo = 0;
        hle_override(YP_OPENING_ENDS, opening_ends, "the opening's choice ends (3-4 players)");
        hle_override(YP_MENU_PRESSED, menu_pressed, "the menus' input: pressed (3-4 players)");
        hle_override(YP_MENU_HELD, menu_held, "the menus' input: held (3-4 players)");
        hle_override(YP_MENU_LEFT, menu_left, "the menus' input: let go (3-4 players)");
        hle_override(YP_MENU_REPEAT, menu_repeat, "the menus' input: repeated (3-4 players)");
        hle_override(YP_PAUSE_TICK, pause_tick, "the pause menu's tick (3-4 players)");
        hle_override(YP_PAIR_TICK, pair_tick, "contact between two Yoshis (3-4 players)");
        hle_override(YP_EGG_BEGINS, egg_begins, "OnBeginWingEgg (3-4 players)");
        hle_override(mode_setup[0], setup_course, "course game mode: players' setup (3-4 players)");
        hle_override(mode_setup[1], setup_other, "game mode: players' setup (3-4 players)");
        hle_override(mode_setup[2], setup_base, "base game mode: players' setup (3-4 players)");
    }
}
