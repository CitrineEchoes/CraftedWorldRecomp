// In-game overlay menu built with Dear ImGui (Metal renderer on macOS, Vulkan elsewhere; input fed from SDL events).
//
// Threads: SDL events arrive on the main thread and are queued; the menu is laid out and drawn on the
// render thread inside backend_present, after the game image, into the same drawable.
#ifdef __APPLE__
#import <Metal/Metal.h>
#endif
#include <string>
#include "../hle/dsu.h"
#include <SDL3/SDL.h>
#include <ctype.h>
#include <math.h>
#include <pthread.h>
#include <stdarg.h>
#include <atomic>
#include <mutex>
#include <algorithm>
#include <vector>
#include <unordered_map>

#include <sys/stat.h>
#include <unistd.h>
#include "imgui.h"
#include "option_rows.h"
#include "pages.h"
#include "option_notes.h"
#include "performance.h"
#include "steam_shortcut.h"
#include "imgui_internal.h"  // (NavCursorVisible)
#include "osk.h"
#include "theme.h"
#include "project.h"
#include "i18n.h"
#ifdef __APPLE__
#include "imgui_impl_metal.h"
#else
#include "imgui_impl_vulkan.h"
extern "C" bool vk_imgui_backend_init(void);  // runtime/nvn/vulkan/imgui_glue.cpp
#endif
extern "C" void controls_actions_draw(void);   // runtime/ui/controls_ui.mm: shake, spin throw, screenshot bindings
extern "C" int nfp_figure_count(void);         // runtime/hle/nfp.c: the virtual amiibo's figures
extern "C" const char *nfp_figure_name(int i);

extern "C" {
#include "../hle.h"
#include "../version.h"  // (APP_VERSION beside the name)
#include "../diagnostics.h"
#include "../dlc.h"
#include "../mods.h"
#include "../platform.h"
#include "../settings.h"
#include "../updater.h"
#include "menu.h"
#include "setup.h"
void input_reset(void);
void controls_bindings_draw(float scale);  // controls_ui.mm
#include "../input_bind.h"
#include "../paths.h"
void rt_request_reboot(int kind);  // (rt.h: Language > Restart now)
}

// ------------------------------------------------------------------ state shared with the main thread
static std::atomic<bool> g_open{false};
extern "C" bool game_menu_hdr(void);        // (HDR and color grading in the menu)
extern "C" bool game_menu_touch(void);      // (Accessibility's Touch screen)
static bool g_restore_prompt, g_restore_ok;  // (Quit tab: Restore defaults - restore_dialog_ingame)
// (the HDR calibration - hdr_cal_draw: the step shown, -1 off; the summary's button; HDR just turned on, waiting for
// the HDR10 window to open it; the values before it, for Skip)
static int g_cal = -1, g_cal_btn, g_cal_wait, g_cal_saved[3];
static bool g_cal_pending;
static void hdr_cal_start(void);
static char g_restore_note[640];
static std::atomic<bool> g_setup{false};  // the first-start setup page (setup.mm) instead of the menu
// The live picture (option_rows.mm opt_end): the rectangle of the menu left open onto the game, this frame's and the
// last one's (the menu is painted before the page says where it is)
static float g_hole[4], g_hole_prev[4];
static bool g_hole_set, g_hole_prev_set;
float g_book_gutter;  // (theme.h)
// A filled rectangle less last frame's live picture where they overlap (the game shows through there)
static void fill_around_hole(ImDrawList *dl, ImVec2 a, ImVec2 z, ImU32 col, float rr) {
    const float *H = g_hole_prev;
    float hx0 = fmaxf(H[0], a.x), hy0 = fmaxf(H[1], a.y), hx1 = fminf(H[2], z.x), hy1 = fminf(H[3], z.y);
    if (!g_hole_prev_set || hx0 >= hx1 || hy0 >= hy1) { dl->AddRectFilled(a, z, col, rr); return; }
    dl->AddRectFilled(a, ImVec2(z.x, hy0), col, rr, ImDrawFlags_RoundCornersTop);
    dl->AddRectFilled(ImVec2(a.x, hy1), z, col, rr, ImDrawFlags_RoundCornersBottom);
    dl->AddRectFilled(ImVec2(a.x, hy0), ImVec2(hx0, hy1), col);
    dl->AddRectFilled(ImVec2(hx1, hy0), ImVec2(z.x, hy1), col);
    for (float y : {hy0, hy1}) {  // (the rounded pieces' soft edges beside the picture: a seam across the panel)
        dl->AddRectFilled(ImVec2(a.x, y - 1), ImVec2(hx0, y + 1), col);
        dl->AddRectFilled(ImVec2(hx1, y - 1), ImVec2(z.x, y + 1), col);
    }
}
static std::atomic<bool> g_text_busy{false};  // a text field / the on-screen keyboard has the keys (render thread: ui_text_busy)
static std::atomic<bool> g_want_window_apply{false};
static std::atomic<bool> g_draw_mouse_cursor{false};
static std::atomic<int> g_last_fullscreen{BORDERLESS};
struct DisplayChoice { SDL_DisplayID id; char label[160]; };
static std::vector<DisplayChoice> g_displays;
static pthread_mutex_t g_displays_mutex = PTHREAD_MUTEX_INITIALIZER;
static std::atomic<bool> g_displays_dirty{true};

// SDL display queries and window changes stay on the event thread. The renderer
// only consumes this snapshot to draw the settings row.
static void refresh_displays(void) {
    if (!g_displays_dirty.exchange(false)) return;
    int count = 0;
    SDL_DisplayID *ids = SDL_GetDisplays(&count);
    std::vector<DisplayChoice> choices;
    DisplayChoice automatic = {};
    snprintf(automatic.label, sizeof automatic.label, "Current display");
    choices.push_back(automatic);
    for (int i = 0; ids && i < count && i < 64; i++) {
        DisplayChoice d = {}; d.id = ids[i];
        const char *name = SDL_GetDisplayName(d.id);
        const SDL_DisplayMode *mode = SDL_GetDesktopDisplayMode(d.id);
        snprintf(d.label, sizeof d.label, "%d: %s (%d x %d)", i + 1, name ? name : "Display", mode ? mode->w : 0, mode ? mode->h : 0);
        choices.push_back(d);
    }
    SDL_free(ids);
    pthread_mutex_lock(&g_displays_mutex);
    g_displays.swap(choices);
    pthread_mutex_unlock(&g_displays_mutex);
}
static bool stats_wanted(void) { return g_settings.show_fps || g_settings.performance_overlay; }
// (anything drawn over the game while the menu is closed: the FPS counter, the performance overlay)
extern "C" bool game_menu_two_players(void);  // (runtime/hle/game_menu.c)
extern "C" bool menu_stats_visible(void) {
    return stats_wanted();
}

struct QEvent {
    enum { KEY, ANALOG, MOUSE_POS, MOUSE_BUTTON, WHEEL, TEXT, RESET } kind;
    ImGuiKey key;
    bool down;
    float value, x, y;
    int button;
    char text[32];
};
static pthread_mutex_t q_lock = PTHREAD_MUTEX_INITIALIZER;
static std::vector<QEvent> q_events;
static float g_pixel_density = 1;

static void push(const QEvent &e) {
    pthread_mutex_lock(&q_lock);
    q_events.push_back(e);
    pthread_mutex_unlock(&q_lock);
}

// ---- Menu recorder (Quit tab, Diagnostics: "Record menu input"; off until chosen, not saved): every input the window
// gets - each controller button and stick direction with the controller it came from, mouse buttons with their click
// count and source, touches, keys - whether or not the menu is open, and what the menu did with it: the events it took
// per frame, the row the cursor is on, each row a press changed and how, tabs, opening and closing. One text line each,
// with the time and the menu's frame, to menu-recording.txt beside the log (the game's folder when there is none).
// For problems such as one press acting twice: two controllers sending the same press, a click and a touch together.
static std::atomic<FILE *> g_rec{nullptr};
static pthread_mutex_t g_rec_lock = PTHREAD_MUTEX_INITIALIZER;
static char g_rec_path[1024];
static uint64_t g_rec_t0;
static std::atomic<int> g_rec_frame{0};
extern "C" void menu_rec(const char *fmt, ...) {
    FILE *f = g_rec.load();
    if (!f) return;
    char line[600];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(line, sizeof line, fmt, ap);
    va_end(ap);
    pthread_mutex_lock(&g_rec_lock);
    if ((f = g_rec.load())) {
        fprintf(f, "%9.3f s  frame %-7d %s\n", (SDL_GetTicksNS() - g_rec_t0) / 1e9, g_rec_frame.load(), line);
        fflush(f);  // (a crash or a forced quit keeps every line)
    }
    pthread_mutex_unlock(&g_rec_lock);
}
static void rec_start(void) {
    if (g_rec.load()) return;
    const char *log = plat_log_path();
    char dir[1024] = ".";
    if (log && *log) {
        strlcpy(dir, log, sizeof dir);
        char *s = strrchr(dir, '/'), *b = strrchr(dir, '\\');
        if (b > s) s = b;
        if (s) *s = 0;
        else strlcpy(dir, ".", sizeof dir);
    }
    snprintf(g_rec_path, sizeof g_rec_path, "%s/menu-recording.txt", dir);
    FILE *f = fopen(g_rec_path, "w");
    if (!f) { LOG("[menu] recording: could not open %s\n", g_rec_path); g_rec_path[0] = 0; return; }
    g_rec_t0 = SDL_GetTicksNS();
    fprintf(f, "Menu recording, %s %s\n", RT_APP_NAME, APP_VERSION);
    int n = 0;
    SDL_JoystickID *pads = SDL_GetGamepads(&n);
    fprintf(f, "Controllers connected: %d\n", n);
    for (int i = 0; pads && i < n; i++)
        fprintf(f, "  pad %u \"%s\" %04x:%04x%s\n", (unsigned)pads[i], SDL_GetGamepadNameForID(pads[i]) ? SDL_GetGamepadNameForID(pads[i]) : "?",
                SDL_GetGamepadVendorForID(pads[i]), SDL_GetGamepadProductForID(pads[i]),
                SDL_IsJoystickVirtual(pads[i]) ? " (virtual)" : "");
    SDL_free(pads);
    fprintf(f, "\n");
    g_rec.store(f);
    LOG("[menu] recording menu input to %s\n", g_rec_path);
}
static void rec_stop(void) {
    pthread_mutex_lock(&g_rec_lock);
    FILE *f = g_rec.exchange(nullptr);
    if (f) { fprintf(f, "(recording stopped)\n"); fclose(f); }
    pthread_mutex_unlock(&g_rec_lock);
    if (f) LOG("[menu] menu recording stopped: %s\n", g_rec_path);
}
static const char *rec_pad_button(int b) {
    static const char *const n[] = {"A(south)", "B(east)", "X(west)", "Y(north)", "Back", "Guide", "Start", "LStick",
                                    "RStick", "L", "R", "DpadUp", "DpadDown", "DpadLeft", "DpadRight", "Misc1",
                                    "RPaddle1", "LPaddle1", "RPaddle2", "LPaddle2", "Touchpad"};
    return b >= 0 && b < (int)(sizeof n / sizeof *n) ? n[b] : "?";
}
// the raw event, before the menu decides anything (menu_handle_event's first line)
static void rec_event(const SDL_Event *e) {
    static bool env_checked;  // RECOMP_MENU_RECORD=1 (e.g. Steam's launch options): recording from the start
    if (!env_checked) {
        env_checked = true;
        const char *v = getenv("RECOMP_MENU_RECORD");
        if (v && atoi(v)) rec_start();
    }
    if (!g_rec.load()) return;
    const unsigned long long ms = (unsigned long long)(e->common.timestamp / 1000000);
    switch (e->type) {
    case SDL_EVENT_GAMEPAD_BUTTON_DOWN: case SDL_EVENT_GAMEPAD_BUTTON_UP:
        menu_rec("pad %u %-9s %s  (event time %llu ms)", (unsigned)e->gbutton.which, rec_pad_button(e->gbutton.button),
                 e->type == SDL_EVENT_GAMEPAD_BUTTON_DOWN ? "down" : "up", ms);
        break;
    case SDL_EVENT_GAMEPAD_AXIS_MOTION: {  // (only crossing the menu's stick thresholds, not every movement)
        static int8_t zone[64][6];
        int a = e->gaxis.axis, w = (int)(e->gaxis.which & 63);
        if (a < 0 || a > 5) break;
        float v = e->gaxis.value / 32767.0f;
        int z = v > 0.55f ? 1 : v < -0.55f ? -1 : 0;
        if (z != zone[w][a]) {
            zone[w][a] = (int8_t)z;
            static const char *const an[] = {"LeftX", "LeftY", "RightX", "RightY", "LTrigger", "RTrigger"};
            menu_rec("pad %u axis %s %s (%.2f)  (event time %llu ms)", (unsigned)e->gaxis.which, an[a],
                     z > 0 ? "+" : z < 0 ? "-" : "centre", v, ms);
        }
        break;
    }
    case SDL_EVENT_MOUSE_BUTTON_DOWN: case SDL_EVENT_MOUSE_BUTTON_UP:
        menu_rec("mouse %s button %d %s, clicks %d at %.0f,%.0f%s  (event time %llu ms)",
                 e->button.which == SDL_TOUCH_MOUSEID ? "(from touch)" : e->button.which == SDL_PEN_MOUSEID ? "(from pen)" : "",
                 e->button.button, e->type == SDL_EVENT_MOUSE_BUTTON_DOWN ? "down" : "up", e->button.clicks, e->button.x,
                 e->button.y, "", ms);
        break;
    case SDL_EVENT_MOUSE_WHEEL:
        menu_rec("mouse wheel %.1f,%.1f  (event time %llu ms)", e->wheel.x, e->wheel.y, ms);
        break;
    case SDL_EVENT_FINGER_DOWN: case SDL_EVENT_FINGER_UP:
        menu_rec("touch %s at %.3f,%.3f  (event time %llu ms)", e->type == SDL_EVENT_FINGER_DOWN ? "down" : "up", e->tfinger.x,
                 e->tfinger.y, ms);
        break;
    case SDL_EVENT_KEY_DOWN: case SDL_EVENT_KEY_UP:
        menu_rec("key %s %s%s  (event time %llu ms)", SDL_GetScancodeName(e->key.scancode),
                 e->type == SDL_EVENT_KEY_DOWN ? "down" : "up", e->key.repeat ? " (repeat)" : "", ms);
        break;
    case SDL_EVENT_GAMEPAD_ADDED: case SDL_EVENT_GAMEPAD_REMOVED:
        menu_rec("pad %u %s", (unsigned)e->gdevice.which, e->type == SDL_EVENT_GAMEPAD_ADDED ? "connected" : "disconnected");
        break;
    case SDL_EVENT_WINDOW_FOCUS_GAINED: case SDL_EVENT_WINDOW_FOCUS_LOST:
        menu_rec("window focus %s", e->type == SDL_EVENT_WINDOW_FOCUS_GAINED ? "gained" : "lost");
        break;
    default: break;
    }
}

static void reset_menu_events(void) {
    pthread_mutex_lock(&q_lock);
    q_events.clear();
    QEvent reset = {};
    reset.kind = QEvent::RESET;
    q_events.push_back(reset);
    pthread_mutex_unlock(&q_lock);
}

bool menu_is_open(void) { return g_open.load(); }
void menu_setup_mode(bool on) { g_setup.store(on); }
// (render thread, before the menu's frame) last frame's rectangle, in the window's pixels
extern "C" bool menu_live_picture_px(float r[4]) {
    if (g_setup.load() || !g_open.load() || !g_hole_set) return false;
    ImVec2 fb = ImGui::GetIO().DisplayFramebufferScale;
    float sx = fb.x > 0 ? fb.x : 1, sy = fb.y > 0 ? fb.y : 1;
    r[0] = g_hole[0] * sx, r[1] = g_hole[1] * sy, r[2] = g_hole[2] * sx, r[3] = g_hole[3] * sy;
    return true;
}
bool menu_live_picture(float x0, float y0, float x1, float y1) {
    if (g_setup.load() || !g_open.load()) return false;  // (the start page: no game behind it)
    g_hole[0] = x0, g_hole[1] = y0, g_hole[2] = x1, g_hole[3] = y1;
    g_hole_set = true;
    return true;
}
static void set_open(bool open);
extern "C" void menu_test_open(void) {
    set_open(true);
    if (getenv("RECOMP_MENU_TAB")) { extern int g_tab_request_ext; g_tab_request_ext = atoi(getenv("RECOMP_MENU_TAB")); }
}


void menu_tabs_focus(bool first_tab);
// The zoom (owner 2026-12-04): opening the menu shrinks the game's picture from its place in the window into the
// menu's live picture while the menu comes up out of black around it; closing grows it back, and the menu
// closes when the picture fills its place again (menu_render). Not with HDR output (vk_menu_can_zoom).
extern "C" bool vk_menu_can_zoom(void);
extern "C" void vk_picture_place(float r[4]);
extern "C" bool vk_menu_picture(float x, float y, float w, float h);
static std::atomic<int> g_zoom_dir{0};  // +1 opening, -1 closing, 0 still
static std::atomic<double> g_zoom_t0{0};
static const double kZoomSec = 0.38;
static double zoom_now(void) { return (double)SDL_GetTicksNS() / 1e9; }
static double zoom_progress(void) { return fmin(1.0, fmax(0.0, (zoom_now() - g_zoom_t0.load()) / kZoomSec)); }
static bool overlay_mode(void);
static void set_open_now(bool open);
static void set_open(bool open) {
    if (overlay_mode() && !g_setup.load() && vk_menu_can_zoom()) {
        if (open && g_open.load() && g_zoom_dir.load() == -1) {  // closing: back the way it came
            g_zoom_t0 = zoom_now() - (1 - zoom_progress()) * kZoomSec, g_zoom_dir = 1;
            return;
        }
        if (open && !g_open.load()) g_zoom_t0 = zoom_now(), g_zoom_dir = 1;
        if (!open && g_open.load()) {
            if (g_zoom_dir.load() == -1) return;  // (already closing)
            double p = g_zoom_dir.load() == 1 ? zoom_progress() : 1;
            g_zoom_t0 = zoom_now() - (1 - p) * kZoomSec, g_zoom_dir = -1;
            return;
        }
    }
    set_open_now(open);
}
static void set_open_now(bool open) {
    if (!open) g_zoom_dir = 0;
    if (open == g_open.load()) return;
    g_open.store(open);
    menu_rec("menu %s", open ? "OPENED" : "CLOSED");
    reset_menu_events();
    input_reset();  // nothing held while the menu had focus leaks into the game
    bind_capture_cancel();
    if (open) {
        static bool opened;  // the controller's cursor: the first tab (Controls) the first time this session, later the
        menu_tabs_focus(!opened);  // selected one
        opened = true;
    }
    else { settings_save(); osk_cancel(); g_text_busy = false; }
}

static ImGuiKey key_from_scancode(SDL_Scancode sc) {
    switch (sc) {
    case SDL_SCANCODE_ESCAPE: return ImGuiKey_Escape;
    case SDL_SCANCODE_UP: return ImGuiKey_UpArrow;
    case SDL_SCANCODE_DOWN: return ImGuiKey_DownArrow;
    case SDL_SCANCODE_LEFT: return ImGuiKey_LeftArrow;
    case SDL_SCANCODE_RIGHT: return ImGuiKey_RightArrow;
    case SDL_SCANCODE_RETURN: return ImGuiKey_Enter;
    case SDL_SCANCODE_KP_ENTER: return ImGuiKey_KeypadEnter;
    case SDL_SCANCODE_SPACE: return ImGuiKey_Space;
    case SDL_SCANCODE_TAB: return ImGuiKey_Tab;
    case SDL_SCANCODE_BACKSPACE: return ImGuiKey_Backspace;
    case SDL_SCANCODE_DELETE: return ImGuiKey_Delete;
    case SDL_SCANCODE_HOME: return ImGuiKey_Home;
    case SDL_SCANCODE_END: return ImGuiKey_End;
    case SDL_SCANCODE_PAGEUP: return ImGuiKey_PageUp;
    case SDL_SCANCODE_PAGEDOWN: return ImGuiKey_PageDown;
    case SDL_SCANCODE_LSHIFT: return ImGuiKey_LeftShift;
    case SDL_SCANCODE_RSHIFT: return ImGuiKey_RightShift;
    case SDL_SCANCODE_LCTRL: return ImGuiKey_LeftCtrl;
    case SDL_SCANCODE_RCTRL: return ImGuiKey_RightCtrl;
    case SDL_SCANCODE_LGUI: return ImGuiKey_LeftSuper;
    case SDL_SCANCODE_RGUI: return ImGuiKey_RightSuper;
    case SDL_SCANCODE_A: return ImGuiKey_A;
    case SDL_SCANCODE_C: return ImGuiKey_C;
    case SDL_SCANCODE_V: return ImGuiKey_V;
    case SDL_SCANCODE_X: return ImGuiKey_X;
    case SDL_SCANCODE_Z: return ImGuiKey_Z;
    case SDL_SCANCODE_Q: return ImGuiKey_Q;  // previous tab
    case SDL_SCANCODE_E: return ImGuiKey_E;  // next tab
    default: return ImGuiKey_None;
    }
}

// By the button's label: A (Xbox, Switch) or Cross (PlayStation) confirms, B or Circle goes back - the
// bottom button on Xbox / PlayStation controllers, the right one on Nintendo's (owner 2026-11-16: it was
// the Nintendo layout on every controller, so B / Circle confirmed there).
static ImGuiKey key_from_pad(SDL_JoystickID pad, Uint8 b) {
    if (b == SDL_GAMEPAD_BUTTON_SOUTH || b == SDL_GAMEPAD_BUTTON_EAST) {
        SDL_Gamepad *gp = SDL_GetGamepadFromID(pad);
        SDL_GamepadButtonLabel l = gp ? SDL_GetGamepadButtonLabel(gp, (SDL_GamepadButton)b) : SDL_GAMEPAD_BUTTON_LABEL_UNKNOWN;
        if (l == SDL_GAMEPAD_BUTTON_LABEL_A || l == SDL_GAMEPAD_BUTTON_LABEL_CROSS) return ImGuiKey_GamepadFaceDown;   // activate
        if (l == SDL_GAMEPAD_BUTTON_LABEL_B || l == SDL_GAMEPAD_BUTTON_LABEL_CIRCLE) return ImGuiKey_GamepadFaceRight; // back
        return b == SDL_GAMEPAD_BUTTON_SOUTH ? ImGuiKey_GamepadFaceDown : ImGuiKey_GamepadFaceRight;  // (unknown: bottom)
    }
    switch (b) {
    case SDL_GAMEPAD_BUTTON_NORTH: return ImGuiKey_GamepadFaceUp;
    case SDL_GAMEPAD_BUTTON_WEST: return ImGuiKey_GamepadFaceLeft;
    case SDL_GAMEPAD_BUTTON_DPAD_UP: return ImGuiKey_GamepadDpadUp;
    case SDL_GAMEPAD_BUTTON_DPAD_DOWN: return ImGuiKey_GamepadDpadDown;
    case SDL_GAMEPAD_BUTTON_DPAD_LEFT: return ImGuiKey_GamepadDpadLeft;
    case SDL_GAMEPAD_BUTTON_DPAD_RIGHT: return ImGuiKey_GamepadDpadRight;
    case SDL_GAMEPAD_BUTTON_LEFT_SHOULDER: return ImGuiKey_GamepadL1;
    case SDL_GAMEPAD_BUTTON_RIGHT_SHOULDER: return ImGuiKey_GamepadR1;
    case SDL_GAMEPAD_BUTTON_START: return ImGuiKey_GamepadStart;
    case SDL_GAMEPAD_BUTTON_BACK: return ImGuiKey_GamepadBack;
    default: return ImGuiKey_None;
    }
}

// ---- software keyboard (runtime/hle/swkbd.c: the game's name entry etc.) --------------------------------------
// The game thread waits in menu_keyboard_run (re-presenting the last frame); this dialog takes the text: typed
// directly when the player last used a keyboard, an on-screen keyboard (d-pad + A, B deletes, Start / + OK) when
// they last used a controller.
static std::atomic<int> g_kbd{0};  // 1 open, 2 confirmed, 3 cancelled
static std::atomic<bool> g_last_pad{false};
static char g_kbd_text[96];
static int g_kbd_max = 8;
// A notice the game thread waits on in menu_notice_run, like the name entry (runtime/hle/applets.c: a system applet
// this version has nothing to show for)
static std::atomic<int> g_note{0};  // 1 shown, 2 closed
static char g_note_title[128], g_note_text[800];
// The players' screen (menu_players_run), shown when the game wants two players: 1 shown, 2 chosen, 3 cancelled
static std::atomic<int> g_pick{0};
struct Joined { uint32_t id; uint64_t moved; };  // (its device; when a button of it was last pressed: its drawing grows for a moment)
static std::mutex g_join_lock;
static Joined g_joined[4];
static int g_join_n;
static bool capturing() {
    return g_open.load() || g_kbd.load() == 1 || g_note.load() == 1 || g_pick.load() == 1 || g_setup.load();
}
extern "C" bool input_pointer_visible(void);  // (runtime/hle/input.c: the game's menus, the pointer free)
// Draw the settings pointer in the overlay so it also appears in fullscreen.
static void sync_mouse_cursor(bool ui_active) {
    SDL_Window *mouse_window = SDL_GetMouseFocus();
    bool focused = mouse_window && mouse_window == SDL_GetKeyboardFocus();
    bool draw_cursor = focused && g_open.load() && !g_setup.load();
    if (draw_cursor && !g_draw_mouse_cursor.load()) {
        float x, y;
        SDL_GetMouseState(&x, &y);
        QEvent q = {};
        q.kind = QEvent::MOUSE_POS;
        q.x = x * g_pixel_density;
        q.y = y * g_pixel_density;
        push(q);
    }
    g_draw_mouse_cursor.store(draw_cursor);
    bool game_ptr = input_pointer_visible();  // (asked every frame: its RECOMP_LOG_MOUSE line in unfocused tests too)
    bool show = !focused || (ui_active && !draw_cursor) || (!ui_active && game_ptr);
    static int log_cursor = -1;
    if (log_cursor < 0) log_cursor = getenv("RECOMP_LOG_CURSOR") != NULL;
    static int last = -1;
    int state = (mouse_window != NULL) | focused << 1 | draw_cursor << 2 | show << 3 | ui_active << 4 |
                (mouse_window && SDL_GetWindowRelativeMouseMode(mouse_window)) << 5;
    if (log_cursor && state != last) {
        LOG("[cursor] mouse focus %d, focused %d, drawn %d, system %d, ui %d, relative %d\n", mouse_window != NULL, focused,
            draw_cursor, show, ui_active, mouse_window ? SDL_GetWindowRelativeMouseMode(mouse_window) : -1);
        last = state;
    }
    if (show == SDL_CursorVisible()) return;
    if (show) SDL_ShowCursor();
    else SDL_HideCursor();
}
// (frame interpolation's presenter, runtime/nvn/vulkan/device.c, draws the overlay without the render lock) nothing open
// that takes input or runs the menu's actions, and the overlay drawn once (ImGui uploads its fonts on the first frame)
static std::atomic<bool> g_drawn;
extern "C" bool menu_overlay_lockfree(void) { return !capturing() && (!menu_stats_visible() || g_drawn.load()); }
// The game gets no input while this is true (runtime/hle/input.c): menu or name entry up.
extern "C" bool menu_input_captured(void) { return capturing(); }

// The controller's two small middle buttons together (Create + Options, View + Menu, - and +) open and close the menu
// (owner 2026-12-09: not the PlayStation / Xbox button, it opens Steam). One always lands before the other, and alone it
// is the game's (+ pauses): each waits CHORD_NS before the game gets it; with the other pressed the game gets neither
// until both are let go. A shorter press reaches the game when it is let go, for TAP_NS.
static const uint64_t CHORD_NS = 70000000ull, TAP_NS = 50000000ull;
static struct { std::atomic<uint64_t> down[2], up[2]; std::atomic<bool> chord; } g_middle[2];  // (by player; 0: Back, 1: Start)
#include "../input_players.h"
static void middle_event(int player, int which, bool down) {
    auto &m = g_middle[player];
    (down ? m.down : m.up)[which].store(plat_now_ns());
    bool held[2];
    for (int i = 0; i < 2; i++) held[i] = m.down[i].load() > m.up[i].load();
    if (held[0] && held[1]) m.chord = true;
    else if (!held[0] && !held[1]) {
        if (m.chord.exchange(false)) for (int i = 0; i < 2; i++) m.down[i] = 0, m.up[i] = 0;  // (nor a late tap)
    }
}
static void middle_reset(void) {
    for (auto &m : g_middle) { m.chord = false; for (int i = 0; i < 2; i++) m.down[i] = 0, m.up[i] = 0; }
}
// A player's buttons for the game: `back` / `start`, the bits only those two buttons give.
extern "C" uint64_t menu_middle_buttons(int player, uint64_t b, uint64_t back, uint64_t start) {
    auto &m = g_middle[player != 0];
    const uint64_t now = plat_now_ns(), bits[2] = {back, start};
    for (int i = 0; i < 2; i++) {
        const uint64_t d = m.down[i].load(), u = m.up[i].load();
        if (m.chord.load() || (d > u && now < d + CHORD_NS)) b &= ~bits[i];
        else if (d <= u) {  // (let go)
            if (d && u - d < CHORD_NS && now < u + TAP_NS) b |= bits[i];
            else b &= ~bits[i];
        }
    }
    return b;
}

