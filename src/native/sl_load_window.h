/**
 * The window a file load or a decompression was actually given. Native only.
 *
 * WHY A SEPARATE RECORD. [rzip] can say that an inflate's output has passed
 * its own still-unread compressed input - an undersized destination - but it
 * cannot say WHICH of four sizing paths chose that destination's length, and
 * the four are told apart only by facts that exist for the duration of one
 * load and are then overwritten:
 *
 *   FRESH    the bank's remaining space, measured once for this file in this
 *            stage (ob.c:261 `mempGetBankSizeLeft(bank)`). While
 *            `needmemallocation` is set that call answers about
 *            MEMPOOL_PERMANENT for EVERY bank asked about (memp.c:267-269),
 *            so the number can describe a bank nobody asked for.
 *   CACHED   the size kept in resource_lookup_data_array from an earlier load
 *            of the same file, reused because it was nonzero (ob.c:259) and
 *            cleared only by obBlankResourcesLoadedInBank(MEMPOOL_STAGE)
 *            (ob.c:447-449).
 *   FILESIZE the file's own rom_size or pc_size (ob.c:298-306).
 *   CALLER   a window the caller passed in, with its own destination
 *            (fileIndexLoadToAddr, and bg.c's three room loads).
 *
 * Without the source recorded, an OUT-PASSED-UNREAD verdict is consistent
 * with all four, so it attributes nothing.
 *
 * WHAT IS RECORDED, AND WHAT IS NOT. Requested bank, size source, selected
 * byte count, destination address with its containing bank and that bank's
 * extent, the overflow latch before the sizing decision and after the
 * allocation, a load sequence number, a lifecycle state and the frame. No
 * file name, no resource identifier, no file index, no buffer contents: the
 * files are ROM-derived and nothing derived from their contents leaves the
 * process through this record.
 *
 * COST AND SAFETY. Plain stores into one static ring of eight entries, from
 * values the surrounding code has already computed. No allocation, no
 * locking, no call that changes allocator or decompressor state. The reader
 * (sl_memp_state_report) only loads from statics, so it is usable from the
 * hang banner and the crash handler with the main thread stopped.
 */
#ifndef SL_LOAD_WINDOW_H
#define SL_LOAD_WINDOW_H

#ifndef __sgi

/* Where the selected byte count came from. CACHED is NOT passed in: the
 * recorder derives it from `prior`, so the classification is one decision in
 * one place that an offline check can drive, rather than a predicate repeated
 * at every call site. */
#define SL_LW_FROM_BANK     0   /* mempGetBankSizeLeft(bank)   (ob.c:261)   */
#define SL_LW_FROM_FILESIZE 1   /* rom_size or pc_size    (ob.c:298-306)    */
#define SL_LW_FROM_CALLER   2   /* a window handed in by the caller         */

#define SL_LW_NO_BANK       (-1) /* no bank was asked about                 */

/* How many load setups are retained. Level setup runs far more loads than
 * this, so the ring is what keeps a report from presenting a finished load as
 * the one in flight; loads beyond it are counted, not kept, and the number
 * dropped is printed exactly. Eight keeps the printed section inside
 * SL_MEMP_REPORT_WORST below. */
#define SL_LW_RING          8

/* Open a record for the load that is about to run and return its sequence
 * number, which is never 0. `prior` is the per-file cached size as it stood
 * BEFORE the sizing decision (nonzero => the size was reused, i.e. CACHED);
 * `latch_at_size` is needmemallocation as it stood before that decision, which
 * is the value that governed it - the allocation that follows can set the latch
 * itself, and that is recorded separately. */
unsigned sl_load_window_open(int reqbank, int sizefrom, int prior,
                             int latch_at_size, unsigned bytes,
                             const void *dest);

/* The open record's decompression is starting, from `srcbytes` compressed
 * bytes at `src`. Moves the record SETUP -> DECOMPRESSING, so a report taken
 * while the inflate spins shows the load that is in flight. */
void sl_load_window_stream(unsigned srcbytes, const void *src);

/* The load finished: `produced` > 0 -> DONE, otherwise FAILED. After this the
 * record is never reported as the current load. */
void sl_load_window_close(unsigned seq, int produced);

/* needmemallocation, read without including memp.h at the call site. */
int sl_load_window_latch(void);

/* The capacity contract of the reader in src/native/sl_crash_memp.c, which
 * prints [memp], [rzip] and [load-window] into the caller's buffer. Every line
 * goes through a bounded append, so the output never exceeds the capacity
 * passed. Below SL_MEMP_REPORT_MIN the reader writes NOTHING, rather than a
 * truncated section that would read like a complete one. SL_MEMP_REPORT_WORST
 * is the measured ceiling with the load ring full on a 64-bit image, asserted
 * by tools/native/test_sl_load_window.c; the callers in src/platform/sl_main.c
 * pass at least that much. */
#define SL_MEMP_REPORT_MIN   512
#define SL_MEMP_REPORT_WORST 8192

#endif /* !__sgi */

#endif /* SL_LOAD_WINDOW_H */
