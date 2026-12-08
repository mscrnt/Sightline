/* Menu text and font pointers, checked on the game's OWN compiled objects with
 * both fonts, every language string and the player records in memory
 * committed ABOVE 4 GB on Win64 (tools/windows/test-menu-text.ps1 links
 * build\win64's or build\win32's src_game_options.o, src_game_front.o,
 * src_game_mpmenu.o, src_game_textrelated.o, src_native_sl_brief_plan.o and
 * segments.o).
 *
 * The fonts are loaded by the game's own load_font_tables from a synthetic
 * font file in the documented layout ("images text and font/Fonts/ASCII Font
 * table entries.txt": 13 x 13 kerning words, then 94 0x18-byte records whose
 * +0x14 word is the glyph's offset in the file). langGet hands out strings of
 * '~' only, each at a fresh address above 4 GB; no menu prints '~' on its
 * own. A scenario passes when the display list it builds loads the '~'
 * glyph's pixels from the font that path draws with: the string pointer, the
 * font table pointer and the glyph pointer were all followed at full width.
 * Every G_SETTIMG the list carries must name a glyph of a loaded font.
 *
 *   fonts      load_font_tables: both tables and every glyph lie in the heap
 *   abort      draw_abort_cancel_confirm        (options.c)
 *   mission    draw_text_mission_status         (options.c)
 *   qwatch     draw_text_q_watch_v201_beta      (options.c)
 *   dual       display_text_buttons_dual_control -> draw_options_labels
 *   gameopts   draw_watch_game_options_page     (options.c)
 *   inventory  draw_watch_inventory_page        (options.c)
 *   unusedinv  unused_draw_watch_inventory_page (options.c; no caller, driven directly)
 *   front      frontPrintText and display_aligned_white_text_to_screen
 *   nocont     constructor_menu16_nocontrollers (front.c)
 *   brief      sl_brief_plan_draw, the native FONT/FONT_CHARS macros
 *   mpkills    mp_watch_menu_display, KILLS page ("P<n> KILLS")
 *   mplosses   mp_watch_menu_display, LOSSES page
 *   mpawards   mpCalculateAwards stores langGet results in the player
 *              records; the weapon-of-choice page draws them
 * One scenario per process: the .ps1 runs each, so a pre-change object that
 * faults on a truncated address fails its scenario instead of the run.
 * No game data is read. */
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef struct { uintptr_t w0, w1; } gfx_t;                 /* native Gfx */

/* the game (declared here, so the same program drives pre-change objects) */
void load_font_tables(void);
extern void *ptrFontBankGothic, *ptrFontBankGothicChars, *ptrFontZurichBold, *ptrFontZurichBoldChars;
gfx_t *draw_abort_cancel_confirm(gfx_t *gdl);
gfx_t *draw_text_mission_status(gfx_t *gdl);
gfx_t *draw_text_q_watch_v201_beta(gfx_t *gdl);
gfx_t *display_text_buttons_dual_control(gfx_t *gdl);
gfx_t *draw_watch_game_options_page(gfx_t *gdl, void *mtx);
gfx_t *draw_watch_inventory_page(gfx_t *gdl, void *mtx);
gfx_t *unused_draw_watch_inventory_page(gfx_t *gdl, void *mtx);
gfx_t *frontPrintText(gfx_t *gdl, int32_t *x, int32_t *y, char *text, intptr_t chars, intptr_t font,
                      int32_t colour, int32_t view_x, int32_t view_y, int32_t arg9, int32_t arga);
gfx_t *display_aligned_white_text_to_screen(gfx_t *dl, int32_t x, int32_t y, int32_t halign, int32_t valign,
                                            uint8_t *text, intptr_t chars, intptr_t font);
gfx_t *constructor_menu16_nocontrollers(gfx_t *dl);
gfx_t *sl_brief_plan_draw(gfx_t *dl, int32_t stage_id, int32_t page, int32_t text_y);
gfx_t *mp_watch_menu_display(gfx_t *gdl);
void mpCalculateAwards(int32_t gameoverdelay);
extern char _fontbankgothicSegmentRomStart[], _fontzurichboldSegmentRomStart[];
extern char _fontbankgothicSegmentStart[], _fontbankgothicSegmentEnd[];
extern char _fontzurichboldSegmentStart[], _fontzurichboldSegmentEnd[];
/* the fixture (test-menu-text-fixture.c, built with the game's headers) */
void fx_players(int n, void *(*alloc)(unsigned int bytes));
intptr_t fx_award(int i, int second);
void fx_menu(int i, int which);
void fx_control_type(int t);
void *fx_glyph(int zurich, int k);
int fx_egypt(void);
int fx_briefing_q(void);
unsigned int fx_player_bytes(void);
void set_cur_player(int32_t i);