// The players' screen, one event (the event thread): L + R on a controller, or Q + E on the keyboard, joins; any button of one
// that joined moves its drawing (its sticks don't: a worn one would never keep still); A of player 1 goes on, B goes back
static void join_seat(uint32_t id) {
    std::lock_guard<std::mutex> lock(g_join_lock);
    for (int i = 0; i < g_join_n; i++) if (g_joined[i].id == id) return;
    if (g_join_n < 4) g_joined[g_join_n++] = {id, SDL_GetTicks()}, LOG("[players] device %u joins: %d\n", id, g_join_n);
}
static bool join_event(const SDL_Event *e) {
    static struct { uint32_t id; unsigned held; } held[16];  // (1, 2: L, R; 4, 8: the triggers)
    uint32_t id = 0;
    unsigned bit = 0;
    bool down = false, moved = false, go = false, back = false;
    switch (e->type) {
    case SDL_EVENT_KEY_DOWN: case SDL_EVENT_KEY_UP: {
        SDL_Scancode k = e->key.scancode;
        if ((k >= SDL_SCANCODE_F1 && k <= SDL_SCANCODE_F12) || e->key.mod & (SDL_KMOD_ALT | SDL_KMOD_GUI)) return false;
        id = INPUT_P2_KBM, down = e->type == SDL_EVENT_KEY_DOWN;
        moved = down && !e->key.repeat;
        bit = k == SDL_SCANCODE_Q ? 1 : k == SDL_SCANCODE_E ? 2 : 0;
        go = moved && (k == SDL_SCANCODE_RETURN || k == SDL_SCANCODE_KP_ENTER || k == SDL_SCANCODE_SPACE);
        back = moved && k == SDL_SCANCODE_ESCAPE;
        break;
    }
    case SDL_EVENT_GAMEPAD_BUTTON_DOWN: case SDL_EVENT_GAMEPAD_BUTTON_UP: {
        id = e->gbutton.which, down = moved = e->type == SDL_EVENT_GAMEPAD_BUTTON_DOWN;
        bit = e->gbutton.button == SDL_GAMEPAD_BUTTON_LEFT_SHOULDER ? 1 : e->gbutton.button == SDL_GAMEPAD_BUTTON_RIGHT_SHOULDER ? 2 : 0;
        ImGuiKey k = down ? key_from_pad(id, e->gbutton.button) : ImGuiKey_None;
        go = k == ImGuiKey_GamepadFaceDown, back = k == ImGuiKey_GamepadFaceRight;
        break;
    }
    case SDL_EVENT_GAMEPAD_AXIS_MOTION:
        if (e->gaxis.axis != SDL_GAMEPAD_AXIS_LEFT_TRIGGER && e->gaxis.axis != SDL_GAMEPAD_AXIS_RIGHT_TRIGGER) return true;
        id = e->gaxis.which, down = e->gaxis.value > 16000;
        bit = e->gaxis.axis == SDL_GAMEPAD_AXIS_LEFT_TRIGGER ? 4 : 8;
        break;
    case SDL_EVENT_MOUSE_BUTTON_DOWN: id = INPUT_P2_KBM, moved = true; break;
    case SDL_EVENT_GAMEPAD_REMOVED: {  // (its place is free, the next ones move up; without player 1's and any other, the keyboard)
        std::lock_guard<std::mutex> lock(g_join_lock);
        for (int i = 0; i < g_join_n; i++)
            if (g_joined[i].id == e->gdevice.which) {
                memmove(g_joined + i, g_joined + i + 1, (size_t)(g_join_n - i - 1) * sizeof *g_joined), g_join_n--;
                break;
            }
        if (!g_join_n) g_joined[g_join_n++] = {INPUT_P2_KBM, 0};
        for (auto &h : held) if (h.id == e->gdevice.which) h = {};
        return false;
    }
    default: return false;
    }
    if (bit) {
        int at = -1;
        for (int i = 0; i < 16 && at < 0; i++) if (held[i].id == id) at = i;
        for (int i = 0; i < 16 && at < 0; i++) if (!held[i].id) at = i, held[i].id = id;
        if (at >= 0) {
            unsigned was = held[at].held, now = held[at].held = down ? was | bit : was & ~bit;
            moved |= now & ~was;
            if (now & ~was && now & 5 && now & 10) join_seat(id);
        }
    }
    bool first, joined = false, enough;
    {
        std::lock_guard<std::mutex> lock(g_join_lock);
        for (int i = 0; i < g_join_n; i++)
            if (g_joined[i].id == id) { joined = true; if (moved && SDL_GetTicks() - g_joined[i].moved > 120) g_joined[i].moved = SDL_GetTicks(); }
        first = g_join_n && g_joined[0].id == id, enough = g_join_n > 1;
    }
    if (first && go && enough) LOG("[players] device %u goes on\n", id), g_pick = 2;
    else if (back && (first || (id == INPUT_P2_KBM && !joined))) g_pick = 3;  // (Esc also with the keyboard nobody's)
    return e->type != SDL_EVENT_MOUSE_BUTTON_DOWN;
}
extern "C" int menu_players_joined(void) {  // (0: that screen isn't there)
    std::lock_guard<std::mutex> lock(g_join_lock);
    return g_pick.load() == 1 ? g_join_n : 0;
}
bool menu_handle_event(const SDL_Event *e) {
    rec_event(e);
    if (e->type == SDL_EVENT_DISPLAY_ADDED || e->type == SDL_EVENT_DISPLAY_REMOVED) {
        g_displays_dirty.store(true);
        g_want_window_apply.store(true);
    }
    static SDL_JoystickID back_pad, start_pad;
    static bool stick_down[4];
    if (e->type == SDL_EVENT_WINDOW_FOCUS_GAINED) g_app_unfocused = false;
    if (e->type == SDL_EVENT_WINDOW_FOCUS_LOST) {
        g_app_unfocused = true;  // (the audio's Mute in background)
        back_pad = start_pad = 0;
        middle_reset();
        for (bool &held : stick_down) held = false;
        if (capturing()) reset_menu_events();
        return false;  // also clear the game's input
    }
    if (e->type == SDL_EVENT_GAMEPAD_REMOVED) {
        if (back_pad == e->gdevice.which) back_pad = 0;
        if (start_pad == e->gdevice.which) start_pad = 0;
        middle_reset();
        if (capturing()) reset_menu_events();
        return false;
    }
    // Controls tab waiting for a new binding: it takes the press - in the menu and on the configuration page before the
    // game (g_setup: there the prompt waited for ever, it never got a key or a click - #40)
    if ((g_open.load() || g_setup.load()) && bind_capture_event(e)) return true;
    if (e->type == SDL_EVENT_KEY_DOWN) g_last_pad = false;
    if (e->type == SDL_EVENT_GAMEPAD_BUTTON_DOWN) g_last_pad = true;
    if (g_kbd.load() == 1 && e->type == SDL_EVENT_KEY_DOWN && !e->key.repeat) {  // Enter confirms, Esc cancels
        if (e->key.scancode == SDL_SCANCODE_RETURN || e->key.scancode == SDL_SCANCODE_KP_ENTER) { g_kbd = 2; return true; }
        if (e->key.scancode == SDL_SCANCODE_ESCAPE) { g_kbd = 3; return true; }
    }
    if (g_kbd.load() == 1 && e->type == SDL_EVENT_GAMEPAD_BUTTON_DOWN && e->gbutton.button == SDL_GAMEPAD_BUTTON_START) {
        g_kbd = 2;
        return true;
    }
    if (g_pick.load() == 1 && !g_open.load() && join_event(e)) return true;
    if (g_note.load() == 1 && e->type == SDL_EVENT_KEY_DOWN && !e->key.repeat &&  // Enter / Space / Esc: OK
        (e->key.scancode == SDL_SCANCODE_RETURN || e->key.scancode == SDL_SCANCODE_KP_ENTER ||
         e->key.scancode == SDL_SCANCODE_SPACE || e->key.scancode == SDL_SCANCODE_ESCAPE)) {
        g_note = 2;
        return true;
    }
    // typing (a text field, the on-screen keyboard, the name entry): keys are text, not menu shortcuts
    bool typing = g_kbd.load() == 1 || (g_open.load() && g_text_busy.load());
    switch (e->type) {
    case SDL_EVENT_KEY_DOWN:
        if (!e->key.repeat && !g_setup.load() && (e->key.scancode == SDL_SCANCODE_F1 ||
                                                  (e->key.scancode == SDL_SCANCODE_ESCAPE && !g_open.load()))) {
            if (!typing) set_open(!g_open.load());
            return true;
        }
        if (!e->key.repeat && (e->key.scancode == SDL_SCANCODE_F11 ||
                               (e->key.scancode == SDL_SCANCODE_RETURN && (e->key.mod & (SDL_KMOD_ALT | SDL_KMOD_GUI))) ||
                               (e->key.scancode == SDL_SCANCODE_F && (e->key.mod & SDL_KMOD_GUI) && (e->key.mod & SDL_KMOD_CTRL)))) {
            g_settings.window_mode = g_settings.window_mode == WINDOWED ? g_last_fullscreen.load() : WINDOWED;
            g_want_window_apply.store(true);
            settings_save();
            return true;
        }
        /* fallthrough */
    case SDL_EVENT_KEY_UP: {
        if (!capturing()) return false;
        bool down = e->type == SDL_EVENT_KEY_DOWN;
        if (down && e->key.repeat) return true;  // ImGui owns key repeat and text has its own events.
        ImGuiKey k = key_from_scancode(e->key.scancode);
        if (k != ImGuiKey_None) { QEvent q = {}; q.kind = QEvent::KEY; q.key = k; q.down = down; push(q); }
        return true;
    }
    case SDL_EVENT_TEXT_INPUT:
        if (!capturing()) return false;
        { QEvent q = {}; q.kind = QEvent::TEXT; strlcpy(q.text, e->text.text, sizeof q.text); push(q); }
        return true;
    case SDL_EVENT_GAMEPAD_BUTTON_DOWN: case SDL_EVENT_GAMEPAD_BUTTON_UP: {
        bool down = e->type == SDL_EVENT_GAMEPAD_BUTTON_DOWN;
        bool chord = back_pad && back_pad == start_pad;
        SDL_JoystickID pad = e->gbutton.which;
        {   // (diagnosis 2026-11-21, the handheld PC: L / R stepped twice now and then, the menu opened on its last option)
            // the first few hundred button events while a menu is open or opening, with the controller they came from
            static int nlog;
            if (nlog < 400 && (capturing() || e->gbutton.button == SDL_GAMEPAD_BUTTON_BACK || e->gbutton.button == SDL_GAMEPAD_BUTTON_START ||
                               e->gbutton.button == SDL_GAMEPAD_BUTTON_GUIDE)) {
                nlog++;
                LOG("[menukey] %s button %d pad %u \"%s\" %04x:%04x t=%llu ms\n", down ? "down" : "up", e->gbutton.button, (unsigned)pad,
                    SDL_GetGamepadNameForID(pad) ? SDL_GetGamepadNameForID(pad) : "?", SDL_GetGamepadVendorForID(pad),
                    SDL_GetGamepadProductForID(pad), (unsigned long long)(e->gbutton.timestamp / 1000000));
            }
        }
        if (e->gbutton.button == SDL_GAMEPAD_BUTTON_BACK && (down || back_pad == pad)) back_pad = down ? pad : 0;
        if (e->gbutton.button == SDL_GAMEPAD_BUTTON_START && (down || start_pad == pad)) start_pad = down ? pad : 0;
        if (e->gbutton.button == SDL_GAMEPAD_BUTTON_BACK || e->gbutton.button == SDL_GAMEPAD_BUTTON_START)
            if (!input_extra_has(pad)) middle_event(pad == input_p2_id(), e->gbutton.button == SDL_GAMEPAD_BUTTON_START, down);
        if (down && !typing && !g_setup.load() && !chord && back_pad && back_pad == start_pad) {
            set_open(!g_open.load());
            return true;
        }
        if (!capturing()) return false;
        ImGuiKey k = key_from_pad(e->gbutton.which, e->gbutton.button);
        if (k != ImGuiKey_None) { QEvent q = {}; q.kind = QEvent::KEY; q.key = k; q.down = down; push(q); }
        return true;
    }
    case SDL_EVENT_GAMEPAD_AXIS_MOTION: {
        float v = e->gaxis.value / 32767.0f;
        QEvent q = {};
        q.kind = QEvent::ANALOG;
        bool active = capturing();
        auto direction = [&](int i, ImGuiKey key, float amount) {
            stick_down[i] = amount > (stick_down[i] ? 0.35f : 0.55f);
            if (active) { q.key = key; q.value = stick_down[i] ? amount : 0; push(q); }
        };
        switch (e->gaxis.axis) {
        case SDL_GAMEPAD_AXIS_LEFTX:
            direction(0, ImGuiKey_GamepadLStickLeft, -v);
            direction(1, ImGuiKey_GamepadLStickRight, v);
            break;
        case SDL_GAMEPAD_AXIS_LEFTY:
            direction(2, ImGuiKey_GamepadLStickUp, -v);
            direction(3, ImGuiKey_GamepadLStickDown, v);
            break;
        case SDL_GAMEPAD_AXIS_LEFT_TRIGGER: if (active) { q.key = ImGuiKey_GamepadL2; q.value = v; push(q); } break;
        case SDL_GAMEPAD_AXIS_RIGHT_TRIGGER: if (active) { q.key = ImGuiKey_GamepadR2; q.value = v; push(q); } break;
        default: break;
        }
        return active;
    }
    case SDL_EVENT_MOUSE_MOTION: {
        bool ui_active = capturing();
        sync_mouse_cursor(ui_active);
        if (!ui_active) return false;
        { QEvent q = {}; q.kind = QEvent::MOUSE_POS; q.x = e->motion.x * g_pixel_density; q.y = e->motion.y * g_pixel_density; push(q); }
        return true;
    }
    case SDL_EVENT_MOUSE_BUTTON_DOWN: case SDL_EVENT_MOUSE_BUTTON_UP:
        if (!capturing()) return false;
        {
            QEvent q = {};
            q.kind = QEvent::MOUSE_BUTTON;
            q.button = e->button.button == SDL_BUTTON_LEFT ? 0 : e->button.button == SDL_BUTTON_RIGHT ? 1 : 2;
            q.down = e->type == SDL_EVENT_MOUSE_BUTTON_DOWN;
            push(q);
        }
        return true;
    case SDL_EVENT_MOUSE_WHEEL:
        if (!capturing()) return false;
        { QEvent q = {}; q.kind = QEvent::WHEEL; q.x = e->wheel.x; q.y = e->wheel.y; push(q); }
        return true;
    default:
        return false;
    }
}

void menu_request_window_apply(void) { g_want_window_apply.store(true); }

// The window's display's own modes (event thread; the Display tab lists them): sizes (largest first) and refresh rates
// (w, h: SDL's size in the desktop's points - what windows and modes are set by; pw, ph: the screen's pixels, shown -
// a 2560 x 1600 screen at 166% is 1536 x 960 points; owner 2026-12-06)
struct ModeSize { int w, h, pw, ph; };
static std::vector<ModeSize> g_mode_sizes;
static std::vector<int> g_mode_rates;
static ModeSize g_desktop_size;
static int g_desktop_rate;
static void refresh_modes(SDL_Window *w) {
    static SDL_DisplayID last;
    SDL_DisplayID d = SDL_GetDisplayForWindow(w);
    if (!d || (d == last && !g_mode_sizes.empty())) return;
    last = d;
    int n = 0;
    SDL_DisplayMode **modes = SDL_GetFullscreenDisplayModes(d, &n);
    std::vector<ModeSize> sizes;
    std::vector<int> rates;
    for (int i = 0; modes && i < n; i++) {
        bool have = false;
        for (const ModeSize &m : sizes) have = have || (m.w == modes[i]->w && m.h == modes[i]->h);
        float pd = modes[i]->pixel_density > 0 ? modes[i]->pixel_density : 1;
        if (!have && modes[i]->w * pd >= 640 && modes[i]->h * pd >= 480)
            sizes.push_back({modes[i]->w, modes[i]->h, (int)lroundf(modes[i]->w * pd), (int)lroundf(modes[i]->h * pd)});
        int r = (int)(modes[i]->refresh_rate + 0.5f);
        if (r >= 24 && std::find(rates.begin(), rates.end(), r) == rates.end()) rates.push_back(r);
    }
    SDL_free(modes);
    std::sort(rates.begin(), rates.end());
    const SDL_DisplayMode *dm = SDL_GetDesktopDisplayMode(d);
    pthread_mutex_lock(&g_displays_mutex);
    g_mode_sizes.swap(sizes);
    g_mode_rates.swap(rates);
    float dpd = dm && dm->pixel_density > 0 ? dm->pixel_density : 1;
    g_desktop_size = dm ? ModeSize{dm->w, dm->h, (int)lroundf(dm->w * dpd), (int)lroundf(dm->h * dpd)} : ModeSize{0, 0, 0, 0};
    g_desktop_rate = dm ? (int)(dm->refresh_rate + 0.5f) : 0;
    pthread_mutex_unlock(&g_displays_mutex);
}

// Auto refresh rate (exclusive fullscreen): the highest rate this size offers that is a whole multiple of the frame
// rate (60 FPS: 60 / 120 / 180 / 240 Hz; 90: 90 / 180), so every frame stays on screen equally long; the desktop's when
// there is none. 60 FPS on the desktop's 144 Hz alternated 2 and 3 refreshes a frame, and with On / Adaptive VSync (FIFO)
// that judder held the game back (owner's PC, 2026-11-15: 102 images held in ~85 s at 144 Hz).
static float smooth_rate(SDL_DisplayID d, int w, int h, float desktop_hz) {
    int fps = settings_game_hz();
    int n = 0;
    float best = 0;
    SDL_DisplayMode **modes = SDL_GetFullscreenDisplayModes(d, &n);
    for (int i = 0; modes && i < n; i++) {
        if (modes[i]->w != w || modes[i]->h != h) continue;
        float r = modes[i]->refresh_rate;
        int k = (int)(r / fps + 0.5f);
        if (k >= 1 && fabsf(r - (float)(k * fps)) < 0.6f && r > best) best = r;
    }
    SDL_free(modes);
    return best > 0 ? best : desktop_hz;
}

// (the DLC's folder, asked for by the Game page: dlc_rows)
static std::atomic<bool> g_want_dlc_dialog{false};
static void SDLCALL picked_dlc(void *, const char *const *files, int) {
    if (files && files[0]) dlc_add(files[0]);
}
void menu_apply_window_requests(void *win) {
    SDL_Window *w = (SDL_Window *)win;
    refresh_displays();
    refresh_modes(w);
    g_pixel_density = SDL_GetWindowPixelDensity(w);
    if (g_want_dlc_dialog.exchange(false)) SDL_ShowOpenFolderDialog(picked_dlc, NULL, w, NULL, false);
    if (const char *t = getenv("RECOMP_DLC_ADD_TEST")) {  // (tests) that folder, as if picked; =then the restart (RECOMP_DLC_RESTART_TEST)
        static bool once, again;  // (the game running for a few seconds first)
        static int calls;
        if (!once && ++calls > 200) once = true, dlc_add(t);
        if (!again && getenv("RECOMP_DLC_RESTART_TEST") && dlc_state(NULL) == DLC_RESTART) again = true, dlc_restart();
    }
    static bool text_input;
    // Text input only while a text field is being typed into (ui_text_busy) - not whenever the menu is open: in Steam's
    // Gaming Mode turning it on pops up Steam's keyboard over the game (at the start, with the configuration page open).
    extern bool ui_text_busy(void);
    bool want_text = ui_text_busy();
    sync_mouse_cursor(capturing());
    if (want_text != text_input) {
        if (want_text) SDL_StartTextInput(w);
        else SDL_StopTextInput(w);
        text_input = want_text;
    }
    static bool first = true;
    bool apply = g_want_window_apply.exchange(false) ||
                 (first && !getenv("RECOMP_WINDOW") && !getenv("RECOMP_HIDDEN"));
    first = false;
    if (!apply) return;

    int mode = g_settings.window_mode;
    int height = g_settings.display_h, width_set = g_settings.display_w;
    SDL_DisplayID display = SDL_GetDisplayForWindow(w);
    SDL_DisplayID target = 0;
    pthread_mutex_lock(&g_displays_mutex);
    if (g_settings.monitor > 0) {
        target = g_settings.monitor < (int)g_displays.size() ? g_displays[g_settings.monitor].id : SDL_GetPrimaryDisplay();
    }
    pthread_mutex_unlock(&g_displays_mutex);
    if (target && target != display) {
        if (!SDL_SetWindowFullscreen(w, false) || !SDL_SetWindowFullscreenMode(w, NULL) || !SDL_SyncWindow(w) ||
            !SDL_SetWindowPosition(w, SDL_WINDOWPOS_CENTERED_DISPLAY(target), SDL_WINDOWPOS_CENTERED_DISPLAY(target)) ||
            !SDL_SyncWindow(w)) {
            SDL_LogWarn(SDL_LOG_CATEGORY_VIDEO, "Could not move the game to the selected display: %s", SDL_GetError());
            return;
        }
        display = SDL_GetDisplayForWindow(w);
        SDL_Log("Game display: %s", SDL_GetDisplayName(display));
    }
    const SDL_DisplayMode *desktop = SDL_GetDesktopDisplayMode(display);
    bool applied;
    if (mode == WINDOWED) {
        applied = SDL_SetWindowFullscreen(w, false) && SDL_SetWindowFullscreenMode(w, NULL);
        // Display resolution: a size picked - the window's own size before it is kept; back to Desktop, the window
        // returns to it (it stayed at the picked size: owner 2026-12-06). A size saved from an earlier session: the
        // start size it replaced is the one kept.
        static int free_w, free_h;
        if (applied && height) {
            if (!free_w) SDL_GetWindowSize(w, &free_w, &free_h);
            // (picked in pixels; a window's size is in the desktop's points: at 166%, 1920 x 1080 opened at 3200 x 1800)
            float pd = SDL_GetWindowPixelDensity(w);
            if (pd <= 0) pd = 1;
            applied = SDL_SetWindowSize(w, (int)lroundf(width_set / pd), (int)lroundf(height / pd));
        } else if (applied && free_w > 0) {
            applied = SDL_SetWindowSize(w, free_w, free_h);
            free_w = free_h = 0;
        }
    } else {
        g_last_fullscreen.store(mode);
        SDL_DisplayMode selected;
        const SDL_DisplayMode *exclusive = NULL;
        if (mode == EXCLUSIVE_FULLSCREEN && desktop) {
            int width = height ? width_set : desktop->w;
            int lines = height ? height : desktop->h;
            if (height) {  // (picked in pixels: the mode of that many - at density 1 if there is one)
                int nm = 0;
                SDL_DisplayMode **modes = SDL_GetFullscreenDisplayModes(display, &nm);
                float best = 0;
                for (int i = 0; modes && i < nm; i++) {
                    float pd = modes[i]->pixel_density > 0 ? modes[i]->pixel_density : 1;
                    if (lroundf(modes[i]->w * pd) != width_set || lroundf(modes[i]->h * pd) != height || (best && pd >= best)) continue;
                    best = pd, width = modes[i]->w, lines = modes[i]->h;
                }
                SDL_free(modes);
            }
            float hz = g_settings.refresh_rate > 0 ? (float)g_settings.refresh_rate : desktop->refresh_rate;
            if (g_settings.refresh_rate == 0) hz = smooth_rate(display, width, lines, desktop->refresh_rate);
            // Desktop: the monitor's own pixels. With display scaling (Wayland 166%: desktop 1536 x 960 at density 1.67)
            // the closest to the desktop's size in points was the scaled mode, and the game rendered at 1536 x 864 under
            // a label of 2560 x 1600 (owner 2026-12-08); the mode of the desktop's pixel size at density 1 instead
            float dpd = desktop->pixel_density > 0 ? desktop->pixel_density : 1;
            if (!height && dpd != 1 &&
                SDL_GetClosestFullscreenDisplayMode(display, (int)lroundf(desktop->w * dpd), (int)lroundf(desktop->h * dpd), hz,
                                                    false, &selected))
                exclusive = &selected;
            else if (SDL_GetClosestFullscreenDisplayMode(display, width, lines, hz, true, &selected)) exclusive = &selected;
        }
        applied = (mode != EXCLUSIVE_FULLSCREEN || exclusive) &&
                  SDL_SetWindowFullscreenMode(w, exclusive) && SDL_SetWindowFullscreen(w, true);
        if (!applied && mode == EXCLUSIVE_FULLSCREEN) {
            SDL_LogWarn(SDL_LOG_CATEGORY_VIDEO, "Exclusive fullscreen unavailable: %s. Using borderless.", SDL_GetError());
            applied = SDL_SetWindowFullscreenMode(w, NULL) && SDL_SetWindowFullscreen(w, true);
            if (applied) {
                g_last_fullscreen.store(BORDERLESS);
                g_settings.window_mode = BORDERLESS;
                settings_save();
            }
        }
    }
    if (!applied) SDL_LogWarn(SDL_LOG_CATEGORY_VIDEO, "Could not apply display settings: %s", SDL_GetError());
}

// ------------------------------------------------------------------ render thread
static bool g_inited;
static ImGuiContext *g_ctx;  // ours (another UI would have its own context)
static ImFont *g_font, *g_font_big;
static ImFont *g_menu_font, *g_menu_font_big;  // the menu window (Roboto Medium); everything else keeps g_font
static int g_tab, g_tab_request = -2;  // (-2: no request; -1 is the Prelaunch tab)
static int g_focus_tab = -99;  // put the nav cursor on this tab next frame (-100: the selected one; -99: none)
static int g_focus_frames;
static bool g_sidebar_focused;  // the controller / keyboard cursor is on the sidebar (B there closes the menu)
static bool g_sidebar_was;      // ... the frame before (B / Esc: ImGui's own cancel drops the focus before the menu looks)

// The menu opening: the controller's cursor starts on the first tab the first time in a session,
// later on the tab that's selected
void menu_tabs_focus(bool first_tab) { g_focus_tab = first_tab ? -1 : -100, g_focus_frames = 0; }
int g_tab_request_ext = -1;

// The look (theme.h): deep sky blue, white text, pipe green as the accent, gold for changed values; rounded corners as
// the installer's card; tabs are plain words with a green line under the selected one (tabs_body draws it).
Theme g_theme = THEME_DEFAULTS;
// The book (owner 2026-12-04; the base, and what isn't drawn as the in-game menu): cream pages, brown ink, the cover's
// red, the gold of its title, and the game's blue for the cursor (its selection brackets)
static void theme_book(void) {
    Theme &t = g_theme;
    t.Panel = THEME_RGB(246, 236, 214, 1);        // the page
    t.Sidebar = THEME_RGB(236, 222, 194, 1);      // the tab bar, the description card
    t.Surface = THEME_RGB(255, 249, 236, 1);      // rows, fields, buttons: a lighter paper
    t.SurfaceHover = THEME_RGB(255, 241, 204, 1);
    t.Accent = THEME_RGB(245, 184, 28, 1);        // the title's gold: value boxes, the primary button
    t.AccentRest = THEME_RGB(228, 210, 172, 1);
    t.Box = THEME_RGB(240, 227, 201, 1);
    t.BoxHot = THEME_RGB(250, 214, 112, 1);
    t.AccentHot = THEME_RGB(248, 198, 64, 1);
    t.AccentTint = THEME_RGB(170, 30, 36, 0.14f);  // the selected tab: the cover's red, faint
    t.AccentDeep = THEME_RGB(218, 196, 156, 1);
    t.AccentSoft = THEME_RGB(176, 32, 38, 1);     // a value that isn't the default: the cover's red
    t.Gold = THEME_RGB(28, 155, 239, 1);          // the cursor: the game's blue brackets
    t.Text = THEME_RGB(74, 47, 29, 1);            // brown ink
    t.TextDim = THEME_RGB(138, 106, 78, 1);
    t.TextOff = THEME_RGB(188, 165, 136, 1);
    t.Line = THEME_RGB(74, 47, 29, 0.16f);
    t.Warn = THEME_RGB(217, 120, 30, 1);
    t.Tint = THEME_RGB(74, 47, 29, 1);
    t.Cover = THEME_RGB(166, 28, 36, 1);          // the book's red cover: the tab bar
    t.CoverText = THEME_RGB(255, 236, 196, 1);
    t.light = true;
}

// The in-game menu (owner 2026-12-06: the HTML / CSS mockup "Options - Audio Menu-updated.html", theme.h g_ov):
// black, grey text, the gold accent. The book of 2026-12-04 (dividers, pages, the page turn) is gone; the live
// picture and the zoom into it stay (owner: the picture at the bottom right).
bool g_ov;
static bool overlay_mode(void) { return game_is_yoshi() || g_setup.load(); }  // (the start pages too, setup.mm: no game is loaded yet)
static void theme_overlay(void) {
    Theme &t = g_theme;
    t.Panel = THEME_RGB(0, 0, 0, 1);              // --bg
    t.Sidebar = THEME_RGB(18, 19, 21, 1);         // dropdown lists, cards
    t.Surface = THEME_RGB(29, 30, 33, 1);         // fields, buttons (.category-tab's dark)
    t.SurfaceHover = THEME_RGB(50, 52, 56, 1);
    t.Accent = ImGui::ColorConvertU32ToFloat4(ov_col(OV_ACCENT, 1));        // --accent
    t.AccentRest = THEME_RGB(90, 60, 40, 1);
    t.Box = THEME_RGB(29, 30, 33, 1);
    t.BoxHot = THEME_RGB(60, 40, 26, 1);
    t.AccentHot = THEME_RGB(255, 210, 77, 1);     // --accent-bright
    t.AccentTint = ImGui::ColorConvertU32ToFloat4(ov_col(OV_ACCENT, 0.22f));  // --accent-soft
    t.AccentDeep = THEME_RGB(40, 41, 45, 1);
    t.AccentSoft = THEME_RGB(255, 210, 77, 1);
    t.Gold = ImGui::ColorConvertU32ToFloat4(ov_col(OV_ACCENT, 1));          // the cursor: the accent
    t.Text = THEME_RGB(229, 229, 229, 1);         // --text-main
    t.TextDim = THEME_RGB(154, 156, 161, 1);      // --text-muted
    t.TextOff = THEME_RGB(110, 112, 117, 1);
    t.Line = THEME_RGB(255, 255, 255, 0.14f);     // --line-subtle
    t.Warn = THEME_RGB(224, 154, 43, 1);
    t.Tint = THEME_RGB(255, 255, 255, 1);
    t.Cover = THEME_RGB(0, 0, 0, 1);
    t.CoverText = THEME_RGB(167, 169, 173, 1);
    t.light = false;
}

static void style_colors(void);
static void style_init(void) {
    theme_book();
    ImGuiStyle &s = ImGui::GetStyle();
    ImGui::StyleColorsDark();
    s.WindowRounding = 16; s.FrameRounding = 8; s.GrabRounding = 8; s.TabRounding = 0; s.ChildRounding = 10;
    s.PopupRounding = 12; s.ScrollbarRounding = 8;
    s.WindowPadding = ImVec2(28, 24); s.FramePadding = ImVec2(16, 9); s.ItemSpacing = ImVec2(14, 12);
    s.WindowBorderSize = 1; s.ScrollbarSize = 12; s.TabBarBorderSize = 0;
    style_colors();
}
// the style's colours from g_theme (the start page's, or the in-game menu's: menu_render switches them)
static void style_colors(void) {
    ImGuiStyle &s = ImGui::GetStyle();
    ImVec4 *c = s.Colors, none(0, 0, 0, 0);
    // (the menu window: nearly opaque charcoal - see-through, the game's own menu showed through behind the rows, its
    // white plates reading as text running into them)
    c[ImGuiCol_WindowBg] = kPanelV;
    c[ImGuiCol_ChildBg] = none;
    c[ImGuiCol_PopupBg] = ImVec4(kPanelV.x, kPanelV.y, kPanelV.z, 0.99f);
    c[ImGuiCol_Border] = kLineV;
    c[ImGuiCol_Text] = kTextV;
    c[ImGuiCol_TextDisabled] = kTextDimV;
    c[ImGuiCol_FrameBg] = c[ImGuiCol_Button] = c[ImGuiCol_Header] = c[ImGuiCol_TableHeaderBg] = kSurfaceV;
    c[ImGuiCol_FrameBgHovered] = c[ImGuiCol_ButtonHovered] = c[ImGuiCol_HeaderHovered] = kSurfaceHoverV;
    c[ImGuiCol_FrameBgActive] = c[ImGuiCol_ButtonActive] = c[ImGuiCol_HeaderActive] = kAccentDeepV;
    c[ImGuiCol_PlotHistogram] = kAccentV;  // (progress bars)
    c[ImGuiCol_Tab] = c[ImGuiCol_TabSelected] = c[ImGuiCol_TabSelectedOverline] = none;
    c[ImGuiCol_TabDimmed] = c[ImGuiCol_TabDimmedSelected] = c[ImGuiCol_TabDimmedSelectedOverline] = none;
    c[ImGuiCol_TabHovered] = theme_tint(0.06f);
    c[ImGuiCol_CheckMark] = c[ImGuiCol_SliderGrabActive] = c[ImGuiCol_ScrollbarGrabActive] = kTextV;
    c[ImGuiCol_NavCursor] = kGoldV;  // (the controller / keyboard cursor: a coin-gold outline)
    c[ImGuiCol_SliderGrab] = theme_tint(0.75f);
    c[ImGuiCol_Separator] = kLineV;
    c[ImGuiCol_TableRowBg] = none;
    c[ImGuiCol_TableRowBgAlt] = theme_tint(0.03f);
    c[ImGuiCol_ScrollbarBg] = none;
    c[ImGuiCol_ScrollbarGrab] = theme_tint(0.14f);
    c[ImGuiCol_ScrollbarGrabHovered] = theme_tint(0.22f);
    c[ImGuiCol_TitleBg] = c[ImGuiCol_TitleBgActive] = c[ImGuiCol_WindowBg];
    c[ImGuiCol_ModalWindowDimBg] = ImVec4(0, 0, 0, 0.45f);
}


static ImFont *g_font_digits;  // 0-9 and %, large: the installer's percentage (setup.mm)
ImFont *menu_font_digits(void) { return g_font_digits ? g_font_digits : g_menu_font_big; }
// The fonts: the menu's and the overlays', each with the menu language's own script merged in (Korean, Chinese).
// Again when the menu's language changes (menu_render: the atlas rebuilt, its texture uploaded again).
static void load_fonts(void) {
    ImGuiIO &io = ImGui::GetIO();
    io.Fonts->Clear();
    g_font = g_font_big = g_menu_font = g_menu_font_big = g_font_digits = NULL;
    ImFontConfig cfg;
    cfg.OversampleH = 2;
    // The menu in another language (runtime/ui/i18n.h): its script merged into each font right after that font (ImGui
    // merges into the last one added) - only the characters its translation uses (a few hundred Hangul syllables, not
    // all 11,172: the atlas stays small). Malgun Gothic on Windows; Steam's Go Noto Kurrent on Linux.
    static ImVector<ImWchar> xranges;
    static char xfont[600];
    xranges.clear(), xfont[0] = 0;  // (again: the language changed)
    const bool cjk = !strcmp(i18n_lang(), "ko") || !strcmp(i18n_lang(), "zh-CN") || !strcmp(i18n_lang(), "ja");
    if (const char *all = cjk ? i18n_all_text() : NULL) {  // (the others: Latin-1, already in the fonts)
        ImFontGlyphRangesBuilder b;
        b.AddRanges(io.Fonts->GetGlyphRangesDefault());
        b.AddText(all);
        b.AddText("\xed\x95\x9c\xea\xb5\xad\xec\x96\xb4");  // (the language's own name in the menu)
        b.BuildRanges(&xranges);
        char steam1[600] = "", steam2[600] = "";
        if (const char *home = getenv("HOME")) {
            snprintf(steam1, sizeof steam1, "%s/.local/share/Steam/clientui/fonts/GoNotoKurrent-Regular.ttf", home);
            snprintf(steam2, sizeof steam2, "%s/.steam/steam/clientui/fonts/GoNotoKurrent-Regular.ttf", home);
        }
        // CJK translation fonts follow the menu language (Chinese needs a Han font, Hangul fonts lack the glyphs)
        const char *cands[8];
        int nc = 0;
        if (!strcmp(i18n_lang(), "zh-CN")) {
            cands[nc++] = "C:/Windows/Fonts/msyh.ttc";
            cands[nc++] = "C:/Windows/Fonts/simhei.ttf";
            cands[nc++] = steam1;
            cands[nc++] = steam2;
            cands[nc++] = "/usr/share/fonts/noto/NotoSansCJK-Regular.ttc";
            cands[nc++] = "/usr/share/fonts/opentype/noto/NotoSansCJK-Regular.ttc";
            cands[nc++] = "/usr/share/fonts/google-noto-sans-cjk-fonts/NotoSansCJK-Regular.ttc";
        } else if (!strcmp(i18n_lang(), "ja")) {  // (Noto Sans CJK's first face is the Japanese one)
            cands[nc++] = "C:/Windows/Fonts/meiryo.ttc";
            cands[nc++] = "C:/Windows/Fonts/YuGothM.ttc";
            cands[nc++] = "C:/Windows/Fonts/msgothic.ttc";
            cands[nc++] = "/usr/share/fonts/google-noto-sans-cjk-fonts/NotoSansCJK-Regular.ttc";
            cands[nc++] = "/usr/share/fonts/opentype/noto/NotoSansCJK-Regular.ttc";
            cands[nc++] = "/usr/share/fonts/noto-cjk/NotoSansCJK-Regular.ttc";
            cands[nc++] = steam1;
            cands[nc++] = steam2;
        } else {
            cands[nc++] = "C:/Windows/Fonts/malgun.ttf";
            cands[nc++] = steam1;
            cands[nc++] = steam2;
            cands[nc++] = "/usr/share/fonts/nanum/NanumGothic.ttf";
            cands[nc++] = "/usr/share/fonts/truetype/nanum/NanumGothic.ttf";
            cands[nc++] = "/System/Library/Fonts/AppleSDGothicNeo.ttc";
            cands[nc++] = "/usr/share/fonts/google-noto-sans-cjk-fonts/NotoSansCJK-Regular.ttc";
        }
        for (int ci = 0; ci < nc; ci++) {
            const char *p = cands[ci];
            if (!p || !*p) continue;
            if (FILE *f = fopen(p, "rb")) { fclose(f); snprintf(xfont, sizeof xfont, "%s", p); break; }
        }
        if (xfont[0]) LOG("[i18n] menu font for %s: %s\n", i18n_lang(), xfont);
    }
    auto merge = [&](float px) {
        if (!xfont[0]) return;
        ImFontConfig m = cfg;
        m.MergeMode = true;
        m.OversampleH = 1;
        io.Fonts->AddFontFromFileTTF(xfont, px, &m, xranges.Data);
    };
    const char *paths[] = {"/System/Library/Fonts/Avenir Next.ttc", "/System/Library/Fonts/Helvetica.ttc",
                           "C:/Windows/Fonts/segoeui.ttf", "/usr/share/fonts/truetype/dejavu/DejaVuSans.ttf",
                           "/usr/share/fonts/TTF/DejaVuSans.ttf", "/usr/share/fonts/dejavu-sans-fonts/DejaVuSans.ttf"};
    for (const char *p : paths) {
        if (FILE *f = fopen(p, "rb")) fclose(f);  // a missing file is an assertion in ImGui, not a NULL return
        else continue;
        if (!g_font) { g_font = io.Fonts->AddFontFromFileTTF(p, 34, &cfg); if (g_font) merge(34); }
        if (g_font && !g_font_big) {
            ImFontConfig b = cfg; b.FontNo = 0;
            g_font_big = io.Fonts->AddFontFromFileTTF(p, 56, &b);
            if (g_font_big) merge(56);
        }
    }
    // the menu window itself: Roboto Medium (third_party/imgui/misc/fonts, Apache 2.0); the FPS counter, overlays and
    // on-screen keyboard keep the fonts above
    char menu_font[1024];
    if (const char *f = getenv("RECOMP_MENU_FONT")) strlcpy(menu_font, f, sizeof menu_font);  // (test) another face
    if (getenv("RECOMP_MENU_FONT") ||
        rt_resource("Roboto-Medium.ttf", "third_party/imgui/misc/fonts/Roboto-Medium.ttf", menu_font, sizeof menu_font)) {
        g_menu_font = io.Fonts->AddFontFromFileTTF(menu_font, 36, &cfg);
        if (g_menu_font) merge(36);
        g_menu_font_big = io.Fonts->AddFontFromFileTTF(menu_font, 58, &cfg);
        if (g_menu_font_big) merge(58);
        static const ImWchar digits[] = {'%', '%', '0', '9', 0};
        g_font_digits = io.Fonts->AddFontFromFileTTF(menu_font, 140, &cfg, digits);
    }
    if (!g_font) g_font = io.Fonts->AddFontDefault();
    if (!g_font_big) g_font_big = g_font;
    if (!g_menu_font || !g_menu_font_big) g_menu_font = g_font, g_menu_font_big = g_font_big;
}

