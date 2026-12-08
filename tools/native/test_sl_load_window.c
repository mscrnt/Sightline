/**
 * Offline check for the [load-window] capture and its report.
 *
 * It compiles and links the REAL src/native/sl_crash_memp.c - the same
 * translation unit the game links - and supplies only the globals that file
 * reads from the allocator, the decompressor and the frame pump. Nothing here
 * copies the capture or the printer: every assertion is made against the bytes
 * the shipped reporter produces.
 *
 * What it proves:
 *   1. FRESH, CACHED, FILESIZE and CALLER are each recorded for the right
 *      inputs, with a reused byte count classified CACHED whatever site
 *      reused it.
 *   2. The overflow latch is recorded as it stood when the window was sized,
 *      separately from its value after the allocation.
 *   3. Sequence numbers increase by one per load and the lifecycle runs
 *      SETUP -> DECOMPRESSING -> DONE, with a zero result giving FAILED.
 *   4. A finished load is labelled finished and is never reported as the
 *      current load, even when it is the newest record.
 *   5. The ring retains the last SL_LW_RING records and reports the dropped
 *      count exactly.
 *   6. The report stays inside SL_MEMP_REPORT_WORST with the ring full, never
 *      writes past a capacity it is given, and writes nothing at all below
 *      SL_MEMP_REPORT_MIN.
 *
 * No system header is included: ultra64.h supplies its own size_t and
 * uintptr_t for this tree, and the handful of C library entry points used here
 * are declared directly - the same reason sl_crash_memp.c declares snprintf
 * itself.
 *
 * Build with the MSYS2 drivers tools/windows/build.ps1 uses, for both
 * architectures, from the repository root:
 *
 *   x86_64-w64-mingw32-gcc -m64 -std=gnu89 -fms-extensions -fno-builtin \
 *     -I. -Iinclude -Iinclude/PR -Isrc -Isrc/game \
 *     -DVERSION_US -DLANG_US -DREFRESH_NTSC -DLEFTOVERDEBUG \
 *     -DLEFTOVERSPECTRUM -DBUGFIX_R0 -DBYTEMATCH -DTARGET_N64 -D_LANGUAGE_C \
 *     tools/native/test_sl_load_window.c src/native/sl_crash_memp.c -o t.exe
 */
#include <ultra64.h>
#include <memp.h>

#include "../../src/native/sl_load_window.h"

extern int sl_memp_state_report(char *out, int capacity);

extern int    printf(const char *, ...);
extern int    sprintf(char *, const char *, ...);
extern char  *strstr(const char *, const char *);
extern char  *strchr(const char *, int);
extern size_t strlen(const char *);
extern void  *memset(void *, int, size_t);
extern void  *memcpy(void *, const void *, size_t);

/* ---- the globals sl_crash_memp.c reads ---------------------------------- */

MemoryPool g_mempPools[MEMPOOL_COUNT];
s32        needmemallocation;

u8  *rz_inbuf;
u8  *rz_outbuf;
u32  rz_inptr;
u32  rz_wp;

struct AnimModelSlot *g_AnimModelSlots;
struct ModelSlot     *g_ModelSlots;
s32                   g_MaxModelSlots;
s32                   g_MaxAnimModelSlots;

static unsigned g_fake_frame;
unsigned sl_frames_completed(void) { return g_fake_frame; }

static unsigned char g_arena[0x40000];
void *sl_native_heap(u32 *size) { if (size) *size = sizeof g_arena; return g_arena; }

/* ---- harness ------------------------------------------------------------ */

static int g_fail;
static int g_checks;

static void ck(int ok, const char *what)
{
    g_checks++;
    if (!ok) { g_fail++; printf("FAIL  %s\n", what); }
    else     { printf("ok    %s\n", what); }
}

static char g_rep[65536];

static int report(void)
{
    memset(g_rep, 0, sizeof g_rep);
    return sl_memp_state_report(g_rep, (int) sizeof g_rep);
}

/* The sequence numbers are counted here as well, so the ring arithmetic is
 * checked against calls actually made rather than against a hand count. */
static unsigned g_opened;

static unsigned lw_open(int reqbank, int sizefrom, int prior, int latch,
                        unsigned bytes, const void *dest)
{
    g_opened++;
    return sl_load_window_open(reqbank, sizefrom, prior, latch, bytes, dest);
}

