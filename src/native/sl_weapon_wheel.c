/**
 * Native inventory bridge for the mouse weapon/equipment wheel.
 *
 * WHAT CROSSES THE THREAD BOUNDARY, and why this file exists. The game thread
 * alone may read the inventory or change what is in Bond's hands; the SDL
 * thread owns the pointer, the button and the overlay. So this file publishes
 * a bounded, pointer-free SNAPSHOT (ids, condensed labels, ammo counts) and
 * accepts one small REQUEST back. Nothing in src/platform or src/gfx ever
 * touches a game struct, and nothing here touches SDL.
 *
 * THE WHOLE FEATURE IS OPTIONAL. sl_weapon_wheel_enabled() is the WEAPON
 * WHEEL setting, which ships OFF so that the cartridge's controls and timing
 * are unchanged unless the player opts in - the same way SPRINT ships. With
 * it off this file produces an empty snapshot and accepts nothing, so there
 * is no wheel, no quick tap and no slow motion, and the middle mouse button
 * is whatever the binding registry says it is.
 *
 * REPLAY AND HEADLESS ARE INERT. `live` is the shim's single live-input
 * predicate (sl_live_input_active: a window is up AND no recorded stream is
 * loaded). A pending request is still DRAINED when not live, so nothing can
 * be banked across the start of a replay and applied later.
 *
 * A REPLAY RE-APPLIES WHAT WAS COMMITTED, not what was pointed at. Every equip
 * this file commits is written to the `.wheel` sidecar beside the input stream
 * (the SL_WHEEL_LOG block in src/platform/sl_ultra_shim.c), and a replay that
 * finds one applies those records in their own frames through this same
 * wheel_equip - whatever the WEAPON WHEEL setting reads at replay time, since
 * the setting is a current preference and a recording is a past fact. The live
 * ring still never runs during a replay: `live` is 0 and nothing above the
 * replay branch below is reached.
 *
 * EQUIPPING IS THE WATCH'S EQUIP, call for call - see wheel_equip.
 *
 * WHERE THE CLASSES COME FROM. `Objects and Attributes/weapons/weapon
 * statistics bitflags.txt` documents the whole per-item statistics record
 * that get_ptr_item_statistics returns: +0x1C ammo type, +0x20 ammo on clip,
 * +0x6C the weapon bitflags. There is NO category or class field in it, so
 * the seven-slot ring is driven by an explicit item-id table below. Two bits
 * of that record are used, each only where the table has already decided
 * what an item is:
 *
 *   WEAPONSTATBITFLAG_ONLY_1_HANDED (0x100, the note's "hold like pistol,
 *   not rifle") splits the GUN class into its two categories - see
 *   wheel_is_sidearm. It cannot define a class on its own: the note's
 *   samples column also sets it on the Rocket Launcher, Grenades and all
 *   three Mines, which are not guns of the hand at all.
 *
 *   WEAPONSTATBITFLAG_SINGLE_USE_RELOAD (0x2, "item disappears after use")
 *   holds on exactly the thrown and placed items in that samples column -
 *   Throwing Knives, Grenades, Timed / Proximity / Remote Mines, the
 *   Briefcase Bomb, Plastique, the Bug (the Covert Modem) and the Micro
 *   Camera - and not on the Hunting Knife. It is what marks a used-up item
 *   SPENT - see wheel_spent.
 *
 * The GUN / EQUIPMENT split is the game's own hand-weapon boundary, not a
 * judgement: bondinv.c:260 (bondinvItemAvailable) treats everything below
 * ITEM_BOMBCASE as a hand weapon, and bondinvGetItemByIndex's PROP_TYPE_OBJ
 * branch (bondinv.c:941) is how a non-weapon prop reaches the inventory at
 * all. Both are used here.
 *
 * SL_WHEEL_DBG=1 prints the whole derivation once per inventory change -
 * item id, the two stat bits, the raw name, the condensed label, the class
 * and the ammo pair - so the table and the condensing rules are checked
 * against what the ROM actually holds rather than against this comment.
 */
#ifndef __sgi
#include <ultra64.h>
#include <string.h>
#include <bondgame.h>
#include <bondconstants.h>
#include <bondtypes.h>
#include <music.h>
#include <snd.h>
#include "bondinv.h"
#include "bondview.h"
#include "gun.h"
#include "player.h"
#include "sl_weapon_wheel.h"

extern s32   sl_game_menu_mode(void);
extern int   sl_weapon_wheel_enabled(void);
/* The wheel-action sidecar, owned by the shim beside every other stream. */
extern int   sl_wheel_log_replay_active(void);
extern int   sl_wheel_log_take(int *kind, int *index, int *item, int *left);
extern void  sl_wheel_log_record(int kind, int index, int item, int left);
extern void  sl_wheel_log_reject(const char *why);
extern int   bondinvGetCurEquippedItem(void);
extern void  bondinvSetCurEquippedItem(int index);
extern s32   bondinvGetTextbyInvIndex(s32 index);
extern u16  *bondinvGetNameByIndex(s32 index);
extern s32   get_ammo_type_for_weapon(ITEM_IDS weapon);   /* gunfire.c */
extern char *getenv(const char *);
extern int   fprintf(void *, const char *, ...);
extern void *stderr;

/* ------------------------------------------------------------------ slots */

/* Evenly spaced clockwise from the top, indexed by the SL_WHEEL_SLOT_*
 * position (sl_weapon_wheel.h): SIDEARM at the top, the three class slots
 * down the right side, and LONGARM with the two AKIMBO slots down the left,
 * each AKIMBO slot beside the right-hand gun slot it pairs with. */
const unsigned char sl_wheel_slot_class[SL_WHEEL_SLOTS] = {
    SL_WHEEL_CLASS_GUN,        /* SIDEARM, assignable */
    SL_WHEEL_CLASS_MELEE,
    SL_WHEEL_CLASS_EXPLOSIVE,
    SL_WHEEL_CLASS_EQUIPMENT,
    SL_WHEEL_CLASS_GUN,        /* LONGARM, assignable */
    SL_WHEEL_CLASS_GUN,        /* LONGARM's AKIMBO */
    SL_WHEEL_CLASS_GUN         /* SIDEARM's AKIMBO */
};

const unsigned char sl_wheel_slot_quick[SL_WHEEL_SLOTS] = { 1, 0, 0, 0, 1, 1, 1 };

/* A LEFT slot follows the RIGHT slot beside it and has no cycle of its own. */
const signed char sl_wheel_slot_hand_of[SL_WHEEL_SLOTS] = {
    -1, -1, -1, -1, -1, SL_WHEEL_SLOT_LONGARM_R, SL_WHEEL_SLOT_SIDEARM_R
};

