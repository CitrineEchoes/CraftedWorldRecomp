// Button prompts for the controller in use (runtime/nvn/kbprompts.h): which icons are due - the keyboard / mouse's, the
// Xbox or PlayStation controller's, or the game's own (Auto follows the device used last) - and the texture upload's
// questions (vulkan/textures.c) about the game's pictures that show buttons. What a game's pictures are, and how theirs
// are drawn, is in its own file: here yoshi_pad.c (the picture of the controller); the letters' icons: yoshi_glyphs.c.
#include <stdatomic.h>

#include "kbprompts.h"
#include "yoshi_pad.h"
#include "../input_bind.h"
#include "../input_players.h"
#include "../rt.h"
#include "../settings.h"

// ---------------------------------------------------------------- which icons
enum { STYLE_GAME = 0, STYLE_KEYBOARD, STYLE_XBOX, STYLE_PLAYSTATION };
// the device used last: 1 keyboard / mouse, 0 controller, 2 the touch screen (a handheld's: the controller's icons), -1
// none yet
static _Atomic int g_last_kb = -1;
static _Atomic bool g_ever;  // icons other than the game's were wanted once (from then on the pictures are looked after)
void kbprompts_note_device(bool keyboard) {
    g_last_kb = keyboard;
}
void kbprompts_note_touch(void) {
    g_last_kb = 2;
}

static int pad_style(void) {
    extern int input_pad_family(void);  // runtime/hle/input.c: 1 Xbox, 2 PlayStation, 0 Nintendo / other
    int f = input_pad_family();
    return f == 1 ? STYLE_XBOX : f == 2 ? STYLE_PLAYSTATION : STYLE_GAME;
}
static int wanted_style(void) {
    switch (g_settings.prompts) {
    case PROMPTS_KEYBOARD: return STYLE_KEYBOARD;
    case PROMPTS_SWITCH: return STYLE_GAME;
    case PROMPTS_XBOX: case PROMPTS_LEGION: case PROMPTS_DECK: return STYLE_XBOX;
    case PROMPTS_PLAYSTATION: return STYLE_PLAYSTATION;
    default:
        // (no controller there: the keyboard's, before anything is pressed too - they were the Switch's until a key was;
        // owner 2026-12-25. A handheld's own controller may come late)
        if (g_last_kb != 2 && !input_primary_id() && !input_kbm_taken() && !pad_style() && !prompts_handheld()) return STYLE_KEYBOARD;
        return g_last_kb == 1 ? STYLE_KEYBOARD : pad_style();
    }
}

bool kbprompts_active(void) {
    if (g_ever) return true;
    int st = wanted_style();
    if (st == STYLE_GAME) return false;
    g_ever = true;
    LOG("[prompts] %s icons on\n", st == STYLE_KEYBOARD ? "keyboard / mouse" : st == STYLE_XBOX ? "Xbox" : "PlayStation");
    return true;
}

int kbprompts_resolved(void) {
    int st = wanted_style();
    return st == STYLE_KEYBOARD ? PROMPTS_KEYBOARD : st == STYLE_XBOX ? PROMPTS_XBOX :
           st == STYLE_PLAYSTATION ? PROMPTS_PLAYSTATION : PROMPTS_SWITCH;
}

int kbprompts_resolved_p2(void) {
    if (g_settings.prompts != PROMPTS_AUTO || !input_p2_assigned()) return kbprompts_resolved();
    int f = input_p2_family();  // (3: the keyboard and mouse)
    return f == 3 ? PROMPTS_KEYBOARD : f == 1 ? PROMPTS_XBOX : f == 2 ? PROMPTS_PLAYSTATION : PROMPTS_SWITCH;
}
static _Atomic int g_message_to = 1;
void kbprompts_message_player(int player) { g_message_to = player == 2 ? 2 : 1; }
int kbprompts_message_to(void) { return g_message_to; }

// ---------------------------------------------------------------- the game's pictures
static int players_of(int which) { return which == YPL_WHICH + 1 ? 1 : which == YPL_WHICH + 2 ? 2 : 0; }
bool kbprompts_candidate(uint32_t w, uint32_t h, uint32_t bw, uint32_t bh, uint32_t bpb, uint32_t layers) {
    return bw == 4 && bh == 4 && ((w == YP_W && h == YP_H) || (w == YPL_SIZE && h == YPL_SIZE)) && bpb == 16 && layers <= 1;
}

int kbprompts_identify(const uint8_t *blocks, uint32_t wb, uint32_t hb, uint32_t bpb, uint32_t layers) {
    (void)bpb, (void)layers;
    int players = yoshi_players_identify(blocks, wb, hb);
    return players ? YPL_WHICH + players : yoshi_pad_identify(blocks, wb, hb) ? YP_WHICH : 0;
}

uint32_t kbprompts_generation_for(int which) {
    return which == YP_WHICH ? yoshi_pad_generation() : players_of(which) ? 1 : 0;
}

void kbprompts_apply(int which, uint32_t lv, uint32_t layer, uint8_t *blocks, uint32_t wb, uint32_t hb) {
    (void)layer, (void)wb, (void)hb;
    if (!lv && which == YP_WHICH) yoshi_pad_draw(1, blocks);
    if (!lv && players_of(which)) yoshi_players_draw(players_of(which), blocks, 1, blocks);
}

uint32_t kbprompts_scale(int which, uint32_t window_h) {
    if (players_of(which)) return window_h > 720 ? 2 : 1;
    return which == YP_WHICH && window_h > 1600 && yoshi_pad_generation() ? 2 : 1;  // (made for 1440 lines)
}

bool kbprompts_draw_scaled(int which, const uint8_t *blocks, uint32_t wb, uint32_t hb, uint32_t f, uint8_t *out) {
    (void)wb, (void)hb;
    if (players_of(which)) return yoshi_players_draw(players_of(which), blocks, f, out);
    return which == YP_WHICH && yoshi_pad_draw(f, out);
}
