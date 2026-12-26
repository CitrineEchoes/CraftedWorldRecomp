// The game's HD rumble on a DualSense's voice-coil actuators, through RenHDrum (github.com/trzz1214/RenHDrum, MIT OR
// Apache-2.0; tools/fetch_renhdrum.sh puts the author's release library next to the program; header and licences in
// third_party/renhdrum). The library turns the Switch's vibration values - each side's low and high band, amplitude
// and frequency, as the game sends them (input.c input_vibration) - into the actuators' waveform, much as a Joy-Con
// plays them, where SDL's rumble has only two plain motors. Each of the four players' DualSense its own (slots).
// Loaded at run time: without the library, a version of another ABI or another controller, the vibration is SDL's.
// - Bluetooth: a thread of its own sends the library's HID output report 0x32 (motors only) every 10.67 ms
//   (RENHDRUM_DS5_BT_PERIOD_NS) to the controller's HID path (SDL_GetGamepadPath, SDL_hid_open_path), while it
//   vibrates and 2 s after.
// - USB: the controller's own 4-channel 48 kHz audio device (channels 2 and 3 are the actuators), fed by the library
//   from SDL's audio thread; looked for again every 2 s while it hasn't appeared (it comes up after the HID device).
// Strength: Controls > Vibration strength
// (the library's volume); Vibration off sends nothing. SDL's rumble is stopped on the controller while the library
// drives it. RECOMP_RENHDRUM=0 turns it off; RECOMP_LOG_RUMBLE=1 logs what it does.
// An Xbox controller, any player's: the library's Xbox translation instead of SDL's plain rumble - xbox_*.
#include <SDL3/SDL.h>
#include <math.h>
#include <stdatomic.h>
#include <stdlib.h>
#include <string.h>

#include "../../third_party/renhdrum/renhdrum.h"
#include "../rt.h"
#include "../settings.h"

#include "../input_players.h"

static struct {
    uint32_t (*version)(void);
    RenHdcDualSenseDsp *(*create)(int32_t volume_percent, bool crisp_notes);
    void (*destroy)(RenHdcDualSenseDsp *dsp);
    int32_t (*half_target)(RenHdcDualSenseDsp *dsp, bool is_right, float al, float fl, float ah, float fh);
    int32_t (*speaker)(RenHdcDualSenseDsp *dsp, int32_t percent);
    int32_t (*fill)(RenHdcDualSenseDsp *dsp, float *out_interleaved_4ch, size_t frame_count);
    int32_t (*bt_report)(RenHdcDualSenseDsp *dsp, uint8_t buffer_length, uint8_t *out_report142);
    RenHdcXboxRumble *(*xb_create_motors)(bool is_bluetooth, int32_t motors);  // (0.8.0)
    void (*xb_destroy)(RenHdcXboxRumble *x);
    int32_t (*xb_push)(RenHdcXboxRumble *x, int64_t now_us, bool is_right, float al, float fl, float ah, float fh);
    int32_t (*xb_tick)(RenHdcXboxRumble *x, int64_t now_us, uint16_t *out_motors4);
    int32_t (*xb_resend)(RenHdcXboxRumble *x);
} rh;
static int loaded = -1;  // (-1 not tried yet, 0 missing, 1 loaded)

// One per player: each DualSense its own HD rumble
enum { PLAYERS = 4 };
static SDL_Mutex *lock;               // (the DSPs: created / destroyed on the event thread, fed by the game's, read by the
                                      //  Bluetooth threads or the audio callbacks)
typedef struct {
    RenHdcDualSenseDsp *dsp;
    _Atomic uint32_t id;              // the controller it drives (0: none): input_vibration skips SDL's rumble
    int volume;                       // (the DSP's volume)
    bool wired;
    SDL_hid_device *hid;              // Bluetooth: the controller's HID device, and the thread writing to it
    SDL_Thread *bt_thread;
    _Atomic bool bt_stop;
    _Atomic uint64_t last_active_ns;  // (the last value with an amplitude: Bluetooth sends 2 s after it)
    SDL_AudioStream *stream;          // USB: the controller's audio device
    SDL_AudioDeviceID audio_dev;
    uint64_t audio_tried_ns;
    uint32_t tried;                   // (a controller it didn't open: not again until another is that player's)
    uint32_t mic_id;                  // (the microphone muted: once per controller)
    uint64_t mic_ns;
} Slot;
static Slot slots[PLAYERS];
static int log_on = -1;

