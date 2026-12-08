/* Title and intro pointers, checked on the game's OWN compiled objects with the
 * intro buffer (ptr_logo_and_walletbond_DL), the animation table and the two
 * intro models in memory committed ABOVE 4 GB on Win64
 * (tools/windows/test-title-intro.ps1 links build\win64's or build\win32's
 * src_game_title.o, src_game_title2.o, src_game_title3.o, src_game_front.o
 * and segments.o).
 *
 * Every scenario enters through the real caller in front.c, which hands
 * title.c the intro buffer:
 *
 *   rare     init_menu02_rarelogo -> setupRarewareLogoData: the logo segment
 *            is copied to the buffer itself; constructor_menu02_rareware ->
 *            retrieve_display_rareware_logo binds segment 2 to that address.
 *   folder   init_menu05_fileselect -> sub_GAME_7F008DE4: the folder image
 *            (buffer + 40960) and its compressed copy (+ 0x40400) are the
 *            romCopy / rle_expand_8bit targets; titleRenderFolderMenuBackground
 *            -> titleRenderFolderMenuBackgroundLines loads every texture line
 *            from the expanded image.
 *   barrel   init_menu03_gunbarrel -> initializeGunBarrelIntro:
 *            createGunbarrelRenderHole writes the aperture vertices at the
 *            buffer, sub_GAME_7F01BFF8's vertex loads name them, the folder
 *            image follows the list, and the walk animation is the table's
 *            entry at ANIM_DATA_bond_eye_walk - on Win64 its decoded record
 *            (sl_anim_from_offset), on x86 the in-place entry - with the
 *            start frame derived from its true frame count.
 *   eyefire  sub_GAME_7F007F30 at BOND_EYE_ANIM_START: the fire animation is
 *            the table's own entry at ANIM_DATA_bond_eye_fire.
 * The animation table is built by the game's own alloc_load_expand_ani_table
 * (initanitable.o) in the test heap, from a synthetic animation segment: zero
 * headers, except a frame count of FRAMES at the two eye-intro entries. Win64
 * keeps the table in cartridge byte order and decodes headers on demand, so
 * the count is written big-endian there; the x86 loader's byte-swap helpers
 * live in the platform layer (not linked), so on x86 it is written in host
 * order, the state the swap would leave.
 * One scenario per process: the .ps1 runs each, so a pre-change object that
 * faults on a truncated address fails its scenario instead of the run.
 * No game data is read: romCopy and rle_expand_8bit record their operands. */
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef struct { uintptr_t w0, w1; } gfx_t;                 /* native Gfx */

/* the game (declared here, so the same program drives pre-change objects) */
void init_menu02_rarelogo(void);
void init_menu03_gunbarrel(void);
void init_menu05_fileselect(void);
gfx_t *constructor_menu02_rareware(gfx_t *dl);
gfx_t *titleRenderFolderMenuBackground(gfx_t *gdl, int32_t xOffset, void *topColour, void *bottomColour);
gfx_t *sub_GAME_7F007F30(gfx_t *gdl, int32_t count, void *matrix);
extern uint8_t *ptr_logo_and_walletbond_DL;
extern void *walletinst[];
extern void *chrModelInstance, *gunModelInstance;
extern void *gunbarrelgfxListPointer;
extern int32_t gunbarrelTimer;
extern char _rarewarelogoSegmentRomStart[], _rarewarelogoSegmentStart[], _rarewarelogoSegmentEnd[];
extern char unknown2[], unknown2_end[];
extern char ANIM_DATA_bond_eye_walk[], ANIM_DATA_bond_eye_fire[];
extern char _animation_dataSegmentRomStart[], _animation_dataSegmentStart[], _animation_dataSegmentEnd[];
extern uint8_t *ptr_animation_table;
void alloc_load_expand_ani_table(void);
#if UINTPTR_MAX > 0xffffffffu
void *sl_anim_from_offset(uintptr_t offset);
#endif
/* the fixture (test-title-intro-fixture.c, built with the game's headers) */
unsigned int fx_anim_frames(void *anim);
void fx_models(void *(*alloc)(unsigned int bytes));
void *fx_model(int gun);
void *fx_attached(int gun);
void *fx_attached_node(int gun);
void fx_set_switch(int gun, int i, void *node);
unsigned int fx_vtx_bytes(void);

