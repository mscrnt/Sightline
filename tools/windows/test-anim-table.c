/* Animation-table addresses, checked on the game's OWN compiled objects with
 * the animation table, the player records and the character records in
 * memory committed ABOVE 4 GB on Win64 (tools/windows/test-anim-table.ps1
 * links build\win64's or build\win32's src_game_initanitable.o,
 * src_game_initBondDATAdefaults.o, src_game_bondview2.o and segments.o).
 *
 * The table is built by the game's own alloc_load_expand_ani_table in the
 * test heap from a synthetic animation segment: zero headers (every offset
 * in them is 0, so every decode stays inside the table), with a frame count
 * of FRAMES at the offsets the scenarios use. Win64 keeps the table in
 * cartridge byte order and decodes headers on demand (sl_anim_from_offset),
 * so the count is written big-endian there; the x86 loader's byte-swap
 * helpers live in the platform layer (not linked), so on x86 it is written
 * in host order, the state the swap would leave.
 *
 *   loader    alloc_load_expand_ani_table: the table lies in the heap; on
 *             Win64 a decoded record's bit descriptors and bit stream point
 *             into it and sl_anim_resolve maps a table address to the
 *             record; on x86 the header's +8/+0x10 offsets were relocated by
 *             the table base (7F000A00).
 *   bondhead  sets_a_bunch_of_BONDdata_values_to_default: both Bond move
 *             animations reach the motion reader (sub_GAME_7F06D2E4) as the
 *             table's own animation, and the head model is given the idle
 *             animation, then setup entry 0's, at the table's whole address.
 *   mpdeath   playerTick, remote player dead: the body is given death
 *             animation 0 at the table's whole address, and the player
 *             record keeps that address as its current animation.
 *   mpfire    playerTick, firing group with no animation of its own: the
 *             body is given the animation the firing table's anim union
 *             holds (here a record above 4 GB).
 *   mpoffset  playerTick, firing group with its own animation offset: the
 *             body is given table + that offset.
 * playerTick's animation block runs when get_debug_render_raster() is set
 * (otherwise remote bodies return through chrTick before it); the test sets
 * it. One scenario per process: the .ps1 runs each, so a pre-change object
 * that faults on a truncated address fails its scenario instead of the run.
 * No game data is read. */
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* the game (declared here, so the same program drives pre-change objects) */
void alloc_load_expand_ani_table(void);
void sets_a_bunch_of_BONDdata_values_to_default(void);
int32_t playerTick(void *prop);
extern uint8_t *ptr_animation_table;
extern char _animation_dataSegmentRomStart[], _animation_dataSegmentStart[], _animation_dataSegmentEnd[];
extern char ANIM_DATA_idle[], ANIM_DATA_bond_eye_walk[], ANIM_DATA_bond_eye_fire[];
#if UINTPTR_MAX > 0xffffffffu
void *sl_anim_from_offset(uintptr_t offset);
void *sl_anim_resolve(const void *pointer);
#endif
/* the fixture (test-anim-table-fixture.c, built with the game's headers) */
void *fx_players(void *(*alloc)(unsigned int bytes));
void fx_bonddead(int dead);
intptr_t fx_cur_anim(void);
void *fx_head_model(void);
void *fx_body_model(void);
void fx_deaths(unsigned int off0, unsigned int off1);
void *fx_firing(void *(*alloc)(unsigned int bytes), int group, int sub, void *resolved, unsigned int anim_off);
void fx_bond_moves(unsigned int off0, unsigned int off1);
unsigned int fx_anim_frames(void *anim);
void *fx_anim_bits(void *anim, int stream);

#define HEAP_BYTES  (32u << 20)
#define FRAMES      100
#define GROUP       2       /* playerTick: no weapon in either hand */
#define SUB         5       /* playerTick: playerGetCrouchPos() == 1 */

static uint8_t *g_heap, *g_bump, *g_table;
static uint32_t g_table_len;
static int g_fail, g_checks;
static unsigned int g_off[3];   /* idle, eye walk, eye fire: offsets the scenarios use */

static void ck(int cond, const char *what)
{
    g_checks++;
    if (!cond) g_fail++;
    printf("  %s  %s\n", cond ? "ok  " : "FAIL", what);
}

