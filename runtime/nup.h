// The player's game as one .nup file (https://github.com/a55uka/nup, SPEC.md 1.0): exefs and romfs without encryption, each
// file as it is or as one zstd frame. Read straight into the installed game (runtime/ui/setup.mm): nothing is unpacked beside it.
// Every offset, size, name and hash of the file is checked: it comes from anywhere.
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "romfs_build.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef struct Nup Nup;

bool nup_is(const char *path);  // a file that starts as one
// Opens it: its tables read and checked, the files not yet. NULL: why.
Nup *nup_open(const char *path, char *why, size_t why_size);
void nup_close(Nup *n);

// Its packages (the game, updates, add-ons). An update holds a whole game too, so the version this program needs may be any of them.
int nup_packages(const Nup *n);
// The first bytes of a package's exefs/main (its header names the version). false: it has none, or damaged.
bool nup_main_header(Nup *n, int package, uint8_t *out, size_t size);
bool nup_has_exefs(const Nup *n, int package, const char *name);

// A package's romfs: every file with its path and size (at: not used), hidden ones left out as romfs_build does. Valid until
// nup_close. 0: it has none.
int nup_romfs(Nup *n, int package, const RomfsEntry **files);
// RomfsRead (romfs_build.h) for them; ctx: the Nup.
bool nup_romfs_read(void *ctx, int i, RomfsSink sink, void *sink_ctx);

// A package's exefs, written as files in dir.
bool nup_extract_exefs(Nup *n, int package, const char *dir, char *why, size_t why_size);

#ifdef __cplusplus
}
#endif
