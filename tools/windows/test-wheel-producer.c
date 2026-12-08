/* Checks for the weapon wheel's game-thread producer: the real
 * src/native/sl_weapon_wheel.c, included here and built with the game's
 * flags and include path, against stubbed game accessors (signatures from the
 * game's own headers). What it checks:
 *
 *   - THE GUN CATEGORIES: SL_WHEEL_ITEM_SIDEARM over every gun id, with the
 *     item statistics bitflags stubbed to the values the docs note's samples
 *     column records (`Objects and Attributes/weapons/weapon statistics
 *     bitflags.txt`), so the split is the one the game's own hold bit gives;
 *     the launchers are LONGARMs.
 *   - SPENT: a single-use item with no supply and no loaded magazine in a
 *     hand is marked SL_WHEEL_ITEM_SPENT and STAYS in the snapshot at its
 *     index; anything else is not; the serial advances when the mark flips
 *     and not when an ordinary ammo count moves.
 *   - THE CONFIRM BEEP: CAMERA_BEEP1_SFX on an equip of an EQUIPMENT-class
 *     entry and on nothing else - guns, pairs, melee, explosives, the quick
 *     tap's holster - with the same rule on the quick tap's redraw and on a
 *     replayed record; a no-op equip makes no sound and writes no record;
 *     each equip sounds at most once.
 *
 * No game, ROM or window. Built and run by tools/windows/wheelobjtest.py. */
#include "../../src/native/sl_weapon_wheel.c"

extern int printf(const char *, ...);
extern int sprintf(char *, const char *, ...);

/* ---- the stubbed game ---------------------------------------------------- */
enum { K_WEAP, K_OBJ, K_PWEAP, K_VIRT };
typedef struct { int item; int kind; const char *name; } fake_ent;

static fake_ent  fe[48];
static int       fe_n;
static InvItem   fe_inv[48];
static PropRecord fe_prop[48];
static int       ammo_held[64];
static int       cur_index = -1;
static struct player fake_player;
static PropRecord fake_player_prop;

static int sfx_calls, sfx_beeps, sfx_last = -1;
static int rec_n, rec_kind, rec_item, rec_left;
static int unequips;

/* The replay queue the sidecar reader would hand out. */
static int rq_on, rq_n, rq_pos;
static int rq_kind[8], rq_index[8], rq_item[8], rq_left[8];
static int rejects;

struct ALBankAlt_s;
ALBank *g_musicSfxBufferPtr;
enum CAMERAMODE g_CameraMode = CAMERAMODE_FP;
struct player *g_CurrentPlayer = &fake_player;
void *stderr;

static int fake_menu_mode;
s32 sl_game_menu_mode(void) { return fake_menu_mode; }
static int wheel_enabled = 1;
int sl_weapon_wheel_enabled(void) { return wheel_enabled; }
int sl_wheel_log_replay_active(void) { return rq_on; }
int sl_wheel_log_take(int *kind, int *index, int *item, int *left)
{
    if (rq_pos >= rq_n) return 0;
    *kind = rq_kind[rq_pos]; *index = rq_index[rq_pos];
    *item = rq_item[rq_pos]; *left = rq_left[rq_pos];
    rq_pos++;
    return 1;
}
void sl_wheel_log_record(int kind, int index, int item, int left)
{ rec_n++; rec_kind = kind; rec_item = item; rec_left = left; (void) index; }
void sl_wheel_log_reject(const char *why) { rejects++; printf("  (replay reject: %s)\n", why); }
void sl_wheel_objectives_fill(sl_wheel_objectives *out) { out->count = 0; }

s32 bondinvCountTotalItemsInInv(void) { return fe_n; }
InvItem *bondinvGetItemByIndex(s32 index)
{
    if (index < 0 || index >= fe_n || fe[index].kind == K_VIRT) return NULL;
    return &fe_inv[index];
}
s32 bondinvGetTextbyInvIndex(s32 index) { return index >= 0 && index < fe_n ? fe[index].item : 0; }
u16 *bondinvGetNameByIndex(s32 index)
{ return (u16 *) (index >= 0 && index < fe_n ? fe[index].name : "ITEM"); }
int bondinvGetCurEquippedItem(void) { return cur_index; }
void bondinvSetCurEquippedItem(int index) { cur_index = index; }

/* The samples column of the bitflags note, by item. An id the column does
 * not list gets the "Nothing" row's 00000110 for the empty ids and 0 for the
 * gadgets, which carry no statistics record of their own. */
