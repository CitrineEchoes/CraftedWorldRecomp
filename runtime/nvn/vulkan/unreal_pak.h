// The shaders inside an Unreal Engine 4 .pak (Yoshi's Crafted World), for the shader preparation (exec.c pc_scan_pak).
#pragma once
#include <stdbool.h>
#include <stdint.h>

enum { UPAK_VS, UPAK_FS, UPAK_GS, UPAK_CS };
typedef struct {
    uint8_t *mem;           // (malloc'd: code, then control)
    const uint8_t *code, *ctl;
    uint32_t code_size, ctl_size;
    int kind;               // UPAK_*
    uint32_t varyings;      // vertex: those written; fragment: those read (from the Maxwell program header)
    uint64_t hash;
} UpakShader;
typedef struct {
    UpakShader *shaders;    // every distinct one
    int count;
    int *of_file;           // the shaders of each file (indices, in the file's order, repeated ones included), file by file
    int *file_start;        // files + 1 entries into of_file
    int files;              // (those holding shaders)
    long copies;
    char error[128];        // ("" when it went well)
} UpakShaders;

// Reads the .pak at off (size bytes) of the file image, on threads threads. progress (may be NULL) gets 0..1000.
bool upak_read_shaders(const char *image, uint64_t off, uint64_t size, int threads, void (*progress)(int permille), UpakShaders *out);
void upak_free(UpakShaders *s);
