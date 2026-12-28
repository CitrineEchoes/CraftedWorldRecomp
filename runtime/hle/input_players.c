// A separately assigned second controller. SDL access stays on the event thread;
// guest HID reads consume atomic samples and cannot steal player one's pad.
#include <SDL3/SDL.h>
#include <math.h>
#include <stdatomic.h>
#include <stdlib.h>
#include <string.h>
#include "../input_players.h"
#include "../input_family.h"
#include "../input_bind.h"
#include "../settings.h"
#include "../rt.h"

static SDL_Gamepad *p2;
static atomic_uint connected, requested;
static atomic_bool request_pending;
static atomic_bool assigned;
static atomic_int family;
static atomic_uint_fast64_t buttons;
static atomic_int axes[4];
static char reconnect_path[1024], reconnect_serial[256];
static SDL_GUID reconnect_guid;
static bool reconnect;
static atomic_uint rumble_low, rumble_high;
static atomic_bool rumble_pending;
// The controller player 2 would get if the game asks for two players and none is assigned (input.c
// ShowControllerSupport): the first connected one that isn't player 1's (nor a sensor-only device)
static atomic_uint candidate;
static atomic_int candidate_family;
// Which device is player 2's (owner 2026-12-10): settings.ini `p2_device`, chosen in the window the game's request for
// two players opens (ui/menu.mm menu_players_run; it was an Accessibility option).
// "auto": a controller that isn't player 1's; with only one controller, player 1 keeps what was used last - the
// keyboard and mouse or the controller - and player 2 gets the other. "keyboard": the keyboard and mouse, player 1 the
// controller. A controller: that one, also if it is the only one (player 1 the keyboard and mouse). One that isn't
// there: auto. Assigned when the game asks for a second player.
static atomic_bool auto_assigned;   // (by the game's request: not a test's nor the start page's own)
static char chosen[sizeof g_settings.p2_device];  // (the setting it was assigned by)
extern void input_p2_motion_reset(bool accel, bool gyro);
extern void input_p2_motion_event(const SDL_GamepadSensorEvent *e);
extern void input_p2_style_changed(void);
extern void input_p2_test_primary(uint32_t id);
extern uint64_t renderer_present_count(void);
static atomic_uint test_ids[6];  // (player 1's, player 2's; four more: RECOMP_P34_VIRTUAL)
bool input_p2_test_device(uint32_t id) {
    for (int i = 0; id && i < 6; i++) if (id == test_ids[i]) return true;
    return false;
}

// Players 3 and 4 (hle/yoshi_players.c): the devices they joined with on the players' screen (ui/menu.mm menu_players_run), theirs
// until that screen is confirmed again or the game is back to one player. One unplugged is waited for; the level keeps its Yoshi
typedef struct {
    SDL_Gamepad *pad; atomic_uint id; atomic_uint_fast64_t buttons; atomic_int axes[4]; atomic_uint low, high; atomic_bool shake;
    bool known; SDL_GUID guid; char path[1024], serial[256];  // (the controller, to know it again)
} Extra;
static Extra extra[2];
static atomic_int extra_level, extra_want;  // (how many of them the level has; how many joined)
static atomic_bool extra_pack;              // (a level begins: player 4's controller becomes player 3's if he has none)
static uint32_t take_ids[4];                // (input_players_take: the event thread gives them out)
static int take_n;
static atomic_bool take_pending;
bool input_extra_has(uint32_t id) { return id && (atomic_load(&extra[0].id) == id || atomic_load(&extra[1].id) == id); }
bool input_kbm_taken(void) { return input_p2_kbm() || input_extra_has(INPUT_P2_KBM); }
int input_extra_connected(void) { return (atomic_load(&extra[0].id) != 0) + (atomic_load(&extra[1].id) != 0); }
int input_extra_wanted(void) { return atomic_load(&assigned) ? atomic_load(&extra_want) : 0; }
int input_extra_missing(void) {
    int m = 0;
    for (int k = 0; k < input_extra_wanted(); k++) if (!atomic_load(&extra[k].id)) m |= 1 << k;
    return m;
}
bool input_extra_in_level(int player) { return player >= 2 && player < 2 + atomic_load(&extra_level); }
uint32_t input_extra_id(int player) { return player == 2 || player == 3 ? atomic_load(&extra[player - 2].id) : 0; }
int input_extra_begin(int most) {
    int n = input_extra_connected(), was = atomic_load(&extra_level);
    if (n > most) n = most;
    if (n < 0) n = 0;
    atomic_store(&extra_pack, true);
    atomic_store(&extra_level, n);
    if (n != was) input_p2_style_changed();
    return n;
}

