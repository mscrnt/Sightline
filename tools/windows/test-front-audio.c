/* The front end's AUDIO tab, checked on the game's OWN compiled objects:
 * the lifecycle apply, the volume-only save commit, and the measured tab strip
 * (tools/windows/test-front-audio.ps1 links build\win64's or build\win32's
 * src_native_sl_front_options.o, src_game_options.o, src_game_file2.o,
 * src_game_crc.o, src_game_sl_ported_asm.o and src_game_textrelated.o).
 *
 * WHAT IS REAL HERE. The seams under test are the shipped functions - the
 * front end's own sl_front_audio_restore / sl_front_audio_edited, the game's
 * live volume globals and percent conversion (options.c), the EEPROM save path
 * (file2.c fileGetSaveForFoldernum, fileOverwriteSaveSlotWithNewSave,
 * fileWriteSave) and its CRC (crc.c over the game's own RNG step). Every other
 * symbol the objects reference is a placeholder (see the .ps1).
 *
 * WHAT THE TEST SUPPLIES, and why each one: the two volume appliers and their
 * reader, so a check can see what gain was actually applied; the music track
 * appliers, so the "audible now" claim is measured rather than argued; the
 * EEPROM writer and the pad layer's pak probe, so writes can be counted and the
 * written bytes validated; selected_folder_num, so the no-save case can be set
 * up; and
 * sl_settings_sync_from_game, so a check can prove the commit path never
 * reaches the native settings file.
 *
 *   entry       the selected save's levels are applied on menu entry
 *   mission     the same after the entry force a mission return applies
 *   reentry     a committed edit is what the next entry restores
 *   nosave      no record selected: nothing applied, nothing written
 *   commit      one edit writes the two volume bytes and nothing else
 *   drag        a held bar drag is audible at every step and written once
 *   isolation   an edit of one control leaves the other's gain alone
 *   nochange    an edit that does not move the stored byte writes nothing
 *   oldpath     the control: the cartridge settings commit DOES rewrite the
 *               options word and call the native settings sync, so the
 *               commit scenario's comparison has teeth
 *   tabs <w>    the tab strip laid out from a font of glyph width w; w 0 is
 *               the shipped character table, the primary case
 *
 * One scenario per process: the .ps1 runs each. No game data is read or
 * written and the game is not started. */
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* ---- the production interface under test ---- */
void        sl_front_audio_restore(void);
void        sl_front_audio_edited(int32_t which);
void        sl_front_audio_dragged(int32_t which);
void        sl_front_audio_flush(void);
int32_t     sl_front_settings_tab_count(void);
int32_t     sl_front_settings_tab_geometry(int32_t i, int32_t *x, int32_t *w);
int32_t     sl_front_settings_tab_at(float x);
int32_t     sl_front_settings_tab_strip_fits(void);
const char *sl_front_settings_tab_label(int32_t i);
int32_t     sl_front_settings_tab_selected(void);
void        sl_init_menu_settings(void);
uint16_t    get_mTrack2Vol(void);

/* ---- the fixture (test-front-audio-fixture.c, the game's headers) ---- */
void     fx_font_shipped(void);
int      fx_glyph_width(int c);
void     fx_font_setup(int width);
int      fx_measure(const char *text);
void     fx_saves_init(int folder, int music_byte, int sfx_byte);
void     fx_saves_clear(void);
unsigned fx_save_size(void);
void    *fx_save_ptr(int folder);
unsigned fx_off_chksum1(void);
unsigned fx_off_chksum2(void);
unsigned fx_off_flags(void);
unsigned fx_off_music(void);
unsigned fx_off_sfx(void);
unsigned fx_off_options(void);
unsigned fx_size_options(void);
int      fx_save_music_byte(int folder);
int      fx_save_sfx_byte(int folder);
int      fx_save_slot_index(int folder);
int      fx_save_options(int folder);
int      fx_wire_crc_ok(const void *bytes);
int      fx_wire_music(const void *bytes);
int      fx_wire_sfx(const void *bytes);
void     fx_live_set(int music, int sfx);
int      fx_live_music(void);
int      fx_live_sfx(void);
int      fx_expand(int byte);
int      fx_volume_max(void);
int      fx_pct(int which);
void     fx_step(int which, int dir);
void     fx_set_pct(int which, int pct);
void     fx_set_fraction(int which, double t);
int      fx_gvol_music(void);
int      fx_gvol_fx(void);
int      fx_gvol_step(void);
void     fx_cartridge_commit(void);
void     fx_player_zeroed(void);

/* front.h: the right-hand tab column's left edge. The strip has to end left of
 * this, because at the strip's y front.c claims x > 390 for the START tab
 * (frontCheckCursorOnStartTab) before the strip is ever consulted. */
#define TABS_LEFT_EDGE   390
#define SET_X_LABEL      55      /* the label column the strip starts at */
#define SET_COL_TOP(x)   ((x) - 6)
#define NAIVE_PITCH      0x5A    /* the fixed pitch the strip used before */
/* sl_front_options.c's own layout constants, repeated so the reported numbers
 * are the production ones; the geometry checks below read the real values
 * through sl_front_settings_tab_geometry rather than from these. */