/* AKIMBO rather than "LEFT HAND": the slot equips a PAIR - the gun the slot
 * beside it shows, and this partner in the other hand - which is what the
 * word says and "left hand" did not. The renderer adds a paired-guns cue. */
const char *const sl_wheel_slot_label[SL_WHEEL_SLOTS] = {
    "SIDEARM", "MELEE", "EXPLOSIVE", "EQUIPMENT",
    "LONGARM", "AKIMBO", "AKIMBO"
};

/* ------------------------------------------------------------ the classes */

/* The item-id table. Every id GoldenEye can put in a hand appears exactly
 * once; anything not listed, and everything at or above ITEM_BOMBCASE, is
 * EQUIPMENT.
 *
 * MELEE carries the empty hands as well as the knives, so one direction both
 * holsters and reaches the knife, and nothing needs a slot of its own for
 * "nothing". The launchers and the two lasers are HEAVY rather than LONGARM:
 * they are shouldered or pointed at something specific rather than swapped
 * between under fire, which leaves LONGARM's two slots for the bullet
 * weapons. EXPLOSIVE is what is thrown or placed, plus the detonator that
 * sets the remote mines off - it is useless without them. */
static int wheel_class_for(s32 item, int prop_obj)
{
    if (prop_obj || item >= ITEM_BOMBCASE)
        return SL_WHEEL_CLASS_EQUIPMENT;

    switch (item) {
    case ITEM_UNARMED:
    case ITEM_FIST:
    case ITEM_KNIFE:
    case ITEM_THROWKNIFE:
        return SL_WHEEL_CLASS_MELEE;

    case ITEM_GRENADE:
    case ITEM_TIMEDMINE:
    case ITEM_PROXIMITYMINE:
    case ITEM_REMOTEMINE:
    case ITEM_GRENADELAUNCH:
    case ITEM_ROCKETLAUNCH:
    case ITEM_TANKSHELLS:
        return SL_WHEEL_CLASS_EXPLOSIVE;

    case ITEM_WPPK:
    case ITEM_WPPKSIL:
    case ITEM_TT33:
    case ITEM_SKORPION:
    case ITEM_RUGER:
    case ITEM_GOLDENGUN:
    case ITEM_SILVERWPPK:
    case ITEM_GOLDWPPK:
    case ITEM_LASER:
    case ITEM_TASER:
    case ITEM_AK47:
    case ITEM_UZI:
    case ITEM_MP5K:
    case ITEM_MP5KSIL:
    case ITEM_SPECTRE:
    case ITEM_M16:
    case ITEM_FNP90:
    case ITEM_SHOTGUN:
    case ITEM_AUTOSHOT:
    case ITEM_SNIPERRIFLE:
        return SL_WHEEL_CLASS_GUN;

    /* ITEM_TRIGGER is the remote mines' detonator and ITEM_WATCHLASER is a
     * watch gadget: both are equipment the player selects, not something
     * aimed, so both sit with the gadgets. */
    case ITEM_TRIGGER:
    case ITEM_WATCHLASER:
    default:
        return SL_WHEEL_CLASS_EQUIPMENT;
    }
}

/* THE GUNS AND THEIR ORDER. Every GUN the player owns is cycled by one of
 * the two right-hand gun slots, grouped so that a full All Guns inventory -
 * nineteen guns and more - walks in a shape that can be predicted rather
 * than in inventory order. The launchers are guns for this purpose (they are
 * aimed and fired) while still living in EXPLOSIVE's class slot, so they are
 * reachable both ways. The group is the ORDER only; which slot cycles a gun
 * is its category, wheel_is_sidearm. */
static int wheel_gun_group(s32 item, int *is_gun)
{
    *is_gun = 1;
    switch (item) {
    case ITEM_WPPK: case ITEM_WPPKSIL: case ITEM_TT33: case ITEM_RUGER:
    case ITEM_GOLDENGUN: case ITEM_SILVERWPPK: case ITEM_GOLDWPPK:
    case ITEM_LASER: case ITEM_TASER:
        return SL_WHEEL_GRP_PISTOL;
    case ITEM_SKORPION: case ITEM_UZI: case ITEM_MP5K: case ITEM_MP5KSIL:
    case ITEM_SPECTRE: case ITEM_FNP90:
        return SL_WHEEL_GRP_SMG;
    case ITEM_AK47: case ITEM_M16: case ITEM_SHOTGUN: case ITEM_AUTOSHOT:
    case ITEM_SNIPERRIFLE:
        return SL_WHEEL_GRP_RIFLE;
    case ITEM_GRENADELAUNCH: case ITEM_ROCKETLAUNCH:
        return SL_WHEEL_GRP_LAUNCHER;
    default:
        *is_gun = 0;
        return SL_WHEEL_GRP_COUNT;
    }
}

/* THE TWO GUN CATEGORIES. SIDEARM is a gun the game holds like a pistol:
 * WEAPONSTATBITFLAG_ONLY_1_HANDED, the note's "hold like pistol, not rifle"
 * (`Objects and Attributes/weapons/weapon statistics bitflags.txt`), which is
 * the bit the first-person hold itself is drawn from. LONGARM is every other
 * gun. Read from the item's own statistics record, so no item is named here.
 *
 * By that note's samples column the bit is set on the PP7 family, the DD44,
 * the Magnum, the Golden Gun, the Moonraker, the Taser, the Klobb and the
 * ZMG, and clear on the KF7, AR33, D5K, Phantom, RC-P90, both shotguns, the
 * sniper rifle and the Grenade Launcher.
 *
 * THE LAUNCHERS ARE LONGARMS whatever the bit says. They are the guns whose
 * class is EXPLOSIVE - shouldered, and also cycled by EXPLOSIVE's own slot -
 * and the samples column sets the pistol bit on the Rocket Launcher, which
 * no reading makes a sidearm. The rule is by class, not by item.
 *
 * NO CATEGORY BORROWS FROM THE OTHER. A mission that issues two pistols and
 * no rifle leaves LONGARM empty rather than showing a pistol there, which is
 * what the slot's name promises and what its count must agree with. */
static int wheel_is_sidearm(s32 item, int cls)
{
    if (cls != SL_WHEEL_CLASS_GUN) return 0;
    return bondwalkItemCheckBitflags((ITEM_IDS) item,
                                     WEAPONSTATBITFLAG_ONLY_1_HANDED) != 0;
}

/* A CARRIED PROP OBJECT, the bondinvGetItemByIndex PROP_TYPE_OBJ branch
 * (bondinv.c:947): equipment whatever its id says. NULL is an All Guns
 * virtual entry, which is a weapon. */
