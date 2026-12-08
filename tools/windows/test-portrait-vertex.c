/* Character-portrait vertex buffer: writer, reservation and display-list
 * consumer agree on the 16-byte gbi Vtx record at either pointer width.
 *
 * frontRenderCharacterPortrait (src/game/front.c) reserves its 16 vertices
 * with dynAllocateVertices, which advances g_GfxMemPos by count * sizeof(Vtx),
 * and hands them to gSPVertex, whose G_VTX command carries n * sizeof(Vtx)
 * bytes; the native display-list walker (src/gfx/sl_gfx_dl.c, OP_VTX) copies
 * n * 16 bytes from that operand. The bondtypes.h Vertex record is 16 bytes
 * only while a pointer is 4 bytes - its 0x8 union also holds LinkedTo and
 * CollisionRelatedNode - so a writer that indexes the buffer as Vertex
 * reaches byte 380 of the 256-byte reservation at 8-byte pointer width
 * (measured), disturbing the next allocation and leaving the walker the
 * wrong bytes for slots 1..15.
 *
 * This program drives the game's own compiled function and allocator
 * (src_game_front.o, src_game_dyn.o) against an arena at an address given on
 * the command line, so one binary measures an arena above 4 GB and one below
 * it. It checks:
 *   - the real allocator reserved 16 * 16 = 256 bytes;
 *   - the function wrote 16 records at stride sizeof(Vtx);
 *   - no byte past the reservation was disturbed (the guard);
 *   - exactly one G_VTX command names the buffer, 16 vertices, v0 0,
 *     256 bytes;
 *   - read with the walker's record, every slot holds the position, flag and
 *     texture coordinates front.c computes for these arguments, and r==g==b.
 * The 256 bytes the walker would copy are printed so arms can be compared.
 *
 * Built with the game's headers and decomp flags by test-portrait-vertex.ps1.
 * -Iinclude puts the game's own string.h/stdlib.h first, so every CRT entry
 * point used here is declared explicitly. No game data is read.
 */
#include <ultra64.h>
#include <bondtypes.h>

typedef __SIZE_TYPE__ sl_size;

extern int printf(const char *, ...);
extern unsigned long long strtoull(const char *, char **, int);
/* __stdcall is required for the i686 build; ignored on x86-64. */
extern void *__stdcall VirtualAlloc(void *addr, sl_size size, unsigned long type, unsigned long prot);

#define MEM_COMMIT_RESERVE 0x3000u
#define PAGE_RW 0x04u

#define ARENA_BYTES (1u << 20)
#define POISON 0xA5
#define VTX_COUNT 16
#define COORD2_MARKER 0xFFFBu /* ob[2] = -5 */
#define OP_VTX 0x04u          /* src/gfx/sl_gfx_dl.c */

/* The walker's record, as src/gfx/sl_gfx_dl.c declares it. */
struct walker_vtx { short x, y, z; unsigned short flag; short s, t; unsigned char r, g, b, a; };

extern u8 *g_GfxMemPos;
extern Gfx *frontRenderCharacterPortrait(Gfx *DL, s32 a1, s32 a2, s32 a3, s32 a4, s32 a5, s32 a6);

/* The externals the function calls besides front.c's own functions and the
 * allocator. The matrices are zeroed so every byte the function's allocations
 * cover is accounted for. */
Gfx *microcode_constructor(Gfx *gdl) { return gdl; }

void guOrtho(Mtx *m, float l, float r, float b, float t, float n, float f, float s)
{
    u8 *p = (u8 *) m;
    int i;
    for (i = 0; i < (int) sizeof(Mtx); i++) p[i] = 0;
}

void guRotate(Mtx *m, float a, float x, float y, float z)
{
    u8 *p = (u8 *) m;
    int i;
    for (i = 0; i < (int) sizeof(Mtx); i++) p[i] = 0;
}

void texSelect(Gfx **gdlptr, struct sImageTableEntry *tconfig, u32 a2, s32 a3, u32 ulst) {}

static int g_ok;
static int g_fail;

