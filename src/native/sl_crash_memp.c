/**
 * The crash report's and bug mark's [memp] and [rzip] sections, native side.
 *
 * WHAT THIS IS FOR. A long-session fault on 2026-11-30 was recorded as a
 * "pool exhaustion" hang because the hang banner names memp's `while (1);`
 * loops. The pc in that report (0x14014bfe2 in the shipped preview image)
 * disassembles to `jmp .` inside zlib_inflate_codes, at the guard that spins
 * when the inflate OUTPUT pointer has passed the still-unread COMPRESSED
 * input and is within WSIZE of it (src/game/zlib.c:333, :388, :409, :474).
 * That is an undersized decompression destination, not an exhausted bank -
 * two different faults with one banner, and nothing in the report told them
 * apart. Re-deciding that cost a disassembly pass over a stripped image.
 *
 * Neither did the report say which of four things sized that destination:
 *
 *   - FRESH: the bank's remaining space, taken once per stage per file
 *     (ob.c:261 `info->poolRemaining = mempGetBankSizeLeft(bank)`);
 *   - CACHED: the per-file size from the previous load of the same file, kept
 *     in resource_lookup_data_array and cleared only by
 *     obBlankResourcesLoadedInBank(MEMPOOL_STAGE) (ob.c:447-449);
 *   - FILESIZE: the file's own rom_size or pc_size (ob.c:298-306);
 *   - CALLER: a window the caller passed in, as for room vertex data
 *     (bg.c:bgLoadRoomVtxData) and every fileIndexLoadToAddr load.
 *
 * Those four are distinguishable only while a load is being set up, so they
 * are captured there and read back here as [load-window].
 *
 * And `mempGetBankSizeLeft` does not always answer about the bank it was
 * asked about: while `needmemallocation` is set it answers about
 * MEMPOOL_PERMANENT for EVERY bank (memp.c:267-268). That flag is set the
 * first time a bank cannot satisfy a request and the permanent bank can
 * (memp.c:183) and is never cleared again - a tree-wide search for
 * `needmemallocation` finds assignments only at memp.c:21 (the initialiser)
 * and memp.c:183. So one earlier overflow anywhere in a session changes how
 * every later load to every later bank is sized, which is the shape a
 * history-dependent fault has.
 *
 * WHAT IT RECORDS. [memp] is the flag, every bank's extent and fill, and the
 * two model pools' extents with which bank holds them. [rzip] is the in-flight
 * decompression's four globals with the output-to-unread-input gap the zlib
 * guard tests; that distinguishes an exhausted bank from a destination that was
 * too small, and nothing more. [load-window] is the last eight load setups,
 * each with its requested bank, the source of its byte count, that byte count,
 * its destination with the destination's bank and extent, the overflow latch as
 * it stood when the size was chosen and again after the allocation, a sequence
 * number, a lifecycle state and the frame. Attribution needs all three: which
 * sizing path produced an undersized destination is a [load-window] fact about
 * the entry that owns the live stream, not an [rzip] fact.
 *
 * WHAT IT DOES NOT RECORD. No file names, no resource identifiers, no file
 * index numbers, no buffer contents: addresses, byte counts and flags. Text and
 * asset bytes are ROM-derived and never leave the process through this section.
 *
 * COST: nothing in play. It reads globals that are already in the image,
 * dereferences none of them, allocates nothing, writes only into the caller's
 * buffer and is bounded by that buffer's capacity.
 */
#ifndef __sgi

#include <ultra64.h>
#include <memp.h>
#include "objecthandler.h"
#include "model.h"
#include "sl_load_window.h"

extern int snprintf(char *, unsigned int, const char *, ...);

extern MemoryPool g_mempPools[MEMPOOL_COUNT];
extern s32 needmemallocation;

/* src/game/zlib.c - the live inflate stream. Values only; never followed. */
extern u8 *rz_inbuf;
extern u8 *rz_outbuf;
extern u32 rz_inptr;
extern u32 rz_wp;

extern void *sl_native_heap(u32 *size);

