// runtime/nup.c, runtime/romfs_build.c romfs_build_from: nup_test <file.nup> <the same game's folder>: its romfs image is the one
// romfs_build makes of that folder, its exefs the same files, and damaged copies are refused, never read past their end.
// nup_test.sh makes both, with made-up files and the format's own tool. No game files.
#include "nup.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int g_bad;
#define CHECK(c, ...) do { if (!(c)) { g_bad++; printf("FAILED: " __VA_ARGS__); printf("\n"); } } while (0)

static uint8_t *load(const char *p, size_t *n) {
    FILE *f = fopen(p, "rb");
    if (!f) return NULL;
    fseek(f, 0, SEEK_END), *n = (size_t)ftell(f), rewind(f);
    uint8_t *d = malloc(*n + 1);
    *n = fread(d, 1, *n, f), fclose(f);
    return d;
}
static bool same(const char *a, const char *b) {
    size_t na = 0, nb = 0;
    uint8_t *x = load(a, &na), *y = load(b, &nb);
    bool ok = x && y && na == nb && !memcmp(x, y, na);
    free(x), free(y);
    return ok;
}
static bool all(const char *nup, const char *out, bool say) {  // everything read, as the installer does
    char why[256] = "";
    Nup *n = nup_open(nup, why, sizeof why);
    if (!n) { if (say) printf("  %s\n", why); return false; }
    const RomfsEntry *e = NULL;
    uint8_t h[0x60];
    bool ok = nup_main_header(n, 0, h, sizeof h);
    int c = nup_romfs(n, 0, &e);
    ok = ok && c && romfs_build_from(e, c, nup_romfs_read, n, out, NULL, why, sizeof why) && nup_extract_exefs(n, 0, "nup_exefs", why, sizeof why);
    if (say && !ok) printf("  %s\n", why);
    nup_close(n);
    return ok;
}
int main(int argc, char **argv) {
    if (argc < 3) return 2;
    char why[256] = "", romfs[1024], p[1100], q[1100];
    snprintf(romfs, sizeof romfs, "%s/romfs", argv[2]);
    CHECK(nup_is(argv[1]) && !nup_is(argv[2]) && !nup_is(argv[0]), "nup_is");
    CHECK(romfs_build(romfs, "nup_want.bin", NULL, why, sizeof why), "the folder's image: %s", why);
    CHECK(all(argv[1], "nup_got.bin", true), "reading it");
    CHECK(same("nup_want.bin", "nup_got.bin"), "the images differ");
    static const char *const ex[] = {"main", "main.npdm", "sdk", "rtld"};
    for (int i = 0; i < 4; i++) {
        snprintf(p, sizeof p, "%s/exefs/%s", argv[2], ex[i]), snprintf(q, sizeof q, "nup_exefs/%s", ex[i]);
        CHECK(same(p, q), "exefs/%s differs", ex[i]);
    }
    if (argc > 3) return printf("%s\n", g_bad ? "FAILED" : "ok"), g_bad != 0;  // (a whole game: only that)
    size_t n = 0;
    uint8_t *d = load(argv[1], &n);
    int refused = 0, tries = 0;
    srand(7);
    for (int i = 0; i < 400; i++) {  // a byte changed anywhere that counts; or cut short
        size_t at = i < 200 ? (size_t)i % 0x60 : (size_t)rand() % n, len = i % 10 == 9 ? (size_t)rand() % n : n;
        uint8_t was = d[at];
        d[at] ^= (uint8_t)(1 + rand() % 255);
        FILE *f = fopen("nup_bad.nup", "wb");
        fwrite(d, 1, len, f), fclose(f);
        bool ok = all("nup_bad.nup", "nup_bad.bin", false);
        tries++, refused += !ok;
        CHECK(!ok || same("nup_bad.bin", "nup_want.bin"), "byte %zu changed, and read as if it were right", at);
        d[at] = was;
    }
    free(d);
    printf("%d of %d damaged copies refused, the others only in bytes that don't matter\n", refused, tries);
    printf("%s\n", g_bad ? "FAILED" : "ok");
    return g_bad != 0;
}
