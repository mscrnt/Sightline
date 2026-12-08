/*
 * mema (src/mema.c), the game's own compiled object, in arenas below and
 * above 4 GB, at the stage size and at 16 MB.
 *
 * mema is the free-space allocator the room loader takes its buffers from
 * (bgLoadRoomModelData: memaGetLongestFree, memaAlloc, memaRealloc). Its
 * region is one allocation in memp's stage bank (boss.c, memaReset). It
 * records free spaces by address, orders them as unsigned, marks an empty
 * slot with address 0, and ends the table with all-ones end markers.
 * Measured with the game heap at 0x200000000 (the SL_HEAP_HIGH diagnostic
 * build): with addresses held in 32 bits, a region at 0x200000000 became 0,
 * memaGetLongestFree answered 0, memaAlloc returned NULL, and no room loaded.
 *
 * SMALL SCRIPT (scenarios low, high, highoff, edge, upper). Every result is
 * checked at its exact offset from a 256 KB region's base. The expected
 * offsets are the cartridge algorithm's, and the 32-bit build reproduces
 * them. The script covers reset, best-fit allocation, free into the computed
 * slot, grow and shrink through memaRealloc, the defrag-and-merge
 * memaGetLongestFree runs (whose partial merge is the cartridge's result,
 * kept), the all-ones end markers (an allocation larger than the free space
 * fails after eight defrag passes), a grow with no space after the block, and
 * mema7000A2F8's walk over the table's 508 slots.
 *
 * LARGE SCRIPT (scenarios large-*). A free is recorded near slot
 * offset * 508 / size. As an s32 that product overflows once the offset
 * passes 0x408103 (about 4.2 MB). The stage arenas never get there: they are
 * -ma KB from boss.c's memallocstringtable, at most 400 KB. The script sizes
 * every block in units of size / 256, so each slot hint is the same at every
 * region size. It frees blocks at 64/256 of the region (0x400000 of 16 MB,
 * below the overflow) and 65/256 (0x410000, above it), and a block and a
 * memaRealloc tail further up. It checks the slot each free lands in, its
 * reuse, the end markers, a grow with no space, the merge after freeing
 * everything, and the walk. large-scaled runs it in a 256 KB region, where
 * the 32-bit arithmetic is exact: the pre-change object passes it, so the
 * expected slots and offsets are the cartridge algorithm's.
 *
 * OUTSIDE (scenarios outside-end, outside-below). A free whose address is
 * not inside the region has no slot. The last in-range byte lands in the last
 * slot; a free at the region's end, or below its base, must stop the process
 * through sl_fatalf (exit 4 here) rather than record a space.
 *
 * A vectored handler reports any access violation (exit 3).
 *
 * Arenas (region base, size):
 *   x64: low 0x20000000; high 0x200000000 (its low half is the empty-slot
 *        value); highoff 0x2001c9070 (its low half is an unmapped low
 *        address); edge 0xfffe0000 (crosses 4 GB at +0x20000) - all 256 KB.
 *        large-scaled 0x20000000, 256 KB; large-low 0x20000000, large-high
 *        0x200000000 and large-edge 0xff800000 (crosses 4 GB at +8 MB),
 *        16 MB.
 *   x86: low 0x20000000; upper 0x90000000 (negative as an s32, as KSEG0
 *        addresses are on the cartridge) - 256 KB. large-scaled 0x20000000,
 *        256 KB; large-low 0x20000000 and large-upper 0x90000000, 16 MB.
 *   both: outside-end, outside-below at 0x20000000, 256 KB.
 */
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <windows.h>

void memaReset(void *heapaddr, unsigned int heapsize);
void *memaAlloc(unsigned int amount);
void memaFree(void *addr, int size);
int memaGetLongestFree(void);
int memaRealloc(uintptr_t addr, unsigned int oldsize, unsigned int newsize);
void mema7000A2F8(void (*func)(uintptr_t, void *));

void debTryAdd(void *a, const char *b) { (void) a; (void) b; }

