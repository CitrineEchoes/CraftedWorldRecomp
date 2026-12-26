// What the menu offers that isn't always there: parts written and hidden, shown again for development
#include <stdlib.h>

#include "../rt.h"

static bool env_is(const char *name, char value) {
    const char *e = getenv(name);
    return e && *e == value;
}
// Native HDR, its calibration and the color grading: written, then hidden - no game here has its tone mapping draw found
// (exec.c glow_comp, translate.c comp_main). RECOMP_HDR_MENU=1 shows them.
bool game_menu_hdr(void) {
    static int on = -1;
    if (on < 0) on = env_is("RECOMP_HDR_MENU", '1');
    return on;
}
// Accessibility > Touch screen (Auto / Touch / Mouse: what the prompts show for the mouse's clicks): hidden, Auto always.
// RECOMP_TOUCH_MENU=1 shows it.
bool game_menu_touch(void) {
    static int on = -1;
    if (on < 0) on = env_is("RECOMP_TOUCH_MENU", '1');
    return on;
}
// Player 2's own settings. RECOMP_TWO_PLAYERS=0 hides them.
bool game_menu_two_players(void) {
    static int on = -1;
    if (on < 0) on = !env_is("RECOMP_TWO_PLAYERS", '0');
    return on;
}