static bool load(void) {
    if (loaded >= 0) return loaded;
    loaded = 0;
    const char *e = getenv("RECOMP_RENHDRUM");
    if (e && !atoi(e)) return false;
#ifdef _WIN32
    const char *name = "renhdrum.dll";
#else
    const char *name = "librenhdrum.so";
#endif
    char path[1024];
    const char *base = SDL_GetBasePath();
    SDL_snprintf(path, sizeof path, "%s%s", base ? base : "", name);
    SDL_SharedObject *so = SDL_LoadObject(path);
    if (!so) {  // (a development build: where tools/fetch_renhdrum.sh puts it)
        SDL_snprintf(path, sizeof path, "%srenhdrum/%s", base ? base : "", name);
        so = SDL_LoadObject(path);
    }
    if (!so) { LOG("[rumble] RenHDrum: no %s (the controllers' rumble is SDL's)\n", name); return false; }
#define SYM(f, n) (*(void **)&rh.f = (void *)SDL_LoadFunction(so, n))
    SYM(version, "renhdrum_version");
    SYM(create, "renhdrum_dualsense_dsp_create");
    SYM(destroy, "renhdrum_dualsense_dsp_destroy");
    SYM(half_target, "renhdrum_dualsense_dsp_set_half_target");
    SYM(speaker, "renhdrum_dualsense_dsp_set_speaker");
    SYM(fill, "renhdrum_dualsense_dsp_fill_f32");
    SYM(bt_report, "renhdrum_dualsense_dsp_build_bt_report");
    SYM(xb_create_motors, "renhdrum_xbox_rumble_create_motors");
    SYM(xb_destroy, "renhdrum_xbox_rumble_destroy");
    SYM(xb_push, "renhdrum_xbox_rumble_push_half_sample");
    SYM(xb_tick, "renhdrum_xbox_rumble_tick");
    SYM(xb_resend, "renhdrum_xbox_rumble_resend");
#undef SYM
    uint32_t v = rh.version ? rh.version() : 0;
    if (!rh.create || !rh.destroy || !rh.half_target || !rh.speaker || !rh.fill || !rh.bt_report || !RENHDRUM_ABI_COMPATIBLE(v)) {
        LOG("[rumble] RenHDrum %u.%u.%u: not usable (this program was built for %u.%u.x)\n", v >> 16, (v >> 8) & 0xff,
            v & 0xff, RENHDRUM_VERSION >> 16, (RENHDRUM_VERSION >> 8) & 0xff);
        SDL_UnloadObject(so);
        return false;
    }
    lock = SDL_CreateMutex();
    LOG("[rumble] RenHDrum %u.%u.%u loaded\n", v >> 16, (v >> 8) & 0xff, v & 0xff);
    return loaded = 1;
}

static bool rumble_on(int k) {  // (that player's Vibration)
    return (const bool[PLAYERS]){g_settings.rumble, g_settings.p2_rumble, g_settings.p3_rumble, g_settings.p4_rumble}[k];
}
static int strength(int k) {  // (that player's Vibration strength)
    int r = (const int[PLAYERS]){g_settings.rumble_strength, g_settings.p2_rumble_strength, g_settings.p3_rumble_strength,
                                 g_settings.p4_rumble_strength}[k];
    int s = r > 0 && r <= 100 ? r : 100;
    return s < 10 ? 10 : s;
}

// Bluetooth: one report every RENHDRUM_DS5_BT_PERIOD_NS while it vibrates and 2 s after; on a failed write, a short
// wait and on (the controller gone: the event thread stops this)
static int SDLCALL bt_main(void *arg) {
    Slot *sl = arg;
    uint8_t rep[RENHDRUM_DS5_BT_REPORT_SIZE];
    uint64_t next = SDL_GetTicksNS();
    unsigned fails = 0;
    while (!atomic_load(&sl->bt_stop)) {
        uint64_t now = SDL_GetTicksNS();
        if (now < next) SDL_DelayPrecise(next - now);
        next += RENHDRUM_DS5_BT_PERIOD_NS;
        if (SDL_GetTicksNS() > next + 50000000ull) next = SDL_GetTicksNS();  // (fell behind: from now on)
        if (plat_now_ns() - atomic_load(&sl->last_active_ns) > 2000000000ull) continue;  // (quiet: the radio stays idle)
        SDL_LockMutex(lock);
        int32_t r = !sl->dsp ? -1 : rh.bt_report(sl->dsp, RENHDRUM_DS5_BT_BUFFER_LENGTH_DEFAULT, rep);
        SDL_UnlockMutex(lock);
        if (r < 0) continue;
        if (SDL_hid_write(sl->hid, rep, sizeof rep) < 0) {
            if (fails++ % 200 == 0) LOG("[rumble] RenHDrum: the Bluetooth write failed (%s)\n", SDL_GetError());
            SDL_Delay(100);
        } else fails = 0;
    }
    return 0;
}