#define HEAP_BYTES   (32u << 20)
#define INTRO_BYTES  0x78000u           /* front.c: the size init_menu02/03 pass */
#define FOLDER_IMAGE 0x40400u           /* sub_GAME_7F008DE4: the expanded image */
#define FRAMES       100                /* the fixture animations' frame count */

static uint8_t *g_heap, *g_bump, *g_intro, *g_table;
static int g_fail, g_checks;

static void ck(int cond, const char *what)
{
    g_checks++;
    if (!cond) g_fail++;
    printf("  %s  %s\n", cond ? "ok  " : "FAIL", what);
}

static int done(void)
{
    printf("title intro: %d checks, %d failed\n", g_checks, g_fail);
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
static struct { uintptr_t dst, src; uint32_t len; } g_rom[MAX_CALLS];
static int g_roms;
static uintptr_t g_rle_src, g_rle_dst;
static int g_rles;
static struct { void *model; uintptr_t anim; float startframe; } g_anim[MAX_CALLS];
static int g_anims;

uintptr_t osVirtualToPhysical(void *a) { return (uintptr_t) a; }   /* shim: identity */
void *mempAllocBytesInBank(uint32_t bytes, uint8_t bank) { (void) bank; return bump(bytes); }
void *dynAllocate(int32_t bytes) { return bump((unsigned int) bytes); }
void *dynAllocateMatrix(void) { return bump(64); }
int32_t viGetX(void) { return 440; }
int32_t viGetY(void) { return 330; }
int32_t get_pc_buffer_remaining_value(void *name) { (void) name; return 0x1000; }

/* the synthetic animation segment (see the head comment) */
static void anim_segment(uint8_t *dst, uint32_t len)
{
    unsigned int off[2];
    int i;
    off[0] = (unsigned int) (uintptr_t) ANIM_DATA_bond_eye_walk;
    off[1] = (unsigned int) (uintptr_t) ANIM_DATA_bond_eye_fire;
    memset(dst, 0, len);
    for (i = 0; i < 2; i++) {
#if UINTPTR_MAX > 0xffffffffu
        dst[off[i] + 4] = (uint8_t) (FRAMES >> 8);
        dst[off[i] + 5] = (uint8_t) FRAMES;
#else
        dst[off[i] + 4] = (uint8_t) FRAMES;
        dst[off[i] + 5] = (uint8_t) (FRAMES >> 8);
#endif
    }
}

void romCopy(void *dst, void *src, uint32_t len)
{
    if ((uintptr_t) src == (uintptr_t) _animation_dataSegmentRomStart) {
        anim_segment(dst, len);             /* the loader's copy: not a checked operand */
        return;
    }
    if (g_roms < MAX_CALLS) {
        g_rom[g_roms].dst = (uintptr_t) dst;
        g_rom[g_roms].src = (uintptr_t) src;
        g_rom[g_roms].len = len;
    }
    g_roms++;
}

void rle_expand_8bit(void *src, void *dst)
{
    g_rle_src = (uintptr_t) src;
    g_rle_dst = (uintptr_t) dst;
    g_rles++;
}

void modelSetAnimation(void *model, void *anim, int32_t flip, float startframe, float speed, float merge)
{
    (void) flip; (void) speed; (void) merge;
    if (g_anims < MAX_CALLS) {
        g_anim[g_anims].model = model;
        g_anim[g_anims].anim = (uintptr_t) anim;
        g_anim[g_anims].startframe = startframe;
    }
    g_anims++;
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

/* ---- display-list reading ---- */
static gfx_t *g_dl;
#define DL_CMDS ((1u << 20) / sizeof(gfx_t))

static gfx_t *dl_begin(void)
{
    g_dl = bump(1u << 20);
    return g_dl;
}

static int dl_ends(gfx_t *end, const char *what)
{
    char line[200];
    int ok = end != NULL && end > g_dl && end <= g_dl + DL_CMDS;
    snprintf(line, sizeof line, "%s: the display list ends inside its buffer", what);
    ck(ok, line);
    return ok;
}

static void ck_rom(int i, uintptr_t dst, const char *rom, uint32_t len, const char *what)
{
    char line[240];
    int ok = i < g_roms && g_rom[i].dst == dst && g_rom[i].src == (uintptr_t) rom && g_rom[i].len == len;
    snprintf(line, sizeof line, "%s: romCopy %d targets %p (got %p, src %p, len 0x%x)", what, i, (void *) dst,
             i < g_roms ? (void *) g_rom[i].dst : NULL, i < g_roms ? (void *) g_rom[i].src : NULL,
             i < g_roms ? g_rom[i].len : 0u);
    ck(ok, line);
}

static uint32_t align64(uintptr_t n) { return (uint32_t) ((n + 0x3F) & ~(uintptr_t) 0x3F); }

/* the folder image: compressed copy after the image, expanded into it, and
 * every texture load of the background drawn from it */
static void ck_folder(int rom_index, uint8_t *image, const char *what)
{
    char line[240];
    gfx_t *dl, *end, *c;
    int loads = 0, outside = 0;
    uint8_t top[16] = { 0 }, bottom[16] = { 0 };
    ck_rom(rom_index, (uintptr_t) (image + FOLDER_IMAGE), unknown2, align64((uintptr_t) (unknown2_end - unknown2)), what);
    snprintf(line, sizeof line, "%s: rle_expand_8bit %p -> %p (got %p -> %p)", what,
             (void *) (image + FOLDER_IMAGE), (void *) image, (void *) g_rle_src, (void *) g_rle_dst);
    ck(g_rles == 1 && g_rle_src == (uintptr_t) (image + FOLDER_IMAGE) && g_rle_dst == (uintptr_t) image, line);
    dl = dl_begin();
    end = titleRenderFolderMenuBackground(dl, 0, top, bottom);
    if (!dl_ends(end, what)) return;
    for (c = dl; c < end; c++) {
        if (((c->w0 >> 24) & 0xffu) != 0xFD) continue;
        loads++;
        if (c->w1 < (uintptr_t) image || c->w1 >= (uintptr_t) (image + FOLDER_IMAGE)) outside++;
    }
    snprintf(line, sizeof line, "%s: %d background texture loads, %d outside the expanded image", what, loads, outside);
    ck(loads > 0 && outside == 0, line);
}

/* ---- scenarios ---- */
static int scen_rare(void)
{
    char line[200];
    gfx_t *dl, *end, *c;
    int seg = 0, low = 0;
    init_menu02_rarelogo();
    ck_rom(0, (uintptr_t) g_intro, _rarewarelogoSegmentRomStart,
           align64((uintptr_t) (_rarewarelogoSegmentEnd - _rarewarelogoSegmentStart)), "init_menu02_rarelogo");
    dl = dl_begin();
    end = constructor_menu02_rareware(dl);
    if (dl_ends(end, "constructor_menu02_rareware")) {
        for (c = dl; c < end; c++) {
            if (c->w1 == (uintptr_t) g_intro) seg++;
            if (c->w1 != (uintptr_t) g_intro && (uint32_t) c->w1 == (uint32_t) (uintptr_t) g_intro) low++;
        }
        snprintf(line, sizeof line, "constructor_menu02_rareware: %d command(s) carry the logo copy's whole address, %d its low half", seg, low);
        ck(seg >= 1 && low == 0, line);
    }
    return done();
}

static int scen_folder(void)
{
    walletinst[0] = bump(16);       /* load_walletbond: the wallet model is already loaded */
    init_menu05_fileselect();
    ck_folder(0, g_intro + 4096 * 10, "init_menu05_fileselect");
    return done();
}

static int scen_barrel(void)
{
    char line[240];
    gfx_t *c;
    int16_t *v = (int16_t *) g_intro;
    int i, hits = 0, bad = 0;
    uint8_t *after = g_intro + 0x200 + 32 * sizeof(gfx_t);
    void *walk_node = bump(16);
    fx_set_switch(0, 3, walk_node);
    init_menu03_gunbarrel();
    ck(v[0] == 0 && v[1] == -64, "createGunbarrelRenderHole: the first aperture vertex (0,-64) lies at the buffer itself");
    snprintf(line, sizeof line, "gunbarrelgfxListPointer is buffer + 0x200 (%p)", gunbarrelgfxListPointer);
    ck(gunbarrelgfxListPointer == g_intro + 0x200, line);
    for (c = (gfx_t *) (g_intro + 0x200), i = 0; i < 32 && ((c->w0 >> 24) & 0xffu) != 0xB8; c++, i++) {
        uintptr_t off = c->w1 - (uintptr_t) g_intro;
        if (((c->w0 >> 24) & 0xffu) != 0x04) continue;
        if (c->w1 >= (uintptr_t) g_intro && off < 31 * fx_vtx_bytes() && off % (14 * fx_vtx_bytes()) == 0) hits++;
        else bad++;
    }
    snprintf(line, sizeof line, "sub_GAME_7F01BFF8: %d vertex load(s) name the aperture vertices, %d name something else", hits, bad);
    ck(hits == 2 && bad == 0, line);
    ck_folder(0, after, "initializeGunBarrelIntro");
    {
#if UINTPTR_MAX > 0xffffffffu
        uintptr_t want = (uintptr_t) sl_anim_from_offset((uintptr_t) ANIM_DATA_bond_eye_walk);
        const char *kind = "decoded record";
#else
        uintptr_t want = (uintptr_t) (g_table + (uintptr_t) ANIM_DATA_bond_eye_walk);
        const char *kind = "table entry";
#endif
        /* title.c: start = count - 0x44, += count while negative */
        int start = FRAMES - 0x44;
        while (start < 0) start += FRAMES;
        snprintf(line, sizeof line, "the walk animation is the %s %p (got %p), %u frames",
                 kind, (void *) want, g_anims ? (void *) g_anim[0].anim : NULL,
                 g_anims ? fx_anim_frames((void *) g_anim[0].anim) : 0u);
        ck(g_anims == 1 && g_anim[0].model == fx_model(0) && g_anim[0].anim == want
           && fx_anim_frames((void *) want) == FRAMES, line);
        snprintf(line, sizeof line, "the walk starts at frame %d, from the true frame count (got %.0f)",
                 start, g_anims ? (double) g_anim[0].startframe : -1.0);
        ck(g_anims == 1 && g_anim[0].startframe == (float) start, line);
    }
    ck(chrModelInstance == fx_model(0) && gunModelInstance == fx_model(1) && fx_attached(1) == fx_model(0)
       && fx_attached_node(1) == walk_node, "the gun model hangs off the character model's switch 3");
    return done();
}

static int scen_eyefire(void)
{
    char line[240];
    gfx_t *dl, *end;
    void *mtx = bump(64);
    chrModelInstance = fx_model(0);
    gunModelInstance = fx_model(1);
    gunbarrelTimer = 136;               /* BOND_EYE_ANIM_START - 1 (NTSC) */
    dl = dl_begin();
    end = sub_GAME_7F007F30(dl, 1, mtx);
    snprintf(line, sizeof line, "sub_GAME_7F007F30: the fire animation is the table entry %p (got %p)",
             (void *) (g_table + (uintptr_t) ANIM_DATA_bond_eye_fire), g_anims ? (void *) g_anim[0].anim : NULL);
    ck(gunbarrelTimer == 137 && g_anims == 1 && g_anim[0].model == fx_model(0)
       && g_anim[0].anim == (uintptr_t) (g_table + (uintptr_t) ANIM_DATA_bond_eye_fire), line);
    ck(end == dl, "sub_GAME_7F007F30: returns the list it was given (the model draws are not linked)");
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
    /* a non-zero low half, so a truncated copy of the address is a distinct,
     * recognisable value (0x00012340) rather than 0 */
    (void) bump(0x12340);
    g_intro = bump(INTRO_BYTES);
    ptr_logo_and_walletbond_DL = g_intro;
    alloc_load_expand_ani_table();          /* the game's loader, into the test heap */
    g_table = ptr_animation_table;
    fx_models(bump);
    printf("  [%s] intro buffer at %p, animation table at %p\n", s, (void *) g_intro, (void *) g_table);
#if UINTPTR_MAX > 0xffffffffu
    ck((uintptr_t) g_intro > 0xffffffffu && (uintptr_t) g_table > 0xffffffffu, "the intro buffer and the animation table lie above 4 GB");
#endif
    if (!strcmp(s, "rare")) return scen_rare();
    if (!strcmp(s, "folder")) return scen_folder();
    if (!strcmp(s, "barrel")) return scen_barrel();
    if (!strcmp(s, "eyefire")) return scen_eyefire();
    printf("FAIL  unknown scenario '%s'\n", s);
    return 2;
}