static u32 stat_bits(int item)
{
    switch (item) {
    case ITEM_UNARMED: case ITEM_FIST:                     return 0x00064D91u;
    case ITEM_KNIFE:                                       return 0x00160D91u;
    case ITEM_THROWKNIFE:                                  return 0x00560D83u;
    case ITEM_WPPK: case ITEM_WPPKSIL: case ITEM_TT33:
    case ITEM_RUGER: case ITEM_SILVERWPPK: case ITEM_GOLDWPPK: return 0x00170FB9u;
    case ITEM_SKORPION:                                    return 0x00170B79u; /* Klobb */
    case ITEM_AK47: case ITEM_M16:                         return 0x00171A7Cu; /* KF7, AR33 */
    case ITEM_UZI:                                         return 0x00171B79u; /* ZMG */
    case ITEM_MP5K: case ITEM_MP5KSIL: case ITEM_SPECTRE:  return 0x00171A79u; /* D5K, Phantom */
    case ITEM_FNP90:                                       return 0x00171A78u; /* RC-P90 */
    case ITEM_SHOTGUN: case ITEM_AUTOSHOT:                 return 0x00170AF9u;
    case ITEM_SNIPERRIFLE:                                 return 0x00178A70u;
    case ITEM_GOLDENGUN:                                   return 0x00170F99u;
    case ITEM_LASER:                                       return 0x00170B99u; /* Moonraker */
    case ITEM_WATCHLASER:                                  return 0x00600F91u;
    case ITEM_GRENADELAUNCH:                               return 0x00120AF1u;
    case ITEM_ROCKETLAUNCH:                                return 0x00120FF1u;
    case ITEM_GRENADE:                                     return 0x00422982u;
    case ITEM_TIMEDMINE: case ITEM_PROXIMITYMINE:
    case ITEM_REMOTEMINE:                                  return 0x00422D82u;
    case ITEM_TRIGGER:                                     return 0x00000890u; /* Detonator */
    case ITEM_TASER:                                       return 0x00620F70u;
    case ITEM_TANKSHELLS:                                  return 0x00076781u;
    case ITEM_BOMBCASE:                                    return 0x00402D82u;
    case ITEM_PLASTIQUE:                                   return 0x00422D82u;
    case ITEM_FLAREPISTOL: case ITEM_PITONGUN:             return 0x00000AF1u;
    case ITEM_BUG: case ITEM_MICROCAMERA:                  return 0x00402982u;
    case ITEM_WATCHMAGNETATTRACT:                          return 0x00602980u;
    case ITEM_GOLDENEYEKEY:                                return 0x00482982u;
    case ITEM_CAMERA:                                      return 0x0000A990u;
    case ITEM_TOKEN:                                       return 0x00082182u;
    default:                                               return 0u;
    }
}
u32 bondwalkItemCheckBitflags(ITEM_IDS item, u32 mask) { return (stat_bits((int) item) & mask) != 0; }

static int ammo_type(int item)
{
    switch (item) {
    case ITEM_UNARMED: case ITEM_FIST: case ITEM_KNIFE: return AMMO_NONE;
    case ITEM_THROWKNIFE:   return AMMO_KNIFE;
    case ITEM_GRENADE:      return AMMO_GRENADE;
    case ITEM_TIMEDMINE:    return AMMO_TIMEDMINE;
    case ITEM_PROXIMITYMINE:return AMMO_PROXMINE;
    case ITEM_REMOTEMINE:   return AMMO_REMOTEMINE;
    case ITEM_BUG:          return AMMO_BUG;
    case ITEM_MICROCAMERA:  return AMMO_MICRO_CAMERA;
    case ITEM_PLASTIQUE:    return AMMO_PLASTIQUE;
    case ITEM_BOMBCASE:     return AMMO_BOMBCASE;
    case ITEM_GRENADELAUNCH:return AMMO_GRENADEROUND;
    case ITEM_ROCKETLAUNCH: return AMMO_ROCKETS;
    default:
        return item > ITEM_FIST && item < ITEM_BOMBCASE && item != ITEM_TRIGGER
               && item != ITEM_WATCHLASER ? AMMO_RIFLE : AMMO_NONE;
    }
}
s32 get_ammo_type_for_weapon(ITEM_IDS weapon) { return ammo_type((int) weapon); }
s32 get_ammo_count_for_weapon(ITEM_IDS weapon) { return ammo_held[ammo_type((int) weapon)]; }

ITEM_IDS getCurrentPlayerWeaponId(GUNHAND hand) { return (ITEM_IDS) fake_player.hands[hand].weaponnum; }
void currentPlayerUnEquipWeaponWrapper(enum GUNHAND hand, enum ITEM_IDS weapid)
{ fake_player.hands[hand].weaponnum = weapid; unequips++; }

/* One pair: the PP7 with a PP7, as a real INV_ITEM_DUAL pickup would offer. */
static int pair_available = 1;
s32 bondinvItemAvailableForHand(ITEM_IDS right, ITEM_IDS left)
{ return pair_available && right == ITEM_WPPKSIL && left == ITEM_WPPKSIL; }

ALSoundState *sndPlaySfx(struct ALBankAlt_s *bank, s16 index, ALSoundState *state)
{
    (void) bank; (void) state;
    sfx_calls++;
    sfx_last = index;
    if (index == CAMERA_BEEP1_SFX) sfx_beeps++;
    return NULL;
}

/* ---- the harness ----------------------------------------------------------- */
static int fails;
static void check(const char *what, int ok, const char *detail)
{
    printf("%s  %s%s%s\n", ok ? "ok  " : "FAIL", what, detail && *detail ? " - " : "",
           detail ? detail : "");
    if (!ok) fails++;
}

