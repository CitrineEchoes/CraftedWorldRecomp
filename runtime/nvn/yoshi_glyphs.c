// Yoshi's Crafted World: the game's button icons for the controller in use, or the keyboard and mouse.
//
// The game writes its buttons as characters of its own icon font, NintendoExt003: U+E0A0.. outlined, U+E0E0.. filled, in
// the colour of the text around them. As the game opens that font it gets another one instead, made here from it in memory
// (nothing of it is shipped): the same characters and sizes, the outlines as straight lines, and room to redraw
// the buttons' ones. They are redrawn in the font's own manner: its rings and shoulder frames, its line's thickness, a
// filled icon still filled with its mark cut out. The game's glyph cache is then emptied, so they change as it plays.
#include <math.h>
#include <stdlib.h>
#include <string.h>
#include <SDL3/SDL.h>

#include "kbprompts.h"
#include "yoshi_pad.h"
#include "../input_bind.h"
#include "../paths.h"
#include "../rt.h"
#include "../settings.h"

#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wunused-function"
#define STB_TRUETYPE_IMPLEMENTATION
#define STBTT_STATIC
#include "../../third_party/imgui/imstb_truetype.h"
#pragma GCC diagnostic pop

#define EXT_FONT_SIZE 82572u  // (the font file's)
#define LINE 78.0f            // its icons' line
#define CX 512.0f             // the middle of its icons
#define CY 390.0f

// ---------------------------------------------------------------- outlines
typedef struct { float x, y; } Pt;
#define MAX_PTS 3000
#define MAX_CONT 120
typedef struct { Pt p[MAX_PTS]; int n, end[MAX_CONT], nc; } Shape;  // (end: one past a contour's last point)
static float area(const Pt *p, int n) {
    float a = 0;
    for (int i = 0; i < n; i++) { Pt q = p[(i + 1) % n]; a += p[i].x * q.y - q.x * p[i].y; }
    return a / 2;
}
// A contour: ink, or (hole) cut out of the ink it lies in. Contours of one kind must not cross
static void contour(Shape *s, const Pt *p, int n, bool hole) {
    if (n < 3 || s->n + n > MAX_PTS || s->nc == MAX_CONT) return;
    bool turn = (area(p, n) > 0) != hole;  // (TrueType: ink clockwise)
    for (int i = 0; i < n; i++) s->p[s->n + i] = p[turn ? n - 1 - i : i];
    s->n += n, s->end[s->nc++] = s->n;
}
static void curve(Pt *out, int *n, int max, Pt a, Pt b, Pt c, Pt d) {
    float len = hypotf(b.x - a.x, b.y - a.y) + hypotf(c.x - b.x, c.y - b.y) + hypotf(d.x - c.x, d.y - c.y);
    int steps = len < 24 ? 2 : len > 600 ? 24 : 2 + (int)(len / 28);
    for (int i = 1; i <= steps && *n < max; i++) {
        float t = (float)i / steps, u = 1 - t;
        out[(*n)++] = (Pt){u * u * u * a.x + 3 * u * u * t * b.x + 3 * u * t * t * c.x + t * t * t * d.x,
                           u * u * u * a.y + 3 * u * u * t * b.y + 3 * u * t * t * c.y + t * t * t * d.y};
    }
}
// A font's glyph, its contours as they are, moved and scaled (area signs kept: ink's is `ink`)
static void font_glyph(const stbtt_fontinfo *f, int g, Shape *s) {
    stbtt_vertex *v = NULL;
    int nv = stbtt_GetGlyphShape(f, g, &v), n = 0;
    static _Thread_local Pt p[MAX_PTS];
    s->n = s->nc = 0;
    for (int i = 0; i <= nv; i++) {
        if (i == nv || v[i].type == STBTT_vmove) {
            if (n > 1 && fabsf(p[0].x - p[n - 1].x) < 0.5f && fabsf(p[0].y - p[n - 1].y) < 0.5f) n--;
            if (n >= 3 && s->n + n <= MAX_PTS && s->nc < MAX_CONT) memcpy(s->p + s->n, p, n * sizeof *p), s->n += n, s->end[s->nc++] = s->n;
            n = 0;
            if (i == nv) break;
        }
        Pt a = n ? p[n - 1] : (Pt){0, 0}, e = {v[i].x, v[i].y}, c = {v[i].cx, v[i].cy}, d = {v[i].cx1, v[i].cy1};
        if (v[i].type == STBTT_vcurve)
            curve(p, &n, MAX_PTS, a, (Pt){a.x + (c.x - a.x) * 2 / 3, a.y + (c.y - a.y) * 2 / 3},
                  (Pt){e.x + (c.x - e.x) * 2 / 3, e.y + (c.y - e.y) * 2 / 3}, e);
        else if (v[i].type == STBTT_vcubic) curve(p, &n, MAX_PTS, a, c, d, e);
        else if (n < MAX_PTS) p[n++] = e;
    }
    stbtt_FreeShape(f, v);
}

static stbtt_fontinfo g_ext, g_text;  // the game's icons; the menu's font (the keys' names)
static bool g_text_ok;
static uint8_t *g_ext_data;