/* The game's hard stop (src/platform/sl_ultra_shim.c prints and exits 2). */
void sl_fatalf(const char *fmt, unsigned v)
{
    printf("  sl_fatalf: ");
    printf(fmt, v);
    fflush(stdout);
    ExitProcess(4);
}

#define SIZE 0x40000u
#define LARGE 0x1000000u

static LONG CALLBACK on_fault(EXCEPTION_POINTERS *ep)
{
    if (ep->ExceptionRecord->ExceptionCode == EXCEPTION_ACCESS_VIOLATION) {
        printf("  FAIL  access violation at %p (pc %p)\n",
               (void *) ep->ExceptionRecord->ExceptionInformation[1],
               ep->ExceptionRecord->ExceptionAddress);
        fflush(stdout);
        ExitProcess(3);
    }
    return EXCEPTION_CONTINUE_SEARCH;
}

static int fails;
static unsigned char *R;

static void ck(int ok, const char *what)
{
    printf("  %s  %s\n", ok ? "ok  " : "FAIL", what);
    fflush(stdout);
    if (!ok) fails++;
}

/* p must be the region base + off (off < 0: NULL) */
static void at(const char *what, void *p, long long off)
{
    char line[200];
    if (off < 0) {
        snprintf(line, sizeof line, "%s = NULL (got %p)", what, p);
        ck(p == NULL, line);
    } else {
        snprintf(line, sizeof line, "%s = base + 0x%llx (got %p)", what, off, p);
        ck((unsigned char *) p == R + off, line);
    }
}

static void eq(const char *what, long long got, long long want)
{
    char line[200];
    snprintf(line, sizeof line, "%s = 0x%llx (got 0x%llx)", what, want, got);
    ck(got == want, line);
}

static uintptr_t walk_first;
static int walk_count;
static void walker(uintptr_t end, void *space)
{
    (void) space;
    if (walk_count++ == 0) walk_first = end;
}

/* The table slot whose free space ends at `end` (-1: none). */
static uintptr_t find_end;
static int find_slot, find_i;
static void finder(uintptr_t end, void *space)
{
    (void) space;
    if (end == find_end && find_slot < 0) find_slot = find_i;
    find_i++;
}
static void slot(const char *what, unsigned char *p, unsigned int size, int want)
{
    char line[200];
    find_end = (uintptr_t) p + size;
    find_slot = -1;
    find_i = 0;
    mema7000A2F8(finder);
    snprintf(line, sizeof line, "%s is recorded in slot %d (got %d)", what, want, find_slot);
    ck(find_slot == want, line);
}

static void walk_checks(unsigned int size)
{
    char line[200];
    walk_count = 0;
    mema7000A2F8(walker);
    snprintf(line, sizeof line, "the walk's first space ends at base + 0x%x (got %p)",
             size, (void *) walk_first);
    ck(walk_first == (uintptr_t) R + size, line);
    /* the walk visits every slot of the table, empty ones included, and
     * stops at the first end marker */
    eq("slots walked before the end marker", walk_count, 509 - 1);
}