static void check(const char *name, int pass, long long got, long long want)
{
    if (pass) { g_ok++; printf("ok   %-30s got=%lld want=%lld\n", name, got, want); }
    else { g_fail++; printf("FAIL %-30s got=%lld want=%lld\n", name, got, want); }
}

/* Arguments for the call below. front.c then sets sp58 = a6 + 0x23,
 * sp54 = 0x14A - a4, sp50 = a6 + 0x2a, and folds column/row k to
 * (k >= 2) ? k - 1 : k. */
#define ARG3 220
#define ARG4 165
#define ARG6 0
static int fold(int k) { return (k >= 2) ? k - 1 : k; }

int main(int argc, char **argv)
{
    unsigned long long want_base;
    u8 *arena;
    u8 *vtxbase;
    static Gfx dlbuf[4096];
    Gfx *dlend;
    long long reserved_vtx, extent, last;
    int i, found, guard_disturbed, ncmd, vtxcmds, slot_bad, first_bad;
    long long marker_off[VTX_COUNT];
    struct walker_vtx wv[VTX_COUNT];

    if (argc < 2) { printf("usage: test-portrait-vertex <arena-hex-base>\n"); return 2; }
    want_base = strtoull(argv[1], (char **) 0, 16);

    arena = (u8 *) VirtualAlloc((void *) (sl_size) want_base, ARENA_BYTES,
                                MEM_COMMIT_RESERVE, PAGE_RW);
    if (arena == (u8 *) 0) { printf("FAIL VirtualAlloc at %llx\n", want_base); return 3; }

    printf("info arena              %llx\n", (unsigned long long) (sl_size) arena);
    printf("info ptr_bytes          %d\n", (int) sizeof(void *));
    printf("info sizeof_Vtx         %d\n", (int) sizeof(Vtx));
    printf("info sizeof_Vertex      %d\n", (int) sizeof(Vertex));

    check("arena_is_requested_base", (unsigned long long) (sl_size) arena == want_base,
          (long long) (sl_size) arena, (long long) want_base);
    check("sizeof_Vtx_is_16", sizeof(Vtx) == 16, (long long) sizeof(Vtx), 16);

    for (i = 0; i < (int) ARENA_BYTES; i++) arena[i] = POISON;
    for (i = 0; i < 4096; i++) { dlbuf[i].words.w0 = 0; dlbuf[i].words.w1 = 0; }
    for (i = 0; i < (int) sizeof wv; i++) ((u8 *) wv)[i] = 0;

    g_GfxMemPos = arena;
    /* two dynAllocateMatrix calls precede the vertices in the function */
    vtxbase = arena + 2 * sizeof(Mtx);

    dlend = frontRenderCharacterPortrait(dlbuf, 0, 0, ARG3, ARG4, 0, ARG6);

    /* reservation: the real allocator */
    reserved_vtx = (long long) (g_GfxMemPos - vtxbase);
    check("reserved_vtx_bytes", reserved_vtx == VTX_COUNT * 16LL, reserved_vtx, VTX_COUNT * 16LL);

    /* writer extent and the guard past the reservation */
    last = -1;
    for (i = (int) ARENA_BYTES - 1; i >= 0; i--) {
        if (arena[i] != POISON) { last = i; break; }
    }
    extent = last - (long long) (vtxbase - arena) + 1;
    check("writes_within_reservation", extent <= reserved_vtx, extent, reserved_vtx);
    printf("info overrun_bytes      %lld\n", extent - reserved_vtx);

    guard_disturbed = 0;
    for (i = (int) (g_GfxMemPos - arena); i < (int) ARENA_BYTES; i++) {
        if (arena[i] != POISON) guard_disturbed++;
    }
    check("guard_bytes_disturbed", guard_disturbed == 0, guard_disturbed, 0);

    /* writer stride: spacing of the ob[2] = -5 markers */
    found = 0;
    for (i = 0; i + 1 < (int) ARENA_BYTES && found < VTX_COUNT; i += 2) {
        u16 v = (u16) (arena[i] | (arena[i + 1] << 8));
        if (v == (u16) COORD2_MARKER) marker_off[found++] = i - (long long) (vtxbase - arena);
    }
    check("marker_count", found == VTX_COUNT, found, VTX_COUNT);
    if (found >= 2) {
        long long measured = marker_off[1] - marker_off[0];
        int uniform = 1;
        for (i = 2; i < found; i++) {
            if (marker_off[i] - marker_off[i - 1] != measured) uniform = 0;
        }
        check("stride_uniform", uniform, uniform, 1);
        check("stride_is_sizeof_Vtx", measured == (long long) sizeof(Vtx),
              measured, (long long) sizeof(Vtx));
        check("first_marker_at_slot0_ob2", marker_off[0] == 4, marker_off[0], 4);
    } else {
        check("stride_is_sizeof_Vtx", 0, -1, (long long) sizeof(Vtx));
    }

    /* the display-list consumer */
    ncmd = (int) (dlend - dlbuf);
    vtxcmds = 0;
    for (i = 0; i < ncmd && i < 4096; i++) {
        uintptr_t w0 = dlbuf[i].words.w0;
        uintptr_t w1 = dlbuf[i].words.w1;
        unsigned n, v0, nbyte;
        if (((w0 >> 24) & 0xffu) != OP_VTX) continue;
        vtxcmds++;
        n = (unsigned) (((w0 >> 20) & 0x0fu) + 1);
        v0 = (unsigned) ((w0 >> 16) & 0x0fu);
        nbyte = (unsigned) (w0 & 0xffffu);
        check("gvtx_operand_is_buffer", w1 == (uintptr_t) vtxbase,
              (long long) (w1 - (uintptr_t) arena), (long long) (vtxbase - arena));
        check("gvtx_count", n == VTX_COUNT, n, VTX_COUNT);
        check("gvtx_v0", v0 == 0, v0, 0);
        check("gvtx_bytes_is_n_x_walker_vtx", nbyte == n * sizeof(struct walker_vtx),
              nbyte, (long long) (n * sizeof(struct walker_vtx)));
        check("gvtx_bytes_within_reservation", nbyte <= reserved_vtx, nbyte, reserved_vtx);
        if (w1 == (uintptr_t) vtxbase && n == VTX_COUNT) {
            const u8 *src = (const u8 *) w1;
            int k;
            for (k = 0; k < (int) sizeof wv; k++) ((u8 *) wv)[k] = src[k];
        }
    }
    check("gvtx_commands", vtxcmds == 1, vtxcmds, 1);

    /* the walker's view, slot by slot */
    slot_bad = 0;
    first_bad = -1;
    for (i = 0; i < VTX_COUNT; i++) {
        int row = i / 4, col = i % 4;
        int ex = (fold(col) - 1) * (ARG6 + 0x23) + ARG3;
        int ey = (0x14A - ARG4) + (fold(row) - 1) * (ARG6 + 0x2a) + ARG6;
        int es = (col & 1) ? 0x1000 : 0;
        int et = (row & 1) ? 0x1000 : 0;
        int okslot = wv[i].x == (short) ex && wv[i].y == (short) ey && wv[i].z == -5 &&
                     wv[i].flag == 0 && wv[i].s == (short) es && wv[i].t == (short) et &&
                     wv[i].r == wv[i].g && wv[i].g == wv[i].b;
        printf("slot %2d x=%d y=%d z=%d flag=%u s=%d t=%d rgba=%u,%u,%u,%u %s\n", i,
               wv[i].x, wv[i].y, wv[i].z, wv[i].flag, wv[i].s, wv[i].t,
               wv[i].r, wv[i].g, wv[i].b, wv[i].a, okslot ? "ok" : "MISMATCH");
        if (!okslot) { slot_bad++; if (first_bad < 0) first_bad = i; }
    }
    check("walker_slots_intended", slot_bad == 0, VTX_COUNT - slot_bad, VTX_COUNT);
    printf("info first_bad_slot     %d\n", first_bad);

    printf("vtxbytes ");
    for (i = 0; i < VTX_COUNT * 16; i++) printf("%02x", vtxbase[i]);
    printf("\n");

    printf("summary ok=%d fail=%d\n", g_ok, g_fail);
    return g_fail == 0 ? 0 : 1;
}
