// RomFS image from a folder of game files (runtime/romfs_build.c). The game reads its data through one raw RomFS
// image (romfs.bin, runtime/services/fs.c); players bring their own game files, and the first start builds the image
// from their romfs/ folder.
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

// Writes the RomFS image of the folder `dir` to `out`. progress (may be NULL): bytes of file data written so far and
// the total, now and then. false = failed (why: a short message).
bool romfs_build(const char *dir, const char *out, void (*progress)(uint64_t done, uint64_t total), char *why,
                 size_t why_size);

// Bytes of file data under dir (the image is about this plus its tables).
uint64_t romfs_dir_bytes(const char *dir);

// The tables of an image whose files are already somewhere in it: each with its path ("PJ033/Content/...", none twice) and
// where its bytes begin (from the image's start, 0x200 or later). They go at `at` (4-byte aligned); header: the image's first
// 0x50 bytes. To be freed; NULL: no memory. A path that ends in "/" is an empty folder.
typedef struct { const char *path; uint64_t at, size; } RomfsEntry;
uint8_t *romfs_tables(const RomfsEntry *e, int n, uint64_t at, uint8_t header[0x50], size_t *size);

// The image of files that aren't in a folder (a .nup: runtime/nup.h): e as above (at: not used), read gives file i's bytes in order,
// all of them, to sink. The same image as romfs_build's of a folder with these files.
typedef bool (*RomfsSink)(void *ctx, const void *data, size_t n);
typedef bool (*RomfsRead)(void *ctx, int i, RomfsSink sink, void *sink_ctx);
bool romfs_build_from(const RomfsEntry *e, int n, RomfsRead read, void *ctx, const char *out, void (*progress)(uint64_t done, uint64_t total),
                      char *why, size_t why_size);

// Copies the folder tree src to dst (hard links where the file system allows: no second copy of 6 GB). progress as
// above. false = failed.
bool romfs_copy_tree(const char *src, const char *dst, void (*progress)(uint64_t done, uint64_t total));

#ifdef __cplusplus
}
#endif
