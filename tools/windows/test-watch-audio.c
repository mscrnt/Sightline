/* The WATCH's AUDIO child page, checked on the game's OWN compiled objects:
 * the navigation into it and back, its three slider rows at their boundaries,
 * what each edit applies live, and where each value is persisted
 * (tools/windows/test-watch-audio.ps1 links build\win64's or build\win32's
 * src_game_options.o, src_game_file2.o, src_game_crc.o,
 * src_game_sl_ported_asm.o, src_platform_sl_settings.o and
 * src_platform_sl_audio.o).
 *
 * WHAT IS REAL HERE. The page itself: the view table and its navigation
 * (options.c sl_sightline_view / _row_count / _row_kind / _row_label /
 * _click / _slide / _back), the game's two volumes and their percent grid
 * (sl_game_volume_*, set_mTrack2Vol, sub_GAME_7F0A91A0), the host output gain
 * and its settings row (sl_audio.c sl_master_volume_*, sl_settings.c), the
 * cartridge's own watch-close commit (file2.c fileClearSavefileForFolder ->
 * fileSaveSettingsForFolder) and the loader that reads it back
 * (fileLoadSettingsForFolder), with crc.c's real CRC underneath. Every other
 * symbol the objects reference is a placeholder (see the .ps1).
 *
 * WHAT THE TEST SUPPLIES: the two volume appliers and the music track
 * appliers, so "audible now" is measured rather than argued; the EEPROM writer
 * and the pad layer's pak probe, so writes can be counted; selected_folder_num;
 * and sl_settings_sync_from_game, which the cartridge commit calls.
 *
 *   selfcheck  the settings-file reader's own cases (LF, CRLF, negatives)
 *   nav      sightline -> audio -> back, with the rows in order
 *   sliders  the three rows through the shipped slide and click, 0 and full
 *   live     what one edit applies, and what it leaves alone
 *   hold     a held master drag writes config.ini once, at the release
 *   click    a quick click leaves no hold open
 *   persist  music and effects at the watch close, master in the settings file,
 *            both read back by the real loaders
 *
 * One scenario per process: the .ps1 runs each. The settings file is a scratch
 * file named through SL_CONFIG; no player data is read or written and the game
 * is not started. */
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* ---- the production interface under test ---- */
int32_t     sl_sightline_view(void);
int32_t     sl_sightline_row_count(void);
int32_t     sl_sightline_row_kind(int32_t row);
const char *sl_sightline_row_label(int32_t row);
void        sl_sightline_click(int32_t row, int32_t value);
void        sl_sightline_slide(int32_t row, float t);
/* options.h: void sl_sightline_slide_release(void) - checked against that
 * declaration, so nothing here is left to an implicit prototype. */
void        sl_sightline_slide_release(void);
void        sl_sightline_back(void);
int32_t     sl_sightline_child_open(void);
void        sl_reset_sightline_row_index(void);
int32_t     sl_game_volume_pct(int32_t which);
void        sl_game_volume_set_pct(int32_t which, int32_t pct);
int32_t     sl_master_volume(void);
void        sl_master_volume_set(int32_t pct);
uint16_t    get_mTrack2Vol(void);
void        sl_settings_init(void);
int32_t     sl_settings_active(void);
int32_t     sl_settings_get(int32_t id);
const char *sl_settings_path(void);
void        fileLoadSettingsForFolder(int32_t folder);

/* ---- the shared fixture (test-front-audio-fixture.c, game headers) ---- */
void     fx_saves_init(int folder, int music_byte, int sfx_byte);
int      fx_save_music_byte(int folder);
int      fx_save_sfx_byte(int folder);
void     fx_live_set(int music, int sfx);
int      fx_live_music(void);
int      fx_live_sfx(void);
int      fx_expand(int byte);
int      fx_gvol_music(void);
int      fx_gvol_fx(void);
int      fx_gvol_step(void);
void     fx_player_zeroed(void);
void     fx_cartridge_commit(void);

/* options.h's own row kinds and view ids, repeated so a renumbering there is
 * caught here rather than silently agreed with. */
