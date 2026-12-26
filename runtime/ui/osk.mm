// On-screen keyboard (see osk.h). A controller has no keys to type with, and ImGui only starts text entry on a
// gamepad's Y (A on a field did nothing): A on any of our text fields opens this keyboard instead.
//
// One keyboard at a time (one ImGui UI runs: the in-game overlay, on one thread). It is a modal
// popup at the root of the UI, so the menu behind sees "a popup is open" and B / Esc / L / R don't act on it.
#include <ctype.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <atomic>
#include <string>

#include "imgui.h"
#include "imgui_internal.h"
#include "osk.h"
#include "i18n.h"
#include "theme.h"
#include "pages.h"

static struct {
    int open;                        // a field's keyboard is up
    ImGuiID field;                   // the field it types for
    char *buf;                       // ... and its buffer (static in every caller: written on OK)
    size_t size;
    ImGuiInputTextFlags flags;
    char text[128], title[96];
    bool appearing, nav_kbd_off;
    ImGuiID done_field;              // answered: reported by that field's next ui_input_text
    int done, done_frame;            // 1 OK, -1 cancelled; when (a field gone by then never hears of it)
} s;
static std::atomic<bool> s_cancel_req{false};
static bool s_cancelled_now;

bool osk_is_open(void) { return s.open != 0; }
void osk_cancel(void) { s_cancel_req = true; }

bool ui_text_busy(void) {
    ImGuiContext *g = ImGui::GetCurrentContext();
    return s.open || (g && (g->IO.WantTextInput || g->WantTextInputNextFrame == 1));
}

bool ui_input_text_cancelled(void) { return s_cancelled_now; }

// (test) RECOMP_FIELD_FOCUS=<label>:<n>[:edit]: the n-th time field <label> is drawn it gets the nav cursor (a
// controller's A - RECOMP_HOST_INPUT sdlpad:east - then opens the keyboard); :edit starts typing in it instead.
static int test_focus(const char *label) {
    static const char *spec = getenv("RECOMP_FIELD_FOCUS");
    static int count;
    if (!spec) return 0;
    const char *c = strchr(spec, ':');
    if (!c || strncmp(spec, label, (size_t)(c - spec)) || label[c - spec]) return 0;
    if (++count != atoi(c + 1)) return 0;
    return strstr(c + 1, ":edit") ? 2 : 1;
}

bool ui_input_text(const char *label, char *buf, size_t size, ImGuiInputTextFlags flags, const char *hint, const char *title) {
    ImGuiContext &g = *GImGui;
    int test = test_focus(label);
    if (test == 2) ImGui::SetKeyboardFocusHere();
    bool r = hint ? ImGui::InputTextWithHint(label, hint, buf, size, flags) : ImGui::InputText(label, buf, size, flags);
    ImGuiID id = ImGui::GetItemID();
    if (test == 1) { ImGui::FocusItem(); ImGui::SetNavCursorVisible(true); }
    // (and in view for the screenshots for a few frames: the focus' own scroll misses on a NavFlattened page)
    static ImGuiID in_view_id;
    static int in_view;
    if (test) in_view_id = id, in_view = 10;
    if (in_view_id == id && in_view > 0 && in_view--) ImGui::SetScrollHereY(0.5f);
    if (test) fprintf(stderr, "[osk] test: %s field %s\n", test == 2 ? "typing in" : "cursor on", label);
    static std::string last;  // (test runs: what the field holds, as it changes)
    const char *tf = getenv("RECOMP_FIELD_FOCUS");
    if (tf && !strncmp(tf, label, strlen(label)) && tf[strlen(label)] == ':' && last != buf) { last = buf; fprintf(stderr, "[osk] test: %s = \"%s\"%s\n", label, buf, g.ActiveId == id ? " (typing)" : ""); }
    s_cancelled_now = false;
    if (s.done && s.done_field == id && ImGui::GetFrameCount() - s.done_frame <= 1) {
        if (s.done > 0) r = true;
        else s_cancelled_now = true;
        s.done = 0, s.done_field = 0;
    }
    // activated from the controller: A (ImGui's "activate", which leaves a text field alone), Y (its "input"), or a
    // focus request (SetKeyboardFocusHere) while the controller drives the menu. A mouse click types directly.
    bool by_nav = g.NavActivateId == id || (ImGui::IsItemActivated() && g.ActiveIdSource != ImGuiInputSource_Mouse);
    if (by_nav && g.NavInputSource == ImGuiInputSource_Gamepad && !s.open && !(flags & ImGuiInputTextFlags_ReadOnly)) {
        if (g.ActiveId == id) ImGui::ClearActiveID();
        s.open = 1, s.appearing = true, s.done = 0;
        s.field = id, s.buf = buf, s.size = size, s.flags = flags;
        snprintf(s.text, sizeof s.text, "%s", buf);
        snprintf(s.title, sizeof s.title, "%s", title ? title : hint ? hint : "Enter text");
        r = false;
    }
    return r;
}

