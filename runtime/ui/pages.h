// The parts of the program's pages and small windows (owner 2026-12-24 / 25, build/maqueta-setup and build/maqueta-ventanas):
// the installer, the shaders, the errors (setup.mm), and the questions and notices over the game (menu.mm). One border on
// each thing: the accent where the cursor is, grey elsewhere. Sizes in ov_unit()s (theme.h).
#pragma once
#include <math.h>
#include <string.h>
#include <initializer_list>
#include <utility>
#include "imgui.h"
#include "imgui_internal.h"
#include "theme.h"
#include "i18n.h"

static const ImU32 kDimCol = ov_col(154, 156, 161);
enum { IC_FOLDER, IC_CHECK, IC_CROSS, IC_PLUS, IC_RUN, IC_DOT, IC_ERROR };
static const ImU32 kAccCol = ov_col(OV_ACCENT), kBadCol = ov_col(255, 153, 140), kInkCol = ov_col(10, 10, 10);
static const ImU32 kWhiteCol = ov_col(255, 255, 255), kBodyCol = ov_col(198, 200, 205);
static inline void pg_icon(ImDrawList *dl, int kind, ImVec2 c, float size, ImU32 col) {  // centred at c; drawn on a 24 grid
    float k = size / 24, th = fmaxf(1, 2.2f * k);
    auto at = [&](float x, float y) { return ImVec2(c.x + (x - 12) * k, c.y + (y - 12) * k); };
    if (kind == IC_FOLDER) {
        ImVec2 p[] = {at(2.5f, 5), at(9.5f, 5), at(11.5f, 8), at(21.5f, 8), at(21.5f, 19), at(2.5f, 19)};
        dl->AddPolyline(p, 6, col, ImDrawFlags_Closed, th);
    } else if (kind == IC_CHECK) {
        ImVec2 p[] = {at(4, 12.5f), at(9.5f, 18), at(20, 7)};
        dl->AddPolyline(p, 3, col, 0, th);
    } else if (kind == IC_CROSS) {
        dl->AddLine(at(5.5f, 5.5f), at(18.5f, 18.5f), col, th), dl->AddLine(at(18.5f, 5.5f), at(5.5f, 18.5f), col, th);
    } else if (kind == IC_PLUS) {
        dl->AddLine(at(12, 4), at(12, 20), col, th), dl->AddLine(at(4, 12), at(20, 12), col, th);
    } else if (kind == IC_RUN) {
        dl->AddTriangleFilled(at(7, 4.5f), at(19, 12), at(7, 19.5f), col);
    } else if (kind == IC_ERROR) {
        dl->AddCircle(c, 10 * k, col, 64, 1.6f * k);
        dl->AddLine(at(12, 7), at(12, 13.2f), col, 1.8f * k);
        dl->AddCircleFilled(at(12, 16.7f), 1.05f * k, col);
    } else {
        dl->AddCircleFilled(c, 3 * k, col);
    }
}
static inline float pg_w(float fs, const char *s) { return ImGui::GetFont()->CalcTextSizeA(fs, FLT_MAX, 0, s).x; }
static inline void pg_center(ImDrawList *dl, float cx, float y, float fs, ImU32 col, const char *s) {
    dl->AddText(ImGui::GetFont(), fs, ImVec2(cx - pg_w(fs, s) * 0.5f, y), col, s);
}
// wrapped text with the mockup's line height (1.5); returns its height. dl NULL: measured only
static inline float pg_wrap(ImDrawList *dl, ImVec2 at, float w, float fs, ImU32 col, const char *s, bool center = false) {
    ImFont *f = ImGui::GetFont();
    float y = 0, lh = fs * 1.5f;
    for (const char *end = s + strlen(s); s < end;) {
        const char *nl = (const char *)memchr(s, '\n', (size_t)(end - s)), *stop = nl ? nl : end;
        const char *e = f->CalcWordWrapPositionA(fs / f->FontSize, s, stop, w);
        if (e < stop && e > s && e[-1] == '.' && *e != ' ')  // (ImGui breaks after a full stop, also inside "1.4.2": back to the space)
            for (const char *b = e; b > s; b--) if (*b == ' ') { e = b; break; }
        if (e == s && s < stop) e++;
        if (dl) {
            float x = center ? (w - f->CalcTextSizeA(fs, FLT_MAX, 0, s, e).x) * 0.5f : 0;
            dl->AddText(f, fs, ImVec2(at.x + x, at.y + y + (lh - fs) * 0.5f), col, s, e);
        }
        y += lh;
        for (s = e; s < end && *s == ' '; s++) {}
        if (s < end && *s == '\n') s++;
    }
    return y;
}
// An item of the page: its place, whether the cursor is on it, true when activated. The mouse moves the same cursor, so
// only one item is ever lit. main: the one that gets the cursor when the page changes.
extern int g_pg_focus;  // frames left of that: ImGui answers the old page's lost cursor a frame later, with the first item
static inline bool pg_item(const char *id, ImVec2 at, ImVec2 size, bool enabled, bool main, bool *lit) {
    ImGuiContext *g = ImGui::GetCurrentContext();
    ImGui::SetCursorScreenPos(at);
    ImGui::BeginDisabled(!enabled);
    ImGui::PushStyleColor(ImGuiCol_NavCursor, ImVec4(0, 0, 0, 0));  // (drawn by the item itself)
    bool r = ImGui::InvisibleButton(id, size, ImGuiButtonFlags_EnableNav);
    ImGui::PopStyleColor();
    ImGui::EndDisabled();
    ImGuiID iid = ImGui::GetItemID();
    ImVec2 md = ImGui::GetIO().MouseDelta;
    bool over = enabled && ImGui::IsItemHovered() && (md.x || md.y);
    if (enabled && ((main && (g_pg_focus || !g->NavId)) || (over && g->NavId != iid))) {
        ImGui::SetFocusID(iid, ImGui::GetCurrentWindow());
        if (over) g_pg_focus = 0;
    }
    if (g->NavId == iid) ImGui::SetNavCursorVisible(true);
    *lit = enabled && g->NavId == iid;
    return r && enabled;
}
static inline void pg_box(ImDrawList *dl, ImVec2 a, ImVec2 b, bool lit) {
    ImU32 lo = ov_col(OV_ACCENT, 0.30f), hi = ov_col(OV_ACCENT, 0.06f);
    if (lit) dl->AddRectFilledMultiColor(a, b, hi, hi, lo, lo);
    dl->AddRect(a, b, lit ? kAccCol : ov_col(255, 255, 255, 0.22f), 0, 0, fmaxf(1, 1.3f * ov_unit()));
}
static inline bool pg_button(const char *label, ImVec2 at, float w, bool enabled, bool main = true) {
    float u = ov_unit(), h = 36 * u, fs = 14 * u;
    bool lit;
    bool r = pg_item(label, at, ImVec2(w, h), enabled, main, &lit);
    ImDrawList *dl = ImGui::GetWindowDrawList();
    ImVec2 b(at.x + w, at.y + h);
    pg_box(dl, at, b, lit);
    pg_center(dl, at.x + w * 0.5f, at.y + (h - fs) * 0.5f, fs, !enabled ? ov_col(112, 115, 121) : lit ? kWhiteCol : ov_col(213, 215, 219), tr(label));
    return r;
}