#define SET_TAB_RIGHT    384
#define SET_TAB_GAP_MIN  8
#define FOLDER_UNDER_TEST 1
#define FOLDER_EMPTY      2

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
    printf("front audio: %d checks, %d failed\n", g_checks, g_fail);
    return g_fail ? 1 : 0;
}

/* ---- what the game's other objects would supply ---- */

/* selected_folder_num is front.c's; the test owns it so the no-save case can
 * be set up. Same type (s32) the objects were compiled against. */
int32_t selected_folder_num = FOLDER_UNDER_TEST;

static int g_sfx_applied;           /* the sfx slots' volume in force */
static int g_track1, g_track2;      /* the two music tracks' seqp volume */
static int g_track1_calls, g_track2_calls, g_sfx_calls;
static int g_sync_calls;            /* sl_settings_sync_from_game */
static int g_writes;                /* EEPROM writes */
/* EVERY record written, with its EEPROM address: one commit writes two (the
 * new slot, then the vacated one blanked), so a check that wants the record
 * the edit produced has to name the address rather than take the last write. */
#define WIRES 8
static unsigned char g_wire[WIRES][0x60];
static unsigned g_wire_len[WIRES];
static unsigned g_wire_addr[WIRES];

void sndApplyVolumeAllSfxSlot(uint16_t v)        { g_sfx_applied = v; g_sfx_calls++; }
uint16_t sndGetSfxSlotFirstNaturalVolume(void)   { return (uint16_t) g_sfx_applied; }
void musicTrack1ApplySeqpVol(uint16_t v)         { g_track1 = v; g_track1_calls++; }
void musicTrack2ApplySeqpVol(uint16_t v)         { g_track2 = v; g_track2_calls++; }
void sl_settings_sync_from_game(void)            { g_sync_calls++; }
/* file2.c's fileGamePakProbe is real here and asks the pad layer; the pad
 * layer is not, so the test answers for it - the EEPROM must look present or
 * no write happens at all. */
int32_t joyGamePakProbe(void)                    { return 1; }

void joyGamePakLongWrite(uint32_t addr, void *buf, uint32_t len)
{
    int i = g_writes;
    g_writes++;
    if (i < 0 || i >= WIRES) return;
    g_wire_addr[i] = addr;
    g_wire_len[i] = len > sizeof g_wire[0] ? (unsigned) sizeof g_wire[0] : len;
    memcpy(g_wire[i], buf, g_wire_len[i]);
}

/* fileWriteSave's own address arithmetic: slot * 0x60 >> 3, plus the four
 * 8-byte words of the smallSave block at the start of the EEPROM. */
static int wire_of_slot(int slot)
{
    unsigned addr = (unsigned) ((slot * 0x60) >> 3) + 4;
    int i;
    for (i = 0; i < g_writes && i < WIRES; i++)
        if (g_wire_addr[i] == addr) return i;
    return -1;
}

/* ---- the entry force, exactly as front.c applies it ---- */
static void force_full(void)
{
    sndApplyVolumeAllSfxSlot(0x7fff);
    musicTrack1ApplySeqpVol(0x7fff);
}

/* ---- scenarios ---- */

#define MUSIC_BYTE 0x40     /* -> 0x2020 live, 25% */
#define SFX_BYTE   0x60     /* -> 0x3030 live, 38% */

static void setup(int folder, int music_byte, int sfx_byte)
{
    fx_saves_init(folder, music_byte, sfx_byte);
    selected_folder_num = folder;
    g_writes = 0;
    g_sync_calls = 0;
    g_track1_calls = g_track2_calls = g_sfx_calls = 0;
}

/* MENU ENTRY: whatever the live globals hold, the selected save's two levels
 * are what the menus play - without opening a settings page, and without
 * writing anything. */
static void test_entry(void)
{
    setup(FOLDER_UNDER_TEST, MUSIC_BYTE, SFX_BYTE);
    fx_live_set(0x1000, 0x1000);       /* neither equals the saved level */
    force_full();
    g_writes = 0; g_sync_calls = 0;

    sl_front_audio_restore();

    ckv(fx_live_music() == fx_expand(MUSIC_BYTE), "entry: the live music volume is the save's",
        fx_live_music(), fx_expand(MUSIC_BYTE));
    ckv(fx_live_sfx() == fx_expand(SFX_BYTE), "entry: the sfx slots' volume is the save's",
        fx_live_sfx(), fx_expand(SFX_BYTE));
    ckv(g_track1 == fx_expand(MUSIC_BYTE), "entry: the music the menu plays (track 1) is at the save's level",
        g_track1, fx_expand(MUSIC_BYTE));
    ckv(g_writes == 0, "entry: nothing is written to the save", g_writes, 0);
    ckv(g_sync_calls == 0, "entry: the native settings sync is not called", g_sync_calls, 0);
}

