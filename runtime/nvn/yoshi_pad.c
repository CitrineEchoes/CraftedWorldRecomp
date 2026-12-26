// Yoshi's Crafted World: the picture in its "Buttons" page for the controller in use and the buttons as they are bound.
//
// The game has one 768x512 picture per Switch controller: a flat grey one with orange crayon lines from the labels' places
// to its buttons. With Xbox, PlayStation or keyboard icons shown, another is drawn here in its manner, and uploaded in its
// place (kbprompts.c, vulkan/textures.c): that controller, the lines going to the buttons that do what the labels say; or
// a keyboard and mouse, their keys in orange. Nothing of the game's picture is used: it is known by a hash.
#include <math.h>
#include <stdlib.h>
#include <string.h>
#include <SDL3/SDL.h>

#include "kbprompts.h"
#include "yoshi_pad.h"
#include "../input_bind.h"
#include "../rt.h"
#include "../settings.h"

typedef struct { float r, g, b; } Col;
static const Col GREY = {190, 190, 190}, DARK = {75, 75, 75}, INK = {20, 20, 20}, ORANGE = {255, 122, 8}, LIGHT = {214, 214, 214}, WHITE = {250, 250, 250};
typedef struct { float x, y; } P2;

// ---------------------------------------------------------------- a canvas: f pixels per unit, straight colour and alpha
static _Thread_local struct { float *px, *mask; int w, h, f, x0, y0, x1, y1; } g;
static void touched(float x0, float y0, float x1, float y1) {  // (in pixels: the mask's part in use)
    g.x0 = SDL_min(g.x0, SDL_max(0, (int)floorf(x0) - 1)), g.y0 = SDL_min(g.y0, SDL_max(0, (int)floorf(y0) - 1));
    g.x1 = SDL_max(g.x1, SDL_min(g.w, (int)ceilf(x1) + 2)), g.y1 = SDL_max(g.y1, SDL_min(g.h, (int)ceilf(y1) + 2));
}
// The mask in one colour over the picture; then empty again
static void paint(Col c, float alpha) {
    for (int y = g.y0; y < g.y1; y++)
        for (int x = g.x0; x < g.x1; x++) {
            float *m = &g.mask[y * g.w + x], *p = &g.px[4 * (y * g.w + x)], a = fminf(*m, 1) * alpha;
            *m = 0;
            if (a <= 0) continue;
            float o = a + p[3] * (1 - a), k = a / o;
            p[0] += (c.r - p[0]) * k, p[1] += (c.g - p[1]) * k, p[2] += (c.b - p[2]) * k, p[3] = o;
        }
    g.x0 = g.w, g.y0 = g.h, g.x1 = g.y1 = 0;
}
// Contours' inside (non-zero winding): four lines a pixel, exact across
static void fill(const P2 *p, const int *ends, int nc) {
    enum { SUB = 4, MAXX = 128 };
    if (!nc) return;
    float ya = 1e9f, yb = -1e9f, xa = 1e9f, xb = -1e9f;
    for (int i = 0; i < ends[nc - 1]; i++)
        xa = fminf(xa, p[i].x), xb = fmaxf(xb, p[i].x), ya = fminf(ya, p[i].y), yb = fmaxf(yb, p[i].y);
    const float f = (float)g.f;
    touched(xa * f, ya * f, xb * f, yb * f);
    for (int s = SDL_max(0, (int)(ya * f) - 1) * SUB; s < SDL_min(g.h, (int)(yb * f) + 2) * SUB; s++) {
        float y = (s + 0.5f) / SUB / f;
        struct { float x; int d; } c[MAXX];
        int n = 0;
        for (int k = 0, at = 0; k < nc; at = ends[k++])
            for (int i = at; i < ends[k] && n < MAXX; i++) {
                P2 a = p[i], b = p[i + 1 < ends[k] ? i + 1 : at];
                if ((a.y <= y) == (b.y <= y)) continue;
                float x = (a.x + (y - a.y) * (b.x - a.x) / (b.y - a.y)) * f;
                int j = n++;
                for (; j > 0 && c[j - 1].x > x; j--) c[j] = c[j - 1];
                c[j].x = x, c[j].d = a.y <= y ? 1 : -1;
            }
        float *row = &g.mask[s / SUB * g.w];
        for (int i = 0, wind = 0; i + 1 < n; i++) {
            wind += c[i].d;
            if (!wind) continue;
            float l = fmaxf(0, c[i].x), r = fminf((float)g.w, c[i + 1].x);
            for (int x = (int)l; x < r; x++) row[x] += (fminf(r, x + 1.0f) - fmaxf(l, (float)x)) / SUB;
        }
    }
}
static float noise(float x, float y) {  // -1..1, smooth, a cell a unit
    int xi = (int)floorf(x), yi = (int)floorf(y);
    float u = x - xi, v = y - yi, c[4];
    for (int i = 0; i < 4; i++) {
        uint32_t h = (uint32_t)(xi + (i & 1)) * 374761393u + (uint32_t)(yi + (i >> 1)) * 668265263u;
        h = (h ^ h >> 13) * 1274126177u;
        c[i] = (float)((h ^ h >> 16) & 0xFFFF) / 32767.5f - 1;
    }
    return (c[0] * (1 - u) + c[1] * u) * (1 - v) + (c[2] * (1 - u) + c[3] * u) * v;
}
// A line along points, `width` wide; crayon: its edges rough
static void stroke(const P2 *p, int n, bool closed, float width, bool crayon) {
    const float f = (float)g.f, r = width / 2 * f;
    for (int i = 0; i + 1 < n + closed; i++) {
        P2 a = {p[i].x * f, p[i].y * f}, b = {p[(i + 1) % n].x * f, p[(i + 1) % n].y * f};
        float x0 = fminf(a.x, b.x) - r - 3 * f, x1 = fmaxf(a.x, b.x) + r + 3 * f, y0 = fminf(a.y, b.y) - r - 3 * f, y1 = fmaxf(a.y, b.y) + r + 3 * f;
        touched(x0, y0, x1, y1);
        float dx = b.x - a.x, dy = b.y - a.y, l2 = dx * dx + dy * dy;
        for (int y = SDL_max(0, (int)y0); y < SDL_min(g.h, (int)y1 + 1); y++)
            for (int x = SDL_max(0, (int)x0); x < SDL_min(g.w, (int)x1 + 1); x++) {
                float px = x + 0.5f, py = y + 0.5f, t = l2 > 0 ? ((px - a.x) * dx + (py - a.y) * dy) / l2 : 0;
                t = SDL_clamp(t, 0, 1);
                float d = hypotf(px - a.x - t * dx, py - a.y - t * dy);
                if (crayon) d += (noise(px / f / 2.2f, py / f / 2.2f) * 1.9f + noise(px / f / 5, py / f / 5) * 0.9f) * f;
                float c = SDL_clamp(r - d + 0.5f, 0, 1), *m = &g.mask[y * g.w + x];
                if (c > *m) *m = c;
            }
    }
}