/* src/platform/sl_ultra_shim.c - the pump's frame counter, handed over through
 * a function because an `extern unsigned sl_frame` binds to an unrelated
 * function symbol of the same name. Read only when a load OPENS, never from a
 * handler: the report prints the stored value. */
extern unsigned sl_frames_completed(void);

#define SL_MEMP_WSIZE 0x8000u   /* zlib.c WSIZE - the guard's window */

/* The capacity contract, SL_MEMP_REPORT_MIN and SL_MEMP_REPORT_WORST, is
 * stated in sl_load_window.h so the offline check and the callers read one
 * copy of it. */

static const char *const g_memp_names[MEMPOOL_COUNT] = {
    "TOTAL", "MF", "2", "ML", "STAGE", "ME", "PERMANENT"
};

/* Which bank's extent contains `a`, or -1. TOTAL spans the others, so it is
 * reported only when no narrower bank claims the address. */
static int bank_of(uintptr_t a)
{
    int i;
    if (a == 0) return -1;
    for (i = MEMPOOL_COUNT - 1; i >= MEMPOOL_MF; i--) {
        uintptr_t s = (uintptr_t) g_mempPools[i].start;
        uintptr_t e = (uintptr_t) g_mempPools[i].end;
        if (s != e && a >= s && a < e) return i;
    }
    if (a >= (uintptr_t) g_mempPools[MEMPOOL_TOTAL].start
        && a < (uintptr_t) g_mempPools[MEMPOOL_TOTAL].end)
        return MEMPOOL_TOTAL;
    return -1;
}

static const char *bank_name(int i)
{
    return (i >= 0 && i < MEMPOOL_COUNT) ? g_memp_names[i] : "-";
}

/* ---------------------------------------------------------------------- */
/* [load-window] - the last SL_LW_RING load setups. The ring size and the */
/* capacity contract live in sl_load_window.h, which the call sites and    */
/* the offline check read, so there is one copy of each.                   */
/* ---------------------------------------------------------------------- */

#define SL_LW_UNUSED        0
#define SL_LW_SETUP         1
#define SL_LW_DECOMPRESSING 2
#define SL_LW_DONE          3
#define SL_LW_FAILED        4

struct sl_lw_entry {
    u32       seq;        /* 0 = slot never written                        */
    u32       frame;      /* sl_frames_completed() when the load opened    */
    s32       state;      /* SL_LW_*                                       */
    s32       sizefrom;   /* SL_LW_FROM_*                                  */
    s32       cached;     /* 1 = the byte count was reused, not computed   */
    s32       reqbank;    /* bank asked about, or SL_LW_NO_BANK            */
    s32       latchsize;  /* needmemallocation before the sizing decision  */
    s32       latchopen;  /* needmemallocation after the allocation        */
    u32       bytes;      /* the selected window byte count                */
    uintptr_t dest;       /* the destination the load was given            */
    s32       destbank;   /* the bank whose extent contains dest, or -1    */
    uintptr_t destlo;     /* that bank's extent, as it stood at open       */
    uintptr_t desthi;
    u32       srcbytes;   /* compressed input length; 0 = no stream yet    */
    uintptr_t src;        /* where the compressed input was placed         */
    s32       produced;   /* what the load reported; -1 while unfinished   */
};

static struct sl_lw_entry g_sl_lw[SL_LW_RING];
static u32 g_sl_lw_opened;    /* loads opened, ever                        */
static u32 g_sl_lw_pending;   /* the seq a stream mark belongs to; 0 = none */

/* The slot a sequence number would live in, or NULL once it has been
 * overwritten. Pure loads; safe from a handler. */
static struct sl_lw_entry *lw_find(unsigned seq)
{
    struct sl_lw_entry *e;
    if (seq == 0) return NULL;
    e = &g_sl_lw[(seq - 1u) % SL_LW_RING];
    return (e->seq == (u32) seq) ? e : NULL;
}

int sl_load_window_latch(void)
{
    return (int) needmemallocation;
}