static int wheel_prop_obj(const InvItem *inv)
{
    return inv != NULL && inv->type == INV_ITEM_PROP
        && inv->type_inv_item.type_prop.prop != NULL
        && inv->type_inv_item.type_prop.prop->type == PROP_TYPE_OBJ;
}

/* A SINGLE-USE ITEM WITH NONE LEFT.
 *
 * THE GAME KEEPS IT. Picking up the ammo of a placed item adds the item
 * (propobj.c:10754, AMMO_BUG -> ITEM_BUG for the Covert Modem), placing it
 * spends that ammo (gun.c:2091, the throw path), and nothing removes the
 * INV_ITEM_WEAPON entry afterwards. A tree-wide search of src/ for
 * bondinvRemoveItemByID and bondinvRemovePropWeaponByID finds three callers:
 * the GoldenEye key once used (gun.c:2065), the tank shells on leaving the
 * tank (bondview2.c:5917) and the weapon case (gunfire.c:4416) - none for any
 * other single-use item. So bondinvCountTotalItemsInInv goes on counting a modem
 * that has already been installed, and the watch's own inventory goes on
 * listing it. That is Rare's inventory and it is left exactly as it is.
 *
 * WHAT "NONE LEFT" MEANS is read the way the game itself reads it: the ammo
 * supply of the item's type (get_ammo_count_for_weapon, the ammoheldarr the
 * throw spends) is empty AND no hand holds the item with a loaded magazine -
 * the magazine being the other place a drawn item's one round can be, and
 * what the game's own draw path tests before it hides a used single-use item
 * (gunfire.c:596). bondwalkItemHasAmmo is NOT the test: it requires
 * WEAPONSTATBITFLAG_HAS_AMMO, which the note's samples column shows clear on
 * the Bug and the Micro Camera (00402982), so it answers 0 for a modem that
 * is still in the bag.
 *
 * Only for the item's own inventory entry or an All Guns virtual one: a
 * carried prop is the object itself, and is removed by the game when used. An
 * item whose type tracks no ammo at all is never spent. */
static int wheel_spent(const InvItem *inv, s32 item)
{
    int h;
    if (inv != NULL && inv->type != INV_ITEM_WEAPON) return 0;
    if (item <= ITEM_UNARMED || item >= ITEM_IDS_MAX) return 0;
    if (!bondwalkItemCheckBitflags((ITEM_IDS) item, WEAPONSTATBITFLAG_SINGLE_USE_RELOAD))
        return 0;
    if (get_ammo_type_for_weapon((ITEM_IDS) item) == AMMO_NONE) return 0;
    if (get_ammo_count_for_weapon((ITEM_IDS) item) > 0) return 0;
    for (h = GUNRIGHT; h <= GUNLEFT; h++)
        if (getCurrentPlayerWeaponId((GUNHAND) h) == (ITEM_IDS) item
            && g_CurrentPlayer->hands[h].weapon_ammo_in_magazine > 0)
            return 0;
    return 1;
}

/* ------------------------------------------------- the condensed label */

/* The label budget is the slot's, not the name's: SL_WHEEL_NAME_BYTES - 1
 * characters, which the renderer's own glyph metrics are sized against, so a
 * label that reaches this bound still fits its slice at every window size the
 * overlay draws at. */
#define SL_WHEEL_LABEL_MAX (SL_WHEEL_NAME_BYTES - 1)

/* The category words wheel_label abbreviates, kept to the ones that appear in
 * the shipped names and still read correctly shortened. */
static const char *const s_label_shorten[][2] = {
    { "AUTOMATIC", "AUTO" },
    { "LAUNCHER",  "LAUNCH" }
};

/* THE OVERRIDE TABLE, for names the rules below cannot condense. It is
 * deliberately almost empty: every shipped short name the inventory reports
 * fits the budget after the rules run (measured with SL_WHEEL_DBG over a
 * full-inventory boot), so an entry here is an exception, not a translation
 * layer. An id of -1 terminates. */
static const struct { short item; const char *label; } s_label_override[] = {
    { -1, 0 }
};

/* Local, because include/string.h declares strlen over unsigned char and the
 * two prototypes would collide in this TU (the same reason sl_cheat.c keeps
 * its own). memcpy and memset are declared over void * and are used as-is. */
static int wheel_len(const char *s)
{
    int n = 0;
    while (s[n] != '\0') n++;
    return n;
}

static int wheel_has_digit(const char *w, int n)
{
    int i;
    for (i = 0; i < n; i++)
        if (w[i] >= '0' && w[i] <= '9') return 1;
    return 0;
}

static int wheel_word_eq(const char *w, int n, const char *lit)
{
    int i;
    for (i = 0; i < n; i++) {
        if (lit[i] == '\0' || w[i] != lit[i]) return 0;
    }
    return lit[n] == '\0';
}

/* Condense one inventory name into a slot label.
 *
 *   1. uppercase, ASCII-printable only, whitespace collapsed
 *   2. a "SIL..." word (the silenced variants) is removed and becomes "(S)"
 *   3. any other parenthesised word is dropped - it qualifies a name the
 *      slot has no room for ("ZMG (9MM)" -> "ZMG")
 *   4. when the FIRST word carries a digit it identifies the weapon on its
 *      own, so the rest are dropped ("DD44 DOSTOVEI" -> "DD44"). This is
 *      what keeps the rules language-independent: it reads the shape of the
 *      name, not a list of words in one language.
 *   5. the shorten table above
 *   6. "(S)" is appended if a silenced variant was recognised at step 2
 *   7. while the label is over budget and more than one word remains, the
 *      LAST word goes; then, as a floor, it is truncated
 *
 * An empty or unreadable name becomes "ITEM", which is what an unrecognised
 * prop shows on the watch's own page. */