/* THE RETURN FROM A MISSION: the force has just overwritten the sfx slots and
 * track 1. The player's levels come back and the music is audible at theirs. */
static void test_mission(void)
{
    setup(FOLDER_UNDER_TEST, MUSIC_BYTE, SFX_BYTE);
    /* in mission the stage load left the live values at the saved levels */
    fx_live_set(fx_expand(MUSIC_BYTE), fx_expand(SFX_BYTE));
    force_full();
    ckv(fx_live_sfx() == 0x7fff, "mission: the entry force did put the sfx slots at full",
        fx_live_sfx(), 0x7fff);
    ckv(g_track1 == 0x7fff, "mission: the entry force did put track 1 at full", g_track1, 0x7fff);
    g_writes = 0; g_sync_calls = 0;

    sl_front_audio_restore();

    ckv(fx_live_sfx() == fx_expand(SFX_BYTE), "mission: the sfx slots are back at the save's level",
        fx_live_sfx(), fx_expand(SFX_BYTE));
    ckv(fx_live_music() == fx_expand(MUSIC_BYTE), "mission: the music volume is the save's",
        fx_live_music(), fx_expand(MUSIC_BYTE));
    ckv(g_track1 == fx_expand(MUSIC_BYTE), "mission: track 1 plays at the save's music level",
        g_track1, fx_expand(MUSIC_BYTE));
    ckv(g_writes == 0, "mission: nothing is written", g_writes, 0);
    ckv(g_sync_calls == 0, "mission: the native settings sync is not called", g_sync_calls, 0);
}

/* RE-ENTRY: an edit is committed, so the next entry restores the EDITED level
 * and not the one the file held before. */
static void test_reentry(void)
{
    int pct_before, pct_after, writes_after_edit;

    setup(FOLDER_UNDER_TEST, MUSIC_BYTE, SFX_BYTE);
    force_full();
    sl_front_audio_restore();
    pct_before = fx_pct(fx_gvol_music());

    fx_step(fx_gvol_music(), -1);
    sl_front_audio_edited(fx_gvol_music());
    pct_after = fx_pct(fx_gvol_music());
    writes_after_edit = g_writes;
    ck(pct_after == pct_before - fx_gvol_step(), "reentry: one step down moves the music percent one grid step");
    ck(writes_after_edit > 0, "reentry: the edit was committed");

    /* leave and come back: the force, then the entry apply */
    fx_live_set(0x1000, 0x1000);
    force_full();
    g_writes = 0;
    sl_front_audio_restore();
    ckv(fx_pct(fx_gvol_music()) == pct_after, "reentry: the next entry restores the edited level",
        fx_pct(fx_gvol_music()), pct_after);
    ckv(g_track1 == fx_live_music(), "reentry: track 1 plays at the restored level", g_track1, fx_live_music());
    ckv(g_writes == 0, "reentry: the entry apply writes nothing", g_writes, 0);
    ckv(g_sync_calls == 0, "reentry: the native settings sync is never called", g_sync_calls, 0);
}

/* NO SAVE FILE: nothing is applied from a record that does not exist, and
 * nothing is written. Both ways in - no folder selected, and a folder with no
 * record. */
static void test_nosave(void)
{
    int i;

    for (i = 0; i < 2; i++)
    {
        const char *how = i == 0 ? "nosave(folder -1)" : "nosave(empty folder)";
        char line[220];

        if (i == 0)
        {
            fx_saves_init(FOLDER_UNDER_TEST, MUSIC_BYTE, SFX_BYTE);
            selected_folder_num = -1;
        }
        else
        {
            fx_saves_clear();
            selected_folder_num = FOLDER_EMPTY;
        }
        g_writes = 0; g_sync_calls = 0;
        fx_live_set(0x1234, 0x1234);
        force_full();
        g_writes = 0;

        sl_front_audio_restore();
        snprintf(line, sizeof line, "%s: the forced sfx level is left alone", how);
        ckv(fx_live_sfx() == 0x7fff, line, fx_live_sfx(), 0x7fff);
        snprintf(line, sizeof line, "%s: the forced track 1 level is left alone", how);
        ckv(g_track1 == 0x7fff, line, g_track1, 0x7fff);
        snprintf(line, sizeof line, "%s: the live music volume is left alone", how);
        ckv(fx_live_music() == 0x1234, line, fx_live_music(), 0x1234);
        snprintf(line, sizeof line, "%s: nothing is written", how);
        ckv(g_writes == 0, line, g_writes, 0);

        /* and an edit on a row that should be inert writes nothing either */
        fx_step(fx_gvol_music(), -1);
        sl_front_audio_edited(fx_gvol_music());
        snprintf(line, sizeof line, "%s: an edit writes nothing", how);
        ckv(g_writes == 0, line, g_writes, 0);
        snprintf(line, sizeof line, "%s: the native settings sync is not called", how);
        ckv(g_sync_calls == 0, line, g_sync_calls, 0);
    }
}