#define HEAP_BYTES  (32u << 20)
#define KERN_BYTES  (13 * 13 * 4)
#define TABLE_BYTES (KERN_BYTES + 94 * 24)
#define GLYPH_W     8
#define GLYPH_H     8
#define TILDE       ('~' - 0x21)    /* the glyph only langGet's strings use */

static uint8_t *g_heap, *g_bump, *g_text, *g_text_end;
static uint8_t *g_rom_font[2];
static uint32_t g_rom_len[2];
static int g_fail, g_checks, g_lang_calls;
static uintptr_t g_lang_last;

static void ck(int cond, const char *what)
{
    g_checks++;
    if (!cond) g_fail++;
    printf("  %s  %s\n", cond ? "ok  " : "FAIL", what);
}

static int done(void)
{
    printf("menu text: %d checks, %d failed\n", g_checks, g_fail);
    return g_fail ? 1 : 0;
}

static int in_heap(const void *p, size_t n)
{
    return (const uint8_t *) p >= g_heap && (const uint8_t *) p + n <= g_heap + HEAP_BYTES;
}

static void *bump(unsigned int bytes)
{
    uint8_t *p = g_bump;
    g_bump += (bytes + 0xF) & ~0xFu;
    if (g_bump > g_text) { printf("FAIL  test heap exhausted\n"); exit(2); }
    memset(p, 0, bytes);
    return p;
}

/* ---- what the game's platform layer and other objects would supply ---- */
uintptr_t osVirtualToPhysical(void *a) { return (uintptr_t) a; }   /* shim: identity */
void *mempAllocBytesInBank(uint32_t bytes, uint8_t bank) { (void) bank; return bump(bytes); }
void *dynAllocate(int32_t bytes) { return bump((unsigned int) bytes); }
void *dynAllocateMatrix(void) { return bump(64); }
void *dynAllocateVertices(int32_t n) { return bump((unsigned int) n * 16u); }
int32_t viGetX(void) { return 440; }
int32_t viGetY(void) { return 330; }
int32_t viGetViewLeft(void) { return 0; }
int32_t viGetViewTop(void) { return 0; }
int32_t viGetViewWidth(void) { return 440; }
int32_t viGetViewHeight(void) { return 330; }
uint32_t randomGetNext(void) { static uint32_t r = 7; r = r * 1103515245u + 12345u; return r >> 8; }
int32_t check_watch_page_transistion_running(void) { return 0; }
int32_t joyGetConnectedControllers(void) { return 0; }
uint8_t *langGet(int32_t id);
/* the inventory's names: bondinv.c reads them through langGet */
int32_t bondinvCountTotalItemsInInv(void) { return 2; }
char *bondinvGetNameByIndex(int32_t i) { return (char *) langGet(i); }
char *bondinvGetLongNameByIndex(int32_t i) { return (char *) langGet(i); }

/* langGet: a fresh string of '~' above 4 GB for every call */
uint8_t *langGet(int32_t id)
{
    uint8_t *s = g_text + (size_t) g_lang_calls * 16u;
    (void) id;
    if (s + 16 > g_text_end) { printf("FAIL  string area exhausted\n"); exit(2); }
    memcpy(s, "~~~~", 5);
    g_lang_calls++;
    g_lang_last = (uintptr_t) s;
    return s;
}

static int was_lang_string(uintptr_t p)
{
    return p >= (uintptr_t) g_text && p < (uintptr_t) g_text + (size_t) g_lang_calls * 16u && (p - (uintptr_t) g_text) % 16u == 0;
}

void sl_fatalf(const char *fmt, unsigned value)
{
    printf("FAIL  sl_fatalf: ");
    printf(fmt, value);
    exit(3);
}

void sl_swap_words(void *p, uint32_t nwords)          /* the x86 font path */
{
    uint8_t *b = p;
    uint32_t i;
    for (i = 0; i < nwords; i++, b += 4) {
        uint8_t t0 = b[0], t1 = b[1];
        b[0] = b[3]; b[1] = b[2]; b[2] = t1; b[3] = t0;
    }
}