static void inv_set(const fake_ent *list, int n)
{
    int i;
    memset(fe_inv, 0, sizeof fe_inv);
    memset(fe_prop, 0, sizeof fe_prop);
    fe_n = n;
    for (i = 0; i < n; i++) {
        fe[i] = list[i];
        switch (list[i].kind) {
        case K_WEAP:
            fe_inv[i].type = INV_ITEM_WEAPON;
            fe_inv[i].type_inv_item.type_weap.weapon = list[i].item;
            break;
        case K_OBJ:
        case K_PWEAP:
            fe_inv[i].type = INV_ITEM_PROP;
            fe_prop[i].type = list[i].kind == K_OBJ ? PROP_TYPE_OBJ : PROP_TYPE_WEAPON;
            fe_inv[i].type_inv_item.type_prop.prop = &fe_prop[i];
            break;
        default:
            break;
        }
    }
}

static void hands(int right, int right_mag, int left)
{
    fake_player.hands[GUNRIGHT].weaponnum = right;
    fake_player.hands[GUNRIGHT].weapon_ammo_in_magazine = right_mag;
    fake_player.hands[GUNLEFT].weaponnum = left;
    fake_player.hands[GUNLEFT].weapon_ammo_in_magazine = 0;
}

static sl_weapon_wheel_snapshot snap;
static void poll_live(void)
{
    sl_weapon_wheel_poll(1);
    (void) sl_weapon_wheel_read(&snap);
}

static int entry_of(int item)
{
    int i;
    for (i = 0; i < snap.count; i++) if (snap.items[i].item == item) return i;
    return -1;
}

static void sfx_reset(void) { sfx_calls = sfx_beeps = 0; sfx_last = -1; rec_n = 0; unequips = 0; }

/* ---- the gun categories --------------------------------------------------- */
static void test_categories(void)
{
    static const int side[] = { ITEM_WPPK, ITEM_WPPKSIL, ITEM_TT33, ITEM_SKORPION,
                                ITEM_UZI, ITEM_RUGER, ITEM_GOLDENGUN, ITEM_SILVERWPPK,
                                ITEM_GOLDWPPK, ITEM_LASER, ITEM_TASER };
    static const int longs[] = { ITEM_AK47, ITEM_MP5K, ITEM_MP5KSIL, ITEM_SPECTRE,
                                 ITEM_M16, ITEM_FNP90, ITEM_SHOTGUN, ITEM_AUTOSHOT,
                                 ITEM_SNIPERRIFLE, ITEM_GRENADELAUNCH, ITEM_ROCKETLAUNCH };
    static const int not_guns[] = { ITEM_FIST, ITEM_KNIFE, ITEM_THROWKNIFE, ITEM_GRENADE,
                                    ITEM_REMOTEMINE, ITEM_TRIGGER, ITEM_WATCHLASER, ITEM_BUG };
    fake_ent list[40];
    char msg[200];
    int i, n = 0, bad;

    for (i = 0; i < (int) (sizeof side / sizeof side[0]); i++)
        { list[n].item = side[i]; list[n].kind = K_WEAP; list[n].name = "GUN"; n++; }
    for (i = 0; i < (int) (sizeof longs / sizeof longs[0]); i++)
        { list[n].item = longs[i]; list[n].kind = K_WEAP; list[n].name = "GUN"; n++; }
    for (i = 0; i < (int) (sizeof not_guns / sizeof not_guns[0]); i++)
        { list[n].item = not_guns[i]; list[n].kind = K_WEAP; list[n].name = "ITEM"; n++; }
    inv_set(list, n);
    hands(ITEM_FIST, 0, ITEM_UNARMED);
    ammo_held[AMMO_RIFLE] = 50; ammo_held[AMMO_GRENADE] = 2; ammo_held[AMMO_REMOTEMINE] = 2;
    ammo_held[AMMO_KNIFE] = 3; ammo_held[AMMO_BUG] = 1; ammo_held[AMMO_ROCKETS] = 2;
    ammo_held[AMMO_GRENADEROUND] = 2;
    poll_live();

    bad = 0; msg[0] = '\0';
    for (i = 0; i < (int) (sizeof side / sizeof side[0]); i++) {
        int e = entry_of(side[i]);
        if (e < 0 || (snap.items[e].flags & (SL_WHEEL_ITEM_GUN | SL_WHEEL_ITEM_SIDEARM))
                     != (SL_WHEEL_ITEM_GUN | SL_WHEEL_ITEM_SIDEARM)) {
            bad++; sprintf(msg + strlen((unsigned char *) msg), "%d ", side[i]);
        }
    }
    check("SIDEARM: the PP7 family, DD44, Magnum, Golden Gun, Moonraker, Taser, Klobb, ZMG"
          " - the guns the note's samples hold like a pistol", bad == 0, msg);

    bad = 0; msg[0] = '\0';
    for (i = 0; i < (int) (sizeof longs / sizeof longs[0]); i++) {
        int e = entry_of(longs[i]);
        if (e < 0 || (snap.items[e].flags & SL_WHEEL_ITEM_GUN) == 0
            || (snap.items[e].flags & SL_WHEEL_ITEM_SIDEARM) != 0) {
            bad++; sprintf(msg + strlen((unsigned char *) msg), "%d ", longs[i]);
        }
    }
    check("LONGARM: KF7, AR33, D5K (both), Phantom, RC-P90, both shotguns, sniper rifle,"
          " both launchers (the Rocket Launcher despite its pistol bit)", bad == 0, msg);

    bad = 0; msg[0] = '\0';
    for (i = 0; i < (int) (sizeof not_guns / sizeof not_guns[0]); i++) {
        int e = entry_of(not_guns[i]);
        if (e < 0 || (snap.items[e].flags & (SL_WHEEL_ITEM_GUN | SL_WHEEL_ITEM_SIDEARM)) != 0) {
            bad++; sprintf(msg + strlen((unsigned char *) msg), "%d ", not_guns[i]);
        }
    }
    check("hands, knives, grenades, mines, the detonator, the watch laser and the modem"
          " are in no gun category", bad == 0, msg);
    {
        int e = entry_of(ITEM_ROCKETLAUNCH);
        check("the Rocket Launcher stays in EXPLOSIVE's class as well",
              e >= 0 && snap.items[e].cls == SL_WHEEL_CLASS_EXPLOSIVE, "");
    }
}