// ---------------------------------------------------------------- shapes
typedef struct { P2 p[400]; int n; } Path;
static void bez(Path *s, float bx, float by, float cx, float cy, float dx, float dy) {
    P2 a = s->p[s->n - 1];
    for (int i = 1; i <= 14 && s->n < 400; i++) {
        float t = i / 14.0f, u = 1 - t;
        s->p[s->n++] = (P2){u * u * u * a.x + 3 * u * u * t * bx + 3 * u * t * t * cx + t * t * t * dx,
                            u * u * u * a.y + 3 * u * u * t * by + 3 * u * t * t * cy + t * t * t * dy};
    }
}
static void draw_path(const Path *s, Col c, float line) {
    fill(s->p, &s->n, 1), paint(c, 1);
    if (line > 0) stroke(s->p, s->n, true, line, false), paint(INK, 1);
}
static Path rrect(float x0, float y0, float x1, float y1, float r) {
    Path s = {.n = 0};
    const float cx[4] = {x1 - r, x0 + r, x0 + r, x1 - r}, cy[4] = {y1 - r, y1 - r, y0 + r, y0 + r};
    for (int q = 0; q < 4; q++)
        for (int i = 0; i <= 9; i++) {
            float a = (q + i / 9.0f) * 1.5707963f;
            s.p[s.n++] = (P2){cx[q] + r * cosf(a), cy[q] + r * sinf(a)};
        }
    return s;
}
static Path circle(float x, float y, float r) { return rrect(x - r, y - r, x + r, y + r, r); }
static void mark(int what, int code, const char *str, float x, float y, float w, float h, Col c) {
    const float *xy;
    const int *ends;
    int nc = 0;
    static _Thread_local P2 p[3000];
    // (the marks are made at the icons' size, hundreds of units: scaled down here)
    float k = what == YM_FACE || what == YM_SYSTEM ? h / 480 : 0.01f;
    int n = yoshi_mark(what, code, str, w / k, h / k, &xy, &ends, &nc);
    if (n <= 0 || n > 3000) return;
    for (int i = 0; i < n; i++) p[i] = (P2){x + xy[2 * i] * k, y - xy[2 * i + 1] * k};
    fill(p, ends, nc), paint(c, 1);
}

// ---------------------------------------------------------------- the controllers
// Their outlines are the menu's drawings' (runtime/ui/controls_ui.mm lv_xbox, lv_dualsense), measured on photos, in those
// units: Xbox's middle at x 400, the DualSense's at 600. Here in the game's flat greys.
static const char XB_TRIGGER[] =
    "M168 204 C170 166 182 139 199 130 C214 122.5 244 119.5 257 121.5 C267 123 270 131 271 141 L275 178 Z ";
static const char XB_BUMPER[] =
    "M150 218 C164 192 196 162 258 160 C267 160 272 162 277 166 L287 174 L300 184 L152 224 Z ";
static const char XB_BACK[] =
    "M400 513 L292 513 C256 513 232 524 212 552 L175 600 C158 621 140 641 116 650 C76 641 46 610 46.5 552 C47 496 "
    "82 374 139 232 C143 222 148 216 156 211 C198 184 244 174.5 300 174.5 L400 174.5 L500 174.5 C556 174.5 602 "
    "184 644 211 C652 216 657 222 661 232 C718 374 753 496 753.5 552 C754 610 724 641 684 650 C660 641 642 621 "
    "625 600 L588 552 C568 524 544 513 508 513 L400 513 Z ";
static const char XB_FRONT[] =
    "M400 508 L296 508 C262 508 241 518 222 537 C188 571 152 608 116 649 C76 641 46 610 46.5 552 C47 496 82 374 "
    "139 232 C143 222 148 216 156 211 C198 184 244 174.5 300 174.5 L400 174.5 L500 174.5 C556 174.5 602 184 644 "
    "211 C652 216 657 222 661 232 C718 374 753 496 753.5 552 C754 610 724 641 684 649 C648 608 612 571 578 537 "
    "C559 518 538 508 504 508 L400 508 Z ";
static const char XB_CROSS[] =
    "M293.4 359.8 H319.4 C322.9 359.8 324.4 361.5 324.4 365 V392.8 H352.4 C355.9 392.8 357.4 394.5 357.4 398 "
    "V423.6 C357.4 427 355.9 428.8 352.4 428.8 H324.4 V456.6 C324.4 460 322.9 461.8 319.4 461.8 H293.4 C289.9 "
    "461.8 288.4 460 288.4 456.6 V428.8 H260.4 C256.9 428.8 255.4 427 255.4 423.6 V398 C255.4 394.5 256.9 392.8 "
    "260.4 392.8 H288.4 V365 C288.4 361.5 289.9 359.8 293.4 359.8 Z ";
static const char DS_TRIGGER[] =
    "M354 112 C355 92 360 74 370 65 C380 57 404 54 418 56 C428 58 432 66 433 76 L435 108 Z ";
static const char DS_BUMPER[] =
    "M344 124 L347 109 C364 97 398 89 424 89.5 C431 90 434 93 434.5 98 L436 112 Z ";
static const char DS_MIDDLE[] =
    "M455 108 C500 92 700 92 745 108 L800 240 L884 530 L853 534.8 C848.5 535.5 845.5 534.5 844 530 C836 505 818 "
    "462 797 421 C784 394 764 376.5 738 376.5 C722 376.5 716 380 696 380 L504 380 C484 380 478 376.5 462 376.5 "
    "C436 376.5 416 394 403 421 C382 462 364 505 356 530 C354.5 534.5 351.5 535.5 347 534.8 L316 530 L400 240 Z ";
static const char DS_PANEL[] =
    "M332 124 C362 114 398 107 432 104 C450 103 457 108 460 122 L476 196 C479 214 477 228 466 243 C450 264 434 "
    "280 420 303 C402 333 386 364 372 397 C356 435 342 478 333 508 C329 522 324 530 314 530 C303 530 292 519 284 "
    "508 C270 487 262 443 262 403 C262 350 274 292 289 235 C300 193 314 160 332 124 Z ";
static const char DS_TOUCHPAD[] =
    "M469 112 C469 106 473 103 480 102 C540 92 660 92 720 102 C727 103 731 106 731 112 L713 222 C710 235 703 240 "
    "690 240 L510 240 C497 240 490 235 487 222 Z ";
static const char DS_KEY[] =
    "M379 160.5 H400 C407 160.5 410 164 409.6 171 L408.5 186 C408 190 407 192 404 195 L393.5 206.5 C391 209 388 "
    "209 385.5 206.5 L375 195 C372 192 371 190 370.5 186 L369.4 171 C369 164 372 160.5 379 160.5 Z ";

// The handhelds (lv_legion, lv_deck), their middles at x 598.5 and 598
static const char LG_TRIGGER[] = "M46 106 C50 74 70 56 96 48 L142 34 C154 31 161 36 163 46 L170 76 Z ";
static const char LG_BUMPER[] = "M30 138 C38 108 54 92 80 84 L162 60 C173 57 180 62 181 72 L182 96 L60 150 Z ";
static const char LG_SIDE[] =
    "M181 78 C181 72 176 70 169 72 L68 100 C44 107 34 122 27 142 C15 168 10 190 10 216 V420 C11 480 22 538 54 580 C64 593 "
    "76 600 90 606 L181 644 Z ";
static const char DK_TRIGGER[] = "M46 44 C50 0 84 -28 136 -30 H204 C217 -30 224 -23 226 -11 L231 18 Z ";
static const char DK_BUMPER[] = "M32 58 C46 20 78 0 126 0 H236 C244 0 248 4 249 10 L252 36 H40 Z ";
static const char DK_BODY[] =
    "M598 17 L112 17 C50 17 13 52 13 112 L13 280 C14 350 20 400 44 434 C68 468 118 485 190 485 L598 485 L1006 485 C1078 485 "
    "1128 468 1152 434 C1176 400 1182 350 1183 280 L1183 112 C1183 52 1146 17 1084 17 L598 17 Z ";