#define WROW_VALUE_MASTER 29
#define WROW_VALUE_MUSIC  30
#define WROW_VALUE_FX     31
#define WROW_BACK         7
#define WROW_SUBMENU      0
#define WVIEW_SIGHTLINE   0
#define WVIEW_AUDIO       6
/* The MASTER VOLUME row's id comes from the REAL header, never from a number
 * written out here: the row list is index-==-enum and append-only, so a
 * hardcoded index silently reads whichever row later took that slot (measured:
 * 28 is wheel_slot_1, and the master row is further down). The resolved id is
 * also checked against sl_master_volume(), the production read of that row, so
 * the two cannot drift apart unnoticed. */
#include "../../src/platform/sl_settings.h"
#define SET_MASTER_VOLUME SL_SET_MASTER_VOLUME
#define MASTER_STEP       SL_MASTER_VOLUME_STEP
#define GVOL_MUSIC        0
#define GVOL_FX           1
#define FOLDER_UNDER_TEST 1

static int g_fail, g_checks;

static void ck(int cond, const char *what)
{
    g_checks++;
    if (!cond) g_fail++;
    printf("  %s  %s\n", cond ? "ok  " : "FAIL", what);
}

static void ckv(int cond, const char *what, long got, long want)
{
    char line[220];
    snprintf(line, sizeof line, "%s (got %ld, want %ld)", what, got, want);
    ck(cond, line);
}

static int done(void)
{
    printf("watch audio: %d checks, %d failed\n", g_checks, g_fail);
    return g_fail ? 1 : 0;
}

/* ---- what the game's other objects would supply ---- */

int32_t selected_folder_num = FOLDER_UNDER_TEST;

static int g_sfx_applied;
static int g_track1, g_track2;
static int g_track2_calls, g_sfx_calls;
static int g_sync_calls;
static int g_writes;

void sndApplyVolumeAllSfxSlot(uint16_t v)      { g_sfx_applied = v; g_sfx_calls++; }
uint16_t sndGetSfxSlotFirstNaturalVolume(void) { return (uint16_t) g_sfx_applied; }
void musicTrack1ApplySeqpVol(uint16_t v)       { g_track1 = v; }
void musicTrack2ApplySeqpVol(uint16_t v)       { g_track2 = v; g_track2_calls++; }
void sl_settings_sync_from_game(void)          { g_sync_calls++; }
int32_t joyGamePakProbe(void)                  { return 1; }
void joyGamePakLongWrite(uint32_t addr, void *buf, uint32_t len)
{
    (void) addr; (void) buf; (void) len;
    g_writes++;
}

/* ---- the page, reached the way a player reaches it ---- */

/* The row of the view in force whose label is `label`, or -1. */
static int row_of(const char *label)
{
    int i, n = sl_sightline_row_count();

    for (i = 0; i < n; i++)
        if (strcmp(sl_sightline_row_label(i), label) == 0) return i;
    return -1;
}

/* SIGHTLINE -> AUDIO through the shipped click, not by setting a view id. */
static int open_audio(void)
{
    int row;

    sl_reset_sightline_row_index();
    row = row_of("audio\n");
    if (row < 0) return -1;
    sl_sightline_click(row, -1);
    return row;
}

static void setup(void)
{
    fx_saves_init(FOLDER_UNDER_TEST, 0xFF, 0xFF);
    selected_folder_num = FOLDER_UNDER_TEST;
    fx_player_zeroed();             /* the getters the commit path reads are real */
    g_writes = 0; g_sync_calls = 0;
    g_track2_calls = g_sfx_calls = 0;
}

/* NAVIGATION: the page is reachable and leavable, and its rows are the three
 * volumes in order with BACK last. */