static void run_small(void)
{
    unsigned char *a, *b, *c, *d, *e, *f, *g;

    memaReset(R, SIZE);
    eq("longest free after reset", memaGetLongestFree(), SIZE);

    a = memaAlloc(0x1000); at("alloc 0x1000", a, 0x0);
    b = memaAlloc(0x2000); at("alloc 0x2000", b, 0x1000);
    c = memaAlloc(0x3000); at("alloc 0x3000", c, 0x3000);

    /* freed into slot (0x1000 * 508) / SIZE = 7, inside the first 16 the
     * best-fit scan reads: an exact fit wins */
    memaFree(b, 0x2000);
    d = memaAlloc(0x2000); at("alloc 0x2000 after freeing it (exact fit reused)", d, 0x1000);

    /* grow c in place: the free space starts right after it */
    eq("realloc 0x3000 -> 0x4000 (grow in place)", memaRealloc((uintptr_t) c, 0x3000, 0x4000), 1);
    e = memaAlloc(0x100); at("alloc 0x100 after the grow", e, 0x7000);

    /* shrink c: [0x4000, 0x7000) is freed into slot 31, past the scan's
     * first 16, so the next fit comes from the large space */
    eq("realloc 0x4000 -> 0x1000 (shrink frees the tail)", memaRealloc((uintptr_t) c, 0x4000, 0x1000), 1);
    f = memaAlloc(0x3000); at("alloc 0x3000 after the shrink", f, 0x7100);

    memaFree(a, 0x1000);
    memaFree(d, 0x2000);
    memaFree(c, 0x1000);
    memaFree(e, 0x100);
    memaFree(f, 0x3000);
    /* the cartridge's defrag passes merge [0xa100, SIZE) but leave the
     * spaces below it unmerged: the 32-bit build gives 0x35f00 */
    eq("longest free after freeing everything (the cartridge's defrag result)", memaGetLongestFree(), SIZE - 0xa100);

    g = memaAlloc(SIZE); at("alloc the whole region", g, 0x0);
    at("alloc 1 byte from a full region (reaches the end markers)", memaAlloc(1), -1);
    memaFree(g, SIZE);
    eq("longest free after freeing the whole region", memaGetLongestFree(), SIZE);
    at("alloc one byte more than the region", memaAlloc(SIZE + 1), -1);
    eq("realloc grow with no space after the block", memaRealloc((uintptr_t) R, SIZE, SIZE + 0x10), 0);

    walk_checks(SIZE);
}

/* size = 256 units; slot hints are (offset in units * 508) / 256 */
static void run_large(unsigned int size)
{
    const unsigned int u = size / 256;
    unsigned char *p0, *p1, *p2, *p3, *p4, *p5, *q1, *q2, *q4, *q5;

    memaReset(R, size);
    eq("longest free after reset", memaGetLongestFree(), size);

    p0 = memaAlloc(64 * u);  at("alloc 64u", p0, 0);
    p1 = memaAlloc(u);       at("alloc u at 64u (below the s32 product overflow at 16 MB)", p1, 64ll * u);
    p2 = memaAlloc(u);       at("alloc u at 65u (above it at 16 MB)", p2, 65ll * u);
    p3 = memaAlloc(14 * u);  at("alloc 14u", p3, 66ll * u);
    p4 = memaAlloc(16 * u);  at("alloc 16u", p4, 80ll * u);
    p5 = memaAlloc(160 * u); at("alloc 160u (the rest of the region)", p5, 96ll * u);
    at("alloc 1 byte from a full region (reaches the end markers)", memaAlloc(1), -1);

    memaFree(p1, u);
    slot("the space freed at 64u", p1, u, 127);
    memaFree(p2, u);
    slot("the space freed at 65u", p2, u, 128);
    memaFree(p4, 16 * u);
    slot("the space freed at 80u", p4, 16 * u, 158);
    eq("realloc 160u -> 64u (shrink frees [160u, 256u))", memaRealloc((uintptr_t) p5, 160 * u, 64 * u), 1);
    slot("the tail freed at 160u", p5 + 64 * u, 96 * u, 317);

    /* none of the first 16 slots holds a space, so each allocation takes the
     * first slot large enough */
    q1 = memaAlloc(u);       at("alloc u reuses the space at 64u", q1, 64ll * u);
    q2 = memaAlloc(u);       at("alloc u reuses the space at 65u", q2, 65ll * u);
    q4 = memaAlloc(16 * u);  at("alloc 16u reuses the space at 80u", q4, 80ll * u);
    q5 = memaAlloc(96 * u);  at("alloc 96u reuses the tail at 160u", q5, 160ll * u);
    at("alloc 1 byte from the full region again", memaAlloc(1), -1);
    eq("realloc grow of the last block with no space after it", memaRealloc((uintptr_t) q5, 96 * u, 97 * u), 0);
    eq("realloc grow of 14u with a block after it", memaRealloc((uintptr_t) p3, 14 * u, 15 * u), 0);

    memaFree(p0, 64 * u);
    memaFree(q1, u);
    memaFree(q2, u);
    memaFree(p3, 14 * u);
    memaFree(q4, 16 * u);
    memaFree(p5, 64 * u);
    memaFree(q5, 96 * u);
    slot("the space freed at 66u", p3, 14 * u, 130);
    slot("the space freed at 96u", p5, 64 * u, 190);
    eq("longest free after freeing everything (slots in address order: one merge)", memaGetLongestFree(), size);
    at("alloc the whole region", memaAlloc(size), 0);
    at("alloc 1 byte from the full region", memaAlloc(1), -1);
    memaFree(R, size);
    walk_checks(size);
}