// USB: SDL's audio thread asks for frames: the library's (silence on an error)
static void SDLCALL audio_cb(void *ud, SDL_AudioStream *s, int additional, int total) {
    Slot *sl = ud;
    (void)total;
    float chunk[256 * 4];
    int frames = additional / (int)(4 * sizeof(float));
    while (frames > 0) {
        int n = frames < 256 ? frames : 256;
        SDL_LockMutex(lock);
        if (!sl->dsp || rh.fill(sl->dsp, chunk, (size_t)n) < 0) memset(chunk, 0, sizeof chunk);
        SDL_UnlockMutex(lock);
        SDL_PutAudioStreamData(s, chunk, n * (int)(4 * sizeof(float)));
        frames -= n;
    }
}
// (renhdrum_frame gives only one DualSense on USB the HD rumble)
static bool audio_open(Slot *sl) {
    int n = 0;
    SDL_AudioDeviceID *ids = SDL_GetAudioPlaybackDevices(&n), dev = 0;
    for (int i = 0; ids && i < n && !dev; i++) {
        const char *name = SDL_GetAudioDeviceName(ids[i]);
        SDL_AudioSpec spec;
        if (name && (strstr(name, "DualSense") || strstr(name, "Wireless Controller")) &&
            SDL_GetAudioDeviceFormat(ids[i], &spec, NULL) && spec.channels >= 4)
            dev = ids[i];
    }
    SDL_free(ids);
    if (!dev) return false;
    SDL_AudioSpec want = {SDL_AUDIO_F32, 4, 48000};
    sl->stream = SDL_OpenAudioDeviceStream(dev, &want, audio_cb, sl);
    if (!sl->stream) { LOG("[rumble] RenHDrum: the controller's audio device didn't open (%s)\n", SDL_GetError()); return false; }
    sl->audio_dev = dev;
    SDL_ResumeAudioStreamDevice(sl->stream);
    LOG("[rumble] RenHDrum: player %d's DualSense's actuators through its audio device (USB)\n", (int)(sl - slots) + 1);
    return true;
}

static void stop(int k) {
    Slot *sl = &slots[k];
    uint32_t id = atomic_exchange(&sl->id, 0);
    if (sl->bt_thread) { atomic_store(&sl->bt_stop, true); SDL_WaitThread(sl->bt_thread, NULL); sl->bt_thread = NULL; }
    if (sl->hid) { SDL_hid_close(sl->hid); sl->hid = NULL; }
    if (sl->stream) { SDL_DestroyAudioStream(sl->stream); sl->stream = NULL; }
    sl->audio_dev = 0;
    if (sl->dsp) { SDL_LockMutex(lock); rh.destroy(sl->dsp); sl->dsp = NULL; SDL_UnlockMutex(lock); }
    sl->mic_ns = 0;
    if (id) LOG("[rumble] RenHDrum: off for player %d's controller\n", k + 1);
}

static void start(int k, SDL_Gamepad *p) {
    Slot *sl = &slots[k];
    sl->wired = SDL_GetGamepadConnectionState(p) == SDL_JOYSTICK_CONNECTION_WIRED;
    sl->volume = strength(k);
    RenHdcDualSenseDsp *d = rh.create(sl->volume, sl->wired);  // (the guide: crisp notes on USB, off over Bluetooth)
    if (!d) return;
    rh.speaker(d, 0);  // (as on the Switch: no sound from the controller's speaker)
    SDL_LockMutex(lock);
    sl->dsp = d;
    SDL_UnlockMutex(lock);
    uint32_t id = SDL_GetGamepadID(p);
    if (sl->wired) {
        sl->audio_tried_ns = plat_now_ns();
        if (!audio_open(sl)) LOG("[rumble] RenHDrum: player %d's DualSense (USB) has no audio device yet: looked for again every 2 s\n", k + 1);
    } else {
        const char *path = SDL_GetGamepadPath(p);
        sl->hid = path ? SDL_hid_open_path(path) : NULL;
        if (!sl->hid) {
            LOG("[rumble] RenHDrum: the DualSense's HID device didn't open (%s): SDL's rumble\n", path ? path : "no path");
            SDL_LockMutex(lock); rh.destroy(sl->dsp); sl->dsp = NULL; SDL_UnlockMutex(lock);
            return;
        }
        atomic_store(&sl->bt_stop, false);
        sl->bt_thread = SDL_CreateThread(bt_main, "renhdrum bt", sl);
        LOG("[rumble] RenHDrum: player %d's DualSense's actuators through HID report 0x32 (Bluetooth, %s)\n", k + 1, path);
    }
    SDL_RumbleGamepad(p, 0, 0, 0);
    atomic_store(&sl->id, id);
}

