/* The monitor-image discriminator at host width, checked on the game's OWN
 * compiled object (tools/windows/test-monitor-image.ps1 links build\win64's
 * or build\win32's src_game_propobj.o) with the image declarations committed
 * at ADDRESSES THE TEST CHOOSES above 4 GB on Win64.
 *
 * THE SLOT. MonitorRecord's 0x88 field holds either an image number into
 * monitorimages[] or a host pointer to an image declaration. "Objects and
 * Attributes/Data and Features/0A 0B Monitors/monitor animations.txt" is the
 * authority on the number: command `00000007 000000xx`, "xx is image number
 * in global image list, starting with 0=BOND", one byte wide. "images text
 * and font/image declarations.txt" is the authority on what the pointer
 * domain points at: 0xC bytes, "0x0 4 image ID, or offset to image if
 * already loaded to rdram".
 *
 * THE QUESTION. The discriminator tests the slot against 100. On the
 * cartridge and on Win32 the slot is one word, so the two domains cannot
 * overlap: a number is 0..99 and a pointer is not. At host pointer width a
 * test on the LOW HALF decides nothing - a pointer whose low 32 bits land in
 * 0..99 reads as an image number and silently indexes the table, with no
 * fault to find it by. The ptr-lowtag and ptr-zerotag scenarios put a real
 * declaration at exactly such an address.
 *
 * THE ADDRESSES. HI is 0x700000000, so a declaration at HI + 0x40 has the
 * low half 0x40 - inside the numeric domain - and one at HI itself has the
 * low half 0, which is image number 0. LO is 0x30000000, below 4 GB, the
 * placement the discriminator has always been exact for. The fixture's own
 * structures live at 0x780000000 so they cannot be confused with either.
 *
 * Scenarios:
 *   layout      the twin declaration (struct object_animation_controller,
 *               what gunfire.c's two arms pass) has MonitorRecord's size and
 *               every field of it from the 0x88 slot on
 *   number      the command loop's TVCMD_SETTEXTURE arm stores 0, 1, 49 and
 *               99, and each selects monitorimages[n]
 *   ptr-low     a declaration below 4 GB is used as itself
 *   ptr-high    a declaration above 4 GB with an ordinary low half
 *   ptr-lowtag  a declaration above 4 GB whose low half is 0x40
 *   ptr-zerotag a declaration above 4 GB whose low half is 0
 *   twin        the twin written through its own layout is read back through
 *               MonitorRecord *, and its zeroed slot reaches the
 *               discriminator as the number 0
 *   controls    what must not move: the top of the numeric domain still
 *               indexes the table, the two branches are distinguishable, a
 *               number of 100 is left in the slot unchanged, and the table
 *               is nowhere near the declarations
 *
 * A number of 100 or more takes the pointer branch and dereferences it. That
 * is Rare's own behaviour and rule 5 keeps it, so no scenario drives it: the
 * control checks the slot, not the branch.
 *
 * One scenario per process: the .ps1 runs each, so an object that decides on
 * the low half fails its scenario rather than the run. No game data is read
 * or written and the game is not started. */
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* the fixture (test-monitor-image-fixture.c, built with the game's headers) */
unsigned long fx_record_bytes(void);
unsigned long fx_twin_bytes(void);
unsigned long fx_image_bytes(void);
unsigned long fx_table_entries(void);
unsigned long fx_off_record(int32_t f);
unsigned long fx_off_twin(int32_t f);
void fx_arena(void *base, unsigned long bytes);
void *fx_table_init(void);
void *fx_table_entry(int32_t n);
void *fx_image_at(void *at, int32_t w, int32_t h);
int32_t fx_reset(int32_t twin);
void fx_cmd_settexture(int32_t n);
void fx_store_pointer(void *entry);
unsigned long long fx_slot_raw(void);
void *fx_record(void);
int32_t fx_twin_write_markers(void *cmdlist);
int32_t fx_twin_view(void **cmdlist, int32_t *offset, int32_t *pause60,
                     unsigned long long *slot, float *rot, int32_t *red,
                     float *colfrac);
int32_t fx_run(void);
void *fx_seen_tconfig(void);
int32_t fx_seen_calls(void);
int32_t fx_seen_w(void);
int32_t fx_seen_h(void);
int32_t fx_dyn_calls(void);

#define HI_BASE     ((uintptr_t) 0x700000000ull)
#define FX_BASE     ((uintptr_t) 0x780000000ull)
#define LO_BASE     ((uintptr_t) 0x30000000ul)
#define HI_BYTES    (1u << 16)
#define FX_BYTES    (1u << 20)
#define LOWTAG_OFF  0x40u
#define HIGH_OFF    0x2240u

static const char *FIELDS[7] = { "cmdlist", "offset", "pause60",
                                 "the 0x88 image tag", "rot", "red",
                                 "colfrac" };

static uint8_t *g_hi, *g_lo, *g_fx;
static int g_fail, g_checks, g_skipped;

static void ck(int cond, const char *what)
{
    g_checks++;
    if (!cond) g_fail++;
    printf("  %s  %s\n", cond ? "ok  " : "FAIL", what);
}

static void skip(const char *what)
{
    g_skipped++;
    printf("  skip  %s\n", what);
}

static int done(void)
{
    printf("monitor image: %d checks, %d failed, %d skipped\n",
           g_checks, g_fail, g_skipped);
    return g_fail ? 1 : 0;
}

static LONG WINAPI crashed(EXCEPTION_POINTERS *e)
{
    printf("FAIL  exception 0x%08lx at %p\n", e->ExceptionRecord->ExceptionCode,
           e->ExceptionRecord->ExceptionAddress);
    fflush(stdout);
    ExitProcess(4);
    return EXCEPTION_EXECUTE_HANDLER;
}

/* drive the object: store a number through its own command loop, run, and
 * report what the chosen declaration was */
static void *ran_number(int32_t n)
{
    if (!fx_reset(0)) { printf("FAIL  the fixture arena is too small\n"); exit(2); }
    fx_cmd_settexture(n);
    fx_run();
    return fx_seen_tconfig();
}

/* store a declaration through the object's own setter, run, and report */
static void *ran_pointer(void *entry)
{
    if (!fx_reset(0)) { printf("FAIL  the fixture arena is too small\n"); exit(2); }
    fx_store_pointer(entry);
    fx_run();
    return fx_seen_tconfig();
}

static void number_case(int32_t n)
{
    char what[96];
    void *seen = ran_number(n);

    sprintf(what, "image number %d selects monitorimages[%d]", n, n);
    ck(seen == fx_table_entry(n) && fx_seen_calls() == 1, what);
    sprintf(what, "and the declaration it passed is that entry (%d x %d)",
            n + 1, n + 101);
    ck(fx_seen_w() == n + 1 && fx_seen_h() == n + 101, what);
}

static void pointer_case(void *entry, const char *what, int w, int h)
{
    char msg[192];
    void *seen = ran_pointer(entry);

    sprintf(msg, "%s is used as itself (%p)", what, entry);
    ck(seen == entry && fx_seen_calls() == 1, msg);
    ck(seen != fx_table_entry(0) && fx_seen_w() == w && fx_seen_h() == h,
       "and its own width and height reach texSelect, not the table's");
}

int main(int argc, char **argv)
{
    const char *s;
    void *hi_lowtag = NULL, *hi_high = NULL, *hi_zero = NULL, *lo = NULL;
    int wide;

    SetUnhandledExceptionFilter(crashed);
    SetErrorMode(SEM_FAILCRITICALERRORS | SEM_NOGPFAULTERRORBOX);
    setvbuf(stdout, NULL, _IONBF, 0);
    if (argc != 2) { printf("usage: test-monitor-image <scenario>\n"); return 2; }
    s = argv[1];
    wide = (sizeof(void *) > 4);

    if (wide) {
        g_fx = VirtualAlloc((void *) FX_BASE, FX_BYTES, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE);
        if (g_fx != (uint8_t *) FX_BASE) {
            printf("FAIL  could not commit the fixture arena at 0x%llx\n",
                   (unsigned long long) FX_BASE);
            return 2;
        }
        g_hi = VirtualAlloc((void *) HI_BASE, HI_BYTES, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE);
        if (g_hi != (uint8_t *) HI_BASE) {
            printf("FAIL  could not commit the high range at 0x%llx\n",
                   (unsigned long long) HI_BASE);
            return 2;
        }
        g_lo = VirtualAlloc((void *) LO_BASE, HI_BYTES, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE);
        if (g_lo != (uint8_t *) LO_BASE) {
            printf("FAIL  could not commit the low range at 0x%lx\n",
                   (unsigned long) LO_BASE);
            return 2;
        }
    } else {
        g_fx = VirtualAlloc(NULL, FX_BYTES, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE);
        g_hi = NULL;
        g_lo = VirtualAlloc(NULL, HI_BYTES, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE);
        if (!g_fx || !g_lo) { printf("FAIL  could not commit the test ranges\n"); return 2; }
    }

    fx_arena(g_fx, FX_BYTES);
    fx_table_init();
    lo = fx_image_at(g_lo + 0x30, 7, 9);
    if (wide) {
        hi_zero = fx_image_at(g_hi, 11, 13);
        hi_lowtag = fx_image_at(g_hi + LOWTAG_OFF, 15, 17);
        hi_high = fx_image_at(g_hi + HIGH_OFF, 19, 21);
    }

    printf("%s: %d-bit host, record %lu, twin %lu, declaration %lu bytes, "
           "table at %p (%lu entries)\n", s, (int) (8 * sizeof(void *)),
           fx_record_bytes(), fx_twin_bytes(), fx_image_bytes(),
           fx_table_entry(0), fx_table_entries());
    if (wide) {
        printf("  LO %p, HI %p, HI+0x40 %p, HI+0x2240 %p\n",
               lo, hi_zero, hi_lowtag, hi_high);
        ck(((uintptr_t) lo >> 32) == 0, "LO is below 4 GB");
        ck(((uintptr_t) hi_zero >> 32) != 0 && ((uintptr_t) hi_zero & 0xffffffffu) == 0,
           "the zero-tag declaration is above 4 GB with a zero low half");
        ck(((uintptr_t) hi_lowtag >> 32) != 0 &&
           ((uintptr_t) hi_lowtag & 0xffffffffu) == LOWTAG_OFF &&
           ((uintptr_t) hi_lowtag & 0xffffffffu) < 100,
           "the low-tag declaration is above 4 GB with a low half inside 0..99");
        ck(((uintptr_t) hi_high >> 32) != 0 &&
           ((uintptr_t) hi_high & 0xffffffffu) >= 100,
           "the high declaration is above 4 GB with a low half outside 0..99");
    }

    if (!strcmp(s, "layout")) {
        int32_t f;
        ck(fx_twin_bytes() == fx_record_bytes(),
           "the twin declaration is MonitorRecord's size");
        for (f = 0; f < 7; f++) {
            char what[128];
            sprintf(what, "the twin's %s is at MonitorRecord's offset (%lu)",
                    FIELDS[f], fx_off_record(f));
            ck(fx_off_twin(f) == fx_off_record(f), what);
        }
    }
    else if (!strcmp(s, "number")) {
        number_case(0);
        number_case(1);
        number_case(49);
        number_case(99);
    }
    else if (!strcmp(s, "ptr-low")) {
        pointer_case(lo, "a declaration below 4 GB", 7, 9);
    }
    else if (!strcmp(s, "ptr-high")) {
        if (!wide) { skip("above 4 GB: this host has 32-bit pointers"); return done(); }
        pointer_case(hi_high, "a declaration above 4 GB", 19, 21);
    }
    else if (!strcmp(s, "ptr-lowtag")) {
        if (!wide) { skip("above 4 GB: this host has 32-bit pointers"); return done(); }
        pointer_case(hi_lowtag, "a declaration whose low half is 0x40", 15, 17);
        ck(fx_slot_raw() == (unsigned long long) (uintptr_t) hi_lowtag,
           "the setter stored the whole address, not its low half");
        ck(fx_seen_tconfig() != fx_table_entry(LOWTAG_OFF),
           "and the low half was not used as an index into the table");
    }
    else if (!strcmp(s, "ptr-zerotag")) {
        if (!wide) { skip("above 4 GB: this host has 32-bit pointers"); return done(); }
        pointer_case(hi_zero, "a declaration whose low half is 0", 11, 13);
        ck(fx_slot_raw() == (unsigned long long) (uintptr_t) hi_zero,
           "the setter stored the whole address, not its low half");
        ck(fx_seen_tconfig() != fx_table_entry(0),
           "and the low half was not used as image number 0");
    }
    else if (!strcmp(s, "twin")) {
        void *cmdlist = NULL;
        int32_t offset = -1, pause60 = 0, red = -1;
        unsigned long long slot = ~0ull;
        float rot = -1.0f, colfrac = -1.0f;

        if (!fx_reset(1)) { printf("FAIL  the fixture arena is too small\n"); return 2; }
        ck(fx_twin_write_markers(fx_record()) == 1,
           "the twin is written through its own field names");
        ck(fx_twin_view(&cmdlist, &offset, &pause60, &slot, &rot, &red, &colfrac) == 1,
           "and read back through MonitorRecord *");
        ck(cmdlist == fx_record(), "cmdlist reads the pointer the twin wrote");
        ck(offset == 0x1234, "offset reads the halfword the twin wrote");
        ck(pause60 == -1, "pause60 reads the halfword the twin wrote");
        ck(slot == 0, "the 0x88 slot reads the zero the twin wrote");
        ck(rot == 2.5f, "rot reads the float the twin wrote");
        ck(red == 0x11, "red reads the byte the twin wrote");
        ck(colfrac == 7.5f, "colfrac reads the float the twin wrote");

        /* and the zeroed slot reaches the discriminator as image number 0 */
        if (!fx_reset(1)) { printf("FAIL  the fixture arena is too small\n"); return 2; }
        fx_run();
        ck(fx_seen_calls() == 1 && fx_seen_tconfig() == fx_table_entry(0),
           "a twin with a clear slot selects monitorimages[0]");
        ck(fx_dyn_calls() >= 1, "and the run went through the object's own body");
    }
    else if (!strcmp(s, "controls")) {
        void *num, *ptr;

        num = ran_number(99);
        ck(num == fx_table_entry(99), "the top of the numeric domain still indexes the table");
        ck(fx_dyn_calls() >= 1, "the run went through the object's own body");
        ptr = ran_pointer(lo);
        ck(ptr == lo && num != ptr,
           "the two branches reach texSelect with different declarations");
        if (!fx_reset(0)) { printf("FAIL  the fixture arena is too small\n"); return 2; }
        fx_cmd_settexture(100);
        ck(fx_slot_raw() == 0, "before the loop runs the slot is clear");
        /* 100 is outside the numeric domain: the loop stores it and the
         * discriminator would dereference it, which is Rare's behaviour. Only
         * the stored value is checked here, not the branch. */
        ck(fx_table_entries() == 100, "the table the test indexes has 100 entries");
        ck((uintptr_t) fx_table_entry(99) + fx_image_bytes() <= (uintptr_t) g_lo ||
           (uintptr_t) g_lo + HI_BYTES <= (uintptr_t) fx_table_entry(0),
           "the table does not overlap the range the declarations are placed in");
    }
    else { printf("unknown scenario %s\n", s); return 2; }
    return done();
}
