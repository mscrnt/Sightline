/* sl_markpt.c - the F8 mark's point-inspection sidecar writer.
 *
 * The format, its version, its bounds and what it can and cannot prove are
 * specified in sl_markpt.h. This file is the serialiser and nothing else: no
 * GL, no SDL, no game header, no environment switch. That is deliberate and
 * load-bearing in two directions.
 *
 *   It makes the writer TESTABLE WITHOUT A GAME. tools/windows/test-markpt.c
 *   links this file, drives the same API the interpreter drives, and produces
 *   fixtures in the production format - so the offline reader is never tested
 *   against a second, hand-written encoder that could agree with it while both
 *   disagree with the shipped one. A fixture written by a mock encoder proves
 *   the mock and the reader agree.
 *
 *   It keeps the IDLE PATH free. Every counter and the catalog itself are
 *   untouched and unallocated until sl_markpt_arm(), which the interpreter
 *   calls on the one display list a mark armed on.
 *
 * BYTE ORDER. Written little-endian field by field through put_u32 rather than
 * by writing structs, so the file does not depend on this compiler's padding
 * or on the host's order. The two shipped toolchains are both little-endian
 * x86, so the explicit assembly costs a shift per field and buys a format that
 * a big-endian reader could still parse. Record sizes are written INTO the
 * file and checked by the reader, which is what makes a layout change a
 * detected mismatch instead of a silent reinterpretation.
 */
#include "sl_markpt.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* ---- the armed-frame state ---------------------------------------------- */

static int      s_armed;
static struct sl_markpt_tri *s_tri;      /* catalog, malloc'd on arm         */
static int      s_tri_cap;
static int      s_tri_n;
static unsigned s_tri_dropped;
static unsigned s_tris_front;

static struct sl_markpt_sub s_sub[1024];
static int      s_sub_n;

static unsigned s_mark_number, s_dl_frame, s_pumped, s_vi;
static int      s_win_w, s_win_h;        /* the .bmp and the depth plane      */
static int      s_fb_w, s_fb_h;          /* the game's DECLARED framebuffer   */
static int      s_vp[4];
static int      s_have_vp;
static float    s_proj[16];
static unsigned s_tris_emitted, s_tris_unattr, s_subs_lost;

static const float *s_depth;             /* BORROWED; see sl_markpt_set_depth */
static int      s_depth_w, s_depth_h;
static int      s_depth_bits, s_stencil_bits;
static int      s_depth_state;           /* 0 none, 1 ok, 2 tried and failed  */

static int      s_pres = -1, s_opt = -1, s_aspect = -1;
static float    s_aspect_value;
static char     s_pres_name[24];
static char     s_aspect_name[24];
static int      s_env;

/* ---- little-endian primitives, and the running hash --------------------- */

/* CRC-32, the reflected IEEE 802.3 polynomial, computed in one pass over the
 * bytes as they are written - the sidecar is several megabytes of depth plane
 * and a second pass over it to checksum would double the armed frame's file
 * I/O. It detects truncation and corruption, which is the whole job here; it
 * is not a signature and nothing about this file is adversarial.
 *
 * WHY THIS ALGORITHM AND NOT A SHORTER ONE. The reader is Python, and the only
 * fast checksum a standard-library Python has over several megabytes is
 * zlib.crc32 - which is exactly this polynomial, initial value and final
 * inversion. A hand-rolled hash would have cost the reader a per-byte
 * interpreted loop over 8 MB on every inspection. The table is built once, on
 * first use, so a run that never takes a mark never builds it. */
static unsigned s_crc_tab[256];
static int      s_crc_ready;

static void crc_init(void)
{
    unsigned i, j, c;
    for (i = 0; i < 256u; i++) {
        c = i;
        for (j = 0; j < 8u; j++)
            c = (c & 1u) ? (0xEDB88320u ^ (c >> 1)) : (c >> 1);
        s_crc_tab[i] = c;
    }
    s_crc_ready = 1;
}

struct wr {
    FILE    *f;
    unsigned off;                        /* bytes written so far             */
    unsigned crc;                        /* pre-inversion running value      */
    int      bad;                        /* a write failed; stop trusting it */
};

