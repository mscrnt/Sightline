/* test-markpt.c - synthesize F8 point-inspection sidecars with the PRODUCTION
 * writer, so the offline reader is tested against the bytes the game writes.
 *
 * WHY A C HARNESS AND NOT A PYTHON ENCODER. A fixture written by a second,
 * hand-rolled encoder proves that the encoder and the reader agree. It does
 * not prove either agrees with src/gfx/sl_markpt.c, and a representation the
 * fixture invents - a field width, a flag, a record order - is exactly the
 * class of defect a mock hides. This links sl_markpt.c itself and drives the
 * same API src/gfx/sl_gfx_dl.c drives, so every byte under test came from the
 * shipped writer. sl_markpt.c has no GL, SDL or game dependency, which is what
 * makes that possible.
 *
 *     gcc -O1 -Wall -I src/gfx tools/windows/test-markpt.c src/gfx/sl_markpt.c \
 *         -o test-markpt.exe
 *     test-markpt.exe <scene> <out.pt>
 *
 * THE SCENE IS DELIBERATELY OFF-CENTRE. A 64x48 frame whose CENTRE is ordinary
 * wall geometry and whose defect is somewhere else entirely - which is the
 * shape of the Dam mark that prompted the feature: `[rooms]` primary want=8
 * drew=8, an opaque centre pixel, and a large blue hole at the gate that no
 * recorded field described. A reader that samples only the centre answers the
 * centre's question for every pixel, and this scene makes that answer
 * demonstrably wrong.
 *
 * GL COORDINATES THROUGHOUT (bottom-left origin), because that is the space
 * the catalog and the depth plane are both in.
 *
 *   x in [0,40), every y        wall      z 0.40   room 10 primary (0e001000)
 *   x in [44,60), y in [4,20)   far face  z 0.70   room 11 primary (0e002000)
 *   the same rectangle          near face z 0.30   segment-5 list  (05001000)
 *   x in [44,60), y in [28,44)  THE HOLE  z 1.00   nothing drew here at all
 *
 * so the three questions the reader has to keep apart are all present in one
 * frame: the centre is owned, the overlap has a cover that LOST the depth
 * plane, and the hole has no cover and no depth.
 *
 * THE OTHER SCENES each isolate one way a reader can be certain and wrong:
 *
 *   nodepth      the depth read-back failed; nothing may be attributed
 *   cap          the catalog overflowed; an absence is a floor
 *   unknownroom  one list that no room owns; it must not be given a room
 *   noenv        no presentation / aspect / optimization was recorded
 *   nozwrite     a cover that interpolates EXACTLY to the depth plane with
 *                ZWRITE CLEAR. It cannot have written the value. A reader
 *                that picks the nearest cover names it anyway.
 *   ambiguous    TWO coplanar depth writers at the depth plane's own value.
 *                Neither can be singled out; a nearest-match rule picks one.
 *   decal        one depth writer at the plane plus one non-writer at the same
 *                depth - the positive case, which must still resolve, with the
 *                non-writer named as coincident rather than as a rival
 *   subslost     the interpreter's submission table overflowed, so "never
 *                submitted" is not available as a verdict
 */
#include "sl_markpt.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define FW 64
#define FH 48

static float g_depth[FW * FH];

/* The scene's own depth plane, built the way the GPU would have: start at the
 * far plane and keep the nearest thing that covers each pixel. Written by the
 * same rectangles the triangles below are built from, so a disagreement
 * between the catalog and the depth plane would be a defect in this harness
 * and not a finding - which is why they come from one description. */
static void depth_rect(int x0, int x1, int y0, int y1, float z)
{
    int x, y;
    for (y = y0; y < y1; y++)
        for (x = x0; x < x1; x++)
            if (x >= 0 && x < FW && y >= 0 && y < FH && z < g_depth[y * FW + x])
                g_depth[y * FW + x] = z;
}

