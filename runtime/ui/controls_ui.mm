// Control remapping editor (runtime/input_bind.h), shared by the in-game menu's Controls tab (menu.mm) and the start
// screen's Controls page (launcher.mm): a table of Switch inputs with the controller button and the key bound to
// each. Select a binding, then press the new button / key (Esc or 5 s without a press cancels; a button already in
// use swaps over). Drawn in whichever ImGui context is current.
#include <SDL3/SDL.h>
#include <stdio.h>

#include "imgui.h"
#include "imgui_internal.h"
#include "theme.h"
#include "i18n.h"
#include "option_rows.h"
#include <string>
#include <algorithm>

extern "C" {
#include "../rt.h"
#include "../input_bind.h"
#include "../input_players.h"
#include "../settings.h"
#include "../diagnostics.h"
}

static void cell(int dev, int slot, int fam, int cap_dev, int cap_slot, int ms_left) {
    char lbl[96];
    bool waiting = cap_dev == dev && cap_slot == slot;
    if (waiting) snprintf(lbl, sizeof lbl, "%s  %d##%d_%d", tr(dev == BIND_DEV_PAD ? "Press a button (or a key)..." : "Press a key or mouse button..."),
                          (ms_left + 999) / 1000, dev, slot);
    else snprintf(lbl, sizeof lbl, "%s##%d_%d", dev == BIND_DEV_PAD ? bind_pad_label(g_bind_pad[slot], fam) :
                                                 bind_key_label(g_bind_key[slot]), dev, slot);
    // changed from the default: light red text; waiting for the press: the accent; the same button / key on two inputs
    // (a hand-edited settings.ini): amber
    const int16_t *t = dev == BIND_DEV_PAD ? g_bind_pad : g_bind_key;
    int n = dev == BIND_DEV_PAD ? BIND_PAD_COUNT : BIND_KEY_COUNT, pushed = 0;
    bool dup = false;
    for (int i = 0; i < n; i++) dup |= i != slot && t[i] == t[slot] && t[slot] > (dev == BIND_DEV_PAD ? -1 : 0);
    if (waiting) { ImGui::PushStyleColor(ImGuiCol_Button, kAccentDeepV); pushed++; }
    else if (dup) { ImGui::PushStyleColor(ImGuiCol_Button, kWarnV); pushed++; }
    if (!bind_is_default_slot(dev, slot)) { ImGui::PushStyleColor(ImGuiCol_Text, kAccentSoftV); pushed++; }
    if (ImGui::Button(lbl, ImVec2(-FLT_MIN, 0))) {
        if (waiting) bind_capture_cancel();
        else bind_capture_begin(dev, slot);
    }
    ImGui::PopStyleColor(pushed);
    if (waiting && !ImGui::IsItemVisible()) ImGui::SetScrollHereY(0.5f);  // (a capture started by a test hook)
}

// The extra actions (shake, spin throw, screenshot): a controller button and a key each, "click, then press" as above
// (Delete / Backspace clears one). Their buttons and keys no longer also press the game button they're bound to.
extern "C" void controls_actions_draw(void) {
    int fam = bind_label_family();
    int cd, cs, ms;
    bind_capture_active(&cd, &cs, &ms);
    static int seen_serial = -1;
    static char msg[160];
    int rdev, rslot, rother, serial;
    int kind = bind_last_result(&rdev, &rslot, &rother, &serial);
    if (seen_serial < 0) seen_serial = serial;
    if (serial != seen_serial) {
        seen_serial = serial;
        if (rdev >= BIND_DEV_ACT_PAD && rslot >= 0) {
            int pv = *bind_action_pad(rslot), kv = *bind_action_key(rslot);
            const char *now = rdev == BIND_DEV_ACT_PAD ? (pv >= 0 ? bind_pad_label(pv, fam) : tr("None")) : (kv > 0 ? bind_key_label(kv) : tr("None"));
            if (kind == 1) snprintf(msg, sizeof msg, tr("%s is now %s."), tr(bind_action_name(rslot)), now), settings_save();
            else if (kind == 3) snprintf(msg, sizeof msg, tr("Cancelled: %s unchanged."), tr(bind_action_name(rslot)));
            else if (kind == 4) snprintf(msg, sizeof msg, tr("Nothing pressed: %s unchanged."), tr(bind_action_name(rslot)));
        }
    }
    if (msg[0]) ImGui::TextColored(kAccentSoftV, "%s", msg);
    if (!ImGui::BeginTable("##actions", 3, ImGuiTableFlags_RowBg | ImGuiTableFlags_SizingStretchProp | ImGuiTableFlags_PadOuterX)) return;
    ImGui::TableSetupColumn(tr("Action"), ImGuiTableColumnFlags_WidthStretch, 1.0f);
    ImGui::TableSetupColumn(tr("Controller"), ImGuiTableColumnFlags_WidthStretch, 1.3f);
    ImGui::TableSetupColumn(tr("Keyboard"), ImGuiTableColumnFlags_WidthStretch, 1.3f);
    ImGui::TableHeadersRow();
    for (int act = 0; act < BIND_ACT_COUNT; act++) {
        ImGui::TableNextRow();
        ImGui::TableNextColumn();
        ImGui::AlignTextToFramePadding();
        ImGui::TextUnformatted(tr(bind_action_name(act)));
        for (int dev = BIND_DEV_ACT_PAD; dev <= BIND_DEV_ACT_KEY; dev++) {
            ImGui::TableNextColumn();
            bool waiting = cd == dev && cs == act;
            char lbl[96];
            int pv = *bind_action_pad(act), kv = *bind_action_key(act);
            if (waiting) snprintf(lbl, sizeof lbl, "%s  %d##a%d_%d", tr("Press a button or key (Delete clears)..."), (ms + 999) / 1000, dev, act);
            else snprintf(lbl, sizeof lbl, "%s##a%d_%d", dev == BIND_DEV_ACT_PAD ? (pv >= 0 ? bind_pad_label(pv, fam) : tr("None"))
                                                                            : (kv > 0 ? bind_key_label(kv) : tr("None")), dev, act);
            if (waiting) ImGui::PushStyleColor(ImGuiCol_Button, kAccentDeepV);
            if (ImGui::Button(lbl, ImVec2(-FLT_MIN, 0))) {
                if (waiting) bind_capture_cancel();
                else bind_capture_begin(dev, act);
            }
            if (waiting) ImGui::PopStyleColor();
        }
    }
    ImGui::EndTable();
}

extern "C" void controls_bindings_draw(float scale) {
    (void)scale;
    int fam = bind_label_family();
    static const char *const fam_name[] = {"Nintendo", "Xbox", "PlayStation"};
    int n = 0;
    SDL_JoystickID *ids = SDL_GetGamepads(&n);
    const char *pad_name = SDL_GetGamepadNameForID(input_primary_id());
    char line[200];
    if (n > 0) snprintf(line, sizeof line, tr("Controller: %s  (%s button names)"), pad_name ? pad_name : tr("connected"), fam_name[fam % 3]);
    else snprintf(line, sizeof line, tr("No controller connected  (%s button names shown)"), fam_name[fam % 3]);
    SDL_free(ids);
    ImGui::TextUnformatted(line);
    ImGui::PushTextWrapPos(0);
    ImGui::TextDisabled("%s", tr("Select a binding, then press the new button, key, mouse button or wheel. Esc (or 5 seconds) cancels. A button "
                                 "that's already in use is taken from the other input, which is left unassigned."));
    ImGui::PopTextWrapPos();

    int cd, cs, ms;
    bind_capture_active(&cd, &cs, &ms);
    // a finished capture: say what happened, keep larecomp.ini current
    static int seen_serial = -1;
    static char msg[200];
    int rdev, rslot, rother, serial;
    int kind = bind_last_result(&rdev, &rslot, &rother, &serial);
    if (seen_serial < 0) seen_serial = serial;
    if (serial != seen_serial && rdev < BIND_DEV_ACT_PAD) {  // (the extra actions' results: controls_actions_draw)
        seen_serial = serial;
        const char *now = rslot < 0 ? "" : rdev == BIND_DEV_PAD ? bind_pad_label(g_bind_pad[rslot], fam) : bind_key_label(g_bind_key[rslot]);
        if (kind == 5) snprintf(msg, sizeof msg, "%s", tr(rdev == BIND_DEV_PAD ? "Controller bindings reset to the defaults." : "Keyboard bindings reset to the defaults."));
        else if (kind == 1) snprintf(msg, sizeof msg, tr("%s is now %s."), bind_input_name(rslot), now);
        else if (kind == 2)
            snprintf(msg, sizeof msg, tr("%s is now %s; %s is now unassigned."), bind_input_name(rslot), now, bind_input_name(rother));
        else if (kind == 3) snprintf(msg, sizeof msg, tr("Cancelled: %s unchanged."), bind_input_name(rslot));
        else if (kind == 4) snprintf(msg, sizeof msg, tr("Nothing pressed: %s unchanged."), bind_input_name(rslot));
        if (kind == 1 || kind == 2 || kind == 5) settings_save();
    }
    if (msg[0]) ImGui::TextColored(kAccentSoftV, "%s", msg);

    if (ImGui::BeginTable("##binds", 3, ImGuiTableFlags_RowBg | ImGuiTableFlags_SizingStretchProp | ImGuiTableFlags_PadOuterX)) {
        ImGui::TableSetupColumn(tr("Switch"), ImGuiTableColumnFlags_WidthStretch, 1.0f);
        ImGui::TableSetupColumn(tr("Controller"), ImGuiTableColumnFlags_WidthStretch, 1.3f);
        ImGui::TableSetupColumn(tr("Keyboard"), ImGuiTableColumnFlags_WidthStretch, 1.3f);
        ImGui::TableHeadersRow();
        // in the order a player thinks of them: face buttons, shoulders, Plus / Minus, d-pad, sticks
        static const int order[] = {BIND_A, BIND_B, BIND_X, BIND_Y, BIND_L, BIND_R, BIND_ZL, BIND_ZR, BIND_PLUS,
                                    BIND_MINUS, BIND_UP, BIND_DOWN, BIND_LEFT, BIND_RIGHT, BIND_LSTICK, BIND_RSTICK,
                                    BIND_LS_UP, BIND_LS_DOWN, BIND_LS_LEFT, BIND_LS_RIGHT, BIND_RS_UP, BIND_RS_DOWN,
                                    BIND_RS_LEFT, BIND_RS_RIGHT};
        for (int slot : order) {
            ImGui::TableNextRow();
            ImGui::TableNextColumn();
            ImGui::AlignTextToFramePadding();
            ImGui::TextUnformatted(bind_input_name(slot));
            ImGui::TableNextColumn();
            if (slot < BIND_PAD_COUNT) cell(BIND_DEV_PAD, slot, fam, cd, cs, ms);
            else ImGui::TextDisabled("%s", tr(slot < BIND_RS_UP ? "Left stick" : "Right stick"));
            ImGui::TableNextColumn();
            cell(BIND_DEV_KEY, slot, fam, cd, cs, ms);
        }
        ImGui::EndTable();
    }
    ImGui::Spacing();
    ImGui::BeginDisabled(bind_is_default(BIND_DEV_PAD));
    if (ImGui::Button(tr("Reset controller to defaults"))) { bind_capture_cancel(); bind_reset(BIND_DEV_PAD); }
    ImGui::EndDisabled();
    ImGui::SameLine();
    ImGui::BeginDisabled(bind_is_default(BIND_DEV_KEY));
    if (ImGui::Button(tr("Reset keyboard to defaults"))) { bind_capture_cancel(); bind_reset(BIND_DEV_KEY); }
    ImGui::EndDisabled();
    ImGui::PushTextWrapPos(0);
    ImGui::TextDisabled("%s", tr("Bindings apply to the game only. Menus keep a fixed layout (A / Cross or Enter selects, "
                                 "B / Circle or Esc goes back), and the in-game menu always opens with F1 or Esc, or "
                                 "the controller's Create + Options (View + Menu, - and +) pressed together - so this page "
                                 "can't be locked out. The game's button icons follow the controller bindings."));
    ImGui::PopTextWrapPos();
}

// ---- The in-game menu's Controls tab (owner 2026-12-06, after the mockup "controls-list.html"): option rows, one per
// Switch input, with the controller's button and the key / mouse button bound to it as Kenney's pictures (runtime/ui/
// prompts, CC0). Left / right choose the controller or the keyboard, A or a click changes it: the next press is taken.

// the picture of a controller button (PADB value; SDL names them by position), for the pad family (0 Nintendo, 1 Xbox,
// 2 PlayStation); NULL: none (its name is shown in a key cap)
static const char *pad_png(int host, int fam) {
    static const char *const ps[PADB_HOST_COUNT] = {
        "playstation_button_color_cross", "playstation_button_color_circle", "playstation_button_color_square",
        "playstation_button_color_triangle", "playstation5_button_create", NULL, "playstation5_button_options",
        "playstation_button_l3", "playstation_button_r3", "playstation_trigger_l1", "playstation_trigger_r1",
        "playstation_dpad_up", "playstation_dpad_down", "playstation_dpad_left", "playstation_dpad_right",
        "playstation5_button_mute", NULL, NULL, NULL, NULL, "playstation5_touchpad", NULL, NULL, NULL, NULL, NULL,
        "playstation_trigger_l2", "playstation_trigger_r2"};
    static const char *const xb[PADB_HOST_COUNT] = {
        "xbox_button_color_a", "xbox_button_color_b", "xbox_button_color_x", "xbox_button_color_y", "xbox_button_view",
        "xbox_guide", "xbox_button_menu", "xbox_stick_l_press", "xbox_stick_r_press", "xbox_lb", "xbox_rb",
        "xbox_dpad_up", "xbox_dpad_down", "xbox_dpad_left", "xbox_dpad_right", "xbox_button_share",
        "xbox_elite_paddle_top_right", "xbox_elite_paddle_top_left", "xbox_elite_paddle_bottom_right",
        "xbox_elite_paddle_bottom_left", NULL, NULL, NULL, NULL, NULL, NULL, "xbox_lt", "xbox_rt"};
    static const char *const ns[PADB_HOST_COUNT] = {
        "switch_button_b", "switch_button_a", "switch_button_y", "switch_button_x", "switch_button_minus",
        "switch_button_home", "switch_button_plus", "switch_stick_l_press", "switch_stick_r_press", "switch_button_l",
        "switch_button_r", "switch_dpad_up", "switch_dpad_down", "switch_dpad_left", "switch_dpad_right", NULL, NULL,
        NULL, NULL, NULL, NULL, NULL, NULL, NULL, NULL, NULL, "switch_button_zl", "switch_button_zr"};
    static const char *const deck[PADB_HOST_COUNT] = {  // (3: a Steam Deck's; its sticks and d-pad are Xbox's pictures)
        "steamdeck_button_a", "steamdeck_button_b", "steamdeck_button_x", "steamdeck_button_y", "steamdeck_button_view",
        "steamdeck_button_guide", "steamdeck_button_options", "xbox_stick_l_press", "xbox_stick_r_press",
        "steamdeck_button_l1", "steamdeck_button_r1", "xbox_dpad_up", "xbox_dpad_down", "xbox_dpad_left", "xbox_dpad_right",
        "steamdeck_button_quickaccess", "steamdeck_button_r4", "steamdeck_button_l4", "steamdeck_button_r5",
        "steamdeck_button_l5", NULL, NULL, NULL, NULL, NULL, NULL, "steamdeck_button_l2", "steamdeck_button_r2"};
    if (host < 0 || host >= PADB_HOST_COUNT) return NULL;
    return fam == 3 ? deck[host] : fam == 1 ? xb[host] : fam == 2 ? ps[host] : ns[host];
}
// a stick direction (the keyboard's rows of a stick): the controller's own stick
static const char *stick_png(int slot, int fam) {
    static char buf[64];
    static const char *const dir[] = {"up", "down", "left", "right"};
    int k = slot - BIND_LS_UP;
    snprintf(buf, sizeof buf, "%s_stick_%c_%s", fam == 1 || fam == 3 ? "xbox" : fam == 2 ? "playstation" : "switch",
             k < 4 ? 'l' : 'r', dir[k & 3]);
    return buf;
}
// the picture of a key or mouse button (scancode / BIND_MOUSE_*); NULL: none
static const char *key_png(int code) {
    static char buf[64];
    switch (code) {
    case BIND_MOUSE_LEFT: return "mouse_left";
    case BIND_MOUSE_MIDDLE: return "mouse_scroll";
    case BIND_MOUSE_RIGHT: return "mouse_right";
    case BIND_MOUSE_X1: return "mouse_side_back";
    case BIND_MOUSE_X2: return "mouse_side_forward";
    case BIND_WHEEL_UP: return "mouse_scroll_up";
    case BIND_WHEEL_DOWN: return "mouse_scroll_down";
    }
    if (code >= SDL_SCANCODE_A && code <= SDL_SCANCODE_Z) { snprintf(buf, sizeof buf, "keyboard_%c", 'a' + code - SDL_SCANCODE_A); return buf; }
    if (code >= SDL_SCANCODE_1 && code <= SDL_SCANCODE_0) { snprintf(buf, sizeof buf, "keyboard_%d", (code - SDL_SCANCODE_1 + 1) % 10); return buf; }
    if (code >= SDL_SCANCODE_F1 && code <= SDL_SCANCODE_F12) { snprintf(buf, sizeof buf, "keyboard_f%d", code - SDL_SCANCODE_F1 + 1); return buf; }
    switch (code) {
    case SDL_SCANCODE_RETURN: return "keyboard_enter";
    case SDL_SCANCODE_ESCAPE: return "keyboard_escape";
    case SDL_SCANCODE_BACKSPACE: return "keyboard_backspace";
    case SDL_SCANCODE_TAB: return "keyboard_tab";
    case SDL_SCANCODE_SPACE: return "keyboard_space";
    case SDL_SCANCODE_MINUS: return "keyboard_minus";
    case SDL_SCANCODE_EQUALS: return "keyboard_equals";
    case SDL_SCANCODE_LEFTBRACKET: return "keyboard_bracket_open";
    case SDL_SCANCODE_RIGHTBRACKET: return "keyboard_bracket_close";
    case SDL_SCANCODE_BACKSLASH: return "keyboard_slash_back";
    case SDL_SCANCODE_SEMICOLON: return "keyboard_semicolon";
    case SDL_SCANCODE_APOSTROPHE: return "keyboard_apostrophe";
    case SDL_SCANCODE_GRAVE: return "keyboard_tilde";
    case SDL_SCANCODE_COMMA: return "keyboard_comma";
    case SDL_SCANCODE_PERIOD: return "keyboard_period";
    case SDL_SCANCODE_SLASH: return "keyboard_slash_forward";
    case SDL_SCANCODE_CAPSLOCK: return "keyboard_capslock";
    case SDL_SCANCODE_PRINTSCREEN: return "keyboard_printscreen";
    case SDL_SCANCODE_SCROLLLOCK: return "keyboard_scroll_lock";
    case SDL_SCANCODE_PAUSE: return "keyboard_pause";
    case SDL_SCANCODE_INSERT: return "keyboard_insert";
    case SDL_SCANCODE_HOME: return "keyboard_home";
    case SDL_SCANCODE_PAGEUP: return "keyboard_page_up";
    case SDL_SCANCODE_DELETE: return "keyboard_delete";
    case SDL_SCANCODE_END: return "keyboard_end";
    case SDL_SCANCODE_PAGEDOWN: return "keyboard_page_down";
    case SDL_SCANCODE_RIGHT: return "keyboard_arrow_right";
    case SDL_SCANCODE_LEFT: return "keyboard_arrow_left";
    case SDL_SCANCODE_DOWN: return "keyboard_arrow_down";
    case SDL_SCANCODE_UP: return "keyboard_arrow_up";
    case SDL_SCANCODE_NUMLOCKCLEAR: return "keyboard_numlock";
    case SDL_SCANCODE_KP_ENTER: return "keyboard_numpad_enter";
    case SDL_SCANCODE_KP_PLUS: return "keyboard_numpad_plus";
    case SDL_SCANCODE_KP_MULTIPLY: return "keyboard_asterisk";
    case SDL_SCANCODE_LCTRL: case SDL_SCANCODE_RCTRL: return "keyboard_ctrl";
    case SDL_SCANCODE_LSHIFT: case SDL_SCANCODE_RSHIFT: return "keyboard_shift";
    case SDL_SCANCODE_LALT: case SDL_SCANCODE_RALT: return "keyboard_alt";
    case SDL_SCANCODE_LGUI: case SDL_SCANCODE_RGUI: return "keyboard_win";
    }
    return NULL;
}

static int g_cap_dev = -1, g_cap_slot = -1, g_cap_ms;  // (this frame's capture: drawn in its slot)
// What drives `slot` on that device (BIND_DEV_*), in a row at height cy: from x to the right, or (end) ending at x
static void bind_slot_draw(ImDrawList *dl, float x, float cy, bool end, int dev, int slot) {
    int fam = bind_label_family(), host = dev == BIND_DEV_PAD ? g_bind_pad[slot] : g_bind_key[slot];
    float u = ov_unit(), h = 19 * u, fs = 12.5f * u;
    ImFont *f = ImGui::GetFont();
    bool wait = g_cap_dev == dev && g_cap_slot == slot, none = dev == BIND_DEV_PAD ? host < 0 : host <= 0;
    if (wait || none) {  // waiting for the press (what to do, and the seconds left); or its button / key went to another input
        char t[64];
        if (wait) snprintf(t, sizeof t, "%s %d", tr(dev == BIND_DEV_KEY ? "Press a key" : "Press a button"), (g_cap_ms + 999) / 1000);
        else snprintf(t, sizeof t, "%s", tr("Not assigned"));
        ov_text(dl, f, fs, ImVec2(end ? x - f->CalcTextSizeA(fs, FLT_MAX, 0, t).x : x, cy - fs * 0.5f),
                wait ? ov_col(OV_ACCENT_BRIGHT) : ov_col(122, 125, 130), t);
        return;
    }
    const char *png = dev == BIND_DEV_PAD ? pad_png(host, fam) : key_png(host);
    const char *label = dev == BIND_DEV_PAD ? bind_pad_label(host, fam) : bind_key_label(host);
    float w = menu_prompt_png(NULL, ImVec2(0, 0), h, png);
    if (w > 0) menu_prompt_png(dl, ImVec2(end ? x - w : x, cy - h * 0.5f), h, png);
    else {  // no picture: its name in a key cap
        float kw = ov_keycap(NULL, ImVec2(0, 0), label, u);
        ov_keycap(dl, ImVec2(end ? x - kw : x, cy - 8.5f * u), label, u);
    }
}

