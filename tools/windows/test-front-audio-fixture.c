/* The struct-shaped half of the front-end audio regression
 * (tools/windows/test-front-audio.c): everything that needs the GAME's own
 * headers - the EEPROM save record, the font tables textMeasure walks, and the
 * game's live volume globals. Built with the decomp's flags and include paths,
 * so every layout here is the layout the linked objects were compiled against.
 *
 * It holds no expectations of its own. The driver decides what is correct.
 */
#include <ultra64.h>
#include <string.h>
#include <bondtypes.h>
#include <bondconstants.h>
#include "sl_endian.h"
#include "textrelated.h"
#include "bondview.h"
#include "file.h"
#include "file2.h"
#include "options.h"
#include "snd.h"
#include "music.h"

/* ---- the font the tab strip is laid out from ---- */

/* One synthetic uniform font: every glyph `width` wide, no kerning. Used to
 * bracket the shipped font above and to find where the span runs out - not as
 * a claim that any font works. */
static struct font s_font;

/* THE SHIPPED FONT's OWN TABLE (assets/font/fontZurichBold.c, compiled into
 * this test by test-front-audio.ps1): the kerning matrix and the 94 glyph
 * records, six words each - index, baseline, height, WIDTH, kerning index,
 * pixel offset ("images text and font/Fonts/ASCII Font table entries.txt":
 * +0x4 vertical offset, +0x8 height, +0xC width, +0x14 offset to image).
 *
 * Only the widths and the kerning are used. No glyph pixels are read at all -
 * pixeldata stays NULL - because the strip's layout is a question about
 * widths, and this test measures with the game's own textMeasure over the
 * game's own table rather than a transcription of it. */
extern u32 fontZurichBold_kerning[13 * 13];
extern u32 fontZurichBold_fontchartable[];

void fx_font_shipped(void)
{
    int i;

    for (i = 0; i < 13 * 13; i++)
        s_font.kerning[i] = (s32) fontZurichBold_kerning[i];
    for (i = 0; i < 94; i++)
    {
        const u32 *r = &fontZurichBold_fontchartable[i * 6];
        s_font.chars[i].index = (s32) r[0];
        s_font.chars[i].baseline = (s32) r[1];
        s_font.chars[i].height = (s32) r[2];
        s_font.chars[i].width = (s32) r[3];
        s_font.chars[i].kerningindex = (s32) r[4];
        s_font.chars[i].pixeldata = NULL;
    }
    ptrFontZurichBold = &s_font;
    ptrFontZurichBoldChars = s_font.chars;
}

/* One character's shipped width, for reporting the numbers. */
int fx_glyph_width(int c)
{
    if (c < 0x21 || c - 0x21 >= 94) return -1;
    return (int) s_font.chars[c - 0x21].width;
}

void fx_font_setup(int width)
{
    int i;

    for (i = 0; i < 13 * 13; i++)
        s_font.kerning[i] = 0;
    for (i = 0; i < 94; i++)
    {
        s_font.chars[i].index = i + 0x21;
        s_font.chars[i].baseline = 2;
        s_font.chars[i].height = 10;
        s_font.chars[i].width = width;
        s_font.chars[i].kerningindex = 0;
        s_font.chars[i].pixeldata = NULL;
    }
    ptrFontZurichBold = &s_font;
    ptrFontZurichBoldChars = s_font.chars;
}

/* The game's own measurement of one label, for the driver's band arithmetic. */
int fx_measure(const char *text)
{
    s32 w = 0, h = 0;

    textMeasure(&h, &w, (char *) text, ptrFontZurichBoldChars, ptrFontZurichBold, 0);
    return (int) w;
}

/* ---- the save records ---- */

/* The five EEPROM slots as the game holds them: one record for `folder` and
 * the rest left as wear-level spares (BLANKSAVEDATA carries the do-reset flag).
 * At least one spare is required or no write can happen at all -
 * fileOverwriteSaveSlotWithNewSave writes into the slot
 * fileGetSaveFlagDoReset_any_folder finds.
 *
 * The non-volume fields get a recognisable pattern so the driver can see
 * whether a commit disturbed any of them: an options word that is not the one
 * the cur_player getters would rebuild, the three cheat bytes, and a time in
 * every slot of the times table. */
void fx_saves_init(int folder, int music_byte, int sfx_byte)
{
    save_data blank = BLANKSAVEDATA;
    save_data *s;
    int i;

    for (i = 0; i < SAVESLOTMAX; i++)
        saves[i] = blank;

    s = &saves[SAVESLOT1];
    fileSetSaveFlagDoReset(s, FALSE);
    fileSetSaveFoldernum(s, (u32) folder);
    fileResetSaveFlagSlot(s, 1);
    s->flag_007 = 0x5A;
    s->music_vol = (u8) music_byte;
    s->sfx_vol = (u8) sfx_byte;
    s->options = 0x2A55;
    s->unlocked_cheats_1 = 0x13;
    s->unlocked_cheats_2 = 0x57;
    s->unlocked_cheats_3 = 0x9B;
    for (i = 0; i < (s32) sizeof s->times; i++)
        s->times[i] = (u8) (0x11 + i);
}

/* No record at all for `folder`: every slot a spare. */
void fx_saves_clear(void)
{
    save_data blank = BLANKSAVEDATA;
    int i;

    for (i = 0; i < SAVESLOTMAX; i++)
        saves[i] = blank;
}