/* Is there a [load-window] row for `seq` whose line contains `needle`? */
static int row_has(unsigned seq, const char *needle)
{
    char pfx[64];
    const char *p = g_rep;
    sprintf(pfx, "load-window         %u ", seq);
    while ((p = strstr(p, pfx)) != NULL) {
        const char *eol = strchr(p, '\n');
        size_t len = eol ? (size_t) (eol - p) : strlen(p);
        char line[1024];
        if (len >= sizeof line) len = sizeof line - 1;
        memcpy(line, p, len);
        line[len] = '\0';
        if (strstr(line, needle) != NULL) return 1;
        p += strlen(pfx);
    }
    return 0;
}

static int has_row(unsigned seq)
{
    char pfx[64];
    sprintf(pfx, "load-window         %u ", seq);
    return strstr(g_rep, pfx) != NULL;
}

static int has(const char *needle) { return strstr(g_rep, needle) != NULL; }

/* Banks over one static arena, so bank_of() has something to resolve. STAGE
 * and PERMANENT are the two the sizing paths disagree about. */
static void pools_init(void)
{
    int i;
    unsigned char *a = g_arena;
    for (i = 0; i < MEMPOOL_COUNT; i++) {
        g_mempPools[i].start   = a;
        g_mempPools[i].end     = a;
        g_mempPools[i].pos     = a;
        g_mempPools[i].prevpos = NULL;
    }
    g_mempPools[MEMPOOL_TOTAL].start = a;
    g_mempPools[MEMPOOL_TOTAL].end   = a + 0x40000;
    g_mempPools[MEMPOOL_TOTAL].pos   = NULL;

    g_mempPools[MEMPOOL_STAGE].start = a;
    g_mempPools[MEMPOOL_STAGE].pos   = a + 0x1000;
    g_mempPools[MEMPOOL_STAGE].end   = a + 0x30000;

    g_mempPools[MEMPOOL_PERMANENT].start = a + 0x30000;
    g_mempPools[MEMPOOL_PERMANENT].pos   = a + 0x30000;
    g_mempPools[MEMPOOL_PERMANENT].end   = a + 0x40000;
}

static void check_ring_counts(const char *what)
{
    char want[128];
    unsigned retained = (g_opened < (unsigned) SL_LW_RING)
                        ? g_opened : (unsigned) SL_LW_RING;
    unsigned dropped  = (g_opened > (unsigned) SL_LW_RING)
                        ? g_opened - (unsigned) SL_LW_RING : 0u;
    sprintf(want, "slots %d  opened %u  retained %u  dropped %u",
            SL_LW_RING, g_opened, retained, dropped);
    ck(has(want), what);
}

