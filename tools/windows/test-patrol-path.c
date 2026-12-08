/* The patrol-path pointer from an AI list's StartPatrol command to the guard's
 * patrol action, checked on the game's OWN compiled objects
 * (tools/windows/test-patrol-path.ps1 links build\win64's or build\win32's
 * src_game_chrai.o, src_game_chraction.o and segments.o) with the stage's
 * patrol-path table in memory committed ABOVE 4 GB on Win64.
 *
 * The chain under test, all of it the game's code: ai() reads the command
 * (AI_StartPatrol, path id byte), pathFindById returns the PathRecord in
 * g_CurrentSetup.patrolpaths, if_actor_able_set_on_path hands it on, and
 * set_actor_on_path walks the path and stores it as the guard's
 * act_patrol.path. The table is placed so that its three records straddle
 * 0x700000000 on Win64:
 *
 *   path0   record at 0x700000000 - sizeof(PathRecord): low half
 *           0xFFFFFFF0, which an s32 sign-extends to a negative address.
 *   path1   record AT 0x700000000: low half ZERO, which an s32 hands on as
 *           NULL (the patrol is silently not started).
 *   path2   record at 0x700000000 + sizeof(PathRecord): low half 0x10.
 *   missing a path id with no record: pathFindById returns NULL and the
 *           guard keeps standing (unchanged behaviour, both builds).
 *
 * Each started patrol must leave the guard in ACT_PATROL with act_patrol.path
 * equal, in full, to the record's address, and the AI list past the yield.
 * On x86 the table is wherever the test heap lands. One scenario per
 * process; a pre-change object that dereferences a truncated record faults
 * and fails its scenario through the exception filter. No game data is
 * read. */
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* the game (declared here, so the same program drives pre-change objects) */
void ai(void *entity, int32_t entity_type);
/* the fixture (test-patrol-path-fixture.c, built with the game's headers) */
void *fx_setup(void *at, void *(*alloc)(unsigned int bytes));
unsigned int fx_path_bytes(void);
unsigned int fx_table_bytes(void);
int fx_prop_type_chr(void);
void *fx_guard(int path_id, void *(*alloc)(unsigned int bytes));
int fx_actiontype(void *c);
int fx_act_patrol(void);
void *fx_patrol_path(void *c);
int fx_aioffset(void *c);

#define SPLIT       ((uintptr_t) 0x700000000ull)
#define HEAP_BASE   (SPLIT - 0x10000u)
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
    printf("patrol path: %d checks, %d failed\n", g_checks, g_fail);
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
void *chrGetEquippedWeaponProp(void *chr, int32_t hand) { (void) chr; (void) hand; return NULL; }
uint32_t randomGetNext(void) { return 0; }
void modelSetAnimation(void *model, void *anim, int32_t flip, float start, float speed, float merge)
{
    (void) model; (void) anim; (void) flip; (void) start; (void) speed; (void) merge;
}

static LONG WINAPI crashed(EXCEPTION_POINTERS *e)
{
    printf("FAIL  exception 0x%08lx at %p (address %p)\n", e->ExceptionRecord->ExceptionCode,
           e->ExceptionRecord->ExceptionAddress,
           e->ExceptionRecord->NumberParameters > 1 ? (void *) e->ExceptionRecord->ExceptionInformation[1] : NULL);
    fflush(stdout);
    ExitProcess(4);
    return EXCEPTION_EXECUTE_HANDLER;
}

int main(int argc, char **argv)
{
    const char *s;
    uint8_t *paths;
    void *guard;
    int id;
    char line[200];

    SetUnhandledExceptionFilter(crashed);
    SetErrorMode(SEM_FAILCRITICALERRORS | SEM_NOGPFAULTERRORBOX);
    setvbuf(stdout, NULL, _IONBF, 0);
    if (argc != 2) { printf("usage: test-patrol-path <scenario>\n"); return 2; }
    s = argv[1];

#if UINTPTR_MAX > 0xffffffffu
    g_heap = VirtualAlloc((void *) HEAP_BASE, HEAP_BYTES, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE);
    if (g_heap != (uint8_t *) HEAP_BASE) { printf("FAIL  could not commit the test heap at 0x%llx\n", (unsigned long long) HEAP_BASE); return 2; }
    /* record 1 at the split; everything else after the table */
    paths = (uint8_t *) SPLIT - fx_path_bytes();
#else
    g_heap = VirtualAlloc(NULL, HEAP_BYTES, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE);
    if (g_heap == NULL) { printf("FAIL  could not commit the test heap\n"); return 2; }
    paths = g_heap + 0x1000;
#endif
    g_bump = paths + fx_table_bytes() + 0x12340;
    fx_setup(paths, bump);

    if (!strcmp(s, "path0")) id = 0;
    else if (!strcmp(s, "path1")) id = 1;
    else if (!strcmp(s, "path2")) id = 2;
    else if (!strcmp(s, "missing")) id = 7;
    else { printf("unknown scenario %s\n", s); return 2; }

    printf("%s: table %p, record size %u; path %d record %p (low half 0x%08x)\n", s, (void *) paths,
           fx_path_bytes(), id, id < 3 ? (void *) (paths + id * fx_path_bytes()) : NULL,
           id < 3 ? (unsigned) (uintptr_t) (paths + id * fx_path_bytes()) : 0u);
#if UINTPTR_MAX > 0xffffffffu
    if (id == 1) ck((uintptr_t) (paths + fx_path_bytes()) == SPLIT, "path 1's record is at 0x700000000 (zero low half)");
    ck((uintptr_t) paths > 0xffffffffu, "the patrol-path table is above 4 GB");
#endif

    guard = fx_guard(id, bump);
    ai(guard, fx_prop_type_chr());

    snprintf(line, sizeof line, "the AI list ran StartPatrol and stopped after the yield (offset %d, want 3)", fx_aioffset(guard));
    ck(fx_aioffset(guard) == 3, line);
    if (id < 3) {
        void *want = paths + id * fx_path_bytes();
        snprintf(line, sizeof line, "the guard patrols (actiontype %d, want %d)", fx_actiontype(guard), fx_act_patrol());
        ck(fx_actiontype(guard) == fx_act_patrol(), line);
        snprintf(line, sizeof line, "act_patrol.path is the record in full: %p (want %p)", fx_patrol_path(guard), want);
        ck(fx_patrol_path(guard) == want, line);
    } else {
        snprintf(line, sizeof line, "no record: the guard keeps standing (actiontype %d, not %d)", fx_actiontype(guard), fx_act_patrol());
        ck(fx_actiontype(guard) != fx_act_patrol(), line);
    }
    return done();
}
