// Mods (runtime/mods.c): folders and .pak files the player puts in <data root>/mods. What replaces or adds game data (romfs)
// works; what changes the game's code (exefs) can't: that code is recompiled. services/fs.c shows the game its own files and
// theirs together; nothing of the game is written, so a mod taken away leaves no trace.
//   mods/<name>/.../romfs/<the game's path>   as made for the console (any folder named romfs, up to 4 deep)
//   mods/<name>/.../<file>.pak                without a romfs folder: into the game's folder of .pak files
//   mods/<file>.pak
// Read by name order; where two have the same thing, the later one's is used. mods/disabled.txt: the names of those that are off.
#pragma once
#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef enum {
    MOD_OK,
    MOD_EMPTY,     // nothing the game can use
    MOD_CODE,      // only code (exefs, .ips, .pchtxt)
    MOD_DAMAGED,   // a .pak that is cut short or not one
    MOD_VERSION,   // a .pak of an Unreal version this game's can't read, or encrypted
    MOD_TOO_MANY,  // more files than can be kept open
} ModState;
typedef struct {
    char name[256];   // the folder's or the file's, shown to the player
    bool on;          // (as the player chose; used only if state is MOD_OK)
    ModState state;
    bool code;        // it has code as well, which isn't used
    bool graphics;    // it brings models, materials or levels: their shaders aren't prepared
    int files;
    char languages[128];  // the languages whose texts it changes: "en-US es de"
} Mod;

int mods_scan(void);          // looks in the folder again -> how many (0: none, or no folder)
const Mod *mods_get(int i);   // (until the next mods_scan)
bool mods_set(int i, bool on);  // for the game's next start; false: disabled.txt can't be written
bool mods_changed(void);      // would the game start with other mods than it did? (as of the last mods_scan)

// Before the game starts (runtime/ui/setup.mm, after a crash)
bool mods_in_use(void);       // is any on and usable?
void mods_skip(void);         // this start without them; disabled.txt stays as it is

// For services/fs.c, as the game opens its data
typedef struct { char *path, *host; } ModFile;  // (path: in the image)
bool mods_any(void);          // looks in the folder; is any on and usable? (RECOMP_MODS=0: none)
// Their files, each path once; own: the image's paths. A .pak the game doesn't have goes beside its own with a name of ours, so
// that Unreal takes it as a patch, the later mod's over the earlier one's
const ModFile *mods_files(const char *const *own, int nown, int *n);

#ifdef __cplusplus
}
#endif
