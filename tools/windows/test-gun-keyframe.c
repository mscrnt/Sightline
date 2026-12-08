/* The knife-slash keyframe table carried at host width through
 * gunTickHandState, checked on the game's OWN compiled objects.
 *
 * tools/windows/test-gun-keyframe.ps1 links build\win64's (x64) or
 * build\win32's (x86) src_game_gunfire.o, src_game_gun.o,
 * src_game_matrixmath.o, src_game_matrixmath_misc.o, src_game_quaternion.o and
 * src_game_sl_ported_asm.o with test-gun-keyframe-fixture.c (built with the
 * game's headers), at image base 0x140000000 with DYNAMIC_BASE and
 * HIGH_ENTROPY_VA off - the Win64 game image's own layout - so gun.c's two
 * tables are linked ABOVE 4 GB exactly as they are in sightline.exe.
 *
 * THE SITE. gunTickHandState selects D_80034CA4 (slash 1) or D_80034E0C
 * (slash 2) into a local and passes it to gunSample1PTransform, which walks
 * and dereferences it. A 32-bit local keeps only the low half of a 0x1402697e0
 * class address, which is not mapped.
 *
 * WHAT IS DRIVEN. The real gunTickHandState, through its real entry: the
 * player record, the hand record, the animation state and the animation time.
 * With a knife-slash state every other arm of the function is skipped by its
 * own condition, so the path from the entry to the sampler is the game's. The
 * reference is the same sampler on the same table, reached as a pointer
 * throughout. Equality is bit-exact over all 16 matrix words, compared as
 * integers.
 *
 * Scenarios:
 *   tables    the two table addresses, and the keyframes decoded through the
 *             game's own struct - the first key, every key up to the stop key,
 *             and the stop key itself.
 *   slash1    SLASH1_BEGIN / STRIKE / RECOVER at several times: the matrix the
 *             real tick produces equals the direct sample of table 0, differs
 *             from table 1, and the return value's two side effects hold.
 *   slash2    the same for SLASH2_* and table 1.
 *   sweep     64 (hand, state, time) draws from the game's own RNG, seeded
 *             from SL_RNG_SEED or from sl_ported_asm.c's boot state. Prints the
 *             seed, the end state and a digest of every matrix.
 *   controls  the punch arm, which reaches the same sampler through a
 *             pointer-typed local and must be unaffected; the hand fields the
 *             preamble sets; and an idle hand, which reaches no sampler.
 *
 * One scenario per process, so an object that truncates fails its scenario
 * rather than the run. No game data is read or written and the game is not
 * started. */
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* the fixture (test-gun-keyframe-fixture.c, built with the game's headers) */
unsigned int fx_kf_bytes(void);
unsigned int fx_player_bytes(void);
unsigned int fx_mtxf_bytes(void);
void *fx_table(int which);
int fx_kf_final(int which, int i);
float fx_kf_dur(int which, int i);
float fx_kf_interp(int which, int i);
float fx_kf_pos(int which, int i, int axis);
float fx_kf_rot(int which, int i, int axis);
void fx_player_init(void);
void fx_set_sniper(int on);
void fx_set_hand(int hand, int state, int time);
void fx_tick(int hand, int trigger);
void fx_hand_matrix(int hand, float *out16);
int fx_hand_state(int hand);
int fx_hand_time(int hand);
int fx_hand_f92C(int hand);
int fx_hand_f88C(int hand);
int fx_hand_f884(int hand);
int fx_hand_f888(int hand);
int fx_hand_hold(int hand);
int fx_hand_firing(int hand);
int fx_direct_sample(int which, float time, int hand, float *out16);
int fx_state(int sel);
int fx_state_count(void);
int fx_slash_sound_time(void);
int fx_slash_flip_time(void);
int fx_punch_flip_time(void);
void fx_rng_set(unsigned long long seed);
unsigned long long fx_rng_get(void);
unsigned int fx_rng_next(void);

/* selectors into the fixture's table of bondconstants.h enum values */
#define SEL_IDLE 0
#define SEL_S1B  1
#define SEL_S1S  2
#define SEL_S1R  3
#define SEL_S2B  4
#define SEL_S2S  5
#define SEL_S2R  6
#define SEL_P1S  7
#define SEL_P1R  8
#define SEL_P2S  9
#define SEL_P2R  10

/* sl_ported_asm.c's initialiser for g_randomSeed */
#define RNG_BOOT_STATE 0xAB8D9F7781280783ull

static int g_fail, g_checks;

static void ck(int cond, const char *what)
{
    g_checks++;
    if (!cond) g_fail++;
    printf("  %s  %s\n", cond ? "ok  " : "FAIL", what);
}

static void ckf(int cond, const char *fmt, ...)
{
    va_list ap;

    g_checks++;
    if (!cond) g_fail++;
    printf("  %s  ", cond ? "ok  " : "FAIL");
    va_start(ap, fmt);
    vprintf(fmt, ap);
    va_end(ap);
    printf("\n");
}

static int done(void)
{
    printf("gun keyframe: %d checks, %d failed\n", g_checks, g_fail);
    return g_fail ? 1 : 0;
}

static LONG WINAPI crashed(EXCEPTION_POINTERS *e)
{
    /* the truncation's signature: the low half of a table address is not
     * mapped, so the sampler's first read faults */
    printf("FAIL  exception 0x%08lx at %p",
           (unsigned long) e->ExceptionRecord->ExceptionCode,
           e->ExceptionRecord->ExceptionAddress);
    if (e->ExceptionRecord->ExceptionCode == (DWORD) EXCEPTION_ACCESS_VIOLATION &&
        e->ExceptionRecord->NumberParameters >= 2)
        printf(" reading 0x%llx",
               (unsigned long long) e->ExceptionRecord->ExceptionInformation[1]);
    printf("\n");
    fflush(stdout);
    ExitProcess(4);
    return EXCEPTION_EXECUTE_HANDLER;
}

/* bit-exact over all 16 words, compared as integers so no float promotion or
 * NaN rule can make two different matrices read as equal */
static int same16(const float *a, const float *b)
{
    uint32_t x, y;
    int i;

    for (i = 0; i < 16; i++) {
        memcpy(&x, &a[i], 4);
        memcpy(&y, &b[i], 4);
        if (x != y) return 0;
    }
    return 1;
}

static uint64_t fnv(uint64_t h, const void *p, size_t n)
{
    const unsigned char *q = p;
    size_t i;

    for (i = 0; i < n; i++) {
        h ^= q[i];
        h *= 1099511628211ull;
    }
    return h;
}

static void show16(const char *tag, const float *m)
{
    uint32_t w;
    int i;

    printf("        %s:", tag);
    for (i = 0; i < 16; i++) {
        memcpy(&w, &m[i], 4);
        printf(" %08lx", (unsigned long) w);
    }
    printf("\n");
}

/* gunfire.c's own condition: the three SLASH1 states take table 0 */
static int table_for(int state)
{
    if (state == fx_state(SEL_S1B) || state == fx_state(SEL_S1S) || state == fx_state(SEL_S1R))
        return 0;
    return 1;
}

/* run the real tick for one (state, time) and require the matrix to be the
 * direct sample of the expected table and not of the other one */
static void one_slash(int hand, int state, int time)
{
    float got[16], want[16], other[16];
    int r, s_after, f92C_after, t_after;

    fx_set_hand(hand, state, time);
    fx_tick(hand, 0);
    fx_hand_matrix(hand, got);
    s_after = fx_hand_state(hand);
    f92C_after = fx_hand_f92C(hand);
    t_after = fx_hand_time(hand);

    r = fx_direct_sample(table_for(state), (float) time, hand, want);
    (void) fx_direct_sample(1 - table_for(state), (float) time, hand, other);

    ckf(same16(got, want),
        "hand %d state %d time %d: the tick's matrix is the direct sample of table %d",
        hand, state, time, table_for(state));
    if (!same16(got, want)) { show16("got ", got); show16("want", want); }
    /* the discrimination this test rests on: the two tables must not agree at
     * this time, or a pass would prove nothing about which one was used */
    ckf(!same16(want, other),
        "hand %d state %d time %d: the two tables differ here, so the check discriminates",
        hand, state, time);
    if (r != 0)
        ckf(f92C_after == 1 && s_after == state,
            "hand %d state %d time %d: an in-progress frame sets field_92C and keeps the state (92C %d, state %d)",
            hand, state, time, f92C_after, s_after);
    else
        ckf(f92C_after == 0 && s_after == fx_state(SEL_IDLE) && t_after == 0,
            "hand %d state %d time %d: the final frame returns to IDLE with the timer cleared (92C %d, state %d, time %d)",
            hand, state, time, f92C_after, s_after, t_after);
}

int main(int argc, char **argv)
{
    const char *s;
    void *t0, *t1;
    int i, a, k;

    SetUnhandledExceptionFilter(crashed);
    SetErrorMode(SEM_FAILCRITICALERRORS | SEM_NOGPFAULTERRORBOX);
    setvbuf(stdout, NULL, _IONBF, 0);
    if (argc != 2) { printf("usage: test-gun-keyframe <scenario>\n"); return 2; }
    s = argv[1];

    t0 = fx_table(0);
    t1 = fx_table(1);
    printf("%s: image base %p, D_80034CA4 %p, D_80034E0C %p, keyframe %u bytes, "
           "Mtxf %u bytes, player %u bytes\n",
           s, (void *) GetModuleHandleW(NULL), t0, t1,
           fx_kf_bytes(), fx_mtxf_bytes(), fx_player_bytes());

#if UINTPTR_MAX > 0xffffffffu
    /* the whole point: these are the addresses the game's own image layout
     * gives them, and they do not fit in 32 bits */
    ckf((uintptr_t) t0 > 0xffffffffu, "D_80034CA4 is above 4 GB (0x%llx)", (unsigned long long) (uintptr_t) t0);
    ckf((uintptr_t) t1 > 0xffffffffu, "D_80034E0C is above 4 GB (0x%llx)", (unsigned long long) (uintptr_t) t1);
    ckf(((uintptr_t) t0 & 0xffffffffu) != 0 && ((uintptr_t) t1 & 0xffffffffu) != 0,
        "both low halves are non-zero, so a truncated address is a wild one (0x%08llx, 0x%08llx)",
        (unsigned long long) ((uintptr_t) t0 & 0xffffffffu),
        (unsigned long long) ((uintptr_t) t1 & 0xffffffffu));
#else
    ck((uintptr_t) t0 != 0 && (uintptr_t) t1 != 0, "both tables are linked");
#endif
    ckf(fx_kf_bytes() == 36, "a keyframe is 36 bytes: isFinalKey, pos, rot, interpParam, duration (got %u)", fx_kf_bytes());
    ck(t0 != t1, "the two tables are distinct objects");
    ck(fx_state_count() == 11, "the fixture exports the 11 animation-state ids this test drives");

    fx_player_init();

    if (!strcmp(s, "tables")) {
        for (i = 0; i < 2; i++) {
            int fin = -1;

            /* keyframe 0, decoded through the game's own struct. The table is
             * a raw u32 image in gun.c, so these are its literal words. */
            ckf(fx_kf_final(i, 0) == 0, "table %d key 0: isFinalKey 0 (got %d)", i, fx_kf_final(i, 0));
            ckf(fx_kf_interp(i, 0) == 0.5f, "table %d key 0: interpParam 0.5 (got %.9g)", i, (double) fx_kf_interp(i, 0));
            ckf(fx_kf_dur(i, 0) == 8.0f, "table %d key 0: duration 8 (got %.9g)", i, (double) fx_kf_dur(i, 0));
            for (a = 0; a < 3; a++)
                ckf(fx_kf_pos(i, 0, a) == 0.0f && fx_kf_rot(i, 0, a) == 0.0f,
                    "table %d key 0: pos and rot axis %d are 0", i, a);

            for (k = 0; k < 32; k++) {
                if (fx_kf_final(i, k) & 1) { fin = k; break; }
                printf("        table %d key %2d: final %d dur %-6.9g interp %-6.9g "
                       "pos %.9g %.9g %.9g rot %.9g %.9g %.9g\n",
                       i, k, fx_kf_final(i, k), (double) fx_kf_dur(i, k), (double) fx_kf_interp(i, k),
                       (double) fx_kf_pos(i, k, 0), (double) fx_kf_pos(i, k, 1), (double) fx_kf_pos(i, k, 2),
                       (double) fx_kf_rot(i, k, 0), (double) fx_kf_rot(i, k, 1), (double) fx_kf_rot(i, k, 2));
            }
            ckf(fin > 0, "table %d: the sampler's stop key is found within 32 keys (index %d)", i, fin);
            if (fin > 0) {
                for (a = 0; a < 3; a++)
                    ckf(fx_kf_pos(i, fin, a) == 0.0f && fx_kf_rot(i, fin, a) == 0.0f,
                        "table %d stop key %d: pos and rot axis %d are 0", i, fin, a);
                ckf(fx_kf_dur(i, fin) == 0.0f && fx_kf_interp(i, fin) == 0.0f,
                    "table %d stop key %d: duration and interpParam are 0 (got %.9g, %.9g)",
                    i, fin, (double) fx_kf_dur(i, fin), (double) fx_kf_interp(i, fin));
            }
        }
    }
    else if (!strcmp(s, "slash1") || !strcmp(s, "slash2")) {
        /* BEGIN and STRIKE keep their time below WHEN_11_FLD890_1, so the
         * sound sub-block and the state flip stay out of the path; the
         * post-state check is what proves they did. */
        int begin = !strcmp(s, "slash1") ? SEL_S1B : SEL_S2B;
        static const int tm[4] = { 2, 6, 11, 12 };

        ck(tm[3] < fx_slash_sound_time() && tm[3] < fx_slash_flip_time(),
           "the BEGIN and STRIKE times stay below this block's two thresholds");
        for (k = 0; k < 3; k++)
            for (i = 0; i < 4; i++)
                one_slash(0, fx_state(begin + k), tm[i]);
        /* RECOVER is not re-stated by the block, so it also takes long times */
        one_slash(0, fx_state(begin + 2), 30);
        one_slash(1, fx_state(begin + 2), 7);     /* the left hand mirrors x and q */
    }
    else if (!strcmp(s, "sweep")) {
        /* seeded by the game's own RNG, from sl_ported_asm.c's boot state
         * unless SL_RNG_SEED names another */
        const char *env = getenv("SL_RNG_SEED");
        unsigned long long seed = RNG_BOOT_STATE;
        uint64_t dig = 1469598103934665603ull;
        int bad = 0, draws = 64;

        if (env != NULL && *env != '\0') seed = strtoull(env, NULL, 16);
        fx_rng_set(seed);
        printf("  seed 0x%016llx, %d draws\n", seed, draws);

        for (i = 0; i < draws; i++) {
            unsigned int r1 = fx_rng_next();
            unsigned int r2 = fx_rng_next();
            int hand = (int) (r1 & 1u);
            int sel = SEL_S1B + (int) ((r1 >> 1) % 6u);
            int state = fx_state(sel);
            int recover = (sel == SEL_S1R || sel == SEL_S2R);
            int lim = recover ? 40 : fx_slash_sound_time();
            int time = (int) (r2 % (unsigned int) lim);
            float got[16], want[16];

            fx_set_hand(hand, state, time);
            fx_tick(hand, 0);
            fx_hand_matrix(hand, got);
            (void) fx_direct_sample(table_for(state), (float) time, hand, want);
            if (!same16(got, want)) {
                bad++;
                printf("  FAIL  draw %d: hand %d state %d time %d does not match table %d\n",
                       i, hand, state, time, table_for(state));
                show16("got ", got);
                show16("want", want);
            }
            dig = fnv(dig, got, sizeof(got));
        }
        ckf(bad == 0, "all %d seeded draws match their table's direct sample (%d mismatches)", draws, bad);
        printf("  matrix digest 0x%016llx, rng end state 0x%016llx\n",
               (unsigned long long) dig, fx_rng_get());
    }
    else if (!strcmp(s, "controls")) {
        float got[16], zero[16];
        int st_after;

        memset(zero, 0, sizeof(zero));

        /* the punch arm: the same sampler through a local that is already a
         * Weapon1PTransformKeyframe *. It must work whatever the knife
         * local's width is, which separates "the carry is broken" from "the
         * harness is broken". */
        ck(6 < fx_punch_flip_time(), "the punch time stays below that block's threshold");
        fx_set_hand(0, fx_state(SEL_P1R), 6);
        fx_tick(0, 0);
        fx_hand_matrix(0, got);
        ck(!same16(got, zero), "the punch arm, whose local is already a pointer, still writes a matrix");
        st_after = fx_hand_state(0);
        ckf(st_after == fx_state(SEL_P1R) || st_after == fx_state(SEL_IDLE),
            "the punch arm leaves a state that block itself can produce (got %d)", st_after);

        fx_set_hand(0, fx_state(SEL_P2R), 6);
        fx_tick(0, 0);
        fx_hand_matrix(0, got);
        ck(!same16(got, zero), "the second punch arm also writes a matrix");

        /* what the preamble records, which the local's width must not move */
        fx_set_hand(0, fx_state(SEL_S1R), 5);
        fx_tick(0, 1);
        ckf(fx_hand_hold(0) == 1, "the preamble records the trigger as held (got %d)", fx_hand_hold(0));
        ckf(fx_hand_f884(0) == 0, "the previous hold time is the one that was set (got %d)", fx_hand_f884(0));
        ckf(fx_hand_f888(0) == 0, "a held trigger leaves field_888 alone (got %d)", fx_hand_f888(0));
        ckf(fx_hand_firing(0) == 0, "a slash below the strike threshold does not set the firing status (got %d)", fx_hand_firing(0));
        fx_set_hand(0, fx_state(SEL_S1R), 5);
        fx_tick(0, 0);
        ckf(fx_hand_f888(0) == 1, "a released trigger sets field_888 (got %d)", fx_hand_f888(0));
        ckf(fx_hand_time(0) == 5, "g_ClockTimer is 0 here, so the animation time is exactly the one set (got %d)", fx_hand_time(0));
        ckf(fx_hand_f88C(0) == 0, "the frame counter is not advanced with g_ClockTimer 0 (got %d)", fx_hand_f88C(0));

        /* a hand with nothing pending must reach no sampler at all */
        fx_set_hand(0, fx_state(SEL_IDLE), 0);
        fx_tick(0, 0);
        fx_hand_matrix(0, got);
        ck(same16(got, zero), "an idle hand with no pending animation leaves the matrix untouched");
    }
    else { printf("unknown scenario %s\n", s); return 2; }
    return done();
}