int main(int argc, char **argv)
{
    const char *s = argc > 1 ? argv[1] : "";
    uintptr_t base, region;
    unsigned int size = SIZE;
    int large = 0, outside = 0;

    AddVectoredExceptionHandler(1, on_fault);
    if (strcmp(s, "low") == 0)                { region = 0x20000000u; }
    else if (strcmp(s, "large-scaled") == 0)  { region = 0x20000000u; large = 1; }
    else if (strcmp(s, "large-low") == 0)     { region = 0x20000000u; size = LARGE; large = 1; }
    else if (strcmp(s, "outside-end") == 0)   { region = 0x20000000u; outside = 1; }
    else if (strcmp(s, "outside-below") == 0) { region = 0x20000000u; outside = 2; }
#ifdef _WIN64
    else if (strcmp(s, "high") == 0)          { region = (uintptr_t) 0x200000000ull; }
    else if (strcmp(s, "highoff") == 0)       { region = (uintptr_t) 0x2001c9070ull; }
    else if (strcmp(s, "edge") == 0)          { region = (uintptr_t) 0xfffe0000ull; }
    else if (strcmp(s, "large-high") == 0)    { region = (uintptr_t) 0x200000000ull; size = LARGE; large = 1; }
    else if (strcmp(s, "large-edge") == 0)    { region = (uintptr_t) 0xff800000ull; size = LARGE; large = 1; }
#else
    else if (strcmp(s, "upper") == 0)         { region = 0x90000000u; }
    else if (strcmp(s, "large-upper") == 0)   { region = 0x90000000u; size = LARGE; large = 1; }
#endif
    else { printf("  unknown scenario %s\n", s); return 99; }

    /* outside-below frees 16 bytes under the region: keep them mapped */
    base = (region - (outside ? 0x10000 : 0)) & ~(uintptr_t) 0xffff;
    if (VirtualAlloc((void *) base, (region - base) + size, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE)
        != (void *) base) {
        printf("  FAIL  could not commit the arena at %p\n", (void *) base);
        return 2;
    }
    R = (unsigned char *) region;
    printf("  region %p, 0x%x bytes\n", (void *) R, size);

    if (outside) {
        memaReset(R, SIZE);
        at("alloc the whole region", memaAlloc(SIZE), 0);
        memaFree(R + SIZE - 0x10, 0x10);
        slot("the region's last 16 bytes (inside: the last slot)", R + SIZE - 0x10, 0x10, 507);
        if (outside == 1) {
            printf("  freeing 16 bytes at the region's end: expect sl_fatalf\n");
            fflush(stdout);
            memaFree(R + SIZE, 0x10);
        } else {
            printf("  freeing 16 bytes below the region's base: expect sl_fatalf\n");
            fflush(stdout);
            memaFree(R - 0x10, 0x10);
        }
        ck(0, "a free outside the region returned without stopping the process");
        printf("  mema (%s): FAIL\n", s);
        return 1;
    }

    if (large) run_large(size); else run_small();

    printf("  mema (%s): %s\n", s, fails ? "FAIL" : "pass");
    return fails ? 1 : 0;
}
