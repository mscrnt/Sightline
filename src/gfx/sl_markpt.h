/**
 * sl_markpt.h - THE F8 MARK'S POINT-INSPECTION SIDECAR.
 *
 * WHAT IT ADDS, AND THE GAP IT CLOSES. The F8 mark records the centre pixel
 * and the draws whose projection meets a centre box (src/gfx/sl_gfx_dl.c,
 * sl_mark_render; docs/decisions/bug-mark.md). A mark of a Dam frame with a
 * large blue hole AT THE GATE therefore said `[rooms]` primary want=8 drew=8
 * and `[centre-pixel]` opaque wall, because the screen centre landed on
 * ordinary geometry: every recorded field was true and none of them described
 * the defect. An off-centre defect cannot be investigated from a centre-only
 * record at all, and the frame it happened on is gone.
 *
 * This sidecar makes ONE mark sufficient for ANY pixel, offline:
 *
 *   mark-NNN.bmp   the colour of the marked frame            (already shipped)
 *   mark-NNN.txt   the record, in stable sections            (already shipped)
 *   mark-NNN.pt    THIS: the full-frame window depth of the SAME frame, plus a
 *                  bounded catalog of every projected triangle the interpreter
 *                  emitted on it, plus the submission table
 *
 * The reader is tools/sightline/markpoint.py; it needs no running game and no
 * dependency outside the standard library.
 *
 * WHAT IT IS NOT. Not a frame capture, not a command serialisation, not a
 * rasteriser: the catalog holds the three projected window positions and the
 * three window depths of each triangle, which is enough for an exact
 * point-in-triangle test and an exact screen-space depth interpolation, and
 * nothing more. Fragment ownership, texture filtering, the combiner's output
 * colour and the blend arithmetic are NOT recorded and are not inferable from
 * what is. See WHAT IT CANNOT PROVE at the end of this header.
 *
 * IDLE COST. Zero bytes and zero work. Nothing here allocates, counts or
 * stores until sl_markpt_arm() is called, which happens on the one display
 * list a mark armed on. The per-triangle entry point is reached only from
 * inside the interpreter's existing `if (g_mark_on)` branch, so an unmarked
 * frame does not even test a second flag.
 *
 * ARMED-FRAME COST. One malloc of catalog_cap * 96 bytes (3.1 MB at the
 * shipped cap), one 96-byte store per emitted triangle, one 32-byte store per
 * display-list submission, one full-frame glReadPixels of GL_DEPTH_COMPONENT
 * (the backend's, after the walk and before the swap - a read, never a draw),
 * and one file write. All of it on the marked frame only, and freed when the
 * mark has been written.
 *
 * ---- FILE FORMAT, VERSION 1 ----------------------------------------------
 *
 * Little-endian throughout. Every scalar is 4 bytes: `unsigned`, `int` and
 * `float` are all 32-bit on both toolchains this builds with (mingw32 i686 and
 * mingw64 x86-64), which sl_markpt_format_selfcheck() asserts at run time
 * rather than trusting.
 *
 *   file    := "SLMARKPT" version(u32=1) reserved(u32=0) chunk+
 *   chunk   := tag(4 ASCII bytes) size(u32, payload bytes) payload(size bytes)
 *
 * Chunks are written in this order and a reader must tolerate unknown tags by
 * skipping them by size:
 *
 *   HEAD    the frame's identity, geometry, flags and counts (below)
 *   DPTH    the full-frame window depth, OMITTED when none was captured
 *   TRIS    the projected-triangle catalog
 *   SUBS    the display-list submission table
 *   ENDF    u32 bytes_before, u32 crc32 over bytes [0, bytes_before) - the
 *           reflected IEEE 802.3 CRC-32, which is what zlib.crc32 returns
 *
 * ENDF IS THE COMPLETENESS PROOF, and it is the whole reason a partial write
 * cannot be misread. A mark is written from inside a live session that may
 * fault, fill a disk or be killed; any of those truncates the file. A reader
 * that accepted a file without a matching ENDF would silently answer from a
 * depth plane that stops half way down the screen. bytes_before pins the
 * length and the CRC pins the content, so a truncated or corrupted sidecar is
 * REPORTED and no pixel question is answered from it.
 *
 * HEAD payload, version 1 (260 bytes, offsets in bytes from the payload start):
 *
 *     0  u32  head_version = 1    layout of THIS payload, independent of the
 *                                 file version so a field can be appended
 *     4  u32  mark_number         the NNN in mark-NNN.*
 *     8  u32  dl_frame            the interpreter's frame counter
 *    12  u32  pumped_frame        sl_frames_completed
 *    16  u32  vi_index            sl_record_index (the unit F9 marks)
 *    20  i32  win_w               THE WINDOW, and the only size a pixel
 *    24  i32  win_h               coordinate means anything against: the
 *                                 .bmp's size and the depth plane's size, from
 *                                 the one source both read (SDL_GetWindowSize).
 *                                 0 when no window backend established it.
 *    28  i32  game_fb_w           the interpreter's DECLARED framebuffer, which
 *    32  i32  game_fb_h           is the cartridge's own 320x240 and is NOT the
 *                                 window. Recorded because the two differ and
 *                                 a record that carried only one of them
 *                                 reported 320x240 beside a 960x720 depth
 *                                 plane - measured on the first live mark.
 *    36  i32  vp_x                the GAME viewport, GL window coordinates
 *    40  i32  vp_y                (bottom-left origin), which is the space the
 *    44  i32  vp_w                catalog's vertex positions are in
 *    48  i32  vp_h
 *    52  i32  depth_bits          GRANTED GL_DEPTH_BITS of the bound buffer
 *    56  i32  stencil_bits        GRANTED GL_STENCIL_BITS
 *    60  u32  flags               SL_MARKPT_F_* below
 *    64  u32  tris_emitted        every triangle the interpreter rasterised
 *    68  u32  tris_front          of those, with at least one vertex in front
 *    72  u32  tris_catalogued     records actually stored
 *    76  u32  tris_dropped        records not stored (cap, or no catalog)
 *    80  u32  subs_recorded
 *    84  u32  subs_lost           submissions past the interpreter's table
 *    88  u32  tris_unattributed   triangles with no recorded submission
 *    92  i32  catalog_cap
 *    96  i32  subs_cap
 *   100  i32  presentation        sl_presentation(), or -1 if unset
 *   104  i32  optimized_rendering sl_perf_opt(), or -1 if unset
 *   108  i32  aspect_id           sl_aspect_ratio(), or -1 if unset
 *   112  f32  aspect_value        sl_aspect_value(aspect_id), or 0
 *   116  f32  proj[16]            the projection the interpreter held, in the
 *                                 same order [renderer] prints it
 *   180  char presentation_name[24]   NUL-padded
 *   204  char aspect_name[24]         NUL-padded
 *   228  char writer[32]              "sl_markpt v1", NUL-padded
 *
 * DPTH payload: u32 w, u32 h, u32 fmt (1 = IEEE binary32), u32 reserved = 0,
 * then w*h float32 window-depth values in GL ROW ORDER - row 0 is the BOTTOM
 * row of the screen, which is also the .bmp's row order, so a BMP pixel and a
 * depth sample at the same index are the same pixel. 0 is the near plane and 1
 * the far plane under the default depth range.
 *
 * TRIS payload: u32 count, u32 rec_bytes (= 96, a reader MUST check it), then
 * count records of:
 *
 *     0  u32  tri          the interpreter's per-frame triangle number, the
 *                          same number [candidate-draws] prints as seq=
 *     4  u32  dl1          the depth-1 display-list operand - a room's identity
 *                          when the operand is one (see ROOM IDENTITY below)
 *     8  u32  dl1_off      byte offset of the triangle command within it
 *    12  u32  dlin         the innermost list
 *    16  u32  dlin_off     byte offset within the innermost list
 *    20  i32  sub_ord      ordinal of the innermost SUBS node, -1 if none
 *    24  i32  depth        nesting depth the triangle was emitted at
 *    28  u32  flags        SL_MARKPT_T_* below
 *    32  f32  sx[3]        window x of each vertex, GL pixels
 *    44  f32  sy[3]        window y of each vertex, GL pixels (bottom-left)
 *    56  f32  wz[3]        window depth of each vertex, 0.5*ndc_z + 0.5
 *    68  f32  eye[3]       eye-space distance of each vertex
 *    80  u32  cc0          colour-combiner words, as [candidate-draws] prints
 *    84  u32  cc1
 *    88  u32  geom         geometry mode in force
 *    92  u32  texgl        bound GL texture name, 0 when untextured
 *
 * A vertex with its SL_MARKPT_T_FRONT<i> bit clear is BEHIND THE EYE and its
 * sx/sy/wz are not positions - they are written as 0 and must not be read.
 * A triangle with fewer than three in front crossed the near plane; what the
 * rasteriser drew for it is a clipped shape this record does not hold, so it
 * is reported as a possible cover and never tested as an exact one.
 *
 * WHY SCREEN-SPACE DEPTH INTERPOLATION IS EXACT. Window depth is
 * 0.5*(z_clip/w_clip) + 0.5, and over a planar triangle z_clip/w_clip is an
 * affine function of window x and y. So barycentric interpolation of wz in
 * WINDOW space reproduces what the rasteriser interpolated, to float rounding
 * - which is why the catalog stores window positions and window depth and not
 * eye-space or clip-space values that would need the same division repeated.
 * This is NOT true of any other interpolated quantity: colour and texture
 * coordinates are perspective-corrected and are not recorded.
 *
 * SUBS payload: u32 count, u32 rec_bytes (= 32), then count records of:
 *
 *     0  i32  ord          execution order; 0 is the frame list
 *     4  i32  kind         0 frame list, 1 call (06 push), 2 branch (06 tail)
 *     8  u32  addr         the G_DL operand as written
 *    12  u32  off          byte offset of the 06 in its own list
 *    16  u32  tris         triangles emitted with this submission INNERMOST
 *    20  u32  centre       of those, ones meeting the mark's centre box
 *    24  i32  parent       enclosing node, -1 at the root or when unrecorded
 *    28  i32  wdepth       the interpreter's recursion level
 *
 * The call/branch distinction is the one in "Display Lists and Object
 * Generation/ucode05.txt" l.240-246 and l.437-440: xx00xxxx pushes and resumes
 * (a child), xx01xxxx replaces and does not resume (a sibling). The table is
 * the interpreter's own; this file only serialises it.
 *
 * ROOM IDENTITY IS A LOOKUP, NOT AN INFERENCE, and it is deliberately NOT done
 * here. bgRenderRoomPrimary branches to
 * OS_K0_TO_PHYSICAL(g_BgRoomInfo[room].ptr_expanded_mapping_info)
 * (src/game/bg.c:2947) and bgRenderRoomSecondary to the secondary pointer
 * (:3000), so a depth-1 operand IS a room's identity given that table - and
 * the table is already printed in the mark's own text, in the `room-table`
 * section. The reader resolves dl1 and a submission addr through THAT table,
 * which is the same lookup the live classifier performs. A list that is in no
 * room's row is reported as not room geometry, never guessed at.
 *
 * ---- WHAT IT CANNOT PROVE -------------------------------------------------
 *
 *   It cannot say which draw painted the final COLOUR. Depth identifies the
 *   nearest depth-writing cover; a later blended or depth-write-off draw can
 *   paint over it leaving the depth plane unchanged, and this record cannot
 *   order two such draws at a pixel beyond their submission order.
 *
 *   It cannot see a pixel written by anything that does not reach emit_tri.
 *   The 2D texture-rectangle and fill-rectangle passes, the clear, and the
 *   skydome's own path are not triangles in this catalog; a pixel owned by one
 *   of them reads as "no catalogued cover", which is a true statement about
 *   the catalog and not a claim that nothing drew.
 *
 *   It cannot prove a room was absent from the frame. Absence here is absence
 *   from a BOUNDED catalog and a BOUNDED submission table; both report their
 *   own truncation, and a truncated one is a floor.
 *
 *   It records no alpha test, no fog arithmetic and no stencil, so "discarded"
 *   is never asserted - only "covered, and did not own the depth plane".
 */