unsigned sl_load_window_open(int reqbank, int sizefrom, int prior,
                             int latch_at_size, unsigned bytes,
                             const void *dest)
{
    struct sl_lw_entry *e;
    uintptr_t a = (uintptr_t) dest;
    int b;

    g_sl_lw_opened++;
    e = &g_sl_lw[(g_sl_lw_opened - 1u) % SL_LW_RING];

    e->seq       = g_sl_lw_opened;
    e->frame     = sl_frames_completed();
    e->state     = SL_LW_SETUP;
    e->sizefrom  = sizefrom;
    e->cached    = (prior != 0);
    e->reqbank   = reqbank;
    e->latchsize = latch_at_size;
    e->latchopen = (int) needmemallocation;
    e->bytes     = bytes;
    e->dest      = a;

    b = bank_of(a);
    e->destbank  = b;
    e->destlo    = (b >= 0) ? (uintptr_t) g_mempPools[b].start : 0;
    e->desthi    = (b >= 0) ? (uintptr_t) g_mempPools[b].end   : 0;

    e->srcbytes  = 0;
    e->src       = 0;
    e->produced  = -1;

    g_sl_lw_pending = g_sl_lw_opened;
    return g_sl_lw_opened;
}

void sl_load_window_stream(unsigned srcbytes, const void *src)
{
    struct sl_lw_entry *e = lw_find(g_sl_lw_pending);
    if (e == NULL) return;
    e->srcbytes = srcbytes;
    e->src      = (uintptr_t) src;
    e->state    = SL_LW_DECOMPRESSING;
}

void sl_load_window_close(unsigned seq, int produced)
{
    struct sl_lw_entry *e = lw_find(seq);
    if (g_sl_lw_pending == (u32) seq) g_sl_lw_pending = 0;
    if (e == NULL) return;
    e->produced = produced;
    e->state    = (produced > 0) ? SL_LW_DONE : SL_LW_FAILED;
}

static const char *lw_state_name(int s)
{
    switch (s) {
    case SL_LW_SETUP:         return "SETUP";
    case SL_LW_DECOMPRESSING: return "DECOMPRESSING";
    case SL_LW_DONE:          return "DONE";
    case SL_LW_FAILED:        return "FAILED";
    default:                  return "UNUSED";
    }
}

/* CACHED wins over the nominal source: a reused byte count was not computed
 * from anything this load did, whichever site reused it. */
static const char *lw_source_name(const struct sl_lw_entry *e)
{
    if (e->sizefrom == SL_LW_FROM_CALLER)   return "CALLER";
    if (e->cached)                          return "CACHED";
    if (e->sizefrom == SL_LW_FROM_FILESIZE) return "FILESIZE";
    if (e->sizefrom == SL_LW_FROM_BANK)     return "FRESH";
    return "?";
}

/* Whether [dest, dest+bytes) lies inside the extent recorded for the bank that
 * contained dest. OVERRUNS-BANK is the shape of a window sized from one bank
 * and allocated in another. */
static const char *lw_fit(const struct sl_lw_entry *e)
{
    if (e->destbank < 0)                     return "OUTSIDE-EVERY-BANK";
    if (e->dest < e->destlo)                 return "BELOW-BANK";
    if (e->dest + e->bytes > e->desthi)      return "OVERRUNS-BANK";
    return "FITS";
}

/* A record is CURRENT only while it is unfinished. Highest sequence wins, so a
 * nested setup is reported rather than its caller. */
static const struct sl_lw_entry *lw_current(void)
{
    const struct sl_lw_entry *best = NULL;
    int i;
    for (i = 0; i < SL_LW_RING; i++) {
        const struct sl_lw_entry *e = &g_sl_lw[i];
        if (e->seq == 0) continue;
        if (e->state != SL_LW_SETUP && e->state != SL_LW_DECOMPRESSING) continue;
        if (best == NULL || e->seq > best->seq) best = e;
    }
    return best;
}

/* The ring in sequence order, oldest retained first. */
static const struct sl_lw_entry *lw_at(u32 seq)
{
    const struct sl_lw_entry *e = &g_sl_lw[(seq - 1u) % SL_LW_RING];
    return (e->seq == seq) ? e : NULL;
}