// ---- An Xbox controller ----
// A player's Xbox One / Series or Xbox 360 controller (SDL types XBOXONE, XBOX360): the library's Xbox translation
// (renhdrum_xbox_rumble_*, RenHDrum's docs/integration/xbox.md) instead of SDL's plain rumble - each side's two bands,
// amplitude and frequency, become the two grip motors. Always the library's two-motor mode (0.8.0): the share it gives
// the trigger motors goes to the grip on that side. The trigger motors are left out (owner 2026-12-11: on Linux, wired,
// the xpad driver doesn't expose them; the trigger kicks and RT answering the touch pointer were tried and dropped).
// A thread per controller ticks the library every 5 ms (it says when to send: 10 ms apart wired, 20 over Bluetooth) and
// sends with SDL_RumbleGamepad (2 s). Strength: Vibration strength scales what the library returns.
// RECOMP_RENHDRUM_XBOX=0: SDL's rumble as before. RECOMP_LOG_RUMBLE=1 logs the motors sent.
typedef struct {
    RenHdcXboxRumble *x;
    _Atomic uint32_t id;                // the controller it drives (0: none): input_vibration skips SDL's rumble
    SDL_Thread *thread;
    _Atomic bool stop;
    uint32_t tried;                     // (a controller it didn't take: not again until another is that player's)
} Xbox;
static SDL_Mutex *xb_lock;              // (Xbox.x: created / destroyed on the event thread, fed by the game's, ticked by its own)
static Xbox xb[PLAYERS];
static int xb_on = -1;

static uint16_t xb_scale(uint32_t v, int s) { v = v * (uint32_t)s / 100u; return v > 65535 ? 65535 : (uint16_t)v; }

static int SDLCALL xb_main(void *arg) {
    Xbox *b = arg;
    const int k = (int)(b - xb);
    uint16_t m[4] = {0}, sent[2] = {0};
    while (!atomic_load(&b->stop)) {
        SDL_DelayPrecise(5000000ull);
        uint64_t ns = SDL_GetTicksNS();
        const uint32_t id = atomic_load(&b->id);
        bool due = false;
        SDL_LockMutex(xb_lock);
        if (b->x) due = rh.xb_tick(b->x, (int64_t)(ns / 1000), m) == 1;
        SDL_UnlockMutex(xb_lock);
        if (!due) continue;
        const int s = rumble_on(k) ? strength(k) : 0;
        uint16_t out[2] = {xb_scale(m[0], s), xb_scale(m[1], s)};
        if (out[0] == sent[0] && out[1] == sent[1] && !(out[0] | out[1])) continue;
        SDL_LockJoysticks();
        SDL_Gamepad *p = id ? SDL_GetGamepadFromID(id) : NULL;
        bool ok = p && SDL_RumbleGamepad(p, out[0], out[1], (out[0] | out[1]) ? 2000 : 0);
        SDL_UnlockJoysticks();
        if (!ok) {  // (some paths refuse it until a first press: the next tick sends it again)
            SDL_LockMutex(xb_lock);
            if (b->x) rh.xb_resend(b->x);
            SDL_UnlockMutex(xb_lock);
            continue;
        }
        if (log_on > 0 && (out[0] != sent[0] || out[1] != sent[1]))
            LOG("[rumble] RenHDrum Xbox player %d: grips %.2f %.2f\n", k + 1, out[0] / 65535.0, out[1] / 65535.0);
        sent[0] = out[0], sent[1] = out[1];
    }
    return 0;
}