// Opt-in gameplay fixture: process-local virtual pads, never a physical device.
// P2 moves at frames 4000-4300; disconnect/reconnect at 5500/5700.
static bool virtual_sensors(void *u, bool on) { (void)u, (void)on; return true; }
// (a virtual controller's motors: RECOMP_LOG_RUMBLE=1 logs them)
static bool SDLCALL test_rumble(void *ud, Uint16 low, Uint16 high) {
    if (getenv("RECOMP_LOG_RUMBLE")) LOG("[p34-test] controller %d's motors %.2f %.2f\n", (int)(intptr_t)ud + 1, low / 65535.0, high / 65535.0);
    return true;
}
static void test_frame(void) {
    static bool initialized, removed, restored;
    static SDL_Joystick *joystick;
    static SDL_VirtualJoystickDesc desc;
    static int enabled = -1;
    if (enabled < 0) enabled = getenv("RECOMP_P2_TEST") != NULL;
    // RECOMP_P2_VIRTUAL=1 (tests by hand, owner 2026-12-08): a virtual player 2, held still, for the game's two-player
    // modes - player 1 stays the player's own keyboard, mouse or controller
    static bool virtual_done;
    // (2: only there, unassigned - a controller for the p2_device setting to choose)
    if (!enabled && !virtual_done && getenv("RECOMP_P2_VIRTUAL") && atoi(getenv("RECOMP_P2_VIRTUAL"))) {
        virtual_done = true;
        SDL_INIT_INTERFACE(&desc);
        desc.type = SDL_JOYSTICK_TYPE_GAMEPAD;
        desc.vendor_id = 0x1209; desc.product_id = 3;
        desc.naxes = 6; desc.nbuttons = SDL_GAMEPAD_BUTTON_COUNT;
        desc.axis_mask = 0x3f; desc.button_mask = (1u << SDL_GAMEPAD_BUTTON_COUNT) - 1;
        desc.name = "Virtual player 2";
        static const SDL_VirtualJoystickSensorDesc sensors[2] = {{SDL_SENSOR_ACCEL, 200}, {SDL_SENSOR_GYRO, 200}};
        desc.nsensors = 2, desc.sensors = sensors;  // (RECOMP_P2_VIRTUAL_PUSH turns it too)
        desc.SetSensorsEnabled = virtual_sensors;
        test_ids[1] = SDL_AttachVirtualJoystick(&desc);
        joystick = test_ids[1] ? SDL_OpenJoystick(test_ids[1]) : NULL;
        if (test_ids[1] && atoi(getenv("RECOMP_P2_VIRTUAL")) == 1) input_p2_assign(test_ids[1]);
        LOG("[p2-test] virtual player 2: %u\n", (unsigned)test_ids[1]);
    }
    if (!enabled && virtual_done && joystick && getenv("RECOMP_P2_VIRTUAL_PRESS")) {
        // (RECOMP_P2_VIRTUAL_PRESS=<frame>:<SDL button's number>:<frames>,...: its buttons)
        long f = (long)renderer_present_count(), at, b, n;
        bool down[SDL_GAMEPAD_BUTTON_COUNT] = {0};
        for (const char *s = getenv("RECOMP_P2_VIRTUAL_PRESS"); s; s = strchr(s, ',') ? strchr(s, ',') + 1 : NULL)
            if (sscanf(s, "%ld:%ld:%ld", &at, &b, &n) == 3 && b >= 0 && b < SDL_GAMEPAD_BUTTON_COUNT && f >= at && f < at + n) down[b] = true;
        for (int i = 0; i < SDL_GAMEPAD_BUTTON_COUNT; i++) SDL_SetJoystickVirtualButton(joystick, i, down[i]);
    }
    if (!enabled && virtual_done && joystick && getenv("RECOMP_P2_VIRTUAL_PUSH")) {
        // (RECOMP_P2_VIRTUAL_PUSH=<from>: for 30 frames the virtual player 2 holds L2 / ZL, pushes its right stick right
        // and turns - the cursor's ways)
        uint64_t f = renderer_present_count(), at = strtoull(getenv("RECOMP_P2_VIRTUAL_PUSH"), NULL, 10);
        bool on = f >= at && f < at + 30;
        SDL_SetJoystickVirtualAxis(joystick, SDL_GAMEPAD_AXIS_LEFT_TRIGGER, on ? 32767 : 0);
        SDL_SetJoystickVirtualAxis(joystick, SDL_GAMEPAD_AXIS_RIGHTX, on ? 30000 : 0);
        // (and turns: its gyro, 1 rad/s about the vertical axis while pushed - still otherwise, lying flat)
        static const float accel[3] = {0, SDL_STANDARD_GRAVITY, 0};
        float gyro[3] = {0, on ? 1.0f : 0, 0};
        Uint64 ts = SDL_GetTicksNS();
        SDL_SendJoystickVirtualSensorData(joystick, SDL_SENSOR_ACCEL, ts, accel, 3);
        SDL_SendJoystickVirtualSensorData(joystick, SDL_SENSOR_GYRO, ts, gyro, 3);
    }
    {   // RECOMP_P34_VIRTUAL=<how many> (tests): that many more virtual controllers, as real ones to the program. Player 1 takes one;
        // those that players 3 and 4 get go right from picture 2300, with jumps (RECOMP_YOSHI_PAD=idle: held still).
        // ":<from>:<to>": the first of theirs (of two controllers: player 2's; RECOMP_P34_LAST: the last one's) is unplugged between those pictures. On the players' screen they press L and R
        // one after the other, while fewer than RECOMP_PLAYERS_AUTO=<n> have joined; with so many, all press A - player 1 last
        static int many = -1, from, to;
        static SDL_VirtualJoystickDesc d[4];
        static SDL_Joystick *open[4];
        static bool gone;
        if (many < 0) {
            many = 0;
            if (getenv("RECOMP_P34_VIRTUAL")) sscanf(getenv("RECOMP_P34_VIRTUAL"), "%d:%d:%d", &many, &from, &to);
            if (many > 4) many = 4;
            for (int i = 0; i < many; i++) {
                SDL_INIT_INTERFACE(&d[i]);
                d[i].type = SDL_JOYSTICK_TYPE_GAMEPAD, d[i].vendor_id = 0x1209, d[i].product_id = (Uint16)(0x10 + i);
                if (getenv("RECOMP_P34_KINDS")) {  // (a DualSense, a Pro Controller, an Xbox controller, a pair of Joy-Cons)
                    static const Uint16 kind[4][2] = {{0x054c, 0x0ce6}, {0x057e, 0x2009}, {0x045e, 0x0b12}, {0x057e, 0x2008}};
                    d[i].vendor_id = kind[i][0], d[i].product_id = kind[i][1];
                }
                d[i].naxes = 6, d[i].nbuttons = SDL_GAMEPAD_BUTTON_COUNT, d[i].axis_mask = 0x3f;
                d[i].button_mask = (1u << SDL_GAMEPAD_BUTTON_COUNT) - 1, d[i].name = "Virtual player";
                d[i].userdata = (void *)(intptr_t)i, d[i].Rumble = test_rumble;
                atomic_store(&test_ids[2 + i], SDL_AttachVirtualJoystick(&d[i]));
                open[i] = SDL_OpenJoystick(test_ids[2 + i]);
            }
        }
        long f = (long)renderer_present_count();
        extern int menu_players_joined(void);  // (0: that screen isn't there)
        static long joining, full;
        int joined = many ? menu_players_joined() : 0, most = 0;  // ("<n>:<m>:...": m the second time, and so on; the last from then on)
        static int times;
        static bool there;
        if (joined && !there) times++;
        there = joined;
        const char *how = getenv("RECOMP_PLAYERS_AUTO");
        for (int k = 1; how && k < times && strchr(how, ':'); k++) how = strchr(how, ':') + 1;
        if (how) most = atoi(how);
        if (!joined) joining = f;
        if (!joined || joined < most) full = f;
        for (int i = 0; i < many; i++) {
            bool ours = input_extra_has(test_ids[2 + i]);
            if ((getenv("RECOMP_P34_LAST") ? i == many - 1 : ours || (many == 2 && i == 1)) && !gone && from && f >= from) {
                gone = true;
                SDL_CloseJoystick(open[i]), open[i] = NULL;
                SDL_DetachVirtualJoystick(test_ids[2 + i]);
                atomic_store(&test_ids[2 + i], 0);
                LOG("[p34-test] a controller unplugged\n");
            } else if (gone && !open[i] && !test_ids[2 + i] && f >= to) {
                atomic_store(&test_ids[2 + i], SDL_AttachVirtualJoystick(&d[i]));
                open[i] = SDL_OpenJoystick(test_ids[2 + i]);
                LOG("[p34-test] plugged in again\n");
            }
            if (!open[i]) continue;
            if (getenv("RECOMP_P34_KEYS")) {  // (by hand, with three of them: the keyboard's 8, 9 and 0 are their A; on the players' screen, L + R to join)
                static const SDL_Scancode keys[4] = { SDL_SCANCODE_8, SDL_SCANCODE_9, SDL_SCANCODE_0, SDL_SCANCODE_7 };
                static bool in[4];
                bool down = SDL_GetKeyboardState(NULL)[keys[i]];
                if (!joined) in[i] = false;
                bool join = joined && !in[i];
                static bool was[4];
                if (was[i] && !down && join) in[i] = true;
                was[i] = down;
                SDL_SetJoystickVirtualButton(open[i], SDL_GAMEPAD_BUTTON_LEFT_SHOULDER, down && join);
                SDL_SetJoystickVirtualButton(open[i], SDL_GAMEPAD_BUTTON_RIGHT_SHOULDER, down && join);
                SDL_SetJoystickVirtualButton(open[i], SDL_GAMEPAD_BUTTON_EAST, down && !join);
                continue;
            }
            bool lr = joined && joined < most && f >= joining + 30 + 40 * i && f < joining + 42 + 40 * i;
            long since = f - full - (test_ids[2 + i] == input_primary_id() ? 60 : 20);
            // (RECOMP_P34_PRESS=<frame>:<which of them, from 0>:<SDL button's number>:<frames>,...: their buttons outside that screen)
            int press[SDL_GAMEPAD_BUTTON_COUNT] = {0};
            long at, pad, button, len;
            for (const char *t = getenv("RECOMP_P34_PRESS"); t; t = strchr(t, ',') ? strchr(t, ',') + 1 : NULL)
                if (sscanf(t, "%ld:%ld:%ld:%ld", &at, &pad, &button, &len) == 4 && pad == i && button >= 0 && button < SDL_GAMEPAD_BUTTON_COUNT) press[button] |= f >= at && f < at + len;
            if (getenv("RECOMP_P34_PRESS"))
                for (int k = 0; k < SDL_GAMEPAD_BUTTON_COUNT; k++) SDL_SetJoystickVirtualButton(open[i], k, press[k]);
            SDL_SetJoystickVirtualButton(open[i], SDL_GAMEPAD_BUTTON_SOUTH, press[SDL_GAMEPAD_BUTTON_SOUTH] || (joined && since >= 0 && since < 10));
            SDL_SetJoystickVirtualButton(open[i], SDL_GAMEPAD_BUTTON_LEFT_SHOULDER, lr);
            SDL_SetJoystickVirtualButton(open[i], SDL_GAMEPAD_BUTTON_RIGHT_SHOULDER, lr);
            const char *how = getenv("RECOMP_YOSHI_PAD");
            bool go = ours && f >= 2300 && (!how || strcmp(how, "idle"));
            SDL_SetJoystickVirtualAxis(open[i], SDL_GAMEPAD_AXIS_LEFTX, go ? 32767 : 0);
            SDL_SetJoystickVirtualButton(open[i], SDL_GAMEPAD_BUTTON_EAST, press[SDL_GAMEPAD_BUTTON_EAST] || (go && !how && f / 20 & 1));
        }
    }
    if (!enabled) return;
    if (!initialized) {
        initialized = true;
        SDL_INIT_INTERFACE(&desc);
        desc.type = SDL_JOYSTICK_TYPE_GAMEPAD;
        desc.vendor_id = 0x1209; desc.product_id = 1;
        desc.naxes = 6; desc.nbuttons = SDL_GAMEPAD_BUTTON_COUNT;
        desc.axis_mask = 0x3f; desc.button_mask = (1u << SDL_GAMEPAD_BUTTON_COUNT) - 1;
        desc.name = "Private test player 1";
        test_ids[0] = SDL_AttachVirtualJoystick(&desc);
        if (test_ids[0]) SDL_OpenGamepad(test_ids[0]);
        input_p2_test_primary(test_ids[0]);
        desc.product_id = 2; desc.name = "Private test player 2";
        test_ids[1] = SDL_AttachVirtualJoystick(&desc);
        joystick = SDL_OpenJoystick(test_ids[1]);
        input_p2_assign(test_ids[1]);
        LOG("[p2-test] virtual controllers %u/%u\n", (unsigned)test_ids[0], (unsigned)test_ids[1]);
    }
    uint64_t frame = renderer_present_count();
    if (!removed && frame >= 5500) {
        removed = true;
        if (joystick) SDL_CloseJoystick(joystick);
        joystick = NULL;
        SDL_DetachVirtualJoystick(test_ids[1]);
        LOG("[p2-test] secondary disconnected, primary %u\n", input_primary_id());
    }
    if (!restored && frame >= 5700) {
        restored = true;
        test_ids[1] = SDL_AttachVirtualJoystick(&desc);
        joystick = SDL_OpenJoystick(test_ids[1]);
        LOG("[p2-test] secondary reattached as %u, primary %u\n", (unsigned)test_ids[1], input_primary_id());
    }
    if (joystick) {
        bool camera_test = getenv("RECOMP_P2_CAMERA_TEST") != NULL;
        if (camera_test) {
            SDL_Gamepad *p1 = SDL_GetGamepadFromID(test_ids[0]);
            SDL_Joystick *main_stick = p1 ? SDL_GetGamepadJoystick(p1) : NULL;
            if (main_stick) SDL_SetJoystickVirtualAxis(main_stick, SDL_GAMEPAD_AXIS_RIGHTX,
                frame >= 4500 && frame < 4700 ? 20000 : frame >= 3800 && frame < 5000 ? 500 : 0);
            SDL_SetJoystickVirtualAxis(joystick, SDL_GAMEPAD_AXIS_RIGHTX,
                frame >= 4000 && frame < 4200 ? 24000 : frame >= 4500 && frame < 4700 ? -24000 : 0);
            SDL_SetJoystickVirtualAxis(joystick, SDL_GAMEPAD_AXIS_RIGHTY,
                frame >= 4300 && frame < 4400 ? -24000 : 0);
        }
        SDL_SetJoystickVirtualAxis(joystick, SDL_GAMEPAD_AXIS_LEFTX,
            !camera_test && ((frame >= 4000 && frame < 4300) || (frame >= 5800 && frame < 6000)) ? 24000 : 0);
        SDL_SetJoystickVirtualButton(joystick, SDL_GAMEPAD_BUTTON_EAST,
            (frame >= 4050 && frame < 4110) || (frame >= 5850 && frame < 5890));
    }
}

