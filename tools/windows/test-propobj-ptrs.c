/* BulletHit.unk44 carried at host width, checked on the game's OWN compiled
 * object (tools/windows/test-propobj-ptrs.ps1 links build\win64's or
 * build\win32's src_game_chrprop.o and segments.o) with the display-list nodes
 * committed ABOVE 4 GB on Win64.
 *
 * THE FIELD. BulletHit.unk44 (bondtypes.h:1692) is a `struct ModelNode *`. It
 * is written only by chrprop.c:1374, from chrpropAddBulletHit's parameter, and
 * read only by propobj.c:10151 and :10175, which compare it against
 * `obj->model->obj->Switches[3]` (the door) and `Switches[1]` (the CCTV's
 * glass) at full pointer width. The producers are propobj.c:9959 and
 * chr.c:3499, which pass the node the hit scan found.
 *
 * THE ARENAS. ZN sits at the base of the first committed range, 0x700000000,
 * so its low 32 bits are ZERO - a non-NULL node whose low half equals NULL's.
 * AN and BN sit at the same offset in two ranges 4 GB apart, 0x700000000 and
 * 0x800000000, so they are DIFFERENT nodes with IDENTICAL low halves: a field
 * that keeps only 32 bits cannot tell them apart, and the CCTV glass path
 * would fire for a node that was not hit. LN has a non-zero low half.
 *
 * Scenarios:
 *   carry      ZN is stored and read back whole, matches itself, and does not
 *              match AN (which shares its low half).
 *   alias      AN is stored; a compare against BN must be false.
 *   lowhalf    LN, the ordinary case, round-trips.
 *   controls   what the width must not move: a NULL node stays NULL, the
 *              other eight recorded fields are the ones passed, and a second
 *              hit lands in the next free slot.
 *
 * One scenario per process: the .ps1 runs each, so an object that truncates
 * fails its scenario rather than the run. No game data is read or written. */
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* the fixture (test-propobj-ptrs-fixture.c, built with the game's headers) */
unsigned int fx_shotdata_bytes(void);
unsigned int fx_node_bytes(void);
unsigned int fx_hit_slots(void);
void *fx_shotdata(void *at);
void *fx_node(void *at);
void fx_add_hit(void *shot, void *prop, float dist, int32_t hitpart, void *node,
                int32_t room, void *node_in, void *model);
void *fx_hit_unk44(void *shot, int32_t i);
void *fx_hit_node(void *shot, int32_t i);
void *fx_hit_prop(void *shot, int32_t i);
void *fx_hit_model(void *shot, int32_t i);
int32_t fx_hit_room(void *shot, int32_t i);
float fx_hit_dist(void *shot, int32_t i);
int32_t fx_hit_part(void *shot, int32_t i);
int32_t fx_consumer_eq(void *shot, int32_t i, void *switchnode);

#define LOW_BASE    ((uintptr_t) 0x700000000ull)
#define HIGH_BASE   ((uintptr_t) 0x800000000ull)
#define ARENA_BYTES (1u << 20)
#define NODE_OFF    0x2240u

static uint8_t *g_low, *g_high, *g_bump;
static int g_fail, g_checks;

static void ck(int cond, const char *what)
{
    g_checks++;
    if (!cond) g_fail++;
    printf("  %s  %s\n", cond ? "ok  " : "FAIL", what);
}

static int done(void)
{
    printf("propobj ptrs: %d checks, %d failed\n", g_checks, g_fail);
    return g_fail ? 1 : 0;
}

static void *bump(unsigned int bytes)
{
    uint8_t *p = g_bump;
    g_bump += (bytes + 0xFu) & ~0xFu;
    if (g_bump > g_low + ARENA_BYTES) { printf("FAIL  test arena exhausted\n"); exit(2); }
    memset(p, 0, bytes);
    return p;
}

static LONG WINAPI crashed(EXCEPTION_POINTERS *e)
{
    printf("FAIL  exception 0x%08lx at %p\n", e->ExceptionRecord->ExceptionCode,
           e->ExceptionRecord->ExceptionAddress);
    fflush(stdout);
    ExitProcess(4);
    return EXCEPTION_EXECUTE_HANDLER;
}

/* store one hit whose node is `n`, then report the field as stored */
static void *stored(void *n)
{
    void *shot = fx_shotdata(bump(fx_shotdata_bytes()));
    fx_add_hit(shot, bump(16), 1.0f, 3, bump(fx_node_bytes()), 7, n, bump(16));
    return fx_hit_unk44(shot, 0);
}

int main(int argc, char **argv)
{
    const char *s;
    void *ZN, *LN, *AN, *BN = NULL;
    void *shot, *prop, *node, *model;

    SetUnhandledExceptionFilter(crashed);
    SetErrorMode(SEM_FAILCRITICALERRORS | SEM_NOGPFAULTERRORBOX);
    setvbuf(stdout, NULL, _IONBF, 0);
    if (argc != 2) { printf("usage: test-propobj-ptrs <scenario>\n"); return 2; }
    s = argv[1];

#if UINTPTR_MAX > 0xffffffffu
    g_low = VirtualAlloc((void *) LOW_BASE, ARENA_BYTES, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE);
    if (g_low != (uint8_t *) LOW_BASE) {
        printf("FAIL  could not commit the test arena at 0x%llx\n", (unsigned long long) LOW_BASE);
        return 2;
    }
    g_high = VirtualAlloc((void *) HIGH_BASE, ARENA_BYTES, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE);
    if (g_high != (uint8_t *) HIGH_BASE) {
        printf("FAIL  could not commit the second arena at 0x%llx\n", (unsigned long long) HIGH_BASE);
        return 2;
    }
#else
    g_low = VirtualAlloc(NULL, ARENA_BYTES, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE);
    g_high = VirtualAlloc(NULL, ARENA_BYTES, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE);
    if (g_low == NULL || g_high == NULL) { printf("FAIL  could not commit the test arenas\n"); return 2; }
#endif

    /* ZN takes the arena base itself; the bump allocator starts past it */
    ZN = fx_node(g_low);
    g_bump = g_low + 0x10000;
    AN = fx_node(g_low + NODE_OFF);
    BN = fx_node(g_high + NODE_OFF);
    LN = fx_node(bump(fx_node_bytes()));

    printf("%s: ZN %p, LN %p, AN %p, BN %p, %u hit slots\n", s, ZN, LN, AN, BN, fx_hit_slots());
#if UINTPTR_MAX > 0xffffffffu
    ck((uintptr_t) ZN > 0xffffffffu && ((uintptr_t) ZN & 0xffffffffu) == 0,
       "ZN is above 4 GB with a zero low half");
    ck((uintptr_t) LN > 0xffffffffu && ((uintptr_t) LN & 0xffffffffu) != 0,
       "LN is above 4 GB with a non-zero low half");
    ck(AN != BN && ((uintptr_t) AN & 0xffffffffu) == ((uintptr_t) BN & 0xffffffffu),
       "AN and BN are different nodes with identical low halves");
#endif

    if (!strcmp(s, "carry")) {
        shot = fx_shotdata(bump(fx_shotdata_bytes()));
        fx_add_hit(shot, bump(16), 1.0f, 3, bump(fx_node_bytes()), 7, ZN, bump(16));
        ck(fx_hit_unk44(shot, 0) == ZN, "the whole node address is recorded");
        ck(fx_consumer_eq(shot, 0, ZN) == 1, "the reader's compare matches the node that was hit");
        ck(fx_consumer_eq(shot, 0, AN) == 0, "it does not match AN, which shares ZN's low half");
        ck(fx_consumer_eq(shot, 0, NULL) == 0, "it does not match NULL, whose low half ZN shares");
    }
    else if (!strcmp(s, "alias")) {
        shot = fx_shotdata(bump(fx_shotdata_bytes()));
        fx_add_hit(shot, bump(16), 1.0f, 3, bump(fx_node_bytes()), 7, AN, bump(16));
        ck(fx_hit_unk44(shot, 0) == AN, "the whole node address is recorded");
        ck(fx_consumer_eq(shot, 0, AN) == 1, "the reader's compare matches AN");
        ck(fx_consumer_eq(shot, 0, BN) == 0, "it does not match BN, 4 GB away at the same offset");
    }
    else if (!strcmp(s, "lowhalf")) {
        ck(stored(LN) == LN, "an ordinary node address round-trips");
    }
    else if (!strcmp(s, "controls")) {
        ck(stored(NULL) == NULL, "a NULL node stays NULL");
        shot = fx_shotdata(bump(fx_shotdata_bytes()));
        prop = bump(16);
        node = bump(fx_node_bytes());
        model = bump(16);
        fx_add_hit(shot, prop, 2.5f, 5, node, 11, LN, model);
        ck(fx_hit_prop(shot, 0) == prop, "slot 0 records the prop that was passed");
        ck(fx_hit_node(shot, 0) == node, "slot 0 records the hit node that was passed");
        ck(fx_hit_model(shot, 0) == model, "slot 0 records the model that was passed");
        ck(fx_hit_room(shot, 0) == 11, "slot 0 records the room that was passed");
        ck(fx_hit_part(shot, 0) == 5, "slot 0 records the hit part that was passed");
        ck(fx_hit_dist(shot, 0) == 2.5f, "slot 0 records the distance that was passed");
        ck(fx_hit_unk44(shot, 0) == LN, "slot 0 records the display-list node");
        fx_add_hit(shot, bump(16), 3.5f, 6, bump(fx_node_bytes()), 12, ZN, bump(16));
        ck(fx_hit_unk44(shot, 0) == LN, "a second hit leaves slot 0 alone");
        ck(fx_hit_unk44(shot, 1) == ZN, "the second hit lands in slot 1, whole");
    }
    else { printf("unknown scenario %s\n", s); return 2; }
    return done();
}
