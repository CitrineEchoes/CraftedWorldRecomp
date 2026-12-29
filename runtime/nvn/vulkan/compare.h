// RECOMP_COMPARE=1: speed-ups measured against drawing without them, by turns in one run (compare.c)
#pragma once
#include <stdatomic.h>
#include <stdbool.h>
#include <stdint.h>
enum { CMP_PLAIN, CMP_WHOLE, CMP_ASYNC, CMP_MODES };
extern int g_cmp_mode;  // -1: not measuring
extern _Atomic int g_cmp_block;
extern _Atomic uint32_t g_cmp_whole_draws;
void cmp_init(void);
void cmp_gpu(int block, uint64_t ns);
void cmp_screen(uint64_t ns);
void cmp_frame(uint64_t dt, uint64_t present, uint64_t cpu, bool async);