/* romCopy(target, rom address, size): the two font files, into the heap */
void romCopy(void *dst, void *src, uint32_t size)
{
    int f;
    for (f = 0; f < 2; f++) {
        char *rom = f ? _fontzurichboldSegmentRomStart : _fontbankgothicSegmentRomStart;
        if ((uintptr_t) src == (uintptr_t) rom && size == g_rom_len[f]) {
            if (!in_heap(dst, size)) { ck(0, "romCopy: the font's destination is a whole heap address"); exit(done()); }
            memcpy(dst, g_rom_font[f], size);
            return;
        }
    }
    ck(0, "romCopy: a ROM range the test provides");
    exit(done());
}

/* ---- synthetic data ---- */
static void be32(uint8_t *p, uint32_t v)
{
    p[0] = (uint8_t) (v >> 24); p[1] = (uint8_t) (v >> 16); p[2] = (uint8_t) (v >> 8); p[3] = (uint8_t) v;
}

static void make_fonts(void)
{
    int f, i;
    for (f = 0; f < 2; f++) {
        uint32_t len = (uint32_t) ((f ? _fontzurichboldSegmentEnd : _fontbankgothicSegmentEnd)
                                 - (f ? _fontzurichboldSegmentStart : _fontbankgothicSegmentStart));
        uint8_t *rom = calloc(1, len);
        if (len < TABLE_BYTES + 94 * GLYPH_W * GLYPH_H || rom == NULL) { printf("FAIL  font segment size %u\n", len); exit(2); }
        for (i = 0; i < 94; i++) {
            uint8_t *rec = rom + KERN_BYTES + i * 24;
            be32(rec + 0, (uint32_t) (i + 0x21));               /* index: an ASCII glyph */
            be32(rec + 4, 0);                                   /* baseline */
            be32(rec + 8, GLYPH_H);
            be32(rec + 12, GLYPH_W);
            be32(rec + 16, 0);                                  /* kerning index */
            be32(rec + 20, TABLE_BYTES + i * GLYPH_W * GLYPH_H);
            memset(rom + TABLE_BYTES + i * GLYPH_W * GLYPH_H, 0x40 + i, GLYPH_W * GLYPH_H);
        }
        g_rom_font[f] = rom;
        g_rom_len[f] = len;
    }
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

static gfx_t *dl_begin(void)
{
    g_dl = bump(1u << 20);
    return g_dl;
}

/* every G_SETTIMG names a glyph of a loaded font; returns how many name
 * glyph k of font `zurich` (-1: either font) */
static int dl_check(gfx_t *end, int zurich, int k, const char *what)
{
    gfx_t *c;
    int settimg = 0, stray = 0, hits = 0, f, j;
    char line[200];
    if (end == NULL || end < g_dl || end > g_dl + (1u << 20) / sizeof(gfx_t)) {
        snprintf(line, sizeof line, "%s: the display list ends inside its buffer", what);
        ck(0, line);
        return 0;
    }
    for (c = g_dl; c < end; c++) {
        int found = 0;
        if (((c->w0 >> 24) & 0xffu) != 0xFD) continue;
        settimg++;
        for (f = 0; f < 2 && !found; f++)
            for (j = 0; j < 94 && !found; j++)
                if (c->w1 == (uintptr_t) fx_glyph(f, j)) {
                    found = 1;
                    if (j == k && (zurich < 0 || zurich == f)) hits++;
                }
        if (!found) stray++;
    }
    snprintf(line, sizeof line, "%s: %d texture loads, each names a loaded glyph", what, settimg);
    ck(settimg > 0 && stray == 0, line);
    return hits;
}

static void expect_tilde(gfx_t *end, int zurich, const char *what)
{
    char line[200];
    int hits = dl_check(end, zurich, TILDE, what);
    snprintf(line, sizeof line, "%s: %d loads of the %s '~' glyph (the strings langGet handed out, %d call(s))",
             what, hits, zurich ? "ZurichBold" : "BankGothic", g_lang_calls);
    ck(hits > 0 && g_lang_calls > 0, line);
}

/* ---- scenarios ---- */
static int scen_fonts(void)
{
    int f, k, ok = 1;
    ck(in_heap(ptrFontBankGothic, 1) && in_heap(ptrFontZurichBold, 1)
       && in_heap(ptrFontBankGothicChars, 1) && in_heap(ptrFontZurichBoldChars, 1),
       "both font tables and their glyph records lie in the heap");
    for (f = 0; f < 2; f++)
        for (k = 0; k < 94; k++) {
            uint8_t *px = fx_glyph(f, k);
            if (!in_heap(px, GLYPH_W * GLYPH_H) || px[0] != (uint8_t) (0x40 + k) || px[GLYPH_W * GLYPH_H - 1] != (uint8_t) (0x40 + k)) ok = 0;
        }
    ck(ok, "every glyph pointer of both fonts names its own pixels in the heap");
    return done();
}

static int scen_options(const char *s)
{
    gfx_t *end = NULL;
    void *mtx = bump(64);
    gfx_t *dl = dl_begin();
    if (!strcmp(s, "abort")) end = draw_abort_cancel_confirm(dl);
    else if (!strcmp(s, "mission")) end = draw_text_mission_status(dl);
    else if (!strcmp(s, "qwatch")) end = draw_text_q_watch_v201_beta(dl);
    else if (!strcmp(s, "dual")) end = display_text_buttons_dual_control(dl);
    else if (!strcmp(s, "gameopts")) end = draw_watch_game_options_page(dl, mtx);
    else if (!strcmp(s, "inventory")) end = draw_watch_inventory_page(dl, mtx);
    else if (!strcmp(s, "unusedinv")) end = unused_draw_watch_inventory_page(dl, mtx);
    expect_tilde(end, 0, s);
    return done();
}

static int scen_front(void)
{
    int32_t x = 40, y = 40;
    gfx_t *end;
    gfx_t *dl = dl_begin();
    end = frontPrintText(dl, &x, &y, (char *) langGet(0), (intptr_t) ptrFontZurichBoldChars,
                         (intptr_t) ptrFontZurichBold, 0xFF, viGetX(), viGetY(), 0, 0);
    expect_tilde(end, 1, "frontPrintText");
    dl = dl_begin();
    end = display_aligned_white_text_to_screen(dl, 200, 100, 1, 1, langGet(0),
                                               (intptr_t) ptrFontZurichBoldChars, (intptr_t) ptrFontZurichBold);
    expect_tilde(end, 1, "display_aligned_white_text_to_screen");
    return done();
}

static int scen_nocont(void)
{
    gfx_t *dl = dl_begin();
    expect_tilde(constructor_menu16_nocontrollers(dl), 1, "constructor_menu16_nocontrollers");
    return done();
}

static int scen_brief(void)
{
    gfx_t *dl = dl_begin();
    gfx_t *end = sl_brief_plan_draw(dl, fx_egypt(), fx_briefing_q(), 50);
    int hits = dl_check(end, 1, 'A' - 0x21, "sl_brief_plan_draw");
    ck(hits > 0, "sl_brief_plan_draw: its caption loads ZurichBold's 'A' through FONT/FONT_CHARS");
    return done();
}

static int scen_mp(int which)
{
    static const char *names[] = { "mp KILLS page", "mp LOSSES page", "mp weapon-of-choice page" };
    gfx_t *dl, *end;
    fx_players(2, bump);
    if (which == 2) {
        int i, s, set = 0, ok = 1;
        mpCalculateAwards(0);
        for (i = 0; i < 2; i++)
            for (s = 0; s < 2; s++) {
                intptr_t v = fx_award(i, s);
                if (v != 0) { set++; if (!was_lang_string((uintptr_t) v)) ok = 0; }
            }
        {
            char line[200];
            snprintf(line, sizeof line, "mpCalculateAwards: %d award text field(s) set, each the whole langGet address", set);
            ck(set > 0 && ok, line);
        }
    }
    fx_menu(0, which);
    set_cur_player(0);
    dl = dl_begin();
    end = mp_watch_menu_display(dl);
    expect_tilde(end, 0, names[which]);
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
    g_text = g_heap + HEAP_BYTES - (1u << 20);
    g_text_end = g_heap + HEAP_BYTES;
    printf("  [%s] heap at %p\n", s, (void *) g_heap);
#if UINTPTR_MAX > 0xffffffffu
    ck((uintptr_t) g_heap > 0xffffffffu, "the heap lies above 4 GB");
#endif
    make_fonts();
    fx_players(1, bump);
    fx_control_type(0);
    load_font_tables();
    if (!strcmp(s, "fonts")) return scen_fonts();
    if (!strcmp(s, "abort") || !strcmp(s, "mission") || !strcmp(s, "qwatch") || !strcmp(s, "dual")
        || !strcmp(s, "gameopts") || !strcmp(s, "inventory") || !strcmp(s, "unusedinv")) return scen_options(s);
    if (!strcmp(s, "front")) return scen_front();
    if (!strcmp(s, "nocont")) return scen_nocont();
    if (!strcmp(s, "brief")) return scen_brief();
    if (!strcmp(s, "mpkills")) return scen_mp(0);
    if (!strcmp(s, "mplosses")) return scen_mp(1);
    if (!strcmp(s, "mpawards")) return scen_mp(2);
    printf("FAIL  unknown scenario '%s'\n", s);
    return 2;
}