static void test_nav(void)
{
    int row, back;

    setup();
    sl_reset_sightline_row_index();
    ckv(sl_sightline_view() == WVIEW_SIGHTLINE, "nav: the watch opens on the SIGHTLINE page",
        sl_sightline_view(), WVIEW_SIGHTLINE);
    ckv(sl_sightline_child_open() == 0, "nav: no child is open there", sl_sightline_child_open(), 0);

    row = row_of("audio\n");
    ck(row >= 0, "nav: the SIGHTLINE page carries an audio row");
    if (row < 0) return;
    ckv(sl_sightline_row_kind(row) == WROW_SUBMENU, "nav: that row is a sub-menu row",
        sl_sightline_row_kind(row), WROW_SUBMENU);

    sl_sightline_click(row, -1);
    ckv(sl_sightline_view() == WVIEW_AUDIO, "nav: a press on it opens the AUDIO child",
        sl_sightline_view(), WVIEW_AUDIO);
    ckv(sl_sightline_child_open() == 1, "nav: the page reports a child open",
        sl_sightline_child_open(), 1);
    ckv(sl_sightline_row_count() == 4, "nav: the child carries four rows",
        sl_sightline_row_count(), 4);
    ck(strcmp(sl_sightline_row_label(0), "master\n") == 0, "nav: row 0 is master");
    ck(strcmp(sl_sightline_row_label(1), "music\n") == 0, "nav: row 1 is music");
    ck(strcmp(sl_sightline_row_label(2), "effects\n") == 0, "nav: row 2 is effects");
    ck(strcmp(sl_sightline_row_label(3), "back\n") == 0, "nav: row 3 is back");
    ckv(sl_sightline_row_kind(0) == WROW_VALUE_MASTER, "nav: row 0's kind is the master volume row",
        sl_sightline_row_kind(0), WROW_VALUE_MASTER);
    ckv(sl_sightline_row_kind(1) == WROW_VALUE_MUSIC, "nav: row 1's kind is the music volume row",
        sl_sightline_row_kind(1), WROW_VALUE_MUSIC);
    ckv(sl_sightline_row_kind(2) == WROW_VALUE_FX, "nav: row 2's kind is the effects volume row",
        sl_sightline_row_kind(2), WROW_VALUE_FX);
    back = row_of("back\n");
    ckv(sl_sightline_row_kind(back) == WROW_BACK, "nav: the back row's kind is BACK",
        sl_sightline_row_kind(back), WROW_BACK);

    /* out, by the row and then by the pointer layer's own call */
    sl_sightline_click(back, -1);
    ckv(sl_sightline_view() == WVIEW_SIGHTLINE, "nav: BACK returns to the SIGHTLINE page",
        sl_sightline_view(), WVIEW_SIGHTLINE);
    ckv(sl_sightline_child_open() == 0, "nav: no child is open again", sl_sightline_child_open(), 0);

    sl_sightline_click(row, -1);
    sl_sightline_back();
    ckv(sl_sightline_view() == WVIEW_SIGHTLINE, "nav: sl_sightline_back leaves the child too",
        sl_sightline_view(), WVIEW_SIGHTLINE);
    ckv(g_writes == 0, "nav: navigating writes nothing to the save", g_writes, 0);
}

/* A row's value, through the production reads the draw path uses. */
static int row_pct(int row)
{
    if (sl_sightline_row_kind(row) == WROW_VALUE_MASTER) return sl_master_volume();
    if (sl_sightline_row_kind(row) == WROW_VALUE_MUSIC)  return sl_game_volume_pct(GVOL_MUSIC);
    return sl_game_volume_pct(GVOL_FX);
}

/* THE THREE SLIDERS, driven the way the pointer layer drives them: a fraction
 * along the bar, and the latched step cells. Both boundaries, and the steps at
 * them, so a clamp that wraps or overshoots is caught. */