uint32_t input_p2_id(void) { return atomic_load(&connected); }
bool input_p2_kbm(void) { return atomic_load(&connected) == INPUT_P2_KBM; }
bool input_p2_assigned(void) { return atomic_load(&assigned); }
int input_p2_family(void) {
    static int forced = -2, later;
    if (forced == -2) {
        const char *test = getenv("RECOMP_P2_PAD_TYPE");
        forced = !test ? -1 : !strncmp(test, "playstation", 11) ? 2 : !strncmp(test, "xbox", 4) ? 1 : !strcmp(test, "keyboard") ? 3 : 0;
        if (test && (test = strchr(test, ':'))) later = atoi(test + 1);  // (":<frame>": the other of the two from there)
    }
    if (later && renderer_present_count() >= (uint64_t)later) forced = 3 - forced, later = 0;
    return forced < 0 ? atomic_load(&family) : forced;
}
void input_p2_assign(uint32_t id) { atomic_store(&requested, id); atomic_store(&request_pending, true); }

static void clear_sample(void) {
    atomic_store(&buttons, 0);
    
    atomic_store(&rumble_pending, false);
    for (int i = 0; i < 4; i++) atomic_store(&axes[i], 0);
}

static void disconnect(void) {
    atomic_store(&connected, 0);
    clear_sample();
    if (p2) { SDL_RumbleGamepad(p2, 0, 0, 0); SDL_CloseGamepad(p2); p2 = NULL; }
    input_p2_motion_reset(false, false);
    input_p2_style_changed();
}
static void connect_kbm(void) {
    clear_sample();
    atomic_store(&family, 3);
    atomic_store(&assigned, true);
    atomic_store(&connected, INPUT_P2_KBM);
    LOG("[p2] the keyboard and mouse are player 2's\n");
    input_p2_style_changed();
}
static int same_before(const SDL_JoystickID *ids, int i, SDL_GUID g) {  // (how many of the same model come before it)
    int k = 0;
    for (int j = 0; j < i; j++) {
        SDL_GUID o = SDL_GetGamepadGUIDForID(ids[j]);
        k += !memcmp(&o, &g, sizeof g);
    }
    return k;
}
void input_p2_pad_choice(uint32_t id, char *out, size_t n) {
    int count = 0;
    SDL_JoystickID *ids = SDL_GetGamepads(&count);
    snprintf(out, n, "auto");
    for (int i = 0; i < count; i++)
        if (ids[i] == id) {
            SDL_GUID g = SDL_GetGamepadGUIDForID(id);
            char s[40];
            SDL_GUIDToString(g, s, sizeof s);
            snprintf(out, n, "%s:%d", s, same_before(ids, i, g));
        }
    SDL_free(ids);
}
uint32_t input_p2_choice(const char *choice, bool *found) {
    extern bool input_kbm_last(void), input_touch_last(void);
    int n = 0;
    uint32_t primary = input_primary_id(), id = 0, other = 0;
    SDL_JoystickID *ids = SDL_GetGamepads(&n);
    if (!strcmp(choice, "keyboard")) id = n ? INPUT_P2_KBM : 0;
    else if (strcmp(choice, "auto"))
        for (int i = 0; i < n && !id; i++) {
            SDL_GUID g = SDL_GetGamepadGUIDForID(ids[i]);
            char s[40], full[60];
            SDL_GUIDToString(g, s, sizeof s);
            snprintf(full, sizeof full, "%s:%d", s, same_before(ids, i, g));
            if (!strcmp(full, choice)) id = ids[i];
        }
    if (found) *found = id != 0;
    for (int i = 0; i < n && !other; i++) if (ids[i] != primary && !input_extra_has(ids[i])) other = ids[i];
    if (!id) id = other ? other : n ? (input_kbm_last() && !input_touch_last() ? primary : INPUT_P2_KBM) : 0;
    SDL_free(ids);
    return id;
}
bool input_p2_takes_primary(void) {
    uint32_t id = atomic_load(&connected), p = input_primary_id();
    return id ? id != INPUT_P2_KBM && !p : p && atomic_load(&candidate) == p;
}

