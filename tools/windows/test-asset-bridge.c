/* The character / rigid-prop / view-model asset bridge, checked on the
 * game's OWN compiled objects (tools/windows/test-asset-bridge.ps1 links
 * build\win64's or build\win32's src_native_sl_chr_asset.o and
 * src_native_sl_vm_asset.o, with only their static rings renamed and
 * made global by objcopy - the code is byte for byte the game's).
 *
 * What is proven: a record emitted through sl_asset_bridge_emit - the one
 * writer the three seams use - comes back out of the display-list slot,
 * read the way the Win64 renderer reads a native command (sl_gfx_dl.c: w0 is
 * the low word of slot[0], the operand is the WHOLE slot[1]), as exactly the
 * record's address, and the seam's own validator accepts it. Linked -no-pie
 * like the game, the Win64 rings sit above 4 GB, so this is the condition the
 * game meets, not an imitation of it. The 32-bit value the defect stored is
 * checked to be refused, so the test would have caught the defect.
 *
 * Nothing is drawn, no file is touched and the game is not started. */
#include <stdint.h>
#include <stdio.h>
#include "../../src/sl_chr_asset.h"

extern struct sl_chr_draw sl_test_chr_ring[];
extern struct sl_vm_draw sl_test_vm_ring[];

static int g_fail, g_checks;
static void ck(int cond, const char *what)
{
    g_checks++;
    if (!cond) g_fail++;
    printf("  %s  %s\n", cond ? "ok  " : "FAIL", what);
}

/* One native display-list command: two pointer-wide words, as Gwords is. */
typedef struct { uintptr_t w0, w1; } slot_t;

static void bridge(const char *name, unsigned magic_w0, void *record,
                   int (*ok)(const void *))
{
    slot_t slot = { 0, 0 };
    unsigned w0;
    uintptr_t operand;
    char what[160];

    sl_asset_bridge_emit(&slot, magic_w0, record);
    /* the renderer's read of a native command */
    w0 = (unsigned int) ((const uintptr_t *) &slot)[0];
    operand = ((const uintptr_t *) &slot)[1];

    printf("  %s record at %p\n", name, record);
    snprintf(what, sizeof what, "%s: w0 is the bridge's magic word", name);
    ck(w0 == magic_w0, what);
    snprintf(what, sizeof what, "%s: the operand is the record's full address", name);
    ck(operand == (uintptr_t) record, what);
    snprintf(what, sizeof what, "%s: the seam's validator accepts the emitted operand", name);
    ck(ok((const void *) operand) == 1, what);
#if UINTPTR_MAX > 0xffffffffu
    snprintf(what, sizeof what, "%s: the ring is above 4 GB here, as in the game", name);
    ck((uintptr_t) record > 0xffffffffu, what);
    snprintf(what, sizeof what, "%s: the old 32-bit store's value is refused (the defect)", name);
    ck(ok((const void *) (uintptr_t) (uint32_t) (uintptr_t) record) == 0, what);
#endif
}

int main(void)
{
    struct sl_chr_draw *c = &sl_test_chr_ring[3];
    struct sl_vm_draw *v = &sl_test_vm_ring[2];

    c->magic = SL_CHR_DRAW_MAGIC;
    v->magic = SL_VM_DRAW_MAGIC;
    bridge("character/prop", SL_CHR_DL_W0, c, sl_chr_draw_ok);
    bridge("view-model", SL_VM_DL_W0, v, sl_vm_draw_ok);
    printf("asset bridge: %d checks, %d failed\n", g_checks, g_fail);
    return g_fail ? 1 : 0;
}