s32 sl_memp_state_report(char *out, s32 capacity)
{
    s32 at = 0;
    int i, k;
    u32 heapsize = 0;
    void *heap;

    if (out == NULL || capacity < SL_MEMP_REPORT_MIN) return 0;
    out[0] = '\0';
    heap = sl_native_heap(&heapsize);

#define MPCAT(...)  do {                                                      \
        int k_;                                                               \
        if (at >= capacity - 1) break;                                        \
        k_ = snprintf(out + at, (unsigned int) (capacity - at), __VA_ARGS__);  \
        if (k_ > 0) at += k_;                                                  \
        if (at > capacity - 1) at = capacity - 1;                              \
    } while (0)

    MPCAT("\n[memp]\n"
          "memp-heap           %p + %lu bytes\n"
          "memp-overflow-latch %d   (needmemallocation. Set once, at memp.c:183,\n"
          "                          when a bank could not satisfy a request and\n"
          "                          MEMPOOL_PERMANENT could; never cleared. While\n"
          "                          it is 1, mempGetBankSizeLeft answers about\n"
          "                          PERMANENT for every bank asked about\n"
          "                          (memp.c:267), so a load-scratch size taken\n"
          "                          from it at ob.c:261 describes the wrong bank.)\n",
          heap, (unsigned long) heapsize, (int) needmemallocation);

    MPCAT("memp-bank           n name       start            pos"
          "              end              used       left\n");
    for (i = MEMPOOL_TOTAL; i < MEMPOOL_COUNT; i++) {
        uintptr_t s = (uintptr_t) g_mempPools[i].start;
        uintptr_t p = (uintptr_t) g_mempPools[i].pos;
        uintptr_t e = (uintptr_t) g_mempPools[i].end;
        MPCAT("memp-bank           %d %-9s %p %p %p", i, bank_name(i),
              (void *) s, (void *) p, (void *) e);
        if (p == 0)
            MPCAT(" pos unset\n");   /* TOTAL is only ever an extent */
        else if (p >= s && e >= p)
            MPCAT(" %-10lu %lu\n", (unsigned long) (p - s), (unsigned long) (e - p));
        else
            MPCAT(" POS OUTSIDE [start,end)\n");
    }
    for (i = MEMPOOL_TOTAL; i < MEMPOOL_COUNT; i++)
        if (g_mempPools[i].prevpos != NULL)
            MPCAT("memp-prevpos        %d %-9s %p   (the allocation"
                  " mempAddEntryOfSizeToBank may still resize)\n",
                  i, bank_name(i), (void *) g_mempPools[i].prevpos);

    /* The allocation-owner tags. Both model pools come out of one
     * mempAllocBytesInBank at stage setup (initunk_005520.c:38, :82), so
     * their extents say whether an address that holds foreign bytes is inside
     * a live model pool or in the bank space either side of it. */
    k = bank_of((uintptr_t) g_ModelSlots);
    MPCAT("memp-owner          g_ModelSlots     base %p count %d stride 0x%lx"
          " bytes %lu bank %d %s\n",
          (void *) g_ModelSlots, (int) g_MaxModelSlots,
          (unsigned long) sizeof(struct ModelSlot),
          (unsigned long) ((unsigned long) g_MaxModelSlots * sizeof(struct ModelSlot)),
          k, bank_name(k));
    k = bank_of((uintptr_t) g_AnimModelSlots);
    MPCAT("memp-owner          g_AnimModelSlots base %p count %d stride 0x%lx"
          " bytes %lu bank %d %s\n",
          (void *) g_AnimModelSlots, (int) g_MaxAnimModelSlots,
          (unsigned long) sizeof(struct AnimModelSlot),
          (unsigned long) ((unsigned long) g_MaxAnimModelSlots * sizeof(struct AnimModelSlot)),
          k, bank_name(k));

    /* The in-flight decompression. decompressdata (decompress.c:32) sets all
     * four and clears nothing afterwards, so after a fault these describe the
     * last stream started, which for a hang inside zlib_inflate_codes is the
     * stream that hung. load_resource (ob.c:59) places the compressed input
     * INSIDE the destination window, at its end, so for that caller
     * rzip-inbuf and rzip-outbuf name one allocation and its length is
     * (unread - outbuf) + what is left to read. */
    {
        uintptr_t ob = (uintptr_t) rz_outbuf, ib = (uintptr_t) rz_inbuf;
        uintptr_t head = ob + rz_wp, unread = ib + rz_inptr;
        int kb = bank_of(ob), ki = bank_of(ib);
        MPCAT("\n[rzip]\n"
              "rzip-outbuf         %p bank %d %s\n"
              "rzip-inbuf          %p bank %d %s\n"
              "rzip-wp             %lu   (bytes written; rz_wp)\n"
              "rzip-inptr          %lu   (bytes consumed; rz_inptr)\n",
              (void *) ob, kb, bank_name(kb),
              (void *) ib, ki, bank_name(ki),
              (unsigned long) rz_wp, (unsigned long) rz_inptr);
        if (ob == 0 || ib == 0) {
            MPCAT("rzip-verdict        IDLE - no stream has been started\n");
        } else {
            MPCAT("rzip-out-head       %p   (rz_outbuf + rz_wp)\n"
                  "rzip-unread         %p   (rz_inbuf + rz_inptr)\n",
                  (void *) head, (void *) unread);
            if (head >= unread) {
                MPCAT("rzip-gap            %lu   (out-head - unread)\n",
                      (unsigned long) (head - unread));
                MPCAT("rzip-verdict        %s\n"
                      "                    The output has passed the unread input%s.\n"
                      "                    zlib.c:333/:388/:409/:474 spin while that\n"
                      "                    gap is below WSIZE (0x%x), so a hang pc\n"
                      "                    inside zlib_inflate_codes together with\n"
                      "                    this verdict is an UNDERSIZED DESTINATION,\n"
                      "                    not an exhausted bank.\n",
                      (head - unread) < SL_MEMP_WSIZE ? "OUT-PASSED-UNREAD"
                                                      : "OUT-AHEAD-BEYOND-WSIZE",
                      (head - unread) < SL_MEMP_WSIZE ? " and is inside the guard window"
                                                      : "",
                      (unsigned) SL_MEMP_WSIZE);
            } else {
                MPCAT("rzip-slack          %lu   (unread - out-head)\n"
                      "rzip-verdict        CLEAR - the output is still behind the\n"
                      "                    unread input\n",
                      (unsigned long) (unread - head));
            }
        }
        MPCAT("rzip-attrib         WHICH sizing path chose this destination is not\n"
              "                    a fact of this section. Read it off the\n"
              "                    [load-window] entry that owns this stream.\n");
    }

    /* [load-window] - the load setups behind the stream above. Plain loads from
     * one static ring; nothing here is followed, called or locked, so it reads
     * the same from the hang banner as from the crash handler. */
    {
        const struct sl_lw_entry *cur = lw_current();
        u32 first, s;
        uintptr_t ob = (uintptr_t) rz_outbuf;

        MPCAT("\n[load-window]\n"
              "load-window-ring    slots %d  opened %lu  retained %lu  dropped %lu\n",
              SL_LW_RING, (unsigned long) g_sl_lw_opened,
              (unsigned long) (g_sl_lw_opened < (u32) SL_LW_RING
                               ? g_sl_lw_opened : (u32) SL_LW_RING),
              (unsigned long) (g_sl_lw_opened > (u32) SL_LW_RING
                               ? g_sl_lw_opened - (u32) SL_LW_RING : 0u));

        if (cur != NULL)
            MPCAT("load-window-current seq %lu state %s frame %lu\n",
                  (unsigned long) cur->seq, lw_state_name(cur->state),
                  (unsigned long) cur->frame);
        else
            MPCAT("load-window-current NONE - every recorded load has finished. A\n"
                  "                    finished load is never reported as current.\n");

        if (g_sl_lw_opened == 0) {
            MPCAT("load-window         (no load has been recorded)\n");
        } else {
            MPCAT("load-window-cols    seq state frame source req <bank> bytes <n>"
                  " dest <addr> in <bank> <extent> <fit>\n"
                  "                    latch <at-size>/<after-alloc> src <addr>"
                  " +<compressed bytes> out <produced>\n");
            first = (g_sl_lw_opened > (u32) SL_LW_RING)
                    ? g_sl_lw_opened - (u32) SL_LW_RING + 1u : 1u;
            for (s = first; s <= g_sl_lw_opened; s++) {
                const struct sl_lw_entry *e = lw_at(s);
                if (e == NULL) continue;
                MPCAT("load-window         %lu %-13s f%-6lu %-8s",
                      (unsigned long) e->seq, lw_state_name(e->state),
                      (unsigned long) e->frame, lw_source_name(e));
                if (e->reqbank >= 0)
                    MPCAT(" req %d %-9s", e->reqbank, bank_name(e->reqbank));
                else
                    MPCAT(" req %-11s", "-");
                MPCAT(" bytes %-8lu dest %p in %d %-9s [%p,%p) %s",
                      (unsigned long) e->bytes, (void *) e->dest,
                      e->destbank, bank_name(e->destbank),
                      (void *) e->destlo, (void *) e->desthi, lw_fit(e));
                MPCAT(" latch %d/%d", e->latchsize, e->latchopen);
                if (e->srcbytes != 0)
                    MPCAT(" src %p +%lu", (void *) e->src,
                          (unsigned long) e->srcbytes);
                else
                    MPCAT(" src -");
                if (e->produced >= 0)
                    MPCAT(" out %ld\n", (long) e->produced);
                else
                    MPCAT(" out -\n");
            }
        }

        /* THE JOIN. An entry owns the live inflate only if its destination is
         * the stream's output base. Without this, a stream started somewhere
         * this section does not instrument would be read against whatever load
         * happened to be recorded last. */
        if (ob == 0) {
            MPCAT("load-window-stream  IDLE - no inflate has been started\n");
        } else if (cur != NULL && cur->dest == ob && cur->srcbytes != 0) {
            MPCAT("load-window-stream  rz_outbuf %p IS the destination of seq %lu,\n"
                  "                    so that entry owns the live stream\n",
                  (void *) ob, (unsigned long) cur->seq);
        } else {
            const struct sl_lw_entry *o = NULL;
            int i;
            for (i = 0; i < SL_LW_RING; i++)
                if (g_sl_lw[i].seq != 0 && g_sl_lw[i].dest == ob
                    && (o == NULL || g_sl_lw[i].seq > o->seq))
                    o = &g_sl_lw[i];
            if (o != NULL)
                MPCAT("load-window-stream  rz_outbuf %p matches seq %lu (state %s),\n"
                      "                    not the current entry. Read the stream\n"
                      "                    against seq %lu.\n",
                      (void *) ob, (unsigned long) o->seq,
                      lw_state_name(o->state), (unsigned long) o->seq);
            else
                MPCAT("load-window-stream  rz_outbuf %p matches NO retained entry.\n"
                      "                    The inflate was started somewhere this\n"
                      "                    section does not instrument (image.c:236,\n"
                      "                    music.c:1066/:1275/:1484) or its entry has\n"
                      "                    been dropped from the ring. Attribute\n"
                      "                    nothing to a sizing path in that case.\n",
                      (void *) ob);
        }

        MPCAT("load-window-read    An undersized destination is attributable to the\n"
              "                    overflow latch ONLY when the entry that owns the\n"
              "                    stream reads source FRESH, latch at-size 1 and a\n"
              "                    requested bank other than %d PERMANENT: then\n"
              "                    mempGetBankSizeLeft measured PERMANENT and not\n"
              "                    the bank asked for (memp.c:267-269), and the\n"
              "                    window describes the wrong bank. source CACHED\n"
              "                    attributes it instead to the per-file size kept\n"
              "                    from an earlier load (ob.c:259); FILESIZE to the\n"
              "                    file's own size (ob.c:298-306); CALLER to the\n"
              "                    window the caller passed. latch at-size 0 with\n"
              "                    after-alloc 1 means THIS load set the latch, so\n"
              "                    its own size was taken before the change and the\n"
              "                    next load is the first that can be mis-sized.\n",
              (int) MEMPOOL_PERMANENT);
    }

#undef MPCAT
    return at;
}

#endif /* __sgi */
