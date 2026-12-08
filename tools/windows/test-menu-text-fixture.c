/* The half of tools/windows/test-menu-text.c that needs the game's own struct
 * layouts, built with the game's headers and flags by test-menu-text.ps1: the
 * player records (struct player, bondview.h) the multiplayer menu reads and
 * writes, the player selection player.c would supply, and the constants the
 * scenarios pass in. */
#include <ultra64.h>
#include "bondconstants.h"
#include "bondtypes.h"
#include "bondview.h"

struct player *g_CurrentPlayer;
struct player *g_playerPointers[4];
static s32 s_count = 1;
static s32 s_cur;

/* player.c's selection, over the records placed by fx_players */
void set_cur_player(s32 i) { s_cur = i; g_CurrentPlayer = g_playerPointers[i]; }
s32 get_cur_playernum(void) { return s_cur; }
s32 getPlayerCount(void) { return s_count; }

/* n zeroed player records from the caller's allocator (memory above 4 GB) */
void fx_players(int n, void *(*alloc)(unsigned int bytes))
{
    int i;
    s_count = n;
    for (i = 0; i < 4; i++) g_playerPointers[i] = i < n ? alloc(sizeof(struct player)) : NULL;
    set_cur_player(0);
}

intptr_t fx_award(int i, int second)
{
    return second ? (intptr_t) g_playerPointers[i]->ptr_text_second_mp_award
                  : (intptr_t) g_playerPointers[i]->ptr_text_first_mp_award;
}

/* which: 0 KILLS, 1 LOSSES, 2 weapon of choice and awards */
void fx_menu(int i, int which)
{
    g_playerPointers[i]->mpmenuon = TRUE;
    g_playerPointers[i]->mpmenumode = which == 0 ? MENU_KILLS : which == 1 ? MENU_LOSSES : MENU_GOWOC;
}

void fx_control_type(int t) { g_CurrentPlayer->cur_player_control_type_0 = t; }

/* glyph k's pixel address in the loaded BankGothic (0) or ZurichBold (1) table */
void *fx_glyph(int zurich, int k)
{
    extern struct fontchar *ptrFontBankGothicChars, *ptrFontZurichBoldChars;
    return (zurich ? ptrFontZurichBoldChars : ptrFontBankGothicChars)[k].pixeldata;
}

int fx_egypt(void) { return LEVELID_EGYPT; }
int fx_briefing_q(void) { return BRIEFING_Q; }
unsigned int fx_player_bytes(void) { return sizeof(struct player); }
