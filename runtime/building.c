#include "building.h"
#include <stdatomic.h>
#include <stdio.h>
#include <string.h>
#ifdef _WIN32
#include <windows.h>
#else
#include <sys/mman.h>
#include <unistd.h>
#endif
#include "cache_path.h"  // (last)

#define MAGIC 0x31444c42u  // "BLD1"
typedef struct { uint32_t magic, count; Building at[BUILDING_MAX]; } File;
static File *map;
static atomic_uint slots;
static __thread int slot = -1;
static struct { char path[64]; Building left[BUILDING_MAX]; int n; } before[3];
static atomic_flag lock = ATOMIC_FLAG_INIT;

int building_read(const char *path, Building out[BUILDING_MAX]) {
    FILE *f = fopen(path, "rb");
    File d;
    int n = 0;
    if (f && fread(&d, sizeof d, 1, f) == 1 && d.magic == MAGIC)
        for (int i = 0; i < BUILDING_MAX; i++) if (d.at[i].part) out[n++] = d.at[i];
    if (f) fclose(f);
    return n;
}
int building_last(const char *path, Building out[BUILDING_MAX]) {
    while (atomic_flag_test_and_set(&lock)) {}
    int k = 0;
    while (k < 2 && before[k].path[0] && strcmp(before[k].path, path)) k++;
    if (!before[k].path[0]) {
        snprintf(before[k].path, sizeof before[k].path, "%s", path);
        before[k].n = building_read(path, before[k].left);
    }
    int n = before[k].n;
    memcpy(out, before[k].left, sizeof before[k].left);
    atomic_flag_clear(&lock);
    return n;
}

void building_open(const char *path) {
    Building was[BUILDING_MAX];
    if (map) return;
    building_last(path, was);
    static File zero = {.magic = MAGIC, .count = BUILDING_MAX};
    FILE *f = fopen(path, "wb");
    if (!f) return;
    bool ok = fwrite(&zero, sizeof zero, 1, f) == 1;
    if (fclose(f) || !ok) return;
#ifdef _WIN32
    HANDLE h = CreateFileA(rt_cache_path(path), GENERIC_READ | GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, NULL,
                           OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL);
    if (h == INVALID_HANDLE_VALUE) return;
    HANDLE m = CreateFileMappingA(h, NULL, PAGE_READWRITE, 0, sizeof zero, NULL);
    if (m) map = MapViewOfFile(m, FILE_MAP_WRITE, 0, 0, sizeof zero), CloseHandle(m);
    CloseHandle(h);
#else
    int fd = open(path, O_RDWR);
    if (fd < 0) return;
    void *m = mmap(NULL, sizeof zero, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
    close(fd);
    if (m != MAP_FAILED) map = m;
#endif
}

void building_mark(uint64_t vs, uint64_t fs, uint32_t part) {
    if (!map) return;
    if (slot < 0) slot = (int)atomic_fetch_add(&slots, 1);
    if (slot >= BUILDING_MAX) return;
    volatile Building *b = &map->at[slot];
    b->vs = vs, b->fs = fs, b->thread = (uint32_t)slot;
    atomic_signal_fence(memory_order_seq_cst);
    b->part = part;
}
void building_done(void) {
    if (map && slot >= 0 && slot < BUILDING_MAX) ((volatile Building *)&map->at[slot])->part = 0;
}
int building_now(Building out[BUILDING_MAX]) {
    int n = 0;
    for (int i = 0; map && i < BUILDING_MAX; i++) if (map->at[i].part) out[n++] = map->at[i];
    return n;
}
void building_close(void) {
    File *m = map;
    if (!m) return;
    map = NULL;  // (a worker may still be in a mark: its view stays mapped)
    memset(m->at, 0, sizeof m->at);
}
