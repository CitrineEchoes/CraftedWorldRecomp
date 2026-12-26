// Windows guest window, as the game uses it (runtime/platform/windows_mem.c: platform.h's plat_reserve_guest, plat_commit,
// plat_written_pages, plat_protect, plat_reset_guest, and the exception handler's first-touch commit). Standalone: no
// game, no SDL, the real memory code. A module's pages at a second address (plat_share, plat_alias) were for code mods,
// removed: here they only have to say no.
//
// Build and run on a Windows host natively (MSYS2 UCRT64 clang), or cross-built by clang's
// MinGW target and run under Wine on a Linux host: `make test-win-native` (this and the Windows runtime's other tests),
// `make test-win-alias` (just this one); WINE=... for Proton-GE's, WIN_PREFIX=<a throwaway prefix>.
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "platform.h"

// rt.h's layout (the real places), without its generated-code headers.
enum {
    TEST_GUEST_RESERVE_LO = 0x6FFF000000ull,  // GUEST_RESERVE_LO
    TEST_GUEST_HI = 0x7320000000ull,          // GUEST_HI
    TEST_GUEST_LO = 0x7000000000ull,          // GUEST_LO, MAIN_BASE
};

bool rt_fault_watch(uint64_t fault_addr, uint64_t host_pc) {  // (runtime/dispatch.c's watchpoints)
    (void)fault_addr, (void)host_pc;
    return false;
}

static int g_checks, g_failed;
static void check(bool ok, const char *what) {
    g_checks++;
    if (!ok) g_failed++;
    printf("%s  %s\n", ok ? "ok  " : "FAIL", what);
}

static void check64(uint64_t got, uint64_t want, const char *what) {
    g_checks++;
    bool ok = got == want;
    if (!ok) g_failed++;
    printf("%s  %s (%#llx, want %#llx)\n", ok ? "ok  " : "FAIL", what, (unsigned long long)got, (unsigned long long)want);
}

#define B8(a) (*(volatile uint8_t *)(uintptr_t)(a))
#define B64(a) (*(volatile uint64_t *)(uintptr_t)(a))

int main(void) {
    setvbuf(stdout, NULL, _IONBF, 0);
    const uint64_t AT = TEST_GUEST_LO, SIZE = 0x300000, NEXT = AT + SIZE;
    const uint64_t HEAP = 0x7200000000ull;  // (far from anything committed)

    check(plat_reserve_guest(TEST_GUEST_RESERVE_LO, TEST_GUEST_HI), "reserve the guest window");
    check(!plat_reserve_guest(TEST_GUEST_RESERVE_LO, TEST_GUEST_HI), "a window that is taken is refused");

    // As the loader does before a module's code is copied in
    plat_commit(AT, SIZE);
    check64(B64(AT), 0, "committed memory reads back zero");
    check64(B64(NEXT - 8), 0, "up to its end");
    B8(AT + 0x1234) = 0x5a;
    plat_commit(AT, SIZE);
    check64(B8(AT + 0x1234), 0x5a, "committed again, it keeps what it has");

    // Which pages were written since the last question (the renderer's vertex and index cache)
    uint64_t pages[4], page = 0;
    plat_written_pages(AT, SIZE, pages, 4, &page);
    check64((uint64_t)(int64_t)plat_written_pages(AT, SIZE, pages, 4, &page), 0, "nothing written: no pages");
    B8(AT + 0x2005) = 1;
    B8(AT + 0x200000) = 2;
    check64((uint64_t)(int64_t)plat_written_pages(AT, SIZE, pages, 4, &page), 2, "two pages written");
    check64(page, 4096, "of 4 KB");
    check(pages[0] == AT + 0x2000 && pages[1] == AT + 0x200000, "the ones that were");
    check64((uint64_t)(int64_t)plat_written_pages(AT, SIZE, pages, 4, &page), 0, "and not told twice");

    // Memory nobody has committed: the access violation handler commits it and the access is made again
    check64(B64(NEXT), 0, "a first touch (access violation) reads zero");
    B8(NEXT + 0x40) = 0x77;
    check64(B8(NEXT + 0x40), 0x77, "and is writable after the handler's commit");
    B8(HEAP + 0xffff) = 0x33;
    check64(B8(HEAP + 0xffff), 0x33, "a first touch that is a write");

    check(plat_protect(AT, 0x10000, PLAT_PROT_READ) == 0, "memory made read-only");
    check64(B8(AT + 0x1234), 0x5a, "is still read");
    check(plat_protect(AT, 0x10000, PLAT_PROT_RW) == 0, "and writable again");
    B8(AT + 0x1234) = 0x5b;
    check64(B8(AT + 0x1234), 0x5b, "takes a write");

    check(!plat_share(AT, SIZE), "no shared pages (code mods only)");
    check(!plat_alias(0x7100000000ull, AT, SIZE), "no second address for them");

    // "Restart game": every page of the guest's window given back, then used again
    check(plat_reset_guest(TEST_GUEST_LO, TEST_GUEST_HI), "plat_reset_guest");
    check64(B8(AT + 0x1234), 0, "after the reset a first touch reads zero");
    check64(B8(HEAP + 0xffff), 0, "everywhere");
    plat_commit(AT, 0x10000);
    B8(AT) = 0x11;
    check64(B8(AT), 0x11, "a fresh commit after the reset is writable");

    printf("\n%d checks, %d failed\n", g_checks, g_failed);
    return g_failed ? 1 : 0;
}