unsigned fx_save_size(void)  { return (unsigned) sizeof(save_data); }
void    *fx_save_ptr(int folder) { return (void *) fileGetSaveForFoldernum((u32) folder); }

/* The field offsets, so the driver can compare two records byte for byte with
 * named fields masked out rather than re-stating the layout. */
unsigned fx_off_chksum1(void) { return (unsigned) ((char *) &saves[0].chksum1 - (char *) &saves[0]); }
unsigned fx_off_chksum2(void) { return (unsigned) ((char *) &saves[0].chksum2 - (char *) &saves[0]); }
unsigned fx_off_flags(void)   { return (unsigned) ((char *) &saves[0].completion_bitflags - (char *) &saves[0]); }
unsigned fx_off_music(void)   { return (unsigned) ((char *) &saves[0].music_vol - (char *) &saves[0]); }
unsigned fx_off_sfx(void)     { return (unsigned) ((char *) &saves[0].sfx_vol - (char *) &saves[0]); }
unsigned fx_off_options(void) { return (unsigned) ((char *) &saves[0].options - (char *) &saves[0]); }
unsigned fx_size_options(void){ return (unsigned) sizeof saves[0].options; }

int fx_save_music_byte(int folder)
{
    save_data *s = fileGetSaveForFoldernum((u32) folder);
    return s == NULL ? -1 : (int) s->music_vol;
}

int fx_save_sfx_byte(int folder)
{
    save_data *s = fileGetSaveForFoldernum((u32) folder);
    return s == NULL ? -1 : (int) s->sfx_vol;
}

int fx_save_slot_index(int folder)
{
    save_data *s = fileGetSaveForFoldernum((u32) folder);
    return s == NULL ? -1 : (int) (s - &saves[0]);
}

/* The record's own decoded fields, for the "nothing else moved" comparison. */
int fx_save_options(int folder)
{
    save_data *s = fileGetSaveForFoldernum((u32) folder);
    return s == NULL ? -1 : (int) s->options;
}

/* VALIDATE A WRITTEN EEPROM IMAGE the way fileValidateSaves does when the game
 * loads one: the CRC over wire bytes +0x08..+0x60, against the two words
 * stored big-endian at +0 and +4 (the save format is documented in
 * goldeneye_docs "Gameplay and Misc/Goldeneye eeprom saves.txt"). This reads
 * the bytes that went to the device, not the in-memory record, so it answers
 * whether the slot the commit wrote would still validate on load. */
int fx_wire_crc_ok(const void *bytes)
{
    save_data wire;
    save_data crc;
    const unsigned char *b = (const unsigned char *) bytes;

    memcpy(&wire, bytes, sizeof wire);
    fileGenerateCRC(&wire.completion_bitflags, (u8 *) (&wire + 1), &crc);
    return (unsigned) crc.chksum1 == sl_be32r(b) && (unsigned) crc.chksum2 == sl_be32r(b + 4);
}

/* The wire image's own volume bytes and folder, read out of the written
 * bytes rather than out of memory. */
int fx_wire_music(const void *bytes) { return (int) ((const unsigned char *) bytes)[fx_off_music()]; }
int fx_wire_sfx(const void *bytes)   { return (int) ((const unsigned char *) bytes)[fx_off_sfx()]; }

/* ---- the live volumes ---- */

void fx_live_set(int music, int sfx)
{
    set_mTrack2Vol((u16) music);
    sub_GAME_7F0A91A0((u16) sfx);
}

int fx_live_music(void) { return (int) get_mTrack2Vol(); }
int fx_live_sfx(void)   { return (int) call_sndGetSfxSlotFirstNaturalVolume(); }

/* The expansion file2.c's loader uses, for the driver's expected values. */
int fx_expand(int byte) { return ((byte << 7) | (byte >> 1)) & 0xFFFF; }
int fx_volume_max(void) { return VOLUME_MAX; }

/* The game-volume percent interface under test (options.h), by name, so the
 * driver needs none of the game's types. */
int  fx_pct(int which)                 { return (int) sl_game_volume_pct(which); }
void fx_step(int which, int dir)       { sl_game_volume_step(which, dir); }
void fx_set_pct(int which, int pct)    { sl_game_volume_set_pct(which, pct); }
void fx_set_fraction(int which, double t) { sl_game_volume_set_fraction(which, (f32) t); }
int  fx_gvol_music(void)               { return SL_GVOL_MUSIC; }
int  fx_gvol_fx(void)                  { return SL_GVOL_FX; }
int  fx_gvol_step(void)                { return SL_GVOL_STEP; }

/* THE CARTRIDGE's OWN SETTINGS COMMIT, driven directly as the positive control
 * for the commit regression: this is the path the front-end rows must NOT use
 * (it rebuilds the whole options word from the cur_player getters and runs the
 * native settings sync). The driver calls it to show that the comparison it
 * makes would catch that path. fileClearSavefileForFolder is what
 * deleteCurrentSelectedFolder wraps (file.c), called here with the same
 * argument so the control needs no second object. */
extern s32 selected_folder_num;
extern struct player *g_CurrentPlayer;
static unsigned char s_player[0x40000];

/* The cur_player getters fileSaveSettingsForFolder reads are REAL here
 * (options.c) and dereference the current player record, so the control needs
 * one. A zeroed record is enough: the control only has to show that the
 * options word is rebuilt from those getters rather than preserved. */
void fx_player_zeroed(void) { g_CurrentPlayer = (struct player *) s_player; }
void fx_cartridge_commit(void) { fileClearSavefileForFolder(selected_folder_num); }