// The menu drawn by SDL's own renderer, without Vulkan (setup.mm error_run: the driver may be what failed): set before the
// first menu_render, for the whole process
static SDL_Renderer *g_soft;
extern "C" void menu_soft_start(SDL_Renderer *r) { g_soft = r; }
static uint64_t soft_texture(const void *rgba, int w, int h) {
    SDL_Texture *t = SDL_CreateTexture(g_soft, SDL_PIXELFORMAT_ABGR8888, SDL_TEXTUREACCESS_STATIC, w, h);
    if (!t) return 0;
    SDL_UpdateTexture(t, NULL, rgba, w * 4);
    SDL_SetTextureBlendMode(t, SDL_BLENDMODE_BLEND);
    return (uint64_t)(uintptr_t)t;
}
static void soft_draw(const ImDrawData *dd) {
    static std::vector<SDL_FColor> col;
    for (const ImDrawList *l : dd->CmdLists) {
        const ImDrawVert *v = l->VtxBuffer.Data;
        col.resize((size_t)l->VtxBuffer.Size);
        for (int i = 0; i < l->VtxBuffer.Size; i++) {
            ImU32 c = v[i].col;
            col[(size_t)i] = {(c & 255) / 255.0f, (c >> 8 & 255) / 255.0f, (c >> 16 & 255) / 255.0f, (c >> 24) / 255.0f};
        }
        for (const ImDrawCmd &c : l->CmdBuffer) {
            if (c.UserCallback || !c.ElemCount) continue;
            SDL_Rect r = {(int)c.ClipRect.x, (int)c.ClipRect.y, (int)(c.ClipRect.z - c.ClipRect.x), (int)(c.ClipRect.w - c.ClipRect.y)};
            if (r.w <= 0 || r.h <= 0) continue;
            SDL_SetRenderClipRect(g_soft, &r);
            const ImDrawVert *b = v + c.VtxOffset;
            SDL_RenderGeometryRaw(g_soft, (SDL_Texture *)(uintptr_t)c.GetTexID(), &b->pos.x, sizeof *b, col.data() + c.VtxOffset, sizeof(SDL_FColor),
                                  &b->uv.x, sizeof *b, l->VtxBuffer.Size - (int)c.VtxOffset, l->IdxBuffer.Data + c.IdxOffset, (int)c.ElemCount, sizeof(ImDrawIdx));
        }
    }
    SDL_SetRenderClipRect(g_soft, NULL);
}

