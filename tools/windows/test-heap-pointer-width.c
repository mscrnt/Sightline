/* Host addresses in the game heap's root, its memory pools, and the game
 * variables filled from them, checked on the game's OWN compiled objects
 * (tools/windows/test-heap-pointer-width.ps1 links build\win64's or
 * build\win32's src_memp.o, src_game_viewport.o and src_game_rsp.o).
 *
 * The heap this program hands to the pools is memory it commits ABOVE 4 GB
 * on Win64 - where sl_native_heap never places it today (it pins the heap
 * low) - so any step that kept only the low half of an address fails here:
 *   mempCheckMemflagTokens / mempSetBankStarts   the pool area and each bank
 *   mempResetBank, mempAllocBytesInBank, mempAddEntryOfSizeToBank,
 *   mempGetBankSizeLeft                          allocation from the banks
 *   zbufAllocate / zbufSetBuffer / zbufInit / zbufClearCurrentPlayer
 *   rspAllocateBuffers                           variables filled from them
 * Every other symbol the objects reference is a placeholder the paths
 * checked here do not depend on (the .ps1 generates them). Nothing is written
 * into the allocations, no game data is read and the game is not started. */
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <stdint.h>
#include <stdio.h>

typedef struct { uintptr_t w0, w1; } gfx_t;      /* one native Gfx command */
typedef struct { uint8_t *start, *pos, *end, *prevpos; } pool_t;   /* MemoryPool */
enum { P_TOTAL, P_MF, P_2, P_ML, P_STAGE, P_ME, P_PERMANENT, P_COUNT };

extern pool_t g_mempPools[P_COUNT];
/* declared here, not from memp.h, so the same test drives an object built
 * from any version of memp.c: the heap goes in as a whole pointer */
void mempCheckMemflagTokens(void *start, int32_t size);
void *mempAllocBytesInBank(uint32_t bytes, uint8_t bank);
int mempAddEntryOfSizeToBank(void *allocation, int32_t newsize, uint8_t bank);
int32_t mempGetBankSizeLeft(uint8_t bank);
void mempResetBank(uint8_t bank);

extern intptr_t z_buffer;
extern intptr_t g_gfxRdpOutputBufferStart, g_gfxRdpOutputBufferEnd;
void zbufAllocate(void);
void zbufSetBuffer(intptr_t buffer, int32_t width, int32_t height);
gfx_t *zbufInit(gfx_t *gdl);
gfx_t *zbufClearCurrentPlayer(gfx_t *gdl);
void rspAllocateBuffers(void);

gfx_t *glassRenderShards(gfx_t *gdl);

#define HEAP_BYTES (16u << 20)                  /* sl_native_heap's size */

/* For glassRenderShards (src_game_glass.o): the native shim's identity
 * osVirtualToPhysical (sl_ultra_shim.c), and the two matrix getters, which
 * hand back matrices in the high heap - the matrices a G_MTX names. */
static uint8_t *g_heap;
uintptr_t osVirtualToPhysical(void *a) { return (uintptr_t) a; }
void *currentPlayerGetProjectionMatrix(void) { return g_heap + 0x200000; }
void *currentPlayerGetMatrix10C8(void) { return g_heap + 0x200040; }

static int g_fail, g_checks;
static void ck(int cond, const char *what)
{
    g_checks++;
    if (!cond) g_fail++;
    printf("  %s  %s\n", cond ? "ok  " : "FAIL", what);
}

static gfx_t *find(gfx_t *from, gfx_t *to, unsigned op)
{
    for (; from < to; from++)
        if (((from->w0 >> 24) & 0xffu) == op) return from;
    return NULL;
}

static int inside(const void *p, const uint8_t *heap)
{
    return (const uint8_t *) p >= heap && (const uint8_t *) p <= heap + HEAP_BYTES;
}