static void wr_bytes(struct wr *w, const void *p, unsigned n)
{
    const unsigned char *b = (const unsigned char *) p;
    unsigned i;
    if (w->bad) return;
    for (i = 0; i < n; i++)
        w->crc = s_crc_tab[(w->crc ^ b[i]) & 0xffu] ^ (w->crc >> 8);
    if (fwrite(p, 1, (size_t) n, w->f) != (size_t) n) w->bad = 1;
    w->off += n;
}

static void wr_u32(struct wr *w, unsigned v)
{
    unsigned char b[4];
    b[0] = (unsigned char) (v & 0xffu);
    b[1] = (unsigned char) ((v >> 8) & 0xffu);
    b[2] = (unsigned char) ((v >> 16) & 0xffu);
    b[3] = (unsigned char) ((v >> 24) & 0xffu);
    wr_bytes(w, b, 4);
}

static void wr_i32(struct wr *w, int v)
{
    wr_u32(w, (unsigned) v);
}

/* A float goes out as its IEEE binary32 bit pattern, through a union rather
 * than a pointer cast: a cast between float* and unsigned* is a strict
 * aliasing violation that -O2 is entitled to reorder, and the union member
 * read is the form the standard defines. */
static void wr_f32(struct wr *w, float v)
{
    union { float f; unsigned u; } c;
    c.f = v;
    wr_u32(w, c.u);
}

static void wr_str(struct wr *w, const char *s, unsigned n)
{
    char buf[64];
    unsigned i, len = 0;
    if (n > sizeof buf) n = sizeof buf;
    memset(buf, 0, sizeof buf);
    if (s != NULL) {
        while (s[len] != '\0' && len < n - 1) len++;
        for (i = 0; i < len; i++) buf[i] = s[i];
    }
    wr_bytes(w, buf, n);
}

/* ---- the API ------------------------------------------------------------- */

int sl_markpt_format_selfcheck(void)
{
    if (sizeof(unsigned) != 4u || sizeof(int) != 4u || sizeof(float) != 4u)
        return 0;
    /* The three record sizes the reader checks against. They are asserted
     * here as the ARITHMETIC of the fields written below, so a field added to
     * a writer loop without a version bump fails this instead of producing a
     * file whose rec_bytes and contents disagree. */
    if (SL_MARKPT_TRI_BYTES != 8 * 4 + 12 * 4 + 4 * 4) return 0;
    if (SL_MARKPT_SUB_BYTES != 8 * 4) return 0;
    if (SL_MARKPT_HEAD_BYTES != 29 * 4 + 16 * 4 + 24 + 24 + 32) return 0;
    return 1;
}

int sl_markpt_arm(void)
{
    int i;

    s_armed = 1;
    s_tri_n = 0;
    s_tri_dropped = 0;
    s_tris_front = 0;
    s_sub_n = 0;
    s_tris_emitted = s_tris_unattr = s_subs_lost = 0;
    s_depth = NULL;
    s_depth_w = s_depth_h = 0;
    s_depth_bits = s_stencil_bits = 0;
    s_depth_state = 0;
    s_have_vp = 0;
    for (i = 0; i < 4; i++) s_vp[i] = 0;
    for (i = 0; i < 16; i++) s_proj[i] = 0.0f;
    s_win_w = s_win_h = 0;
    s_fb_w = s_fb_h = 0;
    s_mark_number = s_dl_frame = s_pumped = s_vi = 0;
    s_pres = s_opt = s_aspect = -1;
    s_aspect_value = 0.0f;
    s_pres_name[0] = s_aspect_name[0] = '\0';
    s_env = 0;

    if (s_tri == NULL) {
        s_tri = (struct sl_markpt_tri *)
                malloc(sizeof *s_tri * (size_t) SL_MARKPT_TRIS_CAP);
        s_tri_cap = (s_tri != NULL) ? SL_MARKPT_TRIS_CAP : 0;
    }
    return (s_tri != NULL) ? 1 : 0;
}

int sl_markpt_armed(void)
{
    return s_armed;
}