#ifdef __APPLE__
static void init(id<MTLDevice> dev) {
#else
static void init(void) {
#endif
    IMGUI_CHECKVERSION();
    g_ctx = ImGui::CreateContext();
    ImGui::SetCurrentContext(g_ctx);
    ImGuiIO &io = ImGui::GetIO();
    io.KeyRepeatDelay = 0.45f;
    io.KeyRepeatRate = 0.10f;
    io.ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard | ImGuiConfigFlags_NavEnableGamepad;
    io.BackendFlags |= ImGuiBackendFlags_HasGamepad;
    io.IniFilename = NULL;
    load_fonts();
    style_init();
#ifdef __APPLE__
    ImGui_ImplMetal_Init(dev);
#else
    if (g_soft) {
        unsigned char *px;
        int w, h;
        io.BackendFlags |= ImGuiBackendFlags_RendererHasVtxOffset;
        io.Fonts->GetTexDataAsRGBA32(&px, &w, &h);
        io.Fonts->SetTexID((ImTextureID)soft_texture(px, w, h));
    } else vk_imgui_backend_init();
#endif
    g_inited = true;
}

static void drain_events(ImGuiIO &io) {
    pthread_mutex_lock(&q_lock);
    std::vector<QEvent> ev;
    ev.swap(q_events);
    pthread_mutex_unlock(&q_lock);
    g_rec_frame.store(ImGui::GetFrameCount());
    for (const QEvent &q : ev) {
        if (g_rec.load()) switch (q.kind) {  // (the menu recorder: what reached the menu this frame)
        case QEvent::KEY: menu_rec("  menu gets %s %s", ImGui::GetKeyName(q.key), q.down ? "down" : "up"); break;
        case QEvent::ANALOG: menu_rec("  menu gets %s %.2f", ImGui::GetKeyName(q.key), q.value); break;
        case QEvent::MOUSE_BUTTON: menu_rec("  menu gets mouse button %d %s", q.button, q.down ? "down" : "up"); break;
        case QEvent::WHEEL: menu_rec("  menu gets wheel %.1f,%.1f", q.x, q.y); break;
        case QEvent::RESET: menu_rec("  menu input reset"); break;
        default: break;
        }
        switch (q.kind) {
        case QEvent::KEY: io.AddKeyEvent(q.key, q.down); break;
        case QEvent::ANALOG: io.AddKeyAnalogEvent(q.key, q.value > 0.1f, q.value); break;
        case QEvent::MOUSE_POS: io.AddMousePosEvent(q.x, q.y); break;
        case QEvent::MOUSE_BUTTON: io.AddMouseButtonEvent(q.button, q.down); break;
        case QEvent::WHEEL: io.AddMouseWheelEvent(q.x, q.y); break;
        case QEvent::TEXT: io.AddInputCharactersUTF8(q.text); break;
        case QEvent::RESET: io.ClearEventsQueue(); io.ClearInputKeys(); io.ClearInputMouse(); break;
        }
    }
}

// Section header: in the accent, capitals, as the option rows' sections (option_rows.mm opt_section).
static void header(const char *t) {
    t = tr(t);
    char up[96];
    snprintf(up, sizeof up, "%s", t);
    tr_upper(up);
    ImGui::Dummy(ImVec2(0, 4));
    ImGui::TextColored(kTextDimV, "%s", up);
    ImGui::Separator();
    ImGui::Spacing();
}

static void hint(const char *t) {
    ImGui::PushTextWrapPos(0);
    ImGui::TextDisabled("%s", tr(t));
    ImGui::PopTextWrapPos();
}

// A row with a label on the left and a choice of options on the right (dpad left/right cycles).
// reserve: room kept free right of the combo (a button on the same line)
static bool choice(const char *label, int *value, const char *const *names, int n, float reserve = 0) {
    ImGui::PushID(label);
    ImGui::AlignTextToFramePadding();
    ImGui::TextUnformatted(tr(label));
    ImGui::SameLine(ImGui::GetContentRegionAvail().x * 0.45f);
    bool changed = false;
    ImGui::SetNextItemWidth(reserve > 0 ? -reserve : -1);
    if (ImGui::BeginCombo("##c", tr(names[*value]))) {
        for (int i = 0; i < n; i++) {
            ImGui::PushID(i);
            if (ImGui::Selectable(tr(names[i]), i == *value)) { *value = i; changed = true; }
            ImGui::PopID();
            if (i == *value) ImGui::SetItemDefaultFocus();
        }
        ImGui::EndCombo();
    }
    if (ImGui::IsItemFocused() && !ImGui::IsPopupOpen("##c")) {
        for (ImGuiKey k : {ImGuiKey_GamepadDpadLeft, ImGuiKey_GamepadDpadRight, ImGuiKey_GamepadLStickLeft,
                           ImGuiKey_GamepadLStickRight, ImGuiKey_LeftArrow, ImGuiKey_RightArrow})
            ImGui::SetKeyOwner(k, ImGui::GetItemID());  // (left / right are the row's: no sideways jump to a tab)
        if (ImGui::IsKeyPressed(ImGuiKey_GamepadDpadRight) || ImGui::IsKeyPressed(ImGuiKey_RightArrow)) {
            *value = (*value + 1) % n; changed = true;
        }
        if (ImGui::IsKeyPressed(ImGuiKey_GamepadDpadLeft) || ImGui::IsKeyPressed(ImGuiKey_LeftArrow)) {
            *value = (*value + n - 1) % n; changed = true;
        }
    }
    ImGui::PopID();
    if (const OptionNote *note = option_note(label)) {  // (the recommendation, plain English: option_notes.h)
        ImGui::PushTextWrapPos(0);
        ImGui::TextDisabled("%s %s", tr("Recommended:"), tr(note->recommended));
        ImGui::PopTextWrapPos();
    }
    return changed;
}

static bool toggle(const char *label, bool *v) {
    const char *names[] = {"Off", "On"};
    int i = *v;
    bool ch = choice(label, &i, names, 2);
    *v = i;
    return ch;
}

// A row with a label on the left and a slider on the right (owner 2026-11-19: "control over it, like Eden"): drag or
// click with the mouse; with the keyboard or a controller, Left / Right step by `step` while the row is selected, and
// A / Enter lets it be dragged. fmt: printf for the value (one %d), e.g. "%d%%".
static bool slider(const char *label, int *value, int lo, int hi, int step, const char *fmt) {
    ImGui::PushID(label);
    ImGui::AlignTextToFramePadding();
    ImGui::TextUnformatted(tr(label));
    ImGui::SameLine(ImGui::GetContentRegionAvail().x * 0.45f);
    ImGui::SetNextItemWidth(-1);
    bool changed = ImGui::SliderInt("##s", value, lo, hi, fmt, ImGuiSliderFlags_AlwaysClamp);
    if (ImGui::IsItemFocused() && !ImGui::IsItemActive()) {
        for (ImGuiKey k : {ImGuiKey_GamepadDpadLeft, ImGuiKey_GamepadDpadRight, ImGuiKey_GamepadLStickLeft,
                           ImGuiKey_GamepadLStickRight, ImGuiKey_LeftArrow, ImGuiKey_RightArrow})
            ImGui::SetKeyOwner(k, ImGui::GetItemID());  // (left / right are the row's: no sideways jump to a tab)
        int v = *value;
        if (ImGui::IsKeyPressed(ImGuiKey_GamepadDpadRight) || ImGui::IsKeyPressed(ImGuiKey_RightArrow)) v += step;
        if (ImGui::IsKeyPressed(ImGuiKey_GamepadDpadLeft) || ImGui::IsKeyPressed(ImGuiKey_LeftArrow)) v -= step;
        v = v < lo ? lo : v > hi ? hi : v;
        if (v != *value) { *value = v; changed = true; }
    }
    ImGui::PopID();
    if (const OptionNote *note = option_note(label)) {
        ImGui::PushTextWrapPos(0);
        ImGui::TextDisabled("%s %s", tr("Recommended:"), tr(note->recommended));
        ImGui::PopTextWrapPos();
    }
    return changed;
}

extern "C" void renderer_get_scale(float *sx, float *sy);
#ifndef __APPLE__
extern "C" void vk_request_swapchain_remake(void);
#endif
extern "C" void output_scale_preview(double dw, double dh, double want, int mode, double *w, double *h);
extern "C" int input_pad_family(void);  // runtime/hle/input.c
extern "C" int prompts_handheld(void);  // runtime/hle/bindings.c
// ... 3: a Steam Deck's own buttons (L1 / R1, its pictures) for its Xbox-style controller, which is Steam's of them
static int menu_pad_family(void) { int f = input_pad_family(); return f == 1 && prompts_handheld() == 2 ? 3 : f; }
extern "C" bool kbprompts_active(void);  // runtime/nvn/kbprompts.c (keyboard / mouse icons shown now)
extern "C" int kbprompts_resolved(void);  // runtime/nvn/kbprompts.c (the PROMPTS_* shown now)
extern "C" void input_stick_now(int right, float *x, float *y);  // runtime/hle/input.c
extern "C" double output_scale_dynamic_factor(void);
extern "C" float game_wide_shape(void);  // (hle/game_wide.c)
extern "C" double output_game_w(void), output_game_h(void);  // runtime/nvn/output_scale.c (1920 x 1080 docked)
extern "C" bool vk_prepare_requested(void);       // runtime/nvn/vulkan/device.c (the menu's Compile shaders)
extern "C" void vk_prepare_request(bool on);
#ifndef __APPLE__
extern "C" bool vk_gpu_is_nvidia(void);
extern "C" void vk_samplers_settings_changed(void);  // (textures.c: Anisotropic filtering / Texture detail, live)     // runtime/nvn/vulkan/device.c
extern "C" bool vk_temporal_enabled(void);  // runtime/nvn/vulkan/dlss_probe.c
extern "C" bool vk_fsr2_available(void);    // runtime/nvn/vulkan/fsr2.c
#endif
#ifdef _WIN32
extern "C" bool vk_fsr3_available(void);
extern "C" bool vk_fsr4_available(void);
extern "C" bool vk_xess_available(void);
extern "C" bool vk_dlss_available(void);   // runtime/nvn/vulkan/dlss_probe.c
#endif

#ifndef __APPLE__
#define VK_NAME_MAX 256  // (VK_MAX_PHYSICAL_DEVICE_NAME_SIZE)
extern "C" int vk_gpu_list(const char *names[8]);   // runtime/nvn/vulkan/device.c
extern "C" const char *vk_gpu_in_use(void);
extern "C" int vk_hdr_state(void);  // (device.c: 0 no HDR10 from the display, 1 offered, 2 the window is HDR10)
extern "C" void vk_tex_memory(uint64_t out[3]);  // (textures.c: the game's textures' bytes by kind)
#endif

#ifndef __APPLE__
static VulkanOverlayStats menu_stats(void) { return vk_overlay_stats(); }
// The memory a choice takes, worked out from what the game holds now (textures.c vk_tex_memory: its targets at the
// internal resolution and its shadow maps) and, for what isn't the game's (the upscalers, frame generation), from the
// pixels they work on. "About": drivers round and keep their own.
static std::string mem_mb(double bytes) {
    char b[32];
    double mb = bytes / 1048576.0;
    if (mb >= 1024) snprintf(b, sizeof b, "%.1f GB", mb / 1024);
    else snprintf(b, sizeof b, "%.0f MB", mb < 1 ? 1 : mb);
    return b;
}
static void mem_note_resolution(void) {
    VulkanOverlayStats s = vk_overlay_stats();
    uint64_t t[3];
    vk_tex_memory(t);
    double px = (double)s.render_w * s.render_h, out = (double)s.out_w * s.out_h;
    if (px <= 0 || out <= 0 || !t[0]) return;
    double per = t[0] / px;
    std::string n = std::string(tr("Graphics memory for the picture:")) + " " + mem_mb(t[0]) + " " + tr("now") + " (" +
                    std::to_string(s.render_w) + " x " + std::to_string(s.render_h) + "). 75%: ~" + mem_mb(per * out * 0.5625) +
                    ", 100%: ~" + mem_mb(per * out) + ", 2x: ~" + mem_mb(per * out * 4) + ", 4x: ~" + mem_mb(per * out * 16) + ".";
    opt_next_note(n.c_str());
}
static void mem_note_shadows(void) {
    uint64_t t[3];
    vk_tex_memory(t);
    int q = g_settings.shadow_quality;
    double f2 = q == 2 ? 16 : q == 1 ? 4 : 1;
    double base = t[1] ? t[1] / f2 : 20.0 * 1048576;  // (Switch: not told apart from the other textures - about 20 MB)
    std::string n = std::string(tr("Graphics memory for the shadow maps:")) + " Switch ~" + mem_mb(base) + ", High ~" +
                    mem_mb(base * 4) + ", Ultra ~" + mem_mb(base * 16) + ".";
    opt_next_note(n.c_str());
}
static void mem_note_pixels(const char *what, double bytes_per_px, bool output) {
    VulkanOverlayStats s = vk_overlay_stats();
    double px = output ? (double)s.out_w * s.out_h : (double)s.render_w * s.render_h;
    if (px <= 0) return;
    std::string n = std::string(tr(what)) + " ~" + mem_mb(px * bytes_per_px) + " " + tr("at this resolution") + ".";
    opt_next_note(n.c_str());
}
#else
// macOS: the Metal backend has no Vulkan memory stats (vk_overlay_stats / vk_tex_memory), so the memory bars and
// notes are skipped. The tabs below call them unconditionally (main builds only Linux/Windows).
static VulkanOverlayStats menu_stats(void) { return VulkanOverlayStats{}; }
static void mem_note_resolution(void) {}
static void mem_note_shadows(void) {}
static void mem_note_pixels(const char *what, double bytes_per_px, bool output) { (void)what, (void)bytes_per_px, (void)output; }
#endif

// Under the live picture (option_rows.mm ov_page_right): the frame rate, and what is in use of the graphics card's memory and
// of the PC's (all programs'), red near the limit. Rows as the options' (owner 2026-12-24: the memory was a
// section of Display, the frame rate on the picture). From x0 to x1; returns where they end
float menu_numbers(ImDrawList *dl, float x0, float x1, float y) {
    float u = ov_unit(), ln = ov_line(u), fs = ImGui::GetFontSize(), rh = 36 * u, bw = fminf(134 * u, (x1 - x0) * 0.36f);
    ImFont *f = ImGui::GetFont();
    VulkanOverlayStats s = menu_stats();
    char t[3][64];
    snprintf(t[0], sizeof t[0], "%.0f", ImGui::GetIO().Framerate);
    snprintf(t[1], sizeof t[1], "%.1f / %.1f GB", s.vram_mib / 1024.0, s.vram_budget_mib / 1024.0);
    snprintf(t[2], sizeof t[2], "%.1f / %.1f GB", s.ram_used_mib / 1024.0, s.ram_total_mib / 1024.0);
    const struct { const char *label; double used, total; } rows[3] = {
        {"FPS", 0, 0}, {tr("Graphics memory"), (double)s.vram_mib, (double)s.vram_budget_mib},
        {tr("System memory"), (double)s.ram_used_mib, (double)s.ram_total_mib}};
    dl->AddRectFilled(ImVec2(x0, y - ln), ImVec2(x1, y), ov_col(255, 255, 255, 0.11f));
    for (int i = 0; i < 3; i++) {
        if (i && rows[i].total <= 0) continue;
        float cy = y + rh * 0.5f, bx = i ? x1 - bw : x1, vr = i ? bx - 12 * u : x1;
        float vw = f->CalcTextSizeA(fs, FLT_MAX, 0, t[i]).x, room = vr - vw - 10 * u - x0, ls = fs;
        float lw = f->CalcTextSizeA(fs, FLT_MAX, 0, rows[i].label).x;
        if (lw > room && lw > 0) ls = fs * fmaxf(0.7f, room / lw);
        dl->AddText(f, ls, ImVec2(x0, cy - ls * 0.5f), ov_col(214, 215, 218), rows[i].label);
        dl->AddText(f, fs, ImVec2(vr - vw, cy - fs * 0.5f), ov_col(255, 255, 255), t[i]);
        if (i) {
            float k = (float)fmin(rows[i].used / rows[i].total, 1);
            dl->AddRectFilled(ImVec2(bx, cy - 2 * u), ImVec2(x1, cy + 2 * u), ov_col(255, 255, 255, 0.12f));
            dl->AddRectFilled(ImVec2(bx, cy - 2 * u), ImVec2(bx + bw * k, cy + 2 * u), k < 0.9f ? ov_col(OV_ACCENT) : ov_col(229, 72, 77));
        }
        y += rh;
        dl->AddRectFilled(ImVec2(x0, y - ln), ImVec2(x1, y), ov_col(255, 255, 255, 0.11f));
    }
    return y;
}

// A choice whose stored value may be "Auto" (auto_v): the list holds only real values (vals / names), and Auto shows as
// the one it stands for now (resolved_v) - a pick stores that value. Two values: a switch; more: a dropdown (option_rows).
static bool opt_choice_resolved(const char *label, int *v, int auto_v, const int *vals, const char *const *names, int n,
                                int resolved_v, const char *desc) {
    int now = *v == auto_v ? resolved_v : *v, idx = 0, def = 0;
    for (int i = 0; i < n; i++) {
        if (vals[i] == now) idx = i;
        if (vals[i] == resolved_v) def = i;
    }
    if (!opt_choice(label, &idx, names, n, def, desc, false)) return false;
    *v = vals[idx];
    return true;
}

// the game's language Auto stands for now: the language code it serves (settings_language) as an index
static int language_resolved(void) {
    const char *c = settings_language();
    for (int i = 1; i < N_LANGUAGES; i++)
        if (!strcmp(c, g_language_codes[i])) return i;
    for (int i = 1; i < N_LANGUAGES; i++)  // ("en" -> the first English)
        if (!strncmp(c, g_language_codes[i], 2)) return i;
    return 1;
}

// Display's last sections: the FPS counter and the performance overlay (owner 2026-12-24: from Performance, a tab that is gone;
// its shaders are on the Game page)
static void overlay_rows(void) {
#ifdef _WIN32
    opt_section("Optimizations");
    {   // NVIDIA Reflex (sl_glue.cpp): the CPU waits just before a frame instead of queuing ahead - less input delay
        static const char *lln[] = {"Off", "On", "On + Boost"};
        bool nv = vk_gpu_is_nvidia();
        if (!nv) opt_disable_next();
        opt_next_notice(nv ? "Applies the next time the game starts." : "NVIDIA graphics cards only: not available with this one.");
        opt_choice("Low latency (NVIDIA Reflex)", &g_settings.low_latency, lln, 3, 0,
                   nv ? "Less delay between your input and the picture: the game starts each frame as late as it can "
                        "instead of queuing frames ahead. Boost also keeps the GPU clocks up. Always on with DLSS frame "
                        "generation. Applies the next time the game starts."
                      : "NVIDIA graphics cards only: not available with this one.");
    }
#endif
    opt_section("Frame rate counter");
    opt_toggle("Show FPS", &g_settings.show_fps, false, "Shows the frame rate in the top right corner.");
    opt_section("Performance overlay");
    opt_toggle("Performance overlay", &g_settings.performance_overlay, false,
               "Shows the frame rate and frame times with a graph, GPU / CPU / memory use, temperatures and power where "
               "your PC reports them, and the upscaler and resolution. Hidden while this menu is open. "
               "Choose its parts below.");
    {
        static const char *const corners[OVERLAY_CORNER_COUNT] = {"Top right", "Top left", "Bottom right", "Bottom left"};
        static const char *const sizes[3] = {"Small", "Medium", "Large"};
        if (!g_settings.performance_overlay) opt_disable_next();
        opt_choice("Overlay position", &g_settings.overlay_corner, corners, OVERLAY_CORNER_COUNT, OVERLAY_BOTTOM_LEFT,
                   "The corner of the picture the performance overlay sits in.");
        if (!g_settings.performance_overlay) opt_disable_next();
        opt_choice("Overlay size", &g_settings.overlay_size, sizes, 3, 1, "The size of the performance overlay's text.");
        float opacity = (float)g_settings.overlay_opacity;
        if (!g_settings.performance_overlay) opt_disable_next();
        if (opt_slider("Overlay background", &opacity, 0, 100, 10, 80, "%g%%",
                       "How solid the overlay's background is. 0% shows only the text."))
            g_settings.overlay_opacity = (int)(opacity + 0.5f);
        struct { const char *label; bool *on; const char *help; } parts[] = {
            {"Show GPU", &g_settings.overlay_gpu, "GPU use, temperature, power draw, video memory and clock speed. "
             "Temperature, power and clock need an NVIDIA card, or Linux with an AMD or Intel one."},
            {"Show CPU", &g_settings.overlay_cpu, "CPU use, the game's own share of it, and on Linux the CPU's temperature."},
            {"Show memory", &g_settings.overlay_ram, "The PC's memory in use, and the game's own."},
            {"Show frame time graph", &g_settings.overlay_graph, "A line of the last frames' times: flat when the game runs evenly, a spike at each hitch."},
            {"Show hardware names", &g_settings.overlay_hardware, "The names of the graphics card and the processor."},
            {"Show upscaler and resolution", &g_settings.overlay_render, "The upscaler and anti-aliasing in use, and the game's internal resolution next to its size on screen."},
        };
        for (auto &part : parts) {
            if (!g_settings.performance_overlay) opt_disable_next();
            opt_toggle(part.label, part.on, true, part.help);
        }
    }
}

static void tab_display(void) {
    float scale = ImGui::GetFontSize() / 34;
    opt_begin("##video", scale);
    opt_section("Display");
    pthread_mutex_lock(&g_displays_mutex);
    if (!g_displays.empty()) {
        std::vector<const char *> labels;
        for (const DisplayChoice &d : g_displays) labels.push_back(d.label);
        int selected = g_settings.monitor >= 0 && g_settings.monitor < (int)labels.size() ? g_settings.monitor : 0;
        opt_next_dropdown();
        if (opt_choice("Monitor", &selected, labels.data(), (int)labels.size(), 0,
                       "Moves the game to the selected display. Works in windowed, borderless and exclusive fullscreen. "
                       "Current display leaves window placement to you. Display numbers follow the connected display list; "
                       "select again if that list changes. An unavailable display falls back to the primary display.")) {
            g_settings.monitor = selected;
            menu_request_window_apply();
        }
    }
    pthread_mutex_unlock(&g_displays_mutex);
#ifndef __APPLE__
    {   // the graphics card, by its name (device.c gpu_score; read at start)
        const char *gpus[8];
        int ng = vk_gpu_list(gpus);
        if (ng > 1 || g_settings.gpu[0]) {
            static char gl[9][VK_NAME_MAX + 16];
            const char *gp[9];
            static const char *in_use = vk_gpu_in_use();  // (the one this start picked)
            // (the cards only: with none picked, the one this start uses - the dedicated card over integrated)
            int sel = 0, n = 0, def = 0;
            for (int i = 0; i < ng; i++, n++) {
                snprintf(gl[n], sizeof gl[n], "%s", gpus[i]);
                gp[n] = gl[n];
                if (!strcmp(in_use, gpus[i])) def = n;
            }
            sel = def;
            for (int i = 0; i < n; i++) if (g_settings.gpu[0] && !strcmp(g_settings.gpu, gp[i])) sel = i;
            bool pending = strcmp(g_settings.gpu[0] ? g_settings.gpu : in_use, in_use) != 0;
            char d[600];
            snprintf(d, sizeof d, tr_fmt("Which graphics card draws the game. Until you pick one, a dedicated card is used over "
                                         "integrated graphics. Choose another for a laptop that starts on the wrong one, or to "
                                         "compare. In use: %s.%s"), in_use,
                     pending ? tr("\n\nApplies when the game starts again.") : "");
            opt_next_dropdown();
            if (n && opt_choice("Graphics card", &sel, gp, n, def, d, false))
                snprintf(g_settings.gpu, sizeof g_settings.gpu, "%s", gp[sel]);
        }
    }
#endif
    static const char *window_modes[] = {"Windowed", "Borderless", "Exclusive fullscreen"};
    if (opt_choice("Display mode", &g_settings.window_mode, window_modes, WINDOW_MODE_COUNT, BORDERLESS,
                   "Borderless uses the desktop's resolution. Exclusive fullscreen requests a monitor display mode. "
                   "F11 and Alt+Enter toggle between the window and your last fullscreen mode."))
        g_want_window_apply.store(true);
    {   // the monitor's own modes, by their exact sizes and rates (refresh_modes)
        pthread_mutex_lock(&g_displays_mutex);
        std::vector<ModeSize> sizes = g_mode_sizes;
        std::vector<int> rates = g_mode_rates;
        ModeSize desk = g_desktop_size;
        int desk_rate = g_desktop_rate;
        pthread_mutex_unlock(&g_displays_mutex);
        // Automatic, then the usual sizes this monitor has, the smallest first, and its own (owner 2026-12-24: it listed all
        // of a monitor's modes, largest first - 25 on a laptop, down to 640 x 480, and its own size twice). In the
        // screen's pixels (display_w, display_h: too)
        static const int usual[][2] = {{1280, 720}, {1280, 800}, {1366, 768}, {1440, 900}, {1600, 900}, {1680, 1050}, {1920, 1080},
                                       {1920, 1200}, {2560, 1080}, {2560, 1440}, {2560, 1600}, {3440, 1440}, {3840, 1600},
                                       {3840, 2160}, {5120, 1440}, {5120, 2160}, {5120, 2880}, {7680, 4320}};
        std::vector<std::pair<int, int>> list;
        for (const ModeSize &m : sizes)
            for (const auto &k : usual) if (m.pw == k[0] && m.ph == k[1]) list.push_back({m.pw, m.ph});
        if (desk.pw) list.push_back({desk.pw, desk.ph});
        if (g_settings.display_w) list.push_back({g_settings.display_w, g_settings.display_h});  // (one saved before)
        std::sort(list.begin(), list.end());
        list.erase(std::unique(list.begin(), list.end()), list.end());
        static char labels[32][48];
        const char *lp[32];
        int n = 0, sel = 0, aw = desk.pw, ah = desk.ph;
        // (Windowed: the window keeps its own size there - its pixels now, not the desktop's; owner 2026-12-06)
        if (g_settings.window_mode == WINDOWED) aw = (int)ImGui::GetIO().DisplaySize.x, ah = (int)ImGui::GetIO().DisplaySize.y;
        if (aw) snprintf(labels[n], sizeof labels[n], "%s (%d x %d)", tr("Automatic"), aw, ah);
        else snprintf(labels[n], sizeof labels[n], "%s", tr("Automatic"));
        lp[n] = labels[n], n++;
        for (const auto &m : list) {
            if (n >= 32) break;
            snprintf(labels[n], sizeof labels[n], "%d x %d", m.first, m.second);
            if (m.first == g_settings.display_w && m.second == g_settings.display_h) sel = n;
            lp[n] = labels[n], n++;
        }
        bool borderless = g_settings.window_mode == BORDERLESS;
        if (borderless) opt_disable_next();
        opt_next_dropdown();
        if (opt_choice("Display resolution", &sel, lp, n, 0,
                       "The window's size, or in exclusive fullscreen the monitor's mode - the sizes your monitor offers. "
                       "The first choice: in a window, the window's current size (it keeps the size you give it); in exclusive "
                       "fullscreen, the desktop's resolution. Borderless always uses the desktop resolution.")) {
            if (sel == 0) g_settings.display_w = g_settings.display_h = 0;
            else g_settings.display_w = list[sel - 1].first, g_settings.display_h = list[sel - 1].second;
            g_settings.display_resolution = DISPLAY_AUTO;
            g_want_window_apply.store(true);
        }
        static char rlabels[34][32];
        const char *rp[34];
        int rn = 0, rsel = 0;
        (void)desk_rate;
        // (the monitor's rates only: with none picked (0), the one it uses - the highest that is a multiple of the frame
        // rate, else the highest)
        int fps = settings_fps_hz(g_settings.frame_rate), best = -1, top = -1;
        for (size_t i = 0; i < rates.size() && i < 34; i++) {
            if (top < 0 || rates[i] > rates[top]) top = (int)i;
            if (fps > 0 && (rates[i] % fps <= 1 || rates[i] % fps >= fps - 1) && (best < 0 || rates[i] > rates[best])) best = (int)i;
        }
        int rdef = best >= 0 ? best : top >= 0 ? top : 0;
        for (int r : rates) {
            if (rn >= 34) break;
            snprintf(rlabels[rn], sizeof rlabels[rn], "%d Hz", r);
            if (r == g_settings.refresh_rate) rsel = rn;
            rp[rn] = rlabels[rn], rn++;
        }
        if (!g_settings.refresh_rate) rsel = rdef;
        if (!rn) snprintf(rlabels[0], sizeof rlabels[0], "%s", tr("The monitor's")), rp[0] = rlabels[0], rn = 1;
        if (g_settings.window_mode != EXCLUSIVE_FULLSCREEN) opt_disable_next();
        opt_next_dropdown();
        if (opt_choice("Refresh rate", &rsel, rp, rn, rdef,
                       "The monitor's refresh rate in exclusive fullscreen (windowed and borderless use the desktop's: change "
                       "it in your system's display settings). Until you pick one: the highest rate your monitor offers that "
                       "is a multiple of the frame rate (120 Hz on a 144 Hz monitor at 60 FPS), so every frame is shown for the same time - "
                       "the smoothest picture. Other rates (144 Hz at 60 FPS) show frames for uneven times: judder.")) {
            if (rsel < (int)rates.size()) g_settings.refresh_rate = rates[rsel];
            g_want_window_apply.store(true);
        }
    }
    {
        static const int order[] = {ASPECT_AUTO, ASPECT_16_9, ASPECT_16_10, ASPECT_21_9, ASPECT_32_9};
        static const char *asp[] = {"Automatic", "16:9", "16:10", "21:9", "32:9"};
        int pos = 0;
        for (int i = 0; i < 5; i++) if (order[i] == g_settings.aspect) pos = i;
        opt_choice("Aspect ratio", &pos, asp, 5, 0,
                   "The picture's shape. Automatic: 16:10 on a 16:10 screen (a Steam Deck, many laptops), 16:9 on any other. 16:9: the Switch's. 16:10 shows more above and below; 21:9 and 32:9 show more at the sides. Where your screen's shape is another, black bars fill the rest. Changes at once.");
        g_settings.aspect = order[pos];
    }
    {   // (hle/game_fps.c. Listed in order; the setting keeps its numbers: FPS_* in settings.h)
        static const int order[] = {FPS_60, FPS_120, FPS_144, FPS_240};
        static const char *fps[] = {"60 FPS", "120 FPS", "144 FPS", "240 FPS"};
        int pos = 0;
        for (int i = 0; i < 4; i++) if (order[i] == g_settings.frame_rate) pos = i;
        opt_next_dropdown();
        opt_choice("Frame rate", &pos, fps, 4, 0,
                   "How many images a second the game draws; it keeps its speed at every rate. Your screen's refresh rate has to be as high for you to see them all, and your graphics card has to manage them: where it doesn't, the game draws as many as it can. A lower Internal resolution helps.");
        g_settings.frame_rate = order[pos];
    }
#ifndef __APPLE__
    {
        // (Savage Wind Recomp's names and order - owner 2026-11-16; the setting keeps its numbers: settings.h VSYNC_*)
        static const char *vs[] = {"On", "Fast (Mailbox)", "Adaptive (Relaxed)", "Off"};
        static const int vs_mode[] = {VSYNC_ON, VSYNC_FAST, VSYNC_ADAPTIVE, VSYNC_OFF};
        int vi = 3;
        for (int i = 0; i < 4; i++) if (vs_mode[i] == g_settings.vsync) vi = i;
        if (opt_choice("VSync", &vi, vs, 4, 0,  /* (the default, On: settings.c) */
                       "On (the default): classic vsync - each frame waits for the screen's next refresh, no tearing (a late frame waits "
                       "a whole refresh; with G-Sync / FreeSync the screen follows the game instead). Fast (Mailbox): no "
                       "tearing and no waiting - the screen shows the newest finished frame at each refresh. Adaptive "
                       "(Relaxed): as On, but a late frame goes out at once (tearing only then). Off: frames "
                       "go out the moment they're done - the lowest input delay, with tearing. Where the GPU or driver "
                       "lacks one, the closest it has is used.")) {
            g_settings.vsync = vs_mode[vi];
            vk_request_swapchain_remake();
        }
    }
#endif
    // (the picture's shape is hle/game_wide.c's, below; field of view, wide HUD and dynamic resolution as Odyssey's port
    // had them aren't here, settings.c keeps them at the Switch's)
#ifndef __APPLE__
    // HDR (nvn/vulkan/device.c: an HDR10 window; maxwell/translate.c comp_main: the game's highlights kept above its
    // white, native - not an expansion of the finished picture) and the scene's colour grading (the same pass: the 3D
    // picture only, the HUD after it; SDR too). Settings as RenoDX names them.
    if (game_menu_hdr()) {  // (hidden: game_menu.c)
    opt_section("HDR");
    {
        int st = vk_hdr_state();  // (0: no HDR10 from this display, 1: offered, 2: the window is HDR10)
        char d[1400];  // (translated in parts: the lang files hold each)
        snprintf(d, sizeof d, "%s%s%s",
                 tr("Shows the game in HDR on an HDR display: the sun, lava, gems, coins and lit skies go brighter than "
                    "the game's white, as the game's own lighting has them, instead of being flattened into it. Below the "
                    "highlights the picture stays the game's. Changes at once."), st == 0 ? "\n\n" : "",
                 st == 0 ? tr("This display offers no HDR right now: turn HDR on in the system's display settings "
                              "(Windows: Settings > Display > Use HDR), then here.") : "");
        mem_note_pixels("Graphics memory for HDR:", 16, false);
        if (opt_toggle("HDR", &g_settings.hdr, false, d)) {
            vk_request_swapchain_remake();
            if (g_settings.hdr && !g_settings.hdr_calibrated) g_cal_pending = true, g_cal_wait = 120;
        }
    }
    if (vk_hdr_state() != 2) opt_disable_next();
    if (opt_button("Calibrate HDR", "Three steps that set HDR for your display: how bright it goes, how bright the game "
                                    "is and how bright the menus are."))
        hdr_cal_start();
    {
        static const char *tm[] = {"Vanilla", "HDR"};
        opt_choice("Tone mapper", &g_settings.hdr_tonemap, tm, 2, 1,
                   "HDR: the game's tone curve up to its highlights, then on up to Peak brightness - the highlights "
                   "the Switch flattens into white keep their detail and color. Vanilla: the game's own curve, nothing "
                   "above its white (the SDR picture shown on an HDR display).", false);
    }
    opt_int_slider("Peak brightness", &g_settings.hdr_peak, 400, 10000, 50, 1000, "%d nits",
            "Your display's brightest, in nits (its HDR peak; Windows' HDR Calibration app measures it). The "
            "brightest highlights roll off to it instead of clipping.");
    opt_int_slider("Game brightness", &g_settings.hdr_game_white, 80, 500, 1, 203, "%d nits",
            "How bright the game's white is in the 3D picture (\"paper white\"). 203: the HDR reference; higher for a "
            "bright room.");
    opt_int_slider("UI brightness", &g_settings.hdr_ui_white, 80, 500, 1, 203, "%d nits",
            "How bright the HUD, the game's menus and this menu are. Lower it if they glare next to the scene.");
    opt_toggle("SDR gamma emulation", &g_settings.hdr_eotf22, true,
               "On: the game's colors as an SDR display shows them (gamma 2.2) - its intended contrast, deeper "
               "shadows. Off: the sRGB curve - lifted, grayer shadows.");
    }
#endif
    overlay_rows();
    opt_end();
}

// Graphics: how sharp and clean the 3D image is (resolution, upscaling, anti-aliasing, DLSS, textures)
// (#227) Under the upscaler's mode: with a fixed Resolution the mode doesn't set the render size (device.c: only
// Match display and 100% let it) - said where the mode is chosen, not only in Resolution's description.
static void temporal_fixed_res_note(void) {
    if (g_settings.res_mode == RES_MATCH || g_settings.res_mode == RES_DISPLAY) return;
    opt_disable_next();
    opt_action("Mode's render size", "Not used: Resolution is fixed",
               "Quality, Balanced and Performance pick the render size only with Graphics > Resolution set to 100% or "
               "Match display. With a fixed resolution the game renders at that size whatever the mode (and at or above "
               "the display's size the upscaler only anti-aliases), so the modes perform the same.");
}

// (Yoshi) Unreal's own settings (hle/yoshi.c ym_settings), in the order the owner approved (2026-12-22)
static void yoshi_dynres_row(void) {
    opt_toggle("Dynamic resolution", &g_settings.game_dynres, false,
               "The game lowers the resolution of its scene when it is busy, as on the Switch: 82.5% of the Internal resolution at most, and less when needed. "
               "On: more FPS on a slow graphics card, such as a Steam Deck's. Off: always all of the Internal resolution, for a sharper picture. Changes at once.");
}
static void yoshi_sharpen_row(void) {
    static const char *sh[] = {"Off", "Low", "Medium", "High"};
    opt_choice("Image sharpening", &g_settings.sharpen, sh, 4, 0,
               "Brings out the fine detail of the picture: the felt, the cardboard and the edges. The game's text and icons "
               "aren't touched. Changes at once.", false);
}
static void yoshi_effects_rows(void) {
    opt_section("Shadows and effects");
    static const char *ys[] = {"Off", "Low", "Original", "Sharp", "Soft"};
    opt_choice("Shadow quality", &g_settings.yoshi_shadows, ys, YSHADOW_COUNT, YSHADOW_GAME,
               "How the game draws its shadows. Off: none. Low: hard, uneven edges. Original: as on the Switch. Sharp: finer, "
               "well-defined edges. Soft: a wider, smoother fade. Changes at once.", false);
    static const char *bb[] = {"Off", "Optimized", "Original"};
    opt_choice("Background blur", &g_settings.background_blur, bb, BBLUR_COUNT, BBLUR_FAST,
               "The game blurs what is far from Yoshi or very close to the camera, like a photo of a miniature. Off: everything is sharp. "
               "Optimized: looks almost the same as the game's and is much faster. Original: exactly as the game draws it; it asks more "
               "of the graphics card. Changes at once.", false);
    static const char *mb[] = {"Off", "Original", "High"};
    opt_choice("Motion blur", &g_settings.motion_blur, mb, MBLUR_COUNT, MBLUR_GAME,
               "What moves leaves a soft trail, as when the camera turns on the map. Off: always sharp. Original: as on the Switch. High: the same trail, smoother; it asks more of the graphics card. Changes at once.", false);
    opt_toggle("Bloom", &g_settings.glow, true, "The soft glow around bright things, such as the coins. Changes at once.");
    opt_toggle("Vignette", &g_settings.vignette, true,
               "The game darkens the corners of the picture. Off: the same brightness everywhere. Changes at once.");
}
static void tab_graphics(void) {
    float scale = ImGui::GetFontSize() / 34;
    opt_begin("##graphics", scale);
    opt_section("Resolution");
    // Automatic (100%: the window's own pixels), then shares of it, the smallest first (owner 2026-12-24: it mixed shares and
    // fixed sizes, 1920 x 1080 after a larger 100%). A setting from before that isn't one of them (25%, 1x-4x, 1440p) has a
    // place in the list by its size while it is the setting
    int res_mode[7] = {RES_DISPLAY, RES_Q50, RES_Q75, RES_P125, RES_P150, RES_P200}, NRES = 6;
    static const char *const res_pct[] = {"", "50%", "75%", "125%", "150%", "200%"};
    if (g_settings.res_mode != RES_MATCH && !std::count(res_mode, res_mode + NRES, g_settings.res_mode)) res_mode[NRES++] = g_settings.res_mode;
    // each with the exact size it renders at in this window and picture shape ("Match display (2560 x 1440)")
    static char res_lab[7][48];
    double res_w[7] = {0}, res_h[7] = {0};
    {
        ImGuiIO &io = ImGui::GetIO();
        double dw = io.DisplaySize.x * io.DisplayFramebufferScale.x, dh = io.DisplaySize.y * io.DisplayFramebufferScale.y;
        double shape = game_wide_shape();
        // (the start page and the configuration program: no game yet - the sizes the game will render at, on the
        // display and in the picture shape it will use (as device.c), not this page's window and 16:9. #161: a 3840 x 1600
        // screen saw 3840 x 2160 here and 3840 x 1600 in the game for the same choice; the configuration program's
        // 1280 x 800 window would show sizes for that window.)
        if (g_setup.load()) {
            SDL_Window *w = SDL_GetKeyboardFocus();
            SDL_DisplayID did = w ? SDL_GetDisplayForWindow(w) : SDL_GetPrimaryDisplay();
            const SDL_DisplayMode *m = did ? SDL_GetDesktopDisplayMode(did) : NULL;
            if (m && m->w > 0 && m->h > 0) {
                dw = m->w * (m->pixel_density > 0 ? m->pixel_density : 1.0f), dh = m->h * (m->pixel_density > 0 ? m->pixel_density : 1.0f);
#ifndef __APPLE__
                shape = settings_aspect_shape(dw, dh);
#endif
            }
        }
        for (int i = 0; i < NRES; i++) {
            double rw = 0, rh = 0;
            if (dw > 0 && dh > 0) output_scale_preview(dw, dh, shape, res_mode[i], &rw, &rh);
            res_w[i] = rw, res_h[i] = rh;
            const char *name = !i ? tr("Automatic") : i < 6 ? res_pct[i] : NULL;
            if (!name) snprintf(res_lab[i], sizeof res_lab[i], "%.0f x %.0f", rw, rh);
            else if (rw <= 0) snprintf(res_lab[i], sizeof res_lab[i], "%s", name);
            else snprintf(res_lab[i], sizeof res_lab[i], "%s (%.0f x %.0f)", name, rw, rh);
        }
    }
    {
        int ri = 0;
        for (int i = 0; i < NRES; i++) if (res_mode[i] == g_settings.res_mode) ri = i;
        float sx, sy;
        renderer_get_scale(&sx, &sy);
        char d[1024];  // (400 cut the text off mid-sentence - and the Dynamic line below then wrote past the end)
        // (translated in parts - the text, then the size it renders at: tr() finds whole texts only)
        char at[160];
        snprintf(at, sizeof at, tr("Rendering at %.0f x %.0f."), output_game_w() * sx, output_game_h() * sy);  // (handheld: 1280 x 720 base)
        int n = snprintf(d, sizeof d, "%s\n\n%s", tr("How sharp the 3D image is; each choice shows the size it renders at. Automatic (the default): exactly your "
                                      "screen's pixels. 75% and 50%: for slower machines. 125% and more: above your screen's, for a sharper "
                                      "picture that takes more of the graphics card."), at);
        if (g_settings.res_mode == RES_DYNAMIC && n >= 0 && (size_t)n < sizeof d)
            snprintf(d + n, sizeof d - n, tr(" Dynamic: %.0f%% of the display right now."), output_scale_dynamic_factor() * 100);
#ifndef __APPLE__  // (temporal upscaling: Windows, and FSR 2 on Linux)
        if (vk_temporal_enabled()) {
            snprintf(d, sizeof d, "%s\n\n%s", tr("Your screen's resolution lets the temporal upscaler choose its usual input size. A fixed resolution overrides that "
                     "size. At or above the display resolution, upscaling is bypassed. Native AA/DLAA applies at equal sizes."), at);
        }
#endif
        // (by size after the first; each size once - the largest a screen allows can be the same for two)
        std::vector<int> order;
        for (int i = 1; i < NRES; i++) order.push_back(i);
        std::sort(order.begin(), order.end(), [&](int a, int b) { return res_w[a] != res_w[b] ? res_w[a] < res_w[b] : a < b; });
        order.insert(order.begin(), 0);
        const char *shown[7];
        int shown_mode[7], ns = 0, si = 0;
        double last = 0;
        for (int i : order) {
            if (ns > 1 && res_w[i] > 0 && res_w[i] == last && i != ri) continue;
            if (i == ri) si = ns;
            shown[ns] = res_lab[i], shown_mode[ns++] = res_mode[i], last = res_w[i];
        }
        opt_next_dropdown();
        mem_note_resolution();
        if (opt_choice("Internal resolution", &si, shown, ns, 0, d, false)) g_settings.res_mode = shown_mode[si];
    }
    if (game_is_yoshi()) yoshi_dynres_row();
#ifdef __APPLE__
    {   // macOS's own upscaler next to bilinear (Windows / Linux: AMD FSR 1 is in the Upscaling list below)
        static const char *ups[] = {"Bilinear", "MetalFX"};
        const char *ud = "How the image is scaled up to the window when it renders at a lower resolution. MetalFX: Apple's "
                         "upscaler, sharper. Bilinear: plain and soft.";
        int ui = g_settings.upscaler == UPSCALE_BILINEAR ? 0 : 1;
        char udm[512];
        if (g_settings.res_mode == RES_MATCH) {  // (renders at the window's size: nothing to scale up)
            snprintf(udm, sizeof udm, "%s\n\nNot used at your screen's resolution (the default): the game already renders at your display's resolution.", ud);
            ud = udm;
            opt_disable_next();
        }
        opt_next_dropdown();
        if (opt_choice("Spatial upscaler", &ui, ups, 2, 1, ud)) g_settings.upscaler = ui ? UPSCALE_SHARP : UPSCALE_BILINEAR;
    }
#endif
    opt_section(game_is_yoshi() ? "Smoothing and upscaling" : "Anti-aliasing");
    if (game_is_yoshi()) {  // (off first, then up, as Shadow quality)
        static const char *aa[] = {"Off", "Original", "SMAA"};
        static const int mode[] = {AA_OFF, AA_FXAA, AA_SMAA};
        int i = g_settings.antialias == AA_OFF ? 0 : g_settings.antialias == AA_SMAA ? 2 : 1;
        if (opt_choice("Anti-aliasing", &i, aa, 3, 1,
                       "Smooths jagged edges. Off: the sharpest picture, with stair-stepped edges. Original: the game's own smoothing (FXAA), as on the Switch - "
                       "quick, and it softens the whole picture a little. SMAA: instead of the game's, "
                       "blends only along the edges it finds, so textures stay sharper. Changes at once.", false))
            g_settings.antialias = mode[i];
    } else {
        static const char *aa[AA_COUNT] = {"Off", "SMAA", "FXAA"};
        opt_choice("Anti-aliasing", &g_settings.antialias, aa, AA_COUNT, AA_OFF,
                   "Smooths jagged edges of the game image before it is scaled to the window. SMAA: finds the edges and "
                   "blends only along them, so textures stay sharp (the better look). FXAA: one quick pass that softens every "
                   "high-contrast edge - the lightest on the GPU, a little softer. Most useful at a lower internal resolution. "
                   "(MSAA isn't offered: the game lights its scene in several full-screen passes after the geometry, where "
                   "MSAA has nothing to work on - a higher internal resolution, 2x and up, is the supersampling that works.)");
    }
#ifndef __APPLE__  // (macOS: MetalFX, above)
    {  // (Off / AMD FSR 1 / Mitchell-Netravali: the temporal upscalers and frame generation need the game's camera, which this port doesn't
        // hand over - settings.c keeps them off)
        if (!game_is_yoshi()) opt_section("Upscaling");
        static const char *methods[] = {"Off", "AMD FSR 1", "Mitchell-Netravali"};
        int m = g_settings.upscaler == UPSCALE_FSR1 ? 1 : g_settings.upscaler == UPSCALE_MITCHELL ? 2 : 0;
        opt_next_dropdown();
        if (opt_choice("Upscale method", &m, methods, 3, 0,
                       "How the picture is upscaled to the window. Off: the game renders plainly at the internal "
                       "resolution and is scaled with plain bilinear filtering. AMD FSR 1: edge-aware upscaling and "
                       "sharpening of each frame. Mitchell-Netravali: a smooth bicubic filter, softer and without added "
                       "sharpening. For either, set Internal resolution below your screen's (75% for example); at your "
                       "screen's resolution there is nothing to scale. Changes during play.", false))
            g_settings.upscaler = m == 1 ? UPSCALE_FSR1 : m == 2 ? UPSCALE_MITCHELL : UPSCALE_BILINEAR;
        if (g_settings.upscaler == UPSCALE_FSR1) {
            float amount = (float)g_settings.fsr1_sharpness;
            if (opt_slider("Sharpness", &amount, 0, 100, 10, 90, "%g%%", "FSR 1 RCAS sharpening. 0% bypasses the pass."))
                g_settings.fsr1_sharpness = (int)amount;
        }
    }
#endif
#ifndef __APPLE__  // (Vulkan: nvn/vulkan/textures.c vk_sampler, "Banding")
    opt_section("Image");
    if (game_is_yoshi()) yoshi_sharpen_row();
    {
        static const char *td[] = {"Original", "High", "Ultra"};
        char d[400];
        snprintf(d, sizeof d, "Surface textures use a sharper level of detail: crisper ground, walls and clothing at a "
                              "distance and at high resolutions. High: half a level sharper, Ultra: a full level. Fine "
                              "patterns can shimmer a little more without anti-aliasing. Original: as on the Switch.%s",
                 "");
        if (opt_choice("Texture detail", &g_settings.texture_detail, td, 3, 0, d, false)) vk_samplers_settings_changed();
    }
    {
        static const char *an[] = {"Original", "2x", "4x", "8x", "16x"};
        static const int an_v[] = {ANISO_GAME, 2, 4, 8, 16};
        int ai = 0;
        for (int i = 0; i < 5; i++) if (an_v[i] == g_settings.aniso) ai = i;
        char ad[400];
        snprintf(ad, sizeof ad, "Keeps ground, roads and walls seen at a shallow angle sharp into the distance. Only surface "
                                "textures are raised; shadows and screen effects keep the game's setting. Original: the level "
                                "the game asks for, as on the Switch.%s",
                 "");  // (changes during play: textures.c vk_samplers_settings_changed, owner 2026-12-06)
        if (opt_choice("Anisotropic filtering", &ai, an, 5, 0, ad, false)) g_settings.aniso = an_v[ai], vk_samplers_settings_changed();
    }
    if (!game_is_yoshi()) {
        static const char *sq[] = {"Switch", "High (2x)", "Ultra (4x)"};
        mem_note_shadows();
        opt_choice("Shadow quality", &g_settings.shadow_quality, sq, 3, 0,
                   "Draws the game's shadow maps at 2x or 4x their size: sharper, steadier shadow edges without the "
                   "stair steps. Costs some GPU time and video memory (Ultra: about 300 MB more). Switch: as on the "
                   "Switch. Applies after restarting the game.", false);
    }
    if (!game_is_yoshi())  // (always on there: textures.c vk_deband)
        opt_toggle("Smooth color gradients", &g_settings.deband, true,
               "Fixes color banding: in night skies, fog, water and dark rooms the game's colors change in visible steps "
               "(bands or rings) instead of a smooth fade - on the Switch too. On: the game's picture is kept in more "
               "precise colors until it reaches the screen, with a fine, invisible grain there that hides the steps. "
               "Costs almost nothing. Off: the picture exactly as on the Switch.");
    else yoshi_effects_rows();
#endif
    opt_end();
}

static void tab_audio(void) {
    opt_begin("##audio", ImGui::GetFontSize() / 34);
    opt_section("Sound");
    float pct = roundf(g_settings.volume * 100);
    if (opt_slider("Volume", &pct, 0, 200, 1, 100, "%g%%",  // (1% steps: owner 2026-12-06)
                   "The game's volume. 100% is the game's own level; above it, louder."))
        g_settings.volume = pct / 100.0f;
    {
        // (until one is picked: what the sound device has - 5.1 with 6 or more channels)
        static const int av[] = {AUDIO_OUT_STEREO, AUDIO_OUT_SURROUND};
        static const char *const names[] = {"Stereo", "5.1 surround"};
        SDL_AudioSpec dev;
        bool six = SDL_WasInit(SDL_INIT_AUDIO) && SDL_GetAudioDeviceFormat(SDL_AUDIO_DEVICE_DEFAULT_PLAYBACK, &dev, NULL) &&
                   dev.channels >= 6;
        opt_next_notice("Applies the next time the game starts.");
        opt_choice_resolved("Audio output", &g_settings.audio_output, AUDIO_OUT_AUTO, av, names, 2,
                            six ? AUDIO_OUT_SURROUND : AUDIO_OUT_STEREO,
                   "What the game mixes for. 5.1 surround: the game's own 5.1 mix (front, centre, subwoofer, rear) - "
                   "needs a 5.1 or 7.1 speaker setup in your system's sound settings. Stereo: two channels. Until you pick one: 5.1 when "
                   "your sound device is set up with 6 or more channels. Applies the next time the game starts.");
    }
    // (owner 2026-12-06: no Reverb - Captain Toad never uses the system's reverb effect, only an aux send to its own
    // sound library (services/audio.c apply_effects), so the switch changed nothing)
    opt_toggle("Mute in background", &g_settings.mute_unfocused, false,
               "No sound while the game's window isn't in front (another window is active). The sound comes back as "
               "soon as you switch back.");
    opt_end();
}

// Updates, in the Game page (owner 2026-12-25; they had a page of their own, left out 2026-12-06): what the check says, the
// install, greyed until there is a release to install, and the check at start. What went wrong shows under the picture.
static void update_rows(void) {
    if (plat_configure_mode()) return;  // (the configuration program: the game's program can't be replaced under it)
    UpdStatus s;
    updater_status(&s);
    if (s.state == UPD_UNCONFIGURED) return;  // (project.mk: no repository)
    opt_section("Updates");
    char value[96], desc[640];
    opt_disable_next();
    opt_action("This version", s.current, "The version of " RT_APP_NAME " you're running.");
    const char *what = "";
    bool busy = s.state == UPD_CHECKING || s.state == UPD_DOWNLOADING;
    switch (s.state) {
    case UPD_IDLE: what = "Check now"; break;
    case UPD_CHECKING: what = "Checking..."; break;
    case UPD_LATEST: what = "Up to date"; break;
    case UPD_AVAILABLE: snprintf(value, sizeof value, tr_fmt("%s available"), s.latest); what = value; break;
    case UPD_DOWNLOADING: snprintf(value, sizeof value, tr_fmt("Downloading %.0f%%"), s.progress * 100); what = value; break;
    case UPD_READY: snprintf(value, sizeof value, tr_fmt("%s installed"), s.latest); what = value; break;
    case UPD_FAILED: what = "Didn't work"; break;
    default: break;
    }
    if (busy || s.state == UPD_READY) opt_disable_next();
    if (s.state == UPD_FAILED) opt_next_notice(s.error);
    if (opt_action("Check for updates", what, "Looks for a newer release on the project's GitHub page.") && !busy && s.state != UPD_READY)
        updater_check();
    if (s.state == UPD_READY) {
        opt_next_notice("Progress since your last save will be lost.");
        if (opt_action("Restart now", "", "Starts the new version. Progress since your last save is lost.")) updater_restart();
    } else {
        bool can = s.can_install && (s.state == UPD_AVAILABLE || s.state == UPD_FAILED);
        snprintf(desc, sizeof desc, tr("Downloads %s from GitHub and puts it over this install's program files. Your game "
                                       "files, saves and settings stay. After the restart the game code is rebuilt "
                                       "for the new version if it needs to be (a few minutes, once)."), s.latest);
        if (!can) opt_disable_next();
        else opt_next_notice(s.state == UPD_FAILED ? s.error : "Your saves and settings stay.");
        if (opt_action("Download and install", "", desc) && can) updater_install();
    }
    if (opt_toggle("Check at start", &g_settings.check_updates, true,
                   "Looks for a new release each time the game starts (in the background; only GitHub is contacted, "
                   "and nothing about you or your game is sent)."))
        settings_save();
}

// The DLC added after the install: the player picks its folder, it is copied while the game goes on, and
// it is there from the next start (runtime/dlc.h). The folder chooser opens on the main thread (menu_apply_window_requests).
static void dlc_rows(void) {
    if (!*APP_DLC) return;  // (project.mk: a game without one)
    if (plat_configure_mode()) return;  // (the configuration program: no game to add it to, and no folder chooser)
    float f = 0;
    int s = dlc_state(&f);
    char value[96];
    const char *what = "Add", *desc = "Adds the DLC " APP_DLC " from your own copy: choose its folder.\n\nThe game isn't installed "
                                      "or converted again. Your saves and settings stay as they are.";
    if (s == DLC_BUSY) {
        snprintf(value, sizeof value, tr_fmt("Preparing %.0f%%"), f * 100);
        what = value, desc = "The DLC's levels are being copied.\n\nYou can keep playing meanwhile.";
    } else if (s == DLC_BAD) {
        what = "Choose another folder", desc = "That folder isn't the DLC " APP_DLC ".\n\nNothing was changed. You can choose another one.";
    } else if (s == DLC_FAILED) {
        what = "Try again", desc = "The DLC couldn't be copied. Make sure there's about 1 GB free and try again.";
    } else if (s == DLC_RESTART) {
        what = "Ready after a restart", desc = "The DLC " APP_DLC " is copied. It will be in the title menu the next time you open the game.";
    } else if (s == DLC_ON) {
        what = "Added", desc = "The DLC " APP_DLC " is added. You'll find it in the title menu.";
    }
    opt_section("DLC");
    if (opt_action(APP_DLC, what, desc) && (s == DLC_NONE || s == DLC_BAD || s == DLC_FAILED)) g_want_dlc_dialog = true;
    if (s == DLC_RESTART && opt_action("Restart now", "", "Closes the game and opens it again, with the DLC.\n\nProgress since your "
                                                          "last save will be lost."))
        dlc_restart();
}

// Report a problem (owner 2026-12-14, above Quit): a report made now - this PC, the settings, this session's log, the
// last session's and the shader preparation's (runtime/diagnostics.c) - in the game's folder (reports/), its whole path
// shown, and its folder opened to attach the file. Nothing is sent. (No copy to the clipboard here: it froze the menu,
// owner 2026-12-14.)
static void report_rows(void) {
    static char path[1200];
    static int made;   // 0 not yet, 1 saved, -1 couldn't
    static bool unshown;  // the folder couldn't be opened
    opt_section("Report a problem");
    static std::string saved_desc;
    if (made > 0) saved_desc = std::string(tr("The report was saved here:")) + "\n" + path;
    opt_next_notice(made > 0 ? saved_desc.c_str() : "Nothing is sent: the report is saved on your PC.");
    if (opt_action("Create a report", made > 0 ? "Saved" : made < 0 ? "Couldn't save it" : "",
                   made > 0 ? saved_desc.c_str() :
                   "Saves a report for a bug report: this PC, your settings and the game's recent logs.\n\nNothing is "
                   "sent: you choose what to do with it.")) {
        made = diagnostics_write_report(path, sizeof path) ? 1 : -1;
        unshown = false;
        LOG("[report] from the menu: %s\n", made > 0 ? path : "couldn't be saved");
    }
    if (made <= 0) return;
    const char *a = strrchr(path, '/'), *b = strrchr(path, '\\');
    const char *name = a > b ? a + 1 : b ? b + 1 : path;
    static std::string show_desc;
    show_desc = std::string(tr(unshown ? "Couldn't open the folder" : "Opens its folder, so you can attach the file to the bug report.")) +
                "\n\n" + path;
    opt_next_notice(unshown ? show_desc.c_str() : path);
    if (opt_action("Show the report file", name, show_desc.c_str())) unshown = !diagnostics_show_report(path);
}

static void shader_rows(void) {
#ifndef __APPLE__  // (Vulkan: nvn/vulkan/device.c vk_prepare_before_start)
    opt_section("Shaders");
    {   // (owner 2026-12-06: a choice the arrows change, not an action that asks nothing)
        static const char *const cs[] = {"No", "Yes"};
        int on = vk_prepare_requested() ? 1 : 0;
        opt_next_notice("It takes a few minutes.");
        if (opt_choice("Compile shaders (next restart)", &on, cs, 2, 0,
                       "Yes: the game's shader archives and the pipeline states recorded during play are "
                       "compiled the next time the game starts (a window shows the progress; a few minutes). Use after a "
                       "driver update or after visiting new areas. No: nothing extra at start."))
            vk_prepare_request(on == 1);
    }
    {
        bool async = !g_settings.shader_wait;
        if (opt_toggle("Asynchronous shader building", &async, true,
                       "On: when something is drawn before its shader is ready, the game keeps running and the object "
                       "appears a moment later (or the picture is held for a frame) - no stutter. Off: nothing is ever "
                       "missing, but the game pauses while the shader builds (a short hitch)."))
            g_settings.shader_wait = !async;  // (opt_toggle flipped it)
    }
    {   // (a file in the data root, not a setting: the cache's place is needed before the settings are read, runtime/paths.h)
        bool portable = rt_portable();
        if (!rt_portable_possible()) opt_disable_next();
        opt_next_notice("Applies the next time the game starts.");
        if (opt_toggle("Portable mode", &portable, false,
                       "On: the shader cache is kept in the game's folder, with the game and your saves, so everything is in one place. Off: on the system drive. The cache is moved the next time the game starts, which can take longer then. On Windows, the graphics driver still keeps its own cache on the system drive.") && rt_portable_possible() && !rt_set_portable(portable, false))
            LOG("[menu] portable mode: the file couldn't be changed\n");
    }
#endif
}

// Mods (runtime/mods.h; owner 2026-12-29, build/maqueta-mods): each one On / Off, what can't be used greyed with its reason
static void mods_rows(void) {
    static int seen = -100;
    static bool away, unsaved, unshown;
    static char folder[1200];
    int f = ImGui::GetFrameCount();
    bool focus = SDL_GetKeyboardFocus() != NULL;
    if (f - seen > 2 || (focus && away)) mods_scan();  // (the page opened, or back from the file manager)
    if (f - seen > 2) unsaved = false, folder[0] = 0;
    seen = f, away = !focus;

    opt_section("Mods");
    int i = 0;
    for (const Mod *m; (m = mods_get(i)); i++) {
        static const struct { const char *what, *why; } bad[] = {
            {"", ""}, {"Nothing the game can use", "It needs a romfs folder or a .pak file."}, {"Only code: not supported", "Mods that change the game's code (exefs) don't work here."},
            {"Damaged file", "Copy it again."}, {"Made for another version", "Its .pak file can't be read by this game."}, {"Too many files", "It has more files than can be loaded."},
        };
        std::string shown = m->name, note;  // (a long name cut where a letter ends; the whole one on the right)
        size_t letters = 0, cut = 0;
        for (size_t k = 0; k < shown.size(); k++)
            if ((shown[k] & 0xc0) != 0x80 && letters++ == (m->state != MOD_OK ? 24 : 30)) cut = k;
        if (letters > (m->state != MOD_OK ? 27 : 33)) shown.resize(cut), shown += "...", note = m->name;
        ImGui::PushID(m->name);
        if (m->state != MOD_OK) {
            opt_disable_next();
            note += (note.empty() ? "" : "\n") + std::string(tr(bad[m->state].why));
            opt_next_notice(note.c_str());
            opt_action(shown.c_str(), bad[m->state].what, note.c_str());
            ImGui::PopID();
            continue;
        }
        auto add = [&](const char *t) { note += (note.empty() ? "" : "\n") + std::string(t); };
        // the languages whose texts it changes: which one to choose for a translation
        static const struct { const char *code, *name; } names[] = {{"en", "English"}, {"es", "Spanish"}, {"de", "German"}, {"fr", "French"}, {"it", "Italian"},
            {"nl", "Dutch"}, {"pt", "Portuguese"}, {"ru", "Russian"}, {"ja", "Japanese"}, {"ko", "Korean"}, {"zh", "Chinese"}};
        std::string langs, all = std::string(" ") + m->languages;
        int many = 0;
        for (auto &n : names)
            if (all.find(std::string(" ") + n.code) != std::string::npos && many++ < 4) {
                std::string key = std::string("texts: ") + n.name;  // (its own words in lang/*.txt: the languages' list keeps its names)
                const char *t = tr(key.c_str());
                langs += (langs.empty() ? "" : ", ") + std::string(t == key.c_str() ? n.name : t);
            }
        char line[400];
        if (many) {
            if (many > 4) snprintf(line, sizeof line, tr_fmt("%s and %d more"), langs.c_str(), many - 4), langs = line;
            snprintf(line, sizeof line, tr_fmt("Changes the texts in: %s"), langs.c_str()), add(line);
        }
        if (m->graphics) add(tr("It has models or levels: there may be stutter the first time they appear."));
        if (m->code) add(tr("It has code as well, which isn't loaded."));
        if (unsaved) note = tr("The change couldn't be saved.");
        if (note.empty()) note = tr("Applies the next time the game starts.");
        bool on = m->on;
        opt_next_notice(note.c_str());
        if (opt_toggle(shown.c_str(), &on, true, note.c_str())) unsaved = !mods_set(i, on);
        ImGui::PopID();
    }
    if (!i) opt_disable_next(), opt_action("No mods", "", "");
    std::string where = std::string(tr("Copy each mod's folder or .pak file there. They are loaded the next time the game starts."));
    if (folder[0]) where = (unshown ? std::string(tr("Couldn't open the folder")) : where) + "\n\n" + folder;
    opt_next_notice(where.c_str());
    if (opt_action("Open the mods folder", "", where.c_str())) {
        char here[1024];
        mkdir("mods", 0755);
        if (getcwd(here, sizeof here)) snprintf(folder, sizeof folder, "%s/mods", here);
        unshown = !folder[0] || !diagnostics_open_folder(folder);
        LOG("[menu] the mods folder: %s\n", unshown ? "couldn't be opened" : folder);
    }
    if (plat_configure_mode()) return;
    if (!mods_changed()) opt_disable_next();
    const char *again = "Closes the game and opens it again with the changes. Progress since your last save will be lost.";
    opt_next_notice(again);
    if (opt_action("Restart now", "", again) && mods_changed()) dlc_restart();
}

// The last page (Game; it was Quit until the DLC came to it: owner 2026-12-10)
static void tab_quit(float scale) {
    // (owner 2026-12-06: only closing the game - Restore defaults, the crash reports and the menu recorder left out;
    // 2026-12-14: Report a problem back, above Quit)
    opt_begin("##quit", scale);
    mods_rows();
    shader_rows();
    dlc_rows();
    update_rows();
    if (!plat_configure_mode()) report_rows();
    opt_section("Quit");
    opt_next_notice("Progress since your last save will be lost.");
    if (opt_action("Quit to Desktop", "", "Progress since your last save will be lost.")) {  // (at once, no question: owner 2026-12-10)
        settings_save();
        SDL_Event q = {};
        q.type = SDL_EVENT_QUIT;
        SDL_PushEvent(&q);
    }
    opt_end();
}


// Restore defaults in game (Quit tab): the start page's confirmation (setup.mm restore_dialog), its words and its
// settings.c settings_restore_switch - the old file kept as a backup beside settings.ini
static void restore_dialog_ingame(void) {
    if (!g_restore_prompt) return;
    int r = pg_restore_question();
    if (!r && getenv("RECOMP_TEST_RESTORE_AUTO")) r = 2;
    if (!r) return;
    if (r == 2) {
        char backup[600];
        g_restore_ok = settings_restore_switch(backup, sizeof backup);
        const char *base = backup + strlen(backup);
        while (base > backup && base[-1] != '/' && base[-1] != 92) base--;  // (92: a backslash)
        if (!g_restore_ok) snprintf(g_restore_note, sizeof g_restore_note, "%s", tr("The backup couldn't be written: nothing was changed."));
        else if (*base) snprintf(g_restore_note, sizeof g_restore_note, tr_fmt("Defaults restored. Your old settings: %s"), base);
        else snprintf(g_restore_note, sizeof g_restore_note, "%s", tr("Defaults restored."));
        LOG("[menu] restore defaults: %s\n", g_restore_note);
    }
    g_restore_prompt = false;
}

static void camera_speed(const char *label, int *value) {
    static const int pct[] = {25, 50, 75, 100, 150, 200, 300, 400};
    static const char *const names[] = {"25%", "50%", "75%", "100%", "150%", "200%", "300%", "400%"};
    int selected = 0;
    for (int k = 0; k < 8; k++) if (pct[k] <= *value) selected = k;
    if (choice(label, &selected, names, 8)) *value = pct[selected];
}

// The menu's own language (this menu and the configuration screen), apart from the game's text language (Controls)
static void tab_language(void) {
    opt_begin("##language", ImGui::GetFontSize() / 34);
    opt_section("Menu language");
    // the languages with a translation (runtime/ui/lang/), names in English so they show in any menu language: all the
    // game's (owner 2026-12-10; Canadian French takes French's), and Korean, Chinese and Brazilian Portuguese. Until one
    // is picked: the language the menu shows now (the game's when there's a translation for it, else English).
    static const char *const has_tr[] = {"en-US", "es", "es-419", "fr", "de", "it", "nl", "ja", "ko", "zh-CN", "pt-BR"};
    static int vals[MENU_LANG_COUNT];
    const char *names[MENU_LANG_COUNT];
    int nl = 0;
    for (int i = 1; i < MENU_LANG_COUNT; i++)
        for (const char *c : has_tr)
            if (!strcmp(c, g_language_codes[i])) vals[nl] = i, names[nl] = g_language_names[i], nl++;
    int now = 1;
    {
        const char *c = i18n_lang();
        for (int i = MENU_LANG_COUNT - 1; i >= 1; i--) if (!strncmp(c, g_language_codes[i], strlen(c))) now = i;
    }
    opt_next_dropdown();
    if (opt_choice_resolved("Menu language", &g_settings.menu_language, MENU_LANG_AUTO, vals, names, nl,
                            now, "This menu's own language, and the configuration screen's. Until you pick one: the "
                                 "game's language when the menu has a translation for it, else English. "
                                 "Changes at once. The game's own text language is System language, below."))
        settings_save();
    opt_section("System language");
    {   // what the game is told the console's language is: its text follows this (runtime/settings.c)
        // (owner 2026-12-10: the languages the game has, one for one)
        static int vals[N_GAME_LANGUAGES];
        const char *names[N_GAME_LANGUAGES];
        for (int i = 0; i < N_GAME_LANGUAGES; i++) vals[i] = g_game_languages[i].id, names[i] = g_game_languages[i].name;
        opt_next_dropdown();
        opt_next_notice("Applies after restarting the game.");
        if (opt_choice_resolved("Language", &g_settings.language, LANG_AUTO, vals, names, N_GAME_LANGUAGES,
                                language_resolved(),
                                "The game's text language. Until you pick one it follows your system's language. "
                                "The game reads it only as it starts: Restart now (below) applies it.")) {
            settings_save();
        }
    }
    {   // (owner 2026-12-06) the game asks for its language only as it starts (services/am.c GetDesiredLanguage, twice
        // at boot) and loads its texts, fonts and lettered pictures from it - so a change takes a restart: in place
        // (main.c rt_request_reboot), the window staying. Shown once the setting differs from the one the game started
        // with; two presses, as the progress since the last save is lost.
        static std::string booted;
        static unsigned booted_gen = ~0u;
        extern unsigned g_menu_boot_gen;
        auto key = [] { return std::string(settings_language()); };
        if (booted_gen != g_menu_boot_gen) booted_gen = g_menu_boot_gen, booted = key();
        if (key() != booted) {
            static double asked_at = -10;
            double now = ImGui::GetTime();
            bool asking = now - asked_at < 4;
            opt_next_notice("Progress since your last save will be lost.");
            opt_next_right();  // (owner 2026-12-06: its text on the right)
            if (opt_action("Restart now", asking ? "Press again to confirm" : "",
                           "Starts the game again at once, in the language chosen above - the window stays open. "
                           "Progress since the game last saved is lost. Press twice: the first press asks.")) {
                if (asking) {
                    asked_at = -10;
                    LOG("[menu] restart for the game's language (%s)\n", key().c_str());
                    rt_request_reboot(1);  // (RT_REBOOT_GAME)
                } else asked_at = now;
            }
        }
    }

    opt_end();
}

// Controls (owner 2026-12-06): the button mapping - the keyboard / mouse and controller bindings table on its own
// (owner 2026-12-06: in game, rows after the mockup "controls-list.html", player 2's controller left out for now; the
// start page keeps the table)
extern "C" void controls_map_page(void);  // controls_ui.mm
// Layout (owner 2026-12-06): the controller drawn with what each button does in the game, after the mockup
// "controls-menu.html" - only to look at (controls_ui.mm)
extern "C" void controls_layout_page(void);
static void tab_controls(void) {
    if (g_ov) { controls_map_page(); return; }
    opt_begin("##bindings", ImGui::GetFontSize() / 34);
    opt_section("Controls");
    controls_bindings_draw(ImGui::GetFontSize() / 34);
    opt_end();
}

// Accessibility's first section (owner 2026-12-24: they were in Display)
static void widescreen_rows(void) {
    opt_section("Widescreen");
    opt_toggle("Wider camera", &g_settings.wide_view, false,
                   "The camera stands back: about a quarter more of the scene in every direction, in the levels and on the map. The game's own close-ups stay. Things at the edges may appear late: the game wasn't made to show them. Changes at once.");
    {  // (hle/yoshi.c ym_cover_kind)
        static const char *hud[] = {"Centered", "25%", "50%", "75%", "Edges"};
        int pos = (g_settings.hud_edges + 12) / 25;
        if (g_settings.aspect != ASPECT_21_9 && g_settings.aspect != ASPECT_32_9) opt_disable_next();
        opt_choice("HUD position", &pos, hud, 5, 4,
                   "Where the level's counters go in a picture wider than 16:9: the coins, the time, the score. Edges: at the picture's edges, like the pause menu. Centered: where the Switch has them, in the middle. The steps between bring them closer on very wide screens. The hearts stay with Yoshi. Only with Aspect ratio 21:9 or 32:9. Changes at once.");
        g_settings.hud_edges = pos * 25;
    }
    opt_section("Cutscenes");  // (hle/yoshi.c YM_BAR_*)
    opt_toggle("Cutscene bars", &g_settings.scene_bars, true,
               "The bars the game puts over and under the picture in its scenes. Off: the scene fills the whole picture. Changes at once.");
    opt_section("Quality of life");
    opt_toggle("Always show red coins", &g_settings.show_red_coins, false,
               "The red coins that look like golden ones until you take them are red from the start. The rest of the level doesn't change. Changes at once.");
    opt_toggle("Always show hidden clouds", &g_settings.show_hidden_clouds, false,
               "The winged clouds that stay hidden until Yoshi goes by are in sight from the start. The rest of the level doesn't change. Changes at once.");
}

// Accessibility (was Controls, owner 2026-12-06): the controller, sticks, mouse and their defaults
static void tab_about(void) {
    opt_begin("##controls", ImGui::GetFontSize() / 34);
    if (game_is_yoshi()) widescreen_rows();
    // Two players (not in version 1.0): what each player sets to their own taste in a section of their own, Player 1
    // (the rows as for one) and Player 2; what is the game's or the machine's stays above, for both (owner 2026-12-13,
    // overlay-menu/accessibility-players-mockup.html)
    const bool two = game_menu_two_players();
    auto vibration_rows = [&](bool *on, int *strength) {
        opt_toggle("Vibration", on, true,
                   "The controller's rumble, as the game sends it (the Switch's HD rumble on the controller's motors). Off: "
                   "no rumble at all. DualSense and Switch Pro controllers use their own motors through it.");
        static const int pct[] = {25, 50, 75, 100};
        static const char *const names[] = {"25%", "50%", "75%", "100%"};
        int i = 3;
        for (int k = 0; k < 4; k++) if (pct[k] == *strength) i = k;
        if (!*on) opt_disable_next();
        opt_next_dropdown();
        if (opt_choice("Vibration strength", &i, names, 4, 3, "How strong the controller's rumble is.", false))
            *strength = pct[i];
    };
    opt_section("Controller");
    {   // (owner 2026-12-09: Auto, switching as you play, in place of "Connected controller")
        static const int vals[] = {PROMPTS_AUTO, PROMPTS_XBOX, PROMPTS_PLAYSTATION, PROMPTS_SWITCH, PROMPTS_LEGION, PROMPTS_DECK, PROMPTS_KEYBOARD};
        static const char *const names[] = {"Auto", "Xbox Series", "DualSense", "Switch", "Legion Go 2", "Steam Deck", "Keyboard and mouse"};
        int i = 0;
        for (int k = 0; k < 7; k++) if (vals[k] == g_settings.prompts) i = k;
        opt_next_dropdown();
        if (opt_choice("Button prompts", &i, names, 7, 0,
                       "The game's button icons. Auto switches them as you play: the keys you bound after you use the "
                       "keyboard or mouse, the controller's own buttons after you use a controller (on a Steam Deck or "
                       "a Legion Go 2, the console's). The others always show that device's.", false))
            g_settings.prompts = vals[i];
    }
    if (game_menu_touch()) {  // (owner 2026-12-16: hle/input.c note_pointer - only what is shown, not what works; hidden for now)
        static const char *const names[] = {"Auto", "Touch", "Mouse"};
        opt_choice("Touch screen", &g_settings.touch_screen, names, 3, 0,
                   "What the tutorials show when you tap or click: a finger on the screen, or the mouse. Auto: the "
                   "finger after a tap on a handheld's screen, and in game mode (gamescope, where a tap reaches the "
                   "game as a mouse click) after any click. Touch or Mouse always show that one. Only what is shown "
                   "changes: the touch screen and the mouse both keep working whichever you choose.");
    }
    // (no motion rows - gyro, its calibration, DSU: the game never starts the sensor, its engine has it switched off; owner 2026-12-24)
    if (!two) vibration_rows(&g_settings.rumble, &g_settings.rumble_strength);
#ifdef _WIN32
    {   // runtime/switch2*.c (settings.ini `switch2`; 2 also logs every Bluetooth device, kept as it is here)
        bool on = g_settings.switch2 != 0;
        opt_next_notice("Applies at the next start. Then hold the controller's Sync button until its lights sweep. Don't pair it in Windows.");
        if (opt_toggle("Switch 2 controllers (Bluetooth)", &on, false,
                       "The Switch 2 Pro Controller and Joy-Con 2 over Bluetooth, with their gyro and the game's HD rumble "
                       "- no other program needed. Applies at the next start. Then hold the small Sync button on the "
                       "controller until its lights sweep; after that any button reconnects it. Don't pair it in "
                       "Windows' Bluetooth settings: the game connects it."))
            g_settings.switch2 = on;
    }
#endif

    if (two) {  // (hle/input.c input_vibration)
        static const struct { const char *name; bool *on; int *strength; } players[] = {
            {"Player 1", &g_settings.rumble, &g_settings.rumble_strength},
            {"Player 2", &g_settings.p2_rumble, &g_settings.p2_rumble_strength},
            {"Player 3", &g_settings.p3_rumble, &g_settings.p3_rumble_strength},
            {"Player 4", &g_settings.p4_rumble, &g_settings.p4_rumble_strength}};
        for (const auto &p : players) {
            ImGui::PushID(p.name);  // (the same labels in each: their own ImGui IDs)
            opt_section(p.name);
            vibration_rows(p.on, p.strength);
            ImGui::PopID();
        }
    }

    opt_section("Left stick");  // (the right one does nothing in the game: tried on the map, its menus and in a level, aiming too, 2026-12-25)
    opt_int_slider("Left stick deadzone", &g_settings.stick_deadzone_l, 0, 50, 1, 5, "%d%%",
                   "How far the left stick moves before it counts. Raise it if the character moves on its own. The default is 5%.");
    {
        float x, y;
        input_stick_now(0, &x, &y);
        static char note[160];
        snprintf(note, sizeof note, tr("Now: %3.0f%% of a full tilt"), 100 * sqrtf(x * x + y * y));
        opt_next_note(note), opt_next_notice(note);
    }
    opt_int_slider("Left stick range", &g_settings.stick_range_l, 50, 150, 5, 100, "%d%%",
                   "How much of a full tilt the left stick's end gives. Above 100% a full tilt comes before the stick's "
                   "end (a worn or small stick that doesn't reach it); below 100% the stick's end gives less.");

    // (owner 2026-12-06: the bindings table has its own tab now, Controls - tab_controls; this one is Accessibility)
    opt_section("Defaults");
    {   // (two presses: the first asks, so a stray press doesn't undo the player's setup)
        static double asked_at = -10, done_at = -10;
        double now = ImGui::GetTime();
        static bool test_once;  // (RECOMP_TEST_RESTORE_CONTROLS=1, tests: both presses once the page shows)
        if (!test_once && getenv("RECOMP_TEST_RESTORE_CONTROLS")) test_once = true, asked_at = now;
        bool asking = now - asked_at < 4, done = now - done_at < 4;
        opt_next_notice("Your button bindings stay.");
        if (opt_action("Restore control defaults", asking ? "Press again to confirm" : done ? "Done" : "",
                       "Vibration, motion (gyro), sticks and deadzones, the mouse and the controller type go back to "
                       "their defaults - as on the Switch where the Switch has the setting. Your button bindings stay "
                       "(the buttons above the table reset those). Press twice: the first press asks.") ||
            (asking && getenv("RECOMP_TEST_RESTORE_CONTROLS"))) {
            if (asking) {
                settings_restore_controls();
                asked_at = -10, done_at = now;
            } else asked_at = now;
        }
    }
    opt_end();
}

unsigned g_menu_boot_gen;  // (counts the game's boots: Language > Restart now compares with the language it began)
// Reboot (runtime/main.c): the game is gone - menu and name dialog close; the ImGui context stays.
RT_ON_RESET(menu_reset) {
    g_menu_boot_gen++;
    set_open(false);
    g_kbd = 0;
    osk_cancel();
    pthread_mutex_lock(&q_lock);
    q_events.clear();
    pthread_mutex_unlock(&q_lock);
}

// ---- The windows over the game (pages.h pg_dialog; owner 2026-12-25, build/maqueta-ventanas 7 - 9)
static void keyboard_draw(ImGuiIO &io) {
    static bool was_open, was_pad;
    bool pad = g_last_pad.load(), appearing = !was_open || pad != was_pad;  // (switching device: focus the new one)
    was_open = true, was_pad = pad;
    ImGui::PushFont(g_menu_font);
    float u = ov_unit(), w;
    ImVec2 at;
    pg_dialog("##kbd", false, tr("Enter your name"), NULL, pad ? kOskH + 14 : 14 + 36 + 32, &at, &w);
    at.y += 14 * u;
    if (!pad) {  // keyboard: type straight into the field
        ImDrawList *dl = ImGui::GetWindowDrawList();
        float h = 36 * u, fs = 16 * u, pad_y = (h - fs) * 0.5f;
        dl->AddRectFilled(at, ImVec2(at.x + w, at.y + h), ov_col(OV_ACCENT, 0.07f));
        dl->AddRect(at, ImVec2(at.x + w, at.y + h), kAccCol, 0, 0, fmaxf(1, 1.3f * u));
        ImGui::SetCursorScreenPos(at);
        if (appearing) ImGui::SetKeyboardFocusHere();
        ImGui::SetNextItemWidth(w - 60 * u);
        ImGui::SetWindowFontScale(16 / 13.0f);
        ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2(12 * u, pad_y));
        ImGui::PushStyleVar(ImGuiStyleVar_FrameBorderSize, 0);
        for (ImGuiCol c : {ImGuiCol_FrameBg, ImGuiCol_FrameBgHovered, ImGuiCol_FrameBgActive, ImGuiCol_NavCursor}) ImGui::PushStyleColor(c, ImVec4(0, 0, 0, 0));
        ImGui::PushStyleColor(ImGuiCol_Text, kWhiteCol);
        ImGui::InputText("##name", g_kbd_text, (size_t)(g_kbd_max * 4 + 1 < (int)sizeof g_kbd_text ? g_kbd_max * 4 + 1 : sizeof g_kbd_text),
                         ImGuiInputTextFlags_CallbackCharFilter,
                         [](ImGuiInputTextCallbackData *d) -> int { return d->EventChar < 0x20 ? 1 : 0; });
        ImGui::PopStyleColor(5);
        ImGui::PopStyleVar(2);
        ImGui::SetWindowFontScale(1);
        if ((int)strlen(g_kbd_text) > g_kbd_max) g_kbd_text[g_kbd_max] = 0;
        char n[32];
        snprintf(n, sizeof n, "%d / %d", (int)strlen(g_kbd_text), g_kbd_max);
        dl->AddText(ImGui::GetFont(), 11 * u, ImVec2(at.x + w - 12 * u - pg_w(11 * u, n), at.y + (h - 11 * u) * 0.5f), kDimCol, n);
        pg_hints(ImVec2(at.x, at.y + h + 14 * u), w, {{"Enter", "OK"}, {"Esc", "Cancel"}}, -1);
    } else {  // controller: on-screen keyboard (osk.mm, shared with our menus' text fields)
        int r = osk_keys(at, w, g_kbd_text, sizeof g_kbd_text, g_kbd_max, appearing, menu_pad_family());
        if (r) g_kbd = r > 0 ? 2 : 3;  // (Start / + confirms in menu_handle_event too)
    }
    pg_dialog_end(false);
    ImGui::PopFont();
    (void)io;
    if (g_kbd.load() != 1) was_open = false;
}