static void wheel_label(char *dst, const u16 *game_name, s32 item)
{
    const unsigned char *p = (const unsigned char *) game_name;
    char work[64];
    const char *word[8];
    int wlen[8];
    int i, n = 0, nwords = 0, sil = 0, len, budget = SL_WHEEL_LABEL_MAX;

    for (i = 0; s_label_override[i].item >= 0; i++) {
        if (s_label_override[i].item == (short) item) {
            memcpy(dst, s_label_override[i].label,
                   (unsigned) wheel_len(s_label_override[i].label) + 1);
            return;
        }
    }

    if (p == NULL) { memcpy(dst, "ITEM", 5); return; }

    /* 1 */
    while (*p != '\0' && n < (int) sizeof work - 1) {
        unsigned char c = *p++;
        if (c >= 'a' && c <= 'z') c = (unsigned char) (c - 'a' + 'A');
        if (c == '\t' || c == '\n' || c == '\r') c = ' ';
        if (c < ' ' || c > '~') continue;
        if (c == ' ' && (n == 0 || work[n - 1] == ' ')) continue;
        work[n++] = (char) c;
    }
    while (n > 0 && work[n - 1] == ' ') n--;
    work[n] = '\0';
    if (n == 0) { memcpy(dst, "ITEM", 5); return; }

    for (i = 0; i < n; ) {
        int start = i;
        while (i < n && work[i] != ' ') i++;
        if (nwords < 8) { word[nwords] = work + start; wlen[nwords] = i - start; nwords++; }
        while (i < n && work[i] == ' ') i++;
    }

    /* 2 and 3. The silencer test is on the WHOLE word, with any brackets
     * stripped: a prefix test on "SIL" also fires on "SILVER PP7", which the
     * ROM's own short names carry, and would have condensed the Silver PP7
     * and the silenced PP7 to the same label (measured 2026-12-01). */
    for (i = 0; i < nwords; i++) {
        const char *w = word[i];
        int l = wlen[i], off = 0;
        while (l > 0 && (w[off] == '(')) { off++; l--; }
        while (l > 0 && (w[off + l - 1] == ')')) l--;
        if (nwords > 1
            && (wheel_word_eq(w + off, l, "SIL")
                || wheel_word_eq(w + off, l, "SILENCED")
                || wheel_word_eq(w + off, l, "SILENCER"))) {
            sil = 1;
            wlen[i] = 0;
        } else if (wlen[i] > 0 && w[0] == '(' && nwords > 1) {
            wlen[i] = 0;
        }
    }

    /* 4 */
    if (wlen[0] > 0 && wheel_has_digit(word[0], wlen[0])) {
        for (i = 1; i < nwords; i++) wlen[i] = 0;
    }

    /* 5 */
    for (i = 0; i < nwords; i++) {
        unsigned j;
        for (j = 0; j < sizeof s_label_shorten / sizeof s_label_shorten[0]; j++) {
            if (wheel_word_eq(word[i], wlen[i], s_label_shorten[j][0])) {
                word[i] = s_label_shorten[j][1];
                wlen[i] = wheel_len(s_label_shorten[j][1]);
                break;
            }
        }
    }

    if (sil) budget -= 4;                 /* room for " (S)" */
    if (budget < 3) budget = 3;

    /* 7, over the surviving words */
    for (;;) {
        int last = -1;
        len = 0;
        for (i = 0; i < nwords; i++) {
            if (wlen[i] == 0) continue;
            if (len > 0) len++;
            len += wlen[i];
            last = i;
        }
        if (len <= budget || last < 0) break;
        {
            int kept = 0;
            for (i = 0; i < nwords; i++) if (wlen[i] > 0) kept++;
            if (kept <= 1) break;
        }
        wlen[last] = 0;
    }

    n = 0;
    for (i = 0; i < nwords; i++) {
        int k;
        if (wlen[i] == 0) continue;
        if (n > 0 && n < budget) dst[n++] = ' ';
        for (k = 0; k < wlen[i] && n < budget; k++) dst[n++] = word[i][k];
    }
    if (n == 0) { memcpy(dst, "ITEM", 5); return; }
    if (sil) {
        const char *s = " (S)";
        for (i = 0; i < 4 && n < SL_WHEEL_LABEL_MAX; i++) dst[n++] = s[i];
    }
    dst[n] = '\0';
}

/* ------------------------------------------------------------------ ammo */

/* CLIP AND RESERVE. The reserve is per AMMO TYPE and always knowable
 * (gunfire.c:5931 get_ammo_count_for_weapon reads ammoheldarr[AmmoType]).
 * The magazine is per HAND, not per weapon (bondview.h:141
 * weapon_ammo_in_magazine), so it is reported only for what the right hand
 * is actually holding; -1 everywhere else is "not tracked", which the
 * renderer draws as a reserve-only count rather than inventing a number.
 *
 * The empty hands and the hunting knife carry an ammo type whose count is
 * meaningless on the ring (the samples column of the bitflags note shows
 * them sharing the ordinary flag shape), so ammo is suppressed for them by
 * ITEM rather than by a stat bit; the throwing knife, which shares their
 * class, does have a count and keeps it. */
static void wheel_ammo(sl_weapon_wheel_item *e, s32 item, int cls)
{
    e->clip = -1;
    e->reserve = -1;
    (void) cls;
    if (item == ITEM_FIST || item == ITEM_KNIFE
        || item <= ITEM_UNARMED || item >= ITEM_BOMBCASE) {
        e->flags |= SL_WHEEL_ITEM_NO_AMMO;
        return;
    }
    if (bondwalkItemCheckBitflags((ITEM_IDS) item, WEAPONSTATBITFLAG_HIDE_AMMO_DISPLAY)) {
        e->flags |= SL_WHEEL_ITEM_NO_AMMO;
        return;
    }
    e->reserve = (short) get_ammo_count_for_weapon((ITEM_IDS) item);
    if (getCurrentPlayerWeaponId(GUNRIGHT) == (ITEM_IDS) item) {
        e->flags |= SL_WHEEL_ITEM_IN_HAND;
        e->clip = (short) g_CurrentPlayer->hands[GUNRIGHT].weapon_ammo_in_magazine;
    }
}

/* ----------------------------------------------------------- the equip */

/* THE WATCH EQUIPMENT PAGE'S EQUIP, call for call: src/game/options.c
 * sub_GAME_7F0A8378, which is what START and a pointer click on that page
 * run. Its guard, its two wrapper calls in that order, its index write and
 * its confirm sound:
 *
 *     if (getCurrentPlayerWeaponId(0) == bondinvGetTextbyInvIndex(idx)) return;
 *     currentPlayerUnEquipWeaponWrapper(0, bondinvGetTextbyInvIndex(idx));
 *     currentPlayerUnEquipWeaponWrapper(1, 0);
 *     bondinvSetCurEquippedItem(idx);
 *     D_800409C4 = 10;
 *     sndPlaySfx(g_musicSfxBufferPtr, CAMERA_BEEP1_SFX, 0);
 *
 * The guard is by HELD WEAPON ID, not by index, which is why this takes the
 * item rather than comparing the index with equipcuritem: those two disagree
 * whenever something else changed the hand since the last watch equip.
 *
 * TWO DELIBERATE DIFFERENCES.
 *
 * D_800409C4 is not armed. It is the inventory page's "just equipped" flash
 * counter and it is only decremented while that page DRAWS (options.c:2832),
 * so arming it from here would leave the flash pending and spend it on
 * whatever the player opens the watch to next. Nothing else reads it.
 *
 * THE CONFIRM BEEP IS FOR EQUIPMENT ONLY. On the watch it confirms a choice
 * made on a paused menu page, for every item alike. On the ring it would
 * sound on every routine weapon change - a gun, the knife, a grenade, the
 * quick tap's holster - where the game already gives its own cue: the raise
 * that follows a change plays the item's draw sound (gunfire.c:3674-3710,
 * PICKUP_GUN_SFX, the knife and mine sounds, the laser's). So it sounds only
 * when the entry put in the right hand is of the EQUIPMENT class
 * (wheel_class_for: gadgets, mission items, the detonator, the watch laser) -
 * a selection that is not a weapon and is easy to make by mistake on a ring
 * of seven. One rule, decided here, so a release, the right-stick click, the
 * quick tap's redraw and a replayed record all sound alike, and each equip
 * that changes the hands sounds at most once. No sound is added.
 *
 * A zero item id is a real, equippable value here (an unrecognised prop on
 * the watch's own page) and must not be replaced by a weapon.
 *
 * `kind` is SL_WHEEL_ACT_*: it is written to the recording so that a sidecar
 * says which gesture produced an equip, and it is carried back unchanged on a
 * replay so re-recording a replay reproduces the file byte for byte. It
 * changes nothing the game does.
 *
 * THE RECORD IS WRITTEN PAST THE GUARD, so the sidecar holds exactly the
 * equips that took effect. The no-op case - the ring released over what is
 * already in both hands - is not an action and writes nothing, which is what
 * makes a replay's re-check of the same guard agree with the recording. */