// ---- The in-game menu's Layout tab (owner 2026-12-06, after the mockup "controls-menu.html"): the player's controller
// drawn as in the mockup (Xbox-, DualSense- or Joy-Con-style), with what each button does in the game, through the
// Controls tab's bindings: a card per action at the mockup's places, a leader line to the button now bound to it.
// Only to look at: nothing here changes a binding. The mouse or the controller's cursor on a card (not on the
// drawing's buttons: owner 2026-12-06) lights it and its buttons and names it in the strip under the picture.
#include <math.h>
#include <vector>

// a stage drawn in the mockup's SVG units (viewBox 1000 x 410): screen = o + (x, y) * s
struct LView { ImDrawList *dl; float ox, oy, s, tx, ty, lw = 1; };  // (tx, ty: the controller's own translate; lw: a lit line's
                                                                  // width, for a drawing in units of its own)
static ImVec2 lv_p(const LView &v, float x, float y) { return ImVec2(v.ox + (x + v.tx) * v.s, v.oy + (y + v.ty) * v.s); }

// An SVG path (absolute M L H V Q C Z only - all the drawings use) as point lists, one per subpath
struct LSub { std::vector<ImVec2> pts; bool closed = false; };
static std::vector<LSub> lv_path(const LView &v, const char *d) {
    std::vector<LSub> out;
    char cmd = 0;
    float cx = 0, cy = 0, x0 = 0, y0 = 0;
    auto num = [&](float *f) {
        while (*d == ' ' || *d == ',' || *d == '\n' || *d == '\t') d++;
        char *e;
        *f = strtof(d, &e);
        bool ok = e != d;
        d = e;
        return ok;
    };
    for (;;) {
        while (*d == ' ' || *d == ',' || *d == '\n' || *d == '\t') d++;
        if (!*d) break;
        if ((*d >= 'A' && *d <= 'Z')) cmd = *d++;
        if (cmd == 'Z') {
            if (!out.empty()) {
                std::vector<ImVec2> &q = out.back().pts;  // (a path back at its start: that point once)
                if (q.size() > 2 && fabsf(q.back().x - q[0].x) + fabsf(q.back().y - q[0].y) < 0.05f) q.pop_back();
                out.back().closed = true;
            }
            cx = x0, cy = y0, cmd = 0;
            continue;
        }
        float a, b, c, e;
        if (cmd == 'M') {
            if (!num(&a) || !num(&b)) break;
            out.push_back(LSub());
            cx = x0 = a, cy = y0 = b;
            out.back().pts.push_back(lv_p(v, a, b));
            cmd = 'L';  // (more pairs after M are lines)
            continue;
        }
        if (out.empty()) break;
        std::vector<ImVec2> &p = out.back().pts;
        if (cmd == 'L') { if (!num(&a) || !num(&b)) break; cx = a, cy = b; }
        else if (cmd == 'H') { if (!num(&a)) break; cx = a; }
        else if (cmd == 'V') { if (!num(&a)) break; cy = a; }
        else if (cmd == 'Q') {
            if (!num(&a) || !num(&b) || !num(&c) || !num(&e)) break;
            for (int i = 1; i <= 10; i++) {
                float t = i / 10.0f, m = 1 - t;
                p.push_back(lv_p(v, m * m * cx + 2 * m * t * a + t * t * c, m * m * cy + 2 * m * t * b + t * t * e));
            }
            cx = c, cy = e;
            continue;
        } else if (cmd == 'C') {
            float g, h;
            if (!num(&a) || !num(&b) || !num(&c) || !num(&e) || !num(&g) || !num(&h)) break;
            for (int i = 1; i <= 14; i++) {
                float t = i / 14.0f, m = 1 - t, k0 = m * m * m, k1 = 3 * m * m * t, k2 = 3 * m * t * t, k3 = t * t * t;
                p.push_back(lv_p(v, k0 * cx + k1 * a + k2 * c + k3 * g, k0 * cy + k1 * b + k2 * e + k3 * h));
            }
            cx = g, cy = h;
            continue;
        } else break;
        p.push_back(lv_p(v, cx, cy));
    }
    return out;
}
// a rounded rectangle's outline (SVG rect x y w h rx), turned `deg` around (rx0, ry0)
static std::vector<ImVec2> lv_rrect(const LView &v, float x, float y, float w, float h, float r, float deg = 0,
                                    float rx0 = 0, float ry0 = 0) {
    std::vector<ImVec2> p;
    r = fminf(r, fminf(w, h) * 0.5f);
    const float c[4][3] = {{x + w - r, y + r, -90}, {x + w - r, y + h - r, 0}, {x + r, y + h - r, 90}, {x + r, y + r, 180}};
    float ca = cosf(deg * 3.14159265f / 180), sa = sinf(deg * 3.14159265f / 180);
    for (auto &k : c)
        for (int i = 0; i <= 6; i++) {
            float a = (k[2] + 90.0f * i / 6) * 3.14159265f / 180, px = k[0] + r * cosf(a), py = k[1] + r * sinf(a);
            if (deg != 0) {
                float dx = px - rx0, dy = py - ry0;
                px = rx0 + dx * ca - dy * sa, py = ry0 + dx * sa + dy * ca;
            }
            p.push_back(lv_p(v, px, py));
        }
    return p;
}

// a part's look (the controllers' SVGs, overlay-menu/assets/controllers: owner 2026-12-06): a top-to-bottom gradient
// over the part's own box (two stops, or three with the middle one at `mid`), an outline and its width in SVG units;
// a lit part: the menu's gold instead
struct LGrad { ImU32 c0, c1, c2; float mid; };
static const LGrad kLgShell = {IM_COL32(0x2c, 0x30, 0x3b, 255), IM_COL32(0x1c, 0x1f, 0x27, 255), IM_COL32(0x12, 0x14, 0x1a, 255), 0.55f};
static const LGrad kLgTrigger = {IM_COL32(0x2f, 0x34, 0x40, 255), 0, IM_COL32(0x15, 0x18, 0x1e, 255), 0};
static const LGrad kLgBumper = {IM_COL32(0x35, 0x3a, 0x47, 255), 0, IM_COL32(0x1d, 0x20, 0x28, 255), 0};
static const LGrad kLgBtn = {IM_COL32(0x26, 0x2a, 0x34, 255), 0, IM_COL32(0x14, 0x16, 0x1c, 255), 0};
static const ImU32 kLvEdge = IM_COL32(0x9a, 0xa3, 0xb5, 255), kLvEdgeDim = IM_COL32(0x7e, 0x87, 0x99, 255),
                   kLvWellEdge = IM_COL32(0x4b, 0x52, 0x63, 255), kLvWell = IM_COL32(0x11, 0x13, 0x18, 255),
                   kLvGlyph = IM_COL32(0xcf, 0xd5, 0xe2, 255);
static const ImU32 kLvAccFill = ov_col(OV_ACCENT, 87 / 255.0f), kLvAccStroke = ov_col(OV_ACCENT_BRIGHT);

static void lv_grad_fill(const LView &v, const std::vector<ImVec2> &p, const LGrad &g) {
    float y0 = 1e9f, y1 = -1e9f;
    for (ImVec2 q : p) y0 = fminf(y0, q.y), y1 = fmaxf(y1, q.y);
    int v0 = v.dl->VtxBuffer.Size;
    v.dl->AddConcavePolyFilled(p.data(), (int)p.size(), IM_COL32_WHITE);
    float mid = g.c1 ? g.mid : 0.5f;
    ImU32 c1 = g.c1;
    if (!c1) {  // (two stops: the middle one halfway)
        ImVec4 a = ImGui::ColorConvertU32ToFloat4(g.c0), b = ImGui::ColorConvertU32ToFloat4(g.c2);
        c1 = ImGui::ColorConvertFloat4ToU32(ImVec4((a.x + b.x) * 0.5f, (a.y + b.y) * 0.5f, (a.z + b.z) * 0.5f, 1));
    }
    for (int i = v0; i < v.dl->VtxBuffer.Size; i++) {
        ImDrawVert &vx = v.dl->VtxBuffer[i];
        float t = y1 > y0 ? (vx.pos.y - y0) / (y1 - y0) : 0;
        ImU32 a = t < mid ? g.c0 : c1, b = t < mid ? c1 : g.c2;
        float k = t < mid ? t / mid : (t - mid) / (1 - mid);
        k = fminf(1, fmaxf(0, k));
        ImVec4 fa = ImGui::ColorConvertU32ToFloat4(a), fb = ImGui::ColorConvertU32ToFloat4(b);
        ImVec4 m(fa.x + (fb.x - fa.x) * k, fa.y + (fb.y - fa.y) * k, fa.z + (fb.z - fa.z) * k, 1);
        m.w = ((vx.col >> IM_COL32_A_SHIFT) & 0xFF) / 255.0f;  // (the edge's anti-aliasing fringe keeps its alpha)
        vx.col = ImGui::ColorConvertFloat4ToU32(m);
    }
}
// a closed part: its gradient (or the gold when lit) and its outline
static void lv_part(const LView &v, const std::vector<ImVec2> &pts, const LGrad &g, ImU32 edge, float sw, bool on) {
    std::vector<ImVec2> p;  // (each point once, and clockwise: ImGui fills a concave shape wrongly otherwise - the Pro Controller's
    for (ImVec2 q : pts) if (p.empty() || hypotf(q.x - p.back().x, q.y - p.back().y) > 0.01f) p.push_back(q);  // gap below was filled)
    while (p.size() > 1 && hypotf(p[0].x - p.back().x, p[0].y - p.back().y) <= 0.01f) p.pop_back();
    if (p.size() < 3) return;
    float area = 0;
    for (size_t i = 0, j = p.size() - 1; i < p.size(); j = i++) area += p[j].x * p[i].y - p[i].x * p[j].y;
    if (area < 0) std::reverse(p.begin(), p.end());
    if (on) v.dl->AddConcavePolyFilled(p.data(), (int)p.size(), kLvAccFill);
    else lv_grad_fill(v, p, g);
    v.dl->AddPolyline(p.data(), (int)p.size(), on ? kLvAccStroke : edge, ImDrawFlags_Closed, (on ? 2 * v.lw : sw) * v.s);
}
static void lv_gshape(const LView &v, const char *d, const LGrad &g, ImU32 edge, float sw, bool on = false) {
    for (const LSub &sp : lv_path(v, d)) lv_part(v, sp.pts, g, edge, sw, on);
}
static void lv_grect(const LView &v, float x, float y, float w, float h, float r, const LGrad &g, ImU32 edge, float sw,
                     bool on = false, float deg = 0, float rx0 = 0, float ry0 = 0) {
    lv_part(v, lv_rrect(v, x, y, w, h, r, deg, rx0, ry0), g, edge, sw, on);
}
static void lv_gcircle(const LView &v, float x, float y, float r, const LGrad &g, ImU32 edge, float sw, bool on = false) {
    std::vector<ImVec2> p;
    for (int i = 0; i < 40; i++) {
        float a = i * 2 * 3.14159265f / 40;
        p.push_back(lv_p(v, x + r * cosf(a), y + r * sinf(a)));
    }
    lv_part(v, p, g, edge, sw, on);
}
// an open line (the DualSense's lower trim) or a button's symbol (#cfd5e2; white when lit)
static void lv_line(const LView &v, const char *d, ImU32 col, float sw) {
    for (const LSub &sp : lv_path(v, d))
        if (sp.pts.size() >= 2)
            v.dl->AddPolyline(sp.pts.data(), (int)sp.pts.size(), col, sp.closed ? ImDrawFlags_Closed : 0, sw * v.s);
}
// a stick: its well (#111318) and its cap, lit from the top left (the SVGs' radial gradient, 42% 35% r 65%)
static void lv_stick(const LView &v, float x, float y, float rw, float rc, bool on) {
    ImVec2 c = lv_p(v, x, y);
    v.dl->AddCircleFilled(c, rw * v.s, kLvWell, 0);
    v.dl->AddCircle(c, rw * v.s, on ? ov_col(OV_ACCENT, 166 / 255.0f) : kLvWellEdge, 0, 1.2f * v.lw * v.s);
    if (on) v.dl->AddCircleFilled(c, rc * v.s, kLvAccFill, 0);
    else {
        ImVec4 a = ImGui::ColorConvertU32ToFloat4(IM_COL32(0x3b, 0x40, 0x4e, 255)), b = ImGui::ColorConvertU32ToFloat4(IM_COL32(0x1a, 0x1d, 0x24, 255));
        float fx = x - 0.16f * rc, fy = y - 0.30f * rc;  // (the gradient's centre)
        const int n = 12;
        for (int i = 0; i < n; i++) {  // circles shrinking towards the centre, each one lighter
            float k = (float)i / n, r = rc * (1 - k), t = fminf(1, (r + hypotf(fx - x, fy - y) * (1 - k)) / (1.3f * rc));
            ImVec2 cc = lv_p(v, x + (fx - x) * k, y + (fy - y) * k);
            v.dl->AddCircleFilled(cc, r * v.s, ImGui::ColorConvertFloat4ToU32(ImVec4(a.x + (b.x - a.x) * t, a.y + (b.y - a.y) * t, a.z + (b.z - a.z) * t, 1)), 0);
        }
    }
    v.dl->AddCircle(c, rc * v.s, on ? kLvAccStroke : kLvEdge, 0, (on ? 2 : 1.5f) * v.lw * v.s);
}
// the halo behind the controller (an ellipse blurred 28 px): stacked ellipses, fading out over the blur
static bool g_lv_plain;  // (the players' screen: the drawings without their halo - controls_device_draw)
static void lv_halo(const LView &v, float cx, float cy, float rx, float ry) {
    if (g_lv_plain) return;
    const int n = 12;
    for (int i = 0; i < n; i++) {
        float g = 28 * (1 - 2.0f * i / (n - 1));
        v.dl->AddEllipseFilled(lv_p(v, cx, cy), ImVec2((rx + g) * v.s, (ry + g) * v.s), ov_col(OV_ACCENT, 0.07f / n));
    }
}

// Parts of the drawings: an SDL_GamepadButton / PADB value (by position), or the sticks themselves
// (the gyro: no part on the drawings, so no leader line; the touchpad, on the DualSense-style only: sliding a finger
// moves the cursor, pressing it touches with it - owner 2026-12-06)
enum { LP_LSTICK = 100, LP_RSTICK, LP_GYRO, LP_TOUCH, LP_TOUCH_PRESS, LP_MOUSE_MOVE, LP_MOUSE_DRAG, LP_MOUSE_TOUCH };
enum { LS_XBOX, LS_DUALSENSE, LS_JOYCON, LS_KEYBOARD, LS_LEGION, LS_DECK, LS_COUNT };  // (3: the keyboard for menu.mm's players' screen)
// the picker's order (owner 2026-12-16: the Legion Go 2 among the controllers, the keyboard last)
static const int k_lpick[LS_COUNT] = {LS_XBOX, LS_DUALSENSE, LS_JOYCON, LS_LEGION, LS_DECK, LS_KEYBOARD};
static int lv_pick_pos(int style) {
    for (int i = 0; i < LS_COUNT; i++) if (k_lpick[i] == style) return i;
    return 0;
}
// (the keyboard drawing's parts: a scancode or BIND_MOUSE_* code + LK_BASE, apart from the LP_* values)
#define LK_BASE 1000


