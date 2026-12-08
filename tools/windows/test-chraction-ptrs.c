/* chraction.c's held-weapon prop tests and hit-reaction row compares, checked
 * on the game's OWN compiled object (tools/windows/test-chraction-ptrs.ps1
 * links build\win64's or build\win32's src_game_chraction.o and segments.o)
 * with the weapon props in memory committed ABOVE 4 GB on Win64.
 *
 * Two prop addresses: PZ at the base of the committed range, 0x700000000,
 * whose low 32 bits are ZERO - a non-NULL pointer whose low half equals
 * NULL's - and PL further up, with a non-zero low half. A test that reads
 * only the low half of PZ takes it for an empty hand.
 *
 *   walk1596   chrlvInitActAttackWalk, one-handed weapon in the left hand
 *              only: the left side is the firing side (act_attackwalk
 *              .unk48[GUNLEFT]), the animation is flipped, and only the
 *              left prop is read back in the side loop.
 *   walk1618   the same with a two-handed weapon.
 *   roll1737   chrlvInitActAttackRoll, both hands held, the left
 *              WithCheck prop NULL and the right one PZ: the right side
 *              rolls (unk38), unflipped, from D_80030078[7].
 *   roll1745   one-handed weapon in the left hand only: left side,
 *              flipped, D_80030078[6].
 *   roll1752   the same with a two-handed weapon: D_80030078[2].
 *   sound3654  get_sound_at_range, one-handed, left only: flipped.
 *   sound3660  the same with a two-handed weapon.
 *   walk3831   chrlvWalkingAnimationRelated, one-handed, left only: flipped.
 *   walk3837   the same with a two-handed weapon.
 *   hit2300    triggered_on_shot_hit on the left-hand row (9) with a left
 *              weapon (PZ): the flinch comes from the left-arm row (10).
 *              The compared pointers are EQUAL in full.
 *   hit2304    the right-hand row (12) with a right weapon (PZ): the flinch
 *              comes from the right-arm row (13).
 *   controls   the cases the edit must not move: right hand only (PZ) is
 *              unflipped; a left prop at PL is flipped; both or neither
 *              hand held takes the random flip; row 9 without a left
 *              weapon stays row 9; row 12 with only a left weapon stays 12;
 *              rows 10 and 11 (UNEQUAL full pointers) are not remapped.
 *
 * The hit-reaction compares cannot be given unequal pointers with equal low
 * halves: both sides are rows of one 17-row static table, so their low
 * halves differ whenever the rows do. Their width is checked on the x64
 * object's code by the .ps1, not here.
 *
 * One scenario per process: the .ps1 runs each, so a pre-change object that
 * asks for the empty hand fails its scenario instead of the run. No game
 * data is read. */
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* the game (declared here, so the same program drives pre-change objects) */
void chrlvInitActAttackWalk(void *chr, int32_t arg1);
void chrlvInitActAttackRoll(void *chr, int32_t side);
void triggered_on_shot_hit(void *self, void *arg1, float arg2, int32_t req_animation_id, int32_t item);
void get_sound_at_range(void *self, int32_t arg1, int32_t arg2);
void chrlvWalkingAnimationRelated(void *self);
/* the fixture (test-chraction-ptrs-fixture.c, built with the game's headers) */
void fx_hit_table(void);
void *fx_hit_row(int i);
void *fx_chr(void *(*alloc)(unsigned int bytes));
unsigned int fx_prop_bytes(void);
void *fx_weapon_prop(void *at, void *(*alloc)(unsigned int bytes));
int fx_actiontype(void *c);
int fx_walk_side(void *c, int i);
int fx_roll_side(void *c, int i);
int fx_walk_anim(void *c);
int fx_roll_anim(void *c);

#define GUNRIGHT    0
#define GUNLEFT     1
#define HEAP_BASE   ((uintptr_t) 0x700000000ull)
#define HEAP_BYTES  (8u << 20)

static uint8_t *g_heap, *g_bump;
static int g_fail, g_checks;

static void ck(int cond, const char *what)
{
    g_checks++;
    if (!cond) g_fail++;
    printf("  %s  %s\n", cond ? "ok  " : "FAIL", what);
}

