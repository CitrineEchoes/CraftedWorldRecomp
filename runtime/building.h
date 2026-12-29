// The shaders the driver is compiling right now, in a file the system keeps when the process ends without a word: a crash in
// NVIDIA's compiler ends it on Windows with a fast fail (0xC0000409) that no handler sees (2026-12-26, an RTX 5070: the shader
// preparation 22 times in a row, and then the game). What is left there says which shaders it was on.
#pragma once
#include <stdbool.h>
#include <stdint.h>

#define BUILDING_MAX 64
#define BUILDING_GAME "cache/compiling.bin"
#define BUILDING_PREP "cache/compiling-prep.bin"
#define BUILDING_SOLO "cache/compiling-solo.bin"  // (a shader tested alone: what is left there is the one that crashes)
typedef struct { uint64_t vs, fs; uint32_t part, thread; } Building;  // (SPIR-V keys; part: 1 vertex, 2 fragment, 3 both, 4 compute, 5 both, whole in the background)

void building_open(const char *path);  // (what a session before left there is read first: building_last)
int building_last(const char *path, Building out[BUILDING_MAX]);  // what the process before this one left there
int building_read(const char *path, Building out[BUILDING_MAX]);  // (as the file is now)
int building_now(Building out[BUILDING_MAX]);
void building_mark(uint64_t vs, uint64_t fs, uint32_t part);  // this thread has the driver compile that...
void building_done(void);                                     // ...and it came back
void building_close(void);                                    // a clean end: nothing left
