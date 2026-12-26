// The images a second (menu, Display > Frame rate): the game's own pace is the runtime's vsync timer (vi.c
// vsync_period_ns), so its rate is the game's. How its logic keeps its speed above 60 is each game's (hle/yoshi.c).
// RECOMP_FPS=<rate>[@<frame>] (tests): that rate, from that frame on.
#include <stdlib.h>
#include <string.h>

#include "../rt.h"
#include "../settings.h"

int game_fps_hz(void) {
    extern uint64_t renderer_present_count(void);
    static int env = -1;
    static long from;
    if (env < 0) { const char *e = getenv("RECOMP_FPS"), *f = e ? strchr(e, '@') : NULL; from = f ? atol(f + 1) : 0; env = e ? atoi(e) : 0; }
    int hz = !game_is_yoshi() ? 60 : env > 0 && (long)renderer_present_count() >= from ? env : settings_game_hz();
    return hz < 60 ? 60 : hz;
}