// Contours of the icon `code`: its frame (the largest two; outer alone if filled) or what is inside it
static void frame_from(Shape *s, uint32_t code, bool filled) {
    static _Thread_local Shape t;
    font_glyph(&g_ext, stbtt_FindGlyphIndex(&g_ext, code), &t);
    int big[2] = {-1, -1};
    float ba[2] = {0, 0};
    for (int i = 0, at = 0; i < t.nc; at = t.end[i++]) {
        float a = fabsf(area(t.p + at, t.end[i] - at));
        if (a > ba[0]) big[1] = big[0], ba[1] = ba[0], big[0] = i, ba[0] = a;
        else if (a > ba[1]) big[1] = i, ba[1] = a;
    }
    for (int k = 0; k < (filled ? 1 : 2); k++)
        if (big[k] >= 0) { int at = big[k] ? t.end[big[k] - 1] : 0; contour(s, t.p + at, t.end[big[k]] - at, k); }
}
// The whole icon `code`, scaled about its middle and moved there; `cut`: cut out of what is there
static void icon(Shape *s, uint32_t code, float cx, float cy, float size, bool cut) {
    static _Thread_local Shape t;
    font_glyph(&g_ext, stbtt_FindGlyphIndex(&g_ext, code), &t);
    if (!t.n) return;
    float x0 = t.p[0].x, x1 = x0, y0 = t.p[0].y, y1 = y0, all = 0;
    for (int i = 1; i < t.n; i++)
        x0 = fminf(x0, t.p[i].x), x1 = fmaxf(x1, t.p[i].x), y0 = fminf(y0, t.p[i].y), y1 = fmaxf(y1, t.p[i].y);
    for (int i = 0, at = 0; i < t.nc; at = t.end[i++]) all += area(t.p + at, t.end[i] - at);
    float k = size > 0 ? size / fmaxf(x1 - x0, y1 - y0) : 1, mx = size > 0 ? (x0 + x1) / 2 : cx, my = size > 0 ? (y0 + y1) / 2 : cy;
    for (int i = 0; i < t.n; i++) t.p[i] = (Pt){cx + (t.p[i].x - mx) * k, cy + (t.p[i].y - my) * k};
    for (int i = 0, at = 0; i < t.nc; at = t.end[i++])
        contour(s, t.p + at, t.end[i] - at, ((area(t.p + at, t.end[i] - at) > 0) != (all > 0)) != cut);
}
// A polygon with its corners rounded
static void poly(Shape *s, const Pt *p, const float *r, int n, bool hole) {
    Pt q[400];
    int m = 0;
    for (int i = 0; i < n && m < 370; i++) {
        Pt a = p[(i + n - 1) % n], b = p[i], c = p[(i + 1) % n];
        float la = hypotf(a.x - b.x, a.y - b.y), lc = hypotf(c.x - b.x, c.y - b.y), k = r[i];
        k = fminf(k, fminf(la, lc) / 2);
        if (k < 1) { q[m++] = b; continue; }
        Pt u = {b.x + (a.x - b.x) * k / la, b.y + (a.y - b.y) * k / la}, v = {b.x + (c.x - b.x) * k / lc, b.y + (c.y - b.y) * k / lc};
        const float K = 0.5523f;  // (a quarter circle at a right corner)
        q[m++] = u;
        curve(q, &m, 399, u, (Pt){u.x + (b.x - u.x) * K, u.y + (b.y - u.y) * K}, (Pt){v.x + (b.x - v.x) * K, v.y + (b.y - v.y) * K}, v);
    }
    contour(s, q, m, hole);
}
static void box4(Shape *s, float x0, float y0, float x1, float y1, float bl, float br, float tr, float tl, bool hole) {
    poly(s, (Pt[]){{x0, y0}, {x1, y0}, {x1, y1}, {x0, y1}}, (float[]){bl, br, tr, tl}, 4, hole);
}
static void box(Shape *s, float x0, float y0, float x1, float y1, float r, bool hole) { box4(s, x0, y0, x1, y1, r, r, r, r, hole); }
static void ring(Shape *s, const Pt *p, int n, float r, float line, bool cut) {  // (a convex polygon's outline, inwards)
    float ro[8], ri[8];
    Pt in[8];
    float sg = area(p, n) > 0 ? 1 : -1;
    for (int i = 0; i < n; i++) {
        Pt a = p[(i + n - 1) % n], b = p[i], c = p[(i + 1) % n];
        float l1 = hypotf(b.x - a.x, b.y - a.y), l2 = hypotf(c.x - b.x, c.y - b.y);
        Pt n1 = {-(b.y - a.y) / l1 * sg, (b.x - a.x) / l1 * sg}, n2 = {-(c.y - b.y) / l2 * sg, (c.x - b.x) / l2 * sg};
        float d = 1 + n1.x * n2.x + n1.y * n2.y;
        in[i] = (Pt){b.x + (n1.x + n2.x) * line / d, b.y + (n1.y + n2.y) * line / d};
        ro[i] = r, ri[i] = fmaxf(0, r - line);
    }
    poly(s, p, ro, n, cut);
    poly(s, in, ri, n, !cut);
}

// Text in the menu's font, its capitals h tall, squeezed (then made smaller) to fit w
static void text(Shape *s, const char *str, float cx, float cy, float w, float h, bool cut) {
    if (!g_text_ok) return;
    static _Thread_local Shape t;
    int cap, x0, x1, y0;
    if (!stbtt_GetCodepointBox(&g_text, 'H', &x0, &y0, &x1, &cap)) return;
    float adv = 0;
    for (const char *p = str; *p; p++) {
        int a, l;
        stbtt_GetCodepointHMetrics(&g_text, (unsigned char)*p, &a, &l);
        adv += a;
    }
    float ky = h / cap, kx = ky;
    if (adv * kx > w) {
        kx = w / adv;
        if (kx < ky * 0.82f) ky = kx / 0.82f;
    }
    float pen = cx - adv * kx / 2, base = cy - cap * ky / 2;
    for (const char *p = str; *p; p++) {
        int a, l, ch = (unsigned char)*p;
        stbtt_GetCodepointHMetrics(&g_text, ch, &a, &l);
        font_glyph(&g_text, stbtt_FindGlyphIndex(&g_text, ch), &t);
        for (int i = 0; i < t.n; i++) t.p[i] = (Pt){pen + t.p[i].x * kx, base + t.p[i].y * ky};
        for (int i = 0, at = 0; i < t.nc; at = t.end[i++])  // (a TrueType font: its ink is clockwise)
            contour(s, t.p + at, t.end[i] - at, (area(t.p + at, t.end[i] - at) > 0) != cut);
        pen += a * kx;
    }
}

