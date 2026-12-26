// The picture of the controller in Yoshi's Crafted World's "Buttons" page (runtime/nvn/yoshi_pad.c)
#pragma once
#include <stdbool.h>
#include <stdint.h>
#define YP_WHICH 110  // (kbprompts_identify's number for it)
#define YP_W 768
#define YP_H 512
bool yoshi_pad_identify(const uint8_t *blocks, uint32_t wb, uint32_t hb);
uint32_t yoshi_pad_generation(void);  // changes with what it shows; 0: the game's own picture
bool yoshi_pad_draw(uint32_t f, uint8_t *out);  // f times its size, as BC3 blocks. false: the game's own
// The icons of the number of players, 1 or 2: a gamepad in the Joy-Cons' place. identify: how many, 0 another picture;
// draw: from the game's (blocks), f times its size
#define YPL_WHICH 110  // (+ 1, + 2: kbprompts_identify's numbers for them)
#define YPL_SIZE 128
int yoshi_players_identify(const uint8_t *blocks, uint32_t wb, uint32_t hb);
bool yoshi_players_draw(int players, const uint8_t *blocks, uint32_t f, uint8_t *out);
// A mark in the icons' manner (yoshi_glyphs.c), as contours around (0, 0), y up: ink by non-zero winding. Their number of
// points; ends: one past each contour's last
enum { YM_TEXT, YM_FACE, YM_SYSTEM, YM_KEY };  // code: YM_FACE SDL's button (PlayStation's mark), YM_SYSTEM 0 start, 1 Xbox's back, 2 PlayStation's
int yoshi_mark(int what, int code, const char *str, float w, float h, const float **xy, const int **ends, int *contours);