/* THE COMMIT: one edit writes the two volume bytes of the selected record and
 * leaves every other field of it as it was.
 *
 * The compare EXCLUDES, by name, only the fields the save path rotates by
 * design: chksum1 and chksum2 (recomputed by fileWriteSave) and
 * completion_bitflags (the slot index and the do-reset flag
 * fileOverwriteSaveSlotWithNewSave rotates), plus music_vol and sfx_vol, which
 * are what the edit is for. Everything else - flag_007, the options word, the
 * three cheat bytes, the padding and the whole times table - must be
 * byte-identical. */
static void test_commit(void)
{
    unsigned n = fx_save_size();
    unsigned char before[0x60], after[0x60];
    unsigned i, differing = 0, first_diff = 0;
    int slot_before, slot_after, options_before, expect_music, same_folder;

    setup(FOLDER_UNDER_TEST, MUSIC_BYTE, SFX_BYTE);
    force_full();
    sl_front_audio_restore();
    g_writes = 0; g_sync_calls = 0;

    ck(n == sizeof before, "commit: the save record is 0x60 bytes");
    memcpy(before, fx_save_ptr(FOLDER_UNDER_TEST), n);
    slot_before = fx_save_slot_index(FOLDER_UNDER_TEST);
    options_before = fx_save_options(FOLDER_UNDER_TEST);

    fx_step(fx_gvol_music(), -1);
    expect_music = fx_live_music() >> 7;
    sl_front_audio_edited(fx_gvol_music());

    slot_after = fx_save_slot_index(FOLDER_UNDER_TEST);
    ck(slot_after >= 0, "commit: the folder still has a record after the write");
    if (slot_after < 0) return;
    memcpy(after, fx_save_ptr(FOLDER_UNDER_TEST), n);

    ckv(g_writes == 2, "commit: the write is the save path's two EEPROM writes (new slot, vacated slot)",
        g_writes, 2);
    ckv(g_sync_calls == 0, "commit: sl_settings_sync_from_game is NOT called", g_sync_calls, 0);
    ckv(after[fx_off_music()] == expect_music, "commit: the record's music byte is the edited level",
        after[fx_off_music()], expect_music);
    ckv(after[fx_off_sfx()] == before[fx_off_sfx()], "commit: the record's effects byte is unchanged",
        after[fx_off_sfx()], before[fx_off_sfx()]);
    ckv(fx_save_options(FOLDER_UNDER_TEST) == options_before, "commit: the decoded options word is unchanged",
        fx_save_options(FOLDER_UNDER_TEST), options_before);
    ck(slot_after != slot_before, "commit: the record moved slot (the save path's wear rotation)");

    /* the masked compare */
    for (i = 0; i < n; i++)
    {
        int excluded = (i >= fx_off_chksum1() && i < fx_off_chksum1() + 4)
                    || (i >= fx_off_chksum2() && i < fx_off_chksum2() + 4)
                    || i == fx_off_flags() || i == fx_off_music() || i == fx_off_sfx();
        if (excluded) continue;
        if (after[i] != before[i]) { if (differing == 0) first_diff = i; differing++; }
    }
    ckv(differing == 0, "commit: every byte outside chksum1/chksum2/completion_bitflags/music_vol/sfx_vol is unchanged",
        (long) differing, 0);
    if (differing)
        printf("        first differing offset 0x%02X: 0x%02X -> 0x%02X\n",
               first_diff, before[first_diff], after[first_diff]);

    /* the folder identity, out of the rotated flags byte */
    same_folder = (after[fx_off_flags()] & 0x07) == (before[fx_off_flags()] & 0x07);
    ck(same_folder, "commit: the record's folder identity is unchanged");

    /* and the bytes that went to the device, for the slot the record now
     * occupies (the other write of the pair blanks the vacated slot) */
    {
        int k = wire_of_slot(slot_after);
        ck(k >= 0, "commit: the new slot's own EEPROM address was written");
        if (k >= 0)
        {
            ckv(g_wire_len[k] == n, "commit: a whole record was written", (long) g_wire_len[k], (long) n);
            ck(fx_wire_crc_ok(g_wire[k]), "commit: the written image's CRC validates (wire +0x08..+0x60 against the two big-endian words at +0/+4)");
            ckv(fx_wire_music(g_wire[k]) == expect_music, "commit: the written image carries the edited music byte",
                fx_wire_music(g_wire[k]), expect_music);
            ckv(fx_wire_sfx(g_wire[k]) == before[fx_off_sfx()], "commit: the written image carries the unchanged effects byte",
                fx_wire_sfx(g_wire[k]), before[fx_off_sfx()]);
        }
    }
}

/* A BAR DRAG: AUDIBLE AT EVERY STEP, WRITTEN ONCE.
 *
 * Each 5% grid step a drag crosses would otherwise be a whole save commit -
 * two EEPROM slot writes, each one a synchronous file replacement on native
 * (sl_ultra_shim.c sl_eeprom_commit) - so a drag across the bar would be
 * dozens of flushes while the audio it is adjusting plays. The drag applies
 * live and the write waits for the release.
 *
 * FAILS ON THE PER-STEP BEHAVIOUR: "nothing is written while the drag is held"
 * and "the release writes one commit" are both false if a drag step persists
 * the way a press does. */