static void connect_pad(SDL_JoystickID id) {
    SDL_Gamepad *p = SDL_OpenGamepad(id);
    if (!p) return;
    p2 = p;
    atomic_store(&family, input_controller_family(p));
    clear_sample();
    reconnect_guid = SDL_GetGamepadGUIDForID(id);
    const char *path = SDL_GetGamepadPath(p), *serial = SDL_GetGamepadSerial(p);
    snprintf(reconnect_path, sizeof reconnect_path, "%s", path ? path : "");
    snprintf(reconnect_serial, sizeof reconnect_serial, "%s", serial ? serial : "");
    reconnect = true;
    atomic_store(&assigned, true);
    atomic_store(&connected, id);
    SDL_SetGamepadPlayerIndex(p, 1);
    LOG("[p2] controller assigned: %s (SDL %u)\n", SDL_GetGamepadName(p), id);
    bool a = SDL_GamepadHasSensor(p, SDL_SENSOR_ACCEL) && SDL_SetGamepadSensorEnabled(p, SDL_SENSOR_ACCEL, true);
    bool g = SDL_GamepadHasSensor(p, SDL_SENSOR_GYRO) && SDL_SetGamepadSensorEnabled(p, SDL_SENSOR_GYRO, true);
    input_p2_motion_reset(a, g);
    input_p2_style_changed();
}