void sl_markpt_note_tri(const struct sl_markpt_tri *t, int front)
{
    if (!s_armed || t == NULL) return;
    if (front <= 0) return;              /* rasterises nothing; counted by the
                                          * interpreter's own frame total     */
    s_tris_front++;
    if (s_tri == NULL || s_tri_n >= s_tri_cap) { s_tri_dropped++; return; }
    s_tri[s_tri_n++] = *t;
}

void sl_markpt_note_sub(const struct sl_markpt_sub *s)
{
    if (!s_armed || s == NULL) return;
    if (s_sub_n >= (int) (sizeof s_sub / sizeof s_sub[0])) return;
    s_sub[s_sub_n++] = *s;
}

void sl_markpt_set_frame(unsigned mark_number, unsigned dl_frame,
                         unsigned pumped_frame, unsigned vi_index,
                         int game_fb_w, int game_fb_h,
                         const int vp[4], int have_vp,
                         const float proj[16])
{
    int i;
    if (!s_armed) return;
    s_mark_number = mark_number;
    s_dl_frame = dl_frame;
    s_pumped = pumped_frame;
    s_vi = vi_index;
    /* The GAME's framebuffer, and only that. The window size belongs to
     * whoever read the framebuffer back, because it has to be the same number
     * the .bmp was written with - see sl_markpt_set_depth. */
    s_fb_w = game_fb_w;
    s_fb_h = game_fb_h;
    s_have_vp = (have_vp && vp != NULL) ? 1 : 0;
    if (s_have_vp) for (i = 0; i < 4; i++) s_vp[i] = vp[i];
    if (proj != NULL) for (i = 0; i < 16; i++) s_proj[i] = proj[i];
}

void sl_markpt_set_counts(unsigned tris_emitted, unsigned tris_unattributed,
                          unsigned subs_lost)
{
    if (!s_armed) return;
    s_tris_emitted = tris_emitted;
    s_tris_unattr = tris_unattributed;
    s_subs_lost = subs_lost;
}

void sl_markpt_set_depth(const float *px, int w, int h,
                         int depth_bits, int stencil_bits, int ok)
{
    if (!s_armed) return;
    s_depth_bits = depth_bits;
    s_stencil_bits = stencil_bits;
    /* THE WINDOW SIZE IS ESTABLISHED HERE, from the caller that read the
     * framebuffer back - the same source the .bmp's header is written from.
     * Taken from the interpreter instead, this reported the game's declared
     * 320x240 next to a 960x720 depth plane and a 960x720 .bmp, measured on
     * the first live mark, and every pixel coordinate in the record was then
     * being bounds-checked against the wrong frame. Recorded even when the
     * read-back failed, because the .bmp beside it is still that size. */
    if (w > 0 && h > 0) { s_win_w = w; s_win_h = h; }
    if (ok && px != NULL && w > 0 && h > 0) {
        s_depth = px;
        s_depth_w = w;
        s_depth_h = h;
        s_depth_state = 1;
    } else {
        s_depth = NULL;
        s_depth_w = s_depth_h = 0;
        s_depth_state = 2;               /* tried, and it did not come back  */
    }
}

void sl_markpt_set_env(int presentation, const char *presentation_name,
                       int optimized_rendering,
                       int aspect_id, const char *aspect_name,
                       float aspect_value)
{
    if (!s_armed) return;
    s_pres = presentation;
    s_opt = optimized_rendering;
    s_aspect = aspect_id;
    s_aspect_value = aspect_value;
    if (presentation_name != NULL) {
        strncpy(s_pres_name, presentation_name, sizeof s_pres_name - 1);
        s_pres_name[sizeof s_pres_name - 1] = '\0';
    }
    if (aspect_name != NULL) {
        strncpy(s_aspect_name, aspect_name, sizeof s_aspect_name - 1);
        s_aspect_name[sizeof s_aspect_name - 1] = '\0';
    }
    s_env = 1;
}