static void test_sliders(void)
{
    static const float mid[] = { 0.0f, 0.5f, 1.0f, 0.25f };
    static const int want[] = { 0, 50, 100, 25 };
    int r, i;
    char line[220];

    setup();
    sl_settings_init();
    ck(sl_settings_active() == 1, "sliders: the settings store is active (the master row needs it)");
    if (open_audio() < 0) { ck(0, "sliders: the AUDIO child did not open"); return; }

    for (r = 0; r < 3; r++)
    {
        const char *name = sl_sightline_row_label(r);
        int glyphs = (int) strlen(name) - 1;

        for (i = 0; i < (int) (sizeof mid / sizeof mid[0]); i++)
        {
            sl_sightline_slide(r, mid[i]);
            snprintf(line, sizeof line, "sliders: %.*s at %.2f along the bar reads %d%%",
                     glyphs, name, mid[i], want[i]);
            ckv(row_pct(r) == want[i], line, row_pct(r), want[i]);
        }

        /* the bottom: one step down from 0 stays 0 */
        sl_sightline_slide(r, 0.0f);
        sl_sightline_click(r, 0);
        snprintf(line, sizeof line, "sliders: %.*s does not step below 0%%", glyphs, name);
        ckv(row_pct(r) == 0, line, row_pct(r), 0);
        /* and one step up from 0 is exactly one grid step */
        sl_sightline_click(r, 2);
        snprintf(line, sizeof line, "sliders: %.*s steps up from 0%% by one grid step", glyphs, name);
        ckv(row_pct(r) == MASTER_STEP, line, row_pct(r), MASTER_STEP);

        /* the top: one step up from full stays full */
        sl_sightline_slide(r, 1.0f);
        sl_sightline_click(r, 2);
        snprintf(line, sizeof line, "sliders: %.*s does not step above 100%%", glyphs, name);
        ckv(row_pct(r) == 100, line, row_pct(r), 100);
        sl_sightline_click(r, 0);
        snprintf(line, sizeof line, "sliders: %.*s steps down from 100%% by one grid step", glyphs, name);
        ckv(row_pct(r) == 100 - MASTER_STEP, line, row_pct(r), 100 - MASTER_STEP);

        /* out of range is clamped at both ends, not wrapped */
        sl_sightline_slide(r, -1.0f);
        snprintf(line, sizeof line, "sliders: %.*s clamps a fraction below the bar to 0%%", glyphs, name);
        ckv(row_pct(r) == 0, line, row_pct(r), 0);
        sl_sightline_slide(r, 2.0f);
        snprintf(line, sizeof line, "sliders: %.*s clamps a fraction past the bar to 100%%", glyphs, name);
        ckv(row_pct(r) == 100, line, row_pct(r), 100);
    }

    /* the BACK row is not a slider: a slide on it moves nothing */
    {
        int m = sl_master_volume(), mu = sl_game_volume_pct(GVOL_MUSIC), fx = sl_game_volume_pct(GVOL_FX);
        sl_sightline_slide(3, 0.0f);
        ck(sl_master_volume() == m && sl_game_volume_pct(GVOL_MUSIC) == mu
           && sl_game_volume_pct(GVOL_FX) == fx,
           "sliders: a slide on the BACK row changes no value");
    }
}

/* WHAT ONE EDIT DOES LIVE, and what it leaves alone. */
static void test_live(void)
{
    int sfx_before, music_before, master_before, calls;

    setup();
    sl_settings_init();
    if (open_audio() < 0) { ck(0, "live: the AUDIO child did not open"); return; }

    /* MUSIC: audible at once, through the game's own setter */
    g_track2_calls = 0; g_sfx_calls = 0;
    sfx_before = fx_live_sfx();
    sl_sightline_slide(1, 0.5f);
    ckv(fx_live_music() == get_mTrack2Vol(), "live: the music row sets the game's music volume",
        fx_live_music(), get_mTrack2Vol());
    ckv(g_track2 == fx_live_music(), "live: the music edit is applied to the playing track at once",
        g_track2, fx_live_music());
    ck(g_track2_calls > 0, "live: the music edit really called the track applier");
    ckv(fx_live_sfx() == sfx_before, "live: the music edit leaves the effects gain alone",
        fx_live_sfx(), sfx_before);
    ckv(g_sfx_calls == 0, "live: the music edit does not apply an effects volume at all", g_sfx_calls, 0);

    /* EFFECTS: the same, the other way */
    g_track2_calls = 0; g_sfx_calls = 0;
    music_before = fx_live_music();
    sl_sightline_slide(2, 0.25f);
    ckv(g_sfx_applied == fx_live_sfx(), "live: the effects edit is applied to the sfx slots at once",
        g_sfx_applied, fx_live_sfx());
    ck(g_sfx_calls > 0, "live: the effects edit really called the sfx applier");
    ckv(fx_live_music() == music_before, "live: the effects edit leaves the music volume alone",
        fx_live_music(), music_before);
    ckv(g_track2_calls == 0, "live: the effects edit does not touch the music track", g_track2_calls, 0);

    /* MASTER: the host output gain only - no game volume, no save write */
    g_track2_calls = 0; g_sfx_calls = 0;
    music_before = fx_live_music();
    sfx_before = fx_live_sfx();
    master_before = sl_master_volume();
    g_writes = 0;
    sl_sightline_slide(0, 0.6f);
    ckv(sl_master_volume() == 60, "live: the master row sets the host output gain", sl_master_volume(), 60);
    ck(sl_master_volume() != master_before, "live: the master row did move (the check above has teeth)");
    ckv(fx_live_music() == music_before, "live: a master edit leaves the game's music volume alone",
        fx_live_music(), music_before);
    ckv(fx_live_sfx() == sfx_before, "live: a master edit leaves the game's effects volume alone",
        fx_live_sfx(), sfx_before);
    ckv(g_track2_calls + g_sfx_calls == 0, "live: a master edit applies no game volume at all",
        g_track2_calls + g_sfx_calls, 0);
    ckv(g_writes == 0, "live: a master edit writes nothing to the save file", g_writes, 0);

    /* NO PER-STEP SAVE WRITE on this page at all: the watch persists the two
     * game volumes at its close, by Rare's own path (test_persist). */
    g_writes = 0;
    calls = 0;
    for (; calls < 6; calls++)
    {
        sl_sightline_click(1, 0);
        sl_sightline_click(2, 0);
    }
    ckv(g_writes == 0, "live: twelve steps on the two game rows write nothing to the save", g_writes, 0);
}

