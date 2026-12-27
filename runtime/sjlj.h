// The game's longjmp on Windows x64 (runtime/dispatch.c hle_longjmp; tests/win_setjmp_test.c).
//
// LLVM's __builtin_setjmp keeps the frame's base in buf[0], but the function it goes back to reads its locals from
// rbp = base + the frame offset of its unwind data (up to 240 bytes more), and nothing adds it: the function went on with a
// wrong rbp, and the process ended with no report (the unwinder reads rbp too). FreeType comes here when a glyph doesn't fit
// its cells: large text, at 3840x2160 (GitHub report, 2026-12-27).
#pragma once
#include <stdint.h>
#if defined(_WIN32) && defined(__x86_64__)
#include <windows.h>
static inline void sjlj_fix_frame(void **buf) {  // before __builtin_longjmp(buf, 1)
    DWORD64 image = 0;
    PRUNTIME_FUNCTION fn = RtlLookupFunctionEntry((DWORD64)(uintptr_t)buf[1], &image, NULL);
    if (!fn) return;
    const uint8_t frame = ((const uint8_t *)(uintptr_t)(image + fn->UnwindData))[3];  // (UNWIND_INFO: register, offset / 16)
    if ((frame & 15) == 5) buf[0] = (char *)buf[2] + (frame >> 4) * 16;  // (5: rbp)
}
#else
static inline void sjlj_fix_frame(void **buf) { (void)buf; }
#endif