static void notice_draw(void) {
    ImGui::PushFont(g_menu_font);
    ImVec2 at;
    float w;
    pg_dialog("##note", false, tr(g_note_title), tr(g_note_text), 18 + 36, &at, &w);
    // OK: clicked, A on it, or any face button / + (only one choice: whichever the player's layout calls A)
    if (pg_dialog_buttons(ImVec2(at.x, at.y + 18 * ov_unit()), w, "OK", NULL, 1) || ImGui::IsKeyPressed(ImGuiKey_GamepadFaceRight, false) ||
        ImGui::IsKeyPressed(ImGuiKey_GamepadFaceDown, false) || ImGui::IsKeyPressed(ImGuiKey_GamepadStart, false) ||
        ImGui::IsKeyPressed(ImGuiKey_Escape, false))
        g_note = 2;
    pg_dialog_end(false);
    ImGui::PopFont();
}

// A new release found at start: a note in the corner
static void update_note_draw(ImGuiIO &io, const char *version) {
    ImGui::PushFont(g_menu_font);
    float u = ov_unit() * 1.15f, fs = 13 * u, fs2 = 11 * u, ih = 30 * u;
    char t[160];
    snprintf(t, sizeof t, tr_fmt("Version %s available"), *version == 'v' ? version + 1 : version);
    const char *how = tr("Esc > Game to install it");
    ImDrawList *dl = ImGui::GetBackgroundDrawList();
    float iw = menu_prompt_png(NULL, ImVec2(0, 0), ih, "app_icon"), gap = iw > 0 ? 9 * u : 0;
    float w = 10 * u + iw + gap + fmaxf(pg_w(fs, t), pg_w(fs2, how)) + 14 * u, h = 48 * u, m = 16 * u;
    ImVec2 a(m, io.DisplaySize.y - m - h), b(a.x + w, a.y + h);
    dl->AddRectFilled(a, b, IM_COL32(0, 0, 0, 224));
    dl->AddRect(a, b, ov_col(255, 255, 255, 0.22f), 0, 0, fmaxf(1, u));
    menu_prompt_png(dl, ImVec2(a.x + 10 * u, a.y + (h - ih) * 0.5f), ih, "app_icon");
    float x = a.x + 10 * u + iw + gap;
    dl->AddText(ImGui::GetFont(), fs, ImVec2(x, a.y + 8.5f * u), kAccCol, t);
    dl->AddText(ImGui::GetFont(), fs2, ImVec2(x, a.y + 27 * u), kBodyCol, how);
    ImGui::PopFont();
}

// Game thread (runtime/hle/applets.c): the notice over the last frame until the player closes it.
extern "C" void menu_notice_run(const char *title, const char *text) {
    extern void backend_represent(void);
    snprintf(g_note_title, sizeof g_note_title, "%s", title);
    snprintf(g_note_text, sizeof g_note_text, "%s", text);
    input_reset();
    g_note = 1;
    while (g_note.load() == 1 && !g_rt_unwind) {  // ~60 Hz (a reboot closes it)
        uint64_t t0 = SDL_GetTicks();
        backend_represent();
        uint64_t dt = SDL_GetTicks() - t0;
        if (dt < 16) SDL_Delay((uint32_t)(16 - dt));
    }
    g_note = 0;
    input_reset();  // (the button that closed it doesn't reach the game)
}

// The players' screen: the game asked for two players (hle/input.c ShowControllerSupport, the Switch's own "connect the
// controllers" applet), and as there up to four places fill as each one presses L + R on a controller. Player 1, who opened it, is
// there from the start. Opened again, it begins anew. (The mockup: build/maqueta-jugadores, 2026-12-24)
extern "C" void controls_device_draw(ImDrawList *dl, ImVec2 a, ImVec2 b, int style);
static float hint_icon(ImDrawList *dl, ImVec2 at, float h, const char *tok, bool pad, int fam, float scale);
extern "C" bool input_kbm_last(void);
struct PickItem { int style, conn, bat, fam; char name[96]; };  // (conn: 0 -, 1 USB, 2 wireless; bat: % or -1)
static PickItem pick_item(uint32_t id) {
    PickItem x = {};
    x.bat = -1;
    if (id == INPUT_P2_KBM) {
        x.style = 3, x.fam = -1;
        snprintf(x.name, sizeof x.name, "%s", tr("Keyboard and mouse"));
        return x;
    }
    // (a controller without a drawing of its own: its family's - PS4 the DualSense, 360 the Xbox; any other the Xbox-style)
    SDL_GamepadType t = SDL_GetGamepadTypeForID(id);
    bool joy = t == SDL_GAMEPAD_TYPE_NINTENDO_SWITCH_JOYCON_LEFT || t == SDL_GAMEPAD_TYPE_NINTENDO_SWITCH_JOYCON_RIGHT ||
               t == SDL_GAMEPAD_TYPE_NINTENDO_SWITCH_JOYCON_PAIR, pro = t == SDL_GAMEPAD_TYPE_NINTENDO_SWITCH_PRO;
    bool ps = t == SDL_GAMEPAD_TYPE_PS3 || t == SDL_GAMEPAD_TYPE_PS4 || t == SDL_GAMEPAD_TYPE_PS5;
    x.style = pro ? 6 : joy ? 2 : ps ? 1 : 0, x.fam = pro || joy ? 0 : ps ? 2 : 1;
    const char *name = SDL_GetGamepadNameForID(id);
    int same = 1, count = 0;  // (two of the same: "... 2")
    SDL_JoystickID *pads = SDL_GetGamepads(&count);
    for (int j = 0; j < count && pads[j] != id; j++) {
        const char *o = SDL_GetGamepadNameForID(pads[j]);
        same += name && o && !strcmp(name, o);
    }
    SDL_free(pads);
    if (same > 1) snprintf(x.name, sizeof x.name, "%s %d", name ? name : tr("Controller"), same);
    else snprintf(x.name, sizeof x.name, "%s", name ? name : tr("Controller"));
    if (SDL_Gamepad *gp = SDL_GetGamepadFromID(id)) {
        SDL_JoystickConnectionState c = SDL_GetGamepadConnectionState(gp);
        x.conn = c == SDL_JOYSTICK_CONNECTION_WIRED ? 1 : c == SDL_JOYSTICK_CONNECTION_WIRELESS ? 2 : 0;
        int pct = -1;
        SDL_PowerState ps = SDL_GetGamepadPowerInfo(gp, &pct);
        if ((ps == SDL_POWERSTATE_ON_BATTERY || ps == SDL_POWERSTATE_CHARGING) && pct >= 0) x.bat = pct;
    }
    return x;
}
// A line of text with buttons in it - "Press {A} when you're ready" - from `x`; {token}: that button of `fam` (-1: a key), {A}
// and {B} by their name there. align: 0 from x, 0.5 centred on it, 1 ending there. Returns where it is: left and right
static ImVec2 pick_line(ImDrawList *dl, const char *t, float size, float x, float y, float align, int fam, float alpha, float scale) {
    ImFont *f = ImGui::GetFont();
    int v0 = dl->VtxBuffer.Size;
    float at = 0;
    while (*t) {
        const char *open = strchr(t, '{'), *close = open ? strchr(open, '}') : NULL, *end = close ? open : t + strlen(t);
        if (end > t) {
            dl->AddText(f, size, ImVec2(at, y), ov_col(236, 236, 236), t, end);
            at += f->CalcTextSizeA(size, FLT_MAX, 0, t, end).x;
        }
        if (!close) break;
        char tok[16];
        snprintf(tok, sizeof tok, "%.*s", (int)(close - open - 1), open + 1);
        const char *b = tok;
        if (!strcmp(tok, "A")) b = fam < 0 ? "Enter" : fam == 2 ? "Cross" : "A";
        if (!strcmp(tok, "B")) b = fam < 0 ? "Esc" : fam == 2 ? "Circle" : "B";
        const float h = size * 1.25f, room = size * 0.28f;  // (some room on each side, besides the text's own space)
        if (at > 0) at += room;
        at += hint_icon(dl, ImVec2(at, y + size * 0.5f - h * 0.5f), h, b, fam >= 0, fam < 0 ? 0 : fam, scale);
        t = close + 1;
        if (*t) at += room;
    }
    float dx = floorf(x - at * align);
    for (int i = v0; i < dl->VtxBuffer.Size; i++) {
        ImDrawVert &v = dl->VtxBuffer[i];
        v.pos.x += dx;
        v.col = (v.col & ~IM_COL32_A_MASK) | ((ImU32)(((v.col >> IM_COL32_A_SHIFT) & 0xFF) * alpha) << IM_COL32_A_SHIFT);
    }
    return ImVec2(dx, dx + at);
}
static void pick_draw(ImGuiIO &io, float scale) {
    const float W = io.DisplaySize.x, H = io.DisplaySize.y, q = fminf(W, H * 16 / 9) / 100, cx = W * 0.5f;
    ImGui::SetNextWindowPos(ImVec2(0, 0));
    ImGui::SetNextWindowSize(io.DisplaySize);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowBorderSize, 0);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0, 0));
    ImGui::Begin("##players", NULL, ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoSavedSettings |
                                        ImGuiWindowFlags_NoNav | ImGuiWindowFlags_NoBackground);
    ImGui::PopStyleVar(2);
    ImGui::PushFont(g_menu_font);
    ImDrawList *dl = ImGui::GetWindowDrawList();
    ImFont *f = ImGui::GetFont();
    Joined who[4];
    int n;
    {
        std::lock_guard<std::mutex> lock(g_join_lock);
        memcpy(who, g_joined, sizeof who), n = g_join_n;
    }
    PickItem item[4];
    bool kbm = false;
    for (int i = 0; i < n; i++) item[i] = pick_item(who[i].id), kbm |= who[i].id == INPUT_P2_KBM;
    const int fam = n ? item[0].fam : -1;  // (player 1's buttons)

    const float top = H * 0.5f - 19 * q, bottom = top + 36 * q, ln = fmaxf(1, floorf(q * 0.1f));
    dl->AddRectFilled(ImVec2(0, 0), io.DisplaySize, IM_COL32(0, 0, 0, 150));
    dl->AddRectFilled(ImVec2(0, top), ImVec2(W, bottom), IM_COL32(0, 0, 0, 225));
    dl->AddRectFilled(ImVec2(0, top), ImVec2(W, top + ln), ov_col(255, 255, 255, 0.2f));
    dl->AddRectFilled(ImVec2(0, bottom - ln), ImVec2(W, bottom), ov_col(255, 255, 255, 0.2f));
    pick_line(dl, tr("Press {L} + {R} on the controller"), 2.3f * q, cx, top + 2.6f * q, 0.5f, 0, 1, scale);
    if (!kbm) pick_line(dl, tr("On the keyboard: {Q} + {E}"), 1.35f * q, cx, top + 6 * q, 0.5f, -1, 0.7f, scale);

    // (as the arrows over their Yoshis, unless they choose others)
    static const int colour[4][3] = {{0x3f, 0xa5, 0x35}, {0xe2, 0x3b, 0x2e}, {0x2f, 0x6f, 0xe0}, {0xf0, 0x9a, 0x1a}};
    const float cw = 19 * q, ch = 19.5f * q, gap = 1.6f * q, x0 = cx - 2 * cw - 1.5f * gap, y0 = top + 9 * q;
    auto centred = [&](float size, float mid, float y, ImU32 col, const char *t) {
        dl->AddText(f, size, ImVec2(floorf(mid - f->CalcTextSizeA(size, FLT_MAX, 0, t).x * 0.5f), y), col, t);
    };
    for (int i = 0; i < 4; i++) {
        ImVec2 a(floorf(x0 + i * (cw + gap)), floorf(y0)), b(floorf(a.x + cw), floorf(a.y + ch));
        float mid = (a.x + b.x) * 0.5f;
        char t[128];
        if (i >= n) {  // (nobody yet: its number)
            dl->AddRect(a, b, ov_col(255, 255, 255, 0.28f), 0, 0, fmaxf(1, 0.14f * q));
            snprintf(t, sizeof t, "%d", i + 1);
            centred(3.6f * q, mid, (a.y + b.y) * 0.5f - 1.8f * q, ov_col(255, 255, 255, 0.42f), t);
            continue;
        }
        const int *c = colour[i];
        const PickItem &x = item[i];
        dl->AddRectFilled(a, b, ov_col(10 + c[0] * 13 / 100, 10 + c[1] * 13 / 100, 10 + c[2] * 13 / 100));
        dl->AddRect(a, b, ov_col(c[0], c[1], c[2]), 0, 0, fmaxf(2, 0.28f * q));
        snprintf(t, sizeof t, tr("P%d"), i + 1);
        float tw = f->CalcTextSizeA(1.6f * q, FLT_MAX, 0, t).x;
        dl->AddRectFilled(ImVec2(a.x + q, a.y + q), ImVec2(a.x + 2.6f * q + tw, a.y + 3.1f * q), ov_col(c[0], c[1], c[2]), 0.3f * q);
        dl->AddText(f, 1.6f * q, ImVec2(a.x + 1.8f * q, a.y + 1.25f * q), IM_COL32_WHITE, t);
        // (a press: 0.28 s, up to 18% larger and back)
        float k = (float)(SDL_GetTicks() - who[i].moved) / 280.0f, s = 1;
        if (who[i].moved && k < 1) s += 0.18f * (k < 0.4f ? sinf(k / 0.4f * 1.5708f) : (1 + cosf((k - 0.4f) / 0.6f * 3.14159265f)) * 0.5f);
        ImVec2 m(mid, a.y + 8.7f * q);
        controls_device_draw(dl, ImVec2(m.x - 6.5f * q * s, m.y - 4.6f * q * s), ImVec2(m.x + 6.5f * q * s, m.y + 4.6f * q * s), x.style);
        snprintf(t, sizeof t, "%s", x.name);
        for (size_t l = strlen(t); l > 4 && f->CalcTextSizeA(1.25f * q, FLT_MAX, 0, t).x > cw - 1.6f * q;) {  // (a long name: cut, by whole letters)
            l -= 3 + !strncmp(t + l - 3, "...", 3);
            while (l && (t[l] & 0xC0) == 0x80) l--;
            snprintf(t + l, sizeof t - l, "...");
            l = strlen(t);
        }
        centred(1.25f * q, mid, a.y + 14.2f * q, ov_col(229, 229, 229), t);
        const char *conn = x.conn == 1 ? "USB" : x.conn == 2 ? tr("Wireless") : "";
        if (x.bat >= 0) snprintf(t, sizeof t, "%s%s%d %%", conn, *conn ? " · " : "", x.bat);
        else snprintf(t, sizeof t, "%s", conn);
        centred(1.05f * q, mid, a.y + 16.1f * q, ov_col(165, 167, 172), t);
    }
    // player 1 goes on (a click on it too), or back
    ImVec2 at = pick_line(dl, tr("Press {A} when you're ready"), 1.8f * q, cx, y0 + ch + 2.1f * q, 0.5f, fam, n > 1 ? 1 : 0.35f, scale);
    ImGui::SetCursorScreenPos(ImVec2(at.x, y0 + ch + 1.4f * q));
    if (ImGui::InvisibleButton("##ready", ImVec2(at.y - at.x, 3.2f * q)) && n > 1) g_pick = 2;
    char back[64];
    snprintf(back, sizeof back, "{B} %s", tr("Back"));
    at = pick_line(dl, back, 1.4f * q, W - 3 * q, bottom + 2.4f * q, 1, fam, 1, scale);
    ImGui::SetCursorScreenPos(ImVec2(at.x, bottom + 1.8f * q));
    if (ImGui::InvisibleButton("##back", ImVec2(at.y - at.x, 2.6f * q))) g_pick = 3;
    ImGui::PopFont();
    ImGui::End();
}
// Game thread (hle/input.c ShowControllerSupport): the screen over the last frame until player 1 goes on or back. Returns how many
// play (2 to 4) and their devices, player 1's first; 0: cancelled
extern "C" int menu_players_run(uint32_t ids[4]) {
    extern void backend_represent(void);
    input_reset();
    uint32_t primary = input_primary_id();
    {   // (player 1's device: the keyboard and mouse when they were used last, else the controller)
        std::lock_guard<std::mutex> lock(g_join_lock);
        g_joined[0] = {!primary || input_kbm_last() ? INPUT_P2_KBM : primary, 0}, g_join_n = 1;
    }
    g_pick = 1;
    // (tests: RECOMP_P2_PICK_AUTO=cancel: back; hle/input_players.c RECOMP_PLAYERS_AUTO)
    const char *cancel = getenv("RECOMP_P2_PICK_AUTO");
    static int opened;  // (cancel:<n>: from the n-th time on)
    opened++;
    if (cancel && !strncmp(cancel, "cancel", 6) && opened >= (cancel[6] ? atoi(cancel + 7) : 1)) g_pick = 3;
    while (g_pick.load() == 1 && !g_rt_unwind) {  // ~60 Hz
        uint64_t t0 = SDL_GetTicks();
        backend_represent();
        uint64_t dt = SDL_GetTicks() - t0;
        if (dt < 16) SDL_Delay((uint32_t)(16 - dt));
    }
    int n = 0;
    if (g_pick.load() == 2) {
        std::lock_guard<std::mutex> lock(g_join_lock);
        for (; n < g_join_n; n++) ids[n] = g_joined[n].id;
    }
    g_pick = 0;
    input_reset();  // (the press that chose doesn't reach the game)
    return n >= 2 ? n : 0;
}