/* ---- spent single-use items ------------------------------------------------ */
static void test_spent(void)
{
    /* A recorded Dam run, measured from its .wheel sidecar and log: the
     * empty hands, the silenced PP7, the DD44, the KF7 and the Covert Modem
     * (ITEM_BUG), in the game's sorted order. */
    static const fake_ent dam[] = {
        { ITEM_FIST, K_WEAP, "UNARMED" }, { ITEM_WPPKSIL, K_WEAP, "PP7 (SIL.)" },
        { ITEM_TT33, K_WEAP, "DD44 DOSTOVEI" }, { ITEM_AK47, K_WEAP, "KF7 SOVIET" },
        { ITEM_BUG, K_WEAP, "COVERT MODEM" }
    };
    unsigned s0, s1;
    int e;
    char msg[160];

    inv_set(dam, 5);
    hands(ITEM_WPPKSIL, 7, ITEM_UNARMED);
    ammo_held[AMMO_BUG] = 1; ammo_held[AMMO_RIFLE] = 40;
    poll_live();
    e = entry_of(ITEM_BUG);
    s0 = snap.serial;
    check("Dam: the modem with its one round in the bag is not spent",
          e == 4 && (snap.items[e].flags & SL_WHEEL_ITEM_SPENT) == 0
          && snap.items[e].cls == SL_WHEEL_CLASS_EQUIPMENT, "");
    {
        int a = entry_of(ITEM_WPPKSIL), b = entry_of(ITEM_TT33), c = entry_of(ITEM_AK47);
        check("Dam: PP7 (S) and DD44 are SIDEARMs, the KF7 is a LONGARM",
              a >= 0 && b >= 0 && c >= 0
              && (snap.items[a].flags & SL_WHEEL_ITEM_SIDEARM) && (snap.items[b].flags & SL_WHEEL_ITEM_SIDEARM)
              && (snap.items[c].flags & SL_WHEEL_ITEM_GUN) && !(snap.items[c].flags & SL_WHEEL_ITEM_SIDEARM), "");
    }

    /* Drawn: the round is in the magazine, the bag is empty. */
    hands(ITEM_BUG, 1, ITEM_UNARMED);
    ammo_held[AMMO_BUG] = 0;
    poll_live();
    e = entry_of(ITEM_BUG);
    check("the modem drawn with its round in the magazine (bag 0) is not spent",
          e == 4 && (snap.items[e].flags & SL_WHEEL_ITEM_SPENT) == 0 && snap.serial == s0, "");

    /* Placed: the magazine is spent and the game keeps the entry. */
    hands(ITEM_BUG, 0, ITEM_UNARMED);
    poll_live();
    e = entry_of(ITEM_BUG);
    s1 = snap.serial;
    sprintf(msg, "count=%d entry=%d flags=%02x serial %u -> %u", snap.count, e,
            e >= 0 ? snap.items[e].flags : 0, s0, s1);
    check("the modem placed (bag 0, magazine 0) -> SPENT, still at its index 4 of 5,"
          " and the serial advances", snap.count == 5 && e == 4
          && (snap.items[e].flags & SL_WHEEL_ITEM_SPENT) != 0 && s1 != s0, msg);
    hands(ITEM_AK47, 30, ITEM_UNARMED);
    poll_live();
    e = entry_of(ITEM_BUG);
    check("... and stays SPENT once the hand has moved on, serial unchanged",
          e == 4 && (snap.items[e].flags & SL_WHEEL_ITEM_SPENT) != 0 && snap.serial == s1, "");
    ammo_held[AMMO_RIFLE] = 3;
    poll_live();
    check("an ordinary gun's ammo moving does not advance the serial", snap.serial == s1, "");
    ammo_held[AMMO_BUG] = 1;
    poll_live();
    e = entry_of(ITEM_BUG);
    check("a second modem picked up (bag 1) -> usable again, serial advances",
          e == 4 && (snap.items[e].flags & SL_WHEEL_ITEM_SPENT) == 0 && snap.serial != s1, "");

    /* The rule over the other single-use items and its boundaries. */
    {
        static const fake_ent mix[] = {
            { ITEM_FIST, K_WEAP, "UNARMED" }, { ITEM_THROWKNIFE, K_WEAP, "THROWING KNIFE" },
            { ITEM_WPPK, K_WEAP, "PP7" }, { ITEM_GRENADE, K_WEAP, "GRENADE" },
            { ITEM_REMOTEMINE, K_WEAP, "REMOTE MINE" }, { ITEM_TRIGGER, K_WEAP, "DETONATOR" },
            { ITEM_BUG, K_PWEAP, "BUG PROP" }, { ITEM_CAMERA, K_WEAP, "CAMERA" },
            { 0, K_OBJ, "KEY" }, { ITEM_DOORDECODER, K_WEAP, "DOOR DECODER" }
        };
        int k;
        inv_set(mix, 10);
        hands(ITEM_WPPK, 0, ITEM_UNARMED);
        for (k = 0; k < 64; k++) ammo_held[k] = 0;
        poll_live();
        msg[0] = '\0';
        for (k = 0; k < snap.count; k++)
            sprintf(msg + strlen((unsigned char *) msg), "%d:%d ", snap.items[k].item,
                    (snap.items[k].flags & SL_WHEEL_ITEM_SPENT) != 0);
        check("with every supply empty: throwing knives, grenades and remote mines SPENT",
              (snap.items[1].flags & SL_WHEEL_ITEM_SPENT) && (snap.items[3].flags & SL_WHEEL_ITEM_SPENT)
              && (snap.items[4].flags & SL_WHEEL_ITEM_SPENT), msg);
        check("... an empty gun, the detonator, a carried modem PROP, the camera, a prop"
              " object and an untracked gadget are not",
              !(snap.items[2].flags & SL_WHEEL_ITEM_SPENT) && !(snap.items[5].flags & SL_WHEEL_ITEM_SPENT)
              && !(snap.items[6].flags & SL_WHEEL_ITEM_SPENT) && !(snap.items[7].flags & SL_WHEEL_ITEM_SPENT)
              && !(snap.items[8].flags & SL_WHEEL_ITEM_SPENT) && !(snap.items[9].flags & SL_WHEEL_ITEM_SPENT), msg);
        check("... and every entry is still published (10 of 10)", snap.count == 10, msg);
        /* An All Guns virtual entry (no InvItem) follows the same rule. */
        fe[3].kind = K_VIRT;
        poll_live();
        check("an All Guns virtual grenade entry with no supply is SPENT too",
              (snap.items[3].flags & SL_WHEEL_ITEM_SPENT) != 0, "");
        /* A grenade in the LEFT hand with a loaded magazine is not spent. */
        fe[3].kind = K_WEAP;
        fake_player.hands[GUNLEFT].weaponnum = ITEM_GRENADE;
        fake_player.hands[GUNLEFT].weapon_ammo_in_magazine = 1;
        poll_live();
        check("a grenade loaded in the left hand is not spent",
              (snap.items[3].flags & SL_WHEEL_ITEM_SPENT) == 0, "");
        fake_player.hands[GUNLEFT].weaponnum = ITEM_UNARMED;
        fake_player.hands[GUNLEFT].weapon_ammo_in_magazine = 0;
    }
}