static void add_quad(int x0, int x1, int y0, int y1, float z,
                     unsigned dl1, int sub_ord, unsigned flags,
                     unsigned *tri_id)
{
    struct sl_markpt_tri t;
    int pass;
    /* Two triangles, (x0,y0)-(x1,y0)-(x1,y1) and (x0,y0)-(x1,y1)-(x0,y1).
     * Both planar at one depth, so an interpolated depth anywhere inside the
     * quad is exactly z and the reader's interpolation can be checked against
     * a number a human can predict. */
    const float fx[2][3] = { { (float) x0, (float) x1, (float) x1 },
                             { (float) x0, (float) x1, (float) x0 } };
    const float fy[2][3] = { { (float) y0, (float) y0, (float) y1 },
                             { (float) y0, (float) y1, (float) y1 } };
    for (pass = 0; pass < 2; pass++) {
        int i;
        memset(&t, 0, sizeof t);
        t.tri      = ++(*tri_id);
        t.dl1      = dl1;
        t.dl1_off  = 0x100u + 8u * (unsigned) pass;
        t.dlin     = dl1;
        t.dlin_off = 0x100u + 8u * (unsigned) pass;
        t.depth    = 1;
        t.sub_ord  = sub_ord;
        t.flags    = SL_MARKPT_T_FRONT0 | SL_MARKPT_T_FRONT1
                   | SL_MARKPT_T_FRONT2 | flags;
        t.cc0      = 0xfc121824u;
        t.cc1      = 0xff33ffffu;
        t.geom     = 0x00022405u;
        t.texgl    = 7u;
        for (i = 0; i < 3; i++) {
            t.sx[i] = fx[pass][i];
            t.sy[i] = fy[pass][i];
            t.wz[i] = z;
            t.eye[i] = 100.0f * z;
        }
        sl_markpt_note_tri(&t, 3);
    }
}

static void add_sub(int ord, int kind, unsigned addr, unsigned tris,
                    int parent)
{
    struct sl_markpt_sub s;
    s.ord = ord;
    s.kind = kind;
    s.addr = addr;
    s.off = 0x40u + 8u * (unsigned) ord;
    s.tris = tris;
    s.centre = 0u;
    s.parent = parent;
    s.wdepth = (kind == 0) ? 0 : 1;
    sl_markpt_note_sub(&s);
}