/* The settings file's current text, or NULL. The file the NEXT LAUNCH reads is
 * the only evidence of a write that this process can see, so every claim about
 * when MASTER is written is made against it. */
static char *settings_text(void)
{
    const char *path = sl_settings_path();
    FILE *f = path ? fopen(path, "rb") : NULL;
    long n;
    char *text;

    if (f == NULL) return NULL;
    fseek(f, 0, SEEK_END);
    n = ftell(f);
    fseek(f, 0, SEEK_SET);
    text = (char *) calloc(1, (size_t) n + 1);
    if (text != NULL && n > 0 && fread(text, 1, (size_t) n, f) != (size_t) n)
        text[0] = '\0';
    fclose(f);
    return text;
}

/* Is "<key>=<value>" a WHOLE LINE of the text? The settings file is opened in
 * binary and written by the host, so the line ending is CRLF here and LF
 * elsewhere, and the last line may have none at all: the match therefore
 * requires a line START before the key (so a different key ENDING in this one
 * does not match) and a line END after the value (so 4 does not match 45).
 * Its own cases are checked by the selfcheck scenario. */
static int text_has_row(const char *text, const char *key, int value)
{
    char needle[96];
    size_t klen;
    const char *p;

    if (text == NULL) return 0;
    snprintf(needle, sizeof needle, "%s=%d", key, value);
    klen = strlen(needle);
    for (p = strstr(text, needle); p != NULL; p = strstr(p + 1, needle))
    {
        char prev = (p == text) ? '\n' : p[-1];
        char next = p[klen];
        if ((prev == '\n' || prev == '\r')
            && (next == '\0' || next == '\n' || next == '\r'))
            return 1;
    }
    return 0;
}

static int file_has_master(int pct)
{
    char *text = settings_text();
    int hit = text_has_row(text, "master_volume", pct);

    free(text);
    return hit;
}

/* THE HELPER's OWN CASES. A file reader that silently never matches would turn
 * every persistence check above into a pass of its own making (measured: an
 * "=%d\n" needle matched nothing at all against the host's CRLF). */
static void test_selfcheck(void)
{
    ck(text_has_row("master_volume=45\n", "master_volume", 45), "selfcheck: LF line matches");
    ck(text_has_row("master_volume=45\r\n", "master_volume", 45), "selfcheck: CRLF line matches");
    ck(text_has_row("version=1\nmaster_volume=45", "master_volume", 45),
       "selfcheck: a last line with no ending matches");
    ck(text_has_row("version=1\r\nmaster_volume=45\r\nsfx=2\r\n", "master_volume", 45),
       "selfcheck: a line between two others matches");
    ck(!text_has_row("master_volume=45\n", "master_volume", 4),
       "selfcheck: a value that is a PREFIX of the stored one does not match");
    ck(!text_has_row("master_volume=45\n", "master_volume", 5),
       "selfcheck: a value that is a SUFFIX of the stored one does not match");
    ck(!text_has_row("sfx_master_volume=45\n", "master_volume", 45),
       "selfcheck: another key ending in this one does not match");
    ck(!text_has_row("other=45\n", "master_volume", 45),
       "selfcheck: the value alone on another key does not match");
    ck(!text_has_row("master_volume=450\n", "master_volume", 45),
       "selfcheck: a longer value does not match");
    ck(!text_has_row(NULL, "master_volume", 45), "selfcheck: no file at all does not match");
}