#ifndef SL_MARKPT_H
#define SL_MARKPT_H

#define SL_MARKPT_VERSION      1
#define SL_MARKPT_HEAD_VERSION 1
#define SL_MARKPT_HEAD_BYTES   260
#define SL_MARKPT_TRI_BYTES    96
#define SL_MARKPT_SUB_BYTES    32

/* The catalog cap. A Dam frame measures two to three thousand triangles and
 * the character-heavy levels more; 32768 is roughly a factor of ten over the
 * largest frame this renderer has been measured emitting, so truncation is an
 * exceptional outcome rather than the normal one - and it is still reported
 * when it happens, because a catalog that silently stops is a catalog that
 * answers "nothing covered this pixel" for the wrong reason. */
#define SL_MARKPT_TRIS_CAP     32768

/* HEAD flags. */
#define SL_MARKPT_F_DEPTH        0x0001u  /* a complete DPTH chunk is present */
#define SL_MARKPT_F_DEPTH_FAIL   0x0002u  /* a read-back was tried and failed */
#define SL_MARKPT_F_DEPTH_NONE   0x0004u  /* no backend offered one at all    */
#define SL_MARKPT_F_TRI_TRUNC    0x0008u  /* catalog hit its cap              */
#define SL_MARKPT_F_TRI_NOMEM    0x0010u  /* catalog could not be allocated   */
#define SL_MARKPT_F_SUB_TRUNC    0x0020u  /* submission table overflowed      */
#define SL_MARKPT_F_PROV_PARTIAL 0x0040u  /* triangles with no submission     */
#define SL_MARKPT_F_ENV          0x0080u  /* presentation/aspect/opt were set */
#define SL_MARKPT_F_NO_VIEWPORT  0x0100u  /* the game viewport was never seen */