// Game thread (runtime/hle/swkbd.c): show the dialog, re-present the last frame until it's answered.
// Returns 1 confirmed (out = text, UTF-8), 0 cancelled.
extern "C" int menu_keyboard_run(const char *initial, int max_len, char *out, int cap) {
    extern void backend_represent(void);
    snprintf(g_kbd_text, sizeof g_kbd_text, "%s", initial ? initial : "");
    g_kbd_max = max_len > 0 && max_len < (int)sizeof g_kbd_text / 4 ? max_len : 8;
    input_reset();
    g_kbd = 1;
    // (test) RECOMP_KBD_AUTO=<text>: answer at once
    if (getenv("RECOMP_KBD_AUTO")) { snprintf(g_kbd_text, sizeof g_kbd_text, "%s", getenv("RECOMP_KBD_AUTO")); g_kbd = 2; }
    while (g_kbd.load() == 1 && !g_rt_unwind) {  // ~60 Hz (a reboot cancels)
        uint64_t t0 = SDL_GetTicks();
        backend_represent();
        uint64_t dt = SDL_GetTicks() - t0;
        if (dt < 16) SDL_Delay((uint32_t)(16 - dt));
    }
    bool ok = g_kbd.load() == 2 && g_kbd_text[0];
    if (ok) snprintf(out, cap, "%s", g_kbd_text);
    g_kbd = 0;
    input_reset();
    return ok;
}

// Draw the settings tabs in the current window, with a Prelaunch tab when the launcher supplies one.
static float hint_icon(ImDrawList *dl, ImVec2 at, float h, const char *tok, bool pad, int fam, float scale);
static int hint_force(void);
static float g_tabbar_ends;  // (the room the L / R icons take at each end of the tab bar)
// The tab bar's ends: the buttons that switch its tabs, the player's own (as the hint bar) - L / R (Q / E), or for a
// page's own tabs (trig: the Layout page's controllers, controls_ui.mm) ZL / ZR (Z / C). Returns the room each end takes.
float menu_bar_ends(ImDrawList *bdl, ImVec2 bp, float bw, float item_h, float scale, bool trig) {
    bool ov = g_ov;
    float u = ov_unit(), fs0 = ImGui::GetFontSize();
    ImGuiContext *gc = ImGui::GetCurrentContext();
    bool padsrc = hint_force() >= 0 ? hint_force() < 3 : gc->NavInputSource == ImGuiInputSource_Gamepad;
    int fam = hint_force() >= 0 && hint_force() < 3 ? hint_force() : menu_pad_family();
    const char *lk = trig ? (padsrc ? (fam >= 2 ? "L2" : fam == 1 ? "LT" : "ZL") : "Z")
                          : padsrc ? (fam >= 2 ? "L1" : fam == 1 ? "LB" : "L") : "Q";
    const char *rk = trig ? (padsrc ? (fam >= 2 ? "R2" : fam == 1 ? "RT" : "ZR") : "C")
                          : padsrc ? (fam >= 2 ? "R1" : fam == 1 ? "RB" : "R") : "E";
    float ih = fs0 * 1.05f, iy = bp.y + (item_h - ih) * 0.5f;
    auto icon_w = [&](const char *tok) {  // (hint_icon's own widths, to place the right one)
        if (float pw = menu_prompt_icon(NULL, ImVec2(0, 0), ih, tok, padsrc ? fam : -1)) return pw;
        ImFont *f = ImGui::GetFont();
        if (padsrc) return fmaxf(f->CalcTextSizeA(ih * 0.6f, FLT_MAX, 0, tok).x + ih * 0.6f, ih * 1.25f);
        return fmaxf(f->CalcTextSizeA(ih * 0.62f, FLT_MAX, 0, tok).x + ih * 0.56f, ih);
    };
    if (ov) {  // (.keycap-slot: 4 px in from the end, 12 px to the tabs, centred above an 8 px padding)
        // (the room is the widest pair's of all the controllers and the keyboard, each icon centred in it: the tabs
        // keep their size when the player changes device - owner 2026-12-11)
        static const char *const toks[2][4][2] = {{{"L", "R"}, {"LB", "RB"}, {"L1", "R1"}, {"Q", "E"}},
                                                  {{"ZL", "ZR"}, {"LT", "RT"}, {"L2", "R2"}, {"Z", "C"}}};
        ih = 17 * u * 1.15f, iy = bp.y + (item_h - 8 * u - ih) * 0.5f;
        float ky = bp.y + (item_h - 8 * u - 17 * u) * 0.5f, slot = 0;
        for (int i = 0; i < 4; i++)
            for (const char *t : toks[trig][i])
                slot = fmaxf(slot, i == 3 ? ov_keycap(NULL, ImVec2(0, 0), t, u) : menu_prompt_icon(NULL, ImVec2(0, 0), ih, t, i));
        for (int e = 0; e < 2; e++) {
            const char *t = e ? rk : lk;
            float w = padsrc ? icon_w(t) : ov_keycap(NULL, ImVec2(0, 0), t, u);
            slot = fmaxf(slot, w);
            float x = (e ? bp.x + bw - 4 * u - slot : bp.x + 4 * u) + (slot - w) * 0.5f;
            if (!bdl) continue;  // (only measured: controls_ui.mm sub_tabs)
            if (padsrc) hint_icon(bdl, ImVec2(x, iy), ih, t, true, fam, scale);
            else ov_keycap(bdl, ImVec2(x, ky), t, u);
        }
        return slot + 16 * u;
    } else {
        float lw = hint_icon(bdl, ImVec2(bp.x + 6 * scale, iy), ih, lk, padsrc, fam, scale);
        float rw = icon_w(rk);
        hint_icon(bdl, ImVec2(bp.x + bw - 6 * scale - rw, iy), ih, rk, padsrc, fam, scale);
        return fmaxf(lw, rw) + 18 * scale;
    }
}

static void tabs_body(float scale, void (*prelaunch)(float)) {
    // (id: the page; -1 = Prelaunch)
    struct Tab { const char *name; int id; bool on; };
    Tab tabs[16];
    int ntabs = 0;
    if (prelaunch) tabs[ntabs++] = {"Prelaunch", -1, true};
    // (ids: the pages below; 5-7 were Link's Awakening's and stay unused, so RECOMP_MENU_TAB numbers keep meaning;
    // the old Video page is Display (0) and Graphics (3) now)
    static const char *names[] = {"Display", "Audio", NULL, "Graphics", NULL, NULL, NULL, NULL, "Accessibility", "Game",
                                  NULL, "Language", NULL, "Controls", "Layout"};
    // Display (with Performance's 4, and 12, Overlay, in it: owner 2026-12-24), Graphics, Audio, Controls, Accessibility, Language, Game (2 was Mods; 10 was Updates, in Game now)
    // (13 Controls, 8 Accessibility: owner 2026-12-06; 14 Layout, in game only: owner 2026-12-06)
    static const int order[] = {0, 3, 1, 13, 14, 8, 11, 9};
    for (int i : order)
        if ((i != 9 || !prelaunch) && (i != 14 || g_ov))
            tabs[ntabs++] = {names[i], i, true};
    int cur = 0;  // g_tab / g_tab_request hold ids
    for (int i = 0; i < ntabs; i++) if (tabs[i].id == g_tab) cur = i;
    if (!tabs[cur].on) cur = 0;
    {   // (the menu recorder)
        static int rec_last = -1000;
        if (g_tab != rec_last) menu_rec("tab \"%s\"", tabs[cur].name ? tabs[cur].name : "?"), rec_last = g_tab;
    }
    // L/R (or Q/E) switch tabs, skipping greyed-out ones (not while typing: Q / E are letters then, and the on-screen
    // keyboard has the controller)
    if (g_tab_request_ext >= 0) { g_tab_request = g_tab_request_ext; g_tab_request_ext = -1; }
    {   // RECOMP_MENU_TAB2=<id> (tests): that tab 30 frames after the menu opened - a page turn to look at
        static const char *tab2 = getenv("RECOMP_MENU_TAB2");
        static int frames;
        if (tab2 && ++frames == 30) g_tab_request = g_focus_tab = atoi(tab2), g_focus_frames = 0;  // (the cursor along, as L / R)
    }
    bool any_popup = ImGui::IsPopupOpen("", ImGuiPopupFlags_AnyPopupId), typing = ui_text_busy();
    static int focused_tab = -99;  // the tab the controller's cursor is on (from the frame before; -99: none)
    bool lr_in_page = false;  // L / R with the cursor on a row of the page: it goes to the new page's first row
    if (!any_popup && !opt_dropdown_recent() && !typing) {
        int step = ImGui::IsKeyPressed(ImGuiKey_GamepadR1, false) || ImGui::IsKeyPressed(ImGuiKey_E, false) ? 1
                 : ImGui::IsKeyPressed(ImGuiKey_GamepadL1, false) || ImGui::IsKeyPressed(ImGuiKey_Q, false) ? -1 : 0;
        if (step) {
            static int nlog;
            if (nlog++ < 200) LOG("[menutab] step %d from tab %d (ImGui frame %d)\n", step, tabs[cur].id, ImGui::GetFrameCount());
            int i = cur;
            do i = (i + step + ntabs) % ntabs; while (!tabs[i].on);
            g_tab_request = tabs[i].id;
            // the cursor on the tab bar goes along (left behind, A on it switched straight back; user 2026-10-11)
            if (focused_tab != -99) g_focus_tab = tabs[i].id, g_focus_frames = 0;
            // ... and from a row of the page, to the new page's first row. Left alone, the row it was on disappears
            // with its page, ImGui puts the cursor on the first item it finds - the Display tab - and the cursor
            // arriving on a tab shows that tab: L / R showed the next tab and then Display a frame later (owner's
            // menu recording, 2026-11-21: from Audio, Overlay then Display)
            else if (ImGui::GetCurrentContext()->NavCursorVisible) lr_in_page = true;
        }
    }
    bool down_from_tab = lr_in_page;  // (the sidebar: Down moves between categories; Right / A goes into the page)
    // ---- The sidebar (0.4.1, owner 2026-11-17: "modern, more controller and mouse and keyboard friendly"): the
    // categories in a column on the left, the page on the right. The controller's cursor on a category shows its page
    // at once; A / Enter / a click (or Right) goes into the page; B / Esc in a page comes back here (the menu window:
    // menu_sidebar_focused), B / Esc here closes. L / R (Q / E) switch categories from anywhere.
    // (the categories as tabs along the top, L / R (Q / E) drawn at its ends; the
    // controller's cursor on a tab shows its page, Down / A / a click goes into it, B / Esc in a page comes back up)
    g_sidebar_was = g_sidebar_focused;
    float fs0 = ImGui::GetFontSize(), item_h = fs0 * 1.85f, bar_pad = 7 * scale;
    int show = g_tab_request >= 0 || g_tab_request == -1 ? g_tab_request : tabs[cur].id;  // (the page drawn this frame)
    bool enter_page = down_from_tab;
    // (the in-game menu, the mockup's .tabs-bar: tabs 30 px high in equal columns between the Q / E key caps, a
    // hairline under them)
    bool ov = g_ov;
    float u = ov_unit(), ln = ov_line(u);
    if (ov) item_h = 30 * u, bar_pad = 0;
    ImGui::PushStyleColor(ImGuiCol_ChildBg, ov ? ImVec4(0, 0, 0, 0) : g_theme.Cover);
    ImGui::PushStyleVar(ImGuiStyleVar_ChildRounding, (g_theme.light ? 18 : 10) * scale);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(bar_pad, bar_pad));
    ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(0, 0));
    ImGui::BeginChild("##nav", ImVec2(0, item_h + 2 * bar_pad + (ov ? ln : 0)), ImGuiChildFlags_AlwaysUseWindowPadding,
                      ImGuiWindowFlags_NavFlattened | ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse);
    ImDrawList *bdl = ImGui::GetWindowDrawList();
    ImVec2 bp = ImGui::GetCursorScreenPos();
    float bw = ImGui::GetContentRegionAvail().x;
    g_tabbar_ends = menu_bar_ends(bdl, bp, bw, item_h, scale, false);  // (L / R at the ends)
    // the tabs centred between them, fitted: less padding first, then a smaller font (down to 70%)
    float lo = bp.x + g_tabbar_ends, hi = bp.x + bw - g_tabbar_ends, room = hi - lo;
    float textsum = 0;
    for (int k = 0; k < ntabs; k++) textsum += ImGui::CalcTextSize(tr(tabs[k].name)).x;
    // (a gap between the tabs, so a lit tab never touches the one beside it)
    float tpad = 18 * scale, fsc = 1, tgap = 8 * scale, gaps = tgap * (ntabs - 1);
    if (textsum + 2 * ntabs * tpad + gaps > room) tpad = fmaxf(5 * scale, (room - gaps - textsum) / (2 * ntabs));
    if (textsum + 2 * ntabs * tpad + gaps > room) fsc = fmaxf(0.7f, (room - gaps - 2 * ntabs * tpad) / textsum);
    float total = textsum * fsc + 2 * ntabs * tpad + gaps, tx = lo + fmaxf(0, (room - total) * 0.5f);
    // (the mockup: equal columns, the names in capitals, 13 px, letter-spacing 0.06em, fitted down to 70%)
    // (in game, owner 2026-12-06: about 5 tabs at a time, the shown one in the middle - Q / E and the cursor slide them)
    int vis = ov ? (ntabs < 5 ? ntabs : 5) : ntabs, first = 0;
    if (ov) {
        int si = 0;
        for (int k = 0; k < ntabs; k++) if (tabs[k].id == show) si = k;
        first = si - vis / 2;
        if (first > ntabs - vis) first = ntabs - vis;
        if (first < 0) first = 0;
    }
    float colw = room / vis, ov_fs = 13 * u;
    char upn[16][48];
    bool lit[16] = {};  // (in game: under the mouse)
    if (ov) {
        ImFont *f = ImGui::GetFont();
        for (int k = 0; k < ntabs; k++) {
            snprintf(upn[k], sizeof upn[k], "%s", tr(tabs[k].name));
            tr_upper(upn[k]);
            float tw = ov_text_w(f, 13 * u, upn[k], 0.06f);
            if (tw > colw - 16 * u && tw > 0) ov_fs = fminf(ov_fs, fmaxf(0.7f * 13 * u, 13 * u * (colw - 16 * u) / tw));
        }
    }
    for (int k = 0; k < ntabs; k++) {
        if (ov && (k < first || k >= first + vis)) continue;
        const Tab &t = tabs[k];
        ImGui::PushID(t.id + 1000);
        float w = ov ? colw : ImGui::CalcTextSize(tr(t.name)).x * fsc + 2 * tpad;
        ImVec2 p(ov ? lo + (k - first) * colw : tx, bp.y);
        tx += w + tgap;
        ImGui::SetCursorScreenPos(p);
        ImGui::BeginDisabled(!t.on);
        ImGui::PushStyleColor(ImGuiCol_NavCursor, ImVec4(0, 0, 0, 0));  // (drawn below: the fill and the gold outline)
        bool clicked = ImGui::InvisibleButton("##cat", ImVec2(w, item_h), ImGuiButtonFlags_EnableNav);
        ImGui::PopStyleColor();
        // (no Prelaunch in game: the cursor starts on the category that is shown)
        if (g_focus_tab == -1 && !prelaunch) g_focus_tab = -100;
        bool focus_here = g_focus_tab == t.id || (g_focus_tab == -100 && t.id == show);
        if (focus_here && !any_popup) {  // the controller's cursor starts on this category
            ImGui::SetFocusID(ImGui::GetItemID(), ImGui::GetCurrentWindow());
            ImGui::SetNavCursorVisible(true);
            if (++g_focus_frames >= 4) g_focus_tab = -99, g_focus_frames = 0;
            else g_focus_tab = t.id;
        }
        bool hov = ImGui::IsItemHovered(), foc = ImGui::IsItemFocused() && ImGui::GetCurrentContext()->NavCursorVisible;
        bool mouse_on = ImGui::IsItemHovered(ImGuiHoveredFlags_NoNavOverride);  // (hov is the cursor's too)
        if (ImGui::IsItemFocused()) {
            static int rec_tab = -1000;
            if ((rec_tab != t.id || !g_sidebar_was) && foc) menu_rec("cursor on tab \"%s\"", t.name), rec_tab = t.id;
            focused_tab = t.id;
        }
        else if (focused_tab == t.id) focused_tab = -99;
        // the cursor arriving on a category shows its page (not the mouse passing over: that only lights it)
        // (Up from a page's first row lands on whichever tab ImGui finds nearest - often another one, whose page then
        // showed; owner 2026-11-24: "going up and down" jumped tabs. Arriving from the page: the page's own tab.)
        if (foc && !g_sidebar_was && t.id != show && g_focus_tab == -99) g_focus_tab = show, g_focus_frames = 0;
        else if (foc && t.on && t.id != show && g_focus_tab == -99) g_tab_request = show = t.id;
        // (Up on the tab bar: nothing above it - ImGui took the nearest item anywhere, the page's last rows)
        if (foc && !any_popup && (ImGui::IsKeyPressed(ImGuiKey_GamepadDpadUp) || ImGui::IsKeyPressed(ImGuiKey_GamepadLStickUp) ||
                                  ImGui::IsKeyPressed(ImGuiKey_UpArrow)))
            ImGui::NavMoveRequestCancel();
        if (clicked && t.on) {
            g_tab_request = show = t.id;
            if (ImGui::GetCurrentContext()->NavCursorVisible) enter_page = true;  // (A / Enter: into the page)
        }
        if (foc && t.on && !any_popup && (ImGui::IsKeyPressed(ImGuiKey_GamepadDpadDown, false) ||
                                          ImGui::IsKeyPressed(ImGuiKey_GamepadLStickDown, false) ||
                                          ImGui::IsKeyPressed(ImGuiKey_DownArrow, false)))
            enter_page = true;
        bool sel = t.id == show;
        float r = 7 * scale, fs = ImGui::GetFontSize() * fsc;
        ImVec2 q(p.x + w, p.y + item_h);
        // (the shown tab: a lighter surface with a red line under its name; red as an accent, not a fill)
        float ty = p.y + (item_h - fs) * 0.5f;  // (the name's place)
        if (ov) {  // (drawn after the loop: the bar slides)
            lit[k] = mouse_on;  // (not the cursor: back from the page it is on the nearest tab for a frame, then on the shown one)
            ImGui::EndDisabled();
            ImGui::PopID();
            continue;
        } else if (g_theme.light) {  // (the book: the shown tab a gold pill on the red cover, the others cream lettering)
            r = item_h * 0.5f;
            if (sel) bdl->AddRectFilled(p, q, theme_u32(kAccentV), r);
            else if (hov || foc) bdl->AddRectFilled(p, q, IM_COL32(255, 255, 255, 40), r);
        } else if (sel || hov || foc) bdl->AddRectFilled(p, q, theme_u32(sel ? kBoxV : kSurfaceHoverV), r);
        if (sel && !g_theme.light) {
            float lw2 = ImGui::GetFont()->CalcTextSizeA(ImGui::GetFontSize() * fsc, FLT_MAX, 0, tr(t.name)).x;
            float ly = q.y - fmaxf(3, 5 * scale);
            bdl->AddRectFilled(ImVec2(p.x + (w - lw2) * 0.5f, ly), ImVec2(p.x + (w + lw2) * 0.5f, ly + fmaxf(2, 3 * scale)), kText, 2 * scale);
        }
        if (foc) bdl->AddRect(ImVec2(p.x + 1, p.y + 1), ImVec2(q.x - 1, q.y - 1), kGold, r, 0, fmaxf(2, 2.5f * scale));
        ImVec2 ts = ImGui::GetFont()->CalcTextSizeA(fs, FLT_MAX, 0, tr(t.name));
        bdl->AddText(ImGui::GetFont(), fs, ImVec2(p.x + (w - ts.x) * 0.5f, ty),
                     !t.on ? kTextOff : g_theme.light ? (sel ? kText : theme_u32(g_theme.CoverText, foc || hov ? 1.0f : 0.85f))
                                  : sel || foc || hov ? kText : kTextDim, tr(t.name));
        ImGui::EndDisabled();
        ImGui::PopID();
    }
    if (ov) {  // .tab-btn: hairlines between them; the shown one white over a gold glow
        // (owner 2026-12-11: the controller's cursor on the bar, or the mouse in use - the gold glow; in the page -
        // only a faint line under the shown tab. The glow and the row slide, about 0.15 s)
        static float row, at, heat;  // (the first column's tab, the glow's, its strength)
        static int last_frame = -2;
        bool snap = ImGui::GetFrameCount() > last_frame + 1;
        last_frame = ImGui::GetFrameCount();
        bool cursor = ImGui::GetCurrentContext()->NavCursorVisible, on_bar = cursor && focused_tab != -99;
        int si = 0;
        for (int k = 0; k < ntabs; k++) if (tabs[k].id == show) si = k;
        ov_ease(row, (float)first, snap);
        ov_ease(at, (float)si, snap);
        ov_ease(heat, on_bar || !cursor ? 1 : 0, snap);
        float by = bp.y + item_h;
        auto tab_x = [&](float k) { return lo + (k - row) * colw; };
        bdl->PushClipRect(ImVec2(lo, bp.y), ImVec2(hi + ln + 1, by), true);
        for (int k = 0; k <= ntabs; k++)  // (not through the glow while it slides)
            if (fabsf(k - at - 0.5f) > 0.49f) bdl->AddRectFilled(ImVec2(tab_x(k), bp.y + 3 * u), ImVec2(tab_x(k) + ln, by - 10 * u), ov_col(255, 255, 255, 0.22f));
        ImVec2 p(tab_x(at), bp.y), q(p.x + colw, by);
        float ym = by - item_h * 0.58f;
        ImU32 g_hi = ov_col(OV_ACCENT, 0.28f * heat), g_mid = ov_col(OV_ACCENT, 0.06f * heat), g_lo = ov_col(OV_ACCENT, 0);
        bdl->AddRectFilledMultiColor(ImVec2(p.x, ym), q, g_mid, g_mid, g_hi, g_hi);
        bdl->AddRectFilledMultiColor(p, ImVec2(q.x, ym), g_lo, g_lo, g_mid, g_mid);
        bdl->AddRectFilled(ImVec2(p.x, by - (1.5f + 0.5f * heat) * u), q, ov_col(OV_ACCENT, 0.65f + 0.35f * heat));
        ImFont *f = ImGui::GetFont();
        for (int k = 0; k < ntabs; k++) {
            float tw = ov_text_w(f, ov_fs, upn[k], 0.06f);
            ImU32 col = !tabs[k].on ? ov_col(110, 112, 117) : k == si || lit[k] ? ov_col(255, 255, 255) : ov_col(167, 169, 173);
            ov_text(bdl, f, ov_fs, ImVec2(tab_x(k) + (colw - tw) * 0.5f, bp.y + (item_h - 8 * u - ov_fs) * 0.5f), col, upn[k], 0.06f);
        }
        bdl->PopClipRect();
        bdl->AddRectFilled(ImVec2(bp.x, by), ImVec2(bp.x + bw, by + ln), ov_col(255, 255, 255, 0.22f));
    }
    ImGui::EndChild();
    ImGui::PopStyleVar(3);
    ImGui::PopStyleColor();
    g_sidebar_focused = focused_tab != -99;
    ImVec2 page_size(0, 0);
    g_book_gutter = 0;
    if (ov) ImGui::SetCursorScreenPos(ImVec2(ImGui::GetItemRectMin().x, ImGui::GetItemRectMax().y +
        (show == 13 || show == 14 ? 14 : 36) * u));  // (.options-header's 28 px + .options-body's 8; closer for a page's own tabs: owner 2026-12-24)
    else ImGui::Dummy(ImVec2(0, 6 * scale));

    // ---- the page
    for (int k = 0; k < ntabs; k++) if (tabs[k].id == show) cur = k;
    g_tab = tabs[cur].id;
    opt_focus_first(enter_page);
    ImGui::BeginChild("##page", page_size, ImGuiChildFlags_None, ImGuiWindowFlags_NavFlattened);
    // pages that aren't option rows (Controls - the bindings table -, Prelaunch): their first control
    if (enter_page && (g_tab == -1 || g_tab == 8 || g_tab == 14 || g_tab == 13)) {
        opt_focus_first(false);
        ImGui::SetKeyboardFocusHere();
        ImGui::SetNavCursorVisible(true);
    }
    switch (g_tab) {
    case -1: prelaunch(scale); break;
    case 0: tab_display(); break;
    case 3: tab_graphics(); break;
    case 1: tab_audio(); break;
    case 8: tab_about(); break;
    case 13: tab_controls(); break;
    case 14: controls_layout_page(); break;
    case 9: tab_quit(scale); break;
    case 11: tab_language(); break;
    }
    static const char *scroll_test = getenv("RECOMP_MENU_SCROLL");  // test hook: page scroll, 0..1
    if (scroll_test) ImGui::SetScrollY(ImGui::GetScrollMaxY() * (float)atof(scroll_test));
    ImGui::EndChild();
    g_book_gutter = 0;
    g_tab_request = -2;
    opt_focus_first(false);  // (a page without option rows: nothing took it)
}

// ---- The hint bar (0.4.1): at the bottom of the menu, what each button does right now, with the player's own
// buttons - the controller's names when it was used last (Xbox A / B / LB / RB, PlayStation Cross / Circle / L1 / R1,
// Nintendo A / B / L / R), else the keyboard's - as small key caps.
extern "C" int input_pad_family(void);  // runtime/hle/input.c: 1 Xbox, 2 PlayStation, 0 Nintendo / other
// (the start page, setup.mm: its Settings view uses the sidebar too, with its own B / Esc and hint bar)
bool menu_sidebar_focused(void) { return g_sidebar_was; }
void menu_focus_sidebar(void) { g_focus_tab = -100, g_focus_frames = 0; }
float menu_hint_bar_height(float scale) { return g_ov ? 30 * ov_unit() : ImGui::GetFontSize() * 0.8f + 30 * scale; }
static float hint_bar_height(float scale) { return menu_hint_bar_height(scale); }
// The hint bar's icons (0.4.5, owner 2026-11-18: "actual icons that match the controller or the thing being used"),
// drawn here - no artwork is shipped: a controller's face buttons as discs (Xbox: the letter in its colour;
// PlayStation: the cross / circle shapes; Switch: a light disc with the letter, as the game's own icons), its
// shoulder buttons as bumper shapes, Menu / Options / Plus; the keyboard's keys as key caps, the arrows as arrows.
// One token of a hint ("LB", "Cross", "Left", "Enter"...): draws it at `at` in a box `h` high, returns its width.
// RECOMP_MENU_HINTS=pad0 / pad1 / pad2 / keys: the bar as with a Switch / Xbox / PlayStation controller or the keyboard (tests).
static int hint_force(void) {
    static int v = -2;
    if (v == -2) {
        const char *e = getenv("RECOMP_MENU_HINTS");
        v = !e ? -1 : !strcmp(e, "keys") ? 3 : !strncmp(e, "pad", 3) && e[3] >= '0' && e[3] <= '2' ? e[3] - '0' : -1;
    }
    return v;
}
// ---- Button prompt pictures (owner 2026-12-06): Kenney's Input Prompts 1.5 (CC0, runtime/ui/prompts - only the ones
// the menu uses, the 128 px "Double" set), in place of the drawn icons below where there is one. Each is read once
// (SDL_LoadPNG), cut to its opaque part, and made at each height it is drawn at by averaging the source's pixels into
// the target's (alpha-weighted: no dark fringe), so it stays sharp at any menu size without mipmaps.
#ifndef __APPLE__
extern "C" uint64_t vk_imgui_texture_rgba(const void *rgba, int w, int h);  // (nvn/vulkan/imgui_glue.cpp)
#endif
static const char *prompt_file(const char *tok, int fam) {
    if (fam < 0) {  // the keyboard
        static const char *const k[][2] = {{"Q", "keyboard_q"}, {"E", "keyboard_e"}, {"Enter", "keyboard_enter"},
            {"Esc", "keyboard_escape"}, {"Tab", "keyboard_tab"}, {"F11", "keyboard_f11"}, {"Alt", "keyboard_alt"},
            {"Left", "keyboard_arrow_left"}, {"Right", "keyboard_arrow_right"}, {"Up", "keyboard_arrow_up"},
            {"Down", "keyboard_arrow_down"}};
        for (auto &e : k) if (!strcmp(tok, e[0])) return e[1];
        return NULL;
    }
    if (!strcmp(tok, "DLeft") || !strcmp(tok, "DRight")) {  // (the d-pad: the HDR calibration's hints - hdr_cal)
        static const char *const d[3][2] = {{"switch_dpad_left", "switch_dpad_right"}, {"xbox_dpad_left", "xbox_dpad_right"},
                                            {"playstation_dpad_left", "playstation_dpad_right"}};
        return d[fam == 3 ? 1 : fam >= 0 && fam <= 2 ? fam : 0][tok[1] == 'R'];
    }
    bool ok = !strcmp(tok, "A") || !strcmp(tok, "Cross"), no = !strcmp(tok, "B") || !strcmp(tok, "Circle");
    bool lb = !strcmp(tok, "L") || !strcmp(tok, "LB") || !strcmp(tok, "L1");
    bool rb = !strcmp(tok, "R") || !strcmp(tok, "RB") || !strcmp(tok, "R1");
    bool menu = !strcmp(tok, "Menu") || !strcmp(tok, "Options") || !strcmp(tok, "Plus");
    // (the triggers: the Layout page's own tabs - menu_bar_ends)
    if (!strcmp(tok, "X") || !strcmp(tok, "Y") || !strcmp(tok, "Square"))  // (the on-screen keyboard: Delete)
        return fam == 2 ? "playstation_button_color_square" : fam == 3 ? "steamdeck_button_x" : fam == 1 ? "xbox_button_color_x" : "switch_button_y";
    bool lt = !strcmp(tok, "ZL") || !strcmp(tok, "LT") || !strcmp(tok, "L2");
    bool rt = !strcmp(tok, "ZR") || !strcmp(tok, "RT") || !strcmp(tok, "R2");
    if (fam == 2) return ok ? "playstation_button_color_cross" : no ? "playstation_button_color_circle" : lb ? "playstation_trigger_l1"
                       : rb ? "playstation_trigger_r1" : menu ? "playstation5_button_options" : lt ? "playstation_trigger_l2"
                       : rt ? "playstation_trigger_r2" : NULL;
    if (fam == 3) return ok ? "steamdeck_button_a" : no ? "steamdeck_button_b" : lb ? "steamdeck_button_l1" : rb ? "steamdeck_button_r1"
                       : menu ? "steamdeck_button_options" : lt ? "steamdeck_button_l2" : rt ? "steamdeck_button_r2" : NULL;
    if (fam == 1) return ok ? "xbox_button_color_a" : no ? "xbox_button_color_b" : lb ? "xbox_lb" : rb ? "xbox_rb"
                       : menu ? "xbox_button_menu" : lt ? "xbox_lt" : rt ? "xbox_rt" : NULL;
    return ok ? "switch_button_a" : no ? "switch_button_b" : lb ? "switch_button_l" : rb ? "switch_button_r"
         : menu ? "switch_button_plus" : lt ? "switch_button_zl" : rt ? "switch_button_zr" : NULL;
}
float menu_prompt_icon(ImDrawList *dl, ImVec2 at, float h, const char *tok, int fam) {
    return menu_prompt_png(dl, at, h, prompt_file(tok, fam));
}
float menu_prompt_png(ImDrawList *dl, ImVec2 at, float h, const char *name, ImU32 tint) {
#ifdef __APPLE__
    (void)dl, (void)at, (void)h, (void)name, (void)tint;
    return 0;  // (no texture upload here on the Metal backend: the drawn icons)
#else
    if (!name || h < 4) return 0;
    struct Src { std::vector<uint32_t> px; int w = 0, h = 0; bool ok = false; };  // (the opaque part, RGBA)
    static std::unordered_map<std::string, Src> srcs;
    auto it = srcs.find(name);
    if (it == srcs.end()) {
        Src sr;
        char rel[96], dev[128], path[1100];
        snprintf(rel, sizeof rel, "prompts/%s.png", name);
        snprintf(dev, sizeof dev, "runtime/ui/prompts/%s.png", name);
        if (rt_resource(rel, dev, path, sizeof path))
            if (SDL_Surface *s0 = SDL_LoadPNG(path)) {
                if (SDL_Surface *s = SDL_ConvertSurface(s0, SDL_PIXELFORMAT_ABGR8888)) {
                    int x0 = s->w, y0 = s->h, x1 = -1, y1 = -1;
                    for (int y = 0; y < s->h; y++)
                        for (int x = 0; x < s->w; x++)
                            if (((uint32_t *)((uint8_t *)s->pixels + y * s->pitch))[x] >> 24 > 8)
                                x0 = std::min(x0, x), y0 = std::min(y0, y), x1 = std::max(x1, x), y1 = std::max(y1, y);
                    if (x1 >= x0) {
                        sr.w = x1 - x0 + 1, sr.h = y1 - y0 + 1;
                        sr.px.resize((size_t)sr.w * sr.h);
                        for (int y = 0; y < sr.h; y++)
                            memcpy(&sr.px[(size_t)y * sr.w], (uint8_t *)s->pixels + (y + y0) * s->pitch + x0 * 4, sr.w * 4);
                        sr.ok = true;
                    }
                    SDL_DestroySurface(s);
                }
                SDL_DestroySurface(s0);
            }
        if (!sr.ok) LOG("[menu] button prompt %s: not found or unreadable\n", name);
        it = srcs.emplace(name, std::move(sr)).first;
    }
    const Src &sr = it->second;
    if (!sr.ok) return 0;
    int th = (int)lroundf(h), tw = std::max(1, (int)lroundf((float)sr.w * th / sr.h));
    if (!dl) return (float)tw;
    struct Made { uint64_t tex; };
    static std::unordered_map<std::string, Made> made;  // (name@height)
    std::string key = std::string(name) + "@" + std::to_string(th);
    auto m = made.find(key);
    if (m == made.end()) {
        std::vector<uint32_t> out((size_t)tw * th);
        for (int y = 0; y < th; y++)
            for (int x = 0; x < tw; x++) {  // (the source box this pixel covers, averaged; colour weighted by alpha)
                float fx0 = (float)x * sr.w / tw, fx1 = (float)(x + 1) * sr.w / tw;
                float fy0 = (float)y * sr.h / th, fy1 = (float)(y + 1) * sr.h / th;
                double r = 0, g = 0, b = 0, a = 0, wsum = 0;
                for (int sy = (int)fy0; sy < (int)ceilf(fy1) && sy < sr.h; sy++)
                    for (int sx = (int)fx0; sx < (int)ceilf(fx1) && sx < sr.w; sx++) {
                        float wx = fminf(fx1, sx + 1.0f) - fmaxf(fx0, (float)sx), wy = fminf(fy1, sy + 1.0f) - fmaxf(fy0, (float)sy);
                        float wgt = fmaxf(0, wx) * fmaxf(0, wy);
                        uint32_t p = sr.px[(size_t)sy * sr.w + sx];
                        double pa = (p >> 24) / 255.0 * wgt;
                        r += (p & 255) * pa, g += (p >> 8 & 255) * pa, b += (p >> 16 & 255) * pa, a += pa, wsum += wgt;
                    }
                uint32_t A = wsum > 0 ? (uint32_t)lround(a / wsum * 255) : 0;
                uint32_t R = a > 0 ? (uint32_t)lround(r / a) : 0, G = a > 0 ? (uint32_t)lround(g / a) : 0, B = a > 0 ? (uint32_t)lround(b / a) : 0;
                out[(size_t)y * tw + x] = R | G << 8 | B << 16 | A << 24;
            }
        m = made.emplace(key, Made{g_soft ? soft_texture(out.data(), tw, th) : vk_imgui_texture_rgba(out.data(), tw, th)}).first;
    }
    if (!m->second.tex) return 0;
    ImVec2 p0(floorf(at.x + 0.5f), floorf(at.y + 0.5f));  // (on whole pixels: one texel a pixel)
    dl->AddImage((ImTextureID)m->second.tex, p0, ImVec2(p0.x + tw, p0.y + th), ImVec2(0, 0), ImVec2(1, 1), tint);
    return (float)tw;
#endif
}

