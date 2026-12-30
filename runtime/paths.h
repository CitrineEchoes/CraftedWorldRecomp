// Where <APP_NAME> keeps its files (runtime/paths.c).
//
// Data root: everything the app writes or the user brings - extracted/ (game files), save/,
// fonts/ (system fonts), settings.ini. rt_paths_init() picks it and makes it the
// working directory, so the rest of the runtime opens those by their relative names. In order:
//   1. RECOMP_DATA_ROOT (tests, scratch installs)
//   2. dev / portable mode: the starting directory has extracted/ (a source checkout: `./build/<APP_EXE>`, the
//      test scripts), or the executable's parent has (build/<APP_EXE>.exe started from Explorer or a shortcut)
//   3. the folder chosen in the installer ("Install the game to", DATA_FOLDER_FILE: Windows, Linux), else
//      macOS: ~/Library/Application Support/<APP_BUNDLE_ID> (the .app bundle itself is never written to)
//      Windows: the folder of the .exe (portable, no installer); refuses to start, with a message, if not writable
//      Linux: portable too (owner 2026-12-09) - the folder of the AppImage file (or of the executable), where
//      DATA_FOLDER_FILE sits as well; only if that can't be written: $XDG_DATA_HOME/<APP_ID>
//      (~/.local/share/<APP_ID>).
// The shader cache ("cache/..." in the code, the GPU driver's own in cache/driver on Linux) is not in it: rt_cache_dir.
//
// Resources: files that ship with the app (helper programs, the window icon) - next to the executable (the
// Windows folder, the .app's Contents/MacOS), in the .app's Contents/Resources, or in the source tree.
#pragma once
#include <stdbool.h>
#include <stddef.h>

#include "project.h"

#ifdef __cplusplus
extern "C" {
#endif

#define RT_APP_NAME APP_NAME  // (window title, message boxes)
#define RT_BUNDLE_ID APP_BUNDLE_ID
#define RT_LINUX_DIR APP_ID  // Linux: the data folder's and the settings folder's name

void rt_paths_init(void);         // first thing in main(), after plat_init
const char *rt_launcher_data(void);  // the data folder RecompLauncher gives the programs it starts (RECOMPLAUNCHER_DATA); NULL: not started by it
// Rule 3's folder in root (n bytes), or the launcher's data folder when it started us.
// (Linux's log uses it before rt_paths_init: the log goes where the data goes. Windows: after rt_paths_init only.)
void rt_default_data_root(char *root, size_t n);
#ifdef __linux__
bool rt_program_dir(char *out, size_t n);  // the folder the program sits in (an AppImage: the file's)
#endif
const char *rt_data_root(void);   // absolute
// The shader cache's folder (absolute): on the PC's own disk wherever the game is (owner 2026-12-23: the game may be on an SD
// card, whose small reads are slow) - $XDG_CACHE_HOME or ~/.cache/<APP_ID>/<the data root's number>,
// %LOCALAPPDATA%\\<APP_NAME>\\cache\\<number> (kept in the data root's cache-id.txt, so a renamed folder finds it).
// In the data root: portable mode, RecompLauncher, a source checkout, macOS, or when that can't be written. RECOMP_CACHE_DIR: that folder.
const char *rt_cache_dir(void);
const char *rt_cache_path(const char *path);  // "cache/..." -> in rt_cache_dir (a thread's last 4 stay valid); others as they are
// Portable mode (owner 2026-12-28, a player's idea): the shader cache in the data root too. On while PORTABLE_FILE is there.
// Changed in the menu, the cache is moved at the next start; now: at once (the installer). On Windows the graphics driver's
// own cache stays on the system drive: it takes no folder.
#define PORTABLE_FILE "portable.txt"
bool rt_portable(void);
bool rt_portable_possible(void);              // false: the cache's place is fixed (a source checkout, RECOMP_CACHE_DIR)
bool rt_set_portable(bool on, bool now);
void rt_paths_may_move(void);                 // before rt_paths_init: this process may move the cache (the game, not its helpers)
// The installer's "Install the game to": the data root becomes dir (made if needed; the working directory too) and is
// remembered in data-folder.txt (whole, and from the program's folder: both can be moved together) - Windows next to the exe (removed again for the exe's own folder), Linux in
// ~/.config/<APP_ID> (an SD card, another drive). false: not usable.
#define DATA_FOLDER_FILE "data-folder.txt"
bool rt_set_data_root(const char *dir);
bool rt_dev_mode(void);           // dev / portable mode (rule 2 above): e.g. a source checkout

// A shipped file: `name` next to the executable or in Contents/Resources, else `dev_rel` in the source tree (the
// starting directory or the executable's parent; NULL = shipped builds only). Absolute path in out; false = none.
bool rt_resource(const char *name, const char *dev_rel, char *out, size_t n);

// The only way the app deletes game files. Removes the named entry of game_dir (an extracted/ folder) only if
// game_dir is <data root>/extracted itself (symlinks resolved; a symlinked extracted/ is refused) and the entry is
// one the setup creates (exefs, romfs, romfs.bin, leftover folders) and not a link. The folder the user picked
// never gets here. true = removed or not there.
bool rt_remove_game_file(const char *game_dir, const char *name);
// All the game files set up there (rt_remove_game_file on each, then the empty folder). Saves, seeds, settings stay.
bool rt_remove_game_files(const char *game_dir);
// Bytes taken by the extracted game files in game_dir (links not followed).
unsigned long long rt_game_files_size(const char *game_dir);

// A message box with msg (and stderr), then exit(1): what the player has to fix before the game can start.
void rt_fail(const char *msg, const char *folder);
void rt_paths_program(void);  // only where the program is, for rt_resource (the error window: the data folder may be what failed)

typedef struct SDL_Window SDL_Window;
void rt_window_icon(SDL_Window *w);  // the shipped icon.png, if any

#ifdef __cplusplus
}
#endif