static void xbox_stop(int k) {
    Xbox *b = &xb[k];
    uint32_t id = atomic_exchange(&b->id, 0);
    if (b->thread) { atomic_store(&b->stop, true); SDL_WaitThread(b->thread, NULL); b->thread = NULL; }
    if (id) {
        SDL_LockJoysticks();
        SDL_Gamepad *p = SDL_GetGamepadFromID(id);
        if (p) SDL_RumbleGamepad(p, 0, 0, 0);
        SDL_UnlockJoysticks();
        LOG("[rumble] RenHDrum: off for player %d's Xbox controller\n", k + 1);
    }
    if (!b->x) return;
    SDL_LockMutex(xb_lock);
    rh.xb_destroy(b->x), b->x = NULL;
    SDL_UnlockMutex(xb_lock);
}

static void xbox_start(int k, SDL_Gamepad *p) {
    Xbox *b = &xb[k];
    bool bt = SDL_GetGamepadConnectionState(p) == SDL_JOYSTICK_CONNECTION_WIRELESS;
    SDL_LockMutex(xb_lock);
    b->x = rh.xb_create_motors(bt, 2);
    SDL_UnlockMutex(xb_lock);
    if (!b->x) return;
    SDL_RumbleGamepad(p, 0, 0, 0);
    atomic_store(&b->stop, false);
    atomic_store(&b->id, SDL_GetGamepadID(p));
    b->thread = SDL_CreateThread(xb_main, "renhdrum xbox", b);
    LOG("[rumble] RenHDrum: player %d's %s's grip motors (%s)\n", k + 1,
        SDL_GetGamepadType(p) == SDL_GAMEPAD_TYPE_XBOXONE ? "Xbox One / Series controller" : "Xbox 360 controller",
        bt ? "Bluetooth" : "wired");
}

// The event thread, every frame: the players' Xbox controllers
static void xbox_frame(const uint32_t ids[PLAYERS], SDL_Gamepad *const pads[PLAYERS]) {
    if (xb_on < 0) {
        const char *e = getenv("RECOMP_RENHDRUM_XBOX");
        xb_on = !(e && !atoi(e)) && rh.xb_create_motors && rh.xb_destroy && rh.xb_push && rh.xb_tick && rh.xb_resend;
        if (xb_on) xb_lock = SDL_CreateMutex();
    }
    if (!xb_on) return;
    bool xbox[PLAYERS];
    for (int k = 0; k < PLAYERS; k++) {  // (every stop first, as the DualSenses)
        SDL_GamepadType t = pads[k] ? SDL_GetGamepadType(pads[k]) : SDL_GAMEPAD_TYPE_UNKNOWN;
        xbox[k] = t == SDL_GAMEPAD_TYPE_XBOXONE || t == SDL_GAMEPAD_TYPE_XBOX360;
        uint32_t have = atomic_load(&xb[k].id);
        if (have && (have != ids[k] || !xbox[k])) xbox_stop(k), xb[k].tried = 0;
        if (!xbox[k]) xb[k].tried = 0;
    }
    for (int k = 0; k < PLAYERS; k++)
        if (xbox[k] && !atomic_load(&xb[k].id) && xb[k].tried != ids[k]) xb[k].tried = ids[k], xbox_start(k, pads[k]);
}