static int done(void)
{
    printf("anim table: %d checks, %d failed\n", g_checks, g_fail);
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

/* ---- what the platform layer and the objects not linked would supply ---- */
#define MAX_CALLS 8
static struct { void *model; uintptr_t anim; } g_set[MAX_CALLS];
static int g_sets;
static uintptr_t g_motion[MAX_CALLS];
static int g_motions;

uintptr_t osVirtualToPhysical(void *a) { return (uintptr_t) a; }   /* shim: identity */
void *mempAllocBytesInBank(uint32_t bytes, uint8_t bank) { (void) bank; return bump(bytes); }
void *dynAllocate(int32_t bytes) { return bump((unsigned int) bytes); }
uint32_t randomGetNext(void) { return 0; }
int32_t getPlayerPointerIndex(void *prop) { (void) prop; return 1; }
int32_t get_player_position_in_shuffled(int32_t n) { (void) n; return 0; }
int32_t get_debug_render_raster(void) { return 1; }
int32_t getPlayerCount(void) { return 2; }
int32_t get_cur_playernum(void) { return 0; }
void *chrGetEquippedWeaponProp(void *chr, int32_t hand) { (void) chr; (void) hand; return NULL; }
int32_t playerGetCrouchPos(int32_t index) { (void) index; return 1; }

void romCopy(void *dst, void *src, uint32_t len)
{
    uint8_t *d = dst;
    int i;
    if ((uintptr_t) src != (uintptr_t) _animation_dataSegmentRomStart) {
        printf("FAIL  romCopy of a ROM range the test does not provide (%p)\n", src);
        exit(2);
    }
    memset(d, 0, len);
    for (i = 0; i < 3; i++) {
#if UINTPTR_MAX > 0xffffffffu
        d[g_off[i] + 4] = (uint8_t) (FRAMES >> 8);
        d[g_off[i] + 5] = (uint8_t) FRAMES;
#else
        d[g_off[i] + 4] = (uint8_t) FRAMES;
        d[g_off[i] + 5] = (uint8_t) (FRAMES >> 8);
#endif
    }
}

void modelSetAnimation(void *model, void *anim, int32_t flip, float startframe, float speed, float merge)
{
    (void) flip; (void) startframe; (void) speed; (void) merge;
    if (g_sets < MAX_CALLS) {
        g_set[g_sets].model = model;
        g_set[g_sets].anim = (uintptr_t) anim;
    }
    g_sets++;
}

/* model.c's motion reader: sub_GAME_7F0062C0 hands it the animation */
void sub_GAME_7F06D2E4(int32_t a0, int32_t a1, void *skeleton, void *anim, int32_t frame, int16_t *out)
{
    (void) a0; (void) a1; (void) skeleton; (void) frame;
    out[0] = out[1] = out[2] = 0;
    if (g_motions < MAX_CALLS) g_motion[g_motions] = (uintptr_t) anim;
    g_motions++;
}

static uint8_t *alloc_high(void)
{
    uint8_t *h = NULL;
#if UINTPTR_MAX > 0xffffffffu
    size_t i;
    for (i = 0; i < 64 && h == NULL; i++)
        h = (uint8_t *) VirtualAlloc((void *) (uintptr_t) (0x700000000ull + i * 0x10000000ull),
                                     HEAP_BYTES, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE);
#else
    h = (uint8_t *) VirtualAlloc(NULL, HEAP_BYTES, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE);
#endif
    return h;
}

/* what a game path should hand on for table offset `off`: the table entry
 * (modelSetAnimation resolves it natively) */
static uintptr_t entry(unsigned int off) { return (uintptr_t) (g_table + off); }

/* what the motion reader should get: Win64 decodes the entry first */
static uintptr_t decoded(unsigned int off)
{
#if UINTPTR_MAX > 0xffffffffu
    return (uintptr_t) sl_anim_from_offset(off);
#else
    return entry(off);
#endif
}

/* ---- scenarios ---- */
static int scen_loader(void)
{
    char line[240];
    int i, ok = 1;
    for (i = 0; i < 3; i++) {
        void *rec = (void *) decoded(g_off[i]);
#if UINTPTR_MAX > 0xffffffffu
        uint8_t *bits = fx_anim_bits(rec, 0), *stream = fx_anim_bits(rec, 1);
        if (bits < g_table || bits >= g_table + g_table_len || stream < g_table || stream >= g_table + g_table_len) ok = 0;
        if ((uintptr_t) sl_anim_resolve(g_table + g_off[i]) != (uintptr_t) rec) ok = 0;
#else
        /* 7F000A00: base added to +8 and +0x10 of an expanded entry */
        if ((uintptr_t) fx_anim_bits(rec, 0) != (uintptr_t) g_table || (uintptr_t) fx_anim_bits(rec, 1) != (uintptr_t) g_table) ok = 0;
#endif
        if (fx_anim_frames(rec) != FRAMES) ok = 0;
    }
    snprintf(line, sizeof line, "alloc_load_expand_ani_table: the table at %p; 3 animations decode to their own frame count and point into it", (void *) g_table);
    ck(ok, line);
    return done();
}

static int scen_bondhead(void)
{
    char line[240];
    (void) fx_players(bump);        /* g_CurrentPlayer: the record whose head model is set up */
    fx_bond_moves(g_off[1], g_off[2]);
    sets_a_bunch_of_BONDdata_values_to_default();
    snprintf(line, sizeof line, "the motion reader gets both move animations as the table's own (%p, %p; got %p, %p)",
             (void *) decoded(g_off[1]), (void *) decoded(g_off[2]),
             g_motions > 0 ? (void *) g_motion[0] : NULL, g_motions > 1 ? (void *) g_motion[1] : NULL);
    ck(g_motions == 2 && g_motion[0] == decoded(g_off[1]) && g_motion[1] == decoded(g_off[2]), line);
    snprintf(line, sizeof line, "the head model gets idle %p, then move 0 %p (got %p, %p)",
             (void *) entry(g_off[0]), (void *) entry(g_off[1]),
             g_sets > 0 ? (void *) g_set[0].anim : NULL, g_sets > 1 ? (void *) g_set[1].anim : NULL);
    ck(g_sets == 2 && g_set[0].model == fx_head_model() && g_set[1].model == fx_head_model()
       && g_set[0].anim == entry(g_off[0]) && g_set[1].anim == entry(g_off[1]), line);
    return done();
}

static int scen_mp(int which)
{
    static const char *names[] = { "mpdeath", "mpfire", "mpoffset" };
    char line[240];
    void *prop = fx_players(bump);
    uintptr_t want;
    if (which == 0) {
        fx_deaths(g_off[1], g_off[2]);
        fx_bonddead(1);
        want = entry(g_off[1]);
    } else if (which == 1) {
        void *record = bump(64);     /* a resolved animation record above 4 GB */
        fx_firing(bump, GROUP, SUB, record, 0);
        want = (uintptr_t) record;
    } else {
        fx_firing(bump, GROUP, SUB, NULL, g_off[2]);
        want = entry(g_off[2]);
    }
    playerTick(prop);
    snprintf(line, sizeof line, "%s: playerTick gives the body %p (got %p)", names[which], (void *) want,
             g_sets ? (void *) g_set[0].anim : NULL);
    ck(g_sets == 1 && g_set[0].model == fx_body_model() && g_set[0].anim == want, line);
    snprintf(line, sizeof line, "%s: the player record's current animation is that whole address (got %p)",
             names[which], (void *) fx_cur_anim());
    ck((uintptr_t) fx_cur_anim() == want, line);
    return done();
}

/* a fault is reported with the instruction and the address it touched (a
 * truncated pointer shows as an address below 4 GB), then ends the process
 * with the exception code */
static LONG WINAPI on_fault(EXCEPTION_POINTERS *e)
{
    EXCEPTION_RECORD *r = e->ExceptionRecord;
    printf("FAIL  exception 0x%08lX at %p", (unsigned long) r->ExceptionCode, r->ExceptionAddress);
    if (r->ExceptionCode == EXCEPTION_ACCESS_VIOLATION && r->NumberParameters >= 2)
        printf(" (%s %p)", r->ExceptionInformation[0] ? "writing" : "reading", (void *) r->ExceptionInformation[1]);
    printf("\n");
    fflush(stdout);
    TerminateProcess(GetCurrentProcess(), (UINT) r->ExceptionCode);
    return EXCEPTION_EXECUTE_HANDLER;
}

int main(int argc, char **argv)
{
    const char *s = argc > 1 ? argv[1] : "";
    setvbuf(stdout, NULL, _IONBF, 0);
    SetUnhandledExceptionFilter(on_fault);
    g_heap = alloc_high();
    if (g_heap == NULL) { printf("FAIL  could not commit the test heap\n"); return 2; }
    g_bump = g_heap;
    /* a non-zero low half, so a truncated copy of an address is a distinct
     * value rather than 0 */
    (void) bump(0x12340);
    g_off[0] = (unsigned int) (uintptr_t) ANIM_DATA_idle;
    g_off[1] = (unsigned int) (uintptr_t) ANIM_DATA_bond_eye_walk;
    g_off[2] = (unsigned int) (uintptr_t) ANIM_DATA_bond_eye_fire;
    g_table_len = (uint32_t) (_animation_dataSegmentEnd - _animation_dataSegmentStart);
    alloc_load_expand_ani_table();          /* the game's loader, into the test heap */
    g_table = ptr_animation_table;
    printf("  [%s] animation table at %p (0x%x bytes)\n", s, (void *) g_table, g_table_len);
#if UINTPTR_MAX > 0xffffffffu
    ck((uintptr_t) g_table > 0xffffffffu, "the animation table lies above 4 GB");
#endif
    if (!strcmp(s, "loader")) return scen_loader();
    if (!strcmp(s, "bondhead")) return scen_bondhead();
    if (!strcmp(s, "mpdeath")) return scen_mp(0);
    if (!strcmp(s, "mpfire")) return scen_mp(1);
    if (!strcmp(s, "mpoffset")) return scen_mp(2);
    printf("FAIL  unknown scenario '%s'\n", s);
    return 2;
}