static float hint_icon(ImDrawList *dl, ImVec2 at, float h, const char *tok, bool pad, int fam, float scale) {
    if (float pw = menu_prompt_icon(dl, at, h, tok, pad ? fam : -1)) return pw;
    ImFont *f = ImGui::GetFont();
    const ImU32 dark = IM_COL32(22, 22, 26, 255), light = IM_COL32(236, 236, 240, 255), rim = IM_COL32(236, 236, 240, 90);
    float r = h * 0.5f, th = fmaxf(1.5f, h * 0.085f);
    ImVec2 c(at.x + r, at.y + r);
    auto letter = [&](const char *t, ImVec2 mid, float size, ImU32 col) {
        ImVec2 ts = f->CalcTextSizeA(size, FLT_MAX, 0, t);
        dl->AddText(f, size, ImVec2(mid.x - ts.x * 0.5f, mid.y - size * 0.5f), col, t);
    };
    if (pad) {
        bool a = !strcmp(tok, "A") || !strcmp(tok, "Cross"), b = !strcmp(tok, "B") || !strcmp(tok, "Circle");
        if (a || b) {  // a face button
            if (fam == 2) {  // PlayStation: the shape, in its colour
                ImU32 col = a ? IM_COL32(124, 178, 232, 255) : IM_COL32(255, 102, 102, 255);
                dl->AddCircleFilled(c, r, dark, 32);
                dl->AddCircle(c, r - th * 0.3f, rim, 32, fmaxf(1, th * 0.6f));
                float q = r * 0.42f;
                if (a) {
                    dl->AddLine(ImVec2(c.x - q, c.y - q), ImVec2(c.x + q, c.y + q), col, th);
                    dl->AddLine(ImVec2(c.x - q, c.y + q), ImVec2(c.x + q, c.y - q), col, th);
                } else {
                    dl->AddCircle(c, r * 0.5f, col, 24, th);
                }
            } else if (fam == 1) {  // Xbox: a dark disc, the letter in the button's colour
                ImU32 col = a ? IM_COL32(120, 200, 80, 255) : IM_COL32(236, 80, 70, 255);
                dl->AddCircleFilled(c, r, dark, 32);
                dl->AddCircle(c, r - th * 0.3f, col, 32, fmaxf(1, th * 0.6f));
                letter(a ? "A" : "B", c, h * 0.68f, col);
            } else {  // Switch: a light disc, the letter dark
                dl->AddCircleFilled(c, r, light, 32);
                letter(a ? "A" : "B", c, h * 0.68f, dark);
            }
            return h;
        }
        if (!strcmp(tok, "Menu") || !strcmp(tok, "Options")) {  // three lines: in a disc (Xbox), in a pill (PlayStation)
            float w = fam == 2 ? h * 0.72f : h, x0 = at.x;
            if (fam == 2) {
                dl->AddRectFilled(ImVec2(x0, at.y), ImVec2(x0 + w, at.y + h), dark, w * 0.5f);
                dl->AddRect(ImVec2(x0, at.y), ImVec2(x0 + w, at.y + h), rim, w * 0.5f, 0, fmaxf(1, th * 0.6f));
            } else {
                dl->AddCircleFilled(c, r, dark, 32);
                dl->AddCircle(c, r - th * 0.3f, rim, 32, fmaxf(1, th * 0.6f));
            }
            float mx = x0 + w * 0.5f, q = w * 0.24f;
            for (int k = -1; k <= 1; k++)
                dl->AddLine(ImVec2(mx - q, c.y + k * h * 0.17f), ImVec2(mx + q, c.y + k * h * 0.17f), light, fmaxf(1, th * 0.8f));
            return w;
        }
        if (!strcmp(tok, "Plus")) {
            dl->AddCircleFilled(c, r, light, 32);
            float q = r * 0.5f;
            dl->AddLine(ImVec2(c.x - q, c.y), ImVec2(c.x + q, c.y), dark, th * 1.2f);
            dl->AddLine(ImVec2(c.x, c.y - q), ImVec2(c.x, c.y + q), dark, th * 1.2f);
            return h;
        }
        // a shoulder button: a bumper, rounder on its outer top corner
        bool left = tok[0] == 'L';
        ImDrawFlags outer = left ? ImDrawFlags_RoundCornersTopLeft : ImDrawFlags_RoundCornersTopRight;
        float fs = h * 0.6f, w = fmaxf(f->CalcTextSizeA(fs, FLT_MAX, 0, tok).x + h * 0.6f, h * 1.25f);
        ImU32 fill = fam == 0 ? light : dark, ink = fam == 0 ? dark : light;
        ImVec2 p0(at.x, at.y + h * 0.1f), p1(at.x + w, at.y + h * 0.9f);
        dl->AddRectFilled(p0, p1, fill, h * 0.14f);
        dl->AddRectFilled(p0, p1, fill, h * 0.4f, outer);
        if (fam != 0) dl->AddRect(p0, p1, rim, h * 0.4f, outer, fmaxf(1, th * 0.6f));
        letter(tok, ImVec2(at.x + w * 0.5f, c.y), fs, ink);
        return w;
    }
    // the keyboard: a key cap; arrows and Enter as pictures
    int arrow = !strcmp(tok, "Left") ? 0 : !strcmp(tok, "Right") ? 1 : !strcmp(tok, "Up") ? 2 : !strcmp(tok, "Down") ? 3 : -1;
    bool enter = !strcmp(tok, "Enter");
    float fs = h * 0.62f, tw = arrow >= 0 ? 0 : f->CalcTextSizeA(fs, FLT_MAX, 0, tok).x;
    float w = arrow >= 0 ? h : fmaxf(tw + h * 0.56f + (enter ? h * 0.62f : 0), h);
    ImVec2 p1(at.x + w, at.y + h);
    dl->AddRectFilled(ImVec2(at.x, at.y + h * 0.08f), p1, IM_COL32(236, 236, 240, 70), h * 0.2f);  // (the cap's side, below)
    dl->AddRectFilled(at, ImVec2(p1.x, p1.y - h * 0.1f), theme_u32(kSurfaceHoverV), h * 0.2f);
    dl->AddRect(at, ImVec2(p1.x, p1.y - h * 0.1f), theme_u32(kTextV, 0.35f), h * 0.2f, 0, fmaxf(1, scale));
    ImVec2 m(at.x + w * 0.5f, at.y + h * 0.45f);
    if (arrow >= 0) {
        float q = h * 0.2f, k = q * 0.7f;
        ImVec2 t0, t1, t2;
        if (arrow == 0) t0 = ImVec2(m.x - q, m.y), t1 = ImVec2(m.x + k, m.y - q), t2 = ImVec2(m.x + k, m.y + q);
        else if (arrow == 1) t0 = ImVec2(m.x + q, m.y), t1 = ImVec2(m.x - k, m.y + q), t2 = ImVec2(m.x - k, m.y - q);
        else if (arrow == 2) t0 = ImVec2(m.x, m.y - q), t1 = ImVec2(m.x + q, m.y + k), t2 = ImVec2(m.x - q, m.y + k);
        else t0 = ImVec2(m.x, m.y + q), t1 = ImVec2(m.x - q, m.y - k), t2 = ImVec2(m.x + q, m.y - k);
        dl->AddTriangleFilled(t0, t1, t2, kText);
    } else {
        dl->AddText(f, fs, ImVec2(enter ? at.x + h * 0.28f : m.x - tw * 0.5f, m.y - fs * 0.5f), kText, tok);
        if (enter) {  // the return arrow: down, then left
            float x1 = p1.x - h * 0.3f, x0 = x1 - h * 0.34f, y0 = m.y - h * 0.18f, y1 = m.y + h * 0.1f, q = h * 0.11f;
            dl->AddLine(ImVec2(x1, y0), ImVec2(x1, y1), kText, th * 0.8f);
            dl->AddLine(ImVec2(x1, y1), ImVec2(x0, y1), kText, th * 0.8f);
            dl->AddTriangleFilled(ImVec2(x0 - q * 0.6f, y1), ImVec2(x0 + q, y1 - q), ImVec2(x0 + q, y1 + q), kText);
        }
    }
    return w;
}
// One hint: its icons (the key string's parts, "LB / RB" -> two icons), then what they do.
static void key_cap(ImDrawList *dl, ImVec2 &at, const char *key, const char *what, float scale) {
    ImGuiContext *g = ImGui::GetCurrentContext();
    bool pad = hint_force() >= 0 ? hint_force() < 3 : g->NavInputSource == ImGuiInputSource_Gamepad;
    int fam = !pad ? 0 : hint_force() >= 0 ? hint_force() : menu_pad_family();
    ImFont *f = ImGui::GetFont();
    float fs = ImGui::GetFontSize() * 0.8f, h = fs + 10 * scale;
    char buf[64];
    snprintf(buf, sizeof buf, "%s", key);
    for (char *t = buf; t && *t;) {
        char *sep = strstr(t, " / ");
        if (sep) *sep = 0;
        at.x += hint_icon(dl, at, h, t, pad, fam, scale) + (sep ? 5 * scale : 0);
        t = sep ? sep + 3 : NULL;
    }
    ImVec2 ws = f->CalcTextSizeA(fs, FLT_MAX, 0, tr(what));
    dl->AddText(f, fs, ImVec2(at.x + 8 * scale, at.y + (h - fs) * 0.5f), kTextDim, tr(what));
    at.x += 8 * scale + ws.x + 26 * scale;
}
// mode: 0 the menu in game, 1 the start page's settings, 2 the start page's home (Play / Settings / Exit)
void menu_hint_bar(float scale, int mode);
static void hint_bar(float scale, bool in_game) { menu_hint_bar(scale, in_game ? 0 : 1); }
// The in-game menu's footer (the mockup's .options-footer): the hints centred, 24 px apart, each its key caps (light,
// 13 px - the text's height, owner 2026-12-06; a controller's own buttons) 7 px before what they do, 13 px text, 12 px under the page. (Owner 2026-12-06: the
// mockup's Reset All / Reset Category / right-click Back are not added - the hints stay the menu's own.)
// mode: 0 / 1 the menu's (the settings view of the start page too), 2 the start page's Home (Select, Play), 3 the install and
// shader pages (Move, Select), 4 the same with Back, 5 with Left / Right (buttons side by side) - setup.mm; all centred
// a small window's keys, centred in w: {button, what it does}, fam -1: the keyboard (pages.h)
void pg_hints(ImVec2 at, float w, std::initializer_list<std::pair<const char *, const char *>> items, int fam) {
    ImDrawList *dl = ImGui::GetWindowDrawList();
    ImFont *f = ImGui::GetFont();
    float u = ov_unit(), fs = 12 * u, kh = 14 * u, x = 0;
    int v0 = dl->VtxBuffer.Size;
    dl->PushClipRectFullScreen();  // (drawn from the screen's left edge, then moved: the window's own would drop the words)
    for (auto &i : items) {
        if (x > 0) x += 20 * u;
        x += fam >= 0 ? hint_icon(dl, ImVec2(x, at.y), kh, i.first, true, fam, 1) : ov_keycap(dl, ImVec2(x, at.y), i.first, kh / 17);
        x += 6 * u;
        const char *t = tr(i.second);
        dl->AddText(f, fs, ImVec2(x, at.y + kh * 0.5f - fs * 0.5f), ov_col(229, 229, 229), t);
        x += f->CalcTextSizeA(fs, FLT_MAX, 0, t).x;
    }
    dl->PopClipRect();
    float dx = at.x + floorf((w - x) * 0.5f);
    for (int i = v0; i < dl->VtxBuffer.Size; i++) dl->VtxBuffer[i].pos.x += dx;
}
static void hint_bar_ov(float scale, int mode = 0) {
    ImGuiContext *g = ImGui::GetCurrentContext();
    bool pad = hint_force() >= 0 ? hint_force() < 3 : g->NavInputSource == ImGuiInputSource_Gamepad;
    int fam = !pad ? 0 : hint_force() >= 0 ? hint_force() : menu_pad_family();
    ImDrawList *dl = ImGui::GetWindowDrawList();
    ImFont *f = ImGui::GetFont();
    float u = ov_unit(), fs = 13 * u, kh = 13 * u;  // (the icons as high as the text: owner 2026-12-06)
    ImVec2 at = ImGui::GetCursorScreenPos();
    float w = ImGui::GetContentRegionAvail().x, cy = at.y + 12 * u + 9 * u;
    const char *back = g_sidebar_focused || !g->NavCursorVisible ? "Close" : "Back";
    const char *items[5][2];
    int n = 0;
    bool layout = g_tab == 14 && mode < 2, map = g_tab == 13 && mode < 2;  // (pages with tabs of
    // their own - controls_ui.mm: Layout's drawings, Controls' controller and keyboard)
    if (mode >= 6) {  // (the HDR calibration: 6 its steps with a slider, 7 the first of them, 8 its summary - hdr_cal)
        const char *ok = !pad ? "Enter" : fam == 2 ? "Cross" : "A", *no = !pad ? "Esc" : fam == 2 ? "Circle" : "B";
        items[n][0] = pad ? "DLeft / DRight" : "Left / Right", items[n++][1] = mode == 8 ? "Move" : "Adjust";
        items[n][0] = ok, items[n++][1] = mode == 8 ? "Select" : "Next";
        items[n][0] = no, items[n++][1] = mode == 7 ? "Skip" : "Back";
    } else if (mode >= 2) {  // (the start pages: setup.mm)
        if (pad) {
            items[n][0] = fam == 2 ? "Cross" : "A", items[n++][1] = "Select";
            if (mode == 2) items[n][0] = fam == 2 ? "Options" : fam == 1 || fam == 3 ? "Menu" : "Plus", items[n++][1] = "Play";
        } else {
            items[n][0] = mode == 5 ? "Left / Right" : "Up / Down", items[n++][1] = "Move";
            items[n][0] = "Enter", items[n++][1] = "Select";
        }
        if (mode == 4) items[n][0] = !pad ? "Esc" : fam == 2 ? "Circle" : "B", items[n++][1] = "Back";
    } else if (pad) {
        const char *ok = fam == 2 ? "Cross" : "A", *no = fam == 2 ? "Circle" : "B";
        items[n][0] = fam >= 2 ? "L1 / R1" : fam == 1 ? "LB / RB" : "L / R", items[n++][1] = "Category";
        if (layout) items[n][0] = fam >= 2 ? "L2 / R2" : fam == 1 ? "LT / RT" : "ZL / ZR", items[n++][1] = "Controller";
        if (map) items[n][0] = fam >= 2 ? "L2 / R2" : fam == 1 ? "LT / RT" : "ZL / ZR", items[n++][1] = "Device";
        items[n][0] = ok, items[n++][1] = "Select";
        items[n][0] = no, items[n++][1] = back;
    } else {
        items[n][0] = "Q / E", items[n++][1] = "Category";
        if (layout) items[n][0] = "Z / C", items[n++][1] = "Controller";
        if (map) items[n][0] = "Z / C", items[n++][1] = "Device";
        items[n][0] = "Enter", items[n++][1] = "Select";
        items[n][0] = "Left / Right", items[n++][1] = map ? "Side" : "Change";
        items[n][0] = "Esc", items[n++][1] = back;
    }
    // drawn from x 0, then moved to be centred (a controller's icons measure themselves as they are drawn)
    int v0 = dl->VtxBuffer.Size;
    float x = 0;
    for (int i = 0; i < n; i++) {
        if (i) x += 24 * u;
        char buf[64];
        snprintf(buf, sizeof buf, "%s", items[i][0]);
        for (char *t = buf; t && *t;) {
            char *sep = strstr(t, " / ");
            if (sep) *sep = 0;
            if (pad) x += hint_icon(dl, ImVec2(x, cy - kh * 0.5f), kh, t, true, fam, scale);
            else x += ov_keycap(dl, ImVec2(x, cy - kh * 0.5f), t, kh / 17);
            if (sep) x += 4 * u;
            t = sep ? sep + 3 : NULL;
        }
        x += 7 * u;
        const char *what = tr(items[i][1]);
        dl->AddText(f, fs, ImVec2(x, cy - fs * 0.55f), ov_col(229, 229, 229), what);
        x += f->CalcTextSizeA(fs, FLT_MAX, 0, what).x;
    }
    float dx = at.x + floorf((w - x) * 0.5f);
    for (int i = v0; i < dl->VtxBuffer.Size; i++) dl->VtxBuffer[i].pos.x += dx;
    ImGui::Dummy(ImVec2(w, hint_bar_height(scale)));
}
void menu_hint_bar(float scale, int mode) {
    if (g_ov) { hint_bar_ov(scale, mode); return; }
    ImGuiContext *g = ImGui::GetCurrentContext();
    bool pad = hint_force() >= 0 ? hint_force() < 3 : g->NavInputSource == ImGuiInputSource_Gamepad;
    ImDrawList *dl = ImGui::GetWindowDrawList();
    ImVec2 at = ImGui::GetCursorScreenPos();
    float w = ImGui::GetContentRegionAvail().x;
    dl->AddLine(ImVec2(at.x, at.y + 4 * scale), ImVec2(at.x + w, at.y + 4 * scale), theme_u32(kLineV), fmaxf(1, scale));
    at.y += 14 * scale;
    const char *back = g_sidebar_focused || !g->NavCursorVisible ? (mode == 0 ? "Close" : "Back") : "Back";
    if (mode == 2) {  // (home: the buttons only)
        int fam = hint_force() >= 0 && hint_force() < 3 ? hint_force() : menu_pad_family();
        if (pad) key_cap(dl, at, fam == 2 ? "Cross" : "A", "Select", scale), key_cap(dl, at, fam == 2 ? "Options" : fam == 1 || fam == 3 ? "Menu" : "Plus", "Play", scale);
        else key_cap(dl, at, "Up / Down", "Move", scale), key_cap(dl, at, "Enter", "Select", scale);
    } else if (pad) {
        int fam = hint_force() >= 0 && hint_force() < 3 ? hint_force() : menu_pad_family();
        const char *ok = fam == 2 ? "Cross" : "A", *no = fam == 2 ? "Circle" : "B";
        const char *lr = fam >= 2 ? "L1 / R1" : fam == 1 ? "LB / RB" : "L / R";
        key_cap(dl, at, lr, "Category", scale);
        key_cap(dl, at, ok, "Select", scale);
        key_cap(dl, at, no, back, scale);
    } else {
        key_cap(dl, at, "Q / E", "Category", scale);
        key_cap(dl, at, "Enter", "Select", scale);
        key_cap(dl, at, "Left / Right", "Change", scale);
        key_cap(dl, at, "Esc", back, scale);
    }
    ImGui::Dummy(ImVec2(w, hint_bar_height(scale)));
}

void menu_tabs_draw(float scale, ImFont *font, ImFont *font_big, bool, void (*prelaunch)(float)) {
    ImFont *f0 = g_font, *f1 = g_font_big;
    g_font = font, g_font_big = font_big;
    ImGuiStyle saved = ImGui::GetStyle();  // the menu's look (another UI may have its own style)
    style_init();
    ImGui::GetStyle().ScaleAllSizes(scale);
    tabs_body(scale, prelaunch);
    restore_dialog_ingame();  // (the configuration page before the game shows the Quit tab too - #133)
    ImGui::GetStyle() = saved;
    g_font = f0, g_font_big = f1;
}

// ---- HDR calibration (1.1.0, owner 2026-12-11: the mockup overlay-menu/hdr-calibration-mockup.html): three steps in
// the menu window, then a summary - 1 Peak brightness: a white square at the display's brightest (10000 nits: the
// display clips it to its own), a star in it at the value chosen, raised until the star disappears; 2 Game brightness:
// the live game through the menu (its HDR picture, as in play) with a card at the game's white beside it; 3 UI
// brightness: the menu itself, with a few of its rows over the game. ui_hdr.frag draws the square and the card in nits
// (exec.c vk_hdr_cal), the rest of the menu at UI brightness. It opens by itself the first time HDR is turned on
// (settings hdr_calibrated), and from Display > HDR. B / Esc: back a step; on the first, skipped (the values as before).
#ifndef __APPLE__
extern "C" void vk_hdr_cal(const float r[11]);  // (nvn/vulkan/exec.c)
#else
static void vk_hdr_cal(const float *) {}
#endif
extern "C" float renderer_picture_aspect(void);
static void hdr_cal_end(bool keep) {
    if (!keep) g_settings.hdr_peak = g_cal_saved[0], g_settings.hdr_game_white = g_cal_saved[1], g_settings.hdr_ui_white = g_cal_saved[2];
    g_settings.hdr_calibrated = true;
    settings_save();
    g_cal = -1;
    vk_hdr_cal(NULL);
    LOG("[hdr] calibration %s: peak %d, game %d, UI %d nits\n", keep ? "done" : "skipped", g_settings.hdr_peak,
        g_settings.hdr_game_white, g_settings.hdr_ui_white);
}
static void hdr_cal_start(void) {
    g_cal_saved[0] = g_settings.hdr_peak, g_cal_saved[1] = g_settings.hdr_game_white, g_cal_saved[2] = g_settings.hdr_ui_white;
    g_settings.hdr_peak = 400;  // (the star shows at first: raised until it disappears)
    g_cal = 0, g_cal_btn = 0;
    LOG("[hdr] calibration\n");
}
// text centred on cx, wrapped at `wrap`; returns its height
static float cal_text(ImDrawList *dl, ImFont *f, float size, float cx, float y, float wrap, ImU32 col, const char *s) {
    const char *t = s, *end = s + strlen(s);
    float y0 = y, lh = size * 1.45f;
    while (t < end) {
        const char *e = f->CalcWordWrapPositionA(size / f->FontSize, t, end, wrap);
        if (e <= t) e = t + 1;
        const char *le = e;
        while (le > t && (le[-1] == ' ' || le[-1] == '\n')) le--;
        float w = f->CalcTextSizeA(size, FLT_MAX, 0, t, le).x;
        dl->AddText(f, size, ImVec2(floorf(cx - w * 0.5f), y), col, t, le);
        y += lh;
        t = e;
        while (t < end && (*t == ' ' || *t == '\n')) t++;
    }
    return y - y0;
}
static void hdr_cal_draw(float scale) {
    ImDrawList *dl = ImGui::GetWindowDrawList();
    ImFont *f = ImGui::GetFont();
    ImGuiIO &io = ImGui::GetIO();
    float u = ov_unit(), ln = ov_line(u);
    ImVec2 p0 = ImGui::GetCursorScreenPos(), av = ImGui::GetContentRegionAvail();
    float hint_h = hint_bar_height(scale), W = av.x, cx = p0.x + W * 0.5f, bottom = p0.y + av.y - hint_h;
    struct Val { int *v; int lo, hi, step; } vals[3] = {{&g_settings.hdr_peak, 400, 2000, 50},  // (2000: the star may never disappear where the system compresses)
                                                        {&g_settings.hdr_game_white, 80, 500, 5},
                                                        {&g_settings.hdr_ui_white, 80, 500, 5}};
    static const char *const names[4] = {"Peak brightness", "Game brightness", "UI brightness", "Done"};
    float cal[11] = {0};
    // ---- the keys (d-pad / stick / arrows adjust, A / Enter on, B / Esc back)
    auto pressed = [](ImGuiKey k) { return ImGui::IsKeyPressed(k, true); };
    int dir = pressed(ImGuiKey_RightArrow) || pressed(ImGuiKey_GamepadDpadRight) || pressed(ImGuiKey_GamepadLStickRight) ? 1
            : pressed(ImGuiKey_LeftArrow) || pressed(ImGuiKey_GamepadDpadLeft) || pressed(ImGuiKey_GamepadLStickLeft) ? -1 : 0;
    bool ok = ImGui::IsKeyPressed(ImGuiKey_Enter, false) || ImGui::IsKeyPressed(ImGuiKey_KeypadEnter, false) ||
              ImGui::IsKeyPressed(ImGuiKey_GamepadFaceDown, false);
    bool back = ImGui::IsKeyPressed(ImGuiKey_Escape, false) || ImGui::IsKeyPressed(ImGuiKey_GamepadFaceRight, false);
    int step = g_cal;
    if (step < 3 && dir) {
        Val &v = vals[step];
        *v.v = std::max(v.lo, std::min(v.hi, (*v.v / v.step + dir) * v.step));
    }
    if (step == 3 && dir) g_cal_btn = dir > 0 ? 1 : 0;
    // ---- the steps along the top (the tabs' look: equal columns, capitals, the shown one over a gold glow)
    float item_h = 30 * u, colw = W / 4, by = p0.y + item_h, fs = 13 * u;
    for (int k = 0; k < 4; k++) {
        ImVec2 a(p0.x + k * colw, p0.y), z(a.x + colw, by);
        bool cur = k == step, past = k < step;
        bool hov = ImGui::IsMouseHoveringRect(a, z);
        if (hov && ImGui::IsMouseClicked(0)) g_cal = k;
        if (k) dl->AddRectFilled(ImVec2(a.x, a.y + 3 * u), ImVec2(a.x + ln, by - 10 * u), ov_col(255, 255, 255, 0.22f));
        if (cur) {
            float ym = by - item_h * 0.58f;
            ImU32 g_hi = ov_col(OV_ACCENT, 0.28f), g_mid = ov_col(OV_ACCENT, 0.06f), g_lo = ov_col(OV_ACCENT, 0);
            dl->AddRectFilledMultiColor(ImVec2(a.x, ym), z, g_mid, g_mid, g_hi, g_hi);
            dl->AddRectFilledMultiColor(a, ImVec2(z.x, ym), g_lo, g_lo, g_mid, g_mid);
            dl->AddRectFilled(ImVec2(a.x, by - 2 * u), z, ov_col(OV_ACCENT));
        }
        char up[64];
        snprintf(up, sizeof up, "%s", tr(names[k]));
        tr_upper(up);
        float tw = ov_text_w(f, fs, up, 0.06f), r = 7.5f * u, gap = 6 * u;
        float sx = a.x + (colw - tw - 2 * r - gap) * 0.5f, ty = a.y + (item_h - 8 * u - fs) * 0.5f;
        ImU32 col = cur || hov ? ov_col(255, 255, 255) : past ? ov_col(201, 203, 208) : ov_col(139, 142, 148);
        ImVec2 cc(sx + r, ty + fs * 0.55f);
        if (past) {
            dl->AddCircleFilled(cc, r, col, 24);
            ImVec2 tick[3] = {ImVec2(cc.x - r * 0.45f, cc.y), ImVec2(cc.x - r * 0.1f, cc.y + r * 0.38f),
                              ImVec2(cc.x + r * 0.48f, cc.y - r * 0.38f)};
            dl->AddPolyline(tick, 3, ov_col(0, 0, 0), 0, 1.6f * u);
        } else {
            dl->AddCircle(cc, r, cur ? ov_col(OV_ACCENT) : col, 24, 1.3f * u);
            char num[4];
            snprintf(num, sizeof num, "%d", k + 1);
            float nw = f->CalcTextSizeA(10 * u, FLT_MAX, 0, num).x;
            dl->AddText(f, 10 * u, ImVec2(cc.x - nw * 0.5f, cc.y - 5.5f * u), cur ? ov_col(OV_ACCENT) : col, num);
        }
        ov_text(dl, f, fs, ImVec2(sx + 2 * r + gap, ty), col, up, 0.06f);
    }
    dl->AddRectFilled(ImVec2(p0.x, by), ImVec2(p0.x + W, by + ln), ov_col(255, 255, 255, 0.22f));
    step = g_cal;
    // ---- the title and what to do
    float y = by + 26 * u;
    {
        const char *t = tr(step < 3 ? names[step] : "Done");
        float ts = 20 * u, tw = f->CalcTextSizeA(ts, FLT_MAX, 0, t).x;
        ov_text(dl, f, ts, ImVec2(floorf(cx - tw * 0.5f), y), ov_col(255, 255, 255), t, 0, true);
        y += ts + 12 * u;
    }
    static const char *const leads[4] = {
        "Raise the value bit by bit and stop just as the star disappears into the square: the game then knows how bright "
        "your display goes.",
        "Adjust until the white card looks like a sheet of white paper in your room: bright, but not dazzling. The game's "
        "whites are this bright.",
        "The HUD, the game's menus and this menu. Adjust until they read well without glaring next to the game.",
        "You can change these values at any time in Display > HDR, or calibrate again from there."};
    y += cal_text(dl, f, 14 * u, cx, y, fminf(W * 0.62f, 560 * u), ov_col(198, 200, 205), tr(leads[step])) + 18 * u;
    // ---- the slider (steps 1-3), at the bottom
    float sl_y = bottom - 46 * u;
    auto slider = [&](Val &v, const char *label) {
        float bw = 260 * u, lw = 120 * u, vw = 90 * u, gap = 18 * u, total = lw + gap + bw + gap + vw;
        float sx = cx - total * 0.5f, bx0 = sx + lw + gap, bx1 = bx0 + bw;
        const char *l = tr(label);
        float fsl = 14 * u, lwid = f->CalcTextSizeA(fsl, FLT_MAX, 0, l).x;
        dl->AddText(f, fsl, ImVec2(bx0 - gap - lwid, sl_y - fsl * 0.55f), ov_col(229, 229, 229), l);
        static bool drag;
        ImVec2 ha(bx0 - 8 * u, sl_y - 12 * u), hz(bx1 + 8 * u, sl_y + 12 * u);
        if (ImGui::IsMouseClicked(0) && ImGui::IsMouseHoveringRect(ha, hz)) drag = true;
        if (!ImGui::IsMouseDown(0)) drag = false;
        if (drag) {
            float t = std::max(0.0f, std::min(1.0f, (io.MousePos.x - bx0) / bw));
            *v.v = (int)lroundf((v.lo + t * (v.hi - v.lo)) / v.step) * v.step;
        }
        float t = (float)(*v.v - v.lo) / (v.hi - v.lo);
        t = std::max(0.0f, std::min(1.0f, t));
        dl->AddRectFilled(ImVec2(bx0, sl_y - 1.5f * u), ImVec2(bx1, sl_y + 1.5f * u), ov_col(255, 255, 255, 0.18f), 1.5f * u);
        dl->AddRectFilled(ImVec2(bx0, sl_y - 1.5f * u), ImVec2(bx0 + t * bw, sl_y + 1.5f * u), ov_col(OV_ACCENT), 1.5f * u);
        dl->AddCircleFilled(ImVec2(bx0 + t * bw, sl_y), 9 * u, ov_col(OV_ACCENT, 0.4f), 24);
        dl->AddCircleFilled(ImVec2(bx0 + t * bw, sl_y), 6.5f * u, ov_col(255, 255, 255), 24);
        char vt[32];
        snprintf(vt, sizeof vt, "%d nits", *v.v);
        ov_text(dl, f, 16 * u, ImVec2(bx1 + gap, sl_y - 16 * u * 0.55f), ov_col(OV_ACCENT), vt, 0, true);
    };
    if (step == 0) {
        // the pattern: a black field, the square in it at the display's brightest, the star at the value chosen
        float fw = 400 * u, fh = std::min(250 * u, sl_y - 44 * u - y), bs = std::min(140 * u, fh * 0.62f);
        ImVec2 fa(cx - fw * 0.5f, y), fz(cx + fw * 0.5f, y + fh);
        dl->AddRectFilled(fa, fz, ov_col(5, 5, 5));
        ImVec2 ba(floorf(cx - bs * 0.5f), floorf(y + (fh - bs) * 0.5f)), bz(ba.x + bs, ba.y + bs);
        dl->AddRectFilled(ba, bz, ov_col(255, 255, 255));
        ImVec2 sc((ba.x + bz.x) * 0.5f, (ba.y + bz.y) * 0.5f + bs * 0.03f);
        float ro = bs * 0.33f, ri = ro * 0.42f;
        ImVec2 pt[10];
        for (int i = 0; i < 10; i++) {
            float a = 3.14159265f * (-0.5f + i * 0.2f), r = i & 1 ? ri : ro;
            pt[i] = ImVec2(sc.x + cosf(a) * r, sc.y + sinf(a) * r);
        }
        ImDrawListFlags fl = dl->Flags;
        dl->Flags &= ~ImDrawListFlags_AntiAliasedFill;  // (no seams between the star's pieces)
        ImVec2 inner[5] = {pt[1], pt[3], pt[5], pt[7], pt[9]};
        dl->AddConvexPolyFilled(inner, 5, ov_col(0, 0, 0));
        for (int i = 0; i < 5; i++) dl->AddTriangleFilled(pt[i * 2 + 1], pt[i * 2], pt[(i * 2 + 9) % 10], ov_col(0, 0, 0));
        dl->Flags = fl;
        cal[0] = ba.x, cal[1] = ba.y, cal[2] = bz.x, cal[3] = bz.y;
        cal[8] = 10000, cal[9] = (float)g_settings.hdr_peak;
        cal_text(dl, f, 12 * u, cx, sl_y + 20 * u, W * 0.7f, ov_col(125, 128, 135),
                 tr("If the star never disappears, leave the highest value: your display goes brighter."));
    } else if (step <= 2) {
        // the game, live, through the menu (its HDR picture as in play)
        extern bool menu_live_picture(float x0, float y0, float x1, float y1);
        float asp = renderer_picture_aspect();
        if (asp < 0.5f || asp > 6) asp = 16.0f / 9;
        float ph = sl_y - 34 * u - y, pw = ph * asp;
        if (pw > W * 0.62f) pw = W * 0.62f, ph = pw / asp;
        float px0 = floorf(cx - pw * 0.5f), py0 = floorf(y), px1 = px0 + floorf(pw), py1 = py0 + floorf(ph);
        if (menu_live_picture(px0, py0, px1, py1))
            dl->AddRect(ImVec2(px0 - ln, py0 - ln), ImVec2(px1 + ln, py1 + ln), ov_col(255, 255, 255, 0.14f), 0, 0, ln);
        if (step == 1) {  // the card: the game's white
            float cw = pw * 0.12f, ch = cw * 1.3f;
            ImVec2 ca(px1 - cw - pw * 0.03f, py0 + ph * 0.12f), cz(ca.x + cw, ca.y + ch);
            dl->AddRectFilled(ImVec2(ca.x + 2 * u, ca.y + 3 * u), ImVec2(cz.x + 2 * u, cz.y + 3 * u), ov_col(0, 0, 0, 0.45f), 2 * u);
            dl->AddRectFilled(ca, cz, ov_col(255, 255, 255), 2 * u);
            cal[4] = ca.x, cal[5] = ca.y, cal[6] = cz.x, cal[7] = cz.y;
            cal[10] = (float)g_settings.hdr_game_white;
        } else {  // a few of the menu's rows over the game
            float rw = std::min(230 * u, pw * 0.45f), rh = 24 * u, pad = 10 * u;
            ImVec2 ma(px0 + pw * 0.03f, py1 - ph * 0.04f - (16 * u + 3 * rh + 2 * pad)), mz(ma.x + rw, py1 - ph * 0.04f);
            dl->AddRectFilled(ma, mz, ov_col(10, 10, 12, 0.86f), 3 * u);
            char t[48];
            snprintf(t, sizeof t, "%s", tr("Display"));
            tr_upper(t);
            ov_text(dl, f, 10 * u, ImVec2(ma.x + pad, ma.y + pad), ov_col(201, 203, 208), t, 0.14f);
            float ry = ma.y + pad + 16 * u;
            dl->AddRectFilled(ImVec2(ma.x + pad, ry - 3 * u), ImVec2(mz.x - pad, ry - 3 * u + ln), ov_col(255, 255, 255, 0.15f));
            char v1[32], v2[32];
            snprintf(v1, sizeof v1, "%d nits", g_settings.hdr_peak);
            snprintf(v2, sizeof v2, "%d nits", g_settings.hdr_game_white);
            const char *rows[3][2] = {{"HDR", tr("On")}, {tr("Peak brightness"), v1}, {tr("Game brightness"), v2}};
            for (int i = 0; i < 3; i++, ry += rh) {
                if (!i) dl->AddRectFilledMultiColor(ImVec2(ma.x + pad, ry), ImVec2(mz.x - pad, ry + rh), ov_col(OV_ACCENT, 0.22f),
                                                    ov_col(OV_ACCENT, 0), ov_col(OV_ACCENT, 0), ov_col(OV_ACCENT, 0.22f));
                if (!i) dl->AddRectFilled(ImVec2(ma.x + pad, ry), ImVec2(ma.x + pad + 2 * u, ry + rh), ov_col(OV_ACCENT));
                float rf = 12 * u, vw2 = f->CalcTextSizeA(rf, FLT_MAX, 0, rows[i][1]).x;
                dl->AddText(f, rf, ImVec2(ma.x + pad + 7 * u, ry + (rh - rf) * 0.5f), ov_col(255, 255, 255), rows[i][0]);
                dl->AddText(f, rf, ImVec2(mz.x - pad - 5 * u - vw2, ry + (rh - rf) * 0.5f), ov_col(201, 203, 208), rows[i][1]);
            }
        }
    }
    if (step < 3) slider(vals[step], names[step]);
    else {  // the summary: the three values, Done / Start over
        float rw = 380 * u, rh = 36 * u;
        y += 10 * u;
        for (int i = 0; i < 3; i++, y += rh) {
            const char *l = tr(names[i]);
            char v[32];
            snprintf(v, sizeof v, "%d nits", *vals[i].v);
            float rf = 16 * u, vw = f->CalcTextSizeA(rf, FLT_MAX, 0, v).x;
            dl->AddText(f, rf, ImVec2(cx - rw * 0.5f + 12 * u, y + (rh - rf) * 0.5f), ov_col(229, 229, 229), l);
            ov_text(dl, f, rf, ImVec2(cx + rw * 0.5f - 12 * u - vw, y + (rh - rf) * 0.5f), ov_col(OV_ACCENT), v, 0, true);
            dl->AddRectFilled(ImVec2(cx - rw * 0.5f, y + rh - ln), ImVec2(cx + rw * 0.5f, y + rh), ov_col(255, 255, 255, 0.1f));
        }
        y += 34 * u;
        static const char *const bn[2] = {"Done", "Start over"};
        float bw = 170 * u, bh = 36 * u, gap = 14 * u, bx = cx - bw - gap * 0.5f;
        for (int i = 0; i < 2; i++) {
            ImVec2 a(bx + i * (bw + gap), y), z(a.x + bw, y + bh);
            if (ImGui::IsMouseHoveringRect(a, z) && ImGui::IsMouseClicked(0)) g_cal_btn = i, ok = true;
            bool sel = g_cal_btn == i;
            if (sel) dl->AddRectFilledMultiColor(a, z, ov_col(OV_ACCENT, 0.04f), ov_col(OV_ACCENT, 0.04f), ov_col(OV_ACCENT, 0.26f),
                                                 ov_col(OV_ACCENT, 0.26f));
            dl->AddRect(a, z, sel ? ov_col(OV_ACCENT) : ov_col(255, 255, 255, 0.22f), 2 * u, 0, sel ? 1.5f * u : ln);
            char up[48];
            snprintf(up, sizeof up, "%s", tr(bn[i]));
            tr_upper(up);
            float tf = 13 * u, tw = ov_text_w(f, tf, up, 0.1f);
            ov_text(dl, f, tf, ImVec2(a.x + (bw - tw) * 0.5f, a.y + (bh - tf) * 0.5f), sel ? ov_col(255, 255, 255) : ov_col(201, 203, 208),
                    up, 0.1f);
        }
    }
    // ---- the hints, the menu's own bar
    ImGui::SetCursorScreenPos(ImVec2(p0.x, bottom));
    hint_bar_ov(scale, step == 3 ? 8 : step == 0 ? 7 : 6);
    vk_hdr_cal(step == 0 || step == 1 ? cal : NULL);
    if (ok) {
        if (step < 3) g_cal = step + 1;
        else if (g_cal_btn == 0) hdr_cal_end(true);
        else g_cal = 0, g_cal_btn = 0, g_settings.hdr_peak = 400;
    } else if (back) {
        if (step == 0) hdr_cal_end(false);
        else g_cal = step - 1;
    }
}