static const char DK_GRIP[] =
    "M13 177 H58 C70 177 76 184 76 196 V276 C76 300 82 312 94 328 L176 446 C184 458 189 470 191 485 C118 485 68 468 44 434 "
    "C20 400 14 350 13 280 Z ";

enum { PAD_PS, PAD_XBOX, PAD_LEGION, PAD_DECK };  // (a handheld's own controls are Steam's Xbox-style controller)
static int pad_kind(void) {
    if (kbprompts_resolved() != PROMPTS_XBOX) return PAD_PS;
    const int h = prompts_handheld();
    return h == HANDHELD_LEGION ? PAD_LEGION : h == HANDHELD_DECK ? PAD_DECK : PAD_XBOX;
}

typedef struct { float x, y; Path shape; bool there; } Spot;  // where a button is, its shape
static _Thread_local struct { float k, mid, y0; } v;  // the drawing's scale, its middle, where its y 0 lands
static P2 at_(float x, float y) { return (P2){YP_W / 2 + (x - v.mid) * v.k, v.y0 + y * v.k}; }
// An outline (M L H V C Z), mirrored for the right half
static Path outline(const char *d, bool mirror) {
    Path s = {.n = 0};
    float x = 0, y = 0, a[6];
    char op = 0;
    while (*d) {
        while (*d == ' ') d++;
        if (SDL_isalpha(*d)) op = *d++;
        if (!*d || op == 'Z') break;
        int want = op == 'C' ? 6 : op == 'H' || op == 'V' ? 1 : 2;
        for (int i = 0; i < want; i++) { char *e; a[i] = strtof(d, &e); if (e == d) return s; d = e; }
        if (op == 'C') {
            P2 b = at_(a[0], a[1]), c = at_(a[2], a[3]), e = at_(a[4], a[5]);
            bez(&s, b.x, b.y, c.x, c.y, e.x, e.y), x = a[4], y = a[5];
            continue;
        }
        if (op == 'H') x = a[0];
        else if (op == 'V') y = a[0];
        else x = a[0], y = a[1];
        if (s.n < 400) s.p[s.n++] = at_(x, y);
    }
    for (int i = 0; mirror && i < s.n; i++) s.p[i].x = YP_W - s.p[i].x;
    return s;
}
static void stick(P2 c, float r) {
    Path a = circle(c.x, c.y, r), b = circle(c.x, c.y, r * 0.81f), m = circle(c.x, c.y, r * 0.56f);
    draw_path(&a, LIGHT, 1.6f), draw_path(&b, DARK, 1.6f), draw_path(&m, DARK, 1.4f);
}
static Spot spot(P2 c, Path s) { return (Spot){c.x, c.y, s, true}; }