int main(void)
{
    static gfx_t dl[64];
    gfx_t *end, *c;
    uint8_t *heap = NULL, *p, *q;
    uintptr_t want;
    size_t i;
    int b, all_inside = 1;

    setvbuf(stdout, NULL, _IONBF, 0);           /* every line survives a kill */

    /* the heap: above 4 GB on Win64; anywhere free on Win32 */
#if UINTPTR_MAX > 0xffffffffu
    for (i = 0; i < 64 && heap == NULL; i++)
        heap = (uint8_t *) VirtualAlloc((void *) (uintptr_t) (0x700000000ull + i * 0x10000000ull),
                                        HEAP_BYTES, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE);
#else
    heap = (uint8_t *) VirtualAlloc(NULL, HEAP_BYTES, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE);
#endif
    if (heap == NULL) { printf("FAIL  could not commit the test heap\n"); return 2; }
    g_heap = heap;
    printf("  heap at %p\n", (void *) heap);
#if UINTPTR_MAX > 0xffffffffu
    ck((uintptr_t) heap > 0xffffffffu, "the heap lies above 4 GB");
#endif

    /* ---- the pools, as bossInitMainthreadData sets them up ---- */
    mempCheckMemflagTokens(heap, (int32_t) HEAP_BYTES);
    ck(g_mempPools[P_TOTAL].start == heap, "pool area: TOTAL starts at the whole heap address");
    ck(g_mempPools[P_TOTAL].end == heap + HEAP_BYTES, "pool area: TOTAL ends at the heap's whole end");
    for (b = P_MF; b < P_COUNT; b++)
        if (!inside(g_mempPools[b].start, heap) || !inside(g_mempPools[b].end, heap)) all_inside = 0;
    ck(all_inside, "every bank's start and end lie inside the heap, at full width");
    ck(g_mempPools[P_PERMANENT].end == heap + HEAP_BYTES, "the last bank ends at the heap's end");
    ck(g_mempPools[P_STAGE].start == heap && g_mempPools[P_STAGE].end == g_mempPools[P_PERMANENT].start,
       "the stage bank starts at the heap and meets the permanent bank");
    if (!all_inside || g_mempPools[P_TOTAL].start != heap) {
        /* Pools that lost the heap's upper half point outside it (a heap
         * whose low 32 bits are zero leaves them NULL, and the game's
         * allocator then spins forever on a NULL position). Nothing below
         * can run meaningfully; it is reported, not attempted. */
        g_checks += 10;
        g_fail += 10;
        printf("  FAIL  allocation and the variables filled from it: not run, the pools do"
               " not hold the whole heap address (10 checks)\n");
        printf("heap pointer width: %d checks, %d failed\n", g_checks, g_fail);
        return 1;
    }

    mempResetBank(P_PERMANENT);
    mempResetBank(P_STAGE);
    ck(g_mempPools[P_STAGE].pos == g_mempPools[P_STAGE].start
       && g_mempPools[P_PERMANENT].pos == g_mempPools[P_PERMANENT].start,
       "mempResetBank: each bank's position is its whole start");

    /* ---- allocation from the banks ---- */
    p = (uint8_t *) mempAllocBytesInBank(0x40, P_STAGE);
    q = (uint8_t *) mempAllocBytesInBank(0x40, P_STAGE);
    ck(p == g_mempPools[P_STAGE].start && q == p + 0x40,
       "mempAllocBytesInBank: stage allocations are whole addresses in order");
    ck(mempAddEntryOfSizeToBank(q, 0x20, P_STAGE) == 1 && g_mempPools[P_STAGE].pos == q + 0x20,
       "mempAddEntryOfSizeToBank: the last allocation shrinks in place");
    ck(mempGetBankSizeLeft(P_STAGE) == (int32_t) (g_mempPools[P_STAGE].end - g_mempPools[P_STAGE].pos),
       "mempGetBankSizeLeft: the room left is the bank's end less its position");
    p = (uint8_t *) mempAllocBytesInBank(0x40, P_PERMANENT);
    ck(p == g_mempPools[P_PERMANENT].start, "mempAllocBytesInBank: a permanent allocation is a whole address");

    /* ---- game variables filled from those pools ---- */
    z_buffer = 0;
    want = ((uintptr_t) g_mempPools[P_STAGE].pos + 0x3f) & ~(uintptr_t) 0x3f;
    zbufAllocate();
    ck((uintptr_t) z_buffer == want, "zbufAllocate: z_buffer holds the whole aligned stage allocation");

    want = (uintptr_t) (heap + 0x123440);
    zbufSetBuffer((intptr_t) want, 320, 240);
    ck((uintptr_t) z_buffer == want, "zbufSetBuffer: z_buffer holds the whole address passed");
    end = zbufInit(dl);
    c = find(dl, end, 0xFE);                    /* G_SETZIMG */
    ck(c != NULL && c->w1 == (want & ~(uintptr_t) 0x3f),
       "zbufInit: G_SETZIMG carries the depth buffer's whole address");
    for (i = 0; i < sizeof dl / sizeof dl[0]; i++) dl[i].w0 = dl[i].w1 = 0;
    end = zbufClearCurrentPlayer(dl);
    c = find(dl, end, 0xFF);                    /* G_SETCIMG */
    ck(c != NULL && c->w1 == want,
       "zbufClearCurrentPlayer: G_SETCIMG carries the depth buffer's whole address");

    want = (uintptr_t) g_mempPools[P_PERMANENT].pos;
    rspAllocateBuffers();
    ck((uintptr_t) g_gfxRdpOutputBufferStart == want,
       "rspAllocateBuffers: the start is the whole permanent allocation");
    ck((uintptr_t) g_gfxRdpOutputBufferEnd == want + 0xA000u,
       "rspAllocateBuffers: the end is the whole allocation plus its size");

    /* ---- glassRenderShards: the closing projection and model-view G_MTX ---- */
    {
        gfx_t *m1 = NULL, *m2 = NULL;
        for (i = 0; i < sizeof dl / sizeof dl[0]; i++) dl[i].w0 = dl[i].w1 = 0;
        end = glassRenderShards(dl);
        for (c = dl; c < end; c++)
            if (((c->w0 >> 24) & 0xffu) == 0x01) { m1 = m2; m2 = c; }   /* G_MTX, plain F3D */
        ck(m1 != NULL && m1->w1 == (uintptr_t) currentPlayerGetProjectionMatrix(),
           "glassRenderShards: the projection G_MTX carries the matrix's whole address");
        ck(m2 != NULL && m2->w1 == (uintptr_t) currentPlayerGetMatrix10C8(),
           "glassRenderShards: the model-view G_MTX carries the matrix's whole address");
    }

    printf("heap pointer width: %d checks, %d failed\n", g_checks, g_fail);
    return g_fail ? 1 : 0;
}