static void test_drag(void)
{
    const int steps = 3;
    int i, audible = 1, final_pct, final_byte, writes_held;

    setup(FOLDER_UNDER_TEST, MUSIC_BYTE, SFX_BYTE);
    force_full();
    sl_front_audio_restore();
    g_writes = 0;

    /* the held drag: one grid step per frame, each one applied */
    for (i = 0; i < steps; i++)
    {
        fx_step(fx_gvol_music(), -1);
        sl_front_audio_dragged(fx_gvol_music());
        if (g_track1 != fx_live_music())
            audible = 0;
    }
    writes_held = g_writes;
    final_pct = fx_pct(fx_gvol_music());
    final_byte = fx_live_music() >> 7;

    ck(audible, "drag: every step of the held drag is applied to what the menu plays");
    ckv(writes_held == 0, "drag: nothing is written to the save while the drag is held",
        writes_held, 0);
    ckv(fx_save_music_byte(FOLDER_UNDER_TEST) == MUSIC_BYTE,
        "drag: the saved byte is still the one the player arrived with",
        fx_save_music_byte(FOLDER_UNDER_TEST), MUSIC_BYTE);

    /* the release */
    sl_front_audio_flush();
    ckv(g_writes == 2, "drag: the release writes ONE commit (the save path's two EEPROM writes)",
        g_writes, 2);
    ckv(fx_save_music_byte(FOLDER_UNDER_TEST) == final_byte,
        "drag: the one commit carries the drag's FINAL value",
        fx_save_music_byte(FOLDER_UNDER_TEST), final_byte);
    ckv(fx_pct(fx_gvol_music()) == final_pct, "drag: the live value is untouched by the flush",
        fx_pct(fx_gvol_music()), final_pct);

    /* a second flush has nothing to do */
    g_writes = 0;
    sl_front_audio_flush();
    ckv(g_writes == 0, "drag: a second flush writes nothing (idempotent)", g_writes, 0);

    /* A SINGLE PRESS OR PAD STEP still persists at once: one deliberate value,
     * no release to wait for. */
    g_writes = 0;
    fx_step(fx_gvol_music(), -1);
    sl_front_audio_edited(fx_gvol_music());
    ckv(g_writes == 2, "drag: a single step persists immediately (one commit)", g_writes, 2);
    ckv(fx_save_music_byte(FOLDER_UNDER_TEST) == (fx_live_music() >> 7),
        "drag: the single step's own value is what was written",
        fx_save_music_byte(FOLDER_UNDER_TEST), fx_live_music() >> 7);

    /* LEAVING MID-DRAG. The transition boundary (front.c frontChangeMenu)
     * flushes, so the pending value is on the record before the next menu's
     * entry re-apply or a stage load reads it back. Here: three held steps,
     * then the boundary flush, then the entry re-apply - which must bring back
     * the pending value, not the one the file held when the page was left. */
    g_writes = 0;
    for (i = 0; i < steps; i++)
    {
        fx_step(fx_gvol_music(), -1);
        sl_front_audio_dragged(fx_gvol_music());
    }
    final_pct = fx_pct(fx_gvol_music());
    final_byte = fx_live_music() >> 7;
    ckv(g_writes == 0, "drag(leave): still nothing written while held", g_writes, 0);

    sl_front_audio_flush();                 /* the boundary */
    ckv(g_writes == 2, "drag(leave): leaving the page flushes the pending value as one commit",
        g_writes, 2);
    ckv(fx_save_music_byte(FOLDER_UNDER_TEST) == final_byte,
        "drag(leave): the record carries the value the drag had reached",
        fx_save_music_byte(FOLDER_UNDER_TEST), final_byte);

    /* the next menu, and what a stage load would read */
    fx_live_set(0x1000, 0x1000);
    force_full();
    g_writes = 0;
    sl_front_audio_restore();
    ckv(fx_pct(fx_gvol_music()) == final_pct,
        "drag(leave): the next menu entry plays the value the drag reached",
        fx_pct(fx_gvol_music()), final_pct);
    ckv(fx_expand(fx_save_music_byte(FOLDER_UNDER_TEST)) == fx_live_music(),
        "drag(leave): a stage load would read that same value off the record",
        fx_expand(fx_save_music_byte(FOLDER_UNDER_TEST)), fx_live_music());
    ckv(g_writes == 0, "drag(leave): the entry re-apply writes nothing", g_writes, 0);
}

/* ONE CONTROL AT A TIME: an effects edit must not move the music gain, and a
 * music edit must not move the effects gain. */