static int done(void)
{
    printf("chraction ptrs: %d checks, %d failed\n", g_checks, g_fail);
    return g_fail ? 1 : 0;
}

static void *bump(unsigned int bytes)
{
    uint8_t *p = g_bump;
    g_bump += (bytes + 0xF) & ~0xFu;
    if (g_bump > g_heap + HEAP_BYTES) { printf("FAIL  test heap exhausted\n"); exit(2); }
    memset(p, 0, bytes);
    return p;
}

/* ---- what the objects not linked would supply ---- */
static void *g_hand[2], *g_check[2];
static int g_asks, g_one_handed, g_strict;
static struct { uintptr_t anim; int32_t flip; int merge; } g_set[8];
static int g_sets;

void *chrGetEquippedWeaponProp(void *chr, int32_t hand)
{
    (void) chr;
    if (hand != GUNLEFT && hand != GUNRIGHT) { printf("FAIL  hand %d\n", (int) hand); exit(2); }
    /* in the attack inits (g_strict) the first two calls fetch both hands; a
     * later call reads the prop it returns (->chr), so asking then for an
     * EMPTY hand is the NULL dereference the cartridge code would make.
     * Elsewhere (chrSetFiring, via chrStopFiring) an empty hand is asked
     * for and checked, so the rule is not applied there */
    if (++g_asks > 2 && g_strict && g_hand[hand] == NULL) {
        printf("FAIL  read back the empty %s hand (a prop taken for NULL)\n", hand == GUNLEFT ? "left" : "right");
        fflush(stdout);
        exit(3);
    }
    return g_hand[hand];
}
void *chrGetEquippedWeaponPropWithCheck(void *chr, int32_t hand) { (void) chr; return g_check[hand]; }
uint32_t bondwalkItemCheckBitflags(int32_t item, uint32_t mask) { (void) item; (void) mask; return (uint32_t) g_one_handed; }
int8_t bondwalkItemGetAutomaticFiringRate(int32_t item) { (void) item; return 0; }
uint32_t randomGetNext(void) { return 0; }
int32_t getPlayerCount(void) { return 1; }
float get_007_reaction_speed(void) { return 0.0f; }
void modelSetAnimEndFrame(void *model, float f) { (void) model; (void) f; }

static void record(void *anim, int32_t flip, int merge)
{
    if (g_sets < 8) { g_set[g_sets].anim = (uintptr_t) anim; g_set[g_sets].flip = flip; g_set[g_sets].merge = merge; }
    g_sets++;
}
void modelSetAnimation(void *model, void *anim, int32_t flip, float start, float speed, float merge)
{
    (void) model; (void) start; (void) speed; (void) merge;
    record(anim, flip, 0);
}
void modelSetAnimationWithMerge(void *model, void *anim, int32_t flip, float start, float speed, float timemerge, int32_t domerge)
{
    (void) model; (void) start; (void) speed; (void) timemerge; (void) domerge;
    record(anim, flip, 1);
}

static LONG WINAPI crashed(EXCEPTION_POINTERS *e)
{
    printf("FAIL  exception 0x%08lx at %p\n", e->ExceptionRecord->ExceptionCode, e->ExceptionRecord->ExceptionAddress);
    fflush(stdout);
    ExitProcess(4);
    return EXCEPTION_EXECUTE_HANDLER;
}

static void *PZ, *PL, *PL2;

static void *setup(void *left, void *right, void *check_left, void *check_right, int one_handed)
{
    g_hand[GUNLEFT] = left; g_hand[GUNRIGHT] = right;
    g_check[GUNLEFT] = check_left; g_check[GUNRIGHT] = check_right;
    g_one_handed = one_handed;
    g_asks = 0; g_sets = 0; g_strict = 0;
    memset(g_set, 0, sizeof(g_set));
    return fx_chr(bump);
}

static void one_flip(int32_t want, const char *what)
{
    char line[160];
    snprintf(line, sizeof line, "%s: one animation, flip %d (got %d calls, flip %d)", what,
             (int) want, g_sets, (int) g_set[0].flip);
    ck(g_sets == 1 && g_set[0].flip == want && !g_set[0].merge, line);
}