// Whether one of the box's buttons (A B X Y) is on it: a bumper or trigger so is drawn in orange, having no line of its own
static bool in_box(int host) {
    for (int i = BIND_A; i <= BIND_Y; i++) if (bind_prompt_host(i) == host) return true;
    return false;
}
static bool shoulder(int host) {
    return host == PADB_LTRIGGER || host == PADB_RTRIGGER || host == SDL_GAMEPAD_BUTTON_LEFT_SHOULDER || host == SDL_GAMEPAD_BUTTON_RIGHT_SHOULDER;
}
static const Col BACK = {134, 134, 134}, BUMPER = {96, 96, 96}, lit = {226, 128, 48};
static void arrow(P2 c, float ux, float uy, float k) {  // (the d-pad's)
    P2 tri[3] = {{c.x + ux * 3.5f * k, c.y + uy * 3.5f * k}, {c.x + (uy * 3.8f - ux * 2) * k, c.y + (ux * 3.8f - uy * 2) * k},
                 {c.x - (ux * 2 + uy * 3.8f) * k, c.y - (uy * 2 + ux * 3.8f) * k}};
    fill(tri, (int[]){3}, 1), paint(GREY, 1);
}
static const float dir[4][2] = {{0, -1}, {0, 1}, {-1, 0}, {1, 0}};  // (SDL's order: up, down, left, right)
static void controller(bool xbox, Spot *at) {
    v.k = xbox ? 0.56f : 0.6f, v.mid = xbox ? 400 : 600, v.y0 = xbox ? -19 : 15;
    for (int m = 0; m < 2; m++) {
        const int ht = m ? PADB_RTRIGGER : PADB_LTRIGGER, hb = m ? SDL_GAMEPAD_BUTTON_RIGHT_SHOULDER : SDL_GAMEPAD_BUTTON_LEFT_SHOULDER;
        Path t = outline(xbox ? XB_TRIGGER : DS_TRIGGER, m), b = outline(xbox ? XB_BUMPER : DS_BUMPER, m);
        draw_path(&t, in_box(ht) ? lit : DARK, 1.6f), draw_path(&b, in_box(hb) ? lit : BUMPER, 1.6f);
        P2 ct = xbox ? at_(236, 134) : at_(400, 70), cb = xbox ? at_(196, 180) : at_(376, 102);
        if (m) ct.x = YP_W - ct.x, cb.x = YP_W - cb.x;
        at[ht] = spot(ct, t), at[hb] = spot(cb, b);
    }
    if (xbox) {
        Path back = outline(XB_BACK, false), front = outline(XB_FRONT, false);
        draw_path(&back, BACK, 0), draw_path(&front, GREY, 1.4f);
        stroke(back.p, back.n, true, 1.8f, false), paint(INK, 1);
    } else {
        Path mid = outline(DS_MIDDLE, false), pad = outline(DS_TOUCHPAD, false);
        draw_path(&mid, BACK, 1.8f);
        for (int m = 0; m < 2; m++) { Path p = outline(DS_PANEL, m); draw_path(&p, GREY, 1.8f); }
        draw_path(&pad, LIGHT, 1.6f);
        at[SDL_GAMEPAD_BUTTON_TOUCHPAD] = spot(at_(600, 170), pad);
    }
    P2 ls = xbox ? at_(217.8f, 294.5f) : at_(492, 310), rs = xbox ? at_(494, 401.5f) : at_(708, 310);
    const float r = (xbox ? 48.5f : 47) * v.k;
    stick(ls, r), stick(rs, r);
    at[SDL_GAMEPAD_BUTTON_LEFT_STICK] = spot(ls, circle(ls.x, ls.y, r * 0.81f));
    at[SDL_GAMEPAD_BUTTON_RIGHT_STICK] = spot(rs, circle(rs.x, rs.y, r * 0.81f));
    // the d-pad: Xbox's cross in its dish, the DualSense's one key turned four ways
    const P2 d = xbox ? at_(306.4f, 410.8f) : at_(389.5f, 217.5f);
    if (xbox) {
        Path dish = circle(d.x, d.y, 57 * v.k), cross = outline(XB_CROSS, false);
        draw_path(&dish, LIGHT, 1.4f), draw_path(&cross, DARK, 1.6f);
    }
    for (int i = 0; i < 4; i++) {
        const float ux = dir[i][0], uy = dir[i][1], a = (xbox ? 39 : 38) * v.k;
        P2 c = {d.x + ux * a, d.y + uy * a};
        Path k = rrect(c.x - 9, c.y - 9, c.x + 9, c.y + 9, 2);
        if (!xbox) {
            k = outline(DS_KEY, false);
            for (int n = 0; n < k.n; n++) {
                float x = k.p[n].x - d.x, y = k.p[n].y - d.y;  // (up as drawn)
                k.p[n] = (P2){d.x - uy * x - ux * y, d.y + ux * x - uy * y};
            }
            draw_path(&k, DARK, 1.5f);
        }
        arrow(c, ux, uy, 1);
        at[SDL_GAMEPAD_BUTTON_DPAD_UP + i] = spot(c, k);
    }
    static const float face[2][4][2] = {{{810, 267}, {860, 217}, {760, 217}, {810, 167}}, {{583, 343}, {630.5f, 296}, {535.5f, 296}, {583, 249}}};
    for (int i = 0; i < 4; i++) {  // (south, east, west, north)
        P2 c = at_(face[xbox][i][0], face[xbox][i][1]);
        Path k = circle(c.x, c.y, 14);
        draw_path(&k, DARK, 1.6f);
        if (xbox) mark(YM_TEXT, 0, (const char *[]){"A", "B", "X", "Y"}[i], c.x, c.y, 20, 13, LIGHT);
        else mark(YM_FACE, i, NULL, c.x, c.y, 0, 15, LIGHT);
        at[i] = spot(c, k);
    }
    for (int i = 0; i < 2; i++) {  // back, start
        P2 c = xbox ? at_(i ? 451.8f : 348.2f, 294.5f) : at_(i ? 757.75f : 442.25f, 144);
        Path k = xbox ? circle(c.x, c.y, 9.5f) : rrect(c.x - 5, c.y - 9, c.x + 5, c.y + 9, 5);
        draw_path(&k, DARK, 1.4f);
        if (xbox) mark(YM_SYSTEM, i ? 0 : 1, NULL, c.x, c.y, 0, 11, LIGHT);
        at[i ? SDL_GAMEPAD_BUTTON_START : SDL_GAMEPAD_BUTTON_BACK] = spot(c, k);
    }
    P2 h = xbox ? at_(400, 223) : at_(600, 308), sh = xbox ? at_(400, 333) : at_(600, 345.5f);
    Path home = circle(h.x, h.y, xbox ? 14.5f : 10), share = xbox ? rrect(sh.x - 11, sh.y - 6, sh.x + 11, sh.y + 6, 6) : rrect(sh.x - 10, sh.y - 3, sh.x + 10, sh.y + 3, 3);
    draw_path(&home, xbox ? LIGHT : DARK, 1.6f), draw_path(&share, DARK, 1.4f);
    at[SDL_GAMEPAD_BUTTON_GUIDE] = spot(h, home), at[SDL_GAMEPAD_BUTTON_MISC1] = spot(sh, share);
}
// A handheld, in the manner of the game's picture of the console with its Joy-Cons on, as wide as it
static Path panel(float x, float y, float w, float h, float r) {  // (a rectangle in the drawing's units)
    P2 a = at_(x, y), b = at_(x + w, y + h);
    return rrect(a.x, a.y, b.x, b.y, r * v.k);
}
static Path pill(float x, float y, float w, float h, float turn) {  // (its middle; turned `turn` eighths)
    P2 c = at_(x, y);
    Path s = panel(x - w / 2, y - h / 2, w, h, h / 2);
    float ca = cosf(turn * 0.7853982f), sa = sinf(turn * 0.7853982f);
    for (int i = 0; i < s.n; i++) {
        float dx = s.p[i].x - c.x, dy = s.p[i].y - c.y;
        s.p[i] = (P2){c.x + dx * ca - dy * sa, c.y + dx * sa + dy * ca};
    }
    return s;
}
static void handheld(bool deck, Spot *at) {
    static const Col FRAME = {56, 56, 56}, SCREEN = {5, 5, 5}, PADS = {165, 165, 165};
    v.k = 0.482f, v.mid = deck ? 598 : 598.5f, v.y0 = deck ? 76 : 35;
    for (int m = 0; m < 2; m++) {
        const int ht = m ? PADB_RTRIGGER : PADB_LTRIGGER, hb = m ? SDL_GAMEPAD_BUTTON_RIGHT_SHOULDER : SDL_GAMEPAD_BUTTON_LEFT_SHOULDER;
        Path t = outline(deck ? DK_TRIGGER : LG_TRIGGER, m), b = outline(deck ? DK_BUMPER : LG_BUMPER, m);
        draw_path(&t, in_box(ht) ? lit : DARK, 1.5f), draw_path(&b, in_box(hb) ? lit : BUMPER, 1.5f);
        P2 ct = deck ? at_(150, -16) : at_(112, 56), cb = deck ? at_(150, 8) : at_(112, 84);
        if (m) ct.x = YP_W - ct.x, cb.x = YP_W - cb.x;
        at[ht] = spot(ct, t), at[hb] = spot(cb, b);
    }
    if (deck) {
        Path body = outline(DK_BODY, false), frame = panel(252, 35, 692, 423, 5), screen = panel(296, 61, 604, 373, 0);
        draw_path(&body, GREY, 0);
        for (int m = 0; m < 2; m++) { Path q = outline(DK_GRIP, m); draw_path(&q, BACK, 1.3f); }
        stroke(body.p, body.n, true, 1.7f, false), paint(INK, 1);
        draw_path(&frame, FRAME, 1.5f), draw_path(&screen, SCREEN, 0);
        for (int m = 0; m < 2; m++) { Path q = panel(m ? 952 : 113.5f, 176, 131, 130, 10); draw_path(&q, PADS, 1.4f); }
    } else {
        Path frame = panel(183, 79, 831, 566, 4), bezel = panel(195, 87, 807, 548, 10), screen = panel(215, 106, 767, 497, 0), pad = panel(1034, 392, 99, 100, 5);
        draw_path(&frame, BACK, 1.7f), draw_path(&bezel, FRAME, 1.5f), draw_path(&screen, SCREEN, 0);
        for (int m = 0; m < 2; m++) { Path q = outline(LG_SIDE, m); draw_path(&q, GREY, 1.7f); }
        draw_path(&pad, PADS, 1.4f);
        for (int i = 0; i < 2; i++) { Path q = pill(118.5f, 428.5f + 52.5f * i, 34, 13, 0); draw_path(&q, DARK, 1.2f); }
    }
    for (int m = 0; m < 2; m++) {
        P2 c = deck ? at_(m ? 1006 : 191, 105) : m ? at_(1084, 328.5f) : at_(79, 203);
        const float r = (deck ? 46 : 44) * v.k;
        Path a = circle(c.x, c.y, r), b = circle(c.x, c.y, r * 0.72f);
        draw_path(&a, DARK, 1.6f), draw_path(&b, DARK, 1.4f);
        at[m ? SDL_GAMEPAD_BUTTON_RIGHT_STICK : SDL_GAMEPAD_BUTTON_LEFT_STICK] = spot(c, a);
    }
    // the d-pad, a cross (the Legion's in its dish)
    const P2 d = deck ? at_(77.5f, 89) : at_(118.5f, 324.5f);
    const float w = (deck ? 17.5f : 15.5f) * v.k, l = (deck ? 45 : 48) * v.k;
    if (!deck) { Path dish = circle(d.x, d.y, 54 * v.k); draw_path(&dish, LIGHT, 1.3f); }
    Path cross = {.p = {{d.x - w, d.y - l}, {d.x + w, d.y - l}, {d.x + w, d.y - w}, {d.x + l, d.y - w}, {d.x + l, d.y + w}, {d.x + w, d.y + w},
                        {d.x + w, d.y + l}, {d.x - w, d.y + l}, {d.x - w, d.y + w}, {d.x - l, d.y + w}, {d.x - l, d.y - w}, {d.x - w, d.y - w}}, .n = 12};
    draw_path(&cross, DARK, 1.5f);
    for (int i = 0; i < 4; i++) {
        P2 c = {d.x + dir[i][0] * l * 0.68f, d.y + dir[i][1] * l * 0.68f};
        arrow(c, dir[i][0], dir[i][1], 0.8f);
        at[SDL_GAMEPAD_BUTTON_DPAD_UP + i] = spot(c, rrect(c.x - 7, c.y - 7, c.x + 7, c.y + 7, 2));
    }
    // (south, east, west, north)
    static const float face[2][4][2] = {{{1123, 244.5f}, {1157.5f, 208.5f}, {1087.5f, 208.5f}, {1123, 172}}, {{1120, 124}, {1154.5f, 89.5f}, {1085.5f, 89.5f}, {1120, 54.5f}}};
    for (int i = 0; i < 4; i++) {
        P2 c = at_(face[deck][i][0], face[deck][i][1]);
        Path k = circle(c.x, c.y, 9);
        draw_path(&k, DARK, 1.4f);
        mark(YM_TEXT, 0, (const char *[]){"A", "B", "X", "Y"}[i], c.x, c.y, 13, 8.5f, LIGHT);
        at[i] = spot(c, k);
    }
    // View, Menu, the maker's own and the quick menu
    static const struct { int b; float x, y, w, h, turn; } small[2][4] = {
        {{SDL_GAMEPAD_BUTTON_BACK, 158, 172, 36, 13, 1}, {SDL_GAMEPAD_BUTTON_START, 1041.5f, 177, 36, 13, -1},
         {SDL_GAMEPAD_BUTTON_GUIDE, 158, 130, 36, 13, 1}, {SDL_GAMEPAD_BUTTON_MISC1, 1041.5f, 134.5f, 36, 13, -1}},
        {{SDL_GAMEPAD_BUTTON_BACK, 143, 41, 38, 18, 0}, {SDL_GAMEPAD_BUTTON_START, 1054, 41, 38, 18, 0},
         {SDL_GAMEPAD_BUTTON_GUIDE, 210.5f, 342, 67, 28, 0}, {SDL_GAMEPAD_BUTTON_MISC1, 986.5f, 342, 67, 28, 0}}};
    for (int i = 0; i < 4; i++) {
        Path q = pill(small[deck][i].x, small[deck][i].y, small[deck][i].w, small[deck][i].h, small[deck][i].turn);
        draw_path(&q, DARK, 1.2f);
        at[small[deck][i].b] = spot(at_(small[deck][i].x, small[deck][i].y), q);
    }
    for (int i = -1; deck && i < 2; i++) {
        P2 c = at_(986.5f + 16 * i, 342);
        Path q = circle(c.x, c.y, 1.7f);
        draw_path(&q, LIGHT, 0);
    }
}
static void tint(int host, const Spot *s) {  // a button as the game marks its own: orange over it, a crayon line round it
    if (shoulder(host)) return;  // (in orange already)
    fill(s->shape.p, &s->shape.n, 1), paint(ORANGE, 0.4f);
    stroke(s->shape.p, s->shape.n, true, 5, true), paint(ORANGE, 1);
}
static void crayon(const P2 *p, int n) { stroke(p, n, false, 9, true), paint(ORANGE, 1); }