// ---------------------------------------------------------------- a controller's buttons
static void face_mark(Shape *s, int host, bool cut) {  // PlayStation's
    float o = 215;
    switch (host) {
    case 0: {  // cross
        float a = o + 18, h = LINE / 2 * 1.4142f;  // (its arms' ends, half its line along the axes)
        Pt p[12] = {{0, h}, {a - h / 2, a + h / 2}, {a + h / 2, a - h / 2}, {h, 0}, {a + h / 2, -a + h / 2}, {a - h / 2, -a - h / 2},
                    {0, -h}, {-a + h / 2, -a - h / 2}, {-a - h / 2, -a + h / 2}, {-h, 0}, {-a - h / 2, a - h / 2}, {-a + h / 2, a + h / 2}};
        float r[12] = {0, 14, 14, 0, 14, 14, 0, 14, 14, 0, 14, 14};
        for (int i = 0; i < 12; i++) p[i].x += CX, p[i].y += CY;
        poly(s, p, r, 12, cut);
        break;
    }
    case 1:  // circle
        box(s, CX - 262, CY - 262, CX + 262, CY + 262, 262, cut);
        box(s, CX - 262 + LINE, CY - 262 + LINE, CX + 262 - LINE, CY + 262 - LINE, 262 - LINE, !cut);
        break;
    case 2:  // square
        ring(s, (Pt[]){{CX - 228, CY - 228}, {CX + 228, CY - 228}, {CX + 228, CY + 228}, {CX - 228, CY + 228}}, 4, 20, LINE, cut);
        break;
    default:  // triangle
        ring(s, (Pt[]){{CX - 290, CY - 178}, {CX + 290, CY - 178}, {CX, CY + 324}}, 3, 24, LINE, cut);
    }
}
static void system_mark(Shape *s, bool start, bool xbox, bool cut) {
    if (start) {  // Menu / Options: three lines
        for (int i = -1; i <= 1; i++) box(s, CX - 220, CY + i * 150 - 34, CX + 220, CY + i * 150 + 34, 30, cut);
    } else if (xbox) {  // View: a window, and what is seen of another behind it
        float l = 62;
        ring(s, (Pt[]){{CX - 90, CY - 235}, {CX + 235, CY - 235}, {CX + 235, CY + 90}, {CX - 90, CY + 90}}, 4, 24, l, cut);
        poly(s, (Pt[]){{CX - 235, CY - 90}, {CX - 135, CY - 90}, {CX - 135, CY - 90 + l}, {CX - 235 + l, CY - 90 + l},
                       {CX - 235 + l, CY + 235 - l}, {CX + 90 - l, CY + 235 - l}, {CX + 90 - l, CY + 135}, {CX + 90, CY + 135},
                       {CX + 90, CY + 235}, {CX - 235, CY + 235}}, (float[]){24, 0, 0, 0, 0, 0, 0, 0, 24, 24}, 10, cut);
    } else {  // Create: three rays fanning up
        for (int i = -1; i <= 1; i++) {
            float a = i * 0.70f, c = cosf(a), n = sinf(a), w = 39;
            Pt p[4] = {{-w, 130}, {w, 130}, {w, 430}, {-w, 430}};
            for (int k = 0; k < 4; k++) p[k] = (Pt){CX + p[k].x * c + p[k].y * n, CY - 270 - p[k].x * n + p[k].y * c};
            poly(s, p, (float[]){34, 34, 34, 34}, 4, cut);
        }
    }
}
static void key_frame(Shape *s, bool filled) {  // (within the disc the menus put behind an icon)
    box(s, CX - 425, CY - 425, CX + 425, CY + 425, 185, false);
    if (!filled) box(s, CX - 425 + LINE, CY - 425 + LINE, CX + 425 - LINE, CY + 425 - LINE, 185 - LINE, true);
}
// A Steam Deck's View and Menu: small pills
static void pill_icon(Shape *s, bool start, bool filled) {
    const float w = 455, h = 300, k = 0.8f;
    box(s, CX - w, CY - h, CX + w, CY + h, h, false);
    if (!filled) box(s, CX - w + LINE, CY - h + LINE, CX + w - LINE, CY + h - LINE, h - LINE, true);
    int n = s->n;
    system_mark(s, start, true, filled);
    for (; n < s->n; n++) s->p[n] = (Pt){CX + (s->p[n].x - CX) * k, CY + (s->p[n].y - CY) * k};
}
static void pad_icon(Shape *s, int host, int fam, bool filled) {  // (fam: bind_pad_label's)
    const bool xbox = fam != 2;
    switch (host) {
    case SDL_GAMEPAD_BUTTON_SOUTH: case SDL_GAMEPAD_BUTTON_EAST: case SDL_GAMEPAD_BUTTON_WEST: case SDL_GAMEPAD_BUTTON_NORTH:
        if (xbox) { icon(s, (filled ? 0xE0E0 : 0xE0A0) + host, 0, 0, 0, false); return; }  // (the game's own A B X Y)
        frame_from(s, 0xE0A0, filled);
        face_mark(s, host, filled);
        return;
    case SDL_GAMEPAD_BUTTON_START: case SDL_GAMEPAD_BUTTON_BACK:
        if (fam == 3) { pill_icon(s, host == SDL_GAMEPAD_BUTTON_START, filled); return; }
        frame_from(s, 0xE0A0, filled);
        system_mark(s, host == SDL_GAMEPAD_BUTTON_START, xbox, filled);
        return;
    case SDL_GAMEPAD_BUTTON_LEFT_STICK: icon(s, filled ? 0xE104 : 0xE0C4, 0, 0, 0, false); return;
    case SDL_GAMEPAD_BUTTON_RIGHT_STICK: icon(s, filled ? 0xE105 : 0xE0C5, 0, 0, 0, false); return;
    case SDL_GAMEPAD_BUTTON_DPAD_UP: icon(s, filled ? 0xE111 : 0xE0D1, 0, 0, 0, false); return;
    case SDL_GAMEPAD_BUTTON_DPAD_DOWN: icon(s, filled ? 0xE112 : 0xE0D2, 0, 0, 0, false); return;
    case SDL_GAMEPAD_BUTTON_DPAD_LEFT: icon(s, filled ? 0xE113 : 0xE0D3, 0, 0, 0, false); return;
    case SDL_GAMEPAD_BUTTON_DPAD_RIGHT: icon(s, filled ? 0xE114 : 0xE0D4, 0, 0, 0, false); return;
    default: break;
    }
    static const struct { int host; uint32_t frame; } shoulders[] = {
        {SDL_GAMEPAD_BUTTON_LEFT_SHOULDER, 0xE0A4}, {SDL_GAMEPAD_BUTTON_RIGHT_SHOULDER, 0xE0A5}, {PADB_LTRIGGER, 0xE0A6}, {PADB_RTRIGGER, 0xE0A7}};
    char name[5];
    snprintf(name, sizeof name, "%s", bind_pad_label(host, fam));
    for (int i = 0; i < 4; i++)
        if (shoulders[i].host == host) {
            frame_from(s, shoulders[i].frame, filled);
            text(s, name, CX, CY, 640, 400, filled);
            return;
        }
    key_frame(s, filled);
    text(s, host < 0 ? "-" : name, CX, CY, 600, 380, filled);
}