/* TRIS record flags. */
#define SL_MARKPT_T_FRONT0       0x0001u
#define SL_MARKPT_T_FRONT1       0x0002u
#define SL_MARKPT_T_FRONT2       0x0004u
#define SL_MARKPT_T_ZTEST        0x0008u
#define SL_MARKPT_T_ZWRITE       0x0010u
#define SL_MARKPT_T_ZOFF         0x0020u
#define SL_MARKPT_T_BLEND        0x0040u
#define SL_MARKPT_T_TEXTURED     0x0080u
#define SL_MARKPT_T_CULL         0x0100u
#define SL_MARKPT_T_REDRAW       0x0200u
#define SL_MARKPT_T_CLIPEMIT     0x0400u  /* clip coordinates were supplied:
                                           * the near-crossing path drew it  */

/* One catalogued triangle, as the interpreter hands it over. The writer owns
 * the on-disk layout; this is the in-memory hand-off and the two are kept
 * separate so a format change cannot silently reinterpret a caller's struct. */
struct sl_markpt_tri {
    unsigned tri;
    unsigned dl1;
    unsigned dl1_off;
    unsigned dlin;
    unsigned dlin_off;
    int      sub_ord;
    int      depth;
    unsigned flags;
    float    sx[3];
    float    sy[3];
    float    wz[3];
    float    eye[3];
    unsigned cc0;
    unsigned cc1;
    unsigned geom;
    unsigned texgl;
};