// the three controllers (the SVGs' 420 x 290 drawings, translated to (290, 50) or (290, 56)); `on(host)`: lit
static const LGrad kLgDsPanel = {IM_COL32(0x41, 0x48, 0x57, 255), 0, IM_COL32(0x22, 0x26, 0x2f, 255), 0};
static const LGrad kLgDsCore = {IM_COL32(0x1b, 0x1e, 0x25, 255), 0, IM_COL32(0x10, 0x12, 0x17, 255), 0};
static const LGrad kLgDsPad = {IM_COL32(0x34, 0x3a, 0x47, 255), 0, IM_COL32(0x20, 0x24, 0x2d, 255), 0};
// a part of the left half, or (mirror) its reflection for the right one
static void lv_half(const LView &v, float axis, const char *d, bool mirror, const LGrad &g, ImU32 edge, float sw, bool on = false) {
    for (LSub &sp : lv_path(v, d)) {
        if (mirror) {
            float mid = lv_p(v, axis, 0).x;
            for (ImVec2 &q : sp.pts) q.x = 2 * mid - q.x;
            std::reverse(sp.pts.begin(), sp.pts.end());  // (still clockwise)
        }
        lv_part(v, sp.pts, g, edge, sw, on);
    }
}
// The Xbox-style, drawn over a front photo's measures too (owner 2026-12-10: gamepad-xbox-nuevo.svg): in the photo's units
// at 800 wide, the controller's middle at x 400. No maker's mark: a plain button in its place.
#define XB_K 0.5f
#define XB_X(x) (500 + ((x) - 400) * XB_K)
#define XB_Y(y) (200 + ((y) - 385) * XB_K)
template <class On> static void lv_xbox(LView v, On on) {
    lv_halo(v, 500, 200, 210, 125);
    v.ox += 500 * v.s, v.oy += 200 * v.s, v.s *= XB_K, v.tx = -400, v.ty = -385, v.lw = 1 / XB_K;
    for (int m = 0; m < 2; m++) {
        lv_half(v, 400, "M168 204 C170 166 182 139 199 130 C214 122.5 244 119.5 257 121.5 C267 123 270 131 271 141 L275 "
                        "178 Z", m, kLgTrigger,
                kLvEdgeDim, 3, on(m ? PADB_RTRIGGER : PADB_LTRIGGER));
        lv_half(v, 400, "M150 218 C164 192 196 162 258 160 C267 160 272 162 277 166 L287 174 L300 184 L152 224 Z", m, kLgBumper, kLvEdge, 3,
                on(m ? SDL_GAMEPAD_BUTTON_RIGHT_SHOULDER : SDL_GAMEPAD_BUTTON_LEFT_SHOULDER));
    }
    // the back, seen along the grips; the front over it, with a dim seam; the outline
    static const char *const back = "M400 513 L292 513 C256 513 232 524 212 552 L175 600 C158 621 140 641 116 650 C76 "
                                    "641 46 610 46.5 552 C47 496 82 374 139 232 C143 222 148 216 156 211 C198 184 244 "
                                    "174.5 300 174.5 L400 174.5 L500 174.5 C556 174.5 602 184 644 211 C652 216 657 222 "
                                    "661 232 C718 374 753 496 753.5 552 C754 610 724 641 684 650 C660 641 642 621 625 "
                                    "600 L588 552 C568 524 544 513 508 513 L400 513 Z";
    lv_gshape(v, back, kLgDsCore, kLvEdge, 3);
    lv_gshape(v, "M400 508 L296 508 C262 508 241 518 222 537 C188 571 152 608 116 649 C76 641 46 610 46.5 552 C47 496 "
                 "82 374 139 232 C143 222 148 216 156 211 C198 184 244 174.5 300 174.5 L400 174.5 L500 174.5 C556 174.5 "
                 "602 184 644 211 C652 216 657 222 661 232 C718 374 753 496 753.5 552 C754 610 724 641 684 649 C648 608 "
                 "612 571 578 537 C559 518 538 508 504 508 L400 508 Z", kLgDsPanel, kLvWellEdge, 2);
    lv_line(v, back, kLvEdge, 3);
    lv_gcircle(v, 400, 223, 26, kLgBtn, kLvEdge, 2.8f, on(SDL_GAMEPAD_BUTTON_GUIDE));
    bool vw = on(SDL_GAMEPAD_BUTTON_BACK), mn = on(SDL_GAMEPAD_BUTTON_START), sh = on(SDL_GAMEPAD_BUTTON_MISC1);
    lv_gcircle(v, 348.2f, 294.5f, 16.5f, kLgBtn, kLvEdge, 2.5f, vw);
    lv_line(v, "M341.5 293 V286.5 H351.5 M345.5 291 H355.5 V300 H345.5 Z", vw ? IM_COL32_WHITE : kLvGlyph, 2);
    lv_gcircle(v, 451.8f, 294.5f, 16.5f, kLgBtn, kLvEdge, 2.5f, mn);
    lv_line(v, "M444.5 288.5 H459 M444.5 294.5 H459 M444.5 300.5 H459", mn ? IM_COL32_WHITE : kLvGlyph, 2);
    lv_grect(v, 380, 321, 40, 24, 12, kLgBtn, kLvEdge, 2.5f, sh);
    lv_line(v, "M391 333 V338.5 H409 V333 M400 335 V327 M396.5 330.5 L400 327 L403.5 330.5", sh ? IM_COL32_WHITE : kLvGlyph, 2);
    for (int m = 0; m < 2; m++) {
        bool o = on(m ? LP_RSTICK : LP_LSTICK) || on(m ? SDL_GAMEPAD_BUTTON_RIGHT_STICK : SDL_GAMEPAD_BUTTON_LEFT_STICK);
        float x = m ? 494 : 217.8f, y = m ? 401.5f : 294.5f;
        lv_stick(v, x, y, 48.5f, 40, o);
        v.dl->AddCircle(lv_p(v, x, y), 26 * v.s, o ? kLvAccStroke : kLvWellEdge, 0, 2 * v.s);  // (the cap's hollow)
    }
    // the d-pad: one cross in its dish, the arm used lit
    v.dl->AddCircleFilled(lv_p(v, 306.4f, 410.8f), 57 * v.s, kLvWell, 0);
    v.dl->AddCircle(lv_p(v, 306.4f, 410.8f), 57 * v.s, kLvWellEdge, 0, 2.4f * v.s);
    lv_gshape(v, "M293.4 359.8 H319.4 C322.9 359.8 324.4 361.5 324.4 365 V392.8 H352.4 C355.9 392.8 357.4 394.5 357.4 "
                 "398 V423.6 C357.4 427 355.9 428.8 352.4 428.8 H324.4 V456.6 C324.4 460 322.9 461.8 319.4 461.8 H293.4 "
                 "C289.9 461.8 288.4 460 288.4 456.6 V428.8 H260.4 C256.9 428.8 255.4 427 255.4 423.6 V398 C255.4 394.5 "
                 "256.9 392.8 260.4 392.8 H288.4 V365 C288.4 361.5 289.9 359.8 293.4 359.8 Z", kLgBumper, kLvEdge, 2.6f);
    if (on(SDL_GAMEPAD_BUTTON_DPAD_UP)) lv_grect(v, 288.4f, 359.8f, 36, 33, 5, kLgBumper, kLvEdge, 2.6f, true);
    if (on(SDL_GAMEPAD_BUTTON_DPAD_DOWN)) lv_grect(v, 288.4f, 428.8f, 36, 33, 5, kLgBumper, kLvEdge, 2.6f, true);
    if (on(SDL_GAMEPAD_BUTTON_DPAD_LEFT)) lv_grect(v, 255.4f, 392.8f, 33, 36, 5, kLgBumper, kLvEdge, 2.6f, true);
    if (on(SDL_GAMEPAD_BUTTON_DPAD_RIGHT)) lv_grect(v, 324.4f, 392.8f, 33, 36, 5, kLgBumper, kLvEdge, 2.6f, true);
    static const struct { int b; float x, y; const char *d; } face[] = {
        {SDL_GAMEPAD_BUTTON_NORTH, 582.2f, 249, "M572.2 238 L582.2 250.5 L592.2 238 M582.2 250.5 V261"},
        {SDL_GAMEPAD_BUTTON_EAST, 630.5f, 296.5f, "M623 285.5 V307.5 H631 C641 307.5 641 296 631 296 H623 M631 296 C639.5 296 639.5 285.5 631 285.5 H623"},
        {SDL_GAMEPAD_BUTTON_SOUTH, 583, 343, "M572.5 354 L583 331.5 L593.5 354 M576.5 346.5 H589.5"},
        {SDL_GAMEPAD_BUTTON_WEST, 535.4f, 295.5f, "M526.4 284.5 L544.4 306.5 M544.4 284.5 L526.4 306.5"}};
    for (auto &k : face) {
        bool o = on(k.b);
        lv_gcircle(v, k.x, k.y, 25, kLgBtn, kLvEdge, 2.8f, o);
        lv_line(v, k.d, o ? IM_COL32_WHITE : kLvGlyph, 3);
    }
}
// The DualSense-style, drawn again over a front photo's measures (owner 2026-12-10: overlay-menu/assets/controllers/
// gamepad-dualsense-nuevo.svg): in the photo's units, 1200 wide, the controller's middle at x 600; the left half's parts
// mirrored for the right. No maker's mark: a plain button in its place. DS_X / DS_Y: where a point lands on the stage.
#define DS_K 0.52f
#define DS_X(x) (500 + ((x) - 600) * DS_K)
#define DS_Y(y) (200 + ((y) - 295) * DS_K)
template <class On> static void lv_dualsense(LView v, On on) {
    lv_halo(v, 500, 200, 210, 125);
    v.ox += 500 * v.s, v.oy += 200 * v.s, v.s *= DS_K, v.tx = -600, v.ty = -295, v.lw = 1 / DS_K;
    for (int m = 0; m < 2; m++) {
        lv_half(v, 600, "M354 112 C355 92 360 74 370 65 C380 57 404 54 418 56 C428 58 432 66 433 76 L435 108 Z", m, kLgTrigger,
                kLvEdgeDim, 3, on(m ? PADB_RTRIGGER : PADB_LTRIGGER));
        lv_half(v, 600, "M344 124 L347 109 C364 97 398 89 424 89.5 C431 90 434 93 434.5 98 L436 112 Z", m, kLgBumper, kLvEdge, 3,
                on(m ? SDL_GAMEPAD_BUTTON_RIGHT_SHOULDER : SDL_GAMEPAD_BUTTON_LEFT_SHOULDER));
    }
    // the middle piece (its sides go under the panels)
    lv_gshape(v, "M455 108 C500 92 700 92 745 108 L800 240 L884 530 L853 534.8 C848.5 535.5 845.5 534.5 844 530 "
                 "C836 505 818 462 797 421 C784 394 764 376.5 738 376.5 C722 376.5 716 380 696 380 L504 380 "
                 "C484 380 478 376.5 462 376.5 C436 376.5 416 394 403 421 C382 462 364 505 356 530 "
                 "C354.5 534.5 351.5 535.5 347 534.8 L316 530 L400 240 Z", kLgDsCore, kLvEdge, 3);
    for (int m = 0; m < 2; m++)
        lv_half(v, 600, "M332 124 C362 114 398 107 432 104 C450 103 457 108 460 122 L476 196 C479 214 477 228 466 243 "
                   "C450 264 434 280 420 303 C402 333 386 364 372 397 C356 435 342 478 333 508 C329 522 324 530 314 530 "
                   "C303 530 292 519 284 508 C270 487 262 443 262 403 C262 350 274 292 289 235 C300 193 314 160 332 124 Z",
                m, kLgDsPanel, kLvEdge, 3);
    const ImU32 light = IM_COL32(0x6f, 0x93, 0xe6, 191);  // (the light by the touchpad)
    lv_line(v, "M464 114 L480.5 203 C481.5 209 482.5 215 484 220", light, 3);
    lv_line(v, "M736 114 L719.5 203 C718.5 209 717.5 215 716 220", light, 3);
    lv_gshape(v, "M469 112 C469 106 473 103 480 102 C540 92 660 92 720 102 C727 103 731 106 731 112 L713 222 "
                 "C710 235 703 240 690 240 L510 240 C497 240 490 235 487 222 Z", kLgDsPad, kLvEdge, 3, on(SDL_GAMEPAD_BUTTON_TOUCHPAD));
    lv_grect(v, 433, 128.5f, 18.5f, 31, 9.25f, kLgBtn, kLvEdge, 2.5f, on(SDL_GAMEPAD_BUTTON_BACK), -9, 442.25f, 144);
    lv_grect(v, 748.5f, 128.5f, 18.5f, 31, 9.25f, kLgBtn, kLvEdge, 2.5f, on(SDL_GAMEPAD_BUTTON_START), 9, 757.75f, 144);
    // the d-pad: one key turned four ways, with its arrow
    static const struct { int b; float ca, sa; } dp[] = {{SDL_GAMEPAD_BUTTON_DPAD_UP, 1, 0}, {SDL_GAMEPAD_BUTTON_DPAD_RIGHT, 0, 1},
                                                         {SDL_GAMEPAD_BUTTON_DPAD_DOWN, -1, 0}, {SDL_GAMEPAD_BUTTON_DPAD_LEFT, 0, -1}};
    for (auto &k : dp) {
        ImVec2 c = lv_p(v, 389.5f, 217.5f);
        auto turn = [&](std::vector<ImVec2> &p) {
            for (ImVec2 &q : p) { float x = q.x - c.x, y = q.y - c.y; q = ImVec2(c.x + x * k.ca - y * k.sa, c.y + x * k.sa + y * k.ca); }
        };
        bool o = on(k.b);
        for (LSub &sp : lv_path(v, "M379 160.5 H400 C407 160.5 410 164 409.6 171 L408.5 186 C408 190 407 192 404 195 L393.5 206.5 "
                                   "C391 209 388 209 385.5 206.5 L375 195 C372 192 371 190 370.5 186 L369.4 171 C369 164 372 160.5 379 160.5 Z"))
            turn(sp.pts), lv_part(v, sp.pts, kLgBtn, kLvEdge, 2.6f, o);
        for (LSub &sp : lv_path(v, "M389.5 173 L394.5 179.5 H384.5 Z"))
            turn(sp.pts), v.dl->AddConvexPolyFilled(sp.pts.data(), (int)sp.pts.size(), o ? IM_COL32_WHITE : kLvGlyph);
    }
    static const struct { int b; float x, y; const char *d; } face[] = {  // (null: the circle)
        {SDL_GAMEPAD_BUTTON_NORTH, 810, 167, "M810 154.5 L822 175.5 H798 Z"}, {SDL_GAMEPAD_BUTTON_EAST, 860, 217, nullptr},
        {SDL_GAMEPAD_BUTTON_SOUTH, 810, 267, "M800 257 L820 277 M820 257 L800 277"},
        {SDL_GAMEPAD_BUTTON_WEST, 760.5f, 217, "M750 206.5 H771 V227.5 H750 Z"}};
    for (auto &k : face) {
        bool o = on(k.b);
        ImU32 col = o ? IM_COL32_WHITE : kLvGlyph;
        lv_gcircle(v, k.x, k.y, 22, kLgBtn, kLvEdge, 2.8f, o);
        if (k.d) lv_line(v, k.d, col, 2.6f);
        else v.dl->AddCircle(lv_p(v, k.x, k.y), 11.5f * v.s, col, 0, 2.6f * v.s);
    }
    for (int m = 0; m < 2; m++) {
        bool o = on(m ? LP_RSTICK : LP_LSTICK) || on(m ? SDL_GAMEPAD_BUTTON_RIGHT_STICK : SDL_GAMEPAD_BUTTON_LEFT_STICK);
        float x = m ? 708 : 492;
        lv_stick(v, x, 310, 47, 38, o);
        v.dl->AddCircle(lv_p(v, x, 310), 25 * v.s, o ? kLvAccStroke : kLvWellEdge, 0, 2 * v.s);  // (the cap's hollow)
    }
    for (int i = 0; i < 9; i++)  // (the speaker's holes: five over four)
        v.dl->AddCircleFilled(lv_p(v, i < 5 ? 575 + 12.5f * i : 581 + 12.5f * (i - 5), i < 5 ? 260 : 271), 2.6f * v.s, kLvWellEdge);
    lv_gcircle(v, 600, 308, 17, kLgBtn, kLvEdge, 2.8f, on(SDL_GAMEPAD_BUTTON_GUIDE));
    lv_grect(v, 583, 341, 34, 9, 4.5f, kLgBtn, kLvEdge, 2.2f, on(SDL_GAMEPAD_BUTTON_MISC1));
}
// The Legion Go 2 (owner 2026-12-16, overlay-menu/assets/controllers/gamepad-legiongo2-nuevo.svg, drawn from its photos):
// the handheld whole, its controllers on the sides of the screen, in the drawing's units, its middle at (598.5, 340).
// Its buttons are the Xbox ones (Steam's controller); the back buttons and the touchpad aren't the game's.
#define LG_K 0.31f
#define LG_X(x) (500 + ((x) - 598.5f) * LG_K)
#define LG_Y(y) (200 + ((y) - 340) * LG_K)
static const LGrad kLgLgBumper = {IM_COL32(0x3a, 0x40, 0x4e, 255), 0, IM_COL32(0x1d, 0x20, 0x28, 255), 0};
static const LGrad kLgLgBtn = {IM_COL32(0x2a, 0x2f, 0x3a, 255), 0, IM_COL32(0x15, 0x18, 0x1e, 255), 0};
template <class On> static void lv_legion(LView v, On on) {
    lv_halo(v, 500, 200, 200, 105);
    v.ox += 500 * v.s, v.oy += 200 * v.s, v.s *= LG_K, v.tx = -598.5f, v.ty = -340, v.lw = 1 / LG_K;
    lv_gshape(v, "M46 106 C50 74 70 56 96 48 L142 34 C154 31 161 36 163 46 L170 76 Z", kLgTrigger, kLvEdgeDim, 2.6f, on(PADB_LTRIGGER));
    lv_gshape(v, "M1151 106 C1147 74 1127 56 1101 48 L1055 34 C1043 31 1036 36 1034 46 L1027 76 Z", kLgTrigger, kLvEdgeDim, 2.6f,
              on(PADB_RTRIGGER));
    lv_gshape(v, "M30 138 C38 108 54 92 80 84 L162 60 C173 57 180 62 181 72 L182 96 L60 150 Z", kLgLgBumper, kLvEdge, 2.6f,
              on(SDL_GAMEPAD_BUTTON_LEFT_SHOULDER));
    lv_gshape(v, "M1167 138 C1159 108 1143 92 1117 84 L1035 60 C1024 57 1017 62 1016 72 L1015 96 L1137 150 Z", kLgLgBumper, kLvEdge,
              2.6f, on(SDL_GAMEPAD_BUTTON_RIGHT_SHOULDER));
    lv_grect(v, 1178, 228, 10, 79, 3, kLgLgBtn, kLvEdge, 2);  // (the right controller's side buttons)
    lv_grect(v, 1178, 329, 10, 79, 3, kLgLgBtn, kLvEdge, 2);
    lv_gshape(v, "M181 78 C181 72 176 70 169 72 L68 100 C44 107 34 122 27 142 C15 168 10 190 10 216 V420 C11 480 22 538 54 580 "
                 "C64 593 76 600 90 606 L181 644 Z", kLgDsPanel, kLvEdge, 3.2f);
    lv_gshape(v, "M1016 78 C1016 72 1021 70 1028 72 L1129 100 C1153 107 1163 122 1170 142 C1182 168 1187 190 1187 216 V420 "
                 "C1186 480 1175 538 1143 580 C1133 593 1121 600 1107 606 L1016 644 Z", kLgDsPanel, kLvEdge, 3.2f);
    lv_grect(v, 183, 79, 831, 566, 4, kLgTrigger, kLvEdge, 2.8f);  // (the screen's frame, its bezel, the screen)
    lv_grect(v, 195, 87, 807, 548, 4, kLgDsCore, kLvEdgeDim, 2);
    v.dl->AddRectFilled(lv_p(v, 215, 106), lv_p(v, 982, 603), IM_COL32(0x0a, 0x0c, 0x10, 255), 2 * v.s);
    v.dl->AddRect(lv_p(v, 215, 106), lv_p(v, 982, 603), kLvWellEdge, 2 * v.s, 0, 2 * v.s);
    for (int m = 0; m < 2; m++) {
        bool o = on(m ? LP_RSTICK : LP_LSTICK) || on(m ? SDL_GAMEPAD_BUTTON_RIGHT_STICK : SDL_GAMEPAD_BUTTON_LEFT_STICK);
        float x = m ? 1084 : 79, y = m ? 328.5f : 203;
        lv_stick(v, x, y, 48, 34, o);
        v.dl->AddCircle(lv_p(v, x, y), 24 * v.s, o ? kLvAccStroke : kLvWellEdge, 0, 2 * v.s);  // (the cap's hollow)
    }
    // the d-pad: one cross in its dish, the arm used lit
    v.dl->AddCircleFilled(lv_p(v, 118.5f, 324.5f), 54 * v.s, kLvWell, 0);
    v.dl->AddCircle(lv_p(v, 118.5f, 324.5f), 54 * v.s, kLvWellEdge, 0, 2.4f * v.s);
    lv_gshape(v, "M108.5 276.5 H128.5 Q133.5 276.5 133.5 281.5 V309.5 H161.5 Q166.5 309.5 166.5 314.5 V334.5 Q166.5 339.5 161.5 "
                 "339.5 H133.5 V367.5 Q133.5 372.5 128.5 372.5 H108.5 Q103.5 372.5 103.5 367.5 V339.5 H75.5 Q70.5 339.5 70.5 "
                 "334.5 V314.5 Q70.5 309.5 75.5 309.5 H103.5 V281.5 Q103.5 276.5 108.5 276.5 Z", kLgLgBumper, kLvEdge, 2.8f);
    if (on(SDL_GAMEPAD_BUTTON_DPAD_UP)) lv_grect(v, 103.5f, 276.5f, 30, 33, 5, kLgLgBumper, kLvEdge, 2.8f, true);
    if (on(SDL_GAMEPAD_BUTTON_DPAD_DOWN)) lv_grect(v, 103.5f, 339.5f, 30, 33, 5, kLgLgBumper, kLvEdge, 2.8f, true);
    if (on(SDL_GAMEPAD_BUTTON_DPAD_LEFT)) lv_grect(v, 70.5f, 309.5f, 33, 30, 5, kLgLgBumper, kLvEdge, 2.8f, true);
    if (on(SDL_GAMEPAD_BUTTON_DPAD_RIGHT)) lv_grect(v, 133.5f, 309.5f, 33, 30, 5, kLgLgBumper, kLvEdge, 2.8f, true);
    // the small turned buttons by the screen: its own one and View on the left, the quick menu and Menu on the right
    bool gd = on(SDL_GAMEPAD_BUTTON_GUIDE), vw = on(SDL_GAMEPAD_BUTTON_BACK), qa = on(SDL_GAMEPAD_BUTTON_MISC1),
         mn = on(SDL_GAMEPAD_BUTTON_START);
    lv_grect(v, 140, 123.5f, 36, 13, 6.5f, kLgLgBtn, kLvEdge, 2.2f, gd, 45, 158, 130);
    lv_grect(v, 140, 165.5f, 36, 13, 6.5f, kLgLgBtn, kLvEdge, 2.2f, vw, 45, 158, 172);
    lv_grect(v, 1023.5f, 128, 36, 13, 6.5f, kLgLgBtn, kLvEdge, 2.2f, qa, -45, 1041.5f, 134.5f);
    lv_grect(v, 1023.5f, 170.5f, 36, 13, 6.5f, kLgLgBtn, kLvEdge, 2.2f, mn, -45, 1041.5f, 177);
    lv_line(v, "M126 159.5 H134 M126 159.5 V166 H130 M132 163 H141 V169.5 H132 Z", vw ? IM_COL32_WHITE : kLvGlyph, 1.7f);
    lv_line(v, "M1060 162.5 H1072 M1060 167 H1072 M1060 171.5 H1072", mn ? IM_COL32_WHITE : kLvGlyph, 1.8f);
    for (float x : {1061.f, 1066.f, 1071.f}) v.dl->AddCircleFilled(lv_p(v, x, 126), 1.9f * v.s, qa ? IM_COL32_WHITE : kLvGlyph);
    lv_grect(v, 101.5f, 422, 34, 13, 6.5f, kLgLgBtn, kLvEdge, 2.2f);  // (two more buttons under the d-pad, and the touchpad)
    lv_grect(v, 101.5f, 474.5f, 34, 13, 6.5f, kLgLgBtn, kLvEdge, 2.2f);
    lv_grect(v, 1034, 392, 99, 100, 5, kLgTrigger, kLvEdge, 2.4f);
    static const struct { int b; float x, y; const char *d; } face[] = {
        {SDL_GAMEPAD_BUTTON_NORTH, 1123, 172, "M1116.35 164.3 L1123 172.7 L1129.65 164.3 M1123 172.7 V180.05"},
        {SDL_GAMEPAD_BUTTON_WEST, 1087.5f, 208.5f, "M1081.55 200.8 L1093.45 216.2 M1093.45 200.8 L1081.55 216.2"},
        {SDL_GAMEPAD_BUTTON_EAST, 1157.5f, 208.5f, "M1152.6 200.8 V216.2 H1158.2 C1164.85 216.2 1164.85 208.15 1158.2 208.15 H1152.6 "
                                                   "M1158.2 208.15 C1163.8 208.15 1163.8 200.8 1158.2 200.8 H1152.6"},
        {SDL_GAMEPAD_BUTTON_SOUTH, 1123, 244.5f, "M1116.35 252.2 L1123 236.45 L1129.65 252.2 M1118.8 247.3 H1127.2"}};
    for (auto &k : face) {
        bool o = on(k.b);
        lv_gcircle(v, k.x, k.y, 19, kLgLgBtn, kLvEdge, 2.8f, o);
        lv_line(v, k.d, o ? IM_COL32_WHITE : kLvGlyph, 2.4f);
    }
}
// The Steam Deck (overlay-menu/assets/controllers/gamepad-steamdeck-nuevo.svg, drawn from its photo): whole, as the Legion
// Go 2, in the drawing's units, its middle at (598, 228). Its buttons are the Xbox ones too; the touchpads aren't the game's.
#define DK_K 0.31f
#define DK_X(x) (500 + ((x) - 598) * DK_K)
#define DK_Y(y) (200 + ((y) - 228) * DK_K)
template <class On> static void lv_deck(LView v, On on) {
    lv_halo(v, 500, 200, 200, 100);
    v.ox += 500 * v.s, v.oy += 200 * v.s, v.s *= DK_K, v.tx = -598, v.ty = -228, v.lw = 1 / DK_K;
    for (int m = 0; m < 2; m++) {
        lv_half(v, 598, "M46 44 C50 0 84 -28 136 -30 H204 C217 -30 224 -23 226 -11 L231 18 Z", m, kLgTrigger, kLvEdgeDim, 2.6f,
                on(m ? PADB_RTRIGGER : PADB_LTRIGGER));
        lv_half(v, 598, "M32 58 C46 20 78 0 126 0 H236 C244 0 248 4 249 10 L252 36 H40 Z", m, kLgLgBumper, kLvEdge, 2.6f,
                on(m ? SDL_GAMEPAD_BUTTON_RIGHT_SHOULDER : SDL_GAMEPAD_BUTTON_LEFT_SHOULDER));
    }
    lv_gshape(v, "M598 17 L112 17 C50 17 13 52 13 112 L13 280 C14 350 20 400 44 434 C68 468 118 485 190 485 L598 485 L1006 485 "
                 "C1078 485 1128 468 1152 434 C1176 400 1182 350 1183 280 L1183 112 C1183 52 1146 17 1084 17 L598 17 Z",
              kLgDsPanel, kLvEdge, 3.2f);
    for (int m = 0; m < 2; m++)  // (the grips)
        lv_half(v, 598, "M13 177 H58 C70 177 76 184 76 196 V276 C76 300 82 312 94 328 L176 446 C184 458 189 470 191 485 C118 485 "
                        "68 468 44 434 C20 400 14 350 13 280 Z", m, kLgDsCore, kLvEdge, 2.4f);
    lv_grect(v, 252, 35, 692, 423, 5, kLgDsCore, kLvEdgeDim, 2.4f);  // (the screen's frame, the screen)
    v.dl->AddRectFilled(lv_p(v, 296, 61), lv_p(v, 900, 434), IM_COL32(0x0a, 0x0c, 0x10, 255), 2 * v.s);
    v.dl->AddRect(lv_p(v, 296, 61), lv_p(v, 900, 434), kLvWellEdge, 2 * v.s, 0, 2 * v.s);
    lv_gshape(v, "M65 44 H90 Q95 44 95 49 V71.5 H117.5 Q122.5 71.5 122.5 76.5 V101.5 Q122.5 106.5 117.5 106.5 H95 V129 Q95 134 90 "
                 "134 H65 Q60 134 60 129 V106.5 H37.5 Q32.5 106.5 32.5 101.5 V76.5 Q32.5 71.5 37.5 71.5 H60 V49 Q60 44 65 44 Z",
              kLgLgBumper, kLvEdge, 2.8f);
    if (on(SDL_GAMEPAD_BUTTON_DPAD_UP)) lv_grect(v, 60, 44, 35, 27.5f, 5, kLgLgBumper, kLvEdge, 2.8f, true);
    if (on(SDL_GAMEPAD_BUTTON_DPAD_DOWN)) lv_grect(v, 60, 106.5f, 35, 27.5f, 5, kLgLgBumper, kLvEdge, 2.8f, true);
    if (on(SDL_GAMEPAD_BUTTON_DPAD_LEFT)) lv_grect(v, 32.5f, 71.5f, 27.5f, 35, 5, kLgLgBumper, kLvEdge, 2.8f, true);
    if (on(SDL_GAMEPAD_BUTTON_DPAD_RIGHT)) lv_grect(v, 95, 71.5f, 27.5f, 35, 5, kLgLgBumper, kLvEdge, 2.8f, true);
    for (int m = 0; m < 2; m++) {
        bool o = on(m ? LP_RSTICK : LP_LSTICK) || on(m ? SDL_GAMEPAD_BUTTON_RIGHT_STICK : SDL_GAMEPAD_BUTTON_LEFT_STICK);
        float x = m ? 1006 : 191;
        lv_stick(v, x, 105, 52, 34, o);
        v.dl->AddCircle(lv_p(v, x, 105), 25 * v.s, o ? kLvAccStroke : kLvWellEdge, 0, 2 * v.s);  // (the cap's hollow)
        lv_grect(v, m ? 952 : 113.5f, 176, 131, 130, 10, kLgTrigger, kLvEdge, 2.4f);  // (the touchpad)
        for (int r = 0; r < 3; r++)  // (the speaker's slots: four over two rows of three)
            for (int k = 0; k < (r ? 3 : 4); k++) {
                float a = m ? 954 + 18.f * k : 230 - 18.f * k, y = 381 + 13.f * r;
                v.dl->AddLine(lv_p(v, a, y), lv_p(v, a + 12, y), kLvWellEdge, 4.5f * v.s);
            }
    }
    bool vw = on(SDL_GAMEPAD_BUTTON_BACK), mn = on(SDL_GAMEPAD_BUTTON_START), qa = on(SDL_GAMEPAD_BUTTON_MISC1);
    lv_grect(v, 124, 32, 38, 18, 9, kLgLgBtn, kLvEdge, 2.2f, vw);
    lv_line(v, "M137 37.5 H149 V44.5 H137 Z", vw ? IM_COL32_WHITE : kLvGlyph, 1.8f);
    lv_grect(v, 1035, 32, 38, 18, 9, kLgLgBtn, kLvEdge, 2.2f, mn);
    lv_line(v, "M1047.5 37 H1060.5 M1047.5 41 H1060.5 M1047.5 45 H1060.5", mn ? IM_COL32_WHITE : kLvGlyph, 1.7f);
    lv_grect(v, 177, 328, 67, 28, 14, kLgLgBtn, kLvEdge, 2.4f, on(SDL_GAMEPAD_BUTTON_GUIDE));
    lv_grect(v, 953, 328, 67, 28, 14, kLgLgBtn, kLvEdge, 2.4f, qa);
    for (float x : {970.5f, 986.5f, 1002.5f}) v.dl->AddCircleFilled(lv_p(v, x, 342), 3.4f * v.s, qa ? IM_COL32_WHITE : kLvGlyph);
    static const struct { int b; float x, y; const char *d; } face[] = {
        {SDL_GAMEPAD_BUTTON_NORTH, 1120, 54.5f, "M1113.73 47.24 L1120 55.16 L1126.27 47.24 M1120 55.16 V62.09"},
        {SDL_GAMEPAD_BUTTON_WEST, 1085.5f, 89.5f, "M1079.89 82.24 L1091.11 96.76 M1091.11 82.24 L1079.89 96.76"},
        {SDL_GAMEPAD_BUTTON_EAST, 1154.5f, 89.5f, "M1149.88 82.24 V96.76 H1155.16 C1161.43 96.76 1161.43 89.17 1155.16 89.17 H1149.88 "
                                                  "M1155.16 89.17 C1160.44 89.17 1160.44 82.24 1155.16 82.24 H1149.88"},
        {SDL_GAMEPAD_BUTTON_SOUTH, 1120, 124, "M1113.73 131.26 L1120 116.41 L1126.27 131.26 M1116.04 126.64 H1123.96"}};
    for (auto &k : face) {
        bool o = on(k.b);
        lv_gcircle(v, k.x, k.y, 18, kLgLgBtn, kLvEdge, 2.8f, o);
        lv_line(v, k.d, o ? IM_COL32_WHITE : kLvGlyph, 2.4f);
    }
}
// The Joy-Con pair detached and upright, drawn over a front photo's measures as the others (owner 2026-12-10:
// gamepad-joycon-nuevo.svg): in the photo's units, each Joy-Con with its own place on the stage (the photo has them further
// apart); the left one's body, rail and shoulders mirrored (about x 499.5) for the right.
// (214, its middle: the shoulders stay under the line that goes from + to its card)
#define JC_K 0.42f
#define JC_XL(x) (466 + ((x) - 313) * JC_K)
#define JC_XR(x) (534 + ((x) - 686) * JC_K)
#define JC_Y(y) (214 + ((y) - 315) * JC_K)
template <class On> static void lv_joycon(LView v0, On on) {
    lv_halo(v0, 500, 200, 190, 135);
    for (int m = 0; m < 2; m++) {
        LView v = v0;
        v.ox += (m ? 534 : 466) * v.s, v.oy += 214 * v.s, v.s *= JC_K, v.tx = m ? -686 : -313, v.ty = -315, v.lw = 1 / JC_K;
        lv_half(v, 499.5f, "M133 64 C140 10 180 -27 236 -28 L256 -28 C264 -28 268 -24 268 -16 L268 20 L133 90 Z", m, kLgTrigger,
                kLvEdgeDim, 3.4f, on(m ? PADB_RTRIGGER : PADB_LTRIGGER));
        lv_half(v, 499.5f, "M118 104 C120 40 165 0 228 -1 L274 -1 C281 -1 284 3 284 9 L284 30 L118 124 Z", m, kLgBumper, kLvEdge, 3.4f,
                on(m ? SDL_GAMEPAD_BUTTON_RIGHT_SHOULDER : SDL_GAMEPAD_BUTTON_LEFT_SHOULDER));
        // the rail with its two buttons (nothing in the game: never lit), the body
        lv_grect(v, m ? 661 : 306, 34, 32, 563, 9, kLgDsCore, kLvEdgeDim, 3);
        for (float y : {130.f, 372.f}) lv_grect(v, m ? 654 : 334, y, 11, 82, 5, kLgBtn, kLvEdge, 2.6f);
        lv_half(v, 499.5f, "M313 14 L313 617 L236 617 C168 617 115 566 115 494 L115 122 C115 60 160 14 222 14 Z", m, kLgDsPanel,
                kLvEdge, 3.6f);
        bool st = on(m ? LP_RSTICK : LP_LSTICK) || on(m ? SDL_GAMEPAD_BUTTON_RIGHT_STICK : SDL_GAMEPAD_BUTTON_LEFT_STICK);
        float sx = m ? 777 : 220, sy = m ? 332 : 165;
        lv_stick(v, sx, sy, 48, 38, st);
        v.dl->AddCircle(lv_p(v, sx, sy), 25 * v.s, st ? kLvAccStroke : kLvWellEdge, 0, 2.4f * v.s);  // (the cap's hollow)
        struct Key { int b; float x, y; const char *d; bool fill; };
        static const Key left[] = {
            {SDL_GAMEPAD_BUTTON_DPAD_UP, 220, 288, "M220 280 L228.5 294 H211.5 Z", true},
            {SDL_GAMEPAD_BUTTON_DPAD_RIGHT, 268, 333, "M276 333 L262 341.5 V324.5 Z", true},
            {SDL_GAMEPAD_BUTTON_DPAD_DOWN, 220, 379, "M220 387 L211.5 373 H228.5 Z", true},
            {SDL_GAMEPAD_BUTTON_DPAD_LEFT, 172, 333, "M164 333 L178 324.5 V341.5 Z", true}};
        static const Key right[] = {
            {SDL_GAMEPAD_BUTTON_NORTH, 777, 120, "M769 110.5 L785 129.5 M785 110.5 L769 129.5", false},
            {SDL_GAMEPAD_BUTTON_EAST, 824.5f, 165.5f, "M815.5 175 L824.5 155.5 L833.5 175 M819 168.5 H830", false},
            {SDL_GAMEPAD_BUTTON_SOUTH, 777, 211.5f, "M770.5 202 V221 H777.5 C786 221 786 211 777.5 211 H770.5 M777.5 211 C785 211 785 202 777.5 202 H770.5", false},
            {SDL_GAMEPAD_BUTTON_WEST, 729.5f, 165.5f, "M721 156 L729.5 167 L738 156 M729.5 167 V175.5", false}};
        for (const Key &k : m ? right : left) {
            bool o = on(k.b);
            ImU32 col = o ? IM_COL32_WHITE : kLvGlyph;
            lv_gcircle(v, k.x, k.y, 22.5f, kLgBtn, kLvEdge, 3, o);
            if (!k.fill) lv_line(v, k.d, col, 3);
            else for (const LSub &sp : lv_path(v, k.d)) v.dl->AddConvexPolyFilled(sp.pts.data(), (int)sp.pts.size(), col);
        }
        if (!m) {
            lv_grect(v, 263, 66, 36, 12, 3, kLgBtn, kLvEdge, 2.6f, on(SDL_GAMEPAD_BUTTON_BACK));
            bool cap = on(SDL_GAMEPAD_BUTTON_MISC1);
            lv_grect(v, 235, 429, 36, 36, 6, kLgBtn, kLvEdge, 2.8f, cap);
            v.dl->AddCircle(lv_p(v, 253, 447), 9.5f * v.s, cap ? IM_COL32_WHITE : kLvGlyph, 0, 2.6f * v.s);
        } else {
            lv_gshape(v, "M711 56 H721 V67 H732 V77 H721 V88 H711 V77 H700 V67 H711 Z", kLgBtn, kLvEdge, 2.6f, on(SDL_GAMEPAD_BUTTON_START));
            bool home = on(SDL_GAMEPAD_BUTTON_GUIDE);
            lv_gcircle(v, 744, 448, 23, kLgBtn, kLvEdge, 2.8f, home);
            lv_line(v, "M732 448.5 L744 437.5 L756 448.5 M735.5 446 V458 H752.5 V446", home ? IM_COL32_WHITE : kLvGlyph, 2.8f);
        }
    }
}