int osk_keys(ImVec2 at, float w, char *text, size_t cap, int max_chars, bool appearing, int fam, bool upper_first) {
    static bool upper = true;
    if (appearing) upper = upper_first;
    ImGuiIO &io = ImGui::GetIO();
    // B cancels, the left button (X, Square) deletes: owning them keeps ImGui's nav from seeing them (B dropped the cursor off the keys)
    ImGuiID own = ImGui::GetID("##oskkeys");
    ImGui::SetKeyOwner(ImGuiKey_GamepadFaceRight, own);
    ImGui::SetKeyOwner(ImGuiKey_GamepadFaceLeft, own);
    if (max_chars <= 0 || max_chars > (int)cap - 1) max_chars = (int)cap - 1;
    int len = (int)strlen(text), r = 0;
    auto add = [&](char ch) { if (len < max_chars) text[len++] = ch, text[len] = 0; };
    auto del = [&]() { if (len > 0) text[--len] = 0; };

    // typed on a keyboard while it's up: straight into the text
    for (ImWchar c : io.InputQueueCharacters) if (c >= 0x20 && c < 0x7f) add((char)c);
    io.InputQueueCharacters.resize(0);
    if (ImGui::IsKeyPressed(ImGuiKey_Backspace)) del();
    if (ImGui::IsKeyPressed(ImGuiKey_Enter, false) || ImGui::IsKeyPressed(ImGuiKey_KeypadEnter, false)) r = 1;
    if (ImGui::IsKeyPressed(ImGuiKey_Escape, false)) r = -1;
    if (ImGui::IsKeyPressed(ImGuiKey_GamepadStart, false)) r = 1;
    if (ImGui::IsKeyPressed(ImGuiKey_GamepadFaceRight, 0, own)) r = -1;
    if (ImGui::IsKeyPressed(ImGuiKey_GamepadFaceLeft, ImGuiInputFlags_Repeat, own)) del();

    ImDrawList *dl = ImGui::GetWindowDrawList();
    float u = ov_unit(), fh = 34 * u, fs = 16 * u, ln = fmaxf(1, 1.3f * u);
    // the text so far, and how much of it there may be
    dl->AddRect(at, ImVec2(at.x + w, at.y + fh), ov_col(255, 255, 255, 0.22f), 0, 0, ln);
    dl->AddText(ImGui::GetFont(), fs, ImVec2(at.x + 12 * u, at.y + (fh - fs) * 0.5f), kWhiteCol, text);
    float cx = at.x + 12 * u + pg_w(fs, text) + 2 * u;
    dl->AddRectFilled(ImVec2(cx, at.y + 9 * u), ImVec2(cx + 1.3f * u, at.y + fh - 9 * u), kAccCol);
    char n[32];
    snprintf(n, sizeof n, "%d / %d", len, max_chars);
    dl->AddText(ImGui::GetFont(), 11 * u, ImVec2(at.x + w - 12 * u - pg_w(11 * u, n), at.y + (fh - 11 * u) * 0.5f), kDimCol, n);
    static const char *rows_u[] = {"1234567890", "QWERTYUIOP", "ASDFGHJKL'", "ZXCVBNM-.!"};
    static const char *rows_l[] = {"1234567890", "qwertyuiop", "asdfghjkl'", "zxcvbnm-.!"};
    const char **rows = upper ? rows_u : rows_l;
    const float gap = 4 * u, kw = (w - 9 * gap) / 10, kh = 27 * u;
    float y = at.y + fh + 10 * u;
    auto key = [&](const char *id, const char *label, int col, int span, bool main) {
        ImVec2 a(at.x + col * (kw + gap), y), b(a.x + span * kw + (span - 1) * gap, y + kh);
        bool lit;
        bool hit = pg_item(id, a, ImVec2(b.x - a.x, kh), true, main, &lit);
        pg_box(dl, a, b, lit);
        float s = (span > 1 ? 11.5f : 13) * u, tw = pg_w(s, label), room = b.x - a.x - 6 * u;
        if (tw > room) s *= room / tw;
        pg_center(dl, (a.x + b.x) * 0.5f, y + (kh - s) * 0.5f, s, lit ? kWhiteCol : ov_col(213, 215, 219), label);
        return hit;
    };
    if (appearing) g_pg_focus = 4;  // (cursor shown: else the first A only reveals it)
    for (int row = 0; row < 4; row++, y += kh + gap)
        for (int i = 0; i < 10; i++) {
            char lbl[8] = {rows[row][i], 0}, id[16];
            snprintf(id, sizeof id, "k%d", row * 10 + i);
            if (key(id, lbl, i, 1, row == 1 && i == 0)) add(rows[row][i]);
        }
    if (key("case", upper ? "abc" : "ABC", 0, 2, false)) upper = !upper;
    if (key("space", tr("Space"), 2, 4, false) && len > 0) add(' ');
    if (key("del", tr("Erase"), 6, 2, false)) del();
    if (key("ok", tr("OK"), 8, 2, false)) r = 1;
    y += kh + gap;
    pg_hints(ImVec2(at.x, y + 6 * u), w, {{fam == 2 ? "Cross" : "A", "Select"}, {fam == 2 ? "Square" : fam == 0 ? "Y" : "X", "Erase"},
                                          {fam == 2 ? "Options" : fam == 1 || fam == 3 ? "Menu" : "Plus", "OK"},
                                          {fam == 2 ? "Circle" : "B", "Cancel"}}, fam);
    return r;
}