int main(void)
{
    unsigned a, b, c, d, e, f;
    int n, i;

    pools_init();

    /* ---- 1. the four sizing sources, and the latch at sizing time ------ */

    g_fake_frame = 100;
    needmemallocation = 0;
    a = lw_open(MEMPOOL_STAGE, SL_LW_FROM_BANK, 0, 0, 0x2000, g_arena + 0x1000);
    ck(a == 1, "the first load is sequence 1");

    /* The latch was already set when this one was sized, so its FRESH number
     * describes PERMANENT and not the bank asked about. */
    g_fake_frame = 101;
    needmemallocation = 1;
    b = lw_open(MEMPOOL_STAGE, SL_LW_FROM_BANK, 0, 1, 0x3000, g_arena + 0x31000);
    ck(b == 2, "sequence numbers increase by one per load");

    /* A reused per-file size: nominally the bank path, actually neither. */
    g_fake_frame = 102;
    c = lw_open(MEMPOOL_STAGE, SL_LW_FROM_BANK, 0x1234, 1, 0x1234,
                g_arena + 0x2000);

    g_fake_frame = 103;
    needmemallocation = 0;
    d = lw_open(MEMPOOL_STAGE, SL_LW_FROM_FILESIZE, 0, 0, 0x800,
                g_arena + 0x3000);

    g_fake_frame = 104;
    e = lw_open(SL_LW_NO_BANK, SL_LW_FROM_CALLER, 0, 0, 0x400,
                g_arena + 0x4000);

    n = report();
    ck(n > 0, "the report produced output");
    ck(has("[load-window]"), "the section is present");

    ck(row_has(a, " FRESH "),    "seq 1 source FRESH");
    ck(row_has(b, " FRESH "),    "seq 2 source FRESH");
    ck(row_has(c, " CACHED "),   "seq 3 source CACHED - a reused size wins");
    ck(row_has(d, " FILESIZE "), "seq 4 source FILESIZE");
    ck(row_has(e, " CALLER "),   "seq 5 source CALLER");

    ck(row_has(a, " latch 0/0"), "seq 1 latch 0 at sizing and after the alloc");
    ck(row_has(b, " latch 1/1"), "seq 2 latch 1 at sizing");
    ck(row_has(c, " latch 1/1"), "seq 3 latch 1 at sizing");
    ck(row_has(d, " latch 0/0"), "seq 4 latch 0 at sizing");

    ck(row_has(a, " req 4 STAGE"), "seq 1 records the requested bank");
    ck(row_has(e, " req -"),       "seq 5 records that no bank was asked about");

    ck(row_has(a, " in 4 STAGE"),     "seq 1 destination bank is STAGE");
    ck(row_has(b, " in 6 PERMANENT"), "seq 2 destination bank is PERMANENT");
    ck(row_has(a, " FITS"),           "seq 1 window fits its bank extent");

    ck(row_has(a, " bytes 8192"), "seq 1 selected byte count");
    ck(row_has(a, " f100"),       "seq 1 frame");
    ck(row_has(e, " f104"),       "seq 5 frame");

    /* A window that runs past the end of the bank holding its destination -
     * the shape of a size taken from one bank and spent in another. */
    g_fake_frame = 105;
    f = lw_open(MEMPOOL_PERMANENT, SL_LW_FROM_BANK, 0, 0, 0x20000,
                g_arena + 0x38000);
    report();
    ck(row_has(f, " OVERRUNS-BANK"), "a window past the bank end is flagged");

    /* ---- 2. lifecycle -------------------------------------------------- */

    ck(row_has(f, " SETUP "), "a freshly opened load is SETUP");

    rz_outbuf = g_arena + 0x38000;
    rz_inbuf  = g_arena + 0x39000;
    sl_load_window_stream(0x900, g_arena + 0x39000);
    report();
    ck(row_has(f, " DECOMPRESSING "), "a started inflate is DECOMPRESSING");
    ck(row_has(f, " +2304"),          "the compressed byte count is recorded");
    ck(row_has(f, " out -"),          "an unfinished load has no produced size");
    {
        char want[80];
        sprintf(want, "load-window-current seq %u state DECOMPRESSING", f);
        ck(has(want), "the in-flight load is reported as the current one");
    }
    ck(has("IS the destination of seq"),
       "rz_outbuf is joined to the entry that owns it");

    sl_load_window_close(f, 0x4000);
    report();
    ck(row_has(f, " DONE "),     "a finished load is DONE");
    ck(row_has(f, " out 16384"), "the produced size is recorded");
    {
        /* seq 1..5 were opened and never closed, so the newest record is
         * finished while older ones are not: the current load must be the
         * newest UNFINISHED record, never the newest record. */
        char want[80];
        sprintf(want, "load-window-current seq %u state SETUP", e);
        ck(has(want), "the newest FINISHED record is not reported as current");
    }
    sl_load_window_close(a, 0x2000);
    sl_load_window_close(b, 0x3000);
    sl_load_window_close(c, 0x1234);
    sl_load_window_close(d, 0x800);
    sl_load_window_close(e, 0x400);
    report();
    ck(has("load-window-current NONE"),
       "with every record finished, no load is reported as current");
    ck(row_has(f, " DONE "), "a finished load stays labelled finished");

    /* A zero result is a failure, not a completion. It is both an inflate
     * error and the window too small to hold the compressed input at all. */
    g_fake_frame = 106;
    a = lw_open(MEMPOOL_STAGE, SL_LW_FROM_BANK, 0, 0, 0x100, g_arena + 0x5000);
    sl_load_window_close(a, 0);
    report();
    ck(row_has(a, " FAILED "), "a zero result is FAILED");

    /* An older load still open while a newer one has finished: the OPEN one is
     * current and the newest record is not. */
    g_fake_frame = 107;
    b = lw_open(MEMPOOL_STAGE, SL_LW_FROM_BANK, 0, 0, 0x200, g_arena + 0x6000);
    c = lw_open(MEMPOOL_STAGE, SL_LW_FROM_BANK, 0, 0, 0x300, g_arena + 0x7000);
    sl_load_window_close(c, 0x300);
    report();
    {
        char want[80];
        sprintf(want, "load-window-current seq %u state SETUP", b);
        ck(has(want), "the older OPEN load is current, not the newer finished one");
    }
    ck(row_has(c, " DONE "), "the newer finished load is still labelled DONE");
    sl_load_window_close(b, 0x200);

    /* ---- 3. the ring, and the dropped count ---------------------------- */

    report();
    check_ring_counts("the ring reports opened, retained and dropped exactly");
    ck(g_opened > (unsigned) SL_LW_RING, "the ring has wrapped by now");
    ck(!has_row(g_opened - (unsigned) SL_LW_RING),
       "the newest dropped record is absent");
    ck(has_row(g_opened - (unsigned) SL_LW_RING + 1u),
       "the oldest retained record is present");
    ck(has_row(g_opened), "the newest record is present");

    for (i = 0; i < 6; i++) {
        unsigned s = lw_open(MEMPOOL_STAGE, SL_LW_FROM_BANK, 0, 0, 0x1000,
                             g_arena + 0x1000);
        sl_load_window_close(s, 0x1000);
    }
    report();
    check_ring_counts("the dropped count keeps up with the ring");
    ck(!has_row(g_opened - (unsigned) SL_LW_RING),
       "a record pushed out of the ring is not printed");
    ck(has_row(g_opened - (unsigned) SL_LW_RING + 1u),
       "exactly the last SL_LW_RING records are printed");
    {
        int rows = 0;
        const char *p = g_rep;
        while ((p = strstr(p, "\nload-window         ")) != NULL) {
            rows++;
            p += 2;
        }
        ck(rows == SL_LW_RING, "the section prints SL_LW_RING rows and no more");
    }

    /* ---- 4. boundedness and the refusal -------------------------------- */

    /* Every field as wide as it gets: the ring full of open streams, the
     * largest byte counts, a printed requested bank and a maximal frame. */
    g_fake_frame = 0xFFFFFFFFu;
    for (i = 0; i < SL_LW_RING; i++) {
        (void) lw_open(MEMPOOL_PERMANENT, SL_LW_FROM_BANK, 0, 1, 0xFFFFFFFFu,
                       g_arena + 0x38000);
        sl_load_window_stream(0xFFFFFFFFu, g_arena + 0x39000);
    }
    n = report();
    printf("note  worst-case report size with the ring full: %d bytes"
           " (ceiling %d)\n", n, SL_MEMP_REPORT_WORST);
    ck(n > 0 && n < SL_MEMP_REPORT_WORST,
       "the full report stays inside SL_MEMP_REPORT_WORST");

    /* Never past the capacity given, and always terminated inside it. */
    {
        static char small[1024];
        int cap, bad = 0;
        for (cap = SL_MEMP_REPORT_MIN; cap <= 1024; cap += 101) {
            memset(small, 0x5A, sizeof small);
            n = sl_memp_state_report(small, cap);
            if (n < 0 || n > cap - 1) { bad = 1; break; }
            if (small[n] != '\0')     { bad = 1; break; }
            for (i = cap; i < (int) sizeof small; i++)
                if (small[i] != 0x5A) { bad = 1; break; }
            if (bad) break;
        }
        ck(!bad, "no write past any capacity from the minimum to 1024");
    }

    /* Below the minimum it writes nothing at all, rather than a truncated
     * section that would read like a complete one. */
    {
        static char tiny[SL_MEMP_REPORT_MIN];
        memset(tiny, 0x5A, sizeof tiny);
        n = sl_memp_state_report(tiny, SL_MEMP_REPORT_MIN - 1);
        ck(n == 0, "the report refuses below SL_MEMP_REPORT_MIN");
        for (i = 0; i < (int) sizeof tiny; i++)
            if (tiny[i] != 0x5A) break;
        ck(i == (int) sizeof tiny, "a refused report leaves the buffer alone");
        ck(sl_memp_state_report(NULL, 65536) == 0, "a NULL buffer is refused");
    }

    /* ---- 5. the latch accessor ----------------------------------------- */

    needmemallocation = 0;
    ck(sl_load_window_latch() == 0, "the latch accessor reads 0");
    needmemallocation = 1;
    ck(sl_load_window_latch() == 1, "the latch accessor reads 1");

    printf("\n%d checks, %d failures\n", g_checks, g_fail);
    return g_fail ? 1 : 0;
}