static void attackwalk(int one_handed, int want_anim, const char *what)
{
    char line[160];
    void *c = setup(PZ, NULL, NULL, NULL, one_handed);
    g_strict = 1;
    chrlvInitActAttackWalk(c, 0);
    one_flip(1, what);
    snprintf(line, sizeof line, "%s: left side fires (unk48 left %d right %d), entry %d of D_80030660 (got %d)",
             what, fx_walk_side(c, GUNLEFT), fx_walk_side(c, GUNRIGHT), want_anim, fx_walk_anim(c));
    ck(fx_walk_side(c, GUNLEFT) == 1 && fx_walk_side(c, GUNRIGHT) == 0 && fx_walk_anim(c) == want_anim, line);
}

static void attackroll(void *l, void *r, void *cl, void *cr, int one_handed, int want_left, int want_anim, const char *what)
{
    char line[200];
    void *c = setup(l, r, cl, cr, one_handed);
    g_strict = 1;
    chrlvInitActAttackRoll(c, GUNRIGHT);
    one_flip(want_left, what);
    snprintf(line, sizeof line, "%s: %s side rolls (unk38 left %d right %d), entry %d of D_80030078 (got %d)",
             what, want_left ? "left" : "right", fx_roll_side(c, GUNLEFT), fx_roll_side(c, GUNRIGHT),
             want_anim, fx_roll_anim(c));
    ck(fx_roll_side(c, GUNLEFT) == want_left && fx_roll_side(c, GUNRIGHT) == !want_left && fx_roll_anim(c) == want_anim, line);
}

static void hit(void *l, void *r, int row, int want_row, const char *what)
{
    char line[200];
    float dir[3] = { 0.0f, 0.0f, 1.0f };
    void *c = setup(l, r, NULL, NULL, 0);
    triggered_on_shot_hit(c, dir, 0.0f, row, 0);
    snprintf(line, sizeof line, "%s: row %d flinches from row %d (got %d calls, anim marker %llu)",
             what, row, want_row, g_sets, (unsigned long long) g_set[0].anim);
    ck(g_sets == 1 && g_set[0].merge && g_set[0].anim == (uintptr_t) (want_row + 1), line);
}