// ---------------------------------------------------------------- the keyboard and the mouse
static void mouse(Shape *s, int code, bool filled) {
    float x0 = CX - 310, x1 = CX + 310, y0 = CY - 465, y1 = CY + 465, l = 64, mid = CY + 70, g = 28, r = 310, ri = r - l;
    box(s, x0, y0, x1, y1, r, false);
    bool left = code == BIND_MOUSE_LEFT, right = code == BIND_MOUSE_RIGHT;
    if (left || right || !code) {  // (0: the mouse itself, moved)
        if (!filled || left) if (filled || !left) box4(s, x0 + l, mid + g, CX - g, y1 - l, 0, 0, 0, ri, true);
        if (!filled || right) if (filled || !right) box4(s, CX + g, mid + g, x1 - l, y1 - l, 0, 0, ri, 0, true);
        if (!filled) box4(s, x0 + l, y0 + l, x1 - l, mid - g, ri, ri, 0, 0, true);
        else if (!code) box(s, CX - 50, CY + 90, CX + 50, CY + 330, 50, true);
        return;
    }
    if (!filled) box(s, x0 + l, y0 + l, x1 - l, y1 - l, ri, true);
    if (code == BIND_MOUSE_MIDDLE) box(s, CX - 58, CY + 60, CX + 58, CY + 330, 58, filled);
    else {
        float d = code == BIND_WHEEL_UP ? 1 : -1, y = CY + 190;
        poly(s, (Pt[]){{CX - 150, y - 85 * d}, {CX + 150, y - 85 * d}, {CX, y + 115 * d}}, (float[]){20, 20, 20}, 3, filled);
    }
}
static void key_mark(Shape *s, int sc, float cx, float cy, float w, float h, bool cut) {
    static const struct { int sc; uint32_t icon; const char *name; } keys[] = {
        {SDL_SCANCODE_RIGHT, 0xE090, NULL}, {SDL_SCANCODE_LEFT, 0xE091, NULL}, {SDL_SCANCODE_UP, 0xE092, NULL}, {SDL_SCANCODE_DOWN, 0xE093, NULL},
        {SDL_SCANCODE_RETURN, 0xE056, NULL}, {SDL_SCANCODE_KP_ENTER, 0xE056, NULL},
        {SDL_SCANCODE_ESCAPE, 0, "Esc"}, {SDL_SCANCODE_TAB, 0, "Tab"}, {SDL_SCANCODE_BACKSPACE, 0, "Back"},
        {SDL_SCANCODE_LSHIFT, 0, "Shift"}, {SDL_SCANCODE_RSHIFT, 0, "Shift"}, {SDL_SCANCODE_LCTRL, 0, "Ctrl"}, {SDL_SCANCODE_RCTRL, 0, "Ctrl"},
        {SDL_SCANCODE_LALT, 0, "Alt"}, {SDL_SCANCODE_RALT, 0, "Alt"}, {SDL_SCANCODE_CAPSLOCK, 0, "Caps"}, {SDL_SCANCODE_DELETE, 0, "Del"},
        {SDL_SCANCODE_INSERT, 0, "Ins"}, {SDL_SCANCODE_PAGEUP, 0, "PgUp"}, {SDL_SCANCODE_PAGEDOWN, 0, "PgDn"},
        {BIND_MOUSE_X1, 0, "M4"}, {BIND_MOUSE_X2, 0, "M5"},
    };
    if (sc == SDL_SCANCODE_SPACE) {  // (the space bar's bracket)
        float a = w * 0.42f, l = h * 0.17f, b = h * 0.38f;
        poly(s, (Pt[]){{cx - a, cy - b}, {cx + a, cy - b}, {cx + a, cy + b * 0.4f}, {cx + a - l, cy + b * 0.4f}, {cx + a - l, cy - b + l},
                       {cx - a + l, cy - b + l}, {cx - a + l, cy + b * 0.4f}, {cx - a, cy + b * 0.4f}},
             (float[]){12, 12, 12, 12, 0, 0, 12, 12}, 8, cut);
        return;
    }
    for (size_t i = 0; i < sizeof keys / sizeof *keys; i++) {
        if (keys[i].sc != sc) continue;
        if (keys[i].icon) icon(s, keys[i].icon, cx, cy, fminf(w, h * 1.25f), cut);
        else text(s, keys[i].name, cx, cy, w, h, cut);
        return;
    }
    const char *nm = sc > 0 && sc < SDL_SCANCODE_COUNT ? SDL_GetScancodeName((SDL_Scancode)sc) : "";
    char b[8];
    snprintf(b, sizeof b, "%.5s", !strncmp(nm, "Keypad ", 7) ? nm + 7 : *nm ? nm : "?");
    text(s, b, cx, cy, w, h, cut);
}
static void key_icon(Shape *s, int sc, bool filled) {
    if ((sc >= BIND_MOUSE_LEFT && sc <= BIND_MOUSE_RIGHT) || sc == BIND_WHEEL_UP || sc == BIND_WHEEL_DOWN) { mouse(s, sc, filled); return; }
    key_frame(s, filled);
    key_mark(s, sc, CX, CY, 600, 430, filled);
}
// The keys of a stick or the cross (up, down, left, right; 0: not one of them) as one key, as wide as their names need: WASD,
// or arrows. With keys of longer names, a key with an arrow each way: those would be too long for the texts
static float g_advance;  // the icon's width in a text
static void key_group(Shape *s, const int *sc, bool filled) {
    char name[5] = "";
    int n = 0, arrows = 0, count = 0;
    for (int i = 0; i < 4; i++) {
        int k = sc[(int[]){0, 2, 1, 3}[i]];  // (W A S D)
        if (!k) continue;
        count++;
        arrows += k >= SDL_SCANCODE_RIGHT && k <= SDL_SCANCODE_UP;
        const char *nm = k > 0 && k < SDL_SCANCODE_COUNT ? SDL_GetScancodeName((SDL_Scancode)k) : "";
        if (strlen(nm) == 1) name[n++] = nm[0], name[n] = 0;
    }
    if (count && arrows != count && n != count) {
        static const float dir[4][2] = {{0, 1}, {0, -1}, {-1, 0}, {1, 0}};
        key_frame(s, filled);
        for (int i = 0; i < 4; i++) {
            if (!sc[i]) continue;
            float dx = dir[i][0], dy = dir[i][1], bx = CX + dx * 105, by = CY + dy * 105;
            poly(s, (Pt[]){{bx - dy * 100, by - dx * 100}, {bx + dy * 100, by + dx * 100}, {CX + dx * 265, CY + dy * 265}}, (float[]){14, 14, 14}, 3, filled);
        }
        return;
    }
    float w = count > 2 ? 1290 : 560, half = fmaxf(425, w / 2 + 150);
    float cx = half + CX - 425;  // (the margins a single key has)
    g_advance = 2 * cx;
    box(s, cx - half, CY - 425, cx + half, CY + 425, 185, false);
    if (!filled) box(s, cx - half + LINE, CY - 425 + LINE, cx + half - LINE, CY + 425 - LINE, 185 - LINE, true);
    if (arrows != count) { text(s, name, cx, CY, w, 390, filled); return; }
    float x = cx - w / 2 + w / count / 2;
    for (int i = 0; i < 4; i++) {
        int k = sc[(int[]){2, 0, 1, 3}[i]];
        if (k) key_mark(s, k, x, CY, w / count * 0.96f, 400, filled), x += w / count;
    }
}