int main(int argc, char **argv)
{
    const char *scene, *out;
    const int vp[4] = { 0, 0, FW, FH };
    float proj[16];
    unsigned tri_id = 0;
    unsigned emitted;
    int i, want_depth = 1, want_env = 1, fill_cap = 0, unknown_only = 0;

    int depth_only = 0, ambiguous = 0, decal = 0;
    unsigned subs_lost = 0u;

    if (argc < 3) {
        fprintf(stderr, "usage: %s <base|nodepth|cap|unknownroom|noenv"
                        "|nozwrite|ambiguous|decal|subslost> <out.pt>\n",
                argv[0]);
        return 2;
    }
    scene = argv[1];
    out = argv[2];

    if (strcmp(scene, "nodepth") == 0) want_depth = 0;
    else if (strcmp(scene, "cap") == 0) fill_cap = 1;
    else if (strcmp(scene, "unknownroom") == 0) unknown_only = 1;
    else if (strcmp(scene, "noenv") == 0) want_env = 0;
    else if (strcmp(scene, "nozwrite") == 0) depth_only = 1;
    else if (strcmp(scene, "ambiguous") == 0) ambiguous = 1;
    else if (strcmp(scene, "decal") == 0) decal = 1;
    else if (strcmp(scene, "subslost") == 0) subs_lost = 12u;
    else if (strcmp(scene, "base") != 0) {
        fprintf(stderr, "test-markpt: unknown scene '%s'\n", scene);
        return 2;
    }

    if (!sl_markpt_format_selfcheck()) {
        fprintf(stderr, "test-markpt: format self-check FAILED on this build\n");
        return 1;
    }
    if (!sl_markpt_arm()) {
        fprintf(stderr, "test-markpt: the catalog could not be allocated\n");
        return 1;
    }

    for (i = 0; i < FW * FH; i++) g_depth[i] = 1.0f;

    /* A plain perspective projection, only so the sidecar's matrix is not a
     * block of zeroes a reader might take for "unset". Nothing here uses it:
     * the catalog carries window positions and window depth, which is the
     * whole reason it does not need the matrix back. */
    for (i = 0; i < 16; i++) proj[i] = 0.0f;
    proj[0] = 1.2f; proj[5] = 1.6f;
    proj[10] = -1.002f; proj[11] = -1.0f; proj[14] = -20.02f;

    add_sub(0, 0, 0x20000000u, 0u, -1);

    if (unknown_only) {
        /* ONE list that no room owns, over the whole frame. A reader must say
         * "in no room's row" and must NOT invent an identity for it: naming a
         * segment-5 list a character or a prop would be an inference dressed
         * as a reading. */
        add_sub(1, 1, 0x05009000u, 2u, 0);
        add_quad(0, FW, 0, FH, 0.55f, 0x05009000u, 1,
                 SL_MARKPT_T_ZTEST | SL_MARKPT_T_ZWRITE, &tri_id);
        depth_rect(0, FW, 0, FH, 0.55f);
    } else if (depth_only) {
        /* THE COINCIDENT NON-WRITER. One cover over the whole frame, ZTEST on
         * and ZWRITE CLEAR, interpolating to EXACTLY the depth plane's value -
         * which is what a blended decal lying on the surface it decorates
         * does. It cannot have written the value. The depth plane is set to
         * that value as if something outside the catalog wrote it, because
         * that is the only way it could have got there. */
        add_sub(1, 1, 0x0e001000u, 2u, 0);
        add_quad(0, FW, 0, FH, 0.50f, 0x0e001000u, 1,
                 SL_MARKPT_T_ZTEST | SL_MARKPT_T_BLEND, &tri_id);
        depth_rect(0, FW, 0, FH, 0.50f);
    } else if (ambiguous) {
        /* TWO COPLANAR DEPTH WRITERS at the depth plane's own value. Neither
         * can be singled out from this record: it holds no draw order between
         * writes at a pixel and no resolution below the tolerance. Coplanar
         * writers are ordinary - a room's own geometry and a second pass over
         * the same quad - so this is not a contrived case. */
        add_sub(1, 1, 0x0e001000u, 2u, 0);
        add_sub(2, 1, 0x0e002000u, 2u, 0);
        add_quad(0, FW, 0, FH, 0.60f, 0x0e001000u, 1,
                 SL_MARKPT_T_ZTEST | SL_MARKPT_T_ZWRITE, &tri_id);
        add_quad(0, FW, 0, FH, 0.60f, 0x0e002000u, 2,
                 SL_MARKPT_T_ZTEST | SL_MARKPT_T_ZWRITE, &tri_id);
        depth_rect(0, FW, 0, FH, 0.60f);
    } else if (decal) {
        /* THE POSITIVE CASE WITH A DECOY: one depth writer at the plane, and
         * one non-writer at the same depth. The writer must still resolve, and
         * the non-writer must be named as coincident rather than suppressing
         * the answer or competing for it. */
        add_sub(1, 1, 0x0e001000u, 2u, 0);
        add_sub(2, 1, 0x05001000u, 2u, 0);
        add_quad(0, FW, 0, FH, 0.60f, 0x0e001000u, 1,
                 SL_MARKPT_T_ZTEST | SL_MARKPT_T_ZWRITE, &tri_id);
        add_quad(0, FW, 0, FH, 0.60f, 0x05001000u, 2,
                 SL_MARKPT_T_ZTEST | SL_MARKPT_T_BLEND, &tri_id);
        depth_rect(0, FW, 0, FH, 0.60f);
    } else {
        add_sub(1, 1, 0x0e001000u, 2u, 0);   /* room 10 primary - the wall   */
        add_sub(2, 1, 0x0e002000u, 2u, 0);   /* room 11 primary - far face   */
        add_sub(3, 1, 0x0e004000u, 0u, 0);   /* room 14 primary - drew none  */
        add_sub(4, 1, 0x05001000u, 2u, 0);   /* a list no room owns          */

        add_quad(0, 40, 0, FH, 0.40f, 0x0e001000u, 1,
                 SL_MARKPT_T_ZTEST | SL_MARKPT_T_ZWRITE, &tri_id);
        depth_rect(0, 40, 0, FH, 0.40f);

        add_quad(44, 60, 4, 20, 0.70f, 0x0e002000u, 2,
                 SL_MARKPT_T_ZTEST | SL_MARKPT_T_ZWRITE, &tri_id);
        depth_rect(44, 60, 4, 20, 0.70f);

        add_quad(44, 60, 4, 20, 0.30f, 0x05001000u, 4,
                 SL_MARKPT_T_ZTEST | SL_MARKPT_T_ZWRITE, &tri_id);
        depth_rect(44, 60, 4, 20, 0.30f);

        /* NO QUAD AND NO DEPTH for x[44,60) y[28,44). That rectangle is the
         * defect under test and it is defined by what is absent. */
    }

    emitted = tri_id;

    if (fill_cap) {
        /* Overflow the catalog deliberately. The scene above is already in,
         * so the records that are dropped are these - and the point of the
         * case is that the sidecar SAYS SO, because a catalog that silently
         * stops answers "nothing covered this pixel" for the wrong reason. */
        unsigned n;
        for (n = 0; n <= (unsigned) SL_MARKPT_TRIS_CAP; n++) {
            struct sl_markpt_tri t;
            int k;
            memset(&t, 0, sizeof t);
            t.tri = ++tri_id;
            t.dl1 = 0x05002000u;
            t.sub_ord = 4;
            t.flags = SL_MARKPT_T_FRONT0 | SL_MARKPT_T_FRONT1
                    | SL_MARKPT_T_FRONT2;
            for (k = 0; k < 3; k++) {
                t.sx[k] = -100.0f - (float) k;
                t.sy[k] = -100.0f;
                t.wz[k] = 0.9f;
                t.eye[k] = 900.0f;
            }
            sl_markpt_note_tri(&t, 3);
        }
        emitted = tri_id;
    }

    /* The scene's window IS its framebuffer here, so both are FW x FH. They
     * are set through the two separate entry points the engine uses, in the
     * engine's order: the depth read-back establishes the window below, and
     * this call carries only the declared framebuffer. */
    sl_markpt_set_frame(1u, 4242u, 8484u, 1212u, FW, FH, vp, 1, proj);
    /* tris_emitted is the interpreter's own frame total, which includes
     * triangles the catalog never stores. Reported separately on purpose.
     * subs_lost is the interpreter's own overflow count: a non-zero one means
     * the submission table is a FLOOR, and the reader must stop offering
     * "never submitted" as a verdict. */
    sl_markpt_set_counts(emitted, 0u, subs_lost);
    if (want_depth)
        sl_markpt_set_depth(g_depth, FW, FH, 24, 8, 1);
    else
        sl_markpt_set_depth(NULL, FW, FH, 24, 8, 0);
    if (want_env)
        sl_markpt_set_env(0, "ORIGINAL", 1, 1, "16:9", 1.7777778f);

    if (!sl_markpt_write(out)) {
        fprintf(stderr, "test-markpt: write failed for %s\n", out);
        sl_markpt_release();
        return 1;
    }
    {   /* The same report the mark's .txt carries, so its wording is exercised
         * rather than only its numbers. */
        char buf[4096];
        int n = sl_markpt_report(buf, (int) sizeof buf, out, 1);
        if (n > 0) fwrite(buf, 1, (size_t) n, stdout);
    }
    sl_markpt_release();
    printf("test-markpt: scene %s -> %s\n", scene, out);
    return 0;
}
