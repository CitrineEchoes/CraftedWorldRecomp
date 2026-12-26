// Yoshi's Crafted World with two players: the button icons of each one's own controller.
//
// In a level the game makes one icon widget a player ("press this to eat", over that player's Yoshi): each Yoshi's
// TutorialIconCtrlComponent has its own. Player 2's gets its letters from the icon font's second set, drawn for player 2's
// controller (nvn/yoshi_glyphs.c: the character + 0x1000, which the game has no text with).
// The help blocks' messages are one for both: the first set, drawn for the player who hit the block while it is open.
#include "../input_bind.h"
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
// The save has two players' choices of a Yoshi (24 bytes each: at +0x28, how many at +0x30): two more, each with the first
// Yoshi nobody else has. (yoshis: pointers at +0x28, how many at +0x30, an id at +0x28 in each)
static void test_choices(Cpu *c, uint64_t yoshis, uint64_t save) {
    uint32_t have = rd32(save + 0x30);
    LOG("[3p] %u Yoshis, %u choices in the save\n", rd32(yoshis + 0x30), have);
    if (!grow(c, save + 0x28, 24, 4)) return;
    uint64_t (*choice)[3] = (uint64_t (*)[3])(uintptr_t)rd(save + 0x28);
    for (uint32_t k = have; k < 4; k++) {
        for (uint32_t i = 0; i < rd32(yoshis + 0x30); i++) {
            uint64_t y = rd(rd(rd(yoshis + 0x28) + 8ull * i) + 0x28);
            bool used = false;
            for (uint32_t j = 0; j < k; j++) used |= choice[j][0] == y;
            if (!used) { choice[k][0] = y; break; }
        }
        LOG("[3p] player %u: Yoshi %llx (%llx %llx)\n", k + 1, (unsigned long long)choice[k][0], (unsigned long long)choice[k][1], (unsigned long long)choice[k][2]);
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
    players_in = 0;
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
    float f = 0.75f * (float)(many - 1 - 2 * which);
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
        uint64_t y = player(c, w, k + 1);  // (they all start at player 1's place, one inside another: apart)
        if (y && obj_ok(rd(y + 0x160))) {
            float at[3];
            memcpy(at, (void *)(uintptr_t)(rd(y + 0x160) + 0x15c), sizeof at);
            at[0] += 200.0f * (float)(k - 1), at[2] += 50;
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
static bool players_test(void) { return players_want > 2 || input_extra_wanted() || getenv("RECOMP_YOSHI_PLAYERS"); }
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
// "2 players" where the game asks how many (0x7000585288, tools/gen.py: that window's texts, by number; an FText at x8): the
// button that opens the players' screen, for 2 to 4 - its 2 becomes 2-4 in every language
#define PLAYERS_TEXTS 0x7004b42fc4ull  // (its cases, from there)
void yoshi_players_text(Cpu *c, GuestFn orig) {
    uint32_t which = (uint32_t)c->x[1];
    uint64_t to = c->x[8];
    orig(c);
    if (which > 3 || PLAYERS_TEXTS + (uint64_t)(int64_t)(int32_t)rd32(PLAYERS_TEXTS + 4 * which) != 0x7000585370ull) return;
    Cpu keep = *c;
    c->x[0] = to, guest_call(c, YP_TEXT_STRING);
    uint64_t str = c->x[0];
    static uint32_t s[96];
    uint32_t n = 0, len = str && rd(str) ? rd32(str + 8) : 0;
    bool done = false;
    for (uint32_t i = 0; i < len && n < 90; i++) {
        uint32_t ch = rd32(rd(str) + 4ull * i);
        s[n++] = ch;
        if (!done && (ch == '2' || ch == 0xff12)) s[n++] = ch == '2' ? '-' : 0xff0d, s[n++] = ch + 2, done = true;
    }
    static struct { uint64_t data; uint32_t num, max; } arg;
    static uint64_t text[3];
    if (done && len < 88) {
        arg.data = (uint64_t)(uintptr_t)s, arg.num = arg.max = n;
        c->x[0] = (uint64_t)(uintptr_t)&arg, c->x[8] = (uint64_t)(uintptr_t)text, guest_call(c, YP_STRING_TEXT);
        c->x[0] = to, c->x[1] = (uint64_t)(uintptr_t)text, guest_call(c, 0x7000b003e8ull);  // FText::operator=
    }
    *c = keep;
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
// and its place, set off by what puts them in a second row, as the camera first sees it
typedef struct { uint64_t demo, from[2], copy[2], aside; float off[2][3]; bool begun, placed, left; } SceneCopies;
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
        if (!s->placed && seen[0] && seen[1]) {
            float dx = b[0] - a[0], dy = b[1] - a[1], d = sqrtf(dx * dx + dy * dy);
            if (d > 1 && cam) {
                float w = d < 120 ? 120 : d > 260 ? 260 : d, ux = dx / d, uy = dy / d, px = -uy, py = ux;
                if (px * (a[0] - eye[0]) + py * (a[1] - eye[1]) < 0) px = -px, py = -py;  // (away from the camera)
                for (int k = 0; k < 2; k++) s->off[k][0] = px * 130 - ux * w / 2, s->off[k][1] = py * 130 - uy * w / 2, s->off[k][2] = 0;
                s->placed = true;
                LOG("[3p] the scene's Yoshis: %.0f %.0f %.0f, %.0f %.0f %.0f; seen from %.0f %.0f %.0f; off %.0f %.0f\n", a[0], a[1], a[2], b[0], b[1], b[2], eye[0], eye[1], eye[2], s->off[0][0], s->off[0][1]);
            }
        }
        for (int k = 0; k < 2 && s->copy[k]; k++) {
            uint64_t mesh = rd(s->copy[k] + 0x160);
            static _Alignas(16) float at[12];
            memcpy(at, (void *)(uintptr_t)(s->from[k] + 0x180), sizeof at);
            for (int v = 0; v < 3; v++) at[4 + v] += s->off[k][v];
            float ex = at[4] - eye[0], ey = at[5] - eye[1], ez = at[6] - eye[2], far = sqrtf(ex * ex + ey * ey + ez * ez);
            static int nlog;
            if (getenv("RECOMP_YOSHI_FAR") && nlog++ % 60 == 0) LOG("[far] %.0f\n", far);
            c->x[0] = mesh, c->x[1] = (uint64_t)(uintptr_t)at, c->x[2] = c->x[3] = 0, c->x[4] = 1;
            guest_call(c, 0x7001ef03d8ull);  // SetWorldTransform
            *c = keep;
            ask(c, rd(rd(s->copy[k]) + 0x2c0), s->copy[k], !(seen[k] && s->placed && far > SCENE_NEAR));  // SetActorHiddenInGame
        }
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
    for (int id = 3; id <= players_want && id <= 4; id++) {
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
static bool text_numbers(Cpu *c, uint64_t w, int *a, int *b) {  // ("10/20")
    Cpu keep = *c;
    c->x[0] = w + 0x128, guest_call(c, YP_TEXT_STRING);
    uint64_t str = c->x[0];
    *c = keep;
    char s[16] = { 0 };
    if (!str || !rd(str)) return false;
    for (uint32_t i = 0; i < rd32(str + 8) && i < 15; i++) s[i] = (char)rd32(rd(str) + 4ull * i);
    return sscanf(s, "%d/%d", a, b) == 2;
}
static int player_life(Cpu *c, int id) {
    uint64_t w = world(), state = w ? ask(c, 0x70000582a0ull, w, 0) : 0;
    return obj_ok(state) && rd32(state + 0x620) >= (uint32_t)id ? (int)rd32(rd(state + 0x618) + 8ull * (uint64_t)(id - 1)) : -1;
}
// The pause menu's Yoshis: an actor of its own (CourseUIPauseCapture_C) with a mesh for each of two (+0x378, +0x380) and what draws
// it on the menu (+0x388, +0x390). Players 3 and 4 get a mesh with the first's and the second's pose; the four stand in the room of
// two, as the arrows over them do
static struct { uint64_t cap, copy[2]; float was[2][3], put[2][3]; bool tried; } front;
static void front_ends(Cpu *c) {
    for (int k = 0; k < 2; k++)
        if (front.copy[k] && alive(front.copy[k]) && !strcmp(class_of(front.copy[k]), "SkeletalMeshActor")) ask(c, rd(rd(front.copy[k]) + 0x2c8), front.copy[k], 0);
    memset(&front, 0, sizeof front);
}
static void put_at(Cpu *c, uint64_t mesh, uint64_t like, const float *place) {
    static _Alignas(16) float at[12];
    memcpy(at, (void *)(uintptr_t)(like + 0x180), sizeof at), memcpy(at + 4, place, 12);
    Cpu keep = *c;
    c->x[0] = mesh, c->x[1] = (uint64_t)(uintptr_t)at, c->x[2] = c->x[3] = 0, c->x[4] = 1;
    guest_call(c, 0x7001ef03d8ull);  // SetWorldTransform
    *c = keep;
}
static void front_frame(Cpu *c) {
    if (!front.cap) return;
    if (!alive(front.cap) || strcmp(class_of(front.cap), "CourseUIPauseCapture_C")) { memset(&front, 0, sizeof front); return; }
    uint64_t mesh[2] = { rd(front.cap + 0x378), rd(front.cap + 0x380) };
    if (!obj_ok(mesh[0]) || !obj_ok(mesh[1]) || !obj_ok(rd(mesh[0] + 0x6b8)) || !obj_ok(rd(mesh[1] + 0x6b8)) || rd32(front.cap + 0x438) != 2) return;
    bool shown = scene_seen(c, mesh[0]) && scene_seen(c, mesh[1]);
    if (!front.copy[0]) {
        if (front.tried || !shown) return;
        front.tried = true;
        uint64_t kind = 0;
        for (uint32_t i = 0; i < rd32(YP_OBJECTS + 0xc) && !kind; i++) {
            uint64_t o = rd(rd(YP_OBJECTS) + 24ull * i);
            if (obj_ok(o) && !strcmp(name_of(o), "SkeletalMeshActor") && !strcmp(class_of(o), "Class")) kind = o;
        }
        if (!kind) return;
        for (int k = 0; k < 2; k++) {
            front.copy[k] = scene_copy(c, front.cap, mesh[k], kind, 0, k + 3);
            if (!front.copy[k]) return;
            for (int v = 0; v < 2; v++) ask(c, 0x7001ee1784ull, rd(front.cap + 0x388 + 8ull * (uint64_t)v), front.copy[k]);  // ShowOnlyActorComponents
        }
        LOG("[3p] the pause menu's Yoshis for players 3 and 4\n");
    }
    if (!front.copy[1] || !alive(front.copy[0]) || !alive(front.copy[1])) return;
    for (int k = 0; k < 2; k++) {
        const void *now = (void *)(uintptr_t)(mesh[k] + 0x190);
        if (memcmp(now, front.put[k], 12)) memcpy(front.was[k], now, 12);  // (the game has put it there)
    }
    for (int i = 0; i < 4; i++) {
        float at[3], f = -0.25f + 0.5f * (float)i;
        for (int v = 0; v < 3; v++) at[v] = front.was[0][v] + (front.was[1][v] - front.was[0][v]) * f;
        put_at(c, i < 2 ? mesh[i] : rd(front.copy[i - 2] + 0x160), mesh[i & 1], at);
        if (i < 2) memcpy(front.put[i], (void *)(uintptr_t)(mesh[i] + 0x190), 12);
        else ask(c, rd(rd(front.copy[i - 2]) + 0x2c0), front.copy[i - 2], !shown || i >= players_want);
    }
}
static void screens_find(Cpu *c) {
    static uint32_t face, heart, gone, gone_back, gone2, front_id, capture;
    if (!face) {
        face = name_id(c, "YoshiIcon_01"), heart = name_id(c, "HeartGp_01"), gone = name_id(c, "GameOverImage_00");
        gone_back = name_id(c, "GameOverImage_00_revival"), gone2 = name_id(c, "GameOverImage_02Gp"), front_id = name_id(c, "FrontPlayer_01"), capture = name_id(c, "CourseUIPauseCapture_C");
    }
    uint64_t list = rd(YP_OBJECTS);
    for (uint32_t i = 0; i < rd32(YP_OBJECTS + 0xc); i++) {
        uint64_t o = rd(list + 24ull * i);
        if (!obj_ok(o)) continue;
        uint32_t n = rd32(o + 0x18);
        if (n == capture && o != front.cap && !strcmp(class_of(o), "CourseUIPauseCapture_C") && !strcmp(name_of(outer(o)), "PersistentLevel")) front_ends(c), front.cap = o;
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
            if (!copied(o)) row_copies(c, o);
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
    if (players_want < 3) { copies_n = 0, memset(&front, 0, sizeof front); return; }
    int n = 0;
    for (int i = 0; i < copies_n; i++) {
        WidgetCopy *p = &copies[i];
        if (!alive(p->from) || !alive(p->copy)) continue;  // (gone with its screen)
        copies[n++] = *p;
    }
    copies_n = n;
    if (wait++ % 8 == 0) screens_find(c);
    front_frame(c);
    for (int i = 0; i < copies_n; i++) {
        WidgetCopy *p = &copies[i];
        if (memcmp((void *)(uintptr_t)(p->from + W_TRANSFORM), (void *)(uintptr_t)(p->copy + W_TRANSFORM), 0x1c)) {
            Cpu keep = *c;
            memcpy((void *)(uintptr_t)(p->copy + W_TRANSFORM), (void *)(uintptr_t)(p->from + W_TRANSFORM), 0x24);
            c->x[0] = p->copy, guest_call(c, 0x70019a265cull);
            *c = keep;
        }
        uint8_t v = *(uint8_t *)(uintptr_t)(p->from + W_VISIBILITY);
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
// As a level begins the game puts players 3 and 4 at one place, one inside the other: then in a row behind the first two, as
// far as those are from each other (no path left there: before the first), as they have stood there for half a second and while
// nobody has gone anywhere. A Yoshi walks along a path (its component +0x8b0: the path +0x138, how far along it +0x140), and
// goes back to its place on it if only moved
static int apart_wait;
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
    bool one = false;  // (two of them in one place, a later one among them)
    for (int k = 2; k < many; k++)
        for (int j = many > 3 ? 2 : 0; j < k; j++) one |= fabsf(at[k][0] - at[j][0]) <= 40 && fabsf(at[k][1] - at[j][1]) <= 40;
    if (!one || fabsf(at[0][0] - first[0]) > 1 || fabsf(at[1][0] - first[1]) > 1) {
        still = 0, first[0] = at[0][0], first[1] = at[1][0];
        return;
    }
    if (still++ < 30) return;
    still = 0;
    for (int k = 0; k < 2; k++) path[k] = rd(rd(y[k] + 0x8b0) + 0x138), memcpy(&far[k], (void *)(uintptr_t)(rd(y[k] + 0x8b0) + 0x140), 4);
    LOG("[3p] players 1 and 2 on %s, %s, %.0f and %.0f along it\n", obj_ok(path[0]) ? name_of(path[0]) : "-", obj_ok(path[1]) ? name_of(path[1]) : "-", far[0], far[1]);
    if (!obj_ok(path[0]) || path[0] != path[1] || fabsf(far[0] - far[1]) < 50) return;
    int before = 0;
    for (int k = 2; k < many; k++) {
        float f = (float)(k - 1) * 0.55f, d = far[1] + (far[1] - far[0]) * f;
        bool ahead = d < 20;  // (0.55: closer than the first two are, or player 4 begins off the screen in some levels)
        if (ahead) f = (float)++before, d = far[0] + (far[0] - far[1]) * f;
        float to[3];
        for (int v = 0; v < 3; v++) to[v] = ahead ? at[0][v] + (at[0][v] - at[1][v]) * f : at[1][v] + (at[1][v] - at[0][v]) * f;
        to[2] = (at[0][2] > at[1][2] ? at[0][2] : at[1][2]) + 5;
        Cpu keep = *c;
        for (int v = 0; v < 3; v++) c->v[v] = 0, memcpy(&c->v[v], &to[v], 4);
        c->x[0] = y[k], c->x[1] = c->x[2] = 0, c->x[3] = 1;
        guest_call(c, 0x7001cc6f90ull);
        *c = keep;
        c->x[0] = rd(y[k] + 0x8b0), c->x[1] = path[0], c->x[2] = 0, c->v[0] = 0, memcpy(&c->v[0], &d, 4);
        guest_call(c, 0x700049d944ull);
        *c = keep;
        LOG("[3p] player %d apart, at %.0f %.0f %.0f, %.0f along\n", k + 1, to[0], to[1], to[2], d);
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
            if (object_of("CourseGameMode")) LOG("[3p] %d: another level, %d players\n", n, players_want), add_players(c, players_want), scenes_find(), apart_wait = 700;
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
    was = where, was_w = w, was_kinds = kinds;
}
// Once a frame, on the game's thread: player 2's icon shows letters of the second set
void yoshi_players_frame(Cpu *c) {
    static uint64_t icon, text, seen;  // (the widget, its letter's text piece and what that had)
    static int wait;
    test_block(c);
    test_objects();
    test_widgets();
    test_show(c);
    test_refs();
    test_players(c);
    scene_frame(c);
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
static void actor_event(Cpu *c) {
    GuestFn orig = dispatch_lookup(YP_ACTOR_EVENT);
    uint64_t a = c->x[0], p = c->x[2];
    if (rd(a) == YP_BLOCK_VTABLE && p && strstr(name_of(c->x[1]), "damageReceiver")) {
        // (the component, the causer, the damage, by whom, its type)
        int id = whose(c, a, rd(p + 8), rd(p + 0x18));
        if (log_on()) LOG("[players] a help block hit by player %d (%s, %s): %s\n", id, name_of(rd(p + 8)), name_of(rd(p + 0x18)), name_of(c->x[1]));
        if (id) g_hit_block = a, g_hit_player = id;
    }
    orig(c);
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
        hle_override(YP_EGG_BEGINS, egg_begins, "OnBeginWingEgg (3-4 players)");
        hle_override(mode_setup[0], setup_course, "course game mode: players' setup (3-4 players)");
        hle_override(mode_setup[1], setup_other, "game mode: players' setup (3-4 players)");
        hle_override(mode_setup[2], setup_base, "base game mode: players' setup (3-4 players)");
    }
}