// ---------------------------------------------------------------- the characters
enum { G_LS = 100, G_RS, G_DPAD, G_DPAD_V, G_DPAD_H };  // (past the bindings' slots: a stick, the d-pad's cross)
static const struct { uint16_t code; uint8_t slot; bool filled; } k_icons[] = {
    {0xE0A0, BIND_A, 0}, {0xE0A1, BIND_B, 0}, {0xE0A2, BIND_X, 0}, {0xE0A3, BIND_Y, 0}, {0xE0A4, BIND_L, 0}, {0xE0A5, BIND_R, 0},
    {0xE0A6, BIND_ZL, 0}, {0xE0A7, BIND_ZR, 0}, {0xE0B3, BIND_PLUS, 0}, {0xE0B4, BIND_MINUS, 0}, {0xE0B5, BIND_PLUS, 0}, {0xE0B6, BIND_MINUS, 0},
    {0xE0AB, BIND_A, 0}, {0xE0AC, BIND_B, 0}, {0xE0AD, BIND_X, 0}, {0xE0AE, BIND_Y, 0},  // (one of the four lit)
    {0xE0AF, BIND_UP, 0}, {0xE0B0, BIND_DOWN, 0}, {0xE0B1, BIND_LEFT, 0}, {0xE0B2, BIND_RIGHT, 0},
    {0xE0D1, BIND_UP, 0}, {0xE0D2, BIND_DOWN, 0}, {0xE0D3, BIND_LEFT, 0}, {0xE0D4, BIND_RIGHT, 0},
    {0xE079, BIND_UP, 0}, {0xE07A, BIND_DOWN, 0}, {0xE07B, BIND_LEFT, 0}, {0xE07C, BIND_RIGHT, 0},
    {0xE0D0, G_DPAD, 0}, {0xE0D5, G_DPAD_V, 0}, {0xE0D6, G_DPAD_H, 0},
    {0xE0C0, G_LS, 0}, {0xE0C1, G_LS, 0}, {0xE0C2, G_RS, 0}, {0xE0C3, BIND_LSTICK, 0}, {0xE0C4, BIND_LSTICK, 0}, {0xE0C5, BIND_RSTICK, 0},
    {0xE0E0, BIND_A, 1}, {0xE0E1, BIND_B, 1}, {0xE0E2, BIND_X, 1}, {0xE0E3, BIND_Y, 1}, {0xE0E4, BIND_L, 1}, {0xE0E5, BIND_R, 1},
    {0xE0E6, BIND_ZL, 1}, {0xE0E7, BIND_ZR, 1}, {0xE0EF, BIND_PLUS, 1}, {0xE0F0, BIND_MINUS, 1}, {0xE0F1, BIND_PLUS, 1}, {0xE0F2, BIND_MINUS, 1},
    {0xE100, G_LS, 1}, {0xE101, G_LS, 1}, {0xE102, G_RS, 1}, {0xE103, BIND_LSTICK, 1}, {0xE104, BIND_LSTICK, 1}, {0xE105, BIND_RSTICK, 1},
    {0xE110, G_DPAD, 1}, {0xE111, BIND_UP, 1}, {0xE112, BIND_DOWN, 1}, {0xE113, BIND_LEFT, 1}, {0xE114, BIND_RIGHT, 1},
    {0xE115, G_DPAD_V, 1}, {0xE116, G_DPAD_H, 1},
    {0xE0EB, BIND_UP, 1}, {0xE0EC, BIND_DOWN, 1}, {0xE0ED, BIND_LEFT, 1}, {0xE0EE, BIND_RIGHT, 1},
};
#define NICONS (sizeof k_icons / sizeof *k_icons)