/* ---- the confirm beep --------------------------------------------------- */
static void test_sound(void)
{
    static const fake_ent inv[] = {
        { ITEM_FIST, K_WEAP, "UNARMED" }, { ITEM_KNIFE, K_WEAP, "HUNTING KNIFE" },
        { ITEM_WPPKSIL, K_WEAP, "PP7 (SIL.)" }, { ITEM_AK47, K_WEAP, "KF7 SOVIET" },
        { ITEM_GRENADE, K_WEAP, "GRENADE" }, { ITEM_ROCKETLAUNCH, K_WEAP, "ROCKET LAUNCHER" },
        { ITEM_TRIGGER, K_WEAP, "DETONATOR" }, { ITEM_WATCHLASER, K_WEAP, "WATCH LASER" },
        { ITEM_BUG, K_WEAP, "COVERT MODEM" }, { 0, K_OBJ, "KEY" }
    };
    char msg[160];
    int k;
    static const struct { int index, item, left, beeps; const char *what; } ring[] = {
        { 2, ITEM_WPPKSIL, 0,            0, "PP7 (S), a SIDEARM" },
        { 3, ITEM_AK47,    0,            0, "the KF7, a LONGARM" },
        { 2, ITEM_WPPKSIL, ITEM_WPPKSIL, 0, "the PP7 pair (AKIMBO)" },
        { 1, ITEM_KNIFE,   0,            0, "the knife (MELEE)" },
        { 4, ITEM_GRENADE, 0,            0, "grenades (EXPLOSIVE)" },
        { 5, ITEM_ROCKETLAUNCH, 0,       0, "the rocket launcher" },
        { 0, ITEM_FIST,    0,            0, "the empty hands" },
        { 8, ITEM_BUG,     0,            1, "the Covert Modem (EQUIPMENT)" },
        { 6, ITEM_TRIGGER, 0,            1, "the detonator (EQUIPMENT)" },
        { 7, ITEM_WATCHLASER, 0,         1, "the watch laser (EQUIPMENT)" },
        { 9, 0,            0,            1, "a carried prop object (EQUIPMENT)" },
    };

    inv_set(inv, 10);
    for (k = 0; k < 64; k++) ammo_held[k] = 5;
    hands(ITEM_FIST, 0, ITEM_UNARMED);
    poll_live();

    for (k = 0; k < (int) (sizeof ring / sizeof ring[0]); k++) {
        char what[160];
        sfx_reset();
        sl_weapon_wheel_request(ring[k].index, ring[k].item, ring[k].left);
        poll_live();
        sprintf(msg, "sfx calls %d, beeps %d, records %d, right %d left %d", sfx_calls,
                sfx_beeps, rec_n, (int) fake_player.hands[GUNRIGHT].weaponnum,
                (int) fake_player.hands[GUNLEFT].weaponnum);
        sprintf(what, "ring equip of %s -> %s, one RING record", ring[k].what,
                ring[k].beeps ? "ONE confirm beep" : "no sound");
        check(what, sfx_beeps == ring[k].beeps && sfx_calls == ring[k].beeps && rec_n == 1
              && rec_kind == SL_WHEEL_ACT_RING
              && (int) fake_player.hands[GUNRIGHT].weaponnum == ring[k].item, msg);
    }

    /* A no-op: what is in both hands already. */
    sfx_reset();
    sl_weapon_wheel_request(9, 0, 0);
    poll_live();
    check("the same prop object again (a no-op) -> no sound, no record, no unequip",
          sfx_calls == 0 && rec_n == 0 && unequips == 0, "");
    sfx_reset();
    sl_weapon_wheel_request(8, ITEM_BUG, 0);
    poll_live();
    sfx_reset();
    sl_weapon_wheel_request(8, ITEM_BUG, 0);
    poll_live();
    check("the modem again while it is in hand (a no-op) -> no sound, no record",
          sfx_calls == 0 && rec_n == 0, "");

    /* The quick tap: holster, then redraw, of equipment and of a gun. */
    sfx_reset();
    sl_weapon_wheel_request_toggle();
    poll_live();
    check("quick tap with the modem drawn -> HOLSTER to the empty hands, no sound",
          sfx_calls == 0 && rec_n == 1 && rec_kind == SL_WHEEL_ACT_HOLSTER
          && fake_player.hands[GUNRIGHT].weaponnum == ITEM_FIST, "");
    sfx_reset();
    sl_weapon_wheel_request_toggle();
    poll_live();
    check("quick tap again -> REDRAW of the modem, ONE confirm beep (equipment)",
          sfx_beeps == 1 && sfx_calls == 1 && rec_n == 1 && rec_kind == SL_WHEEL_ACT_REDRAW
          && fake_player.hands[GUNRIGHT].weaponnum == ITEM_BUG, "");
    sfx_reset();
    sl_weapon_wheel_request(3, ITEM_AK47, 0);
    poll_live();
    sl_weapon_wheel_request_toggle();
    poll_live();
    sl_weapon_wheel_request_toggle();
    poll_live();
    check("ring to the KF7, holster, redraw -> three records, no sound at all",
          sfx_calls == 0 && rec_n == 3 && rec_kind == SL_WHEEL_ACT_REDRAW
          && fake_player.hands[GUNRIGHT].weaponnum == ITEM_AK47, "");

    /* A request and a tap in the same frame: two equips, one sound each at
     * most - here the modem (beep) then the holster (none). */
    sfx_reset();
    sl_weapon_wheel_request(8, ITEM_BUG, 0);
    sl_weapon_wheel_request_toggle();
    poll_live();
    check("modem request and a quick tap in one frame -> two records, exactly one beep",
          rec_n == 2 && sfx_beeps == 1 && sfx_calls == 1, "");

    /* Replayed records: the same rule, applied with the ring off (not live). */
    hands(ITEM_FIST, 0, ITEM_UNARMED);
    rq_on = 1; rq_n = 2; rq_pos = 0;
    rq_kind[0] = SL_WHEEL_ACT_RING; rq_index[0] = 3; rq_item[0] = ITEM_AK47; rq_left[0] = 0;
    rq_kind[1] = SL_WHEEL_ACT_CLASS; rq_index[1] = 8; rq_item[1] = ITEM_BUG;  rq_left[1] = 0;
    sfx_reset();
    sl_weapon_wheel_poll(0);
    rq_on = 0;
    check("a replay of a ring KF7 then class-key modem -> both applied, ONE beep",
          rejects == 0 && rec_n == 2 && sfx_beeps == 1 && sfx_calls == 1
          && fake_player.hands[GUNRIGHT].weaponnum == ITEM_BUG, "");
}

