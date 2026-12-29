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
#else
static inline void rt_driver_cache_prep_child(void) {}
static inline void rt_driver_cache_adopt(void) {}
#endif