static void pad_picture(int kind) {
    const bool hand = kind >= PAD_LEGION;
    static _Thread_local Spot at[PADB_HOST_COUNT];
    memset(at, 0, sizeof at);
    if (hand) handheld(kind == PAD_DECK, at);
    else controller(kind == PAD_XBOX, at);
    const float left = hand ? 58 : 123, right = hand ? 713 : 631;  // (the lower labels' lines: a handheld is wider)
    // L's and R's labels, above on either side: down to their button; off to a side, along the top first
    for (int i = 0; i < 2; i++) {
        int host = bind_prompt_host(i ? BIND_R : BIND_L);
        if (host < 0 || host >= PADB_HOST_COUNT || !at[host].there) continue;
        const Spot *s = &at[host];
        tint(host, s);
        float top = s->y;  // (the line ends at the button's edge)
        for (int k = 0; k < s->shape.n && !shoulder(host); k++) top = fminf(top, s->shape.p[k].y);
        float x = s->x, lo = i ? 430 : 40, hi = i ? 730 : 330, a = SDL_clamp(x, lo, hi);
        P2 p[4] = {{a, 6}, {a, 42}, {x, 42}, {x, top}};
        if (a == x) crayon((P2[]){p[0], p[3]}, 2);
        else crayon(p, 4);
    }
    const Spot *ls = &at[SDL_GAMEPAD_BUTTON_LEFT_STICK];  // the stick, to its label on the left below
    if (kind == PAD_DECK) {  // (under the d-pad, which is beside it)
        const float y = at_(0, 157).y;
        crayon((P2[]){{ls->x, ls->y}, {ls->x, y}, {left, y}, {left, 376}}, 4);
    } else crayon((P2[]){{ls->x - (hand ? 0 : 6), ls->y}, {left, ls->y}, {left, 376}}, 3);
    // A B X Y, the box on the right below: together if they are the four buttons, else each
    int face = 0, first = -1;
    for (int i = BIND_A; i <= BIND_Y; i++) {
        int host = bind_prompt_host(i);
        if (host < 0 || host >= PADB_HOST_COUNT || !at[host].there) continue;
        if (host < 4) face++;
        if (first < 0 || at[host].x > at[first].x) first = host;
    }
    if (face == 4) {
        const float x = at[SDL_GAMEPAD_BUTTON_SOUTH].x, y = at[SDL_GAMEPAD_BUTTON_EAST].y;
        const float r = at[SDL_GAMEPAD_BUTTON_EAST].x - x + (hand ? 21 : 25), k = hand ? 10 : 14;
        Path d = {.p = {{x + k, y - r + 3}}, .n = 1};
        d.p[d.n++] = (P2){x + r - 3, y - k};
        bez(&d, x + r + 5, y - 5, x + r + 5, y + 5, x + r - 3, y + k);
        d.p[d.n++] = (P2){x + k, y + r - 3};
        bez(&d, x + 5, y + r + 5, x - 5, y + r + 5, x - k, y + r - 3);
        d.p[d.n++] = (P2){x - r + 3, y + k};
        bez(&d, x - r - 5, y + 5, x - r - 5, y - 5, x - r + 3, y - k);
        d.p[d.n++] = (P2){x - k, y - r + 3};
        bez(&d, x - 5, y - r - 5, x + 5, y - r - 5, x + k, y - r + 3);
        fill(d.p, &d.n, 1), paint(ORANGE, 0.3f);
        stroke(d.p, d.n, true, 7, true), paint(ORANGE, 1);
        crayon((P2[]){{x + r + 2, y}, {right, y}, {right, 374}}, 3);
    } else if (first >= 0) {
        for (int i = BIND_A; i <= BIND_Y; i++) {
            int host = bind_prompt_host(i);
            if (host >= 0 && host < PADB_HOST_COUNT && at[host].there) tint(host, &at[host]);
        }
        crayon((P2[]){{at[first].x + (hand ? 11 : 16), at[first].y}, {right, at[first].y}, {right, 374}}, 3);
    }
}

