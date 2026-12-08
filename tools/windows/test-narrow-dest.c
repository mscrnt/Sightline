/* The two narrowed-destination assignments that carry a HOST ADDRESS, checked
 * on the build's OWN compiled objects with the structures placed above 4 GB.
 *
 * tools/windows/test-narrow-dest.ps1 links build\win64's (x64) or
 * build\win32's (x86) src_game_chr_b.o, src_game_blood_decrypt.o,
 * src_game_cobjdata.o and src_game_sl_ported_asm.o with
 * test-narrow-dest-fixture.c (built with the game's headers).
 *
 * Unlike a static table, these two sites carry addresses of RUNTIME
 * allocations, so the test does not rely on the image's layout: each scenario
 * reserves its own arena at a fixed address with VirtualAlloc and places the
 * structures in it. That is what lets the low 32 bits of the carried value be
 * chosen - zero, 0x80000000, or ordinary - instead of merely observed.
 *
 * SITE 1, chr_b.c makeonebody. The ACTOR body's head-position node is
 * Switches index 4 ("GE Object Offsets.txt", ACTOR 0x10). makeonebody takes
 * &Switches[4]->Opcode, null-tests it, and passes it to modelAttachHead as a
 * ModelNode *, which writes pnode->Child through it. The fixture's
 * modelAttachHead records the pointer that actually crossed the call, so the
 * measurement is the carried value and not a proxy for it.
 *
 * SITE 2, blood_decrypt.c bloodImgTranspose. The column-to-row walk keeps its
 * three bounds - src+pixelcount, src+srcwidth and the per-row copy of the
 * second - as integers and compares the source pointer against them. The
 * measurement is the transposed frame against a reference transpose of the
 * same bytes.
 *
 * Scenarios:
 *   facts         the representation the sites depend on: ModelNode's size and
 *                 Opcode's offset (which must be 0, or &Switches[4]->Opcode is
 *                 an interior pointer and not the node), the header and Model
 *                 sizes the arena layout assumes, and the real
 *                 c_item_entries[0] record makeonebody branches on.
 *   head-ordinary the node at an arena address whose low 32 bits are an
 *                 ordinary nonzero value. On x64 the whole address is above
 *                 4 GB, so a 32-bit carry loses the upper half.
 *   head-lowzero  x64 only: the node placed so the address's low 32 bits are
 *                 EXACTLY ZERO. A 32-bit carry then reads as a null node, the
 *                 head file is never prepared and numRecords is decremented
 *                 without its matching increment.
 *   head-signbit  x64 only: low 32 bits 0x80000000, so a signed 32-bit carry
 *                 sign-extends into the non-canonical upper half.
 *   blood-high    both: a seeded frame transposed in an arena that does not
 *                 cross a 4 GB boundary. This is the IN-RANGE CONTROL - it
 *                 must pass whether or not the bounds are host width - and it
 *                 carries the cross-architecture digest.
 *   blood-wrap    x64 only: the frame placed so src's low 32 bits plus the
 *                 pixel count pass 2^32. A 32-bit bound then orders below the
 *                 pointer it is meant to stop and the walk ends one row in.
 *
 * One scenario per process, so an object that truncates fails its scenario
 * rather than the run. No game data is read or written, nothing is allocated
 * outside the process, and the game is not started. */
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* the fixture (test-narrow-dest-fixture.c, built with the game's headers) */
unsigned int fx_node_bytes(void);
unsigned int fx_header_bytes(void);
unsigned int fx_model_bytes(void);
unsigned int fx_rwdata_bytes(void);
unsigned int fx_ptr_bytes(void);
unsigned int fx_opcode_offset(void);
int   fx_item_hashead(int body);
int   fx_item_ismale(int body);
float fx_item_scale(int body);
float fx_item_pov(int body);
float fx_item_scale_tenth(int body);
void  fx_head_build(void *arena, void *headnode, int bodyrecords, int headrecords);
unsigned long long fx_head_expected(void);
int   fx_head_records_before(void);
int   fx_head_run(int body, int head, int sunglasses);
unsigned long long fx_head_seen(void);
int   fx_head_attach_calls(void);
int   fx_head_records_after(void);
int   fx_head_rwlen_head(void);
int   fx_head_rwlen_body(void);
int   fx_head_fileload(void);
float fx_head_seen_scale(void);
float fx_head_seen_pov(void);
void  fx_blood_fill(void *dst, int bytes, unsigned long long seed);
void  fx_blood_set(void *dst, int bytes, int value);
void  fx_blood_run(void *src, int width, int height, void *dst);
unsigned long long fx_rng_get(void);

/* blood_animation.c's frame geometry at the only call site */
#define BLOOD_W 80
#define BLOOD_H 96
#define BLOOD_N (BLOOD_W * BLOOD_H)

/* sl_ported_asm.c's initialiser for g_randomSeed */
#define RNG_BOOT_STATE 0xAB8D9F7781280783ull

#define ARENA_BYTES 0x40000u
#define DST_FILL    0xA5

/* the body record makeonebody is driven with: camguard, hasHead 0, which is
 * the branch that reaches the site at all */
#define BODY 0
#define HEAD 0

static int g_fail, g_checks;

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

static int done(const char *what)
{
    printf("narrow dest %s: %d checks, %d failed\n", what, g_checks, g_fail);
    fflush(stdout);
    return g_fail ? 1 : 0;
}

static LONG WINAPI crashed(EXCEPTION_POINTERS *e)
{
    printf("FAIL  exception 0x%08lx at %p",
           (unsigned long) e->ExceptionRecord->ExceptionCode,
           e->ExceptionRecord->ExceptionAddress);
    if (e->ExceptionRecord->ExceptionCode == (DWORD) EXCEPTION_ACCESS_VIOLATION &&
        e->ExceptionRecord->NumberParameters >= 2)
        printf(" touching 0x%llx",
               (unsigned long long) e->ExceptionRecord->ExceptionInformation[1]);
    printf("\n");
    fflush(stdout);
    ExitProcess(4);
    return EXCEPTION_EXECUTE_HANDLER;
}

/* A FIXED arena, never a relocated one: the whole point is that the low 32
 * bits of the addresses inside it are chosen. A base that is not free is a
 * failure of the run, not a reason to move and pass anyway. */
static void *arena_at(unsigned long long base)
{
    void *p = VirtualAlloc((LPVOID) (uintptr_t) base, ARENA_BYTES,
                           MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE);
    if (p == NULL)
        printf("  FAIL  arena 0x%llx (%u bytes) could not be reserved, error %lu\n",
               base, ARENA_BYTES, (unsigned long) GetLastError());
    else if ((unsigned long long) (uintptr_t) p != base)
        printf("  FAIL  arena landed at 0x%llx, not the requested 0x%llx\n",
               (unsigned long long) (uintptr_t) p, base);
    return p;
}

/* x86 cannot hold an address above 4 GB at all, so the three scenarios whose
 * subject is the upper half have nothing to measure there. They are reported
 * as skipped rather than silently passed. */
static int host64(void) { return fx_ptr_bytes() == 8; }

static int skip64(const char *scen)
{
    printf("  --    scenario %s needs a host address above 4 GB; this host's "
           "pointer is %u bytes, so the narrowing cannot occur and there is "
           "nothing to measure\n", scen, fx_ptr_bytes());
    return done(scen);
}

static unsigned long long fnv(const unsigned char *p, int n)
{
    unsigned long long h = 1469598103934665603ull;
    int i;

    for (i = 0; i < n; i++) {
        h ^= (unsigned long long) p[i];
        h *= 1099511628211ull;
    }
    return h;
}

/* ---- site 1: the head-position node carried to modelAttachHead ---- */

static int head_scenario(const char *scen, unsigned long long base,
                         unsigned long long nodeoff, unsigned long long wantlow,
                         int checklow)
{
    unsigned char *a;
    unsigned long long expected, seen;
    int before, after, ret;

    a = (unsigned char *) arena_at(base);
    if (a == NULL) return done(scen);

    /* 0x1000 and 0x2000 hold the Model and the rwdata scratch */
    fx_head_build(a, a + nodeoff, 100, 7);
    expected = fx_head_expected();
    before = fx_head_records_before();
    printf("  node &Switches[4]->Opcode = 0x%llx (low 32 = 0x%08lx), "
           "numRecords before = %d\n", expected,
           (unsigned long) (expected & 0xffffffffull), before);
    ckf(expected == (unsigned long long) (uintptr_t) (a + nodeoff),
        "the expected value is the node's own address");
    if (host64())
        ckf(expected > 0xffffffffull, "the node is above 4 GB");
    if (checklow)
        ckf((expected & 0xffffffffull) == wantlow,
            "the address's low 32 bits are 0x%08lx as the scenario requires",
            (unsigned long) wantlow);

    ret = fx_head_run(BODY, HEAD, 1);
    seen = fx_head_seen();
    after = fx_head_records_after();

    ckf(ret, "makeonebody returned the model it was given");
    ckf(fx_head_attach_calls() == 1, "modelAttachHead was called once (%d)",
        fx_head_attach_calls());
    /* THE MEASUREMENT: the value that crossed the call */
    ckf(seen == expected,
        "modelAttachHead received 0x%llx, the node's whole address 0x%llx",
        seen, expected);
    /* the branch at the site: the head file is prepared only when the node
     * tests nonzero, and numRecords is added there and taken back later */
    ckf(fx_head_rwlen_head() == 1,
        "the head file was prepared once (modelCalculateRwDataLen on it: %d)",
        fx_head_rwlen_head());
    ckf(fx_head_rwlen_body() == 1,
        "the body file was prepared once (%d)", fx_head_rwlen_body());
    ckf(after == before,
        "numRecords balanced: %d before, %d after", before, after);
    ckf(fx_head_fileload() == 0,
        "no file was loaded (both root nodes were already set): %d",
        fx_head_fileload());
    /* the reference product is taken in the fixture, under the game's own
     * float flags, so this stays a bit-exact check on Win32's x87 path too */
    ckf(fx_head_seen_scale() == fx_item_scale_tenth(BODY),
        "modelSetScale got c_item_entries[%d].scale * 0.10000001 (%g, raw scale %g)",
        BODY, (double) fx_head_seen_scale(), (double) fx_item_scale(BODY));
    ckf(fx_head_seen_pov() == fx_item_pov(BODY),
        "modelSetAnimTranslationScale got c_item_entries[%d].pov (%g)",
        BODY, (double) fx_head_seen_pov());
    return done(scen);
}

/* ---- site 2: the transpose walk's bounds ---- */

/* dst[col * srcheight + row] = src[row * srcwidth + col], which is what
 * bloodImgTranspose's two loops compute when their bounds hold */
static void reference(const unsigned char *src, unsigned char *dst)
{
    int row, col;

    for (row = 0; row < BLOOD_H; row++)
        for (col = 0; col < BLOOD_W; col++)
            dst[col * BLOOD_H + row] = src[row * BLOOD_W + col];
}

static int blood_scenario(const char *scen, unsigned long long base,
                          unsigned long long srcoff, unsigned long long dstoff,
                          unsigned long long seed, int wantwrap,
                          const char *expectdigest)
{
    unsigned char *a, *src, *dst, *ref, *keep;
    unsigned long long slow, digest;
    int i, good = 0;

    a = (unsigned char *) arena_at(base);
    if (a == NULL) return done(scen);
    src = a + srcoff;
    dst = a + dstoff;
    ref = (unsigned char *) malloc(BLOOD_N);
    keep = (unsigned char *) malloc(BLOOD_N);
    if (ref == NULL || keep == NULL) { printf("  FAIL  no scratch\n"); return 1; }

    fx_blood_fill(src, BLOOD_N, seed);
    memcpy(keep, src, BLOOD_N);
    fx_blood_set(dst, BLOOD_N, DST_FILL);
    reference(keep, ref);

    slow = (unsigned long long) (uintptr_t) src & 0xffffffffull;
    printf("  seed 0x%016llx, src 0x%llx (low 32 = 0x%08lx), dst 0x%llx, "
           "%d bytes\n", seed, (unsigned long long) (uintptr_t) src,
           (unsigned long) slow, (unsigned long long) (uintptr_t) dst, BLOOD_N);
    if (host64()) {
        ckf((unsigned long long) (uintptr_t) src > 0xffffffffull &&
            (unsigned long long) (uintptr_t) dst > 0xffffffffull,
            "both buffers are above 4 GB");
        ckf(wantwrap ? (slow + BLOOD_N > 0x100000000ull)
                     : (slow + BLOOD_N <= 0x100000000ull),
            "src's low 32 bits plus the pixel count %s 2^32, as the scenario "
            "requires (0x%llx)", wantwrap ? "pass" : "stay below",
            slow + BLOOD_N);
    }

    fx_blood_run(src, BLOOD_W, BLOOD_H, dst);

    ckf(memcmp(keep, src, BLOOD_N) == 0, "the source frame is unchanged");
    for (i = 0; i < BLOOD_N; i++) if (dst[i] == ref[i]) good++;
    /* THE MEASUREMENT: the whole transposed frame, not a sample of it */
    ckf(good == BLOOD_N,
        "every one of the %d transposed bytes matches the reference (%d did)",
        BLOOD_N, good);
    digest = fnv(dst, BLOOD_N);
    printf("  frame digest 0x%016llx, rng end state 0x%016llx\n",
           digest, fx_rng_get());
    if (expectdigest != NULL) {
        unsigned long long want = strtoull(expectdigest, NULL, 16);
        ckf(digest == want, "frame digest equals the expected 0x%016llx", want);
    }
    free(ref);
    free(keep);
    return done(scen);
}

int main(int argc, char **argv)
{
    const char *scen = argc > 1 ? argv[1] : "facts";
    const char *want = argc > 2 ? argv[2] : NULL;
    unsigned long long seed = RNG_BOOT_STATE;
    const char *env = getenv("SL_RNG_SEED");

    SetUnhandledExceptionFilter(crashed);
    setvbuf(stdout, NULL, _IOLBF, 0);
    if (env != NULL && *env != '\0') seed = strtoull(env, NULL, 0);

    if (strcmp(scen, "facts") == 0) {
        printf("== facts: the representation the two sites rest on\n");
        printf("  sizeof: void* %u, ModelNode %u, ModelFileHeader %u, "
               "Model %u, ModelRwData %u\n", fx_ptr_bytes(), fx_node_bytes(),
               fx_header_bytes(), fx_model_bytes(), fx_rwdata_bytes());
        /* if Opcode were not at offset 0, &Switches[4]->Opcode would be an
         * interior pointer and the site's null test would mean something else */
        ckf(fx_opcode_offset() == 0,
            "ModelNode.Opcode is at offset 0, so &Switches[4]->Opcode is the "
            "node's address (offset %u)", fx_opcode_offset());
        ckf(fx_node_bytes() >= 8, "ModelNode is %u bytes", fx_node_bytes());
        ckf(fx_header_bytes() <= 0x100 && fx_model_bytes() <= 0x400 &&
            fx_rwdata_bytes() <= 0x400,
            "the arena layout's slots hold the structures");
        printf("  c_item_entries[%d]: hasHead %d, isMale %d, scale %g, pov %g\n",
               BODY, fx_item_hashead(BODY), fx_item_ismale(BODY),
               (double) fx_item_scale(BODY), (double) fx_item_pov(BODY));
        /* the branch that reaches the site at all */
        ckf(fx_item_hashead(BODY) == 0,
            "c_item_entries[%d].hasHead is 0, which is the branch that takes "
            "&Switches[4]->Opcode", BODY);
        ckf(BLOOD_W == 80 && BLOOD_H == 96,
            "the frame is %dx%d, blood_animation.c's own geometry",
            BLOOD_W, BLOOD_H);
        return done(scen);
    }

    if (strcmp(scen, "head-ordinary") == 0)
        return head_scenario(scen, host64() ? 0x700000000ull : 0x30000000ull,
                             0x3000, 0x3000, host64());
    if (strcmp(scen, "head-lowzero") == 0)
        return host64() ? head_scenario(scen, 0x700000000ull, 0, 0, 1)
                        : skip64(scen);
    if (strcmp(scen, "head-signbit") == 0)
        return host64() ? head_scenario(scen, 0x780000000ull, 0, 0x80000000ull, 1)
                        : skip64(scen);
    if (strcmp(scen, "blood-high") == 0)
        return blood_scenario(scen, host64() ? 0x700000000ull : 0x30000000ull,
                              0x1000, 0x8000, seed, 0, want);
    if (strcmp(scen, "blood-wrap") == 0)
        return host64() ? blood_scenario(scen, 0x1ffff0000ull, 0xf000, 0x20000,
                                         seed, 1, want)
                        : skip64(scen);

    printf("unknown scenario %s\n", scen);
    return 2;
}