// The keyboard and mouse (owner 2026-12-11: overlay-menu/keyboard-mockup-3.html): the whole main block with the names of the
// keys the cards use, the others plain; a used key that isn't in the block (number pad, arrows, F keys...) below it, in its
// group's own shape; the mouse beside those. In the mockup's units (a 1920 x 1080 picture).
#define KB_K 0.62833f
#define KB_X(x) (((x) - 164) * KB_K)
#define KB_Y(y) (((y) - 248.5f) * KB_K)
enum { KB_PITCH = 39 };
struct LKeyDef { int sc; float w; };  // (w: in keys; a row is 15)
static const std::vector<LKeyDef> k_lrows[5] = {
    {{SDL_SCANCODE_ESCAPE, 1}, {SDL_SCANCODE_1, 1}, {SDL_SCANCODE_2, 1}, {SDL_SCANCODE_3, 1}, {SDL_SCANCODE_4, 1}, {SDL_SCANCODE_5, 1},
     {SDL_SCANCODE_6, 1}, {SDL_SCANCODE_7, 1}, {SDL_SCANCODE_8, 1}, {SDL_SCANCODE_9, 1}, {SDL_SCANCODE_0, 1}, {SDL_SCANCODE_MINUS, 1},
     {SDL_SCANCODE_EQUALS, 1}, {SDL_SCANCODE_BACKSPACE, 2}},
    {{SDL_SCANCODE_TAB, 1.5f}, {SDL_SCANCODE_Q, 1}, {SDL_SCANCODE_W, 1}, {SDL_SCANCODE_E, 1}, {SDL_SCANCODE_R, 1}, {SDL_SCANCODE_T, 1},
     {SDL_SCANCODE_Y, 1}, {SDL_SCANCODE_U, 1}, {SDL_SCANCODE_I, 1}, {SDL_SCANCODE_O, 1}, {SDL_SCANCODE_P, 1},
     {SDL_SCANCODE_LEFTBRACKET, 1}, {SDL_SCANCODE_RIGHTBRACKET, 1}, {SDL_SCANCODE_BACKSLASH, 1.5f}},
    {{SDL_SCANCODE_CAPSLOCK, 1.75f}, {SDL_SCANCODE_A, 1}, {SDL_SCANCODE_S, 1}, {SDL_SCANCODE_D, 1}, {SDL_SCANCODE_F, 1},
     {SDL_SCANCODE_G, 1}, {SDL_SCANCODE_H, 1}, {SDL_SCANCODE_J, 1}, {SDL_SCANCODE_K, 1}, {SDL_SCANCODE_L, 1},
     {SDL_SCANCODE_SEMICOLON, 1}, {SDL_SCANCODE_APOSTROPHE, 1}, {SDL_SCANCODE_RETURN, 2.25f}},
    {{SDL_SCANCODE_LSHIFT, 2.25f}, {SDL_SCANCODE_Z, 1}, {SDL_SCANCODE_X, 1}, {SDL_SCANCODE_C, 1}, {SDL_SCANCODE_V, 1},
     {SDL_SCANCODE_B, 1}, {SDL_SCANCODE_N, 1}, {SDL_SCANCODE_M, 1}, {SDL_SCANCODE_COMMA, 1}, {SDL_SCANCODE_PERIOD, 1},
     {SDL_SCANCODE_SLASH, 1}, {SDL_SCANCODE_RSHIFT, 2.75f}},
    {{SDL_SCANCODE_LCTRL, 1.25f}, {SDL_SCANCODE_LGUI, 1.25f}, {SDL_SCANCODE_LALT, 1.25f}, {SDL_SCANCODE_SPACE, 6.25f},
     {SDL_SCANCODE_RALT, 1.25f}, {0, 1.25f}, {SDL_SCANCODE_APPLICATION, 1.25f}, {SDL_SCANCODE_RCTRL, 1.25f}}};  // (0: Fn)