static void test_isolation(void)
{
    int track1_before, sfx_before, music_before, save_music, save_sfx;

    setup(FOLDER_UNDER_TEST, MUSIC_BYTE, SFX_BYTE);
    force_full();
    sl_front_audio_restore();

    /* an EFFECTS edit */
    track1_before = g_track1;
    music_before = fx_live_music();
    save_music = fx_save_music_byte(FOLDER_UNDER_TEST);
    g_track1_calls = 0;
    fx_step(fx_gvol_fx(), -1);
    sl_front_audio_edited(fx_gvol_fx());
    ckv(g_track1 == track1_before, "isolation: an effects edit leaves the music gain where it was",
        g_track1, track1_before);
    ckv(g_track1_calls == 0, "isolation: an effects edit does not touch the music track at all",
        g_track1_calls, 0);
    ckv(fx_live_music() == music_before, "isolation: an effects edit leaves the live music volume alone",
        fx_live_music(), music_before);
    ckv(fx_save_music_byte(FOLDER_UNDER_TEST) == save_music, "isolation: an effects edit leaves the saved music byte alone",
        fx_save_music_byte(FOLDER_UNDER_TEST), save_music);

    /* a MUSIC edit */
    sfx_before = fx_live_sfx();
    save_sfx = fx_save_sfx_byte(FOLDER_UNDER_TEST);
    g_sfx_calls = 0;
    fx_step(fx_gvol_music(), -1);
    sl_front_audio_edited(fx_gvol_music());
    ckv(fx_live_sfx() == sfx_before, "isolation: a music edit leaves the effects gain where it was",
        fx_live_sfx(), sfx_before);
    ckv(g_sfx_calls == 0, "isolation: a music edit does not apply an effects volume at all", g_sfx_calls, 0);
    ckv(g_track1 == fx_live_music(), "isolation: a music edit does move the music gain", g_track1, fx_live_music());
    ckv(fx_save_sfx_byte(FOLDER_UNDER_TEST) == save_sfx, "isolation: a music edit leaves the saved effects byte alone",
        fx_save_sfx_byte(FOLDER_UNDER_TEST), save_sfx);
}

/* NO WRITE WITHOUT A CHANGE: the record stores the value >> 7, so a live value
 * that lands on the same byte - and a drag that stays on one grid point -
 * writes nothing. */
static void test_nochange(void)
{
    int stored;

    setup(FOLDER_UNDER_TEST, MUSIC_BYTE, SFX_BYTE);
    force_full();
    sl_front_audio_restore();
    g_writes = 0;

    /* the same byte, a different live value */
    fx_live_set(fx_expand(MUSIC_BYTE) + 0x10, fx_live_sfx());
    stored = fx_save_music_byte(FOLDER_UNDER_TEST);
    ckv((fx_live_music() >> 7) == stored, "nochange: the live value still rounds to the stored byte",
        fx_live_music() >> 7, stored);
    sl_front_audio_edited(fx_gvol_music());
    ckv(g_writes == 0, "nochange: a value inside the stored byte writes nothing", g_writes, 0);

    /* a drag that lands on the grid point it is already on */
    fx_set_fraction(fx_gvol_music(), 0.5);
    sl_front_audio_edited(fx_gvol_music());
    g_writes = 0;
    fx_set_fraction(fx_gvol_music(), 0.5);
    sl_front_audio_edited(fx_gvol_music());
    ckv(g_writes == 0, "nochange: a drag that does not move the value writes nothing", g_writes, 0);
    fx_set_fraction(fx_gvol_music(), 0.502);
    sl_front_audio_edited(fx_gvol_music());
    ckv(g_writes == 0, "nochange: a drag inside one grid point writes nothing", g_writes, 0);

    /* a real change still writes */
    fx_set_fraction(fx_gvol_music(), 0.75);
    sl_front_audio_edited(fx_gvol_music());
    ck(g_writes > 0, "nochange: a drag onto another grid point does write");
}

/* THE CONTROL for the commit scenario: the cartridge's own settings commit,
 * driven directly. It rewrites the whole options word from the cur_player
 * getters and calls the native settings sync - which is why the front end's
 * rows must not use it, and which is what the masked compare above would
 * catch. If this scenario ever stops failing those two ways, the commit
 * scenario has stopped proving anything. */
static void test_oldpath(void)
{
    int options_before, sync_before;

    setup(FOLDER_UNDER_TEST, MUSIC_BYTE, SFX_BYTE);
    force_full();
    sl_front_audio_restore();
    options_before = fx_save_options(FOLDER_UNDER_TEST);
    sync_before = g_sync_calls;

    fx_player_zeroed();     /* the getters that path reads are real */
    fx_cartridge_commit();

    ck(g_sync_calls > sync_before, "oldpath: the cartridge settings commit DOES call the native settings sync");
    ck(fx_save_slot_index(FOLDER_UNDER_TEST) >= 0, "oldpath: the folder still has a record");
    if (fx_save_slot_index(FOLDER_UNDER_TEST) >= 0)
        ck(fx_save_options(FOLDER_UNDER_TEST) != options_before,
           "oldpath: the cartridge settings commit DOES rebuild the options word (so the commit check has teeth)");
    printf("        options 0x%04X -> 0x%04X, sync calls %d\n",
           (unsigned) options_before, (unsigned) fx_save_options(FOLDER_UNDER_TEST), g_sync_calls);
}