static void read_from(SDL_Gamepad *p2, int player, atomic_uint_fast64_t *buttons, atomic_int *axes) {
    uint32_t host = 0;
    for (int i = 0; i < SDL_GAMEPAD_BUTTON_COUNT; i++)
        if (SDL_GetGamepadButton(p2, (SDL_GamepadButton)i)) host |= 1u << i;
    if (SDL_GetGamepadAxis(p2, SDL_GAMEPAD_AXIS_LEFT_TRIGGER) > 16000) host |= 1u << PADB_LTRIGGER;
    if (SDL_GetGamepadAxis(p2, SDL_GAMEPAD_AXIS_RIGHT_TRIGGER) > 16000) host |= 1u << PADB_RTRIGGER;
    uint64_t b = 0;
    for (int i = 0; i < BIND_PAD_COUNT; i++) {
        if (g_bind_pad[i] >= 0 && g_bind_pad[i] < PADB_HOST_COUNT && (host >> g_bind_pad[i] & 1)) b |= 1ull << i;
    }
    if (player == 1) {   // (Back and Start held back for the menu's shortcut: runtime/ui/menu.mm)
        extern uint64_t menu_middle_buttons(int player, uint64_t b, uint64_t back, uint64_t start);
        uint64_t back = 0, start = 0;
        for (int i = 0; i < BIND_PAD_COUNT; i++)
            back |= (uint64_t)(g_bind_pad[i] == SDL_GAMEPAD_BUTTON_BACK) << i,
            start |= (uint64_t)(g_bind_pad[i] == SDL_GAMEPAD_BUTTON_START) << i;
        b = menu_middle_buttons(1, b, back, start);
    }
    atomic_store(buttons, b);
    for (int pair = 0; pair < 2; pair++) {
        float x = SDL_GetGamepadAxis(p2, (SDL_GamepadAxis)(pair * 2)) / 32767.0f;
        float y = -SDL_GetGamepadAxis(p2, (SDL_GamepadAxis)(pair * 2 + 1)) / 32767.0f;
        stick_shape(&x, &y, pair == 1);
        atomic_store(&axes[pair * 2], (int)lroundf(fmaxf(-1, fminf(x, 1)) * 32767));
        atomic_store(&axes[pair * 2 + 1], (int)lroundf(fmaxf(-1, fminf(y, 1)) * 32767));
    }
}
static void read_pad(void) { if (p2) read_from(p2, 1, &buttons, axes); }

