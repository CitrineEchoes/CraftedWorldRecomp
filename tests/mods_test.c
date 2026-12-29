// The player's mods (runtime/mods.c) and the tables of the image that has them (runtime/romfs_build.c romfs_tables): in a new
// temporary folder, with .pak files made here; no game files. `make test-mods`.
//   mods_test                     the checks, ok / FAIL
//   mods_test build <dir> <out>   an image of a folder (to compare with another version's)
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include "../runtime/mods.h"
#include "../runtime/romfs_build.h"
#include "../runtime/romfs_read.h"

static int fails;
static void ok(bool is, const char *what) { printf("%s: %s\n", is ? "ok" : "FAIL", what), fails += !is; }

static void put(const char *path, const void *d, size_t n) {
    FILE *f = fopen(path, "wb");
    if (!f || fwrite(d, 1, n, f) != n) printf("FAIL: can't write %s\n", path), exit(1);
    fclose(f);
}
static size_t le(uint8_t *p, uint64_t v, int n) { for (int i = 0; i < n; i++) p[i] = (uint8_t)(v >> 8 * i); return (size_t)n; }
// A .pak of one file, not packed
static size_t pak(uint8_t *p, const char *name, uint32_t version, bool encrypted, uint64_t from) {
    size_t n = 100, at = n, l = strlen(name) + 1;
    memset(p, 7, n);
    n += le(p + n, 10, 4), memcpy(p + n, "../../../", 10), n += 10;
    n += le(p + n, 1, 4);
    n += le(p + n, l, 4), memcpy(p + n, name, l), n += l;
    n += le(p + n, from, 8), n += le(p + n, 40, 8), n += le(p + n, 40, 8), n += le(p + n, 0, 4);
    memset(p + n, 0, 20), n += 20;
    p[n++] = encrypted, n += le(p + n, 0, 4);
    size_t size = n - at;
    p[n++] = 0;
    n += le(p + n, 0x5A6F12E1u, 4), n += le(p + n, version, 4), n += le(p + n, at, 8), n += le(p + n, size, 8);
    memset(p + n, 0, 20);
    return n + 20;
}
static const Mod *named(const char *name, int *at) {
    for (int i = 0;; i++) {
        const Mod *m = mods_get(i);
        if (!m || !strcmp(m->name, name)) { if (at) *at = i; return m; }
    }
}
static bool state(const char *name, ModState s) { const Mod *m = named(name, NULL); return m && m->state == s; }

static void tables(void) {
    // an image: the header, three files, the tables; read back by romfs_read.c
    static uint8_t img[4096];
    memcpy(img + 0x200, "uno", 3), memcpy(img + 0x210, "dos!", 4), memcpy(img + 0x220, "tres.", 5);
    const RomfsEntry e[] = {{"b/PJ-Switch.pak", 0x200, 3}, {"a.txt", 0x210, 4}, {"b/c/PJ-Switch_001_P.pak", 0x220, 5}};
    size_t n = 0;
    uint8_t *t = romfs_tables(e, 3, 0x228, img, &n);
    ok(t && n < 2048, "the tables are made");
    if (!t) return;
    memcpy(img + 0x228, t, n);
    free(t);
    put("image.bin", img, 0x228 + n);
    for (int i = 0; i < 3; i++) {
        size_t size = 0;
        uint8_t *d = romfs_read_file("image.bin", e[i].path, &size);
        ok(d && size == e[i].size && !memcmp(d, img + e[i].at, size), e[i].path);
        free(d);
    }
}

int main(int argc, char **argv) {
    if (argc == 4 && !strcmp(argv[1], "build")) {
        char why[256] = "";
        bool done = romfs_build(argv[2], argv[3], NULL, why, sizeof why);
        printf("%s%s\n", done ? "built" : "failed: ", why);
        return !done;
    }
    char dir[] = "mods_test_XXXXXX";
    if (!mkdtemp(dir) || chdir(dir)) { printf("FAIL: no temporary folder\n"); return 1; }
    printf("in %s\n", dir);
    ok(mods_scan() == 0 && !mods_any(), "no folder: no mods");
    tables();

    uint8_t p[1024];
    const char *text = "PJ/Content/Localization/Game/es/Game.locres";
    size_t n = pak(p, text, 4, false, 0);
    mkdir("mods", 0755), mkdir("mods/b", 0755), mkdir("mods/b/RomFS", 0755), mkdir("mods/b/RomFS/PJ", 0755);
    put("mods/b/RomFS/PJ/PJ-Switch_P.pak", p, n);
    put("mods/b/RomFS/PJ/movie.mp4", "x", 1);
    put("mods/Tradu\xc3\xa7\xc3\xa3o.pak", p, n);
    put("mods/cut.pak", p, n - 30);
    put("mods/readme.txt", "x", 1);
    n = pak(p, text, 4, true, 0), put("mods/encrypted.pak", p, n);
    n = pak(p, text, 8, false, 0), put("mods/newer.pak", p, n);
    n = pak(p, text, 4, false, 90), put("mods/outside.pak", p, n);
    n = pak(p, "PJ/Content/M.uasset", 3, false, 0), put("mods/zz.pak", p, n);
    mkdir("mods/code", 0755), mkdir("mods/code/exefs", 0755), put("mods/code/exefs/main", "x", 1);
    mkdir("mods/none", 0755);
    ok(mods_scan() == 9, "nine mods");
    ok(state("b", MOD_OK) && state("Tradu\xc3\xa7\xc3\xa3o.pak", MOD_OK) && state("zz.pak", MOD_OK), "the good ones");
    ok(state("cut.pak", MOD_DAMAGED) && state("outside.pak", MOD_DAMAGED), "the damaged ones");
    ok(state("encrypted.pak", MOD_VERSION) && state("newer.pak", MOD_VERSION), "those this game can't read");
    ok(state("code", MOD_CODE) && state("none", MOD_EMPTY), "code only, nothing");
    ok(!strcmp(named("b", NULL)->languages, "es") && !named("b", NULL)->graphics && named("zz.pak", NULL)->graphics, "what they change");

    const char *own[] = {"PJ/PJ-Switch.pak", "PJ/MOVIE.mp4"};
    int k = 0;
    const ModFile *f = mods_any() ? mods_files(own, 2, &k) : NULL;
    ok(k == 4 && !strcmp(f[0].path, "PJ/MOVIE.mp4") && !strcmp(f[1].path, "PJ/PJ-Switch_001_P.pak") && !strcmp(f[2].path, "PJ/PJ-Switch_002_P.pak") &&
       !strcmp(f[3].host, "mods/zz.pak"), "their files' places, by name order");

    int at;
    named("Tradu\xc3\xa7\xc3\xa3o.pak", &at);
    ok(mods_set(at, false) && mods_scan() == 9 && !named("Tradu\xc3\xa7\xc3\xa3o.pak", NULL)->on && named("b", NULL)->on, "one off, kept");
    f = mods_any() ? mods_files(own, 2, &k) : NULL;
    ok(k == 3, "without its file");
    ok(mods_set(at, true) && mods_scan() == 9 && named("Tradu\xc3\xa7\xc3\xa3o.pak", NULL)->on, "on again");
    printf("%s\n", fails ? "FAILED" : "all ok");
    return fails != 0;
}