// The two sets of them: the game's characters, and player 2's (+ SECOND: hle/yoshi_players.c; the font has glyphs there that
// no text uses)
#define SECOND 0x1000
static int handheld(bool p2) {  // (this PC's own controls are player 1's)
    return p2 && g_settings.prompts == PROMPTS_AUTO ? HANDHELD_NONE : prompts_handheld();
}

static void draw(Shape *s, size_t i, int style, bool p2) {
    uint32_t code = k_icons[i].code;
    int slot = k_icons[i].slot;
    bool filled = k_icons[i].filled;
    s->n = s->nc = 0, g_advance = 1024;
    const int16_t *k = g_bind_key;
    if (style == PROMPTS_KEYBOARD) switch (slot) {
    case G_LS: key_group(s, (int[]){k[BIND_LS_UP], k[BIND_LS_DOWN], k[BIND_LS_LEFT], k[BIND_LS_RIGHT]}, filled); return;
    case G_RS:
        if (k[BIND_RS_UP]) key_group(s, (int[]){k[BIND_RS_UP], k[BIND_RS_DOWN], k[BIND_RS_LEFT], k[BIND_RS_RIGHT]}, filled);
        else mouse(s, 0, filled);
        return;
    case G_DPAD: key_group(s, (int[]){k[BIND_UP], k[BIND_DOWN], k[BIND_LEFT], k[BIND_RIGHT]}, filled); return;
    case G_DPAD_V: key_group(s, (int[]){k[BIND_UP], k[BIND_DOWN], 0, 0}, filled); return;
    case G_DPAD_H: key_group(s, (int[]){0, 0, k[BIND_LEFT], k[BIND_RIGHT]}, filled); return;
    default: key_icon(s, k[slot], filled); return;
    }
    int host = slot < BIND_PAD_COUNT ? bind_prompt_host(slot) : -1;
    bool own_dir = slot >= BIND_LEFT && slot <= BIND_DOWN && host >= SDL_GAMEPAD_BUTTON_DPAD_UP && host <= SDL_GAMEPAD_BUTTON_DPAD_RIGHT;
    if (style == PROMPTS_SWITCH || slot >= BIND_PAD_COUNT || own_dir) icon(s, code, 0, 0, 0, false);  // (as it was)
    else pad_icon(s, host, style != PROMPTS_XBOX ? 2 : handheld(p2) == HANDHELD_DECK ? 3 : 1, filled);
}

// ---------------------------------------------------------------- the font file (TrueType)
static uint8_t *g_font;          // the one the game reads
static uint32_t g_font_size;
#define ROOM 9000u               // a redrawn icon's place in it
static uint32_t g_place[2][NICONS], g_bearing[2][NICONS];  // (where in it; where its left bearing is: "hmtx")
static void w16(uint8_t *p, int v) { p[0] = (uint8_t)(v >> 8), p[1] = (uint8_t)v; }
static void w32(uint8_t *p, uint32_t v) { w16(p, (int)(v >> 16)), w16(p + 2, (int)(v & 0xFFFF)); }
static uint32_t r32(const uint8_t *p) { return (uint32_t)p[0] << 24 | (uint32_t)p[1] << 16 | (uint32_t)p[2] << 8 | p[3]; }
static int r16(const uint8_t *p) { return p[0] << 8 | p[1]; }