static void extra_leave(int k) {
    Extra *e = &extra[k];
    if (!atomic_load(&e->id)) return;
    LOG("[p2] player %d has no controller now\n", k + 3);
    bool kbm = atomic_load(&e->id) == INPUT_P2_KBM;
    atomic_store(&e->id, 0), atomic_store(&e->buttons, 0), atomic_store(&e->shake, false);
    for (int i = 0; i < 4; i++) atomic_store(&e->axes[i], 0);
    if (e->pad) SDL_RumbleGamepad(e->pad, 0, 0, 0), SDL_CloseGamepad(e->pad), e->pad = NULL;
    if (kbm) e->known = false;
}
static void extra_take(int k, uint32_t id) {
    Extra *e = &extra[k];
    if (id == INPUT_P2_KBM) {
        e->known = false, atomic_store(&e->id, id);
        LOG("[p2] the keyboard and mouse are player %d's\n", k + 3);
        return;
    }
    if (!(e->pad = SDL_OpenGamepad(id))) return;
    const char *path = SDL_GetGamepadPath(e->pad), *serial = SDL_GetGamepadSerial(e->pad);
    e->known = true, e->guid = SDL_GetGamepadGUIDForID(id);
    snprintf(e->path, sizeof e->path, "%s", path ? path : ""), snprintf(e->serial, sizeof e->serial, "%s", serial ? serial : "");
    atomic_store(&e->id, id);
    SDL_SetGamepadPlayerIndex(e->pad, k + 2);
    LOG("[p2] player %d's controller: %s (SDL %u)\n", k + 3, SDL_GetGamepadName(e->pad), id);
}
// The controller of a player 3 or 4 without one, back: the same one (its serial number, else its place), or the only one of its
// model that nobody has
static uint32_t extra_back(const Extra *e, uint32_t primary, uint32_t second) {
    int n = 0, alike = 0;
    uint32_t same = 0, other = 0;
    SDL_JoystickID *ids = SDL_GetGamepads(&n);
    for (int i = 0; i < n && !same; i++) {
        if (ids[i] == primary || ids[i] == second || input_extra_has(ids[i])) continue;
        SDL_GUID g = SDL_GetGamepadGUIDForID(ids[i]);
        if (memcmp(&g, &e->guid, sizeof g)) continue;
        SDL_Gamepad *p = SDL_GetGamepadFromID(ids[i]);
        const char *serial = p ? SDL_GetGamepadSerial(p) : NULL, *path = SDL_GetGamepadPathForID(ids[i]);
        if (e->serial[0] ? serial && !strcmp(serial, e->serial) : e->path[0] && path && !strcmp(path, e->path)) same = ids[i];
        alike++, other = ids[i];
    }
    SDL_free(ids);
    return same ? same : alike == 1 ? other : 0;
}
// A controller just plugged in that player 2, 3 or 4 is waiting for: not player 1's (input.c use_pad)
bool input_players_awaits(uint32_t id) {
    SDL_GUID g = SDL_GetGamepadGUIDForID(id);
    if (atomic_load(&assigned) && !atomic_load(&connected) && reconnect && !memcmp(&g, &reconnect_guid, sizeof g)) return true;
    for (int k = 0; k < input_extra_wanted(); k++)
        if (!atomic_load(&extra[k].id) && extra[k].known && !memcmp(&g, &extra[k].guid, sizeof g)) return true;
    return false;
}
static void extra_service(uint32_t primary) {
    static uint64_t last;
    uint32_t second = atomic_load(&connected);
    int most = input_extra_wanted();
    for (int k = 0; k < 2; k++) {
        uint32_t id = atomic_load(&extra[k].id);
        if (id && (k >= most || id == primary || id == second || (extra[k].pad && !SDL_GamepadConnected(extra[k].pad)))) extra_leave(k);
        if (k >= most) extra[k].known = false;
    }
    if (atomic_exchange(&extra_pack, false) && !atomic_load(&extra[0].id) && atomic_load(&extra[1].id)) {
        uint32_t id = atomic_load(&extra[1].id);
        Extra gone = extra[0];
        extra_leave(1), extra_take(0, id);
        extra[1].known = gone.known, extra[1].guid = gone.guid;  // (the one that is missing: player 4's if it comes back)
        memcpy(extra[1].path, gone.path, sizeof gone.path), memcpy(extra[1].serial, gone.serial, sizeof gone.serial);
    }
    uint64_t now = plat_now_ns();
    if (now - last > 250000000ull) {  // (who has none: 4 times a second)
        last = now;
        for (int k = 0; k < most; k++) {
            uint32_t id = !atomic_load(&extra[k].id) && extra[k].known ? extra_back(&extra[k], primary, second) : 0;
            if (id) extra_take(k, id);
        }
    }
    for (int k = 0; k < 2; k++) {
        if (!extra[k].pad) continue;
        read_from(extra[k].pad, k + 2, &extra[k].buttons, extra[k].axes);
        if (atomic_exchange(&extra[k].shake, false))
            SDL_RumbleGamepad(extra[k].pad, (Uint16)atomic_load(&extra[k].low), (Uint16)atomic_load(&extra[k].high), 250);
    }
}
// The players' screen confirmed: each one's device, player 1's first
static void take_all(void) {
    for (int k = 0; k < 2; k++) extra_leave(k), extra[k].known = false;
    atomic_store(&assigned, false);
    reconnect = false;
    disconnect();
    for (int k = 2; k < take_n; k++) {
        if (take_ids[k] != INPUT_P2_KBM) input_primary_leave(take_ids[k]);
        extra_take(k - 2, take_ids[k]);
    }
    if (take_ids[1] == INPUT_P2_KBM) connect_kbm();
    else {
        // (player 1 letting it go takes the next free one: not one that is about to be another's - those are taken already)
        input_primary_leave(take_ids[1]);
        connect_pad(take_ids[1]);
    }
    if (take_ids[0] != INPUT_P2_KBM) input_p2_test_primary(take_ids[0]);
    atomic_store(&extra_want, take_n - 2);
    atomic_store(&auto_assigned, true);
}