// ---- A small window in the middle, over whatever is behind it darkened: a title, a few lines, then body_h units of the
// caller's own. modal: an ImGui popup (over a page with a cursor of its own). true: drawn - *at is where the body goes, *w its
// width; end with pg_dialog_end. The cursor goes to the button marked `main` when it opens.
static const float kDlgW = 444, kDlgPad = 27;
static inline bool pg_dialog(const char *id, bool modal, const char *title, const char *lead, float body_h, ImVec2 *at, float *w) {
    float u = ov_unit();
    ImVec2 ds = ImGui::GetIO().DisplaySize;
    float W = fminf(ds.x - 24 * u, kDlgW * u), in = W - 2 * kDlgPad * u, fs = 17 * u;
    float tw = pg_w(fs, title);
    if (tw > in) fs *= in / tw;
    float lh = lead && *lead ? 8 * u + pg_wrap(NULL, ImVec2(0, 0), in, 12.5f * u, 0, lead) : 0;
    float H = (2 * 23 + 20 + body_h) * u + lh;
    static ImGuiID open_id;
    static int open_frame;
    if (open_id != ImGui::GetID(id) || ImGui::GetFrameCount() - open_frame > 1) open_id = ImGui::GetID(id), g_pg_focus = 4;
    else if (g_pg_focus > 0) g_pg_focus--;
    open_frame = ImGui::GetFrameCount();
    if (modal && !ImGui::IsPopupOpen(id)) ImGui::OpenPopup(id);
    ImVec2 p(floorf((ds.x - W) * 0.5f), floorf((ds.y - H) * 0.5f));
    ImGui::SetNextWindowPos(p);
    ImGui::SetNextWindowSize(ImVec2(W, H));
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0, 0));
    ImGui::PushStyleVar(ImGuiStyleVar_WindowBorderSize, 0);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowRounding, 0);
    ImGui::PushStyleVar(ImGuiStyleVar_PopupBorderSize, 0);
    ImGui::PushStyleVar(ImGuiStyleVar_PopupRounding, 0);
    ImGui::PushStyleColor(ImGuiCol_ModalWindowDimBg, ImVec4(0, 0, 0, 0.65f));
    ImGuiWindowFlags fl = ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoBackground;
    bool shown = true;
    if (modal) shown = ImGui::BeginPopupModal(id, NULL, fl);
    else {
        ImGui::GetBackgroundDrawList()->AddRectFilled(ImVec2(0, 0), ds, IM_COL32(0, 0, 0, 166));
        ImGui::Begin(id, NULL, fl);
    }
    ImGui::PopStyleColor();
    ImGui::PopStyleVar(5);
    if (!shown) return false;
    ImDrawList *dl = ImGui::GetWindowDrawList();
    ImVec2 b(p.x + W, p.y + H);
    dl->AddRectFilled(p, b, IM_COL32(0, 0, 0, 255));
    dl->AddRect(p, b, ov_col(255, 255, 255, 0.22f), 0, 0, fmaxf(1, 1.3f * u));
    float y = p.y + 23 * u;
    pg_center(dl, p.x + W * 0.5f, y, fs, kWhiteCol, title);
    if (lh > 0) pg_wrap(dl, ImVec2(p.x + kDlgPad * u, y + 28 * u), in, 12.5f * u, kBodyCol, lead, true);
    *at = ImVec2(p.x + kDlgPad * u, y + 20 * u + lh), *w = in;
    return true;
}
static inline void pg_dialog_end(bool modal) { if (modal) ImGui::EndPopup(); else ImGui::End(); }
// (its buttons: one, or two side by side - 0 none, 1 the left one, 2 the right one; the cursor starts on `first`)
static inline int pg_dialog_buttons(ImVec2 at, float w, const char *left, const char *right, int first) {
    float u = ov_unit(), gap = 11 * u, bw = 150 * u, lim = right ? (w - gap) * 0.5f : w;
    for (const char *t : {left, right}) if (t) bw = fmaxf(bw, pg_w(14 * u, tr(t)) + 26 * u);
    bw = fminf(bw, lim);
    float x = at.x + (w - (right ? 2 * bw + gap : bw)) * 0.5f;
    int r = pg_button(left, ImVec2(x, at.y), bw, true, first == 1) ? 1 : 0;
    if (right && pg_button(right, ImVec2(x + bw + gap, at.y), bw, true, first == 2)) r = 2;
    return r;
}
// Restore defaults: the question, asked in the menu (menu.mm) and the configuration program (setup.mm). 0 still asking, 1 no, 2 yes
static inline int pg_restore_question(void) {
    ImVec2 at;
    float w;
    int r = 0;
    if (!pg_dialog("##restore-defaults", true, tr("Restore the defaults?"),
                   tr("Your controls, languages, graphics card and volume are kept.\nA copy of your current settings is saved."),
                   18 + 36, &at, &w)) return 0;
    r = pg_dialog_buttons(ImVec2(at.x, at.y + 18 * ov_unit()), w, "Cancel", "Restore", 1);
    if (ImGui::IsKeyPressed(ImGuiKey_Escape, false) || ImGui::IsKeyPressed(ImGuiKey_GamepadFaceRight, false)) r = 1;
    if (r) ImGui::CloseCurrentPopup();
    pg_dialog_end(true);
    return r;
}
void pg_hints(ImVec2 at, float w, std::initializer_list<std::pair<const char *, const char *>> items, int fam);  // (menu.mm)