int main(int argc, char **argv)
{
    const char *s;
    SetUnhandledExceptionFilter(crashed);
    SetErrorMode(SEM_FAILCRITICALERRORS | SEM_NOGPFAULTERRORBOX);
    setvbuf(stdout, NULL, _IONBF, 0);
    if (argc != 2) { printf("usage: test-chraction-ptrs <scenario>\n"); return 2; }
    s = argv[1];

#if UINTPTR_MAX > 0xffffffffu
    g_heap = VirtualAlloc((void *) HEAP_BASE, HEAP_BYTES, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE);
    if (g_heap != (uint8_t *) HEAP_BASE) { printf("FAIL  could not commit the test heap at 0x%llx\n", (unsigned long long) HEAP_BASE); return 2; }
#else
    g_heap = VirtualAlloc(NULL, HEAP_BYTES, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE);
    if (g_heap == NULL) { printf("FAIL  could not commit the test heap\n"); return 2; }
#endif
    /* PZ takes the base itself; everything else comes after it */
    g_bump = g_heap + 0x12340;
    PZ = fx_weapon_prop(g_heap, bump);
    PL = fx_weapon_prop(bump(fx_prop_bytes()), bump);
    PL2 = fx_weapon_prop(bump(fx_prop_bytes()), bump);
    fx_hit_table();
    printf("%s: PZ %p (low half 0x%08x), PL %p, hit row 9 %p\n", s, PZ, (unsigned) (uintptr_t) PZ, PL, fx_hit_row(9));
#if UINTPTR_MAX > 0xffffffffu
    ck((uintptr_t) PZ > 0xffffffffu && ((uintptr_t) PZ & 0xffffffffu) == 0, "PZ is above 4 GB with a zero low half");
    ck((uintptr_t) PL > 0xffffffffu && ((uintptr_t) PL & 0xffffffffu) != 0, "PL is above 4 GB with a non-zero low half");
#endif

    if (!strcmp(s, "walk1596")) attackwalk(1, 2, "attackwalk one-handed, left PZ");
    else if (!strcmp(s, "walk1618")) attackwalk(0, 0, "attackwalk two-handed, left PZ");
    else if (!strcmp(s, "roll1737")) attackroll(PL, PL2, NULL, PZ, 0, 0, 7, "attackroll both held, WithCheck left NULL right PZ");
    else if (!strcmp(s, "roll1745")) attackroll(PZ, NULL, NULL, NULL, 1, 1, 6, "attackroll one-handed, left PZ");
    else if (!strcmp(s, "roll1752")) attackroll(PZ, NULL, NULL, NULL, 0, 1, 2, "attackroll two-handed, left PZ");
    else if (!strcmp(s, "sound3654")) { get_sound_at_range(setup(PZ, NULL, NULL, NULL, 1), 0, 1); one_flip(1, "get_sound_at_range one-handed, left PZ"); }
    else if (!strcmp(s, "sound3660")) { get_sound_at_range(setup(PZ, NULL, NULL, NULL, 0), 0, 1); one_flip(1, "get_sound_at_range two-handed, left PZ"); }
    else if (!strcmp(s, "walk3831")) { chrlvWalkingAnimationRelated(setup(PZ, NULL, NULL, NULL, 1)); one_flip(1, "chrlvWalkingAnimationRelated one-handed, left PZ"); }
    else if (!strcmp(s, "walk3837")) { chrlvWalkingAnimationRelated(setup(PZ, NULL, NULL, NULL, 0)); one_flip(1, "chrlvWalkingAnimationRelated two-handed, left PZ"); }
    else if (!strcmp(s, "hit2300")) {
#if UINTPTR_MAX > 0xffffffffu
        ck((uintptr_t) fx_hit_row(9) > 0xffffffffu, "the hit-reaction rows lie above 4 GB (in the image)");
#endif
        hit(PZ, NULL, 9, 10, "left-hand hit, left weapon PZ");
    }
    else if (!strcmp(s, "hit2304")) hit(NULL, PZ, 12, 13, "right-hand hit, right weapon PZ");
    else if (!strcmp(s, "controls")) {
        void *c;
        c = setup(NULL, PZ, NULL, NULL, 1);
        g_strict = 1;
        chrlvInitActAttackWalk(c, 0);
        one_flip(0, "attackwalk one-handed, right PZ only");
        ck(fx_walk_side(c, GUNRIGHT) == 1 && fx_walk_side(c, GUNLEFT) == 0, "attackwalk right PZ only: right side fires");
        c = setup(PL, NULL, NULL, NULL, 1);
        g_strict = 1;
        chrlvInitActAttackWalk(c, 0);
        one_flip(1, "attackwalk one-handed, left PL");
        attackroll(NULL, PZ, NULL, NULL, 1, 0, 7, "attackroll one-handed, right PZ only");
        get_sound_at_range(setup(PZ, PL, NULL, NULL, 1), 0, 1);
        one_flip(0, "get_sound_at_range both held: random flip (0)");
        chrlvWalkingAnimationRelated(setup(NULL, NULL, NULL, NULL, 0));
        one_flip(0, "chrlvWalkingAnimationRelated neither held: random flip (0)");
        chrlvWalkingAnimationRelated(setup(NULL, PZ, NULL, NULL, 0));
        one_flip(0, "chrlvWalkingAnimationRelated right PZ only");
        hit(NULL, NULL, 9, 9, "left-hand hit, no left weapon");
        hit(PZ, NULL, 12, 12, "right-hand hit, left weapon only");
        hit(PZ, PZ, 10, 10, "left-arm hit (unequal to row 9), both held");
        hit(PZ, PZ, 11, 11, "left-shoulder hit (unequal to rows 9 and 12), both held");
    }
    else { printf("unknown scenario %s\n", s); return 2; }
    return done();
}