void input_p2_service(uint32_t primary) {
    test_frame();
    {   // (the candidate, at most 4 times a second)
        static uint64_t last;
        uint64_t now = plat_now_ns();
        if (now - last > 250000000ull) {
            last = now;
            uint32_t cand = atomic_load(&assigned) ? 0 : input_p2_choice(g_settings.p2_device, NULL);
            if (cand != atomic_load(&candidate))
                atomic_store(&candidate_family, cand == INPUT_P2_KBM ? 3 : cand ? input_family_of_id(cand) : 0);
            atomic_store(&candidate, cand);
            // (another device chosen meanwhile)
            if (atomic_load(&auto_assigned) && !atomic_load(&request_pending)) {
                if (strcmp(chosen, g_settings.p2_device)) {
                    uint32_t id = input_p2_choice(g_settings.p2_device, NULL);
                    snprintf(chosen, sizeof chosen, "%s", g_settings.p2_device);
                    if (id && id != atomic_load(&connected)) input_p2_assign(id);
                }
            }
        }
    }
    if (atomic_load(&take_pending)) {
        take_all();
        primary = input_primary_id();
        atomic_store(&take_pending, false);
    }
    if (atomic_exchange(&request_pending, false)) {
        uint32_t id = atomic_load(&requested);
        atomic_store(&assigned, false);
        reconnect = false;
        disconnect();
        if (id == INPUT_P2_KBM) { input_primary_fill(); connect_kbm(); }
        else if (id) { input_primary_leave(id); connect_pad(id); }
        else input_primary_fill();
        primary = input_primary_id();
    }
    if (p2 && !SDL_GamepadConnected(p2)) disconnect();
    if (!p2 && reconnect) {
        int n = 0;
        SDL_JoystickID *ids = SDL_GetGamepads(&n);
        SDL_JoystickID match = 0;
        for (int i = 0; i < n; i++) {
            if (ids[i] == primary) continue;
            SDL_GUID guid = SDL_GetGamepadGUIDForID(ids[i]);
            if (memcmp(&guid, &reconnect_guid, sizeof guid)) continue;
            SDL_Gamepad *p = SDL_GetGamepadFromID(ids[i]);
            const char *serial = p ? SDL_GetGamepadSerial(p) : NULL;
            const char *path = SDL_GetGamepadPathForID(ids[i]);
            if (reconnect_serial[0] ? (!serial || strcmp(serial, reconnect_serial)) :
                (reconnect_path[0] && (!path || strcmp(path, reconnect_path)))) continue;
            if (match) { match = 0; break; } // ambiguous: let the player choose again
            match = ids[i];
        }
        SDL_free(ids);
        if (match) connect_pad(match);
    }
    read_pad();
    if (p2 && atomic_exchange(&rumble_pending, false))
        SDL_RumbleGamepad(p2, (Uint16)atomic_load(&rumble_low), (Uint16)atomic_load(&rumble_high), 250);
    extra_service(input_primary_id());
}

// The game asks for one player again (input.c ShowControllerSupport): player 1 has every device, unless player 2 was a
// test's or the start page's
void input_p2_give_back(void) {
    if (!atomic_exchange(&auto_assigned, false)) return;
    LOG("[p2] the game is back to one player\n");
    atomic_store(&extra_want, 0);
    input_p2_assign(0);
}
uint32_t input_p2_candidate(void) { return atomic_load(&candidate); }
// The game asks for a second player (input.c ShowControllerSupport): the devices of those who joined on the players' screen,
// player 1's first (2 to 4). Until the event thread has given them out: input_players_taking
void input_players_take(const uint32_t *ids, int n) {
    if (n < 2 || n > 4) return;
    if (ids[1] == INPUT_P2_KBM) snprintf(g_settings.p2_device, sizeof g_settings.p2_device, "keyboard");
    else input_p2_pad_choice(ids[1], g_settings.p2_device, sizeof g_settings.p2_device);
    snprintf(chosen, sizeof chosen, "%s", g_settings.p2_device);
    memcpy(take_ids, ids, (size_t)n * sizeof *ids), take_n = n;
    atomic_store(&take_pending, true);
}
bool input_players_taking(void) { return atomic_load(&take_pending); }
bool input_players_joined(void) { return atomic_load(&auto_assigned); }  // (player 2 came by that screen)
// A finger is on player 2's touchpad, or was a moment ago (input.c touchpad_owns_mouse)
static atomic_uint_fast64_t tp_touch_ns;
bool input_p2_touching(void) { return plat_now_ns() - atomic_load(&tp_touch_ns) < 250000000ull; }
int input_p2_candidate_family(void) { return atomic_load(&candidate_family); }