// ---------------------------------------------------------------- the keyboard and the mouse
// (Pause isn't marked, as in the game's own pictures)
static const uint8_t k_used[] = {BIND_A, BIND_B, BIND_X, BIND_Y, BIND_L, BIND_R, BIND_LS_UP, BIND_LS_DOWN, BIND_LS_LEFT, BIND_LS_RIGHT};
static bool used(int code) {
    for (size_t i = 0; code && i < sizeof k_used; i++) if (g_bind_key[k_used[i]] == code) return true;
    return false;
}
static void key(float x, float y, float w, float h, int sc) {
    bool on = used(sc);
    Path s = rrect(x + 1.5f, y + 1.5f, x + w - 1.5f, y + h - 1.5f, 6);
    draw_path(&s, on ? ORANGE : DARK, 1.5f);
    if (on) mark(YM_KEY, sc, NULL, x + w / 2, y + h / 2, w * 0.68f, h * 0.42f, WHITE);
}
static void keyboard_picture(void) {
#define K(c, w) {SDL_SCANCODE_##c, w}
    static const struct { int16_t sc; uint8_t w; } rows[6][17] = {  // (widths in quarters of a key; sc 0: a gap)
        {K(ESCAPE, 4), {0, 2}, K(F1, 4), K(F2, 4), K(F3, 4), K(F4, 4), {0, 1}, K(F5, 4), K(F6, 4), K(F7, 4), K(F8, 4), {0, 1}, K(F9, 4), K(F10, 4), K(F11, 4), K(F12, 4), K(DELETE, 8)},
        {K(GRAVE, 4), K(1, 4), K(2, 4), K(3, 4), K(4, 4), K(5, 4), K(6, 4), K(7, 4), K(8, 4), K(9, 4), K(0, 4), K(MINUS, 4), K(EQUALS, 4), K(BACKSPACE, 8), K(HOME, 4)},
        {K(TAB, 6), K(Q, 4), K(W, 4), K(E, 4), K(R, 4), K(T, 4), K(Y, 4), K(U, 4), K(I, 4), K(O, 4), K(P, 4), K(LEFTBRACKET, 4), K(RIGHTBRACKET, 4), K(BACKSLASH, 6), K(PAGEUP, 4)},
        {K(CAPSLOCK, 7), K(A, 4), K(S, 4), K(D, 4), K(F, 4), K(G, 4), K(H, 4), K(J, 4), K(K, 4), K(L, 4), K(SEMICOLON, 4), K(APOSTROPHE, 4), K(RETURN, 9), K(PAGEDOWN, 4)},
        {K(LSHIFT, 9), K(Z, 4), K(X, 4), K(C, 4), K(V, 4), K(B, 4), K(N, 4), K(M, 4), K(COMMA, 4), K(PERIOD, 4), K(SLASH, 4), K(RSHIFT, 7), K(UP, 4), K(END, 4)},
        {K(LCTRL, 5), K(LGUI, 5), K(LALT, 5), K(SPACE, 25), K(RALT, 4), K(RGUI, 4), K(RCTRL, 4), K(LEFT, 4), K(DOWN, 4), K(RIGHT, 4)},
    };
#undef K
    const float u = 35, x0 = 40, y0 = 72;
    Path plate = rrect(x0 - 11, y0 - 11, x0 + 16 * u + 11, y0 + 6 * u + 11, 14);
    draw_path(&plate, GREY, 1.8f);
    for (int r = 0; r < 6; r++) {
        float x = x0;
        for (int i = 0; i < 17 && rows[r][i].w; i++) {
            float w = rows[r][i].w * u / 4;
            if (rows[r][i].sc) key(x, y0 + r * u, w, u, rows[r][i].sc);
            x += w;
        }
    }
    // the mouse: its buttons and wheel in orange if they do something
    const float mx = 682, my = 176, w = 40, t = 68;
    Path m = rrect(mx - w, my - t, mx + w, my + t, w);
    draw_path(&m, GREY, 1.8f);
    for (int b = 0; b < 2; b++)
        if (used(b ? BIND_MOUSE_RIGHT : BIND_MOUSE_LEFT)) {
            Path q = {.p = {{mx, my - 12}, {mx, my - t}}, .n = 2};
            float s = b ? 1 : -1;
            bez(&q, mx + s * w * 0.56f, my - t, mx + s * w, my - t + w * 0.44f, mx + s * w, my - t + w);
            q.p[q.n++] = (P2){mx + s * w, my - 12};
            draw_path(&q, ORANGE, 1.6f);
        }
    P2 across[2] = {{mx - w, my - 12}, {mx + w, my - 12}}, down[2] = {{mx, my - t}, {mx, my - 12}};
    stroke(across, 2, false, 1.6f, false), stroke(down, 2, false, 1.6f, false), paint(INK, 1);
    Path wheel = rrect(mx - 6, my - 52, mx + 6, my - 24, 6);
    draw_path(&wheel, used(BIND_MOUSE_MIDDLE) || used(BIND_WHEEL_UP) || used(BIND_WHEEL_DOWN) ? ORANGE : DARK, 1.5f);
    for (int b = 0; b < 2; b++) {
        Path q = rrect(mx - w - 3, my + 2 + b * 19, mx - w + 5, my + 18 + b * 19, 3);
        draw_path(&q, used(b ? BIND_MOUSE_X1 : BIND_MOUSE_X2) ? ORANGE : DARK, 1.4f);
    }
    // keys this keyboard hasn't (the numbers' pad...): on their own below
    int other[sizeof k_used], n = 0;
    for (size_t i = 0; i < sizeof k_used; i++) {
        int sc = g_bind_key[k_used[i]];
        bool here = !sc || bind_is_mouse(sc);
        for (int r = 0; r < 6; r++) for (int k = 0; k < 17; k++) here |= rows[r][k].sc == sc;
        for (int k = 0; k < n; k++) here |= other[k] == sc;
        if (!here) other[n++] = sc;
    }
    for (int i = 0; i < n; i++) key(x0 + 8 * u - n * 30 + i * 60, y0 + 6 * u + 20, 56, u, other[i]);
}

