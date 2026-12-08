/*
 * texAlignIndices (src/game/image.c), the game's own compiled object, with
 * its output above 4 GB on Win64.
 *
 * texInflateZlib decompresses each paletted image into a scratch buffer and
 * hands it to texAlignIndices, which copies the palette indices into the
 * texture pool with each row padded to 8 bytes. The pool lives in the game
 * heap. The row padding rounds the output pointer up to the next multiple of
 * 8; done through 32 bits, an output above 4 GB lost its upper half after
 * the first row, and the next row was written to that low address. Measured
 * with the game heap at 0x200000000 (the SL_HEAP_HIGH diagnostic build): a
 * WRITE fault at 0x9d738 in texAlignIndices, called from texInflateZlib, on
 * the Dam stage boot.
 *
 * The destination here sits at 0x200000000 + 0x9d738 on x64 (that run's low
 * half) and at 0x90000000 + 0x9d738 on x86. Each row's padding is filled with
 * a sentinel first, so the check sees both the indices and the untouched pad
 * bytes. A vectored handler reports any access violation and ends the
 * process with exit 3, so a write through a truncated pointer is reported
 * whatever happens to be mapped at the low address.
 *
 * Scenarios (one per process):
 *   ci8 - TEXFORMAT_RGBA16_CI8, 20 x 6: one byte per index, rows of 20
 *         padded to 24, 144 bytes returned
 *   ci4 - TEXFORMAT_IA16_CI4, 13 x 5: two indices per byte, rows of 7
 *         padded to 8, 40 bytes returned
 */
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <windows.h>

int texAlignIndices(unsigned char *src, int width, int height, int format, unsigned char *dst);

#define SENTINEL 0xA5
#define DST_OFFSET 0x9d738u

static LONG CALLBACK on_fault(EXCEPTION_POINTERS *ep)
{
    if (ep->ExceptionRecord->ExceptionCode == EXCEPTION_ACCESS_VIOLATION) {
        printf("  FAIL  access violation: %s at %p (pc %p)\n",
               ep->ExceptionRecord->ExceptionInformation[0] == 1 ? "write" : "read",
               (void *) ep->ExceptionRecord->ExceptionInformation[1],
               ep->ExceptionRecord->ExceptionAddress);
        fflush(stdout);
        ExitProcess(3);
    }
    return EXCEPTION_CONTINUE_SEARCH;
}

static int fails;
static void check(int ok, const char *what, long long got, long long want)
{
    printf("  %s  %s", ok ? "ok  " : "FAIL", what);
    if (!ok) printf(" (got %lld, want %lld)", got, want);
    printf("\n");
    if (!ok) fails++;
}

int main(int argc, char **argv)
{
#ifdef _WIN64
    const uintptr_t base = (uintptr_t) 0x200000000ull;
#else
    const uintptr_t base = (uintptr_t) 0x90000000u;
#endif
    const char *scenario = argc > 1 ? argv[1] : "";
    unsigned char src[256];
    unsigned char *arena, *dst;
    int width, height, format, perbyte, rowbytes, stride, n, y, x, i;

    AddVectoredExceptionHandler(1, on_fault);
    arena = VirtualAlloc((void *) base, 0x200000, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE);
    if (arena != (unsigned char *) base) {
        printf("  FAIL  could not commit the arena at %p\n", (void *) base);
        return 2;
    }
    dst = arena + DST_OFFSET;
    printf("  output at %p\n", (void *) dst);

    if (strcmp(scenario, "ci8") == 0) {
        width = 20; height = 6; format = 0x09; perbyte = 1;
    } else if (strcmp(scenario, "ci4") == 0) {
        width = 13; height = 5; format = 0x0c; perbyte = 2;
    } else {
        printf("  unknown scenario %s\n", scenario);
        return 99;
    }
    rowbytes = (width + perbyte - 1) / perbyte;
    stride = (rowbytes + 7) & ~7;
    for (i = 0; i < (int) sizeof src; i++) src[i] = (unsigned char) (i * 7 + 3);
    memset(dst, SENTINEL, (size_t) stride * (size_t) height + 64);

    n = texAlignIndices(src, width, height, format, dst);

    check(n == stride * height, "returned bytes = rows x padded stride", n, stride * height);
    {
        int idx_ok = 1, pad_ok = 1;
        for (y = 0; y < height; y++) {
            for (x = 0; x < rowbytes; x++)
                if (dst[y * stride + x] != src[y * rowbytes + x]) idx_ok = 0;
            for (x = rowbytes; x < stride; x++)
                if (dst[y * stride + x] != SENTINEL) pad_ok = 0;
        }
        check(idx_ok, "every row's indices at its 8-byte-aligned start", idx_ok, 1);
        check(pad_ok, "row padding untouched", pad_ok, 1);
    }
    for (x = stride * height; x < stride * height + 64; x++)
        if (dst[x] != SENTINEL) break;
    check(x == stride * height + 64, "nothing written past the last row", x, stride * height + 64);
    printf("  texture align (%s): %s\n", scenario, fails ? "FAIL" : "pass");
    return fails ? 1 : 0;
}