bool input_p2_event(const SDL_Event *e) {
    // (players 3 and 4's: read once a pass, never player 1's)
    if (((e->type == SDL_EVENT_GAMEPAD_BUTTON_DOWN || e->type == SDL_EVENT_GAMEPAD_BUTTON_UP) && input_extra_has(e->gbutton.which)) ||
        (e->type == SDL_EVENT_GAMEPAD_AXIS_MOTION && input_extra_has(e->gaxis.which)) ||
        (e->type == SDL_EVENT_GAMEPAD_SENSOR_UPDATE && input_extra_has(e->gsensor.which)) ||
        (e->type >= SDL_EVENT_GAMEPAD_TOUCHPAD_DOWN && e->type <= SDL_EVENT_GAMEPAD_TOUCHPAD_UP && input_extra_has(e->gtouchpad.which))) return true;
    uint32_t id = atomic_load(&connected);
    if (!id) return false;
    if (e->type == SDL_EVENT_GAMEPAD_SENSOR_UPDATE && e->gsensor.which == id) { input_p2_motion_event(&e->gsensor); return true; }
    if ((e->type == SDL_EVENT_GAMEPAD_TOUCHPAD_DOWN || e->type == SDL_EVENT_GAMEPAD_TOUCHPAD_MOTION ||
         e->type == SDL_EVENT_GAMEPAD_TOUCHPAD_UP) && e->gtouchpad.which == id) {
        atomic_store(&tp_touch_ns, plat_now_ns());
        return true;
    }
    bool ours = (e->type == SDL_EVENT_GAMEPAD_BUTTON_DOWN || e->type == SDL_EVENT_GAMEPAD_BUTTON_UP) ? e->gbutton.which == id :
                e->type == SDL_EVENT_GAMEPAD_AXIS_MOTION ? e->gaxis.which == id : false;
    if (ours) read_pad();
    return ours;
}


uint64_t input_p2_buttons_now(void) {  // (its game buttons held)
    extern uint64_t input_kbm_buttons(void);
    if (input_p2_kbm()) return input_kbm_buttons();
    return !input_p2_id() ? 0 : atomic_load(&buttons);
}
static void write_state(uint8_t *s, uint64_t b, const int ax[4]) {
    memcpy(s + 16, ax, 4 * sizeof *ax);
    // nn::hid direction bits are L: left/up/right/down, R: left/up/right/down.
    for (int pair = 0; pair < 2; pair++) {
        int x = ax[pair * 2], y = ax[pair * 2 + 1];
        if (x < -16000) b |= 1ull << (16 + pair * 4);
        if (y > 16000) b |= 1ull << (17 + pair * 4);
        if (x > 16000) b |= 1ull << (18 + pair * 4);
        if (y < -16000) b |= 1ull << (19 + pair * 4);
    }
    memcpy(s + 8, &b, 8);
    uint32_t attr = 1;
    memcpy(s + 32, &attr, 4);
}
bool input_extra_state(int player, void *state, bool menu) { return input_extra_in_level(player) && input_extra_read(player, state, menu); }
bool input_extra_read(int player, void *state, bool menu) {  // (in a level or not)
    if (player != 2 && player != 3) return false;
    const Extra *e = &extra[player - 2];
    int ax[4];
    uint64_t b = menu ? 0 : atomic_load(&e->buttons);
    for (int i = 0; i < 4; i++) ax[i] = menu ? 0 : atomic_load(&e->axes[i]);
    if (atomic_load(&e->id) == INPUT_P2_KBM) {
        extern uint64_t input_kbm_buttons(void);
        extern void input_kbm_sticks(int32_t v[4], bool menu);
        b = menu ? 0 : input_kbm_buttons();
        input_kbm_sticks(ax, menu);
    }
    write_state(state, b, ax);  // (unplugged: held still)
    return true;
}
void input_extra_rumble(int player, float low, float high) {
    if (player != 2 && player != 3) return;
    Extra *e = &extra[player - 2];
    atomic_store(&e->low, (unsigned)lroundf(fminf(fmaxf(low, 0), 1) * 65535));
    atomic_store(&e->high, (unsigned)lroundf(fminf(fmaxf(high, 0), 1) * 65535));
    atomic_store(&e->shake, true);
}
bool input_p2_state(void *state, bool menu) {
    if (!input_p2_id()) return false;
    uint8_t *s = state;
    uint64_t b = menu ? 0 : atomic_load(&buttons);
    int ax[4];
    for (int i = 0; i < 4; i++) ax[i] = menu ? 0 : atomic_load(&axes[i]);
    if (input_p2_kbm()) {
        extern uint64_t input_kbm_buttons(void);
        extern void input_kbm_sticks(int32_t v[4], bool menu);
        b = menu ? 0 : input_kbm_buttons();
        input_kbm_sticks(ax, menu);
    }
    write_state(s, b, ax);
    memcpy(&b, s + 8, 8);
    if (getenv("RECOMP_P2_TRACE")) {
        static uint64_t last;
        if (b != last) LOG("[p2] HID buttons %#llx, left %d %d, menu %d\n", (unsigned long long)b,
            ax[0], ax[1], menu);
        last = b;
    }
    return true;
}

void input_p2_rumble(float low, float high) {
    atomic_store(&rumble_low, (unsigned)lroundf(fminf(fmaxf(low, 0), 1) * 65535));
    atomic_store(&rumble_high, (unsigned)lroundf(fminf(fmaxf(high, 0), 1) * 65535));
    atomic_store(&rumble_pending, true);
}