// ---------------------------------------------------------------- BC3
static uint16_t to565(const float *c) {
    return (uint16_t)(SDL_clamp((int)(c[0] * 31 / 255 + 0.5f), 0, 31) << 11 | SDL_clamp((int)(c[1] * 63 / 255 + 0.5f), 0, 63) << 5 |
                      SDL_clamp((int)(c[2] * 31 / 255 + 0.5f), 0, 31));
}
static void block(const float (*p)[4], uint8_t *o) {
    memset(o, 0, 16);
    int a[16], hi = 0, lo = 255;
    for (int i = 0; i < 16; i++) a[i] = (int)(p[i][3] * 255 + 0.5f), hi = SDL_max(hi, a[i]), lo = SDL_min(lo, a[i]);
    if (!hi) return;
    o[0] = (uint8_t)hi, o[1] = (uint8_t)lo;
    uint64_t bits = 0;
    if (hi > lo)
        for (int i = 0; i < 16; i++) {
            int k = ((hi - a[i]) * 7 + (hi - lo) / 2) / (hi - lo);  // 0: hi ... 7: lo
            bits |= (uint64_t)(k == 0 ? 0 : k == 7 ? 1 : k + 1) << (3 * i);
        }
    for (int i = 0; i < 6; i++) o[2 + i] = (uint8_t)(bits >> (8 * i));
    // the colours: the two seen farthest apart, then the steps between them
    const float *e0 = NULL, *e1 = NULL;
    float far = -1;
    for (int i = 0; i < 16; i++) {
        if (a[i] < 8) continue;
        if (!e0) e0 = e1 = p[i];
        for (int k = i + 1; k < 16; k++) {
            if (a[k] < 8) continue;
            float d = 0;
            for (int c = 0; c < 3; c++) d += (p[i][c] - p[k][c]) * (p[i][c] - p[k][c]);
            if (d > far) far = d, e0 = p[i], e1 = p[k];
        }
    }
    if (!e0) return;
    uint16_t c0 = to565(e0), c1 = to565(e1);
    if (c0 < c1) { uint16_t t = c0; c0 = c1, c1 = t; const float *q = e0; e0 = e1, e1 = q; }
    o[8] = (uint8_t)c0, o[9] = (uint8_t)(c0 >> 8), o[10] = (uint8_t)c1, o[11] = (uint8_t)(c1 >> 8);
    if (c0 == c1) return;
    uint32_t idx = 0;
    for (int i = 0; i < 16; i++) {
        float dot = 0, len = 0;
        for (int c = 0; c < 3; c++) dot += (p[i][c] - e0[c]) * (e1[c] - e0[c]), len += (e1[c] - e0[c]) * (e1[c] - e0[c]);
        int k = a[i] < 8 ? 0 : SDL_clamp((int)(dot / len * 3 + 0.5f), 0, 3);
        idx |= (uint32_t)(const uint8_t[]){0, 2, 3, 1}[k] << (2 * i);
    }
    for (int i = 0; i < 4; i++) o[12 + i] = (uint8_t)(idx >> (8 * i));
}

// ----------------------------------------------------------------
bool yoshi_pad_identify(const uint8_t *blocks, uint32_t wb, uint32_t hb) {
    static const uint64_t own[] = {0x7c5d36b827cef602ull, 0x874486ed1c419d79ull, 0x136930e7032f3142ull, 0xdb080d90a2590f07ull, 0xe3221bdeb250a139ull};  // (the Pro Controller's, the console's, the Joy-Cons' grip's, a left and a right one's)
    if (wb != YP_W / 4 || hb != YP_H / 4) return false;
    uint64_t h = 14695981039346656037ull;
    for (size_t i = 0; i < (size_t)wb * hb * 2; i++) {
        uint64_t v;
        memcpy(&v, blocks + 8 * i, 8);
        h = (h ^ v) * 1099511628211ull;
    }
    for (size_t i = 0; i < sizeof own / sizeof *own; i++) if (own[i] == h) return true;
    return false;
}
uint32_t yoshi_pad_generation(void) {
    int style = kbprompts_resolved();
    if (style == PROMPTS_SWITCH) return 0;
    uint32_t h = 2166136261u ^ (uint32_t)(style + 16 * pad_kind());
    if (style == PROMPTS_KEYBOARD) for (size_t i = 0; i < sizeof k_used; i++) h = (h ^ (uint16_t)g_bind_key[k_used[i]]) * 16777619u;
    else for (int i = 0; i < BIND_PAD_COUNT; i++) h = (h ^ (uint16_t)bind_prompt_host(i)) * 16777619u;
    return h | 1;
}
bool yoshi_pad_draw(uint32_t f, uint8_t *out) {
    static uint8_t *kept;  // (the last one: the page is opened again and again)
    static uint32_t kept_gen, kept_f;
    static SDL_Mutex *lock;
    if (!lock) lock = SDL_CreateMutex();
    uint32_t gen = yoshi_pad_generation();
    const size_t size = (size_t)YP_W * YP_H * f * f;
    if (!gen) return false;
    SDL_LockMutex(lock);
    if (!kept || kept_gen != gen || kept_f != f) {
        uint64_t t0 = SDL_GetTicksNS();
        g.f = (int)f, g.w = YP_W * (int)f, g.h = YP_H * (int)f, g.x0 = g.w, g.y0 = g.h, g.x1 = g.y1 = 0;
        g.px = calloc((size_t)g.w * g.h, 16), g.mask = calloc((size_t)g.w * g.h, 4);
        uint8_t *b = malloc(size);
        if (g.px && g.mask && b) {
            int style = kbprompts_resolved();
            if (style == PROMPTS_KEYBOARD) keyboard_picture();
            else pad_picture(pad_kind());
            for (int y = 0; y < g.h; y += 4)
                for (int x = 0; x < g.w; x += 4) {
                    float p[16][4];
                    for (int i = 0; i < 16; i++) memcpy(p[i], &g.px[4 * ((y + i / 4) * g.w + x + i % 4)], 16);
                    block((const float (*)[4])p, b + ((size_t)y / 4 * (g.w / 4) + x / 4) * 16);
                }
            free(kept);
            kept = b, kept_gen = gen, kept_f = f;
            LOG("[glyphs] the Buttons page's picture drawn (%ux, %.1f ms)\n", f, (SDL_GetTicksNS() - t0) / 1e6);
        } else free(b);
        free(g.px), free(g.mask);
    }
    bool ok = kept && kept_gen == gen && kept_f == f;
    if (ok) memcpy(out, kept, size);
    SDL_UnlockMutex(lock);
    return ok;
}