// the keys in their places, the loose ones (below the block) only when used
struct LKey { int sc; float x, y, w, h; bool loose, used; };
static bool lv_is_numpad(int sc) { return (sc >= SDL_SCANCODE_NUMLOCKCLEAR && sc <= SDL_SCANCODE_KP_PERIOD) || sc == SDL_SCANCODE_KP_EQUALS; }
static bool lv_is_arrow(int sc) { return sc >= SDL_SCANCODE_RIGHT && sc <= SDL_SCANCODE_UP; }
template <class Used> static std::vector<LKey> lv_keys(const Used &used, ImVec2 *num_label) {
    std::vector<LKey> out;
    bool block[SDL_SCANCODE_COUNT] = {};
    for (int j = 0; j < 5; j++) {
        float x = 668;
        for (const LKeyDef &k : k_lrows[j]) {
            out.push_back({k.sc, x, 353.0f + j * KB_PITCH, k.w * KB_PITCH - 3, KB_PITCH - 3, false, k.sc && used(LK_BASE + k.sc)});
            if (k.sc) block[k.sc] = true;
            x += k.w * KB_PITCH;
        }
    }
    // the groups: the number pad, the arrows, the rest (in lines of four); each cut to the cells it uses
    struct Cell { int sc; float x, y; };
    std::vector<Cell> g[3];
    for (int sc = 1; sc < SDL_SCANCODE_COUNT; sc++) {
        if (block[sc] || !used(LK_BASE + sc)) continue;
        if (lv_is_numpad(sc)) {
            float x = 3, y = 4;  // (=, anything else)
            if (sc == SDL_SCANCODE_KP_0) x = 0;
            else if (sc >= SDL_SCANCODE_KP_1 && sc <= SDL_SCANCODE_KP_9) x = (float)((sc - SDL_SCANCODE_KP_1) % 3), y = 3.0f - (sc - SDL_SCANCODE_KP_1) / 3;
            else if (sc >= SDL_SCANCODE_NUMLOCKCLEAR && sc <= SDL_SCANCODE_KP_MINUS) x = (float)(sc - SDL_SCANCODE_NUMLOCKCLEAR), y = 0;
            else if (sc == SDL_SCANCODE_KP_PLUS) y = 1;
            else if (sc == SDL_SCANCODE_KP_ENTER) y = 3;
            else if (sc == SDL_SCANCODE_KP_PERIOD) x = 2;
            g[0].push_back({sc, x, y});
        } else if (lv_is_arrow(sc))
            g[1].push_back({sc, sc == SDL_SCANCODE_LEFT ? 0.0f : sc == SDL_SCANCODE_RIGHT ? 2.0f : 1.0f, sc == SDL_SCANCODE_UP ? 0.0f : 1.0f});
        else g[2].push_back({sc, (float)(g[2].size() % 4), (float)(g[2].size() / 4)});
    }
    float lo[3][2], hi[3][2], tot = 0, tall = 0;
    for (int i = 0; i < 3; i++) {
        lo[i][0] = lo[i][1] = 99, hi[i][0] = hi[i][1] = -1;
        for (const Cell &c : g[i]) {
            lo[i][0] = fminf(lo[i][0], c.x), lo[i][1] = fminf(lo[i][1], c.y);
            hi[i][0] = fmaxf(hi[i][0], c.x), hi[i][1] = fmaxf(hi[i][1], c.y);
        }
        if (g[i].empty()) continue;
        tot += (tot > 0 ? 34 : 0) + (hi[i][0] - lo[i][0] + 1) * KB_PITCH - 3;
        tall = fmaxf(tall, (hi[i][1] - lo[i][1] + 1) * KB_PITCH - 3);
    }
    // (the room: from the block's left to the mouse, between Walk's line and Aim's)
    float k = tot > 0 ? fminf(1, fminf(388 / tot, 150 / tall)) : 1, x = 862 - tot * k / 2;
    for (int i = 0; i < 3; i++) {
        if (g[i].empty()) continue;
        float w = ((hi[i][0] - lo[i][0] + 1) * KB_PITCH - 3) * k, h = ((hi[i][1] - lo[i][1] + 1) * KB_PITCH - 3) * k, y = 694 - h / 2;
        for (const Cell &c : g[i])
            out.push_back({c.sc, x + (c.x - lo[i][0]) * KB_PITCH * k, y + (c.y - lo[i][1]) * KB_PITCH * k, (KB_PITCH - 3) * k, (KB_PITCH - 3) * k, true, true});
        if (i == 0) *num_label = ImVec2(x + w / 2, y + h + 18);
        x += w + 34 * k;
    }
    return out;
}
// a key's name on the drawing: short ("Keypad 8": 8, its group says the rest)
static const char *lv_key_name(int sc) {
    switch (sc) {
    case SDL_SCANCODE_RETURN: case SDL_SCANCODE_KP_ENTER: return tr("Enter");
    case SDL_SCANCODE_ESCAPE: return "Esc";
    case SDL_SCANCODE_CAPSLOCK: return "Caps";
    case SDL_SCANCODE_LSHIFT: case SDL_SCANCODE_RSHIFT: return "Shift";
    case SDL_SCANCODE_LCTRL: case SDL_SCANCODE_RCTRL: return "Ctrl";
    case SDL_SCANCODE_LALT: case SDL_SCANCODE_RALT: return "Alt";
    case SDL_SCANCODE_LGUI: case SDL_SCANCODE_RGUI: return "Win";
    case SDL_SCANCODE_APPLICATION: return "Menu";
    case SDL_SCANCODE_DELETE: return "Del";
    case SDL_SCANCODE_INSERT: return "Ins";
    case SDL_SCANCODE_PAGEUP: return "PgUp";
    case SDL_SCANCODE_PAGEDOWN: return "PgDn";
    case SDL_SCANCODE_PRINTSCREEN: return "PrtSc";
    case SDL_SCANCODE_SCROLLLOCK: return "ScrLk";
    case SDL_SCANCODE_NUMLOCKCLEAR: return "NumLk";
    }
    const char *n = bind_key_label(sc);
    return !strncmp(n, "Keypad ", 7) ? n + 7 : n;
}
static const LGrad kLgKey = {IM_COL32(0x42, 0x4a, 0x5c, 255), 0, IM_COL32(0x27, 0x2c, 0x38, 255), 0};  // (a used one; a plain one)
static const LGrad kLgKeyIdle = {IM_COL32(0x1b, 0x1e, 0x26, 255), 0, IM_COL32(0x13, 0x15, 0x1b, 255), 0};
static const ImU32 kLvKeyEdge = IM_COL32(0xaa, 0xb3, 0xc5, 255), kLvKeyEdgeIdle = IM_COL32(0x3d, 0x44, 0x52, 255);
// text centred at a point, made smaller to fit `room`
static void lv_text(const LView &v, float x, float y, float size, float room, ImU32 col, const char *t, bool bold) {
    ImFont *f = ImGui::GetFont();
    float fs = size * v.s, w = f->CalcTextSizeA(fs, FLT_MAX, 0, t).x;
    if (w > room * v.s) fs *= room * v.s / w, w = room * v.s;
    ImVec2 c = lv_p(v, x, y);
    ov_text(v.dl, f, fs, ImVec2(c.x - w * 0.5f, c.y - fs * 0.5f), col, t, 0, bold);
}
static LView lv_kb_view(const LView &v) {
    LView k = v;
    k.s *= KB_K, k.tx = -164, k.ty = -248.5f, k.lw = 1 / KB_K;
    return k;
}
// (mouse_at: the mouse's place, in the mockup's units - below the block's right end, or beside it in player 2's window)
template <class On, class Used> static void lv_keyboard(LView v0, On on, Used used, const std::vector<LKey> &keys, ImVec2 num_label,
                                                        ImVec2 mouse_at = ImVec2(1162, 712)) {
    lv_halo(v0, 500, 195, 215, 130);
    LView v = lv_kb_view(v0);
    lv_grect(v, 655, 339, 609, 221, 15, kLgShell, kLvEdge, 2.8f);
    v.dl->AddRectFilled(lv_p(v, 662, 346), lv_p(v, 1257, 553), kLvWell, 10 * v.s);
    v.dl->AddRect(lv_p(v, 662, 346), lv_p(v, 1257, 553), kLvWellEdge, 10 * v.s, 0, 1.5f * v.s);
    bool num = false;
    for (int pass = 0; pass < 2; pass++)  // (the lit ones last: their outline over the others')
        for (const LKey &k : keys) {
            bool o = k.sc && on(LK_BASE + k.sc);
            if (o != (pass == 1)) continue;
            lv_grect(v, k.x, k.y, k.w, k.h, 6, k.used ? kLgKey : kLgKeyIdle, k.used ? kLvKeyEdge : kLvKeyEdgeIdle, k.used ? 2 : 1.5f, o);
            if (!k.used) continue;
            num |= k.loose && lv_is_numpad(k.sc);
            ImU32 col = o ? IM_COL32_WHITE : IM_COL32(0xf0, 0xf2, 0xf7, 255);
            float cx = k.x + k.w / 2, cy = k.y + k.h / 2, z = k.h / (KB_PITCH - 3);
            if (lv_is_arrow(k.sc)) {
                static const float dir[4][2] = {{1, 0}, {-1, 0}, {0, 1}, {0, -1}};  // (right, left, down, up: their scancodes' order)
                float dx = dir[k.sc - SDL_SCANCODE_RIGHT][0] * 6 * z, dy = dir[k.sc - SDL_SCANCODE_RIGHT][1] * 6 * z;
                ImVec2 tip = lv_p(v, cx + dx, cy + dy);
                v.dl->AddLine(lv_p(v, cx - dx, cy - dy), tip, col, 2.4f * v.s);
                ImVec2 head[3] = {lv_p(v, cx + dx * 0.15f - dy * 0.85f, cy + dy * 0.15f + dx * 0.85f), tip,
                                  lv_p(v, cx + dx * 0.15f + dy * 0.85f, cy + dy * 0.15f - dx * 0.85f)};
                v.dl->AddPolyline(head, 3, col, 0, 2.4f * v.s);
            } else {
                const char *t = lv_key_name(k.sc);
                lv_text(v, cx, cy, (strlen(t) > 1 ? 14 : 19) * z, k.w - 6, col, t, o);
            }
        }
    if (num) lv_text(v, num_label.x, num_label.y, 15, 200, IM_COL32(0x8b, 0x92, 0xa1, 255), "Num", false);
    // the mouse: its side buttons, body (moved: its outline in gold), buttons and wheel
    LView m = v;
    ImVec2 c = lv_p(v, mouse_at.x, mouse_at.y);
    m.ox = c.x, m.oy = c.y, m.s *= 0.96f, m.tx = -1182, m.ty = -516;
    auto part = [&](int code, auto draw) {
        bool u = used(LK_BASE + code);
        draw(u ? kLgKey : kLgKeyIdle, u ? kLvKeyEdge : IM_COL32(0x6b, 0x73, 0x84, 255), on(LK_BASE + code));
    };
    part(BIND_MOUSE_X2, [&](const LGrad &g, ImU32 e, bool o) { lv_grect(m, 1110, 478, 12, 34, 4, g, e, 1.8f, o); });
    part(BIND_MOUSE_X1, [&](const LGrad &g, ImU32 e, bool o) { lv_grect(m, 1110, 518, 12, 34, 4, g, e, 1.8f, o); });
    const char *body = "M1182 392 C1225 392 1247 420 1248 466 C1249 500 1245 530 1246 560 C1247 610 1222 640 1182 640 C1142 640 "
                       "1116 612 1116 566 C1116 540 1122 525 1120 496 C1118 440 1130 392 1182 392 Z";
    lv_gshape(m, body, kLgShell, on(LP_MOUSE_MOVE) ? kLvAccStroke : kLvEdge, 3);
    part(BIND_MOUSE_LEFT, [&](const LGrad &g, ImU32 e, bool o) {
        lv_gshape(m, "M1176 398 C1136 399 1124 440 1125 494 C1140 506 1158 510 1176 510 Z", g, e, 2.2f, o); });
    part(BIND_MOUSE_RIGHT, [&](const LGrad &g, ImU32 e, bool o) {
        lv_gshape(m, "M1188 398 C1226 400 1242 430 1242 494 C1226 506 1208 510 1188 510 Z", g, e, 2.2f, o); });
    lv_grect(m, 1172, 424, 20, 52, 10, kLgDsCore, kLvWellEdge, 1.8f);
    bool wheel = on(LK_BASE + BIND_MOUSE_MIDDLE) || on(LK_BASE + BIND_WHEEL_UP) || on(LK_BASE + BIND_WHEEL_DOWN);
    lv_grect(m, 1176, 432, 12, 36, 6, kLgKeyIdle, kLvEdge, 1.8f, wheel);
    for (float y : {441.f, 450.f, 459.f}) m.dl->AddLine(lv_p(m, 1179, y), lv_p(m, 1185, y), wheel ? IM_COL32_WHITE : kLvEdge, 1.6f * m.s);
    lv_line(m, "M1140 590 C1152 612 1166 620 1182 620 C1198 620 1212 612 1224 590", kLvWellEdge, 1.8f);
}
// The keyboard's leader lines, only for what matters most and none across another (owner 2026-12-11): Walk and Run from the
// walking keys, the mouse moved, its left and right buttons. Empty: no line, its keys light up all the same. cy: the card's.
static std::vector<ImVec2> lv_kb_leader(int in, float cy, const std::vector<LKey> &keys) {
    std::vector<ImVec2> p;
    if (in == LP_MOUSE_MOVE) return {{KB_X(1134), KB_Y(760)}, {KB_X(1074), KB_Y(760)}, {KB_X(1074), cy}, {296, cy}};
    if (in == LP_MOUSE_TOUCH) return {{KB_X(1133), KB_Y(640)}, {KB_X(1133), KB_Y(576)}, {KB_X(1274), KB_Y(576)}, {KB_X(1274), cy}, {704, cy}};
    if (in == LP_MOUSE_DRAG) return {{KB_X(1193), KB_Y(640)}, {KB_X(1254), KB_Y(640)}, {KB_X(1254), cy}, {704, cy}};
    if (in != LP_LSTICK) return p;
    const LKey *w[4] = {};
    for (const LKey &k : keys)
        for (int i = 0; i < 4; i++)
            if (k.sc && k.sc == g_bind_key[BIND_LS_UP + i]) w[i] = &k;
    float x0 = 1e9f, x1 = 0, y0 = 1e9f, y1 = 0;
    const LKey *first = NULL, *top = NULL;
    for (const LKey *k : w) {
        if (!k || k->loose != w[0]->loose) return p;
        x0 = fminf(x0, k->x), x1 = fmaxf(x1, k->x + k->w), y0 = fminf(y0, k->y), y1 = fmaxf(y1, k->y);
        if (!first || k->x < first->x) first = k;
        if (!top || k->y < top->y) top = k;
    }
    if (x1 - x0 > 3.6f * KB_PITCH || y1 - y0 > 1.5f * KB_PITCH) return p;  // (not side by side: the line would show just one)
    const float lane = KB_X(645);
    if (!first->loose) {  // along its row to the left of the keyboard, then to the card
        for (const LKey &k : keys)
            if (k.used && !k.loose && k.y == first->y && k.x < first->x) return p;
        float y = KB_Y(first->y + first->h / 2);
        return {{KB_X(first->x), y}, {lane, y}, {lane, cy}, {296, cy}};
    }
    for (const LKey &k : keys)  // from its top, between the keyboard and the loose keys
        if (k.loose && (k.y < 610 || (k.y < top->y && k.x < top->x + top->w / 2 && k.x + k.w > top->x + top->w / 2))) return p;
    float x = KB_X(top->x + top->w / 2), y = KB_Y(601);
    p = {{x, KB_Y(top->y)}, {x, y}, {lane, y}};
    if (fabsf(cy - y) > 2) p.push_back(ImVec2(lane, cy));
    p.push_back(ImVec2(296, cy));
    return p;
}

// where a leader line meets each part (SVG units, the whole stage): the mockup's anchors, the others at the part's
// centre; x < 0: the drawing has no such part
static ImVec2 lv_anchor(int style, int host) {
    struct A { int host; float x, y; };
    static const A xb[] = {
        {PADB_LTRIGGER, XB_X(232), XB_Y(141)}, {PADB_RTRIGGER, XB_X(568), XB_Y(141)},
        {SDL_GAMEPAD_BUTTON_LEFT_SHOULDER, XB_X(212), XB_Y(180)}, {SDL_GAMEPAD_BUTTON_RIGHT_SHOULDER, XB_X(588), XB_Y(180)},
        {SDL_GAMEPAD_BUTTON_BACK, XB_X(348.2f), XB_Y(294.5f)}, {SDL_GAMEPAD_BUTTON_START, XB_X(451.8f), XB_Y(294.5f)},
        {SDL_GAMEPAD_BUTTON_GUIDE, XB_X(400), XB_Y(223)}, {SDL_GAMEPAD_BUTTON_MISC1, XB_X(400), XB_Y(333)},
        {LP_LSTICK, XB_X(217.8f), XB_Y(294.5f)}, {SDL_GAMEPAD_BUTTON_LEFT_STICK, XB_X(217.8f), XB_Y(294.5f)},
        {SDL_GAMEPAD_BUTTON_DPAD_UP, XB_X(306.4f), XB_Y(376)}, {SDL_GAMEPAD_BUTTON_DPAD_DOWN, XB_X(306.4f), XB_Y(445)},
        {SDL_GAMEPAD_BUTTON_DPAD_LEFT, XB_X(272), XB_Y(410.8f)}, {SDL_GAMEPAD_BUTTON_DPAD_RIGHT, XB_X(341), XB_Y(410.8f)},
        {LP_RSTICK, XB_X(494), XB_Y(401.5f)}, {SDL_GAMEPAD_BUTTON_RIGHT_STICK, XB_X(494), XB_Y(401.5f)},
        {SDL_GAMEPAD_BUTTON_NORTH, XB_X(582.2f), XB_Y(249)}, {SDL_GAMEPAD_BUTTON_EAST, XB_X(630.5f), XB_Y(296.5f)},
        {SDL_GAMEPAD_BUTTON_SOUTH, XB_X(583), XB_Y(343)}, {SDL_GAMEPAD_BUTTON_WEST, XB_X(535.4f), XB_Y(295.5f)}, {-1, 0, 0}};
    static const A ds[] = {
        {PADB_LTRIGGER, DS_X(397), DS_Y(78)}, {PADB_RTRIGGER, DS_X(803), DS_Y(78)},
        {SDL_GAMEPAD_BUTTON_LEFT_SHOULDER, DS_X(392), DS_Y(101)}, {SDL_GAMEPAD_BUTTON_RIGHT_SHOULDER, DS_X(808), DS_Y(101)},
        {SDL_GAMEPAD_BUTTON_TOUCHPAD, DS_X(600), DS_Y(170)}, {SDL_GAMEPAD_BUTTON_BACK, DS_X(442.25f), DS_Y(144)},
        {SDL_GAMEPAD_BUTTON_START, DS_X(757.75f), DS_Y(144)}, {SDL_GAMEPAD_BUTTON_GUIDE, DS_X(600), DS_Y(308)},
        {SDL_GAMEPAD_BUTTON_MISC1, DS_X(600), DS_Y(345.5f)}, {LP_LSTICK, DS_X(492), DS_Y(310)},
        {SDL_GAMEPAD_BUTTON_LEFT_STICK, DS_X(492), DS_Y(310)}, {SDL_GAMEPAD_BUTTON_DPAD_UP, DS_X(389.5f), DS_Y(184)},
        {SDL_GAMEPAD_BUTTON_DPAD_DOWN, DS_X(389.5f), DS_Y(251)}, {SDL_GAMEPAD_BUTTON_DPAD_LEFT, DS_X(356), DS_Y(217.5f)},
        {SDL_GAMEPAD_BUTTON_DPAD_RIGHT, DS_X(423), DS_Y(217.5f)}, {LP_RSTICK, DS_X(708), DS_Y(310)},
        {SDL_GAMEPAD_BUTTON_RIGHT_STICK, DS_X(708), DS_Y(310)}, {SDL_GAMEPAD_BUTTON_NORTH, DS_X(810), DS_Y(167)},
        {SDL_GAMEPAD_BUTTON_EAST, DS_X(860), DS_Y(217)}, {SDL_GAMEPAD_BUTTON_SOUTH, DS_X(810), DS_Y(267)},
        {SDL_GAMEPAD_BUTTON_WEST, DS_X(760.5f), DS_Y(217)}, {-1, 0, 0}};
    static const A jc[] = {
        {PADB_LTRIGGER, JC_XL(232), JC_Y(-14)}, {PADB_RTRIGGER, JC_XR(767), JC_Y(-14)},
        {SDL_GAMEPAD_BUTTON_LEFT_SHOULDER, JC_XL(148), JC_Y(36)}, {SDL_GAMEPAD_BUTTON_RIGHT_SHOULDER, JC_XR(851), JC_Y(36)},
        {SDL_GAMEPAD_BUTTON_BACK, JC_XL(281), JC_Y(72)}, {SDL_GAMEPAD_BUTTON_START, JC_XR(716), JC_Y(72)},
        {SDL_GAMEPAD_BUTTON_GUIDE, JC_XR(744), JC_Y(448)}, {SDL_GAMEPAD_BUTTON_MISC1, JC_XL(253), JC_Y(447)},
        {LP_LSTICK, JC_XL(220), JC_Y(165)}, {SDL_GAMEPAD_BUTTON_LEFT_STICK, JC_XL(220), JC_Y(165)},
        {SDL_GAMEPAD_BUTTON_DPAD_UP, JC_XL(220), JC_Y(288)}, {SDL_GAMEPAD_BUTTON_DPAD_DOWN, JC_XL(220), JC_Y(379)},
        {SDL_GAMEPAD_BUTTON_DPAD_LEFT, JC_XL(172), JC_Y(333)}, {SDL_GAMEPAD_BUTTON_DPAD_RIGHT, JC_XL(268), JC_Y(333)},
        {LP_RSTICK, JC_XR(777), JC_Y(332)}, {SDL_GAMEPAD_BUTTON_RIGHT_STICK, JC_XR(777), JC_Y(332)},
        {SDL_GAMEPAD_BUTTON_NORTH, JC_XR(777), JC_Y(120)}, {SDL_GAMEPAD_BUTTON_EAST, JC_XR(824.5f), JC_Y(165.5f)},
        {SDL_GAMEPAD_BUTTON_SOUTH, JC_XR(777), JC_Y(211.5f)}, {SDL_GAMEPAD_BUTTON_WEST, JC_XR(729.5f), JC_Y(165.5f)}, {-1, 0, 0}};
    static const A lg[] = {  // (the triggers and shoulders: near their outer top, where the lines leave - lv_stage)
        {PADB_LTRIGGER, LG_X(84), LG_Y(60)}, {PADB_RTRIGGER, LG_X(1113), LG_Y(60)},
        {SDL_GAMEPAD_BUTTON_LEFT_SHOULDER, LG_X(64), LG_Y(106)}, {SDL_GAMEPAD_BUTTON_RIGHT_SHOULDER, LG_X(1133), LG_Y(106)},
        {SDL_GAMEPAD_BUTTON_GUIDE, LG_X(158), LG_Y(130)}, {SDL_GAMEPAD_BUTTON_BACK, LG_X(158), LG_Y(172)},
        {SDL_GAMEPAD_BUTTON_MISC1, LG_X(1041.5f), LG_Y(134.5f)}, {SDL_GAMEPAD_BUTTON_START, LG_X(1041.5f), LG_Y(177)},
        {LP_LSTICK, LG_X(79), LG_Y(203)}, {SDL_GAMEPAD_BUTTON_LEFT_STICK, LG_X(79), LG_Y(203)},
        {SDL_GAMEPAD_BUTTON_DPAD_UP, LG_X(118.5f), LG_Y(290)}, {SDL_GAMEPAD_BUTTON_DPAD_DOWN, LG_X(118.5f), LG_Y(359)},
        {SDL_GAMEPAD_BUTTON_DPAD_LEFT, LG_X(84), LG_Y(324.5f)}, {SDL_GAMEPAD_BUTTON_DPAD_RIGHT, LG_X(153), LG_Y(324.5f)},
        {LP_RSTICK, LG_X(1084), LG_Y(328.5f)}, {SDL_GAMEPAD_BUTTON_RIGHT_STICK, LG_X(1084), LG_Y(328.5f)},
        {SDL_GAMEPAD_BUTTON_NORTH, LG_X(1123), LG_Y(172)}, {SDL_GAMEPAD_BUTTON_EAST, LG_X(1157.5f), LG_Y(208.5f)},
        {SDL_GAMEPAD_BUTTON_SOUTH, LG_X(1123), LG_Y(244.5f)}, {SDL_GAMEPAD_BUTTON_WEST, LG_X(1087.5f), LG_Y(208.5f)}, {-1, 0, 0}};
    static const A dk[] = {
        {PADB_LTRIGGER, DK_X(104), DK_Y(-14)}, {PADB_RTRIGGER, DK_X(1092), DK_Y(-14)},
        {SDL_GAMEPAD_BUTTON_LEFT_SHOULDER, DK_X(82), DK_Y(15)}, {SDL_GAMEPAD_BUTTON_RIGHT_SHOULDER, DK_X(1114), DK_Y(15)},
        {SDL_GAMEPAD_BUTTON_GUIDE, DK_X(210.5f), DK_Y(342)}, {SDL_GAMEPAD_BUTTON_BACK, DK_X(143), DK_Y(41)},
        {SDL_GAMEPAD_BUTTON_MISC1, DK_X(986.5f), DK_Y(342)}, {SDL_GAMEPAD_BUTTON_START, DK_X(1054), DK_Y(41)},
        {LP_LSTICK, DK_X(191), DK_Y(105)}, {SDL_GAMEPAD_BUTTON_LEFT_STICK, DK_X(191), DK_Y(105)},
        {SDL_GAMEPAD_BUTTON_DPAD_UP, DK_X(77.5f), DK_Y(58)}, {SDL_GAMEPAD_BUTTON_DPAD_DOWN, DK_X(77.5f), DK_Y(120)},
        {SDL_GAMEPAD_BUTTON_DPAD_LEFT, DK_X(46), DK_Y(89)}, {SDL_GAMEPAD_BUTTON_DPAD_RIGHT, DK_X(109), DK_Y(89)},
        {LP_RSTICK, DK_X(1006), DK_Y(105)}, {SDL_GAMEPAD_BUTTON_RIGHT_STICK, DK_X(1006), DK_Y(105)},
        {SDL_GAMEPAD_BUTTON_NORTH, DK_X(1120), DK_Y(54.5f)}, {SDL_GAMEPAD_BUTTON_EAST, DK_X(1154.5f), DK_Y(89.5f)},
        {SDL_GAMEPAD_BUTTON_SOUTH, DK_X(1120), DK_Y(124)}, {SDL_GAMEPAD_BUTTON_WEST, DK_X(1085.5f), DK_Y(89.5f)}, {-1, 0, 0}};
    const A *t = style == LS_XBOX ? xb : style == LS_DUALSENSE ? ds : style == LS_LEGION ? lg : style == LS_DECK ? dk : jc;
    for (; t->host >= 0; t++)
        if (t->host == host) return ImVec2(t->x, t->y);
    return ImVec2(-1, -1);
}

