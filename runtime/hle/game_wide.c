// The picture's shape (menu, Display > Aspect ratio; RECOMP_WIDE=<aspect / 16:9>[@frame] for tests): what the window and
// the setting ask for, and the one in effect. The renderer allocates the screen's targets in it (nvn/output_scale.c); how
// the game draws for it is each game's (hle/yoshi.c).
#include "../rt.h"

static _Atomic float want = 1.0f;  // (render thread) the shape the window and the setting ask for, / 16:9
static _Atomic float now = 1.0f;   // (game thread, between frames) the one in effect
void game_wide_want(float k) { want = k >= 0.5f && k < 4.0f ? k : 1.0f; }
float game_wide_shape(void) { return now; }
// Between frames: the shape asked for takes effect, so all of a frame agrees
void game_wide_frame(void) {
    float k = want, old = now;
    if (k == old) return;
    LOG("[game] picture shape %.3f -> %.3f (of 16:9)\n", old, k);
    now = k;
}