// A glyph's data: its bytes (even). *left: its left edge, which its left bearing has to be (else the reader moves it by
// the difference)
static uint32_t put_glyph(uint8_t *out, const Shape *s, int *left) {
    if (!s->n) return 0;
    int x0 = 32767, x1 = -32768, y0 = 32767, y1 = -32768;
    for (int i = 0; i < s->n; i++) {
        int x = (int)lroundf(s->p[i].x), y = (int)lroundf(s->p[i].y);
        x0 = x < x0 ? x : x0, x1 = x > x1 ? x : x1, y0 = y < y0 ? y : y0, y1 = y > y1 ? y : y1;
    }
    w16(out, s->nc), w16(out + 2, *left = x0), w16(out + 4, y0), w16(out + 6, x1), w16(out + 8, y1);
    uint8_t *p = out + 10;
    for (int i = 0; i < s->nc; i++) w16(p, s->end[i] - 1), p += 2;
    w16(p, 0), p += 2;                                 // (no instructions)
    for (int i = 0; i < s->n; i++) *p++ = 1;           // (every point on the line, both steps two bytes)
    for (int axis = 0, last = 0; axis < 2; axis++, last = 0)
        for (int i = 0; i < s->n; i++) {
            int v = (int)lroundf(axis ? s->p[i].y : s->p[i].x);
            w16(p, v - last), p += 2, last = v;
        }
    if ((p - out) & 1) *p++ = 0;
    return (uint32_t)(p - out);
}

static void redraw(int style, bool p2) {
    static Shape s;
    static uint8_t b[10 + 2 * MAX_CONT + 2 + 5 * MAX_PTS + 2];
    for (size_t i = 0; i < NICONS; i++) {
        if (!g_place[p2][i]) continue;
        draw(&s, i, style, p2 || kbprompts_message_to() == 2);
        int left;
        uint32_t n = put_glyph(b, &s, &left);
        if (!n || n > ROOM) { LOG("[glyphs] U+%X: %u bytes, not drawn\n", k_icons[i].code, n); continue; }
        memcpy(g_font + g_place[p2][i], b, n);
        w16(g_font + g_bearing[p2][i], left), w16(g_font + g_bearing[p2][i] - 2, (int)lroundf(g_advance));
    }
}

static const uint8_t *table(const uint8_t *f, const char *tag, uint32_t *n) {
    for (int i = 0; i < r16(f + 4); i++)
        if (!memcmp(f + 12 + 16 * i, tag, 4)) { *n = r32(f + 12 + 16 * i + 12); return f + r32(f + 12 + 16 * i + 8); }
    *n = 0;
    return NULL;
}
static int g_index[2][NICONS];  // (their glyphs)
static bool build(const uint8_t *src) {
    g_ext_data = malloc(EXT_FONT_SIZE);
    memcpy(g_ext_data, src, EXT_FONT_SIZE);
    if (!stbtt_InitFont(&g_ext, g_ext_data, 0)) return false;
    for (size_t i = 0; i < 2 * NICONS; i++)
        g_index[i / NICONS][i % NICONS] = stbtt_FindGlyphIndex(&g_ext, k_icons[i % NICONS].code + (i < NICONS ? 0 : SECOND));
    char path[1024];
    size_t n = 0;
    if (rt_resource("Roboto-Medium.ttf", "third_party/imgui/misc/fonts/Roboto-Medium.ttf", path, sizeof path)) {
        void *d = SDL_LoadFile(path, &n);
        g_text_ok = d && stbtt_InitFont(&g_text, d, stbtt_GetFontOffsetForIndex(d, 0));
    }
    // the tables taken over, and the new ones; in the order of their names
    static const char *const tags[] = {"OS/2", "cmap", "glyf", "head", "hhea", "hmtx", "loca", "maxp", "name", "post"};
    enum { NT = sizeof tags / sizeof *tags };
    const int ng = g_ext.numGlyphs;
    const uint32_t cap = 4u << 20;
    uint8_t *f = calloc(1, cap);
    uint32_t at = 12 + 16 * NT, on;
    if (!f) return false;
    w32(f, 0x00010000), w16(f + 4, NT), w16(f + 6, 128), w16(f + 8, 3), w16(f + 10, NT * 16 - 128);
    uint8_t *loca = malloc(4 * (ng + 1)), *lefts = malloc(2 * ng);
    static Shape s;
    for (int t = 0; t < NT; t++) {
        uint8_t *e = f + 12 + 16 * t, *o = f + at;
        uint32_t size = 0;
        if (!strcmp(tags[t], "glyf")) {
            for (int g = 0; g < ng; g++) {
                w32(loca + 4 * g, size);
                int adv, lsb, icon_at = -1;
                stbtt_GetGlyphHMetrics(&g_ext, g, &adv, &lsb);
                font_glyph(&g_ext, g, &s);
                for (size_t i = 0; i < 2 * NICONS && g; i++)
                    if (g_index[i / NICONS][i % NICONS] == g) icon_at = (int)i;
                if (at + size + 6 * MAX_PTS + ROOM > cap) { free(f), free(loca), free(lefts); return false; }
                uint32_t used = put_glyph(o + size, &s, &lsb);
                w16(lefts + 2 * g, lsb);
                if (icon_at >= 0) g_place[icon_at / NICONS][icon_at % NICONS] = at + size, used = ROOM;
                size += (used + 3) & ~3u;
            }
            w32(loca + 4 * ng, size);
        } else if (!strcmp(tags[t], "loca")) size = 4 * (ng + 1), memcpy(o, loca, size);
        else if (!strcmp(tags[t], "maxp")) {
            size = 32;
            w32(o, 0x00010000), w16(o + 4, ng), w16(o + 6, MAX_PTS), w16(o + 8, MAX_CONT), w16(o + 14, 2);
        } else {
            const uint8_t *old = table(g_ext_data, tags[t], &on);
            if (old) memcpy(o, old, size = on);
            if (!strcmp(tags[t], "hhea")) w16(o + 10, 2048), w16(o + 34, ng);  // (every glyph has its width in hmtx)
            if (!strcmp(tags[t], "hmtx")) {
                size = 4 * ng;
                for (int g = 0; g < ng; g++) {
                    int adv, lsb;
                    stbtt_GetGlyphHMetrics(&g_ext, g, &adv, &lsb);
                    w16(o + 4 * g, adv), memcpy(o + 4 * g + 2, lefts + 2 * g, 2);
                    for (size_t i = 0; i < 2 * NICONS && g; i++)
                        if (g_index[i / NICONS][i % NICONS] == g) g_bearing[i / NICONS][i % NICONS] = at + 4 * g + 2;
                }
            }
            if (!strcmp(tags[t], "head")) w16(o + 50, 1), w16(o + 52, 0);  // (loca's entries: 32 bits)
        }
        memcpy(e, tags[t], 4), w32(e + 8, at), w32(e + 12, size);
        at += (size + 3) & ~3u;
    }
    free(loca), free(lefts);
    g_font = f, g_font_size = at;
    return true;
}