static void test_class_keys(void)
{
    static const fake_ent list[] = {
        { ITEM_FIST, K_WEAP, "UNARMED" },
        { ITEM_WPPK, K_WEAP, "PP7" }, { ITEM_TT33, K_WEAP, "DD44" },
        { ITEM_AK47, K_WEAP, "KF7" }, { ITEM_UZI, K_WEAP, "ZMG" },
        { ITEM_REMOTEMINE, K_WEAP, "REMOTE MINE" },
        { ITEM_TRIGGER, K_WEAP, "DETONATOR" },
        { ITEM_BUG, K_WEAP, "MODEM" }
    };
    inv_set(list, 8);
    ammo_held[AMMO_REMOTEMINE] = 3;
    hands(ITEM_FIST, 0, ITEM_UNARMED);
    cur_index = 0;
    wheel_enabled = 0;
    sfx_reset();
    sl_weapon_wheel_request_class_cycle(1); poll_live();
    check("1 equips first owned handgun even with wheel setting off",
          fake_player.hands[GUNRIGHT].weaponnum == ITEM_WPPK
          && rec_kind == SL_WHEEL_ACT_CLASS && rec_n == 1, "");
    sl_weapon_wheel_request_class_cycle(1); poll_live();
    check("1 again advances to the next handgun",
          fake_player.hands[GUNRIGHT].weaponnum == ITEM_TT33, "");
    sl_weapon_wheel_request_class_cycle(1); poll_live();
    check("handgun class wraps", fake_player.hands[GUNRIGHT].weaponnum == ITEM_WPPK, "");
    sl_weapon_wheel_request_class_cycle(2); poll_live();
    check("2 selects assault", fake_player.hands[GUNRIGHT].weaponnum == ITEM_AK47, "");
    sl_weapon_wheel_request_class_cycle(3); poll_live();
    check("3 selects SMG", fake_player.hands[GUNRIGHT].weaponnum == ITEM_UZI, "");
    sl_weapon_wheel_request_class_cycle(4); poll_live();
    check("4 selects explosive", fake_player.hands[GUNRIGHT].weaponnum == ITEM_REMOTEMINE, "");
    sl_weapon_wheel_request_class_cycle(4); poll_live();
    check("4 cycles to the mine detonator", fake_player.hands[GUNRIGHT].weaponnum == ITEM_TRIGGER, "");
    sl_weapon_wheel_request_class_cycle(5); poll_live();
    check("5 reaches equipment and melee", fake_player.hands[GUNRIGHT].weaponnum == ITEM_FIST, "");
    sl_weapon_wheel_request_class_cycle(5); poll_live();
    check("5 advances to equipment", fake_player.hands[GUNRIGHT].weaponnum == ITEM_BUG, "");
    inv_set(list, 7); /* item lost before the next key press */
    sl_weapon_wheel_request_class_cycle(5); poll_live();
    check("a lost inventory item is not equipped", fake_player.hands[GUNRIGHT].weaponnum == ITEM_FIST, "");
    sl_weapon_wheel_request_class_cycle(1);
    sl_weapon_wheel_poll(0);
    check("class request is drained during replay", fake_player.hands[GUNRIGHT].weaponnum == ITEM_FIST, "");
    wheel_enabled = 1;
}