// The event thread, every frame (input.c input_frame): each player's DualSense its own HD rumble, the
// vibration settings' strengths, a USB controller's late audio device
void renhdrum_frame(void) {
    if (!load()) return;
    if (log_on < 0) log_on = getenv("RECOMP_LOG_RUMBLE") != NULL;
    const uint32_t ids[PLAYERS] = {input_primary_id(), input_p2_id(), input_extra_id(2), input_extra_id(3)};
    SDL_Gamepad *pads[PLAYERS];
    bool ds[PLAYERS];
    // Several DualSenses on USB: the HD rumble on the first player's only (owner 2026-12-14) - their audio devices, which
    // carry it, have the same name and SDL can't tell which is whose, so the rumbles could cross; the others' keep SDL's
    // rumble. Over Bluetooth each has its own.
    int usb = -1, more_usb = 0;
    bool plain[PLAYERS] = {0};
    for (int k = 0; k < PLAYERS; k++) {
        pads[k] = ids[k] ? SDL_GetGamepadFromID(ids[k]) : NULL;
        ds[k] = pads[k] && SDL_GetGamepadType(pads[k]) == SDL_GAMEPAD_TYPE_PS5;
        if (!ds[k] || SDL_GetGamepadConnectionState(pads[k]) != SDL_JOYSTICK_CONNECTION_WIRED) continue;
        if (usb < 0) usb = k;
        else plain[k] = true, more_usb++;
    }
    // (every stop first: a controller going from one player to the other is let go before it is taken again)
    for (int k = 0; k < PLAYERS; k++) {
        Slot *sl = &slots[k];
        uint32_t have = atomic_load(&sl->id);
        if (have && (have != ids[k] || !ds[k] || strength(k) != sl->volume || plain[k]))
            stop(k), sl->tried = 0;  // (a new strength: again)
        if (!ds[k]) sl->tried = 0;
    }
    static int told;
    if (more_usb && more_usb != told)
        LOG("[rumble] RenHDrum: %d DualSenses on USB - HD rumble on player %d's only, SDL's on the others\n", more_usb + 1, usb + 1);
    told = more_usb;
    for (int k = 0; k < PLAYERS; k++) {
        Slot *sl = &slots[k];
        if (plain[k]) continue;
        if (!atomic_load(&sl->id) && ds[k] && sl->tried != ids[k]) {
            sl->tried = ids[k];
            start(k, pads[k]);
        }
    }
    xbox_frame(ids, pads);
    for (int k = 0; k < PLAYERS; k++) {
        Slot *sl = &slots[k];
        uint32_t id = atomic_load(&sl->id);
        // The microphone muted (owner 2026-12-07): ONCE per controller taken, 0.5 s after, with its mute light off - SDL's
        // DS5 effects block: [1] 0x01 mic light + 0x02 power save controlled, [8] the light (off), [9] 0x10 mic muted
        if (!id) sl->mic_ns = 0;
        else if (sl->mic_id != id) {
            if (!sl->mic_ns) sl->mic_ns = plat_now_ns();
            else if (plat_now_ns() - sl->mic_ns >= 500000000ull) {
                uint8_t fx[47] = {0};
                fx[1] = 0x03, fx[8] = 0x00, fx[9] = 0x10;
                bool ok = SDL_SendGamepadEffect(pads[k], fx, sizeof fx);
                LOG("[rumble] DualSense: player %d's microphone muted (light off)%s\n", k + 1, ok ? "" : ": SDL refused it");
                sl->mic_id = id, sl->mic_ns = 0;
            }
        }
        if (id && sl->wired && !sl->stream && plat_now_ns() - sl->audio_tried_ns > 2000000000ull) {
            sl->audio_tried_ns = plat_now_ns();
            audio_open(sl);
        }
    }
}

// The game's vibration value for one side of player k's (0 to 3) controller (input.c input_vibration): true when the
// library plays it (SDL's rumble then stays off)
bool renhdrum_vibration(int k, uint32_t id, int side, const float v[4]) {
    if (!id || k < 0 || k >= PLAYERS) return false;
    Slot *sl = &slots[k];
    const bool dual = atomic_load(&sl->id) == id;
    if (!dual && atomic_load(&xb[k].id) != id) return false;
    const bool on = rumble_on(k);
    float a[4];
    for (int b = 0; b < 2; b++) {
        float amp = v[2 * b], f = v[2 * b + 1];
        a[2 * b] = isfinite(amp) && on ? fminf(fmaxf(amp, 0), 1) : 0;
        a[2 * b + 1] = isfinite(f) && f > 0 ? f : b ? 320 : 160;  // (the bands' neutral frequencies)
    }
    if (dual) {
        if (a[0] > 0 || a[2] > 0) atomic_store(&sl->last_active_ns, plat_now_ns());
        SDL_LockMutex(lock);
        if (sl->dsp) rh.half_target(sl->dsp, side == 1, a[0], a[1], a[2], a[3]);
        SDL_UnlockMutex(lock);
    } else {
        SDL_LockMutex(xb_lock);
        if (xb[k].x) rh.xb_push(xb[k].x, (int64_t)(SDL_GetTicksNS() / 1000), side == 1, a[0], a[1], a[2], a[3]);
        SDL_UnlockMutex(xb_lock);
    }
    if (log_on > 0) LOG("[rumble] RenHDrum%s player %d side %d: %.2f @ %.0f Hz, %.2f @ %.0f Hz\n", dual ? "" : " Xbox", k + 1, side, a[0], a[1], a[2], a[3]);
    return true;
}

void renhdrum_shutdown(void) {
    if (loaded != 1) return;
    for (int k = 0; k < PLAYERS; k++) stop(k), xbox_stop(k);
}