// close it (and give the keyboard back to ImGui's navigation)
static void finish(int result) {
    if (result > 0 && s.buf && s.size) {
        if (s.flags & ImGuiInputTextFlags_CharsUppercase)
            for (char *p = s.text; *p; p++) *p = (char)toupper((unsigned char)*p);
        snprintf(s.buf, s.size, "%s", s.text);
    }
    s.done = result, s.done_field = s.field, s.done_frame = ImGui::GetFrameCount();
    s.open = 0, s.buf = NULL;
    if (s.nav_kbd_off) ImGui::GetIO().ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard;
    s.nav_kbd_off = false;
}

void osk_draw(int fam) {
    bool cancel = s_cancel_req.exchange(false);
    if (!s.open) return;
    ImGuiIO &io = ImGui::GetIO();
    ImGuiContext &g = *GImGui;
    if (!ImGui::IsPopupOpen("##osk")) {
        ImGui::OpenPopup("##osk");
        s.appearing = true;
        // keys typed while it's up are text: Space / Enter / arrows must not also press the focused key
        if (io.ConfigFlags & ImGuiConfigFlags_NavEnableKeyboard) { io.ConfigFlags &= ~ImGuiConfigFlags_NavEnableKeyboard; s.nav_kbd_off = true; }
    }
    g.WantTextInputNextFrame = 1;  // (typing stays on: the backends keep text input enabled; ui_text_busy)
    ImVec2 at;
    float w;
    if (!pg_dialog("##osk", true, s.title, NULL, 14 + kOskH, &at, &w)) {
        finish(-1);
        return;
    }
    int max = (int)(s.size < sizeof s.text ? s.size : sizeof s.text) - 1;
    int r = cancel ? -1 : osk_keys(ImVec2(at.x, at.y + 14 * ov_unit()), w, s.text, sizeof s.text, max, s.appearing, fam);
    s.appearing = false;
    if (r) {
        ImGui::CloseCurrentPopup();
        finish(r);
    }
    pg_dialog_end(true);
}
