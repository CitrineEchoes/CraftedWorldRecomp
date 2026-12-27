// The game's longjmp on Windows x64 (runtime/sjlj.h): a function with a host __builtin_setjmp still has its locals after a
// __builtin_longjmp back to it. Without sjlj_fix_frame this program ends in the middle, with no message.
#include "sjlj.h"

#include <stdio.h>

static void *g_buf[5];
static volatile int g_sink;
__attribute__((noinline)) static void **slot(void) { return g_buf; }
__attribute__((noinline)) static void jump(void) { sjlj_fix_frame(g_buf); __builtin_longjmp(g_buf, 1); }

__attribute__((noinline)) static int small(int *p) {
    int back = 0;
    if (!__builtin_setjmp(slot())) { g_sink = *p; jump(); } else back = 1;
    return back && *p == 42;
}
__attribute__((noinline)) static int large(int *p) {  // (a frame larger than the offset's limit)
    volatile char room[3000];
    int back = 0;
    room[0] = 7, room[2999] = 9;
    if (!__builtin_setjmp(slot())) { g_sink = *p; jump(); } else back = 1;
    return back && *p == 42 && room[0] == 7 && room[2999] == 9;
}

int main(void) {
    setvbuf(stdout, NULL, _IONBF, 0);
    int x = 42, ok = 1;
    for (int i = 0; i < 2; i++) {
        int r = i ? large(&x) : small(&x);
        printf("%s  longjmp back to a function with a %s frame\n", r ? "ok  " : "FAIL", i ? "large" : "small");
        ok &= r;
    }
    return ok ? 0 : 1;
}