static void wheel_equip(s32 index, s32 item, s32 left, int kind)
{
    int beep;

    /* A PAIR IS ONLY EVER ONE THE GAME OFFERS. The watch's own equipment page
     * cannot equip a pair at all - it passes 0 to the left hand on every
     * equip - so a dual selection is that same call with the left hand given
     * the partner instead of nothing, and the partner is re-checked here,
     * on the game thread, against bondinvItemAvailableForHand. */
    if (left != ITEM_UNARMED
        && !bondinvItemAvailableForHand((ITEM_IDS) item, (ITEM_IDS) left))
        left = ITEM_UNARMED;
    if (getCurrentPlayerWeaponId(GUNRIGHT) == (ITEM_IDS) item
        && getCurrentPlayerWeaponId(GUNLEFT) == (ITEM_IDS) left)
        return;
    beep = wheel_class_for(item, wheel_prop_obj(bondinvGetItemByIndex(index)))
           == SL_WHEEL_CLASS_EQUIPMENT;
    currentPlayerUnEquipWeaponWrapper(GUNRIGHT, (enum ITEM_IDS) item);
    currentPlayerUnEquipWeaponWrapper(GUNLEFT, (enum ITEM_IDS) left);
    bondinvSetCurEquippedItem((int) index);
    if (beep)
        sndPlaySfx((struct ALBankAlt_s *) g_musicSfxBufferPtr, CAMERA_BEEP1_SFX, NULL);
    sl_wheel_log_record(kind, (int) index, (int) item, (int) left);
}

/* ------------------------------------------- the sidecar's own id check */

/* WHICH ITEM IDS A RECORD OF EACH KIND MAY CARRY, asked by the sidecar reader
 * (the SL_WHEEL_LOG block in src/platform/sl_ultra_shim.c) as it loads the
 * file, before a frame has run. The reader owns the framing; the ids are this
 * file's, and cannot be checked there at all, because that file is built
 * against host headers only and never sees bondconstants.h.
 *
 * The bounds are read off the three paths that write a record:
 *
 *   RING      the entry's item, which is whatever bondinvGetTextbyInvIndex
 *             reports for an inventory index - INCLUDING 0, a real equippable
 *             value for an unrecognised prop - and a partner, which comes from
 *             the [ITEM_FIST, ITEM_BOMBCASE) hand-weapon scan in the poll
 *             below, or ITEM_UNARMED for an empty left hand.
 *   HOLSTER   the entry the inventory offers as the empty hands, ITEM_UNARMED
 *             normally and ITEM_FIST under the all-guns inventory, with the
 *             left hand always empty.
 *   REDRAW    what was put away, which was in the right hand and was neither
 *             of the empty-hand ids, with the left hand it was held in. The
 *             upper bound is the whole id space, not the hand-weapon boundary:
 *             currentPlayerUnEquipWeaponWrapper writes hands[].weaponnum from
 *             whatever id it is given (gun.c:1263), so an EQUIPMENT entry at
 *             or above ITEM_BOMBCASE - the Plans, the Datathief, any mission
 *             item - is genuinely in the right hand once it is equipped, and
 *             the quick tap that puts it away and takes it back out records
 *             that id. Bounding REDRAW at ITEM_BOMBCASE refused such a
 *             sidecar at load time, before a frame had run.
 *
 * NULL when the pair is in range, else the reason, which the reader prints.
 * Pure arithmetic over two ints - no inventory and no player record - which is
 * what makes it answerable at load time. It cannot tell whether an id is one
 * the player OWNS: that is a question about one frame, and wheel_replay_apply
 * is where it is asked. */
const char *sl_wheel_record_id_fault(int kind, int item, int left);
const char *sl_wheel_record_id_fault(int kind, int item, int left)
{
    int hand_ok = (left == ITEM_UNARMED)
                || (left >= ITEM_FIST && left < ITEM_BOMBCASE);

    switch (kind) {
    case SL_WHEEL_ACT_CLASS:
    case SL_WHEEL_ACT_RING:
        if (item < ITEM_UNARMED || item >= ITEM_IDS_MAX)
            return "item id is outside the item range";
        if (!hand_ok)
            return "left-hand id is neither empty nor a hand weapon";
        return NULL;
    case SL_WHEEL_ACT_HOLSTER:
        if (item != ITEM_UNARMED && item != ITEM_FIST)
            return "a holster's item id is not one of the empty hands";
        if (left != ITEM_UNARMED)
            return "a holster leaves the left hand empty";
        return NULL;
    case SL_WHEEL_ACT_REDRAW:
        if (item <= ITEM_FIST || item >= ITEM_IDS_MAX)
            return "a redraw's item id is not one a hand can hold";
        if (!hand_ok)
            return "left-hand id is neither empty nor a hand weapon";
        return NULL;
    default:
        return "unknown action kind";
    }
}