/* A HELD MASTER DRAG writes config.ini ONCE, at the release - not once per 5%
 * step. sl_settings_set otherwise replaces the file on every change, so this
 * check FAILS on the per-frame behaviour: the file would show each
 * intermediate value as the drag crossed it. */
static void test_hold(void)
{
    static const int seen[] = { 25, 30, 35, 40 };
    int i, k, leaked = 0;

    setup();
    sl_settings_init();

    /* a pad step first: immediate, and it gives the file a known old value */
    if (open_audio() < 0) { ck(0, "hold: the AUDIO child did not open"); return; }
    sl_sightline_slide(0, 0.0f);
    sl_sightline_slide_release();
    for (i = 0; i < 4; i++) sl_sightline_click(0, 2);      /* 0 -> 20 in four steps */
    ckv(sl_master_volume() == 20, "hold: four pad steps put master at 20%", sl_master_volume(), 20);
    ck(file_has_master(20), "hold: a pad step is written at once (the file carries 20)");

    /* the held drag: five grid steps to 45 */
    for (i = 0; i < 5; i++)
    {
        sl_sightline_slide(0, (float) (25 + i * 5) / 100.0f);
        ckv(sl_master_volume() == 25 + i * 5, "hold: the gain follows the drag in memory",
            sl_master_volume(), 25 + i * 5);
        if (!file_has_master(20)) leaked++;        /* the file must not have moved */
        for (k = 0; k < (int) (sizeof seen / sizeof seen[0]); k++)
            if (file_has_master(seen[k])) leaked++;
    }
    ckv(leaked == 0, "hold: no step of the drag reached the file - it still carries the old value",
        leaked, 0);
    ck(!file_has_master(45), "hold: the final value is not on disk yet either");

    /* the release: one write, the final value */
    sl_sightline_slide_release();
    ck(file_has_master(45), "hold: the release writes the drag's final value");
    ckv(sl_master_volume() == 45, "hold: and memory agrees", sl_master_volume(), 45);

    /* a second release has nothing to do, and nothing is left held */
    sl_sightline_slide_release();
    ck(file_has_master(45), "hold: a second release leaves the file at the final value (idempotent)");

    /* AND A PAD STEP AFTER A DRAG IS IMMEDIATE AGAIN: the hold is over */
    sl_sightline_click(0, 0);
    ckv(sl_master_volume() == 40, "hold: a pad step after the release steps down", sl_master_volume(), 40);
    ck(file_has_master(40), "hold: and is written at once, so no hold was left open");
}

/* A QUICK CLICK on the bar - press and release both between two frames, so the
 * release is processed BEFORE the click is applied. The hold must not be left
 * open: the value is on disk when the frame that applied the click ends.
 *
 * The ordering is the pointer layer's (sl_watch_pointer.c: the release clears
 * the drag row, then the frame hook applies the queued click and, with the
 * button already up, ends the held edit). Driven here at the options.c seam
 * those two call, in that order. */
static void test_click(void)
{
    setup();
    sl_settings_init();
    if (open_audio() < 0) { ck(0, "click: the AUDIO child did not open"); return; }

    sl_sightline_slide(0, 0.0f);
    sl_sightline_slide_release();
    ck(file_has_master(0), "click: the starting value is on disk");

    /* the release arrives first (the button is already up), then the frame
     * applies the click and ends the held edit in the same frame */
    sl_sightline_slide_release();
    sl_sightline_slide(0, 0.70f);
    ckv(sl_master_volume() == 70, "click: the click set the gain", sl_master_volume(), 70);
    sl_sightline_slide_release();
    ck(file_has_master(70), "click: one click, one write - the value is on disk at the end of the frame");
    ck(!file_has_master(0), "click: and the old value is gone");
}

/* PERSISTENCE, through the paths the player's values really take: the two game
 * volumes at the watch close (Rare's commit), MASTER in the native settings
 * file - and both read back by the real loaders. */
