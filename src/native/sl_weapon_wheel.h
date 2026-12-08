#ifndef SL_WEAPON_WHEEL_H
#define SL_WEAPON_WHEEL_H

/* THE WEAPON / EQUIPMENT WHEEL's shared vocabulary. Host-clean (plain ints
 * and chars), because three layers include it: the game-thread producer
 * (src/native/sl_weapon_wheel.c, the only side that reads inventory or
 * equips), the SDL-thread input model (src/platform/sl_input.c) and the
 * overlay renderer (src/gfx/sl_gfx_sdl.c).
 *
 * The whole feature is behind the WEAPON WHEEL setting (SL_SET_WEAPON_WHEEL),
 * which ships OFF so that the cartridge's controls and timing are unchanged
 * unless the player opts in: with it off nothing here runs, the control that
 * would open the ring does what the binding registry says it does, and the
 * frame pacer is never asked to stretch a period. */

#define SL_WHEEL_MAX_ITEMS   64
#define SL_WHEEL_NAME_BYTES  16   /* condensed label, NUL-terminated */
#define SL_WHEEL_SLOTS        7
#define SL_WHEEL_LEFT_MAX     4   /* left-hand partners listed per gun */

/* WHAT A HELD ITEM IS. Derived on the game thread from the item id the
 * inventory reports (sl_weapon_wheel.c wheel_class_for); the renderer and the
 * input model never classify anything themselves.
 *
 * GUN items are what the four ASSIGNABLE slots hold: SIDEARM and LONGARM
 * each cycle one category of them (SL_WHEEL_ITEM_SIDEARM), and each AKIMBO
 * slot pairs with the gun beside it. The other three classes each own one
 * slot and cycle within it. */
enum {
    SL_WHEEL_CLASS_GUN = 0,       /* anything fired from the hand */
    SL_WHEEL_CLASS_MELEE,         /* the empty hands and the knives */
    SL_WHEEL_CLASS_EXPLOSIVE,     /* thrown, placed, and the launchers */
    SL_WHEEL_CLASS_EQUIPMENT,     /* gadgets, mission items, the watch laser */
    SL_WHEEL_CLASS_COUNT
};

/* THE SEVEN SLOTS, evenly spaced clockwise from the top. The value IS the
 * physical position - the renderer draws slot k at k * 360/7 degrees and
 * sl_wheel_pointer_slot answers the sector index the input model uses as the
 * slot - so pointing, the highlight, stepping and equipping all follow this
 * order, and no second position table exists to disagree with it:
 *
 *                     SIDEARM
 *        AKIMBO (S)              MELEE
 *     AKIMBO (L)                     EXPLOSIVE
 *          LONGARM            EQUIPMENT
 *
 * The three class slots run down the right side; the gun side runs down the
 * left, each right-hand gun slot next to the AKIMBO slot that pairs with it.
 * The values are not stored anywhere: the stored gun assignments are keyed by
 * their own setting (sl_input.c wheel_store_key), and the .wheel recording
 * holds inventory indices and item ids, never a slot.
 *
 * The four gun slots follow the game's OWN dual-wield model, which is the
 * only way a left hand is ever filled: a pair exists as an inventory entry of
 * type INV_ITEM_DUAL holding (weapon_right, weapon_left) - bondinv.c:337
 * bondinvAddDoublesInvItem, :222 bondinvGetDualWeapon - and the All Guns
 * cheat adds a VIRTUAL same-weapon pair for anything whose statistics carry
 * WEAPONSTATBITFLAG_CAN_DUAL_WIELD in single player (bondinv.c:274
 * bondinvItemAvailableForHand). Nothing else makes a pair, so nothing here
 * invents one.
 *
 *   RIGHT SIDEARM / RIGHT LONGARM  cycle the owned guns of their own
 *                                  category - SIDEARM what the game holds
 *                                  like a pistol, LONGARM the rest - and
 *                                  remember what they were left holding.
 *                                  A category with no gun leaves its slot
 *                                  empty; nothing crosses over to fill it.
 *   SIDEARM / LONGARM AKIMBO       (labelled AKIMBO) list exactly the left-hand
 *                                  partners the game offers for what the
 *                                  RIGHT slot beside them currently shows,
 *                                  and are dimmed when there are none.
 *
 * That is also what makes the ring work with GoldenEye's inventory, which has
 * no carry limit and no loadout: a player can hold every gun in the game at
 * once, and this control does not change that. */