/*
 * THE RECORDED ACTIONS DUE AT THIS FRAME, applied before anything else in the
 * poll so that a replay commits them at the point in the frame the recording
 * committed them at - this function is the producer's one call site in the
 * per-frame block, and nothing between here and wheel_equip changes game
 * state.
 *
 * Inert without a sidecar: sl_wheel_log_take answers 0 and this costs one
 * pointer test per frame.
 *
 * EVERY RECORD IS RE-CHECKED AGAINST THIS FRAME, and nothing is applied
 * partially. The reader has already refused anything the bytes alone can
 * convict; what is left is the question only this side can answer - whether
 * the frame the replay is in agrees with the frame the record was written in -
 * and each check below is one of the live path's own preconditions, so a
 * record that passes them reaches an equip under exactly the conditions the
 * recording's equip ran under:
 *
 *   the index addresses this frame's inventory, and that index still reports
 *   the recorded item - the live ring's own guard, which is why the sidecar
 *   carries the pair rather than an index alone (bondinvSetCurEquippedItem
 *   stores whatever index it is given, so an unchecked index silently equips
 *   the wrong entry);
 *   a pair is one the game offers for that right hand - wheel_equip would
 *   otherwise quietly drop the left hand and equip a single weapon;
 *   a HOLSTER had something drawn and a REDRAW had not, the two states the
 *   quick tap chooses between;
 *   the record changes something: a record exists only because wheel_equip's
 *   guard let it through, so hands that already hold the pair mean the frames
 *   do not correspond.
 *
 * A FAILURE STOPS THE RUN, through sl_wheel_log_reject, which names the record
 * and the reason and exits nonzero - the same mechanism the exact-run sidecar
 * checks use. There is no "apply it anyway" and no "skip it": both produce a
 * witness that reproduces something the session never did, and a replay that
 * silently drifts is worse than one that stops.
 *
 * The POINTER TEST is one of those checks rather than a separate case: the
 * recorded action is a fact about what the simulation did, so a menu, the
 * camera mode or the setting cannot veto it, but wheel_equip reads the hands
 * through the player record and a frame without one cannot be the frame the
 * record was written in.
 */
static void wheel_replay_apply(void)
{
    int kind = 0, index = 0, item = 0, left = 0;

    if (!sl_wheel_log_replay_active())
        return;

    while (sl_wheel_log_take(&kind, &index, &item, &left)) {
        int count, held, bare;

        if (g_CurrentPlayer == NULL || g_CurrentPlayer->prop == NULL) {
            sl_wheel_log_reject("there is no player record to equip through");
            return;
        }

        /* Capped as the live snapshot is, so this is the same index space the
         * recording's request was checked against. */
        count = bondinvCountTotalItemsInInv();
        if (count > SL_WHEEL_MAX_ITEMS) count = SL_WHEEL_MAX_ITEMS;
        if (index >= count) {
            sl_wheel_log_reject("the inventory index is past the end of this "
                                "frame's inventory");
            return;
        }
        if ((int) bondinvGetTextbyInvIndex((s32) index) != item) {
            sl_wheel_log_reject("this frame's inventory reports a different "
                                "item at that index");
            return;
        }
        if (left != ITEM_UNARMED
            && !bondinvItemAvailableForHand((ITEM_IDS) item, (ITEM_IDS) left)) {
            sl_wheel_log_reject("the game does not offer that left-hand "
                                "partner for the recorded right hand");
            return;
        }

        held = (int) getCurrentPlayerWeaponId(GUNRIGHT);
        bare = (held == ITEM_UNARMED || held == ITEM_FIST);
        if (kind == SL_WHEEL_ACT_HOLSTER && bare) {
            sl_wheel_log_reject("a holster was recorded but nothing is drawn");
            return;
        }
        if (kind == SL_WHEEL_ACT_REDRAW && !bare) {
            sl_wheel_log_reject("a redraw was recorded but a weapon is already "
                                "drawn");
            return;
        }
        if (held == item
            && (int) getCurrentPlayerWeaponId(GUNLEFT) == left) {
            sl_wheel_log_reject("both hands already hold what the record "
                                "equips, so the equip it was written past "
                                "cannot have happened in this frame");
            return;
        }

        wheel_equip((s32) index, (s32) item, (s32) left, kind);
    }
}

/* ------------------------------------------------------------ the bridge */

static sl_weapon_wheel_snapshot s_snapshot;
static unsigned char s_busy;
static int s_request;      /* ((item + 1) << 16) | (index + 1); 0 = none */
static int s_request_left; /* that request's left hand, 0 for none */
static int s_toggle;       /* the quick tap */
static int s_class_request; /* number key 1..5, drained on the game thread */
static unsigned s_serial;
static int s_drawn_item = -1;   /* what the holster toggle redraws */
static int s_drawn_left;        /* ...and in which left hand */
/* Last actually equipped option per number-key class, including its left
 * hand. Item + 1 keeps ITEM_UNARMED distinct from the unset zero. */
static int s_key_last_item[6];
static int s_key_last_left[6];
static int s_dbg = -1;

/* The left hand's item for the snapshot: 0 for the empty hand. The id is
 * the game's own (getCurrentPlayerWeaponId, as wheel_equip's guard reads
 * it); ITEM_UNARMED is 0, and anything outside a short becomes 0 as well. */
static short wheel_left_held(void)
{
    int left = (int) getCurrentPlayerWeaponId(GUNLEFT);
    return (short) (left > 0 && left <= 0x7FFF ? left : 0);
}

/* The entry holding `item`, or -1. The snapshot is this frame's, so the
 * index it reports is valid for this frame's equip. */
static int wheel_find_item(const sl_weapon_wheel_snapshot *s, int item)
{
    int i;
    for (i = 0; i < s->count; i++)
        if (s->items[i].item == (short) item) return i;
    return -1;
}

/* Map the five keyboard groups onto the inventory classification already used
 * by the ring. Melee shares equipment so every owned item remains reachable;
 * the remote mine detonator stays with the explosives it operates. */
static int wheel_key_class(const sl_weapon_wheel_item *e)
{
    if (e->cls == SL_WHEEL_CLASS_EXPLOSIVE || e->item == ITEM_TRIGGER)
        return 4;
    if (e->cls == SL_WHEEL_CLASS_EQUIPMENT || e->cls == SL_WHEEL_CLASS_MELEE)
        return 5;
    if (e->cls != SL_WHEEL_CLASS_GUN || !(e->flags & SL_WHEEL_ITEM_GUN))
        return 0;
    if (e->grp == SL_WHEEL_GRP_PISTOL) return 1;
    if (e->grp == SL_WHEEL_GRP_RIFLE) return 2;
    if (e->grp == SL_WHEEL_GRP_SMG) return 3;
    return 4; /* launchers */
}