static unsigned markpt_flags(void)
{
    unsigned f = 0;
    if (s_depth_state == 1) f |= SL_MARKPT_F_DEPTH;
    else if (s_depth_state == 2) f |= SL_MARKPT_F_DEPTH_FAIL;
    else f |= SL_MARKPT_F_DEPTH_NONE;
    if (s_tri_dropped > 0) f |= SL_MARKPT_F_TRI_TRUNC;
    if (s_tri == NULL) f |= SL_MARKPT_F_TRI_NOMEM;
    if (s_subs_lost > 0) f |= SL_MARKPT_F_SUB_TRUNC;
    if (s_tris_unattr > 0) f |= SL_MARKPT_F_PROV_PARTIAL;
    if (s_env) f |= SL_MARKPT_F_ENV;
    if (!s_have_vp) f |= SL_MARKPT_F_NO_VIEWPORT;
    return f;
}

static void wr_chunk_head(struct wr *w, const char *tag, unsigned size)
{
    wr_bytes(w, tag, 4);
    wr_u32(w, size);
}

int sl_markpt_write(const char *path)
{
    struct wr w;
    unsigned i;
    int j, k;

    if (path == NULL || !s_armed) return 0;
    if (!sl_markpt_format_selfcheck()) {
        fprintf(stderr, "sl_markpt: this build's scalar sizes do not match the"
                        " format; no sidecar written\n");
        return 0;
    }

    w.f = fopen(path, "wb");
    if (w.f == NULL) {
        fprintf(stderr, "sl_markpt: cannot open %s\n", path);
        return 0;
    }
    if (!s_crc_ready) crc_init();
    w.off = 0;
    w.crc = 0xffffffffu;
    w.bad = 0;

    wr_bytes(&w, "SLMARKPT", 8);
    wr_u32(&w, (unsigned) SL_MARKPT_VERSION);
    wr_u32(&w, 0u);                                  /* reserved */

    /* ---- HEAD ---- */
    wr_chunk_head(&w, "HEAD", (unsigned) SL_MARKPT_HEAD_BYTES);
    wr_u32(&w, (unsigned) SL_MARKPT_HEAD_VERSION);
    wr_u32(&w, s_mark_number);
    wr_u32(&w, s_dl_frame);
    wr_u32(&w, s_pumped);
    wr_u32(&w, s_vi);
    wr_i32(&w, s_win_w);
    wr_i32(&w, s_win_h);
    wr_i32(&w, s_fb_w);
    wr_i32(&w, s_fb_h);
    wr_i32(&w, s_vp[0]);
    wr_i32(&w, s_vp[1]);
    wr_i32(&w, s_vp[2]);
    wr_i32(&w, s_vp[3]);
    wr_i32(&w, s_depth_bits);
    wr_i32(&w, s_stencil_bits);
    wr_u32(&w, markpt_flags());
    wr_u32(&w, s_tris_emitted);
    wr_u32(&w, s_tris_front);
    wr_u32(&w, (unsigned) s_tri_n);
    wr_u32(&w, s_tri_dropped);
    wr_u32(&w, (unsigned) s_sub_n);
    wr_u32(&w, s_subs_lost);
    wr_u32(&w, s_tris_unattr);
    wr_i32(&w, s_tri_cap);
    wr_i32(&w, (int) (sizeof s_sub / sizeof s_sub[0]));
    wr_i32(&w, s_pres);
    wr_i32(&w, s_opt);
    wr_i32(&w, s_aspect);
    wr_f32(&w, s_aspect_value);
    for (j = 0; j < 16; j++) wr_f32(&w, s_proj[j]);
    wr_str(&w, s_pres_name, 24);
    wr_str(&w, s_aspect_name, 24);
    wr_str(&w, "sl_markpt v1", 32);

    /* ---- DPTH, only when there is one ----
     *
     * OMITTED rather than written empty when no read-back succeeded. An empty
     * depth plane and a far-plane depth plane are different findings and a
     * reader must not have to tell them apart by looking at the numbers; the
     * HEAD flag says which case this is. */
    if (s_depth_state == 1 && s_depth != NULL) {
        unsigned n = (unsigned) s_depth_w * (unsigned) s_depth_h;
        wr_chunk_head(&w, "DPTH", 16u + n * 4u);
        wr_u32(&w, (unsigned) s_depth_w);
        wr_u32(&w, (unsigned) s_depth_h);
        wr_u32(&w, 1u);                              /* IEEE binary32 */
        wr_u32(&w, 0u);
        for (i = 0; i < n; i++) wr_f32(&w, s_depth[i]);
    }

    /* ---- TRIS ---- */
    wr_chunk_head(&w, "TRIS",
                  8u + (unsigned) s_tri_n * (unsigned) SL_MARKPT_TRI_BYTES);
    wr_u32(&w, (unsigned) s_tri_n);
    wr_u32(&w, (unsigned) SL_MARKPT_TRI_BYTES);
    for (j = 0; j < s_tri_n; j++) {
        const struct sl_markpt_tri *t = &s_tri[j];
        wr_u32(&w, t->tri);
        wr_u32(&w, t->dl1);
        wr_u32(&w, t->dl1_off);
        wr_u32(&w, t->dlin);
        wr_u32(&w, t->dlin_off);
        wr_i32(&w, t->sub_ord);
        wr_i32(&w, t->depth);
        wr_u32(&w, t->flags);
        for (k = 0; k < 3; k++) wr_f32(&w, t->sx[k]);
        for (k = 0; k < 3; k++) wr_f32(&w, t->sy[k]);
        for (k = 0; k < 3; k++) wr_f32(&w, t->wz[k]);
        for (k = 0; k < 3; k++) wr_f32(&w, t->eye[k]);
        wr_u32(&w, t->cc0);
        wr_u32(&w, t->cc1);
        wr_u32(&w, t->geom);
        wr_u32(&w, t->texgl);
    }

    /* ---- SUBS ---- */
    wr_chunk_head(&w, "SUBS",
                  8u + (unsigned) s_sub_n * (unsigned) SL_MARKPT_SUB_BYTES);
    wr_u32(&w, (unsigned) s_sub_n);
    wr_u32(&w, (unsigned) SL_MARKPT_SUB_BYTES);
    for (j = 0; j < s_sub_n; j++) {
        const struct sl_markpt_sub *s = &s_sub[j];
        wr_i32(&w, s->ord);
        wr_i32(&w, s->kind);
        wr_u32(&w, s->addr);
        wr_u32(&w, s->off);
        wr_u32(&w, s->tris);
        wr_u32(&w, s->centre);
        wr_i32(&w, s->parent);
        wr_i32(&w, s->wdepth);
    }

    /* ---- ENDF ----
     *
     * The length and the CRC are of everything BEFORE this chunk's tag, so
     * both are known without seeking and a reader can verify them in one
     * forward pass. The value written is the final, inverted CRC-32, i.e. what
     * zlib.crc32 over the same bytes returns. */
    {
        unsigned before = w.off;
        unsigned crc = w.crc ^ 0xffffffffu;
        wr_chunk_head(&w, "ENDF", 8u);
        wr_u32(&w, before);
        wr_u32(&w, crc);
    }

    if (fflush(w.f) != 0) w.bad = 1;
    if (fclose(w.f) != 0) w.bad = 1;

    if (w.bad) {
        /* A PARTIAL FILE IS REMOVED, not left for a reader to find. The ENDF
         * check would reject it, but a sidecar that exists and is rejected and
         * one that was never written read the same to the person holding the
         * mark, and only one of them is recoverable by taking another mark. */
        fprintf(stderr, "sl_markpt: write failed for %s; the partial file is"
                        " removed\n", path);
        remove(path);
        return 0;
    }
    return 1;
}