static void test_class_key_inventory_matrix(void)
{
    /* An All Guns sized inventory. The expected cycles are independent of
     * the producer's table and cover the game's gun IDs plus thrown items,
     * mines, the detonator, and representative gadgets and melee weapons. */
    static const int handguns[] = {
        ITEM_WPPK, ITEM_WPPKSIL, ITEM_TT33, ITEM_RUGER, ITEM_GOLDENGUN,
        ITEM_SILVERWPPK, ITEM_GOLDWPPK, ITEM_LASER, ITEM_TASER
    };
    static const int assault[] = {
        ITEM_AK47, ITEM_M16, ITEM_SHOTGUN, ITEM_AUTOSHOT, ITEM_SNIPERRIFLE
    };
    static const int smg[] = {
        ITEM_SKORPION, ITEM_UZI, ITEM_MP5K, ITEM_MP5KSIL, ITEM_SPECTRE, ITEM_FNP90
    };
    static const int explosive[] = {
        ITEM_GRENADE, ITEM_TIMEDMINE, ITEM_PROXIMITYMINE, ITEM_REMOTEMINE,
        ITEM_GRENADELAUNCH, ITEM_ROCKETLAUNCH, ITEM_TANKSHELLS, ITEM_TRIGGER
    };
    static const int equipment[] = {
        ITEM_FIST, ITEM_KNIFE, ITEM_THROWKNIFE, ITEM_WATCHLASER,
        ITEM_BOMBCASE, ITEM_PLASTIQUE, ITEM_CAMERA, ITEM_BUG,
        ITEM_MICROCAMERA, ITEM_DOORDECODER
    };
    static const struct { const int *items; int count; } groups[] = {
        { handguns, sizeof handguns / sizeof handguns[0] },
        { assault, sizeof assault / sizeof assault[0] },
        { smg, sizeof smg / sizeof smg[0] },
        { explosive, sizeof explosive / sizeof explosive[0] },
        { equipment, sizeof equipment / sizeof equipment[0] }
    };
    fake_ent list[48];
    int n = 0, group, i, j;
    char msg[120];

    for (group = 0; group < 5; group++)
        for (i = 0; i < groups[group].count; i++) {
            list[n].item = groups[group].items[i];
            list[n].kind = K_WEAP;
            list[n].name = "ITEM";
            n++;
        }
    inv_set(list, n);
    for (i = 0; i < 64; i++) ammo_held[i] = 5;
    wheel_enabled = 0;
    fake_menu_mode = 2;
    sl_weapon_wheel_poll(0);
    fake_menu_mode = 0;
    for (group = 0; group < 5; group++) {
        /* Start outside the requested group, then visit every member and
         * wrap to its first member. This catches omissions and wrong groups. */
        hands(group == 4 ? ITEM_WPPK : ITEM_FIST, 0, ITEM_UNARMED);
        cur_index = group == 4 ? 0 : n - groups[4].count;
        int total = groups[group].count + (group == 0 ? 1 : 0);
        for (j = 0; j <= total; j++) {
            int at = j % total;
            int want = group == 0 && at == 2 ? ITEM_WPPKSIL
                     : groups[group].items[group == 0 && at > 2 ? at - 1 : at];
            int want_left = group == 0 && at == 2 ? ITEM_WPPKSIL : ITEM_UNARMED;
            sfx_reset();
            sl_weapon_wheel_request_class_cycle(group + 1);
            poll_live();
            sprintf(msg, "key %d press %d, right=%d want=%d, records=%d",
                    group + 1, j + 1, fake_player.hands[GUNRIGHT].weaponnum, want, rec_n);
            check("class key visits the expected owned item in order",
                  fake_player.hands[GUNRIGHT].weaponnum == want
                  && fake_player.hands[GUNLEFT].weaponnum == want_left
                  && rec_n == 1 && rec_kind == SL_WHEEL_ACT_CLASS, msg);
        }
    }
    /* Spent single-use entries stay in inventory but must not be selected. */
    inv_set(list, n);
    hands(ITEM_FIST, 0, ITEM_UNARMED);
    cur_index = n - groups[4].count;
    fake_menu_mode = 2;
    sl_weapon_wheel_poll(0);
    fake_menu_mode = 0;
    ammo_held[AMMO_GRENADE] = 0;
    sl_weapon_wheel_request_class_cycle(4); poll_live();
    check("4 skips a spent grenade while keeping the rest of the class",
          fake_player.hands[GUNRIGHT].weaponnum == ITEM_TIMEDMINE, "");
    ammo_held[AMMO_GRENADE] = 5;

    /* A new pickup joins the next cycle; the input uses this frame's
     * inventory rather than a fixed slot assignment. */
    inv_set(list, 1);
    hands(ITEM_WPPK, 0, ITEM_UNARMED);
    cur_index = 0;
    sfx_reset();
    sl_weapon_wheel_request_class_cycle(2); poll_live();
    check("2 with no assault weapon is a no-op", rec_n == 0
          && fake_player.hands[GUNRIGHT].weaponnum == ITEM_WPPK, "");
    list[1].item = ITEM_AK47; list[1].kind = K_WEAP; list[1].name = "PICKUP";
    inv_set(list, 2);
    sl_weapon_wheel_request_class_cycle(2); poll_live();
    check("2 equips an assault weapon immediately after pickup",
          fake_player.hands[GUNRIGHT].weaponnum == ITEM_AK47
          && rec_n == 1 && rec_kind == SL_WHEEL_ACT_CLASS, "");

    /* A pair is a class option. Switching classes remembers that exact pair,
     * while another press of the same class advances to the single gun. */
    list[0].item = ITEM_WPPKSIL;
    inv_set(list, 2);
    hands(ITEM_WPPKSIL, 7, ITEM_WPPKSIL);
    cur_index = 0;
    sfx_reset();
    sl_weapon_wheel_request_class_cycle(1); poll_live();
    check("1 cycles from dual PP7 to single PP7",
          rec_n == 1 && fake_player.hands[GUNRIGHT].weaponnum == ITEM_WPPKSIL
          && fake_player.hands[GUNLEFT].weaponnum == ITEM_UNARMED, "");
    sl_weapon_wheel_request_class_cycle(1); poll_live();
    check("1 cycles from single PP7 to dual PP7",
          rec_n == 2 && fake_player.hands[GUNRIGHT].weaponnum == ITEM_WPPKSIL
          && fake_player.hands[GUNLEFT].weaponnum == ITEM_WPPKSIL, "");
    sl_weapon_wheel_request_class_cycle(2); poll_live();
    check("2 changes class and clears the old left-hand gun",
          rec_n == 3 && fake_player.hands[GUNRIGHT].weaponnum == ITEM_AK47
          && fake_player.hands[GUNLEFT].weaponnum == ITEM_UNARMED, "");
    sl_weapon_wheel_request_class_cycle(1); poll_live();
    check("1 after KF7 restores the last handgun: dual PP7",
          rec_n == 4 && fake_player.hands[GUNRIGHT].weaponnum == ITEM_WPPKSIL
          && fake_player.hands[GUNLEFT].weaponnum == ITEM_WPPKSIL, "");
    sl_weapon_wheel_request_class_cycle(2); poll_live();
    pair_available = 0;
    sl_weapon_wheel_request_class_cycle(1); poll_live();
    check("a lost akimbo partner restores its right-hand gun alone",
          fake_player.hands[GUNRIGHT].weaponnum == ITEM_WPPKSIL
          && fake_player.hands[GUNLEFT].weaponnum == ITEM_UNARMED, "");
    pair_available = 1;
    wheel_enabled = 1;
}

int main(void)
{
    memset(&fake_player, 0, sizeof fake_player);
    fake_player.prop = &fake_player_prop;
    fake_player.apparenthealth = 1.0f;
    fake_player.apparentarmour = 0.0f;
    printf("== the gun categories ==\n");
    test_categories();
    printf("\n== spent single-use items ==\n");
    test_spent();
    printf("\n== the confirm beep ==\n");
    test_sound();
    printf("\n== fixed class keys ==\n");
    test_class_keys();
    printf("\n== full class-key inventory matrix ==\n");
    test_class_key_inventory_matrix();
    printf("\nproducer checks: %d failed\n", fails);
    return fails ? 1 : 0;
}