// ---- the performance overlay: rows of a coloured label and up to three values, the frame time graph, then the
// hardware's names, the upscaler and resolution, and Mario's position. Each part has its switch (Performance tab).
#ifdef _WIN32  // (the temporal upscalers are Windows only)
extern "C" bool vk_temporal_enabled(void);
extern "C" bool vk_fsr4_available(void);
#endif
extern "C" float vk_display_frame_ms(void);
#define PERF_COLS 18.6f  // the overlay's width in font heights

static void perf_row(const char *label, ImVec4 color, const char *a, const char *b, const char *c) {
    float em = ImGui::GetFontSize(), x0 = ImGui::GetCursorPosX();
    ImGui::TextColored(color, "%s", label);
    if (a) { ImGui::SameLine(x0 + em * 3.3f); ImGui::TextUnformatted(a); }
    if (b) { ImGui::SameLine(x0 + em * 7.5f); ImGui::TextUnformatted(b); }
    if (c) { ImGui::SameLine(x0 + em * 12.1f); ImGui::TextUnformatted(c); }
}

// "43%" / "40 C": the value with its unit, or "-" where this PC doesn't tell
static const char *perf_num(char *buf, size_t n, int v, const char *unit) {
    if (v < 0) return "-";
    snprintf(buf, n, "%d%s", v, unit);
    return buf;
}

static void draw_performance(void) {
    // (white on black - owner 2026-12-09 -, not the theme's brown ink: the text's colour is set where this is drawn)
    const ImVec4 white(1, 1, 1, 1);
    char a[48], b[48], c[48];
    float em = ImGui::GetFontSize();
    // frame times of the last 180 presents
    static float times[180];
    static int at, filled;
    float dt = ImGui::GetIO().DeltaTime * 1000.0f;
    float shown = vk_display_frame_ms();  // (the display's own spacing where the driver reports it: pacing.c)
    if (shown > 0) dt = shown;
    times[at] = dt, at = (at + 1) % 180;
    if (filled < 180) filled++;
    float worst = 0, sum = 0, recent = 0;
    int n_recent = 0;
    for (int i = 0; i < filled; i++) {
        float t = times[(at - 1 - i + 360) % 180];
        if (t > worst) worst = t;
        sum += t;
        if (recent < 500.0f) recent += t, n_recent++;  // (the average over the last half second)
    }
    float ms = n_recent ? recent / n_recent : 0;
#ifndef __APPLE__
    VulkanOverlayStats s = vk_overlay_stats();
    if (g_settings.overlay_gpu) {
        char t[16], w[16];
        perf_row("GPU", white, perf_num(a, sizeof a, s.gpu_usage, "%"), perf_num(t, sizeof t, s.gpu_temp_c, " C"),
                 perf_num(w, sizeof w, s.gpu_power_w, " W"));
        if (s.vram_budget_mib) {
            snprintf(a, sizeof a, "%.2f GB", s.vram_mib / 1024.0);
            snprintf(b, sizeof b, "/ %.1f GB", s.vram_budget_mib / 1024.0);
            perf_row("VRAM", white, a, b, s.gpu_clock_mhz > 0 ? perf_num(c, sizeof c, s.gpu_clock_mhz, " MHz") : NULL);
        }
    }
    if (g_settings.overlay_cpu) {
        char t[16];
        if (s.game_cpu_usage >= 0) snprintf(c, sizeof c, "game %d%%", s.game_cpu_usage);
        perf_row("CPU", white, perf_num(a, sizeof a, s.cpu_usage, "%"), perf_num(t, sizeof t, s.cpu_temp_c, " C"),
                 s.game_cpu_usage >= 0 ? c : NULL);
    }
    if (g_settings.overlay_ram && s.ram_total_mib) {
        snprintf(a, sizeof a, "%.1f GB", s.ram_used_mib / 1024.0);
        snprintf(b, sizeof b, "/ %.1f GB", s.ram_total_mib / 1024.0);
        snprintf(c, sizeof c, "game %.1f GB", s.game_ram_mib / 1024.0);
        perf_row("RAM", white, a, b, s.game_ram_mib ? c : NULL);
    }
#endif
    if (ms > 0) {
        snprintf(a, sizeof a, "%.0f", 1000.0f / ms);
        snprintf(b, sizeof b, "%.1f ms", ms);
        snprintf(c, sizeof c, "max %.1f ms", worst);
        perf_row("FPS", white, a, b, c);
    } else perf_row("FPS", white, "-", NULL, NULL);
    if (g_settings.overlay_graph) {
        // the frame times as a line: flat when every frame takes as long, a spike at a hitch
        ImGui::Dummy(ImVec2(0, em * 0.25f));
        ImVec2 p = ImGui::GetCursorScreenPos(), size(em * PERF_COLS, em * 2.2f);
        ImDrawList *dl = ImGui::GetWindowDrawList();
        dl->AddRectFilled(p, ImVec2(p.x + size.x, p.y + size.y), ov_col(255, 255, 255, 0.07f), em * 0.3f);
        dl->AddRect(p, ImVec2(p.x + size.x, p.y + size.y), ov_col(255, 255, 255, 0.22f), em * 0.3f);
        float top = filled ? sum / filled * 2.0f : 33.4f;
        if (top < worst * 1.1f) top = worst * 1.1f;
        if (top < 1) top = 1;
        ImVec2 pts[180];
        float pad = em * 0.6f;
        for (int i = 0; i < filled; i++) {
            float t = times[(at - filled + i + 360) % 180];
            pts[i] = ImVec2(p.x + pad + (size.x - 2 * pad) * (filled > 1 ? (float)i / (filled - 1) : 0),
                            p.y + size.y - pad * 0.5f - (size.y - pad) * (t / top));
        }
        if (filled > 1) dl->AddPolyline(pts, filled, ov_col(OV_ACCENT), 0, em * 0.07f < 1 ? 1 : em * 0.07f);
        ImGui::Dummy(size);
        ImGui::Dummy(ImVec2(0, em * 0.15f));
    } else ImGui::Dummy(ImVec2(em * PERF_COLS, 0));  // (the overlay keeps its width)
#ifndef __APPLE__
    ImGui::PushTextWrapPos(ImGui::GetCursorPosX() + em * PERF_COLS);
    if (g_settings.overlay_hardware) {
        if (s.gpu_name && *s.gpu_name) ImGui::TextColored(white, "%s", s.gpu_name);
        if (s.cpu_name && *s.cpu_name) ImGui::TextColored(white, "%s", s.cpu_name);
    }
    if (g_settings.overlay_render) {
        const char *up = g_settings.res_mode == RES_MATCH ? "Off" : g_settings.upscaler == UPSCALE_FSR1 ? "FSR 1" :
                         g_settings.upscaler == UPSCALE_MITCHELL ? "Mitchell" : "Bilinear";
        const char *aa = g_settings.antialias == AA_SMAA ? "SMAA" : g_settings.antialias == AA_FXAA ? "FXAA" : "Off";
#ifndef __APPLE__  // (temporal upscaling: Windows, and FSR 2 on Linux)
        char name[48];
        if (vk_temporal_enabled()) {
            static const char *const modes[DLSS_MODE_COUNT] = {"", "Native AA", "Quality", "Balanced", "Performance"};
            int backend = g_settings.temporal_backend, mode = *settings_temporal_mode();
            const char *tech = "DLSS";
            if (backend == TEMPORAL_XESS) tech = "XeSS";
#ifdef _WIN32
            else if (backend == TEMPORAL_FSR4) tech = vk_fsr4_available() ? "FSR 4" : "FSR 3.1";
#endif
            else if (backend == TEMPORAL_FSR3) tech = "FSR 3.1";
            else if (backend == TEMPORAL_FSR2) tech = "FSR 2";
            if (mode < 0 || mode >= DLSS_MODE_COUNT) mode = 0;
            snprintf(name, sizeof name, "%s %s", tech, backend == TEMPORAL_DLSS && mode == DLSS_DLAA ? "DLAA" : modes[mode]);
            up = name, aa = "Temporal";
        }
#endif
        ImGui::TextColored(white, tr_fmt("Upscaler: %s | Anti-aliasing: %s"), up, aa);
        if (s.render_w && s.out_w) ImGui::TextColored(white, "%u x %u -> %u x %u", s.render_w, s.render_h, s.out_w, s.out_h);
    }
    ImGui::PopTextWrapPos();
#endif
}
#ifdef __APPLE__
void menu_render(id<MTLDevice> dev, id<MTLCommandBuffer> cb, id<MTLTexture> target) {
    const double tw = target.width, th = target.height;
#else
void menu_render(void *cmd, uint32_t target_w, uint32_t target_h) {
    const double tw = target_w, th = target_h;
#endif
    // the zoom: closing done - the picture fills its place again - the menu closes now; opening done - still
    float zoom = -1;  // (0 the picture in its place in the window .. 1 in the menu; -1 no zoom this frame)
    // (closing done: this frame is still drawn as the zoom's end - the picture over its whole place - and the menu closes
    // after it. Closed here, before drawing, the frame the game had already drawn for the open menu - its picture only
    // in the book's place - showed alone for a frame; owner 2026-12-04)
    bool close_after = false;
    if (int zd = g_zoom_dir.load()) {
        double p = zoom_progress();
        static const char *hold = getenv("RECOMP_MENU_ZOOM_AT");  // (test: hold the opening at this point, 0..1)
        if (hold && zd == 1) p = atof(hold);
        if (p >= 1 && zd == -1) close_after = true, zoom = 0;
        else if (p >= 1) g_zoom_dir = 0;
        else {
            float e = (float)(p * p * (3 - 2 * p));
            zoom = zd == 1 ? e : 1 - e;
        }
    }
    vk_hdr_cal(NULL);  // (the HDR calibration's regions: only while it is drawn - hdr_cal_draw)
    bool open = g_open.load(), setup = g_setup.load();
    {   // RECOMP_UI_TEST=notice / keyboard (tests): that window over the game, 300 frames in
        static const char *ui_test = getenv("RECOMP_UI_TEST");
        static int frames;
        if (ui_test && ++frames == 300) {
            if (!strcmp(ui_test, "notice")) {
                snprintf(g_note_title, sizeof g_note_title, "Not available on PC");
                snprintf(g_note_text, sizeof g_note_text, "This page uses the Switch's web browser, which isn't here.");
                g_note = 1;
            } else snprintf(g_kbd_text, sizeof g_kbd_text, "Yoshi"), g_kbd_max = 10, g_kbd = 1;
        }
    }
    bool kbd = g_kbd.load() == 1, note = g_note.load() == 1, pick = g_pick.load() == 1;
    if (!open && g_cal >= 0) hdr_cal_end(false);  // (the menu closed over it: skipped)
    if (!open && !kbd && !note && !pick && !setup && !menu_stats_visible()) {
        if (g_inited) { pthread_mutex_lock(&q_lock); q_events.clear(); pthread_mutex_unlock(&q_lock); }
        return;
    }
#ifdef __APPLE__
    if (!g_inited) init(dev);
#else
    if (!g_inited) init();
#endif
    ImGui::SetCurrentContext(g_ctx);
    ImGuiIO &io = ImGui::GetIO();
    io.DisplaySize = ImVec2((float)tw, (float)th);
    io.DisplayFramebufferScale = ImVec2(1, 1);
    io.MouseDrawCursor = open && !setup && g_draw_mouse_cursor.load();
    static double last;
    double now = SDL_GetTicksNS() / 1e9;
    io.DeltaTime = last > 0 && now > last ? (float)(now - last) : 1.0f / 60;
    last = now;
    drain_events(io);
    // ImGui 1.91.9: a tap of the pad's menu button (Triangle / Y) leaves NavWindowingToggleLayer set with no toggle
    // key; a keyboard navigation key afterwards made NewFrame test that key (ImGuiKey_None) and assert (crash
    // 2026-12-08, the Layout tab with a DualSense). Without a key there is no Alt toggle to finish: clear it.
    if (g_ctx->NavWindowingToggleLayer && g_ctx->NavWindowingToggleKey == ImGuiKey_None && !g_ctx->NavWindowingTarget)
        g_ctx->NavWindowingToggleLayer = false;
    // fonts are built at 34/56 px for a ~1080 px tall output; scale to the window. The menu and overlays at 68% of
    // that (a menu over about 40% of the game's picture); the start pages (the installer, the configuration page: the
    // menu's tabs) a little larger than in play.
    float scale = (float)(th / 1080.0) * (setup ? 0.8f : 0.68f);
    if (scale < 0.45f) scale = 0.45f;
    io.FontGlobalScale = scale;

#ifdef __APPLE__
    MTLRenderPassDescriptor *rp = [MTLRenderPassDescriptor renderPassDescriptor];
    rp.colorAttachments[0].texture = target;
    rp.colorAttachments[0].loadAction = MTLLoadActionLoad;
    rp.colorAttachments[0].storeAction = MTLStoreActionStore;
#endif
    // spacing/rounding follow the output size too (style tuned for 1080 p)
    static ImGuiStyle base;
    static float style_scale = -1;
    if (style_scale < 0) base = ImGui::GetStyle();
    if (fabsf(style_scale - scale) > 0.01f) {
        ImGui::GetStyle() = base;
        ImGui::GetStyle().ScaleAllSizes(scale);
        // (ScaleAllSizes rounds the pointer's scale down to a whole number: 0 below a 1.5x scale, so on a 1080p or
        // 1440p screen the menu's pointer was drawn at size 0 - #5, #11. Its size follows the screen, never below 1.)
        ImGui::GetStyle().MouseCursorScale = fmaxf(1.0f, scale / 0.68f);
        style_scale = scale;
    }
    // the in-game menu's look (the owner's mockup) while it is open and on the start pages (setup.mm); the rest keep the book's palette
    g_ov = (open || setup || pick || kbd || note) && overlay_mode();  // (the windows over the game too)
    if (g_ov) theme_overlay();
    else theme_book();
    style_colors();
#ifndef __APPLE__
    {   // the menu's language changed (Language > Menu language, or System language while it follows the game's):
        // its texts and fonts again, at once (owner 2026-12-06: it applied at the next start). Between frames; the
        // render thread holds the queue here (device.c overlay_draw), which the font upload uses.
        static int lang_m = -999, lang_g = -999;
        int lm = g_settings.menu_language, lg = g_settings.language;
        if (lang_m == -999) lang_m = lm, lang_g = lg;
        else if (lm != lang_m || lg != lang_g) {
            lang_m = lm, lang_g = lg;
            i18n_reload();
            load_fonts();
            ImGui_ImplVulkan_CreateFontsTexture();
            LOG("[i18n] menu language now %s\n", i18n_lang());
        }
    }
#endif
#ifdef __APPLE__
    ImGui_ImplMetal_NewFrame(rp);
#else
    if (!g_soft) ImGui_ImplVulkan_NewFrame();
#endif
    ImGui::NewFrame();

    if (setup) {
        setup_draw(scale, g_menu_font, g_menu_font_big);
        open = false;
    } else if (stats_wanted() && (!open || !g_settings.performance_overlay)) {
        bool advanced = g_settings.performance_overlay;
        float margin = 16 * scale;
        // the overlay's corner, size and background are the player's choice; the plain FPS counter stays top right
        int corner = advanced ? g_settings.overlay_corner : OVERLAY_TOP_RIGHT;
        bool right = corner == OVERLAY_TOP_RIGHT || corner == OVERLAY_BOTTOM_RIGHT;
        bool bottom = corner == OVERLAY_BOTTOM_RIGHT || corner == OVERLAY_BOTTOM_LEFT;
        static const float sizes[3] = {0.64f, 0.80f, 1.0f};
        ImGui::SetNextWindowPos(ImVec2(right ? io.DisplaySize.x - margin : margin, bottom ? io.DisplaySize.y - margin : margin),
                                ImGuiCond_Always, ImVec2(right ? 1 : 0, bottom ? 1 : 0));
        ImGui::SetNextWindowBgAlpha(advanced ? g_settings.overlay_opacity * 0.01f : 0.8f);
        ImGui::PushStyleColor(ImGuiCol_WindowBg, ImVec4(0, 0, 0, 1));  // (both: white on black, see-through by the opacity)
        ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(1, 1, 1, 1));
        ImGui::PushStyleColor(ImGuiCol_Border, ImVec4(1, 1, 1, 0.22f));
        if (advanced) {
            ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(8 * scale, 3 * scale));
            ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(16 * scale, 12 * scale));
            ImGui::PushStyleVar(ImGuiStyleVar_WindowRounding, 12 * scale);
            ImGui::PushStyleVar(ImGuiStyleVar_WindowBorderSize, 1 * scale);
        }
        ImGui::Begin("##fps", NULL, ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_AlwaysAutoResize |
                                        ImGuiWindowFlags_NoInputs | ImGuiWindowFlags_NoNav | ImGuiWindowFlags_NoFocusOnAppearing);
        ImGui::PushFont(g_menu_font);  // (the menu's font: Roboto Medium)
        ImGui::SetWindowFontScale(advanced ? sizes[g_settings.overlay_size >= 0 && g_settings.overlay_size <= 2 ? g_settings.overlay_size : 1] : 1.0f);
        if (advanced) draw_performance();
        else ImGui::Text("%.0f fps", io.Framerate);
        ImGui::PopFont();
        ImGui::End();
        ImGui::PopStyleColor(3);
        if (advanced) ImGui::PopStyleVar(4);
    }

    if (!setup) {  // a new release found at start: a note in the corner for a few seconds (the menu's Game page has it)
        static double shown_at = -1;
        UpdStatus us;
        updater_status(&us);
        if (us.state == UPD_AVAILABLE && shown_at < 0) shown_at = now;
        if (shown_at >= 0 && now - shown_at < 12 && !open) {
            update_note_draw(io, us.latest);
        }
    }

    if (open) {
        // dim the game behind the menu - all but the live picture's window onto it (last frame's place)
        // The window's size changing (Display mode, a resize): last frame's place for the picture was laid out for the
        // old size - the game, drawn there this frame (device.c), showed through in the middle of the menu. For a few
        // frames after a change the menu is painted whole over it; the picture comes back at its new place.
        static ImVec2 last_size;
        static int settle;
        if (io.DisplaySize.x != last_size.x || io.DisplaySize.y != last_size.y) {
            if (last_size.x > 0) settle = 3;
            last_size = io.DisplaySize;
        }
        bool resized = settle > 0;
        if (settle > 0) settle--;
        bool hole = g_hole_prev_set = g_hole_set && !resized;
        memcpy(g_hole_prev, g_hole, sizeof g_hole);
        g_hole_set = false;
        const float *H = g_hole_prev;
        auto around = [&](ImDrawList *dl, ImVec2 a, ImVec2 z, ImU32 col, float rr) {  // (a rectangle less the hole)
            if (!hole) { dl->AddRectFilled(a, z, col, rr); return; }
            dl->AddRectFilled(a, ImVec2(z.x, H[1]), col, rr, ImDrawFlags_RoundCornersTop);
            dl->AddRectFilled(ImVec2(a.x, H[3]), z, col, rr, ImDrawFlags_RoundCornersBottom);
            dl->AddRectFilled(ImVec2(a.x, H[1]), ImVec2(H[0], H[3]), col);
            dl->AddRectFilled(ImVec2(H[2], H[1]), ImVec2(z.x, H[3]), col);
        };
        around(ImGui::GetBackgroundDrawList(), ImVec2(0, 0), io.DisplaySize, IM_COL32(0, 0, 0, 130), 0);
        // a window in the middle with the game around it: about 68% x 80% of the picture; on small screens (a handheld
        // PC's 1280 x 800) nearly all of it, so the sidebar leaves the rows room (0.4.1)
        // (owner 2026-11-20: the whole screen, the game seen only in the live picture)
        float w = io.DisplaySize.x, h = io.DisplaySize.y;
        ImGui::SetNextWindowPos(ImVec2(0, 0), ImGuiCond_Always);
        ImGui::SetNextWindowSize(ImVec2(w, h), ImGuiCond_Always);
        ImGui::PushStyleColor(ImGuiCol_WindowBg, ImVec4(0, 0, 0, 0));  // (painted below, around the live picture)
        ImGui::PushStyleVar(ImGuiStyleVar_WindowRounding, 0);
        ImGui::PushStyleVar(ImGuiStyleVar_WindowBorderSize, 0);
        // (the content out to the screen's edges: a thin margin only - owner 2026-11-21; the mockup: 26 px above, 46 at
        // the sides, 22 below)
        float ou = 36 * scale / 13;  // (ov_unit before the menu's font is pushed: its 13 px)
        ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, g_ov ? ImVec2(46 * ou, 26 * ou) : ImVec2(14 * scale, 10 * scale));
        ImGui::Begin("##menu", NULL, ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoSavedSettings);
        ImGui::PopStyleVar(3);
        ImGui::PopStyleColor();
        {
            ImVec2 wp = ImGui::GetWindowPos(), ws = ImGui::GetWindowSize();
            // (square: the window fills the screen - rounded, the game showed in its corners; owner 2026-11-23)
            around(ImGui::GetWindowDrawList(), wp, ImVec2(wp.x + ws.x, wp.y + ws.y), theme_u32(kPanelV), 0);
        }
        ImFont *keep_big = g_font_big;  // (the window in the menu's font; header() uses g_font_big)
        g_font_big = g_menu_font_big;
        ImGui::PushFont(g_menu_font);
        if (g_ov) {  // (owner 2026-12-06: no OPTIONS title - the tabs at the top)
        } else {
        // header: the crescent and the name, a close X in the corner (B / Esc too), a hairline under them
            ImGui::PushFont(g_font_big);
            {
                float lh = ImGui::GetFontSize(), sz = lh * 1.35f;
                ImVec2 lp = ImGui::GetCursorScreenPos();
                // (the icon's pipe, centred on the line)
                theme_logo(ImGui::GetWindowDrawList(), ImVec2(lp.x, lp.y + lh * 0.5f - sz * 0.5f), sz, IM_COL32(59, 196, 90, 255), 0);  // (the icon's pipe green)
                ImGui::Dummy(ImVec2(sz, lh));
                ImGui::SameLine(0, lh * 0.4f);
                ImGui::TextUnformatted(RT_APP_NAME);
            }
            ImGui::PopFont();
            {

                ImGui::SameLine(0, 14 * scale);
                ImGui::SetCursorPosY(ImGui::GetCursorPosY() + (ImGui::GetFontSize() * 0.45f));
                ImGui::TextDisabled("%s", APP_VERSION);
            }
            {
                float bx = 44 * scale;
                ImGui::SameLine(ImGui::GetWindowWidth() - ImGui::GetStyle().WindowPadding.x - bx);
                ImVec2 p = ImGui::GetCursorScreenPos();
                ImGui::PushStyleColor(ImGuiCol_NavCursor, ImVec4(0, 0, 0, 0));
                bool close = ImGui::InvisibleButton("##close", ImVec2(bx, bx));
                ImGui::PopStyleColor();
                bool hot = ImGui::IsItemHovered() || ImGui::IsItemFocused();
                ImU32 col = theme_u32(kTextV, hot ? 1.0f : 0.85f);
                float m = bx * 0.3f, t = (hot ? 3.0f : 2.4f) * scale * 1.5f;
                ImDrawList *dl = ImGui::GetWindowDrawList();
                if (hot) dl->AddRect(p, ImVec2(p.x + bx, p.y + bx), kText, 4 * scale, 0, 2 * scale);  // (white outline)
                dl->AddLine(ImVec2(p.x + m, p.y + m), ImVec2(p.x + bx - m, p.y + bx - m), col, t);
                dl->AddLine(ImVec2(p.x + bx - m, p.y + m), ImVec2(p.x + m, p.y + bx - m), col, t);
                if (close) set_open(false);
            }
            ImGui::Separator();
        }

        if (g_cal_pending) {  // (HDR just turned on: the calibration once the window is HDR10 - a few frames)
            if (vk_hdr_state() == 2) g_cal_pending = false, hdr_cal_start();
            else if (--g_cal_wait <= 0) g_cal_pending = false;
        }
        // RECOMP_HDR_CAL_TEST=<step 1-4> (tests, headless: no HDR10 there): the calibration at that step in SDR, its
        // layout only
        static const char *cal_test = getenv("RECOMP_HDR_CAL_TEST");
        static bool cal_tested;
        if (cal_test && !cal_tested) cal_tested = true, hdr_cal_start(), g_cal = std::max(0, std::min(3, atoi(cal_test) - 1));
        if (g_cal >= 0 && !cal_test && (!g_ov || vk_hdr_state() != 2 || !game_menu_hdr())) hdr_cal_end(false);  // (HDR off under it: nothing to calibrate)
        if (g_cal >= 0) {
            hdr_cal_draw(scale);
        } else {
        bool any_popup = ImGui::IsPopupOpen("", ImGuiPopupFlags_AnyPopupId), typing = ui_text_busy();
        float hint_h = hint_bar_height(scale);
        ImGui::BeginChild("##body", ImVec2(0, -hint_h), ImGuiChildFlags_None, ImGuiWindowFlags_NavFlattened);
        tabs_body(scale, NULL);
        ImGui::EndChild();
        if (g_ov) ImGui::SetCursorPosY(ImGui::GetCursorPosY() - ImGui::GetStyle().ItemSpacing.y);  // (the footer right under it)
        hint_bar(scale, true);
            restore_dialog_ingame();
        // B / Esc (not the one that ends typing: typing is from the frame before, so it's still true the frame a field
        // lets go): in a page, back to the sidebar; on the sidebar (or with the mouse), the menu closes
        if (!any_popup && !opt_dropdown_recent() && !typing && !ui_text_busy() && ImGui::IsWindowFocused(ImGuiFocusedFlags_RootAndChildWindows) &&
            (ImGui::IsKeyPressed(ImGuiKey_GamepadFaceRight, false) || ImGui::IsKeyPressed(ImGuiKey_Escape, false))) {
            if (!g_sidebar_was && ImGui::GetCurrentContext()->NavCursorVisible) g_focus_tab = -100, g_focus_frames = 0;
            else set_open(false);
        }
        }
        ImGui::PopFont();
        g_font_big = keep_big;
        ImGui::End();
        osk_draw(menu_pad_family());  // (a text field activated with the controller)
    }

    if (kbd) keyboard_draw(io);
    if (note && !open) notice_draw();  // (the menu opened over it: the notice waits behind it)
    if (pick && !open) pick_draw(io, scale);
    ImGui::Render();
    g_text_busy = open && ui_text_busy();
#ifdef __APPLE__
    id<MTLRenderCommandEncoder> enc = [cb renderCommandEncoderWithDescriptor:rp];
    ImGui_ImplMetal_RenderDrawData(ImGui::GetDrawData(), cb, enc);
    [enc endEncoding];
#else
    if (g_soft) soft_draw(ImGui::GetDrawData());
    else {   // inside the window image's rendering. The zoom: the menu, the black veil and the picture, then the foreground layer
        ImDrawData *dd = ImGui::GetDrawData();
        ImDrawList *fgl = ImGui::GetForegroundDrawList();
        if (zoom < 0) {
            ImGui_ImplVulkan_RenderDrawData(dd, (VkCommandBuffer)cmd);
        } else {
            int fi = -1;
            for (int i = 0; i < dd->CmdLists.Size; i++) if (dd->CmdLists[i] == fgl) fi = i;
            ImDrawData back = *dd;
            if (fi >= 0) {
                back.CmdLists.erase(back.CmdLists.Data + fi);
                back.CmdListsCount = back.CmdLists.Size;
                back.TotalVtxCount -= fgl->VtxBuffer.Size, back.TotalIdxCount -= fgl->IdxBuffer.Size;
            }
            ImGui_ImplVulkan_RenderDrawData(&back, (VkCommandBuffer)cmd);
            float full[4];
            vk_picture_place(full);
            if (zoom >= 0 && open && g_hole_set && full[2] > 0 && full[3] > 0) {
                // the zoom: black over the menu, less as the picture comes into the menu, then the picture between its
                // place in the window and its place in the menu
                static ImDrawList *veil;
                if (!veil) veil = IM_NEW(ImDrawList)(ImGui::GetDrawListSharedData());
                veil->_ResetForNewFrame();
                veil->PushTextureID(io.Fonts->TexID);
                veil->PushClipRect(ImVec2(0, 0), io.DisplaySize);
                veil->AddRectFilled(ImVec2(0, 0), io.DisplaySize, IM_COL32(0, 0, 0, (int)(255 * (1 - zoom))));
                veil->PopClipRect();
                ImDrawData vd = *dd;
                vd.CmdLists.resize(0);
                vd.CmdLists.push_back(veil);
                vd.CmdListsCount = 1, vd.TotalVtxCount = veil->VtxBuffer.Size, vd.TotalIdxCount = veil->IdxBuffer.Size;
                ImGui_ImplVulkan_RenderDrawData(&vd, (VkCommandBuffer)cmd);
                ImVec2 fb = io.DisplayFramebufferScale;
                float sx = fb.x > 0 ? fb.x : 1, sy = fb.y > 0 ? fb.y : 1;
                float hx = g_hole[0] * sx, hy = g_hole[1] * sy, hw = (g_hole[2] - g_hole[0]) * sx, hh = (g_hole[3] - g_hole[1]) * sy;
                vk_menu_picture(full[0] + (hx - full[0]) * zoom, full[1] + (hy - full[1]) * zoom,
                                full[2] + (hw - full[2]) * zoom, full[3] + (hh - full[3]) * zoom);
            }
            if (fi >= 0) {
                ImDrawData front = *dd;
                front.CmdLists.resize(0);
                front.CmdLists.push_back(fgl);
                front.CmdListsCount = 1, front.TotalVtxCount = fgl->VtxBuffer.Size, front.TotalIdxCount = fgl->IdxBuffer.Size;
                ImGui_ImplVulkan_RenderDrawData(&front, (VkCommandBuffer)cmd);
            }
        }
    }
#endif
    g_drawn = true;
    if (close_after) set_open_now(false);
}