void sl_markpt_release(void)
{
    s_armed = 0;
    s_depth = NULL;
    s_depth_w = s_depth_h = 0;
    s_depth_state = 0;
    if (s_tri != NULL) {
        free(s_tri);
        s_tri = NULL;
        s_tri_cap = 0;
    }
    s_tri_n = 0;
    s_sub_n = 0;
}

int sl_markpt_report(char *out, int n, const char *path, int written)
{
    int at = 0, k;
    unsigned f = markpt_flags();

    if (out == NULL || n < 64) return 0;
    out[0] = '\0';

#define RCAT(...)  do {                                                       \
        if (at >= n - 1) break;                                               \
        k = snprintf(out + at, (size_t) (n - at), __VA_ARGS__);               \
        if (k > 0) at += k;                                                   \
        if (at > n - 1) at = n - 1;                                           \
    } while (0)

    RCAT("[point-inspection]\n"
         "WHAT THIS ADDS. The sections above sample the SCREEN CENTRE. An\n"
         "off-centre defect is not described by them at all: a Dam mark showing\n"
         "a large blue hole at the gate reported primary want=8 drew=8 and an\n"
         "opaque centre pixel, every field true and none of them about the hole.\n"
         "The sidecar below answers the same questions at ANY pixel, offline.\n"
         "\n"
         "sidecar             %s\n"
         "sidecar-state       %s\n"
         "format              SLMARKPT v%d (src/gfx/sl_markpt.h is the spec)\n"
         "reader              .venv\\Scripts\\python.exe -I -B"
         " tools\\sightline\\markpoint.py <this mark's .txt> -x <X> -y <Y>\n"
         "pixel-coordinates   X,Y are the .bmp's own TOP-LEFT origin - what an\n"
         "                    image viewer reports when the cursor is on the\n"
         "                    defect. No conversion by hand.\n",
         path != NULL ? path : "(none)",
         written ? "complete (ENDF length and hash written)"
                 : "NOT WRITTEN - no pixel question can be answered offline",
         SL_MARKPT_VERSION);

    RCAT("resolution          %dx%d  (the WINDOW: the .bmp's size and the depth\n"
         "                    plane's size, and the frame X,Y above are in)\n"
         "game-framebuffer    %dx%d  (the interpreter's DECLARED framebuffer -\n"
         "                    the cartridge's own, NOT the window)\n"
         "game-viewport       %s x=%d y=%d w=%d h=%d  (GL, bottom-left origin)\n"
         "presentation        %d %s\n"
         "optimized-rendering %d\n"
         "aspect              %d %s (%.6f)\n",
         s_win_w, s_win_h, s_fb_w, s_fb_h,
         s_have_vp ? "yes" : "NOT ESTABLISHED",
         s_vp[0], s_vp[1], s_vp[2], s_vp[3],
         s_pres, s_pres_name[0] ? s_pres_name : "(unrecorded)",
         s_opt, s_aspect, s_aspect_name[0] ? s_aspect_name : "(unrecorded)",
         (double) s_aspect_value);

    RCAT("depth-plane         %s  (%dx%d, %d bits granted)\n"
         "triangle-catalog    %u of %u emitted triangle(s) stored, %u with no\n"
         "                    vertex in front of the eye and so nothing drawn,\n"
         "                    %u dropped at the %d-record cap\n"
         "submission-table    %d node(s) recorded, %u lost, %u triangle(s)\n"
         "                    unattributed\n"
         "coverage            %s\n",
         (f & SL_MARKPT_F_DEPTH) ? "captured"
           : (f & SL_MARKPT_F_DEPTH_FAIL) ? "READ-BACK FAILED - no depth"
                                          : "NOT OFFERED (no window backend)",
         s_depth_w, s_depth_h, s_depth_bits,
         (unsigned) s_tri_n, s_tris_emitted,
         s_tris_emitted >= s_tris_front ? s_tris_emitted - s_tris_front : 0u,
         s_tri_dropped, s_tri_cap,
         s_sub_n, s_subs_lost, s_tris_unattr,
         (f & (SL_MARKPT_F_TRI_TRUNC | SL_MARKPT_F_TRI_NOMEM
               | SL_MARKPT_F_SUB_TRUNC | SL_MARKPT_F_PROV_PARTIAL))
             ? "INCOMPLETE - the catalog or the submission table is a FLOOR."
               " Do not read an absence from it."
             : "the catalog holds every triangle that could rasterise, and"
               " every triangle is attributed");

    RCAT("not-in-the-catalog  the 2D texture and fill rectangle passes, the\n"
         "                    clear, and anything else that never reaches\n"
         "                    emit_tri. A pixel owned by one of those reads as\n"
         "                    'no catalogued cover', which is a statement about\n"
         "                    the catalog and not a claim that nothing drew.\n");
#undef RCAT
    return at;
}
