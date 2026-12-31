// NVIDIA's driver keeps the shaders it compiled in one file (GLCache/..., .toc + .bin), locked by the process that has the
// driver loaded; a second process gets another file (the next name), which later starts don't open. The shader preparation
// runs beside the game's process, so all it made (~500 MB) was compiled again while playing (every version up to 0.1.1,
// found 2026-12-28; on Windows from the second start on). Linux: it works in a folder of its own, moved into place at the
// game's next start, before the driver is loaded - the game starts again by itself after a preparation. Windows: see
// driver_cache.c. Other drivers: nothing to do here.
#pragma once
#include <stdbool.h>
#ifndef __APPLE__
void rt_driver_cache_prep_child(void);  // the preparation's process, before it loads the driver
void rt_driver_cache_adopt(void);       // any other, before it loads the driver: what was prepared in its place
void rt_driver_cache_prep_begin(void);  // the process that starts a preparation, around it
void rt_driver_cache_prep_end(void);
bool rt_driver_cache_waiting(void);     // prepared shaders that this process doesn't have: the next one will
// The prepared shaders (the driver's file, cache/shaders.pack) read once in the background, so the system has them in
// memory: a shader's first draw read them from the disk, which takes ms to wake up in play, and its picture wasn't shown
// (level 1, one by one: 9 to 13 of 96 took over 8 ms from the disk, 1 or 2 from memory; 2026-12-29). The system takes that memory
// back when it needs it; a quarter of what is free at most. RECOMP_WARM_SHADER_FILES=0: not read.
void rt_shader_files_warm(void);
#else
static inline void rt_driver_cache_prep_child(void) {}
static inline void rt_driver_cache_adopt(void) {}
static inline void rt_shader_files_warm(void) {}
#endif