static void test_persist(void)
{
    int music_pct, fx_pct, music_byte, fx_byte;
    const char *path;
    char *text;

    setup();
    sl_settings_init();
    if (open_audio() < 0) { ck(0, "persist: the AUDIO child did not open"); return; }

    /* the player's three values. The master row's bar is a HELD edit, so the
     * release stands for the player letting the button go. */
    sl_sightline_slide(0, 0.45f);        /* master 45 */
    ckv(sl_master_volume() == 45, "persist: master follows the bar while it is held",
        sl_master_volume(), 45);
    ck(!file_has_master(45), "persist: and is not on disk while it is held");
    sl_sightline_slide_release();
    sl_sightline_slide(1, 0.35f);        /* music 35 */
    sl_sightline_slide(2, 0.60f);        /* effects 60 */
    music_pct = sl_game_volume_pct(GVOL_MUSIC);
    fx_pct = sl_game_volume_pct(GVOL_FX);
    ckv(music_pct == 35, "persist: music is at the value set", music_pct, 35);
    ckv(fx_pct == 60, "persist: effects is at the value set", fx_pct, 60);
    ckv(sl_master_volume() == 45, "persist: master is at the value set", sl_master_volume(), 45);

    /* THE WATCH CLOSE: Rare's own commit (bondview2.c's watch-close animation
     * calls deleteCurrentSelectedFolder, which is fileClearSavefileForFolder).
     * Not changed by this work - it is the point the page relies on. */
    g_writes = 0; g_sync_calls = 0;
    fx_cartridge_commit();
    ck(g_writes > 0, "persist: the watch close did write the save record");
    ck(g_sync_calls > 0, "persist: the watch close also syncs the native settings (Rare's path, unchanged)");
    music_byte = fx_save_music_byte(FOLDER_UNDER_TEST);
    fx_byte = fx_save_sfx_byte(FOLDER_UNDER_TEST);
    ckv(music_byte == (fx_live_music() >> 7), "persist: the record's music byte is the value set",
        music_byte, fx_live_music() >> 7);
    ckv(fx_byte == (fx_live_sfx() >> 7), "persist: the record's effects byte is the value set",
        fx_byte, fx_live_sfx() >> 7);

    /* THE NEXT LOAD, through the game's own loader. */
    fx_live_set(0x1111, 0x1111);
    fileLoadSettingsForFolder(FOLDER_UNDER_TEST);
    ckv(fx_live_music() == fx_expand(music_byte), "persist: the next load brings the music volume back",
        fx_live_music(), fx_expand(music_byte));
    ckv(fx_live_sfx() == fx_expand(fx_byte), "persist: the next load brings the effects volume back",
        fx_live_sfx(), fx_expand(fx_byte));
    ckv(sl_game_volume_pct(GVOL_MUSIC) == music_pct, "persist: and the music row reads the same percent",
        sl_game_volume_pct(GVOL_MUSIC), music_pct);
    ckv(sl_game_volume_pct(GVOL_FX) == fx_pct, "persist: and the effects row reads the same percent",
        sl_game_volume_pct(GVOL_FX), fx_pct);

    /* MASTER: the settings store, and the FILE the next launch reads. */
    ckv(sl_settings_get(SET_MASTER_VOLUME) == 45, "persist: the master row's value is in the settings store",
        sl_settings_get(SET_MASTER_VOLUME), 45);
    /* the id really names the row the production read uses */
    ckv(sl_settings_get(SET_MASTER_VOLUME) == sl_master_volume(),
        "persist: the settings id resolved here is the row sl_master_volume reads",
        sl_settings_get(SET_MASTER_VOLUME), sl_master_volume());
    path = sl_settings_path();
    ck(path != NULL && path[0] != '\0', "persist: the settings store has a file path");
    text = settings_text();
    ck(text != NULL, "persist: that file exists on disk after the edit");
    if (text == NULL) return;
    ck(file_has_master(45), "persist: the file the next launch reads carries master_volume=45");
    if (!file_has_master(45))
        printf("        settings file: %.200s\n", text);
    free(text);
}

int main(int argc, char **argv)
{
    const char *s = argc > 1 ? argv[1] : "";

    setvbuf(stdout, NULL, _IONBF, 0);

    if (!strcmp(s, "selfcheck"))     test_selfcheck();
    else if (!strcmp(s, "nav"))      test_nav();
    else if (!strcmp(s, "sliders"))  test_sliders();
    else if (!strcmp(s, "live"))     test_live();
    else if (!strcmp(s, "hold"))     test_hold();
    else if (!strcmp(s, "click"))    test_click();
    else if (!strcmp(s, "persist"))  test_persist();
    else { printf("FAIL  unknown scenario %s\n", s); return 2; }
    return done();
}