// The game's actions on the controller (the mockup's cards, in its places: owner 2026-12-06). Inputs: Switch
// buttons (BIND_*) - shown on the controller button bound to them - or the sticks (LP_*), which aren't rebound.
struct LAct { const char *title, *desc; int in[2]; char join; bool left; float top; };
// Yoshi's Crafted World's, by its own names for them: the buttons A B X Y as the style A, B or C of its "Buttons" page has
// them (the one picked under the drawing), one under the other as they are on the controller. Returns how many.
static int lv_yoshi(LAct *acts) {
    static const char *const does[3][2] = {{"Toss Egg", "Aim with the left stick and throw an egg"},
                                           {"Jump", "Hold it in the air to flutter"},
                                           {"Gobble", "Swallow enemies to make eggs"}};
    static const int slot[4] = {BIND_X, BIND_A, BIND_B, BIND_Y};
    static const int by[3][4] = {{0, 1, 2, -1}, {-1, 0, 1, 2}, {0, -1, 1, 2}};  // (each style's, for those slots)
    const int *what = by[g_settings.layout_style];
    int jump = BIND_A, n = 0;
    for (int i = 0; i < 4; i++) if (what[i] == 1) jump = slot[i];
    acts[n++] = {"Crouch", "Duck down", {BIND_L, BIND_ZL}, '|', true, 22};
    acts[n++] = {"Ground Pound", "In the air, tilt the stick down", {LP_LSTICK, jump}, '+', true, 74};
    acts[n++] = {"Move around", "Move Yoshi", {LP_LSTICK, -1}, 0, true, 48};
    acts[n++] = {"Pause", "Open the game's menu", {BIND_PLUS, -1}, 0, false, 16};
    acts[n++] = {does[0][0], does[0][1], {BIND_R, BIND_ZR}, '|', false, 32};
    float top = 48;
    for (int i = 0; i < 4; i++)
        if (what[i] >= 0) acts[n++] = {does[what[i]][0], does[what[i]][1], {slot[i], -1}, 0, false, top}, top += 16;
    return n;
}

// an input's part on the controller: the button bound to it (-1: none), or the stick; on the keyboard drawing
// (g_lv_kb) the key or mouse button bound to it (+ LK_BASE), the sticks' keys, the mouse moved
static bool g_lv_kb;
static int lv_host(int in) {
    if (g_lv_kb) {
        if (in == LP_MOUSE_TOUCH) return LK_BASE + BIND_MOUSE_LEFT;
        if (in == LP_GYRO || in == LP_TOUCH || in == LP_TOUCH_PRESS) return -1;
        if (in >= LP_LSTICK) return in;
        return in >= 0 && g_bind_key[in] ? LK_BASE + g_bind_key[in] : -1;
    }
    return in == LP_TOUCH || in == LP_TOUCH_PRESS ? SDL_GAMEPAD_BUTTON_TOUCHPAD : in >= LP_LSTICK ? in : in >= 0 ? g_bind_pad[in] : -1;
}
// a stick's four keys (up, down, left, right) as one label: "W A S D", "Num 8 4 5 6", "Arrow keys"
static const char *lv_stick_keys(bool left) {
    static char buf[2][64];
    char *o = buf[left];
    int base = left ? BIND_LS_UP : BIND_RS_UP, pads = 0, arrows = 0;
    static const int order[4] = {0, 2, 1, 3};  // (W A S D)
    for (int k : order) {
        const int sc = g_bind_key[base + k];
        arrows += sc > 0 && lv_is_arrow(sc), pads += sc > 0 && !strncmp(bind_key_label(sc), "Keypad ", 7);
    }
    if (arrows == 4) return tr("Arrow keys");
    snprintf(o, 64, "%s", pads == 4 ? "Num" : "");
    for (int k : order) {
        int sc = g_bind_key[base + k];
        if (!sc) continue;
        const char *n = bind_key_label(sc);
        bool pad = !strncmp(n, "Keypad ", 7);
        if (*o) strncat(o, " ", 63 - strlen(o));
        if (pad && pads < 4) strncat(o, "Num ", 63 - strlen(o));
        strncat(o, pad ? n + 7 : n, 63 - strlen(o));
    }
    return *o ? o : tr("(none)");
}

extern "C" int kbprompts_resolved(void);  // runtime/nvn/kbprompts.c (the PROMPTS_* shown now)
float menu_bar_ends(ImDrawList *dl, ImVec2 at, float w, float h, float scale, bool trig);  // menu.mm (the tab bar's ends)
// The Layout's stage (below its picker): the drawing of `style` with the cards acts (n, at most LV_MAX), the leader lines
// and the strip under them, in the region p0 + avail, the first top_h of it left free. active: the lit card (in and
// out). picker_id: the picker above the cards, where Up from a top card goes (0: none - player 2's window);
// to_cards: the cursor comes down from it.
enum { LV_MAX = 16 };
static ImGuiID g_lv_below;  // what Down from a column's bottom card goes to (0: nothing)
static void lv_stage(int style, const LAct *acts, int n, ImVec2 p0, ImVec2 avail, float top_h, int *active_io, ImGuiID picker_id,
                     bool *on_picker, bool to_cards) {
    ImDrawList *dl = ImGui::GetWindowDrawList();
    ImFont *f = ImGui::GetFont();
    float u = ov_unit(), ln = ov_line(u);
    g_lv_kb = style == LS_KEYBOARD;
    int fam = style == LS_DECK ? 3 : style == LS_XBOX || style == LS_LEGION ? 1 : style == LS_DUALSENSE ? 2 : 0;  // (its button pictures and names)
    // ---- the cards' buttons and the controller's cursor: submitted before the picker's clicks
    bool hidden[LV_MAX] = {};  // (none now: a card a controller doesn't have)
    int &active = *active_io;
    if (active < 0 || active >= n || hidden[active]) active = n > 2 ? 2 : 0;
    float sw = fminf(avail.x, 1020 * u), strip_h = 30 * u, gap = 8 * u;  // (top_h: the picker's bar, above)
    sw = fminf(sw, (avail.y - top_h - strip_h - gap) * 1000 / 410);
    float sh = sw * 0.41f, s = sw / 1000;
    float body_y = p0.y + top_h, body_h = avail.y - top_h;
    ImVec2 so(p0.x + (avail.x - sw) * 0.5f, body_y + fmaxf(0, (body_h - sh - gap - strip_h) * 0.5f));
    float cw = sw * 0.284f, ch = 32 * u;
    auto card_rect = [&](int i, ImVec2 *a, ImVec2 *b) {
        const LAct &c = acts[i];
        float x = c.left ? so.x + sw * 0.012f : so.x + sw * (1 - 0.012f - 0.284f), y = so.y + sh * c.top / 100 - ch * 0.5f;
        *a = ImVec2(x, y), *b = ImVec2(x + cw, y + ch);
    };
    int hovered = -1, focused = -1;
    ImGuiID ids[LV_MAX] = {};
    for (int i = 0; i < n; i++) {
        if (hidden[i]) continue;
        ImVec2 a, b;
        card_rect(i, &a, &b);
        ImGui::SetCursorScreenPos(a);
        ImGui::PushID(i);
        ImGui::PushStyleColor(ImGuiCol_NavCursor, ImVec4(0, 0, 0, 0));  // (drawn as the active card)
        ImGui::InvisibleButton("##act", ImVec2(cw, ch), ImGuiButtonFlags_EnableNav);
        ImGui::PopStyleColor();
        ids[i] = ImGui::GetItemID();
        if (ImGui::IsItemFocused()) focused = i;
        if (ImGui::IsItemHovered() || (ImGui::IsItemFocused() && ImGui::GetCurrentContext()->NavCursorVisible)) hovered = i;
        ImGui::PopID();
    }
    if (to_cards && n) {
        ImGui::SetFocusID(ids[active], ImGui::GetCurrentWindow());
        ImGui::SetNavCursorVisible(true);
        *on_picker = false;
    }
    // Up / Down stay in the card's own column (owner 2026-12-06: ImGui's nearest item went back and forth between the
    // two columns); Up from a column's top card goes to the picker, Down from its bottom one: nothing
    if (focused >= 0 && ImGui::GetCurrentContext()->NavCursorVisible) {
        bool up = ImGui::IsKeyPressed(ImGuiKey_GamepadDpadUp) || ImGui::IsKeyPressed(ImGuiKey_GamepadLStickUp) ||
                  ImGui::IsKeyPressed(ImGuiKey_UpArrow);
        bool down = ImGui::IsKeyPressed(ImGuiKey_GamepadDpadDown) || ImGui::IsKeyPressed(ImGuiKey_GamepadLStickDown) ||
                    ImGui::IsKeyPressed(ImGuiKey_DownArrow);
        bool left = ImGui::IsKeyPressed(ImGuiKey_GamepadDpadLeft) || ImGui::IsKeyPressed(ImGuiKey_GamepadLStickLeft) ||
                    ImGui::IsKeyPressed(ImGuiKey_LeftArrow);
        bool right = ImGui::IsKeyPressed(ImGuiKey_GamepadDpadRight) || ImGui::IsKeyPressed(ImGuiKey_GamepadLStickRight) ||
                     ImGui::IsKeyPressed(ImGuiKey_RightArrow);
        // Left / Right: across to the other column's card nearest in height (owner 2026-12-06)
        if (left != right && acts[focused].left == right) {
            const LAct &c = acts[focused];
            int to = -1;
            for (int i = 0; i < n; i++)
                if (!hidden[i] && acts[i].left != c.left && (to < 0 || fabsf(acts[i].top - c.top) < fabsf(acts[to].top - c.top)))
                    to = i;
            if (to >= 0) {
                ImGui::NavMoveRequestCancel();
                ImGui::SetFocusID(ids[to], ImGui::GetCurrentWindow());
                ImGui::SetNavCursorVisible(true);
                hovered = to;
            }
        } else if (up != down) {
            const LAct &c = acts[focused];
            int to = -1;
            for (int i = 0; i < n; i++) {  // the nearest card above / below in the same column
                if (hidden[i] || acts[i].left != c.left) continue;
                if (up ? acts[i].top < c.top && (to < 0 || acts[i].top > acts[to].top)
                       : acts[i].top > c.top && (to < 0 || acts[i].top < acts[to].top))
                    to = i;
            }
            ImGui::NavMoveRequestCancel();
            if (to < 0 && up && picker_id) ImGui::SetFocusID(picker_id, ImGui::GetCurrentWindow()), ImGui::SetNavCursorVisible(true), *on_picker = true;
            if (to < 0 && down && g_lv_below) ImGui::SetFocusID(g_lv_below, ImGui::GetCurrentWindow()), ImGui::SetNavCursorVisible(true);
            if (to >= 0) {
                ImGui::SetFocusID(ids[to], ImGui::GetCurrentWindow());
                ImGui::SetNavCursorVisible(true);
                hovered = to;
            }
        }
    }
    if (hovered >= 0) active = hovered;
    const LAct &act = acts[active];
    auto has = [&](const LAct &c, int host) {  // (a card's button, key or stick: that part of the drawing)
        for (int in : c.in) {
            if (in < 0) continue;
            if (lv_host(in) == host) return true;
            if (style != LS_KEYBOARD) continue;
            if (in == LP_MOUSE_DRAG && host == LK_BASE + BIND_MOUSE_RIGHT) return true;
            if ((in == LP_LSTICK || in == LP_RSTICK) && host >= LK_BASE) {  // (the stick's four keys)
                int base = in == LP_LSTICK ? BIND_LS_UP : BIND_RS_UP;
                for (int k = 0; k < 4; k++)
                    if (g_bind_key[base + k] && LK_BASE + g_bind_key[base + k] == host) return true;
            }
        }
        return false;
    };
    auto lit = [&](int host) { return has(act, host); };
    auto used = [&](int host) {
        for (int i = 0; i < n; i++) if (!hidden[i] && has(acts[i], host)) return true;
        return false;
    };

    // ---- the controller
    LView v = {dl, so.x, so.y, s, 0, 0};
    std::vector<LKey> keys;
    ImVec2 num_label(0, 0);
    if (style == LS_KEYBOARD) keys = lv_keys(used, &num_label);
    dl->PushClipRect(ImVec2(so.x - 40 * s, so.y - 40 * s), ImVec2(so.x + sw + 40 * s, so.y + sh + 40 * s), true);
    if (style == LS_XBOX) lv_xbox(v, lit);
    else if (style == LS_DUALSENSE) lv_dualsense(v, lit);
    else if (style == LS_JOYCON) lv_joycon(v, lit);
    else if (style == LS_LEGION) lv_legion(v, lit);
    else if (style == LS_DECK) lv_deck(v, lit);
    else lv_keyboard(v, lit, used, keys, num_label);
    dl->PopClipRect();

    // ---- the leader lines: from the button across to a lane, then along to the card (lanes kept apart so the lines don't cross: owner's mockup look)
    std::vector<ImVec2> lines[LV_MAX];
    bool dashed[LV_MAX] = {};
    {
        struct Up { int i; float cy, ay; };
        std::vector<Up> side[2][2];  // [left/right][going up / down]
        for (int i = 0; i < n; i++) {
            if (hidden[i]) continue;
            const LAct &c = acts[i];
            if (style == LS_KEYBOARD) { lines[i] = lv_kb_leader(c.in[0], c.top / 100 * 410, keys); continue; }
            int h = lv_host(c.in[0]);
            ImVec2 an = h >= 0 ? lv_anchor(style, h) : ImVec2(-1, -1);
            if (an.x < 0 && c.in[1] >= 0 && (h = lv_host(c.in[1])) >= 0) an = lv_anchor(style, h);  // (the gyro: the touchpad)
            if (an.x < 0) continue;
            // (the left stick's lines - Walk, Run, its click - all begin at its middle and part on their lanes: owner
            // 2026-12-10; Run's began under the stick, pointing at nothing)
            dashed[i] = h == PADB_LTRIGGER || h == PADB_RTRIGGER;
            float cy = c.top / 100 * 410, ex = c.left ? 296 : 704;
            lines[i].push_back(an);
            // The Legion Go 2 (as its mockup): the controllers are at the drawing's sides, so each line goes out across the
            // edge to a lane of its own just outside it, then up or down to its card. The right stick: as the others.
            if (style == LS_LEGION && h == SDL_GAMEPAD_BUTTON_START) {  // (Menu: not straight up across the quick menu's
                float x = LG_X(1088);                                     // button - right, between the buttons, then up)
                lines[i].push_back(ImVec2(x, an.y)), lines[i].push_back(ImVec2(x, cy)), lines[i].push_back(ImVec2(ex, cy));
                continue;
            }
            // (the Steam Deck: the same, but Menu straight up - nothing above it - and the left stick's line down first, out
            // under the d-pad, which is beside it)
            if (style == LS_DECK && h == SDL_GAMEPAD_BUTTON_START) {
                lines[i][0].y = an.y - 9 * DK_K;
                lines[i].push_back(ImVec2(an.x, cy)), lines[i].push_back(ImVec2(ex, cy));
                continue;
            }
            if (style == LS_DECK && (h == LP_LSTICK || h == SDL_GAMEPAD_BUTTON_LEFT_STICK)) {
                an.y = DK_Y(157);
                lines[i].push_back(an);
            }
            if ((style == LS_LEGION || style == LS_DECK) && h != LP_RSTICK && h != SDL_GAMEPAD_BUTTON_RIGHT_STICK) {
                const float rim = style == LS_DECK ? 18 * DK_K : 19 * LG_K;
                float lane = an.x < 500 ? 305.4f : 692.4f;
                if (h == PADB_LTRIGGER) lane = 301;  // (the four buttons: a lane each, the lower one's inside)
                else if (h == PADB_RTRIGGER || h == SDL_GAMEPAD_BUTTON_NORTH) lane = 699;
                else if (h == SDL_GAMEPAD_BUTTON_EAST) lane = 695;
                else if (h == SDL_GAMEPAD_BUTTON_SOUTH) lane = 691;
                else if (h == SDL_GAMEPAD_BUTTON_WEST) lane = 687;
                else if (c.in[0] == LP_LSTICK && c.in[1] >= 0) lane = 309.8f;  // (Run: beside Walk's)
                if (h == SDL_GAMEPAD_BUTTON_NORTH || h == SDL_GAMEPAD_BUTTON_EAST || h == SDL_GAMEPAD_BUTTON_SOUTH)
                    lines[i][0].x = an.x += rim;
                if (h == SDL_GAMEPAD_BUTTON_WEST) {  // (down past the bottom button, then out)
                    lines[i][0].y = an.y += rim;
                    an.y = lv_anchor(style, SDL_GAMEPAD_BUTTON_SOUTH).y + rim + 6 * LG_K;
                    lines[i].push_back(an);
                }
                lines[i].push_back(ImVec2(lane, an.y));
                if (fabsf(an.y - cy) > 0.5f) lines[i].push_back(ImVec2(lane, cy));
                lines[i].push_back(ImVec2(ex, cy));
                continue;
            }
            if (!c.left) {  // (not across another button: it looked like that one's line)
                if (h == SDL_GAMEPAD_BUTTON_START && style != LS_DUALSENSE && cy < an.y)
                    lines[i][0].y = an.y -= style == LS_XBOX ? 16.5f * XB_K : 16 * JC_K;
                if ((h == SDL_GAMEPAD_BUTTON_START && cy < an.y) || ((h == LP_RSTICK || h == SDL_GAMEPAD_BUTTON_RIGHT_STICK) && cy > an.y)) {
                    lines[i].push_back(ImVec2(an.x, cy)), lines[i].push_back(ImVec2(ex, cy));  // (straight up / down first)
                    continue;
                }
                // (the buttons have their symbols: the line begins at the button's edge)
                {
                    const float rim = style == LS_XBOX ? 25 * XB_K : style == LS_DUALSENSE ? 22 * DS_K : 22.5f * JC_K;
                    if (h == SDL_GAMEPAD_BUTTON_WEST) lines[i][0].y = an.y += rim;
                    else if (h == SDL_GAMEPAD_BUTTON_NORTH || h == SDL_GAMEPAD_BUTTON_EAST || h == SDL_GAMEPAD_BUTTON_SOUTH)
                        lines[i][0].x = an.x += rim;
                }
                if (h == SDL_GAMEPAD_BUTTON_WEST) {  // (down past the bottom button, then across)
                    an.y = lv_anchor(style, SDL_GAMEPAD_BUTTON_SOUTH).y + 17;
                    lines[i].push_back(an);
                }
            }
            if (fabsf(an.y - cy) < 8) { lines[i].push_back(ImVec2(ex, an.y)); continue; }  // (nearly level: straight)
            side[c.left ? 0 : 1][cy < an.y ? 0 : 1].push_back({i, cy, an.y});
            (void)ex;
        }
        for (int sd = 0; sd < 2; sd++) {
            // going up: the lower card on the outer lane; going down: the upper one
            std::vector<Up> &up = side[sd][0], &dn = side[sd][1];
            std::sort(up.begin(), up.end(), [](const Up &a, const Up &b) { return a.cy > b.cy; });
            std::sort(dn.begin(), dn.end(), [](const Up &a, const Up &b) { return a.cy < b.cy; });
            int lane = 0;
            for (std::vector<Up> *g : {&up, &dn})
                for (const Up &e : *g) {
                    float lx = sd == 0 ? 318 + 13 * lane : 682 - 13 * lane, ex = sd == 0 ? 296 : 704;
                    ImVec2 an = lines[e.i].back();
                    if (sd == 0 ? lx > an.x - 10 : lx < an.x + 10) lx = sd == 0 ? an.x - 10 : an.x + 10;
                    lines[e.i].push_back(ImVec2(lx, an.y));
                    lines[e.i].push_back(ImVec2(lx, e.cy));
                    lines[e.i].push_back(ImVec2(ex, e.cy));
                    lane++;
                }
        }
    }
    for (int pass = 0; pass < 2; pass++)  // (the active one last: on top)
        for (int i = 0; i < n; i++) {
            bool on = i == active;
            if (on != (pass == 1) || lines[i].size() < 2) continue;
            std::vector<ImVec2> pts;
            for (ImVec2 q : lines[i]) pts.push_back(ImVec2(so.x + q.x * s, so.y + q.y * s));
            if (on) dl->AddPolyline(pts.data(), (int)pts.size(), ov_col(OV_ACCENT, 66 / 255.0f), 0, 5 * s);  // (.leader-glow)
            ImU32 col = on ? ov_col(OV_ACCENT_BRIGHT) : ov_col(255, 255, 255, 0.3f);
            float th = (on ? 1.85f : 1.25f) * s;
            if (!dashed[i]) dl->AddPolyline(pts.data(), (int)pts.size(), col, 0, th);
            else  // (stroke-dasharray 4 3)
                for (size_t k = 0; k + 1 < pts.size(); k++) {
                    ImVec2 a = pts[k], b = pts[k + 1];
                    float len = hypotf(b.x - a.x, b.y - a.y), d = 0;
                    if (len <= 0) continue;
                    while (d < len) {
                        float e = fminf(len, d + 4 * s);
                        dl->AddLine(ImVec2(a.x + (b.x - a.x) * d / len, a.y + (b.y - a.y) * d / len),
                                    ImVec2(a.x + (b.x - a.x) * e / len, a.y + (b.y - a.y) * e / len), col, th);
                        d += 7 * s;
                    }
                }
            // (the active card's other button - Run's A, the camera's R: a dot of its own, no line)
            int h2 = on && style != LS_KEYBOARD && acts[i].in[0] >= 0 && acts[i].in[1] >= 0 ? lv_host(acts[i].in[1]) : -1;
            bool sym = h2 >= SDL_GAMEPAD_BUTTON_SOUTH && h2 <= SDL_GAMEPAD_BUTTON_NORTH;  // (lit, its symbol seen)
            ImVec2 a2 = h2 >= 0 && !sym && h2 != lv_host(acts[i].in[0]) ? lv_anchor(style, h2) : ImVec2(-1, -1);
            if (a2.x >= 0) {
                ImVec2 q(so.x + a2.x * s, so.y + a2.y * s);
                dl->AddCircle(q, 6 * s, ov_col(OV_ACCENT), 0, 1 * s);
                dl->AddCircleFilled(q, 2.8f * s, ov_col(OV_ACCENT_BRIGHT));
            }
            dl->AddCircle(pts[0], 6 * s, on ? ov_col(OV_ACCENT) : ov_col(255, 255, 255, 0.28f), 0, 1 * s);  // (.anchor-ring)
            dl->AddCircleFilled(pts[0], 2.8f * s, on ? ov_col(OV_ACCENT_BRIGHT) : ov_col(212, 214, 219));
        }

    // ---- the cards (.callout-card): the buttons' pictures, then the action
    auto icon_png = [&](int in) -> const char * {
        if (style == LS_KEYBOARD) {  // (the sticks' keys and the mouse moved: a key cap with their names)
            if (in == LP_MOUSE_DRAG) return "mouse_right";
            int h = lv_host(in);
            return h >= LK_BASE ? key_png(h - LK_BASE) : NULL;
        }
        if (in == LP_TOUCH) return "playstation5_touchpad_touch";
        if (in == LP_TOUCH_PRESS) return "playstation5_touchpad_press";
        if (in == LP_GYRO)  // (Kenney's: a turning Joy-Con, or the controller itself)
            return fam == 3 ? "controller_steamdeck" : fam == 1 ? "controller_xboxseries" : fam == 2 ? "controller_playstation5"
                                                                                               : "switch_joycon_right_rotate";
        if (in == LP_LSTICK || in == LP_RSTICK) {
            static char buf[40];
            snprintf(buf, sizeof buf, "%s_stick_%c", fam == 1 || fam == 3 ? "xbox" : fam == 2 ? "playstation" : "switch",
                     in == LP_LSTICK ? 'l' : 'r');
            return buf;
        }
        return pad_png(lv_host(in), fam);
    };
    for (int i = 0; i < n; i++) {
        if (hidden[i]) continue;
        const LAct &c = acts[i];
        bool on = i == active;
        ImVec2 a, b;
        card_rect(i, &a, &b);
        if (on) {  // a gold glow towards the controller, gold lines above and below, a bar on its inner side
            ImU32 c22 = ov_col(OV_ACCENT, 0.22f), c06 = ov_col(OV_ACCENT, 0.06f);
            dl->AddRectFilledMultiColor(a, b, c.left ? c06 : c22, c.left ? c22 : c06, c.left ? c22 : c06, c.left ? c06 : c22);
            dl->AddRectFilled(a, ImVec2(b.x, a.y + ln), ov_col(OV_ACCENT, 0.7f));
            dl->AddRectFilled(ImVec2(a.x, b.y - ln), b, ov_col(OV_ACCENT, 0.7f));
            if (c.left) dl->AddRectFilled(ImVec2(b.x - 2 * u, a.y), b, ov_col(OV_ACCENT));
            else dl->AddRectFilled(a, ImVec2(a.x + 2 * u, b.y), ov_col(OV_ACCENT));
        } else {
            dl->AddRectFilled(a, b, ov_col(255, 255, 255, hovered == i ? 0.05f : 0.015f));
            dl->AddRectFilled(ImVec2(a.x, b.y - ln), b, ov_col(255, 255, 255, 0.1f));
        }
        // the pictures (19 px, the Controls tab's size: owner 2026-12-06; two with | or + between them)
        bool two = c.in[1] >= 0;
        float ih = 19 * u, cy = (a.y + b.y) * 0.5f;
        const char *sep = c.join == '+' ? "+" : "|";
        float sfs = (c.join == '+' ? 12 : 13) * u, sepw = f->CalcTextSizeA(sfs, FLT_MAX, 0, sep).x + 2 * u;
        auto cap_label = [&](int in) -> const char * {  // (no picture: a key cap with this)
            if (style != LS_KEYBOARD) return bind_pad_label(lv_host(in), fam);
            if (in == LP_LSTICK || in == LP_RSTICK) return lv_stick_keys(in == LP_LSTICK);
            if (in == LP_MOUSE_MOVE) return tr("Mouse");
            int h = lv_host(in);
            return h >= LK_BASE ? bind_key_label(h - LK_BASE) : "?";
        };
        auto pic_w = [&](int in) {
            if (lv_host(in) < 0) return f->CalcTextSizeA(15 * u, FLT_MAX, 0, "-").x;
            const char *png = icon_png(in);
            float w = png ? menu_prompt_png(NULL, ImVec2(0, 0), ih, png) : 0;
            return w > 0 ? w : ov_keycap(NULL, ImVec2(0, 0), cap_label(in), u);
        };
        float iw = pic_w(c.in[0]) + (two ? 3 * u + sepw + 3 * u + pic_w(c.in[1]) : 0);
        float ix = c.left ? b.x - 10 * u - iw : a.x + 10 * u;
        for (int k = 0; k < (two ? 2 : 1); k++) {
            int in = c.in[k];
            if (k) {
                ix += 3 * u;
                ov_text(dl, f, sfs, ImVec2(ix + u, cy - sfs * 0.55f), c.join == '+' ? ov_col(255, 255, 255, 0.75f) : ov_col(255, 255, 255, 0.45f),
                        sep, 0, c.join == '+');
                ix += sepw + 3 * u;
            }
            float w = pic_w(in);
            if (lv_host(in) < 0) ov_text(dl, f, 15 * u, ImVec2(ix, cy - 15 * u * 0.55f), ov_col(122, 125, 130), "-");
            else if (!icon_png(in) || !menu_prompt_png(dl, ImVec2(ix, cy - ih * 0.5f), ih, icon_png(in)))
                ov_keycap(dl, ImVec2(ix, cy - 8.5f * u), cap_label(in), u);
            ix += w;
        }
        // the action (.callout-action: 12.5 px, weight 600)
        const char *t = tr(c.title);
        float fs = 12.5f * u, room = cw - 20 * u - iw - 9 * u, tw = f->CalcTextSizeA(fs, FLT_MAX, 0, t).x;
        if (tw > room && tw > 0) fs *= fmaxf(0.75f, room / tw), tw = f->CalcTextSizeA(fs, FLT_MAX, 0, t).x;
        float tx = c.left ? b.x - 10 * u - iw - 9 * u - tw : a.x + 10 * u + iw + 9 * u;
        dl->PushClipRect(a, b, true);
        ov_text(dl, f, fs, ImVec2(tx, cy - fs * 0.5f), on ? ov_col(255, 255, 255) : ov_col(239, 239, 239), t, 0, true);
        dl->PopClipRect();
    }

    // ---- the strip under the picture (.active-detail-strip): the action, its buttons and what it does
    {
        std::string btns;
        for (int k = 0; k < 2; k++) {
            int in = act.in[k];
            if (in < 0) break;
            if (k) btns += act.join == '+' ? " + " : std::string(" ") + tr("or") + " ";
            int h = lv_host(in);
            if (style == LS_KEYBOARD)
                btns += in == LP_LSTICK || in == LP_RSTICK ? lv_stick_keys(in == LP_LSTICK) : in == LP_MOUSE_MOVE ? tr("Mouse")
                      : in == LP_MOUSE_DRAG ? tr("Right button + mouse") : h < LK_BASE ? tr("(none)") : !strcmp(bind_key_label(h - LK_BASE), "Return") ? tr("Enter") : bind_key_label(h - LK_BASE);
            else
                btns += in == LP_LSTICK ? tr("Left stick") : in == LP_RSTICK ? tr("Right stick") : in == LP_GYRO ? tr("Gyro") : in == LP_TOUCH ? tr("Touchpad") : in == LP_TOUCH_PRESS ? tr("Touchpad press") : h < 0 ? tr("(none)") : tr(bind_pad_label(h, fam));
        }
        std::string tag = tr(act.title), desc = tr(act.desc);
        tr_upper(tag.data());
        // (the mockup's em dash between the buttons and the words is drawn: the menu font has none)
        float fs = 12.5f * u, tagw = ov_text_w(f, fs, tag.c_str(), 0.05f), bw = f->CalcTextSizeA(fs, FLT_MAX, 0, btns.c_str()).x;
        float dw = fs * 0.9f, dg = fs * 0.3f, rw = bw + dg + dw + dg + f->CalcTextSizeA(fs, FLT_MAX, 0, desc.c_str()).x;
        float w = 18 * u + tagw + 12 * u + rw + 18 * u, x = p0.x + (avail.x - w) * 0.5f, y = so.y + sh + gap;
        ImVec2 a(x, y), b(x + w, y + strip_h);
        dl->AddRectFilled(a, b, ov_col(255, 255, 255, 0.02f));
        dl->AddRectFilled(a, ImVec2(b.x, a.y + ln), ov_col(255, 255, 255, 0.12f));
        dl->AddRectFilled(ImVec2(a.x, b.y - ln), b, ov_col(255, 255, 255, 0.12f));
        float ty = y + (strip_h - fs) * 0.5f;
        ov_text(dl, f, fs, ImVec2(x + 18 * u, ty), ov_col(OV_ACCENT_BRIGHT), tag.c_str(), 0.05f, true);
        float rx = x + 18 * u + tagw + 12 * u, my = ty + fs * 0.55f;
        ov_text(dl, f, fs, ImVec2(rx, ty), ov_col(212, 214, 219), btns.c_str());
        rx += bw + dg;
        dl->AddRectFilled(ImVec2(rx, my - fmaxf(0.5f, 0.04f * fs)), ImVec2(rx + dw, my + fmaxf(0.5f, 0.04f * fs)), ov_col(212, 214, 219));
        ov_text(dl, f, fs, ImVec2(rx + dw + dg, ty), ov_col(212, 214, 219), desc.c_str());
    }
}