enum {
    SL_WHEEL_SLOT_SIDEARM_R = 0,  /* top */
    SL_WHEEL_SLOT_MELEE,
    SL_WHEEL_SLOT_EXPLOSIVE,
    SL_WHEEL_SLOT_EQUIPMENT,
    SL_WHEEL_SLOT_LONGARM_R,
    SL_WHEEL_SLOT_LONGARM_L,      /* AKIMBO, pairs with LONGARM */
    SL_WHEEL_SLOT_SIDEARM_L       /* AKIMBO, pairs with SIDEARM */
};

#define SL_WHEEL_ITEM_IN_HAND 0x1u  /* the right hand holds this entry */
#define SL_WHEEL_ITEM_NO_AMMO 0x2u  /* ammo is meaningless for it */
#define SL_WHEEL_ITEM_BARE    0x4u  /* the empty hands: first in MELEE, and
                                     * what the quick tap holsters to */
#define SL_WHEEL_ITEM_GUN     0x8u  /* cycled by a right-hand gun slot */
#define SL_WHEEL_ITEM_SIDEARM 0x10u /* a GUN of the SIDEARM category; a GUN
                                     * without it is a LONGARM. Each of the two
                                     * right-hand gun slots cycles its own
                                     * category only (sl_weapon_wheel.c
                                     * wheel_is_sidearm). */
#define SL_WHEEL_ITEM_SPENT   0x20u /* a single-use item with none left. The
                                     * entry stays, so every index still
                                     * addresses the inventory, but the ring
                                     * never offers it (sl_weapon_wheel.c
                                     * wheel_spent). */

/* WHICH GESTURE COMMITTED AN EQUIP. Written to the `.wheel` recording sidecar
 * (src/platform/sl_ultra_shim.c, the SL_WHEEL_LOG block) and carried back
 * unchanged on replay, so a recording says what happened and re-recording a
 * replay reproduces the file. The values are part of that file format: they
 * are appended to, never renumbered. Nothing the game does depends on them. */
enum {
    SL_WHEEL_ACT_RING = 1,        /* a release, a click or the right-stick
                                   * click over a slot */
    SL_WHEEL_ACT_HOLSTER,         /* the quick tap, putting it away */
    SL_WHEEL_ACT_REDRAW,          /* the quick tap, taking it back out */
    SL_WHEEL_ACT_CLASS            /* a number key cycling an inventory class */
};

/* The cycle ORDER inside each gun category, so that a full All Guns
 * inventory walks in a shape a player can predict instead of inventory
 * order. The order only; the category is SL_WHEEL_ITEM_SIDEARM. */
enum {
    SL_WHEEL_GRP_PISTOL = 0,      /* the pistols, including the Moonraker */
    SL_WHEEL_GRP_SMG,
    SL_WHEEL_GRP_RIFLE,           /* rifles, shotguns, the sniper rifle */
    SL_WHEEL_GRP_LAUNCHER,
    SL_WHEEL_GRP_COUNT
};

typedef struct sl_weapon_wheel_item {
    short         index;          /* bondinv inventory index: the equip key */
    short         item;           /* the item id the inventory reports for it */
    unsigned char cls;            /* SL_WHEEL_CLASS_* */
    unsigned char flags;          /* SL_WHEEL_ITEM_* */
    unsigned char grp;            /* SL_WHEEL_GRP_*, guns only */
    short         clip;           /* rounds in the magazine, -1 if not tracked */
    short         reserve;        /* rounds held of its ammo type, -1 if none */
    /* The left-hand partners the GAME offers for this entry as the right
     * hand, asked of bondinvItemAvailableForHand over the whole hand-weapon
     * id space - so a real INV_ITEM_DUAL pickup pair, a mixed pair and the
     * All Guns virtual pair all arrive the same way, and a pair the game
     * would refuse never appears. */
    unsigned char left_n;
    short         left_item[SL_WHEEL_LEFT_MAX];
    char          name[SL_WHEEL_NAME_BYTES];
} sl_weapon_wheel_item;

/* THE MISSION'S OBJECTIVES, as the open ring lists them. Read on the game
 * thread by sl_wheel_objectives_fill (src/native/sl_wheel_objectives.c)
 * through the game's own accessors - get_status_of_objective is the one
 * authority the watch's objectives page and the mission-complete test both
 * use - so the overlay never classifies anything from text or colour.
 *
 * Only the objectives the selected difficulty asks for are listed, lettered
 * a, b, c... over those, which is how the watch's page letters them
 * (options.c:5160-5179). `text` is the objective's own text reduced to
 * printable ASCII, truncated to fit; how it is drawn is the renderer's. */