static void wheel_cycle_class(const sl_weapon_wheel_snapshot *s, int key_class)
{
    int i, variant, count = 0, current = -1, remembered = -1;
    int remembered_single = -1, choice, held_class = 0;
    int held = (int) getCurrentPlayerWeaponId(GUNRIGHT);
    int held_left = (int) getCurrentPlayerWeaponId(GUNLEFT);
    if (key_class < 1 || key_class > 5 || s->count == 0) return;

    if (s->current >= 0 && s->current < s->count
        && s->items[s->current].item == held) {
        held_class = wheel_key_class(&s->items[s->current]);
        if (held_class >= 1 && held_class <= 5) {
            s_key_last_item[held_class] = held + 1;
            s_key_last_left[held_class] = held_left;
        }
    }

    /* Every gun is one single option plus the pairs the inventory actually
     * offers. Remembered pairs are resolved against this frame's inventory,
     * so a lost partner cannot be equipped from stale class history. */
    for (i = 0; i < s->count; i++) {
        const sl_weapon_wheel_item *e = &s->items[i];
        if (wheel_key_class(e) != key_class || (e->flags & SL_WHEEL_ITEM_SPENT))
            continue;
        for (variant = 0; variant <= e->left_n; variant++) {
            int left = variant ? e->left_item[variant - 1] : ITEM_UNARMED;
            if (e->item == held && left == held_left)
                current = count;
            if (s_key_last_item[key_class] == e->item + 1) {
                if (left == s_key_last_left[key_class]) remembered = count;
                if (left == ITEM_UNARMED) remembered_single = count;
            }
            count++;
        }
    }
    if (count == 0) return;
    choice = held_class == key_class && current >= 0 ? (current + 1) % count
           : remembered >= 0 ? remembered
           : remembered_single >= 0 ? remembered_single : 0;
    count = 0;
    for (i = 0; i < s->count; i++) {
        const sl_weapon_wheel_item *e = &s->items[i];
        if (wheel_key_class(e) != key_class || (e->flags & SL_WHEEL_ITEM_SPENT))
            continue;
        for (variant = 0; variant <= e->left_n; variant++) {
            if (count++ != choice) continue;
            wheel_equip(i, e->item,
                        variant ? e->left_item[variant - 1] : ITEM_UNARMED,
                        SL_WHEEL_ACT_CLASS);
            return;
        }
    }
}