// ---------------------------------------------------------------- "1 player" and "2 players"
// The icons of the number of players (128 x 128: the menu's row and its dialog) show a Joy-Con, and two of them. Here any
// controller plays, whole: a plain gamepad instead, and two, whichever buttons' icons are shown (owner, 2026-12-23). The
// cloth they lie on is the game's: the Joy-Cons are covered with pieces of the cloth around them.
int yoshi_players_identify(const uint8_t *blocks, uint32_t wb, uint32_t hb) {
    if (wb != YPL_SIZE / 4 || hb != YPL_SIZE / 4) return 0;
    uint64_t h = 14695981039346656037ull;
    for (size_t i = 0; i < (size_t)wb * hb * 2; i++) {
        uint64_t v;
        memcpy(&v, blocks + 8 * i, 8);
        h = (h ^ v) * 1099511628211ull;
    }
    return h == 0x0931ad9fa6853dbbull ? 1 : h == 0x73bf3c597de9659full ? 2 : 0;
}
static void unblock(const uint8_t *b, float (*o)[4]) {  // BC3, 16 texels
    int a[8] = {b[0], b[1]};
    for (int i = 2; i < 8; i++) a[i] = a[0] > a[1] ? ((8 - i) * a[0] + (i - 1) * a[1]) / 7 : i < 6 ? ((6 - i) * a[0] + (i - 1) * a[1]) / 5 : i == 6 ? 0 : 255;
    uint64_t bits = 0;
    for (int i = 0; i < 6; i++) bits |= (uint64_t)b[2 + i] << (8 * i);
    const int c[2] = {b[8] | b[9] << 8, b[10] | b[11] << 8};
    float e[4][3];
    for (int k = 0; k < 2; k++) e[k][0] = (c[k] >> 11) * 255 / 31.0f, e[k][1] = (c[k] >> 5 & 63) * 255 / 63.0f, e[k][2] = (c[k] & 31) * 255 / 31.0f;
    for (int i = 0; i < 3; i++) e[2][i] = (2 * e[0][i] + e[1][i]) / 3, e[3][i] = (e[0][i] + 2 * e[1][i]) / 3;
    for (int i = 0; i < 16; i++) memcpy(o[i], e[b[12 + i / 4] >> (2 * (i % 4)) & 3], 12), o[i][3] = (float)a[bits >> (3 * i) & 7] / 255;
}
static bool on_cloth(float x, float y, float in) {  // (in: so far from its edge)
    static const P2 v[8] = {{63, 1.3f}, {106.5f, 19.5f}, {125, 63}, {106.5f, 106.5f}, {63, 125}, {19.5f, 106.5f}, {1.2f, 63}, {19.5f, 19.5f}};
    for (int i = 0; i < 8; i++) {
        P2 a = v[i], b = v[(i + 1) % 8];
        if (((b.x - a.x) * (y - a.y) - (b.y - a.y) * (x - a.x)) / hypotf(b.x - a.x, b.y - a.y) < in) return false;
    }
    return true;
}
static bool on_joycon(int players, int x, int y) {  // (and its shadow)
    if (players == 1) return x >= 23 && x < 104 && y >= 50 && y < 87;
    return (x >= 15 && x < 96 && y >= 30 && y < 67) || (x >= 32 && x < 114 && y >= 64 && y < 102);
}
static Path gamepad(float cx, float cy, float k) {
    static const float half[4][6] = {{24, -23, 33, -20, 35, -10}, {38, 2, 41, 16, 38, 22}, {35, 28, 27, 26, 23, 18}, {20, 12, 17, 10, 12, 10}};
    Path s = {.p = {{17, -19}}, .n = 1};
    for (int i = 0; i < 4; i++) bez(&s, half[i][0], half[i][1], half[i][2], half[i][3], half[i][4], half[i][5]);
    for (int i = s.n - 1, n = s.n; i >= 0; i--) s.p[n++] = (P2){-s.p[i].x, s.p[i].y}, s.n = n;
    for (int i = 0; i < s.n; i++) s.p[i] = (P2){cx + s.p[i].x * k, cy + s.p[i].y * k};
    return s;
}
static void draw_gamepad(float cx, float cy, float k) {
    static const Col BODY = {86, 86, 86}, MARK = {8, 8, 8};
    for (int i = 0; i < 3; i++) {  // its shadow, soft
        Path s = gamepad(cx + 0.6f, cy + 1.2f + 0.7f * i, k);
        fill(s.p, &s.n, 1), paint((Col){0, 0, 0}, 0.16f);
    }
    Path s = gamepad(cx, cy, k);
    fill(s.p, &s.n, 1), paint(BODY, 1);
#define DOT(x, y, r) do { Path q = circle(cx + (x) * k, cy + (y) * k, (r) * k); fill(q.p, &q.n, 1), paint(MARK, 1); } while (0)
#define BAR(x, y, w, h) do { Path q = rrect(cx + ((x) - (w)) * k, cy + ((y) - (h)) * k, cx + ((x) + (w)) * k, cy + ((y) + (h)) * k, 0.6f * k); fill(q.p, &q.n, 1), paint(MARK, 1); } while (0)
    BAR(-22, -7, 6.6f, 2.2f); BAR(-22, -7, 2.2f, 6.6f);
    DOT(22, -12.4f, 2.7f); DOT(22, -1.6f, 2.7f); DOT(16.6f, -7, 2.7f); DOT(27.4f, -7, 2.7f);
    DOT(-9.5f, 3, 4.6f); DOT(9.5f, 3, 4.6f);
    BAR(-4.5f, -11, 2.4f, 1.3f); BAR(4.5f, -11, 2.4f, 1.3f);
#undef DOT
#undef BAR
}
bool yoshi_players_draw(int players, const uint8_t *blocks, uint32_t f, uint8_t *out) {
    enum { N = YPL_SIZE };
    float (*src)[4] = malloc(sizeof *src * N * N);
    g.f = (int)f, g.w = g.h = N * (int)f, g.x0 = g.w, g.y0 = g.h, g.x1 = g.y1 = 0;
    g.px = calloc((size_t)g.w * g.h, 16), g.mask = calloc((size_t)g.w * g.h, 4);
    bool ok = src && g.px && g.mask;
    if (ok) {
        for (int i = 0; i < N * N / 16; i++) {
            float p[16][4];
            unblock(blocks + 16 * i, p);
            for (int k = 0; k < 16; k++) memcpy(src[(i / (N / 4) * 4 + k / 4) * N + i % (N / 4) * 4 + k % 4], p[k], 16);
        }
        for (int y = 0; y < N; y++)
            for (int x = 0; x < N; x++) {
                if (!on_joycon(players, x, y) || !on_cloth(x + 0.5f, y + 0.5f, 1)) continue;
                // the nearest bare piece of the cloth, up or down first
                static const int8_t way[8][2] = {{0, -1}, {0, 1}, {1, 0}, {-1, 0}, {1, -1}, {-1, -1}, {1, 1}, {-1, 1}};
                bool done = false;
                for (int d = 7; d < N && !done; d += 7)
                    for (int i = 0; i < 8 && !done; i++) {
                        int u = x + way[i][0] * d, v = y + way[i][1] * d;
                        if (u < 0 || v < 0 || u >= N || v >= N || on_joycon(players, u, v) || !on_cloth(u + 0.5f, v + 0.5f, 3)) continue;
                        memcpy(src[y * N + x], src[v * N + u], 16), done = true;
                    }
            }
        for (int y = 0; y < g.h; y++)  // larger, smooth (by alpha: what is clear has no colour)
            for (int x = 0; x < g.w; x++) {
                float sx = (x + 0.5f) / f - 0.5f, sy = (y + 0.5f) / f - 0.5f, *o = &g.px[4 * (y * g.w + x)], c[4] = {0};
                int xi = (int)floorf(sx), yi = (int)floorf(sy);
                for (int k = 0; k < 4; k++) {
                    const float *q = src[SDL_clamp(yi + k / 2, 0, N - 1) * N + SDL_clamp(xi + k % 2, 0, N - 1)];
                    float w = (k % 2 ? sx - xi : 1 - sx + xi) * (k / 2 ? sy - yi : 1 - sy + yi);
                    for (int j = 0; j < 3; j++) c[j] += q[j] * q[3] * w;
                    c[3] += q[3] * w;
                }
                for (int j = 0; j < 3; j++) o[j] = c[3] > 0 ? c[j] / c[3] : 0;
                o[3] = c[3];
            }
        if (players == 1) draw_gamepad(63, 61, 1.14f);
        else draw_gamepad(49, 42, 0.82f), draw_gamepad(76, 81, 0.82f);
        for (int y = 0; y < g.h; y += 4)
            for (int x = 0; x < g.w; x += 4) {
                float p[16][4];
                for (int i = 0; i < 16; i++) memcpy(p[i], &g.px[4 * ((y + i / 4) * g.w + x + i % 4)], 16);
                block((const float (*)[4])p, out + ((size_t)y / 4 * (g.w / 4) + x / 4) * 16);
            }
        LOG("[glyphs] the icon of %d player%s drawn (%ux)\n", players, players == 1 ? "" : "s", f);
    }
    free(src), free(g.px), free(g.mask);
    return ok;
}