/* THE TAB STRIP, at one font width per process (the layout is measured once).
 *
 * Checked against the geometry the page itself draws and clicks with, not
 * against a second copy of the rule: every band belongs to its own tab, no
 * band or glyph reaches the right-hand tab column, and the last tab - AUDIO -
 * is reachable at both ends of its label.
 *
 * width 0 is the PRIMARY case: the shipped Zurich Bold character table
 * (assets/font/fontZurichBold.c, the fontzurichbold segment ge007.ld links),
 * measured through the game's own textMeasure so the kerning is the game's.
 * Any other width is a synthetic uniform font - 6 and 8 bracket the shipped
 * metrics, 10 and 12 are unsupported stress cases (see below). */
static void test_tabs(int width)
{
    static const char *expect[] = { "CONTROL\n", "GAMEPLAY\n", "DISPLAY\n", "PAD\n", "AUDIO\n" };
    const int n_expect = (int) (sizeof expect / sizeof expect[0]);
    int x[8], w[8], n, i, ok;
    char line[220];
    const int shipped = width == 0;

    if (shipped) fx_font_shipped(); else fx_font_setup(width);
    n = sl_front_settings_tab_count();
    ckv(n == n_expect, "tabs: the strip carries five tabs", n, n_expect);
    if (n > (int) (sizeof x / sizeof x[0])) return;

    sl_init_menu_settings();
    ckv(sl_front_settings_tab_selected() == 0, "tabs: the entry default is still the first tab",
        sl_front_settings_tab_selected(), 0);

    for (i = 0; i < n && i < n_expect; i++)
    {
        snprintf(line, sizeof line, "tabs: tab %d is %.*s", i,
                 (int) strlen(expect[i]) - 1, expect[i]);
        ck(strcmp(sl_front_settings_tab_label(i), expect[i]) == 0, line);
    }

    for (i = 0; i < n; i++)
    {
        x[i] = w[i] = -1;
        snprintf(line, sizeof line, "tabs: tab %d's geometry comes from the measured font", i);
        ck(sl_front_settings_tab_geometry(i, &x[i], &w[i]) == 1, line);
        snprintf(line, sizeof line, "tabs: tab %d's width is the font's own measurement of its label", i);
        ckv(i < n_expect && w[i] == fx_measure(expect[i]), line, w[i],
            i < n_expect ? fx_measure(expect[i]) : -1);
    }

    ckv(x[0] == SET_X_LABEL, "tabs: the strip starts at the label column", x[0], SET_X_LABEL);
    for (i = 1; i < n; i++)
    {
        snprintf(line, sizeof line, "tabs: tab %d's band opens after tab %d's label ends (%d > %d)",
                 i, i - 1, SET_COL_TOP(x[i]), x[i - 1] + w[i - 1]);
        ck(SET_COL_TOP(x[i]) > x[i - 1] + w[i - 1], line);
    }

    /* DOES THE STRIP FIT? Two regimes, and each one's expected answer is
     * asserted, not merely printed.
     *
     * SUPPORTED: the SHIPPED font (width 0, the primary case - the only font
     * the page is drawn with) and the uniform widths that bracket it (6, 8).
     * There the strip must fit, which is what a sixth tab or a longer caption
     * would break.
     *
     * UNSUPPORTED STRESS: uniform widths 10 and 12. There the five captions
     * alone exceed the span, so no gap arithmetic can place them and the
     * layout must SAY SO - strip_fits 0 - rather than run the strip past the
     * right-hand tab column. Expected result: strip_fits == 0. The caption
     * order, the band ordering and the naive-pitch control above still hold in
     * that regime; only the right-hand bound is unreachable, so the checks
     * that depend on fitting are gated on strip_fits below. */
    if (shipped)
    {
        /* The shipped captions, measured by the game's own textMeasure over
         * the shipped character table - numbers only, no glyph pixels read. */
        int sum = 0;
        for (i = 0; i < n; i++) sum += w[i];
        printf("  note  tabs: shipped captions");
        for (i = 0; i < n && i < n_expect; i++)
            printf(" %.*s=%d", (int) strlen(expect[i]) - 1, expect[i], w[i]);
        printf(", sum %d, with %d minimum gaps of %d = %d, span %d (%d..%d), laid out %d..%d\n",
               sum, n - 1, SET_TAB_GAP_MIN, sum + (n - 1) * SET_TAB_GAP_MIN,
               SET_TAB_RIGHT - SET_X_LABEL, SET_X_LABEL, SET_TAB_RIGHT,
               x[0], x[n - 1] + w[n - 1]);
        printf("  note  tabs: shipped glyph widths C=%d O=%d N=%d T=%d R=%d L=%d G=%d A=%d M=%d E=%d P=%d Y=%d D=%d I=%d S=%d U=%d\n",
               fx_glyph_width('C'), fx_glyph_width('O'), fx_glyph_width('N'), fx_glyph_width('T'),
               fx_glyph_width('R'), fx_glyph_width('L'), fx_glyph_width('G'), fx_glyph_width('A'),
               fx_glyph_width('M'), fx_glyph_width('E'), fx_glyph_width('P'), fx_glyph_width('Y'),
               fx_glyph_width('D'), fx_glyph_width('I'), fx_glyph_width('S'), fx_glyph_width('U'));
    }
    if (shipped || width <= 8)
        ckv(sl_front_settings_tab_strip_fits() == 1,
            shipped ? "tabs: the strip fits inside the bound at the SHIPPED font (the supported case)"
                    : "tabs: the strip fits inside the bound at a uniform width that brackets the shipped font",
            sl_front_settings_tab_strip_fits(), 1);
    else
    {
        int sum = 0;
        for (i = 0; i < n; i++) sum += w[i];
        snprintf(line, sizeof line,
                 "tabs: at the unsupported uniform width %d the captions alone (%d) exceed the span (%d), "
                 "so the layout reports that it does not fit",
                 width, sum, SET_TAB_RIGHT - SET_X_LABEL);
        ck(sum > SET_TAB_RIGHT - SET_X_LABEL, line);
        ckv(sl_front_settings_tab_strip_fits() == 0,
            "tabs: the unsupported stress width reports strip_fits 0 instead of running past the bound",
            sl_front_settings_tab_strip_fits(), 0);
    }

    /* nothing reaches the right-hand tab column: not a glyph, not a band */
    if (sl_front_settings_tab_strip_fits())
    {
        snprintf(line, sizeof line, "tabs: the last label ends left of the right-hand tab column (%d < %d)",
                 x[n - 1] + w[n - 1], TABS_LEFT_EDGE);
        ck(x[n - 1] + w[n - 1] < TABS_LEFT_EDGE, line);
        ok = 1;
        for (i = 0; i < n; i++)
            if (SET_COL_TOP(x[i]) >= TABS_LEFT_EDGE) ok = 0;
        ck(ok, "tabs: every band opens left of the right-hand tab column, so PREVIOUS stays reachable");
    }

    /* the pointer: each tab owns its own label, at both ends */
    for (i = 0; i < n; i++)
    {
        snprintf(line, sizeof line, "tabs: a click on tab %d's first glyph selects tab %d", i, i);
        ckv(sl_front_settings_tab_at((float) x[i]) == i, line, sl_front_settings_tab_at((float) x[i]), i);
        snprintf(line, sizeof line, "tabs: a click on tab %d's last glyph selects tab %d", i, i);
        ckv(sl_front_settings_tab_at((float) (x[i] + w[i] - 1)) == i, line,
            sl_front_settings_tab_at((float) (x[i] + w[i] - 1)), i);
        snprintf(line, sizeof line, "tabs: tab %d's band opens at its own left edge", i);
        ckv(sl_front_settings_tab_at((float) SET_COL_TOP(x[i])) == i, line,
            sl_front_settings_tab_at((float) SET_COL_TOP(x[i])), i);
    }
    ckv(sl_front_settings_tab_at((float) (SET_COL_TOP(x[0]) - 1)) == -1,
        "tabs: left of the first band no tab is claimed",
        sl_front_settings_tab_at((float) (SET_COL_TOP(x[0]) - 1)), -1);

    /* THE CONTROL: the fixed pitch this strip used before cannot hold five
     * tabs - the fifth would start at 415, past the right-hand tab column, so
     * the bound checked above is exactly what a naive fifth entry fails. */
    snprintf(line, sizeof line, "tabs: a fixed %#x pitch would put tab %d at %d, past %d - the control for the bound above",
             NAIVE_PITCH, n - 1, SET_X_LABEL + (n - 1) * NAIVE_PITCH, TABS_LEFT_EDGE);
    ck(SET_X_LABEL + (n - 1) * NAIVE_PITCH >= TABS_LEFT_EDGE, line);
}

int main(int argc, char **argv)
{
    const char *s = argc > 1 ? argv[1] : "";

    /* Unbuffered: the output is redirected to a file, and a check that ends in
     * a fault must still have printed the checks before it. */
    setvbuf(stdout, NULL, _IONBF, 0);

    if (!strcmp(s, "entry"))          test_entry();
    else if (!strcmp(s, "mission"))   test_mission();
    else if (!strcmp(s, "reentry"))   test_reentry();
    else if (!strcmp(s, "nosave"))    test_nosave();
    else if (!strcmp(s, "commit"))    test_commit();
    else if (!strcmp(s, "drag"))      test_drag();
    else if (!strcmp(s, "isolation")) test_isolation();
    else if (!strcmp(s, "nochange"))  test_nochange();
    else if (!strcmp(s, "oldpath"))   test_oldpath();
    else if (!strcmp(s, "tabs"))      test_tabs(argc > 2 ? atoi(argv[2]) : 8);
    else { printf("FAIL  unknown scenario %s\n", s); return 2; }
    return done();
}