void sl_weapon_wheel_poll(int live)
{
    sl_weapon_wheel_snapshot next;
    int request = __atomic_exchange_n(&s_request, 0, __ATOMIC_ACQ_REL);
    int toggle  = __atomic_exchange_n(&s_toggle, 0, __ATOMIC_ACQ_REL);
    int key_class = __atomic_exchange_n(&s_class_request, 0, __ATOMIC_ACQ_REL);
    int i, count = 0, changed = 0;

    memset(&next, 0, sizeof next);
    next.current = -1;

    /* A new trip through the title is a new run. Keep a class's last choice
     * while the watch is open, but not across different save games. */
    if (sl_game_menu_mode() == 2) {
        memset(s_key_last_item, 0, sizeof s_key_last_item);
        memset(s_key_last_left, 0, sizeof s_key_last_left);
    }

    /* A RECORDED RUN'S OWN ACTIONS FIRST, and before the setting is consulted:
     * a replay reproduces what the session committed whether or not the ring
     * is switched on now. Nothing here when no sidecar was found. */
    wheel_replay_apply();

    if (!live || (!sl_weapon_wheel_enabled() && !key_class)) {
        /* The request has already been drained above: nothing banks across
         * a replay start, a menu or the setting being turned off. */
        if (!__atomic_test_and_set(&s_busy, __ATOMIC_ACQUIRE)) {
            s_snapshot = next;
            __atomic_clear(&s_busy, __ATOMIC_RELEASE);
        }
        return;
    }

    if (sl_game_menu_mode() == 0 && g_CurrentPlayer != NULL
        && g_CurrentPlayer->prop != NULL && !g_CurrentPlayer->bonddead
        && g_CameraMode == CAMERAMODE_FP) {
        count = bondinvCountTotalItemsInInv();
        if (count > SL_WHEEL_MAX_ITEMS) count = SL_WHEEL_MAX_ITEMS;
        next.count = count;
        next.current = bondinvGetCurEquippedItem();
        next.current_left = wheel_left_held();
        /* The gauges' own inputs, read where the in-game gauge reads them
         * (bondview2.c:9336 / :9341 pass exactly these two to
         * hudMakeDamageSegments), so the ring cannot show a different number
         * from the watch. */
        next.health = g_CurrentPlayer->apparenthealth;
        next.armour = g_CurrentPlayer->apparentarmour;
        /* The objective list the open ring shows beside itself, read under
         * the same in-play condition as the inventory; outside it the list
         * stays empty with everything else. Read-only (see the file). */
        sl_wheel_objectives_fill(&next.objectives);

        for (i = 0; i < count; i++) {
            sl_weapon_wheel_item *e = &next.items[i];
            InvItem *inv = bondinvGetItemByIndex(i);
            s32 item = bondinvGetTextbyInvIndex(i);
            int prop_obj = wheel_prop_obj(inv);

            e->left_n = 0;
            e->index = (short) i;
            e->item = (short) item;
            e->cls = (unsigned char) wheel_class_for(item, prop_obj);
            e->flags = 0;
            e->grp = SL_WHEEL_GRP_COUNT;
            if (!prop_obj) {
                int gun = 0, grp = wheel_gun_group(item, &gun);
                if (gun) {
                    e->flags |= SL_WHEEL_ITEM_GUN;
                    e->grp = (unsigned char) grp;
                    if (wheel_is_sidearm(item, e->cls))
                        e->flags |= SL_WHEEL_ITEM_SIDEARM;
                }
                if (item == ITEM_UNARMED || item == ITEM_FIST)
                    e->flags |= SL_WHEEL_ITEM_BARE;
            }
            if (wheel_spent(inv, item))
                e->flags |= SL_WHEEL_ITEM_SPENT;
            wheel_ammo(e, item, e->cls);
            wheel_label(e->name, bondinvGetNameByIndex(i), item);

            /* THE LEFT HAND'S PARTNERS, asked of the game rather than
             * derived: bondinvItemAvailableForHand answers for a real
             * INV_ITEM_DUAL entry (pickup pairs, intro pairs, cheat pairs,
             * mixed pairs included) and for the All Guns virtual same-weapon
             * pair, and refuses everything else. ITEM_UNARMED is skipped
             * because an empty left hand is what the RIGHT slot already
             * equips. */
            if ((e->flags & SL_WHEEL_ITEM_GUN) != 0) {
                s32 l;
                for (l = ITEM_FIST; l < ITEM_BOMBCASE
                                 && e->left_n < SL_WHEEL_LEFT_MAX; l++) {
                    if (bondinvItemAvailableForHand((ITEM_IDS) item,
                                                    (ITEM_IDS) l))
                        e->left_item[e->left_n++] = (short) l;
                }
            }
        }

        {
            ITEM_IDS held = getCurrentPlayerWeaponId(GUNRIGHT);
            if (held != ITEM_UNARMED && held != ITEM_FIST) {
                s_drawn_item = (int) held;
                s_drawn_left = (int) getCurrentPlayerWeaponId(GUNLEFT);
            }
        }

        /* THE REQUEST IS CHECKED AGAINST THIS FRAME'S INVENTORY. The SDL
         * thread posted an index and the item it was showing; if a pickup or
         * a loss has shifted the list under the open wheel the pair no
         * longer matches and nothing is equipped - the player never gets
         * something they did not point at. */
        if (request != 0) {
            int idx = (request & 0xFFFF) - 1;
            int want = ((request >> 16) & 0xFFFF) - 1;
            int left = __atomic_load_n(&s_request_left, __ATOMIC_ACQUIRE);
            if (idx >= 0 && idx < count && next.items[idx].item == (short) want)
                wheel_equip(idx, want, left, SL_WHEEL_ACT_RING);
        }

        /* LEGACY TOGGLE REQUEST: live input no longer calls this producer.
         * Both paths go through wheel_equip, so the hand and the ammo are the
         * watch's and the sound is wheel_equip's one rule: a holster is
         * silent, a redraw beeps only for equipment. */
        if (toggle) {
            ITEM_IDS held = getCurrentPlayerWeaponId(GUNRIGHT);
            int drawn = (held != ITEM_UNARMED && held != ITEM_FIST);
            int at = -1, back_left = 0;
            if (drawn) {
                /* Holster to whatever entry the inventory offers as the empty
                 * hands. It is ITEM_UNARMED normally and ITEM_FIST under the
                 * all-guns inventory, so the ENTRY is searched for rather
                 * than an id assumed. */
                for (i = 0; i < next.count; i++)
                    if ((next.items[i].flags & SL_WHEEL_ITEM_BARE) != 0) { at = i; break; }
            } else if (s_drawn_item >= 0) {
                /* Back to the state that was put away, pair included. */
                at = wheel_find_item(&next, s_drawn_item);
                back_left = s_drawn_left;
            }
            if (at >= 0)
                wheel_equip(at, next.items[at].item, back_left,
                            drawn ? SL_WHEEL_ACT_HOLSTER : SL_WHEEL_ACT_REDRAW);
        }

        if (key_class)
            wheel_cycle_class(&next, key_class);

        if (request != 0 || toggle || key_class) {
            next.current = bondinvGetCurEquippedItem();
            next.current_left = wheel_left_held();
        }
    }

    /* The SERIAL is what the input model watches: it advances only when the
     * SET of entries the ring offers changes, so an open wheel keeps its
     * selection while ammo counts move under it and re-seats itself when the
     * list does not mean the same thing any more. An entry becoming SPENT, or
     * usable again on a pickup, is such a change: the ring stops or starts
     * offering it. */
    if (next.count != s_snapshot.count) {
        changed = 1;
    } else {
        for (i = 0; i < next.count; i++)
            if (next.items[i].item != s_snapshot.items[i].item
                || ((next.items[i].flags ^ s_snapshot.items[i].flags)
                    & SL_WHEEL_ITEM_SPENT) != 0) { changed = 1; break; }
    }
    if (changed) s_serial++;
    next.serial = s_serial;

    if (s_dbg < 0) {
        const char *e = getenv("SL_WHEEL_DBG");
        s_dbg = (e != NULL && *e != '\0' && *e != '0');
    }
    if (s_dbg && changed) {
        fprintf(stderr, "sl_wheel: %d entries (equipped index %d)\n",
                next.count, next.current);
        for (i = 0; i < next.count; i++) {
            const sl_weapon_wheel_item *e = &next.items[i];
            u16 *raw = bondinvGetNameByIndex(i);
            int stats = e->item > ITEM_UNARMED && e->item < ITEM_BOMBCASE;
            int k;
            fprintf(stderr, "sl_wheel:  [%2d] item=%3d cls=%d grp=%d gun=%d"
                            " sidearm=%d spent=%d"
                            " one_handed=%d single_use=%d dual=%d clip=%d"
                            " res=%d \"%s\" raw=\"%s\" left=",
                    (int) e->index, (int) e->item, (int) e->cls, (int) e->grp,
                    (e->flags & SL_WHEEL_ITEM_GUN) != 0 ? 1 : 0,
                    (e->flags & SL_WHEEL_ITEM_SIDEARM) != 0 ? 1 : 0,
                    (e->flags & SL_WHEEL_ITEM_SPENT) != 0 ? 1 : 0,
                    stats ? (int) (bondwalkItemCheckBitflags((ITEM_IDS) e->item,
                              WEAPONSTATBITFLAG_ONLY_1_HANDED) != 0) : -1,
                    stats ? (int) (bondwalkItemCheckBitflags((ITEM_IDS) e->item,
                              WEAPONSTATBITFLAG_SINGLE_USE_RELOAD) != 0) : -1,
                    stats ? (int) (bondwalkItemCheckBitflags((ITEM_IDS) e->item,
                              WEAPONSTATBITFLAG_CAN_DUAL_WIELD) != 0) : -1,
                    (int) e->clip, (int) e->reserve, e->name,
                    raw ? (const char *) raw : "");
            for (k = 0; k < (int) e->left_n; k++)
                fprintf(stderr, "%s%d", k ? "," : "", (int) e->left_item[k]);
            fprintf(stderr, "%s\n", e->left_n ? "" : "-");
        }
    }

    if (!__atomic_test_and_set(&s_busy, __ATOMIC_ACQUIRE)) {
        s_snapshot = next;
        __atomic_clear(&s_busy, __ATOMIC_RELEASE);
    }
}

int sl_weapon_wheel_read(sl_weapon_wheel_snapshot *out)
{
    if (!out || __atomic_test_and_set(&s_busy, __ATOMIC_ACQUIRE))
        return 0;
    *out = s_snapshot;
    __atomic_clear(&s_busy, __ATOMIC_RELEASE);
    return 1;
}

void sl_weapon_wheel_request(int index, int item, int left)
{
    if (index < 0 || index >= SL_WHEEL_MAX_ITEMS) return;
    if (item < 0 || item > 0xFFFE) return;
    if (left < 0 || left > 0xFFFE) left = 0;
    /* The left hand first, so the game thread that sees the request sees the
     * pair it belongs to. */
    __atomic_store_n(&s_request_left, left, __ATOMIC_RELEASE);
    __atomic_store_n(&s_request, ((item + 1) << 16) | (index + 1), __ATOMIC_RELEASE);
}

void sl_weapon_wheel_request_toggle(void)
{
    __atomic_store_n(&s_toggle, 1, __ATOMIC_RELEASE);
}

void sl_weapon_wheel_request_class_cycle(int key_class)
{
    if (key_class >= 1 && key_class <= 5)
        __atomic_store_n(&s_class_request, key_class, __ATOMIC_RELEASE);
}
#endif