#define SL_WHEEL_OBJ_MAX    10    /* OBJECTIVES_MAX, bondconstants.h */
#define SL_WHEEL_OBJ_TEXT   160   /* bytes, NUL-terminated */
enum {
    SL_WHEEL_OBJ_PENDING = 0,     /* OBJECTIVESTATUS_INCOMPLETE */
    SL_WHEEL_OBJ_DONE,            /* OBJECTIVESTATUS_COMPLETE */
    SL_WHEEL_OBJ_FAILED           /* OBJECTIVESTATUS_FAILED */
};
typedef struct sl_wheel_objective {
    unsigned char status;         /* SL_WHEEL_OBJ_* */
    char          letter;         /* 'a' + its place among the listed ones */
    char          text[SL_WHEEL_OBJ_TEXT];
} sl_wheel_objective;
typedef struct sl_wheel_objectives {
    int                count;     /* 0 = nothing to list */
    sl_wheel_objective obj[SL_WHEEL_OBJ_MAX];
} sl_wheel_objectives;

/* Game thread only: the listed objectives as they stand now. Leaves an empty
 * list when no mission's objectives are loaded. */
void sl_wheel_objectives_fill(sl_wheel_objectives *out);

typedef struct sl_weapon_wheel_snapshot {
    int                  count;
    int                  current;  /* equipped inventory index, or -1 */
    /* The LEFT hand's item id, 0 (ITEM_UNARMED) when it is empty. With
     * `current` it says whether a pair is in hand and which, so the ring can
     * mark an AKIMBO slot - not just its gun - as what is held, and an equip
     * made with the right-stick click shows the moment it lands. */
    short                current_left;
    unsigned             serial;   /* advances when the entry SET changes */
    /* The two values the watch's own gauges are built from, 0..1: the
     * player's APPARENT health and armour (the smoothed pair the in-game
     * gauge reads, src/game/bondview2.c:9336 bondviewRenderGaugeBars). The
     * ring draws the same two gauges around itself, so they have to cross
     * with the inventory rather than be read from the renderer. */
    float                health, armour;
    sl_weapon_wheel_item items[SL_WHEEL_MAX_ITEMS];
    /* Not part of the entry SET: a status change never advances `serial`, so
     * the ring keeps its selection while an objective completes under it. */
    sl_wheel_objectives  objectives;
} sl_weapon_wheel_snapshot;

/* Slot geometry and naming, defined once in sl_weapon_wheel.c so the input
 * model and the renderer cannot disagree about which direction is which.
 * sl_wheel_slot_class is meaningful only for the three class slots; the four
 * assignable ones are identified by sl_wheel_slot_quick. */
extern const unsigned char sl_wheel_slot_class[SL_WHEEL_SLOTS];
extern const unsigned char sl_wheel_slot_quick[SL_WHEEL_SLOTS];  /* a gun slot */
extern const signed char   sl_wheel_slot_hand_of[SL_WHEEL_SLOTS];/* the RIGHT slot
                                                                  * a LEFT slot
                                                                  * follows, else -1 */
extern const char *const   sl_wheel_slot_label[SL_WHEEL_SLOTS];

/* Game-thread producer and SDL-thread consumer. A failed read keeps the
 * caller's previous snapshot; no game pointers cross the thread boundary.
 * `live` is the shim's one live-input predicate, so a recorded stream and a
 * headless run produce an empty snapshot and accept no request. */
void sl_weapon_wheel_poll(int live);
int  sl_weapon_wheel_read(sl_weapon_wheel_snapshot *out);

/* Equip the entry at `index`, which the game thread accepts only while that
 * index still reports `item` - an inventory that changed under the open
 * wheel can therefore never equip something the player did not point at.
 * `left` is the left hand's item for a dual selection, or 0 for none, and is
 * re-checked against the game's own availability before it is used. */
void sl_weapon_wheel_request(int index, int item, int left);

/* Fixed keyboard shortcuts, independent of the wheel setting. Classes 1..5
 * are handgun, assault, SMG, explosive, equipment (including melee). */
void sl_weapon_wheel_request_class_cycle(int key_class);

/* Historical holster/redraw producer, retained for native compatibility and
 * tests. Live input no longer calls this function. */
void sl_weapon_wheel_request_toggle(void);

#endif