// Yoshi's: the three styles of its "Buttons" page in a row under the drawing - which one it shows (the game's own is
// changed in the game). One stop under the cards: Left / Right change it, Up goes back to them (true); or a click
static bool lv_types(ImVec2 p0, ImVec2 avail, float u) {
    static const char *const names[3] = {"Type A", "Type B", "Type C"};
    ImDrawList *dl = ImGui::GetWindowDrawList();
    ImFont *f = ImGui::GetFont();
    float w = 110 * u, h = 22 * u, fs = 11.5f * u, x = p0.x + (avail.x - 3 * w) * 0.5f, y = p0.y + avail.y - h - 3 * u;
    int &cur = g_settings.layout_style;
    ImGui::SetCursorScreenPos(ImVec2(x, y));
    ImGuiID id = g_lv_below = ImGui::GetID("##types");
    ImGui::ItemAdd(ImRect(ImVec2(x, y), ImVec2(x + 3 * w, y + h)), id);
    bool on = ImGui::IsItemFocused() && ImGui::GetCurrentContext()->NavCursorVisible, back = false;
    if (on && !ImGui::IsPopupOpen("", ImGuiPopupFlags_AnyPopupId)) {
        auto key = [](ImGuiKey d, ImGuiKey s, ImGuiKey k) { return ImGui::IsKeyPressed(d) || ImGui::IsKeyPressed(s) || ImGui::IsKeyPressed(k); };
        int step = key(ImGuiKey_GamepadDpadRight, ImGuiKey_GamepadLStickRight, ImGuiKey_RightArrow)
                 - key(ImGuiKey_GamepadDpadLeft, ImGuiKey_GamepadLStickLeft, ImGuiKey_LeftArrow);
        back = key(ImGuiKey_GamepadDpadUp, ImGuiKey_GamepadLStickUp, ImGuiKey_UpArrow);
        cur = std::min(2, std::max(0, cur + step));
        if (step || back || key(ImGuiKey_GamepadDpadDown, ImGuiKey_GamepadLStickDown, ImGuiKey_DownArrow)) ImGui::NavMoveRequestCancel();
    }
    static float pill, gold;
    static int pill_frame = -2;
    bool snap = ImGui::GetFrameCount() > pill_frame + 1;
    for (int k = 0; k < 3; k++) {
        ImGui::SetCursorScreenPos(ImVec2(x + k * w, y));
        ImGui::PushID(200 + k);
        if (ImGui::InvisibleButton("##type", ImVec2(w, h))) cur = k;  // (no nav: ##types)
        bool hov = ImGui::IsItemHovered();
        ImGui::PopID();
        if (!k) {  // (the picker's pill, under the names)
            ov_ease(pill, (float)cur, snap);
            ov_ease(gold, on ? 1 : 0, snap);
            pill_frame = ImGui::GetFrameCount();
            ImVec2 a(x + pill * w + 4 * u, y), b(x + (pill + 1) * w - 4 * u, y + h);
            float r = h * 0.5f, th = fmaxf(1, u);
            dl->AddRectFilled(a, b, ov_col(255, 255, 255, 0.08f * (1 - gold)), r);
            dl->AddRectFilled(a, b, ov_col(OV_ACCENT, 0.24f * gold), r);
            dl->AddRect(a, b, ov_col(255, 255, 255, 0.6f * (1 - gold)), r, 0, th);
            dl->AddRect(a, b, ov_col(OV_ACCENT, gold), r, 0, th);
        }
        char up[64];
        snprintf(up, sizeof up, "%s", tr(names[k]));
        tr_upper(up);
        ov_text(dl, f, fs, ImVec2(x + k * w + (w - ov_text_w(f, fs, up, 0.06f)) * 0.5f, y + (h - fs) * 0.5f),
                k == cur || hov ? ov_col(255, 255, 255) : ov_col(167, 169, 173), up, 0.06f);
    }
    ImGui::SetCursorScreenPos(p0);
    return back;
}
// The tabs inside a page (Layout's drawings, Controls' controller and keyboard): a bar as the menu's own, a size smaller and centred,
// ZL / ZR or Z / C at its ends. One look for both (owner 2026-12-24): columns as wide with two tabs as with Layout's six,
// hairlines between them, and the chosen one in a thin pill that slides, gold with the cursor on it, else white (2026-12-11).
// Returns the tab clicked, else -1
struct SubTabs { float pill, gold; int frame = -2; };
static int sub_tabs(SubTabs &st, const char *const *names, int n, int sel, bool cursor, ImVec2 p0, float width) {
    ImDrawList *dl = ImGui::GetWindowDrawList();
    ImFont *f = ImGui::GetFont();
    const float u = ov_unit(), ln = ov_line(u), bar_h = 26 * u, h = bar_h - 8 * u, fs_max = 11.5f * u;
    const float ends = menu_bar_ends(NULL, p0, width, bar_h, u, true), colw = (width * 0.97f - 2 * ends) / LS_COUNT;
    const float bar_w = n * colw + 2 * ends, bar_x = p0.x + (width - bar_w) * 0.5f, lo = bar_x + ends;
    menu_bar_ends(dl, ImVec2(bar_x, p0.y), bar_w, bar_h, u, true);
    float fs = fs_max;
    char up[LS_COUNT][64];
    for (int k = 0; k < n; k++) {  // (the names in capitals, fitted down to 70%, as the menu's tabs)
        snprintf(up[k], sizeof up[k], "%s", tr(names[k]));
        tr_upper(up[k]);
        float tw = ov_text_w(f, fs_max, up[k], 0.06f);
        if (tw > colw - 36 * u && tw > 0) fs = fminf(fs, fmaxf(0.7f * fs_max, fs_max * (colw - 36 * u) / tw));
    }
    const bool snap = ImGui::GetFrameCount() > st.frame + 1;
    st.frame = ImGui::GetFrameCount();
    ov_ease(st.pill, (float)sel, snap), ov_ease(st.gold, cursor ? 1 : 0, snap);
    const float gold = st.gold, pr = h * 0.5f, gap = 10 * u;  // (gap: from the pill to the hairlines - owner 2026-12-24)
    const ImVec2 pa(lo + st.pill * colw + gap, p0.y), pb(lo + (st.pill + 1) * colw - gap, p0.y + h);
    dl->AddRectFilled(pa, pb, ov_col(255, 255, 255, 0.08f * (1 - gold)), pr);
    dl->AddRectFilled(pa, pb, ov_col(OV_ACCENT, 0.24f * gold), pr);
    dl->AddRect(pa, pb, ov_col(255, 255, 255, 0.6f * (1 - gold)), pr, 0, fmaxf(1, u));
    dl->AddRect(pa, pb, ov_col(OV_ACCENT, gold), pr, 0, fmaxf(1, u));
    for (int k = 0; k <= n; k++)  // (not through the sliding pill)
        if (fabsf(k - st.pill - 0.5f) > 0.49f)
            dl->AddRectFilled(ImVec2(lo + k * colw, p0.y + u), ImVec2(lo + k * colw + ln, p0.y + h - u), ov_col(255, 255, 255, 0.22f));
    int hit = -1;
    for (int k = 0; k < n; k++) {
        ImGui::SetCursorScreenPos(ImVec2(lo + k * colw, p0.y));
        ImGui::PushID(100 + k);
        if (ImGui::InvisibleButton("##tab", ImVec2(colw, bar_h))) hit = k;
        const bool hov = ImGui::IsItemHovered();
        ImGui::PopID();
        const float tw = ov_text_w(f, fs, up[k], 0.06f);
        ov_text(dl, f, fs, ImVec2(lo + k * colw + (colw - tw) * 0.5f, p0.y + (h - fs) * 0.5f),
                k == sel || hov ? ov_col(255, 255, 255) : ov_col(167, 169, 173), up[k], 0.06f);
    }
    return hit;
}

extern "C" void controls_layout_page(void) {
    ImGuiIO &io = ImGui::GetIO();
    ImDrawList *dl = ImGui::GetWindowDrawList();
    ImFont *f = ImGui::GetFont();
    float u = ov_unit(), ln = ov_line(u);
    int fam_pad = bind_label_family();
    // the drawing: the player's controller, or the one picked above the picture
    static int picked = -1;
    // (a Legion Go 2, a Steam Deck: its own drawing for its Xbox-style controls - an Xbox-style controller there is Steam's of them)
    int style = picked;
    if (picked < 0)
        switch (g_settings.prompts) {  // (the device chosen in "Button prompts"; Auto: the one in use)
        case PROMPTS_XBOX: style = LS_XBOX; break;
        case PROMPTS_PLAYSTATION: style = LS_DUALSENSE; break;
        case PROMPTS_SWITCH: style = LS_JOYCON; break;
        case PROMPTS_LEGION: style = LS_LEGION; break;
        case PROMPTS_DECK: style = LS_DECK; break;
        default:
            style = kbprompts_resolved() == PROMPTS_KEYBOARD ? LS_KEYBOARD
                    : fam_pad == 1 ? (prompts_handheld() == HANDHELD_LEGION ? LS_LEGION : LS_XBOX)
                    : fam_pad == 3 ? LS_DECK : fam_pad == 2 ? LS_DUALSENSE : LS_JOYCON;
        }
    {   // ZL / ZR (L2 / R2, LT / RT) or Z / C: the next / previous drawing (the picker's bar, below)
        bool busy = ImGui::IsPopupOpen("", ImGuiPopupFlags_AnyPopupId);
        int step = busy ? 0 : ImGui::IsKeyPressed(ImGuiKey_GamepadR2, false) || ImGui::IsKeyPressed(ImGuiKey_C, false) ? 1
                            : ImGui::IsKeyPressed(ImGuiKey_GamepadL2, false) || ImGui::IsKeyPressed(ImGuiKey_Z, false) ? -1 : 0;
        if (step) picked = style = k_lpick[(lv_pick_pos(style) + step + LS_COUNT) % LS_COUNT];
    }
    // ... or the cursor on the picker, one stop between the menu's tabs and the cards (owner 2026-12-11): Left / Right
    // change the drawing, Down / A go to the active card, Up to the tabs. Submitted first: going into the page lands here
    ImGuiID picker_id = ImGui::GetID("##picker");
    bool on_picker = false, to_cards = false;
    {
        ImVec2 a = ImGui::GetCursorScreenPos(), b(a.x + ImGui::GetContentRegionAvail().x, a.y + 26 * u);
        ImGui::ItemAdd(ImRect(a, b), picker_id);
        on_picker = ImGui::IsItemFocused() && ImGui::GetCurrentContext()->NavCursorVisible;
        if (on_picker && !ImGui::IsPopupOpen("", ImGuiPopupFlags_AnyPopupId)) {
            auto key = [](ImGuiKey d, ImGuiKey s, ImGuiKey k) { return ImGui::IsKeyPressed(d) || ImGui::IsKeyPressed(s) || ImGui::IsKeyPressed(k); };
            int step = key(ImGuiKey_GamepadDpadRight, ImGuiKey_GamepadLStickRight, ImGuiKey_RightArrow)
                     - key(ImGuiKey_GamepadDpadLeft, ImGuiKey_GamepadLStickLeft, ImGuiKey_LeftArrow);
            to_cards = key(ImGuiKey_GamepadDpadDown, ImGuiKey_GamepadLStickDown, ImGuiKey_DownArrow) ||
                       ImGui::GetCurrentContext()->NavActivatePressedId == picker_id;
            int to = lv_pick_pos(style) + step;
            if (step && to >= 0 && to < LS_COUNT) picked = style = k_lpick[to];
            if (step || to_cards) ImGui::NavMoveRequestCancel();
        }
    }
    ImVec2 p0 = ImGui::GetCursorScreenPos(), avail = ImGui::GetContentRegionAvail();
    LAct acts[LV_MAX];
    int n = 0;
    float full_y = avail.y;
    bool from_types = false;
    if (game_is_yoshi()) {
        from_types = lv_types(p0, avail, u);  // (before the cards: they show what it picks)
        avail.y -= 34 * u;
        n = lv_yoshi(acts);
    }
    static int active = 2;  // (the mockup starts on Walk)
    lv_stage(style, acts, n, p0, avail, 40 * u, &active, picker_id, &on_picker, to_cards || from_types);
    g_lv_below = 0;
    avail.y = full_y;
    // ---- the picker: which drawing (owner 2026-12-09: a submenu, switched with ZL / ZR - L2 / R2, LT / RT - or Z / C, a click,
    // or Left / Right with the cursor on it)
    {
        static const char *const names[LS_COUNT] = {"Xbox Series", "DualSense", "Joy-Con", "Legion Go 2", "Steam Deck",
                                                    "Keyboard and Mouse"};  // (in the picker's order: k_lpick)
        static SubTabs bar;
        int k = sub_tabs(bar, names, LS_COUNT, lv_pick_pos(style), on_picker, p0, avail.x);  // (no nav: ##picker)
        if (k >= 0) picked = style = k_lpick[k];
    }

    ImGui::SetCursorScreenPos(p0);
    ImGui::Dummy(ImVec2(avail.x, fmaxf(1, avail.y - 1)));
}