// (the Buttons page's picture: yoshi_pad.c)
int yoshi_mark(int what, int code, const char *str, float w, float h, const float **xy, const int **ends, int *contours) {
    static _Thread_local Shape s;
    s.n = s.nc = 0;
    if (!g_font) return 0;
    switch (what) {
    case YM_TEXT: text(&s, str, CX, CY, w, h, false); break;
    case YM_FACE: face_mark(&s, code, false); break;
    case YM_SYSTEM: system_mark(&s, !code, code == 1, false); break;
    default: key_mark(&s, code, CX, CY, w, h, false);
    }
    for (int i = 0; i < s.n; i++) s.p[i].x -= CX, s.p[i].y -= CY;
    *xy = &s.p[0].x, *ends = s.end, *contours = s.nc;
    return s.n;
}

static uint32_t wanted(int *style, bool p2) {  // changes with what the icons show
    *style = p2 || kbprompts_message_to() == 2 ? kbprompts_resolved_p2() : kbprompts_resolved();
    p2 = p2 || kbprompts_message_to() == 2;
    uint32_t h = 2166136261u ^ (uint32_t)(*style + 16 * (*style == PROMPTS_XBOX ? handheld(p2) : 0));
    if (*style == PROMPTS_KEYBOARD) for (int i = 0; i < BIND_KEY_COUNT; i++) h = (h ^ (uint16_t)g_bind_key[i]) * 16777619u;
    else if (*style != PROMPTS_SWITCH) for (int i = 0; i < BIND_PAD_COUNT; i++) h = (h ^ (uint16_t)bind_prompt_host(i)) * 16777619u;
    return h * 16777619u;
}
static uint32_t g_shown[2];

// FT_New_Memory_Face(library, data, size, ...): the icon font is another one
void yoshi_font_open(Cpu *c, GuestFn orig) {
    static bool failed;
    const uint8_t *d = (const uint8_t *)(uintptr_t)c->x[1];
    static const uint8_t cff[8] = {'O', 'T', 'T', 'O', 0, 9, 0, 0x80};
    if (d && c->x[2] == EXT_FONT_SIZE && !memcmp(d, cff, sizeof cff) && !failed && !getenv("RECOMP_NO_GLYPHS")) {
        if (!g_font && !build(d)) failed = true, LOG("[glyphs] the game's icon font couldn't be read: its own icons\n");
        if (g_font) {
            int style;
            for (int p2 = 0; p2 < 2; p2++) g_shown[p2] = wanted(&style, p2), redraw(style, p2);
            c->x[1] = (uint64_t)(uintptr_t)g_font, c->x[2] = g_font_size;
            LOG("[glyphs] the button icons are redrawn (%u KB)\n", g_font_size >> 10);
        }
    }
    orig(c);
}
// FSlateFontCache::ConditionalFlushCache(this), once a frame: with other icons due, it empties
void yoshi_font_frame(Cpu *c, GuestFn orig) {
    for (int p2 = 0; p2 < 2 && g_font; p2++) {
        int style;
        uint32_t w = wanted(&style, p2);
        if (w == g_shown[p2]) continue;
        g_shown[p2] = w;
        redraw(style, p2);
        *(uint8_t *)(uintptr_t)(c->x[0] + 0x120) = 1;  // (bFlushRequested)
        LOG("[glyphs] %s%s icons\n", p2 ? "player 2: " : "", style == PROMPTS_KEYBOARD ? "keyboard / mouse" : style == PROMPTS_XBOX ? handheld(p2) == HANDHELD_DECK ? "Steam Deck" : "Xbox" : style == PROMPTS_PLAYSTATION ? "PlayStation" : "the game's");
    }
    orig(c);
}
// An icon's character in player 2's set (another character, or without that set: itself)
uint32_t yoshi_second_char(uint32_t ch) {
    for (size_t i = 0; i < NICONS; i++) if (k_icons[i].code == ch) return g_font && g_place[1][i] ? ch + SECOND : ch;
    return ch;
}