struct sl_markpt_sub {
    int      ord;
    int      kind;
    unsigned addr;
    unsigned off;
    unsigned tris;
    unsigned centre;
    int      parent;
    int      wdepth;
};

/* Arm for one frame. Idempotent within a frame; clears every count. Returns 1
 * when the catalog was allocated and 0 when it was not - a 0 still arms, so
 * the counts and the submission table are still recorded and the sidecar says
 * SL_MARKPT_F_TRI_NOMEM rather than going missing. */
int  sl_markpt_arm(void);

/* Is a frame armed? Only the interpreter needs this, and only to decide
 * whether to build a hand-off struct at all. */
int  sl_markpt_armed(void);

/* One emitted triangle. `front` is how many of its three vertices are in front
 * of the eye; a 0 is counted and not stored, because a triangle wholly behind
 * the eye rasterises nothing. */
void sl_markpt_note_tri(const struct sl_markpt_tri *t, int front);

/* One display-list submission, and the one triangle count that closes the
 * frame's attribution identity. Called once per node when the mark is written,
 * not during the walk, so the walk is untouched. */
void sl_markpt_note_sub(const struct sl_markpt_sub *s);

/* The frame's identity and geometry. game_fb_w/h are the interpreter's DECLARED
 * framebuffer, not the window - the window comes from sl_markpt_set_depth,
 * which reads it from the same place the .bmp does. proj is 16 floats in the
 * order the [renderer] section prints. vp is the game viewport in GL window
 * coordinates; pass have_vp = 0 when the interpreter never saw one. */