// The Switch Pro Controller (overlay-menu/assets/controllers/gamepad-pro-nuevo.svg), in its own units, 1200 wide: on the
// players' screen, and on the Controls page with a part lit (a BIND_* input, -1 none)
static void lv_pro(LView v, int lit = -1) {
    v.ox += 500 * v.s, v.oy += 200 * v.s, v.s *= 0.3f, v.tx = -600, v.ty = -575, v.lw = 1 / 0.3f;
    for (int m = 0; m < 2; m++) {
        lv_half(v, 600, "M176 246 C184 188 232 154 300 150 L348 149 C372 149 386 158 391 176 L398 206 Z", m, kLgTrigger, kLvEdgeDim, 3, lit == (m ? BIND_ZR : BIND_ZL));
        lv_half(v, 600, "M140 280 C186 216 268 187 360 181 C373 180 382 182 392 187 L434 206 L440 236 L150 300 Z", m, kLgLgBumper, kLvEdge, 3, lit == (m ? BIND_R : BIND_L));
    }
    lv_gshape(v, "M600 194 L440 196 C326 200 204 232 143 278 C112 304 102 330 92 372 L48 596 C34 680 13 770 13 846 C14 932 62 996 122 996 "
                 "C170 996 200 962 222 920 L284 800 C300 770 318 755 352 755 L600 755 L848 755 C882 755 900 770 916 800 L978 920 "
                 "C1000 962 1030 996 1078 996 C1138 996 1186 932 1187 846 C1187 770 1166 680 1152 596 L1108 372 C1098 330 1088 304 1057 278 "
                 "C996 232 874 200 760 196 L600 194 Z", kLgDsPanel, kLvEdge, 3.4f);
    for (int m = 0; m < 2; m++)
        lv_half(v, 600, "M81 428 C118 520 226 664 311.25 766.25 C300.5 773.75 292 785 284 800 L222 920 C200 962 170 996 122 996 "
                        "C62 996 14 932 13 846 C13 770 34 680 48 596 Z", m, kLgDsCore, kLvEdge, 2.8f);
    for (int m = 0; m < 2; m++) {
        float x = m ? 755 : 277, y = m ? 586 : 424;
        lv_stick(v, x, y, 92, 64, m ? lit == BIND_RSTICK || lit >= BIND_RS_UP : lit == BIND_LSTICK || (lit >= BIND_LS_UP && lit < BIND_RS_UP));
        v.dl->AddCircle(lv_p(v, x, y), 48 * v.s, kLvWellEdge, 0, 2 * v.s);
    }
    lv_gshape(v, "M395 499 H443 Q450 499 450 506 V556 H500 Q507 556 507 563 V611 Q507 618 500 618 H450 V668 Q450 675 443 675 H395 Q388 675 "
                 "388 668 V618 H338 Q331 618 331 611 V563 Q331 556 338 556 H388 V506 Q388 499 395 499 Z", kLgLgBumper, kLvEdge, 2.8f,
              lit == BIND_UP || lit == BIND_DOWN || lit == BIND_LEFT || lit == BIND_RIGHT);
    static const float arrows[4][6] = {{419, 516.3f, 411.6f, 531.2f, 426.4f, 531.2f}, {489.7f, 587, 474.8f, 594.4f, 474.8f, 579.6f},
                                       {419, 657.7f, 426.4f, 642.8f, 411.6f, 642.8f}, {348.3f, 587, 363.2f, 579.6f, 363.2f, 594.4f}};
    for (const auto &t : arrows)
        v.dl->AddTriangleFilled(lv_p(v, t[0], t[1]), lv_p(v, t[2], t[3]), lv_p(v, t[4], t[5]), kLvGlyph);
    lv_gcircle(v, 455, 335, 27, kLgLgBtn, kLvEdge, 2.8f, lit == BIND_MINUS), lv_line(v, "M442.85 335 H467.15", kLvGlyph, 3.4f);
    lv_gcircle(v, 745, 335, 27, kLgLgBtn, kLvEdge, 2.8f, lit == BIND_PLUS), lv_line(v, "M732.85 335 H757.15 M745 322.85 V347.15", kLvGlyph, 3.4f);
    lv_grect(v, 494.5f, 401.5f, 46, 46, 6, kLgLgBtn, kLvEdge, 2.6f);
    v.dl->AddCircle(lv_p(v, 517.5f, 424.5f), 12.42f * v.s, kLvGlyph, 0, 2.6f * v.s);
    lv_gcircle(v, 684, 424, 31, kLgLgBtn, kLvEdge, 2.8f), lv_line(v, "M669 425 L684 411 L699 425 M673.5 422 V436 H694.5 V422", kLvGlyph, 3);
    static const struct { float x, y; const char *d; int in; } face[] = {
        {911, 345, "M898.25 328.5 L923.75 361.5 M923.75 328.5 L898.25 361.5", BIND_X}, {1003, 425, "M988.75 441.5 L1003 407.75 L1017.25 441.5 M994 431 H1012", BIND_A},
        {911, 505, "M900.5 488.5 V521.5 H912.5 C926.75 521.5 926.75 504.25 912.5 504.25 H900.5 M912.5 504.25 C924.5 504.25 924.5 488.5 912.5 488.5 H900.5", BIND_B},
        {819, 425, "M804.75 408.5 L819 426.5 L833.25 408.5 M819 426.5 V442.25", BIND_Y}};
    for (auto &k : face) lv_gcircle(v, k.x, k.y, 43, kLgLgBtn, kLvEdge, 2.8f, lit == k.in), lv_line(v, k.d, kLvGlyph, 3);
}
// The players' screen (menu.mm pick_draw): a device's drawing, as the Layout tab's but nothing lit and no halo, fitted in the box
// a-b. style: 0 the Xbox-style, 1 the DualSense-style, 2 the Joy-Con, 3 the keyboard with the mouse beside it (its keys plain,
// none named), LS_COUNT the Pro Controller
extern "C" void controls_device_draw(ImDrawList *dl, ImVec2 a, ImVec2 b, int style) {
    // (each drawing's extent on the 1000 x 410 stage)
    static const float box[LS_COUNT + 1][4] = {{322, 62, 682, 338}, {320, 70, 680, 330}, {378, 66, 622, 345}, {304, 47, 801, 205},
                                           {312, 100, 688, 298}, {314, 116, 686, 284}, {324, 72, 676, 327}};
    if (style < 0 || style > LS_COUNT) style = LS_XBOX;
    const float *bx = box[style];
    float s = fminf((b.x - a.x) / (bx[2] - bx[0]), (b.y - a.y) / (bx[3] - bx[1]));
    LView v = {dl, (a.x + b.x) * 0.5f - (bx[0] + bx[2]) * 0.5f * s, (a.y + b.y) * 0.5f - (bx[1] + bx[3]) * 0.5f * s, s, 0, 0};
    auto off = [](int) { return false; };
    g_lv_plain = true;
    if (style == LS_XBOX) lv_xbox(v, off);
    else if (style == LS_DUALSENSE) lv_dualsense(v, off);
    else if (style == LS_JOYCON) lv_joycon(v, off);
    else if (style == LS_LEGION) lv_legion(v, off);
    else if (style == LS_DECK) lv_deck(v, off);
    else if (style == LS_COUNT) lv_pro(v);
    else {
        ImVec2 num(0, 0);
        std::vector<LKey> keys = lv_keys(off, &num);
        lv_keyboard(v, off, off, keys, num, ImVec2(1369, 449.5f));  // (the mouse beside the keyboard, level with it)
    }
    g_lv_plain = false;
}

// ---- The in-game menu's Controls tab (owner 2026-12-24, the mockup build/maqueta-menu: as an emulator's): the Switch's
// controller in the middle and, on its sides, what drives each of its inputs - the controller's button (one set for every
// controller, by the buttons' places, shown as the connected one's) or the key, a tab each. A / a click on a row, or on the
// drawing's button, takes the next press. The rows' order, and each input's place on the drawing (r: a round button's radius)
struct MapIn { int slot; float x, y, r; };
static const MapIn k_map[2][12] = {
    {{BIND_ZL, 285, 170}, {BIND_L, 240, 225}, {BIND_MINUS, 455, 335, 27}, {BIND_LS_UP, 277, 370}, {BIND_LS_DOWN, 277, 478},
     {BIND_LS_LEFT, 223, 424}, {BIND_LS_RIGHT, 331, 424}, {BIND_LSTICK, 277, 424}, {BIND_UP, 419, 524}, {BIND_DOWN, 419, 650},
     {BIND_LEFT, 356, 587}, {BIND_RIGHT, 482, 587}},
    {{BIND_ZR, 915, 170}, {BIND_R, 960, 225}, {BIND_PLUS, 745, 335, 27}, {BIND_X, 911, 345, 43}, {BIND_A, 1003, 425, 43},
     {BIND_B, 911, 505, 43}, {BIND_Y, 819, 425, 43}, {BIND_RS_UP, 755, 532}, {BIND_RS_DOWN, 755, 640}, {BIND_RS_LEFT, 701, 586},
     {BIND_RS_RIGHT, 809, 586}, {BIND_RSTICK, 755, 586}}};
extern "C" void controls_map_page(void) {
    ImDrawList *dl = ImGui::GetWindowDrawList();
    ImFont *f = ImGui::GetFont();
    ImGuiContext *g = ImGui::GetCurrentContext();
    const float u = ov_unit(), ln = ov_line(u);
    static int dev = BIND_DEV_PAD, side, at;        // the tab; the lit row's column and place in it (-1: the button under them)
    static std::string say;                          // (under the controller: what the last change did)
    bind_capture_active(&g_cap_dev, &g_cap_slot, &g_cap_ms);
    {   // a finished change: kept in settings.ini at once
        static int seen = -1;
        int rdev, rslot, rother, serial, kind = bind_last_result(&rdev, &rslot, &rother, &serial);
        if (seen < 0) seen = serial;
        if (serial != seen && rdev < BIND_DEV_ACT_PAD) {
            if (kind == 1 || kind == 2 || kind == 5) settings_save(), dev = rdev;  // (a key pressed for a controller's button is the keyboard's: bindings.c)
            char t[160] = "";
            if (kind == 2) snprintf(t, sizeof t, tr_fmt("%s is now unassigned."), tr(bind_input_name(rother)));
            say = kind == 5 ? tr("Default values restored.") : t;
        }
        seen = serial;
    }
    const bool busy = ImGui::IsPopupOpen("", ImGuiPopupFlags_AnyPopupId) || g_cap_dev >= 0;
    auto key = [&](ImGuiKey d, ImGuiKey s, ImGuiKey k) { return !busy && (ImGui::IsKeyPressed(d) || ImGui::IsKeyPressed(s) || ImGui::IsKeyPressed(k)); };
    const bool up = key(ImGuiKey_GamepadDpadUp, ImGuiKey_GamepadLStickUp, ImGuiKey_UpArrow), down = key(ImGuiKey_GamepadDpadDown, ImGuiKey_GamepadLStickDown, ImGuiKey_DownArrow),
               left = key(ImGuiKey_GamepadDpadLeft, ImGuiKey_GamepadLStickLeft, ImGuiKey_LeftArrow), right = key(ImGuiKey_GamepadDpadRight, ImGuiKey_GamepadLStickRight, ImGuiKey_RightArrow);
    auto show = [&](int d) { if (d != dev) dev = d, say.clear(), at = 0; };
    if (!busy && (ImGui::IsKeyPressed(ImGuiKey_GamepadR2, false) || ImGui::IsKeyPressed(ImGuiKey_C, false) ||
                  ImGui::IsKeyPressed(ImGuiKey_GamepadL2, false) || ImGui::IsKeyPressed(ImGuiKey_Z, false))) show(!dev);
    auto focus = [&](ImGuiID id) { ImGui::NavMoveRequestCancel(), ImGui::SetFocusID(id, ImGui::GetCurrentWindow()), ImGui::SetNavCursorVisible(true); };

    const ImVec2 p0 = ImGui::GetCursorScreenPos(), avail = ImGui::GetContentRegionAvail();
    // ---- the tabs: one stop of the cursor, first, as Layout's (Left / Right change them, Down goes to the rows)
    const ImGuiID tabs_id = ImGui::GetID("##device"), reset_id = ImGui::GetID("##reset");
    ImGui::ItemAdd(ImRect(p0, ImVec2(p0.x + avail.x, p0.y + 26 * u)), tabs_id);
    const bool on_tabs = ImGui::IsItemFocused() && g->NavCursorVisible;
    bool to_rows = false;
    if (on_tabs) {
        if (left || right) show(right), ImGui::NavMoveRequestCancel();
        to_rows = down || (!busy && g->NavActivatePressedId == tabs_id);
    }
    // ---- the rows
    MapIn rows[2][12];
    int n = 0;
    for (int c = 0; c < 2; c++) {
        n = 0;
        for (const MapIn &m : k_map[c]) if (dev == BIND_DEV_KEY || m.slot < BIND_PAD_COUNT) rows[c][n++] = m;  // (the sticks are the controller's own)
    }
    if (at >= n) at = n - 1;
    const float top = 34 * u, foot = 38 * u, body = avail.y - top - foot, cw = fminf(232 * u, avail.x * 0.27f), rh = fminf((dev == BIND_DEV_KEY ? 28 : 34) * u, body / n);
    const float ry = p0.y + top + (body - n * rh) * 0.5f, cx[2] = {p0.x, p0.x + avail.x - cw};
    int pick = -1;
    ImGuiID ids[2][12];
    int fc = -1, fi = -1;
    ImGui::PushStyleColor(ImGuiCol_NavCursor, ImVec4(0, 0, 0, 0));
    for (int c = 0; c < 2; c++)
        for (int i = 0; i < n; i++) {
            ImGui::SetCursorScreenPos(ImVec2(cx[c], ry + i * rh));
            ImGui::PushID(rows[c][i].slot);
            const bool hit = ImGui::InvisibleButton("##in", ImVec2(cw, rh), ImGuiButtonFlags_EnableNav);
            ImGui::PopID();
            ids[c][i] = ImGui::GetItemID();
            if (ImGui::IsItemFocused() && g->NavCursorVisible) fc = c, fi = i;
            if (hit) side = c, at = i, pick = rows[c][i].slot;
        }
    // ---- under them: back to the defaults
    const float bw = 206 * u, bh = 26 * u;
    const ImVec2 ba(p0.x + (avail.x - bw) * 0.5f, p0.y + avail.y - bh - 4 * u), bb(ba.x + bw, ba.y + bh);
    const bool plain = bind_is_default(dev);
    ImGui::SetCursorScreenPos(ba);
    ImGui::ItemSize(ImVec2(bw, bh));
    ImGui::ItemAdd(ImRect(ba, bb), reset_id);
    bool bhov, bheld;
    const bool reset = ImGui::ButtonBehavior(ImRect(ba, bb), reset_id, &bhov, &bheld);
    const bool on_reset = g->NavId == reset_id && g->NavCursorVisible;
    ImGui::PopStyleColor();
    if (reset && !plain) bind_capture_cancel(), bind_reset(dev);
    // ---- the cursor: Up / Down in its column, Left / Right to the other one at that height
    if (to_rows) focus(ids[side][at < 0 ? 0 : at]), fc = side, fi = at < 0 ? 0 : at;
    else if (fc >= 0 && (up || down || left || right)) {
        say.clear();
        if (left || right) focus(ids[fc = right][fi]);
        else if (up) { if (fi) focus(ids[fc][--fi]); else focus(tabs_id), fc = -1; }
        else if (fi + 1 < n) focus(ids[fc][++fi]);
        else focus(reset_id), fc = -1, at = -1;
    } else if (on_reset && (up || down || left || right)) {
        if (up) focus(ids[fc = side][fi = n - 1]);
        else ImGui::NavMoveRequestCancel();
    }
    if (fc >= 0) side = fc, at = fi;
    // ---- the controller; a click on a part of it: its row
    const float room = avail.x - 2 * cw - 2 * 42 * u, s = fminf(room, fminf(352 * u, (body - 40 * u) * 1200 / 890)) / 360;
    LView v = {dl, p0.x + avail.x * 0.5f - 500 * s, p0.y + top + (body - 24 * u) * 0.5f - 200 * s, s, 0, 0};
    auto place = [&](float x, float y) { return ImVec2(v.ox + (500 + (x - 600) * 0.3f) * s, v.oy + (200 + (y - 575) * 0.3f) * s); };
    const ImVec2 m = ImGui::GetIO().MousePos;
    if (!busy && ImGui::IsWindowHovered() && ImGui::IsMouseReleased(ImGuiMouseButton_Left) && pick < 0) {
        float best = 46 * 0.3f * s;  // (the nearest input's middle, within a button's radius)
        for (int c = 0; c < 2; c++)
            for (int i = 0; i < n; i++) {
                const ImVec2 q = place(rows[c][i].x, rows[c][i].y);
                const float d = hypotf(q.x - m.x, q.y - m.y);
                if (d < best) best = d, side = c, at = i, pick = rows[c][i].slot;
            }
        if (pick >= 0) ImGui::SetFocusID(ids[side][at], ImGui::GetCurrentWindow());
    }
    if (pick >= 0) {
        say.clear();
        if (g_cap_dev == dev && g_cap_slot == pick) bind_capture_cancel();
        else bind_capture_begin(dev, pick);
        bind_capture_active(&g_cap_dev, &g_cap_slot, &g_cap_ms);
    }
    const MapIn *lit = at >= 0 ? &rows[side][at] : NULL;
    lv_pro(v, lit ? lit->slot : -1);
    if (lit) {  // the line from its row
        const ImVec2 q = place(lit->x + (side ? lit->r : -lit->r), lit->y);
        const float y = ry + (at + 0.5f) * rh, x0 = side ? cx[1] : cx[0] + cw, dx = side ? -1 : 1;
        const ImVec2 pts[4] = {ImVec2(x0, y), ImVec2(x0 + dx * 20 * u, y), ImVec2(x0 + dx * 36 * u, q.y), q};
        dl->AddPolyline(pts, 4, ov_col(OV_ACCENT, 0.26f), 0, 4 * u);
        dl->AddPolyline(pts, 4, ov_col(OV_ACCENT_BRIGHT), 0, 1.5f * u);
        if (!lit->r) dl->AddCircleFilled(q, 3.4f * u, ov_col(OV_ACCENT_BRIGHT));
    }
    // ---- the rows, drawn: the name outside, what drives it by the controller
    for (int c = 0; c < 2; c++)
        for (int i = 0; i < n; i++) {
            const ImVec2 a(cx[c], ry + i * rh), b(a.x + cw, a.y + rh);
            const bool on = c == side && i == at;
            const float cy = (a.y + b.y) * 0.5f, ix = c ? a.x + 10 * u : b.x - 10 * u;
            if (on) {
                const ImU32 hi = ov_col(OV_ACCENT, 0.22f), lo = ov_col(OV_ACCENT, 0.05f);
                dl->AddRectFilledMultiColor(a, b, c ? lo : hi, c ? hi : lo, c ? hi : lo, c ? lo : hi);
                dl->AddRectFilled(ImVec2(c ? b.x - 2 * u : a.x, a.y), ImVec2(c ? b.x : a.x + 2 * u, b.y), ov_col(OV_ACCENT));
            } else if (!busy && ImGui::IsWindowHovered() && m.x >= a.x && m.x < b.x && m.y >= a.y && m.y < b.y)
                dl->AddRectFilled(a, b, ov_col(255, 255, 255, 0.05f));
            dl->AddRectFilled(ImVec2(a.x, b.y - ln), b, ov_col(255, 255, 255, 0.11f));
            const char *t = tr(bind_input_name(rows[c][i].slot));
            const float lroom = cw - (g_cap_dev == dev && g_cap_slot == rows[c][i].slot ? 124 : 84) * u;
            float fs = 12.5f * u, tw = f->CalcTextSizeA(fs, FLT_MAX, 0, t).x;
            if (tw > lroom && tw > 0) fs *= fmaxf(0.7f, lroom / tw), tw = f->CalcTextSizeA(fs, FLT_MAX, 0, t).x;
            ov_text(dl, f, fs, ImVec2(c ? b.x - 10 * u - tw : a.x + 10 * u, cy - fs * 0.5f), on ? ov_col(255, 255, 255) : ov_col(214, 215, 218), t);
            bind_slot_draw(dl, ix, cy, !c, dev, rows[c][i].slot);
        }
    {   // the button, and the line above it
        const char *t = tr(dev == BIND_DEV_KEY ? "Reset keyboard to defaults" : "Reset controller to defaults");
        float fs = 12 * u, tw = f->CalcTextSizeA(fs, FLT_MAX, 0, t).x;
        if (tw > bw - 16 * u) fs *= (bw - 16 * u) / tw, tw = bw - 16 * u;
        if (on_reset) dl->AddRectFilled(ba, bb, ov_col(OV_ACCENT, 0.14f));
        dl->AddRect(ba, bb, on_reset ? ov_col(OV_ACCENT) : ov_col(255, 255, 255, bhov && !plain ? 0.45f : 0.22f), 0, 0, ln);
        ov_text(dl, f, fs, ImVec2((ba.x + bb.x - tw) * 0.5f, (ba.y + bb.y - fs) * 0.5f), plain ? ov_col(110, 112, 117) : ov_col(229, 229, 229), t);
        const char *w = g_cap_dev >= 0 ? tr("Esc cancels") : say.c_str();
        fs = 12 * u, tw = f->CalcTextSizeA(fs, FLT_MAX, 0, w).x;
        ov_text(dl, f, fs, ImVec2(p0.x + (avail.x - tw) * 0.5f, p0.y + top + body - 18 * u), ov_col(181, 183, 188), w);
    }
    {
        static const char *const names[2] = {"Controller", "Keyboard and Mouse"};
        static SubTabs bar;
        const int k = sub_tabs(bar, names, 2, dev, on_tabs, p0, avail.x);  // (no nav: ##device)
        if (k >= 0 && !busy) show(k);
    }
    ImGui::SetCursorScreenPos(p0);
    ImGui::Dummy(ImVec2(avail.x, fmaxf(1, avail.y - 1)));
}
