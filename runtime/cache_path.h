// The shader cache in the code is "cache/...", relative as everything of the data root. It isn't in the data root, though
// (runtime/paths.c pick_cache): the game may sit on an SD card, and a cache is thousands of small reads while playing.
// Include this last: from there on the file calls below take such a path to where the cache is, any other as it is.
#pragma once
#include <dirent.h>
#include <fcntl.h>
#include <stdio.h>
#include <sys/stat.h>
#include <unistd.h>

#include "paths.h"

#define fopen(p, m) fopen(rt_cache_path(p), m)
#define stat(p, s) stat(rt_cache_path(p), s)
#define remove(p) remove(rt_cache_path(p))
#define rename(a, b) rename(rt_cache_path(a), rt_cache_path(b))
#define rmdir(p) rmdir(rt_cache_path(p))
#define opendir(p) opendir(rt_cache_path(p))
#define open(p, ...) open(rt_cache_path(p), __VA_ARGS__)
#undef mkdir
#ifdef _WIN32  // (runtime/platform/win_compat.h's)
#define mkdir(p, m) plat_mkdir(rt_cache_path(p), m)
#else
#define mkdir(p, m) mkdir(rt_cache_path(p), m)
#endif
#define SDL_RenamePath(a, b) SDL_RenamePath(rt_cache_path(a), rt_cache_path(b))
#define plat_remove_tree(p) plat_remove_tree(rt_cache_path(p))
#define plat_spawn(argv, log, low) plat_spawn(argv, rt_cache_path(log), low)
#ifdef _WIN32
#undef CreateDirectoryA
#undef CreateFileA
#define CreateDirectoryA(p, s) (CreateDirectoryA)(rt_cache_path(p), s)
#define CreateFileA(p, ...) (CreateFileA)(rt_cache_path(p), __VA_ARGS__)
#endif