void sl_markpt_set_frame(unsigned mark_number, unsigned dl_frame,
                         unsigned pumped_frame, unsigned vi_index,
                         int game_fb_w, int game_fb_h,
                         const int vp[4], int have_vp,
                         const float proj[16]);

/* Interpreter totals, for the honesty block. */
void sl_markpt_set_counts(unsigned tris_emitted, unsigned tris_unattributed,
                          unsigned subs_lost);

/* The full-frame window depth of the marked frame, in GL row order. Pass
 * px == NULL with ok == 0 to record that a read-back failed, and do not call
 * at all when no backend could offer one. The buffer is BORROWED: it must stay
 * valid until sl_markpt_write() returns.
 *
 * w and h ALSO establish the window size the whole record's pixel coordinates
 * are in, so they must come from the same source the .bmp's dimensions do.
 * That is what makes a .bmp pixel and a depth sample at the same index the
 * same pixel, and it is why the window size is not taken from the
 * interpreter's declared framebuffer - those are the game's 320x240. */
void sl_markpt_set_depth(const float *px, int w, int h,
                         int depth_bits, int stencil_bits, int ok);

/* The player-visible selections the mark is being taken under, so a report
 * never has to be read next to a guess about which build state produced it. */
void sl_markpt_set_env(int presentation, const char *presentation_name,
                       int optimized_rendering,
                       int aspect_id, const char *aspect_name,
                       float aspect_value);

/* Write the sidecar. Returns 1 on a complete file (ENDF written and the stream
 * flushed without error), 0 otherwise - and on a 0 the partial file is removed
 * so no reader is offered one, which the caller reports. */
int  sl_markpt_write(const char *path);

/* Release the catalog and forget the borrowed depth pointer. */
void sl_markpt_release(void);

/* A one-line summary for the mark's own text, so the .txt names its sidecar
 * and its coverage. Returns the number of bytes written. */
int  sl_markpt_report(char *out, int n, const char *path, int written);

/* 1 when this build's `unsigned`, `int` and `float` are each 4 bytes and the
 * three on-disk record sizes match the constants above. Checked by the writer
 * before it opens the file: a build where it fails must not produce a sidecar
 * a reader would misparse. */
int  sl_markpt_format_selfcheck(void);

#endif /* SL_MARKPT_H */
