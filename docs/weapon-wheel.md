# The weapon wheel

An optional radial weapon and equipment selector for the native build. It
ships **off**: until `WEAPON WHEEL` is turned on, the ring never opens and its
slow-motion hold never runs. Turning it off does not restore every earlier
control: `Q`, once `AIM`'s second key, is the wheel's second keyboard source,
so with the setting off it neither aims nor opens anything. [The
control](#the-control) below gives the keyboard sources and what the pad's
button layouts do with the setting on and off.

---

## Turning it on

`SIGHTLINE -> GAMEPLAY -> WEAPON WHEEL` — in the front end's settings screen
and on the solo watch's SIGHTLINE page, which are two views of the same
setting. It is stored in `config.ini` as `weapon_wheel=1` and takes effect on
the next poll, with no restart.

Beside it, `WHEEL MODE` chooses how the control behaves:

| Mode | Opening | Choosing | Short press |
|---|---|---|---|
| `HOLD` (default) | hold the control for 200 ms | release over a slot | one press does nothing; double-tap Q switches to the previous item |
| `TOGGLE` | press once | press the same control again | double-tap Q at the hub switches to the previous item and closes |

No wheel control has a holster tap. In `TOGGLE`, the first Q press opens the
ring immediately. A second Q press within 300 ms switches to the previous item
and closes it if the pointer stayed at the hub; the ring can appear briefly.
When a slot is highlighted, that second press equips the slot as usual.

## The control

**Number keys, independent of the wheel.** In gameplay, 1 cycles handguns,
2 assault weapons (rifles, shotguns and sniper rifles), 3 SMGs, 4 explosives
(including launchers and the remote-mine detonator), and 5 equipment (including
unarmed and melee). The numpad 1-5 keys do the same. Each press advances to
the next owned, usable item in that class and wraps; a pickup joins the cycle
immediately. These keys work with `WEAPON WHEEL` off. They replace the former
1/2 previous/next defaults; the mouse wheel and controller D-pad retain
previous/next. A key explicitly assigned to a binding action keeps that action.
No additional setting or on-screen slot display is involved.

What opens the ring is the `WEAPON WHEEL` row of the bindings editor, read
from the devices like any other row. It is re-bindable, and the editor's
conflict rule applies: whatever opens the ring is bound to nothing else, and
binding something else to that control takes it from the ring rather than
leaving the two to fight over one press.

**Keyboard and mouse.** The compiled sources are the **middle mouse button**
and **`Q`** (`src/platform/sl_bindings.c`, the `WEAPON_WHEEL` row of the
default table). `AIM` keeps the right mouse button, and its second keyboard
slot is empty. A stored binding is never overridden by a compiled default, so
a configuration that already bound `Q` to something else keeps it there, and
`Q` does not open the ring until it is bound to `WEAPON WHEEL`.

**Controller.** The pad half of the bindings is a button-layout preset, and
with `WEAPON WHEEL` on, each preset has a wheel form that moves **LB** (L1 on
a DualSense) to the `WEAPON WHEEL` row and removes it from the row that held it
(`preset_src`). With the setting off, each preset keeps its plain rows, the
ones it had before the wheel form existed:

| Button layout | `WEAPON WHEEL` off | `WEAPON WHEEL` on |
|---|---|---|
| `DEFAULT` | AIM is LT + LB (L2 + L1) | LB / L1 opens the ring; AIM is LT / L2 |
| `SOUTHPAW` | FIRE is LT + LB, AIM is RT + RB | LB / L1 opens the ring; FIRE is LT / L2; AIM unchanged |
| `GREEN THUMB` | LB unbound; AIM is LT + R3 | LB / L1 opens the ring; AIM unchanged |
| `CUSTOM` | as bound | as bound — see below |

Turning the setting on or off moves LB on the next poll. The button-layout row
keeps naming its preset rather than reading `CUSTOM`, and the editor's
`WEAPON WHEEL` row and default markers show the form in force.

**A `CUSTOM` layout is never rewritten.** With the setting on, LB stays
wherever it is — normally `AIM` — and the `WEAPON WHEEL` row has no controller
button. To use the controller ring with a custom layout, bind LB / L1 (or any
other pad control) to `WEAPON WHEEL` in the editor, which takes it from the
action that had it; or choose a preset again. One edge case: a configuration
written before this rule, already `CUSTOM` with the setting already on and LB
never bound by hand, loads with LB on the `WEAPON WHEEL` row, because nothing
in the file records which form its unstored slots were written against.

**One gesture, one device.** The device whose control starts a gesture owns
it until it ends, so pressing LB during a `Q` gesture does nothing to it. The
keyboard / mouse gesture needs the pointer captured (a click in the window);
the controller gesture does not, so a player who never touches the mouse can
still use the ring.

While the ring is open:

| Control | Effect |
|---|---|
| mouse | point at a slot; the centre is "keep what I have" |
| right stick | pushed past half way, point at the slot in that direction; let go, the pointer returns to the centre and the highlight clears |
| right-stick click — R3 / RS (controller ring only) | equip the highlighted slot now; the ring **stays open** |
| mouse wheel, Left / Right, A / D, D-pad left / right | step through the highlighted slot's list |
| left click / right click (keyboard / mouse ring only) | step the highlighted slot's list backward / forward |
| LT / L2 and RT / R2 (controller ring only) | step the highlighted slot's list backward / forward |
| D-pad up / down | nothing |
| Escape | cancel — the ring closes and equips nothing more |
| the opener pressed again (`TOGGLE` only) | equip the highlighted slot, unless R3 already chose during this opening |

**Stepping with the mouse buttons and the triggers.**
- One press of a button, or one pull of a trigger past the depth at which it
  would fire or aim, is one step. Holding does not repeat. A trigger must be
  let back below half that depth before its next pull counts, so a trigger
  resting near the threshold cannot step twice.
- A button or trigger already down when the ring opens steps nothing until it
  has been let go of and pressed again.
- In the centre, or on an empty slot, a step does nothing, as with every other
  step control.
- Only the device that opened the ring steps it: a `Q` / mouse ring ignores
  the triggers, and a controller ring ignores the mouse buttons. A control
  bound as the ring's own opener is the opener, not a step.
- A left / right click or a trigger pull made while the ring is open belongs to
  the ring, whichever device opened it. It never fires, aims or reaches any
  other action bound to it, in any button layout. If the ring closes while it
  is still held, it reaches nothing until it is let go of, so it cannot become
  a late shot or aim. A button or trigger that was already held before the ring
  opened is not the ring's, and acts again as soon as the ring closes.
- Outside the ring, the mouse buttons and the triggers do what they always
  did.

**Choosing with the right-stick click.** On a ring opened from a controller,
each new press of the right stick (R3 / RS) equips the highlighted slot at
once, and the ring stays open:
- You can click one slot, point at another and click again, all in one hold.
- Holding the click does not repeat it.
- A click already down when the ring opens is not a choice.
- In the centre, or on an empty or `NO PAIR` slot, the click does nothing.
- An `AKIMBO` slot equips its pair, and the game checks the pair is still
  legal before it equips it.

You close the ring as usual: let go of LB / L1 in `HOLD`, or press the opener
again in `TOGGLE`. Once a click has chosen something during an
opening, closing the ring **only closes it**. The slot under the pointer at
release is not equipped as a second choice. If no click chose anything, the
release equips the highlighted slot exactly as before.

The click belongs to the ring and to no other control:
- It never reaches a game action bound to R3 (`GREEN THUMB`'s `AIM`, or
  anything set in the editor), and it is not a tap.
- Held past the close, it reaches nothing until it is let go of, so it cannot
  turn into a held or newly pressed action.
- Only the controller that opened the ring can click. Touching another
  controller cancels the gesture as before.
- A `Q` / mouse ring ignores the click.

The equip goes through the same request as a release. The game applies it in
its next frame, and the ring marks the new item as in hand from then on,
including a pair (see the ring's in-hand mark below). Two clicks inside one
game frame leave the later choice.

The right stick is the **physical** right stick in every stick layout, read
raw (no look deadzone, curve or inversion). Past half way it points; back
inside 30% of its travel the drawn pointer returns to the centre and no slot
is highlighted, so what the ring shows is what a release does: letting go of
the stick and then releasing LB keeps what is in hand, and a D-pad press then
steps nothing. Between 30% and half way the highlight stays where it is, so
easing off the stick while still pushing it does not drop the selection.
Releasing LB while the stick still points equips that slot. The stick is read
before the release in each poll, so letting go of both together also keeps
what is in hand. The mouse is unchanged: a slot the mouse pointed at stays
highlighted while the stick rests.

A stick already pushed when the ring opens is ignored until it has come back
near the centre, so the ring always opens in the centre. After the ring
closes, the right stick reaches neither look nor movement until it has come
back near the centre, so releasing LB with the stick still pushed does not
swing the view.

Stepping is one step per new press: a key or button already held when the ring
opens does not step, holding one does not repeat, and with nothing highlighted
— including after the stick has returned to the centre — nothing steps. Each slot's items are one ordered list, so D-pad up / down have
nothing to do. Movement, look, fire and every other action are held while the
ring is open, Tab / Start do not open the watch, and a press made inside the
ring does not arrive as a new press after it closes.

In `HOLD` mode, one short press does nothing. Two short presses of **Q** with
the releases no more than 300 ms apart switch to the previously selected item,
including its left-hand partner if it is still available. Repeating the double
tap switches back. The request is ignored if that item has left the inventory
or is spent. Holding Q still opens the ring after 200 ms. A short middle-mouse
or controller opener press does nothing. In `TOGGLE` mode, the same Q double
tap works at the hub while the ring opens briefly between presses.

## The ring

Seven slots, evenly spaced clockwise from the top:

```
                  SIDEARM
     AKIMBO (sidearm)        MELEE
  AKIMBO (longarm)              EXPLOSIVE
         LONGARM           EQUIPMENT
```

The three class slots run down the right side and the guns down the left,
each `AKIMBO` slot beside the gun slot it pairs with. On a controller the
directions are: up `SIDEARM`, up-right `MELEE`, right `EXPLOSIVE`, down-right
`EQUIPMENT`, down-left `LONGARM`, left `LONGARM`'s `AKIMBO`, up-left
`SIDEARM`'s `AKIMBO`.

| Slot | Holds |
|---|---|
| `SIDEARM` | the sidearms owned — the guns the game holds like a pistol — the pistols first, most recently drawn first inside each group |
| `MELEE` | the empty hands first, then the knives |
| `EXPLOSIVE` | grenades, the three mines, the two launchers and the tank shells |
| `EQUIPMENT` | gadgets, mission items, the watch laser and the remote mines' detonator |
| `LONGARM` | the longarms owned — every other gun — the SMGs, then the rifles, shotguns and sniper rifle, then the launchers |
| `AKIMBO` (beside `LONGARM`) | the second guns the game offers for the gun `LONGARM` shows |
| `AKIMBO` (beside `SIDEARM`) | the same, for the gun `SIDEARM` shows |

**Each gun slot cycles its own category, and nothing else.** A gun is a
sidearm when its own statistics record carries the game's "hold like pistol,
not rifle" bit (`WEAPONSTATBITFLAG_ONLY_1_HANDED`, 0x100 — the bit the
first-person hold is drawn with), and a longarm otherwise. By the samples
column of `Objects and Attributes/weapons/weapon statistics bitflags.txt`:

| Category | Guns |
|---|---|
| `SIDEARM` | PP7, PP7 (silenced), DD44, Magnum, Silver PP7, Gold PP7, Golden Gun, Moonraker, Taser, Klobb, ZMG |
| `LONGARM` | KF7, AR33, D5K, D5K (silenced), Phantom, RC-P90, Shotgun, Automatic Shotgun, Sniper Rifle, Grenade Launcher, Rocket Launcher |

The SMGs split the way the game holds them: the Klobb and the ZMG are held
like pistols, the D5K, the Phantom and the RC-P90 like rifles. The launchers
are longarms whatever the bit says. They are the guns whose class is
`EXPLOSIVE`, shouldered, and the samples column sets the pistol bit on the
Rocket Launcher. They are also in `EXPLOSIVE`'s own list, so they are
reachable both ways. The detonator is `EQUIPMENT` rather than `EXPLOSIVE`: it
is selected and pressed, not aimed.

A category with nothing owned leaves its slot **empty**. With two pistols and
no rifle, `LONGARM` shows nothing, reads no count, and a release on it equips
nothing. It does not borrow a pistol from `SIDEARM`. The two slots therefore
never show the same gun, and each slot's count is only the guns that slot can
show.

Every slot is a **cycle**, and the count under a slot (`(4/22)`) is where in
that cycle it is. GoldenEye has no carry limit and no loadout, so nothing a
player owns is ever out of reach: every gun is in exactly one category, and a
class with more members than slots is walked, not truncated. The centre names
what a release would equip, with its ammunition, and the two faint rows under
it are what one step either way would reach.

**A used-up single-use item is not offered.** The game keeps a placed or
thrown item in its inventory after its last use. The Covert Modem stays an
inventory entry once installed, and the watch's equipment page goes on
listing it. Only the GoldenEye key, the tank shells and the weapon case are
ever taken back out. The ring leaves such an item out of its slot and its
count. An item counts as used up when the item's statistics carry the
single-use bit (0x2, "item disappears after use"), its ammunition supply is
empty, and no hand holds it with a loaded magazine.

The rule covers the modem and the Micro Camera, the Briefcase Bomb, Plastique,
grenades, the three mines and throwing knives. Picking up more brings the item
back at once, even with the ring open. The inventory itself is not changed:
the entry stays where the game put it, and only the ring skips it.

**The confirm beep is for equipment only.** The watch's equipment page beeps
on every equip, because there it confirms a choice made on a paused page. On
the ring that beep sounded on every weapon change, and the game already gives
a weapon its own cue: the raise that follows a change plays the weapon's draw
sound. So the beep now sounds only when the item put in the right hand is
`EQUIPMENT` — a gadget, a mission item, the detonator or the watch laser.

Changes to a gun, a pair, the knife, a grenade or a mine are silent, and so
is a no-op. The rule lives in one place, the equip itself, so
a release, the right-stick click, a Q double tap and a recorded
action played back all sound alike. An equip sounds at most once, and a
selection of what is already in hand makes no sound and records nothing. No
new sound is used.

Only the slot the pointer is on wears the selection colour. What is already in
hand is marked differently and faintly — a cool tint and a thin rim — so the
ring never shows two selections at once.

When a pair is in hand, the in-hand mark goes on the `AKIMBO` slot that shows
that pair, not on its gun slot. The gun slot carries the mark when the gun is
held alone. The centre then names the pair (`PP7 + PP7`). The left hand is
reported with each snapshot, so the mark follows an equip made with the
right-stick click while the ring is still open.

**The two gun slots remember what they were left holding.** There is no
assignment screen: a slot the player **changed** during a ring session is
written to `config.ini` (`wheel_slot_1` for `SIDEARM`, `wheel_slot_3` for
`LONGARM`) when the ring closes, and never to the save. Changing it means
cycling that slot — the wheel, or Left / Right — or equipping out of it,
including out of the `AKIMBO` slot beside it. Picking the gun a slot
already showed, on purpose, is such a change and is stored. The keys belong
to the slots, not to their places on the ring: moving a slot to another
position keeps reading and writing its own key, so a stored choice survives
a change of layout. `wheel_slot_2` and `wheel_slot_4` are unused.

A slot the player did not touch keeps whatever was stored before, and that is
the whole point of the rule. A gun that the current mission does not carry
cannot appear in its slot, so the slot shows a **fallback** instead: the
first gun of its own category, or nothing when the category is empty. A
fallback is only what the slot had to display, not a choice, and it is never
written back. Opening and closing the ring in a mission without that gun
therefore leaves the stored choice intact, and the next mission that carries
the gun opens with it in its slot again. A stored gun of the other category,
which an earlier build could leave behind, is never shown in this slot.

**The `AKIMBO` slots follow the gun slot beside them.** Each lists only the
second guns the game itself offers for the gun its partner slot shows — a
pair picked up in the level, one a cheat granted, or the all-guns pairing —
asked of the game's own availability test (`bondinvItemAvailableForHand`,
`src/native/sl_weapon_wheel.c`) for every gun on every poll, never from a
list of its own. When the partner slot moves to another gun, the `AKIMBO`
slot shows that gun's pairs at once, from the first. With no pair it is
dimmed, reads `NO PAIR`, and cannot be selected. Selecting one equips both
hands at once: the hub names the pair (`PP7 + PP7`) and, where it has the
width, says `EQUIP AKIMBO`.

Each `AKIMBO` label carries a small paired-guns mark — two pistols back to
back — drawn left of the word, in the overlay's own pixel grid. Word and mark
fit the slot together at 640 × 480 and above. In a smaller window the word is
drawn alone.

Health and armour are drawn around the ring, health on the left and armour on
the right, from the same two values and in the same colours the watch's own
gauges use.

## Slow motion

While the ring is open the game runs at about 5 ticks per second with the
normal 60 Hz simulation clock. This is a
stretch of the frame clock: every timer, animation and AI delay slows by the
same factor, and the sequence of game states is unchanged. The sound does
**not** slow: the stretched wait is spent issuing audio-only services at the
normal rate (`sl_wf_live_fill`, `src/platform/sl_ultra_shim.c`). Those services
advance sound state the game can read back, so each one is written to the
`.wfill` sidecar of a captured run and checked on replay.
During a live hold, each audio service also polls the mouse and controller and
can present the wheel at the normal display rate. This keeps the selector
responsive while the simulation advances at 5 Hz. Extra presentations blend
the camera between game frames when a camera pair is available; object
animation still advances on the 5 Hz game clock. Recorded replays and
windowless runs do not use these extra presentations.

## Recording and replay

A captured run writes the ring's and the number keys' **committed equips** to `<stream>.wheel`
beside its input stream, one record per equip that took effect: the frame, the
gesture that caused it, the inventory index, and the item in each hand. An
equip made with the right-stick click is a ring equip like a release, and a
click on what is already in both hands equips nothing and records nothing. The
pointer position, the highlighted slot and the cursors are not recorded —
they are interface state, and the simulation never saw them.

The sidecar exists because nothing else can stand in for it. The ring is
decided on the window's thread from the pointer or the right stick and posted to the game
thread as a request that is accepted only while the index still reports the
item it was pointed at, so no byte of the pad, movement, pointer, VI or tick
streams determines the result. Without the sidecar, a session played with the
ring replays with the hands it would have had without it.

A replay that finds the sidecar re-applies each record in its own frame,
through the same equip, **whatever the `WEAPON WHEEL` setting reads at replay
time** — the setting is a current preference, a recording is a past fact. The
live ring still never opens during a replay.

A stream with no `.wheel` beside it replays exactly as it always did: the file
is created on the first action, so a session that never equipped through the
ring or number keys leaves none, and absence means "no wheel actions". The
existing strict checks on `.input`, `.move`, `.vis` and `.ticks` are unchanged
and do not require it.

### A record is checked twice, and a bad one stops the run

Nothing in the file is taken on trust. The equip it drives ends in
`bondinvSetCurEquippedItem`, which stores whatever inventory index it is
given, so an unchecked record equips the wrong entry silently — which is the
one failure a replay must not have.

**As the file loads**, before a frame has run: the magic and version, a length
that is the header plus whole records, a known action kind, a zero reserved
byte, a non-negative index, item and left-hand ids in the range that kind of
action can produce, and frames that never go backwards. Frames may **repeat**
— older recordings can contain both a ring equip and a holster action — but an inversion
makes every record after it unreachable and is refused.

**In the frame the record belongs to**, against the live game: the index
addresses this frame's inventory and still reports the recorded item, a pair
is one the game offers for that right hand, a historical holster had something
drawn and a historical redraw did not, and the record changes what is in the
hands at all. Current live input produces neither historical action.

Any of those failing prints one line naming the record, its frame and the
reason, and the run exits non-zero without equipping anything — the same
mechanism the exact-run `.ticks` and `.vis` checks use. So does a record whose
frame the replay runs past, and a record still unapplied when the run ends:
both mean the frame it belongs to went by without it, which is the same
divergence read from the other end.

## What it never does

The ring never opens, and never equips, in the front end, in the watch, during
a recorded replay, in a headless run, or while a binding capture is waiting for
a key. It needs a focused window, at least one inventory entry to show, and —
for the keyboard / mouse gesture only — the pointer captured. Releasing in the
centre equips nothing, and a stick let go has returned the pointer there.

It closes **without equipping anything**, and without a tap, when the window
loses focus, a menu or the watch comes up, a binding capture starts, the
setting is turned off, or the inventory empties. A controller gesture also
closes that way when the controller that opened it is unplugged or another
controller becomes the active one; nothing then reopens until the opener is
released. A pickup or a loss while it is open re-seats the slots and returns
the pointer to the centre.

With the setting off, none of it runs at all — except that a replay still
re-applies a recording's own equips, which is what makes such a recording
reproducible.

## What has been checked

- Offline: `tools/windows/inputtest.ps1` drives the real input and binding
  code with synthetic keyboard, mouse and controller state. Its `pad-wheel`
  case covers:
  - the preset forms and the `CUSTOM` rule;
  - the controller no-op tap, hold, release and `TOGGLE`;
  - each of the seven stick directions reaching its slot;
  - the stick's return to the centre, including in the same poll as LB's
    release or a D-pad press;
  - the D-pad;
  - `AKIMBO` slots following their gun slot, and the stored keys;
  - the right-stick click:
    - choosing with the ring left open, without repeating, several times in
      one hold;
    - nothing in the centre or on an empty slot;
    - the click in the same poll as a stick move;
    - no second equip when the ring closes;
    - the opener's own controller only;
    - an unplug;
    - a `Q` ring;
    - `TOGGLE`;
    - R3 bound as the opener;
    - no `AIM` level or edge from it under `GREEN THUMB`;
    - the in-hand mark following an equip, a pair included;
  - each gun slot cycling its own category:
    - two sidearms and no longarm, with `LONGARM` empty, counting 0 and
      equipping nothing, even with a pistol stored for it;
    - the three guns of a Dam run (PP7 (S), DD44, KF7) counted 2 and 1;
    - a mixed inventory walked slot by slot;
  - used-up items left out of `EQUIPMENT` and `EXPLOSIVE`, including when one
    is used up or picked up again while the ring is open;
  - the closing cases above;
  - the mouse-button and trigger steps:
    - LT / RT and left / right click stepping backward / forward, one step
      per press or pull, with no repeat while held;
    - the trigger's step depth and its release threshold;
    - a button or trigger already down at the open stepping nothing;
    - nothing in the centre or on an empty slot;
    - a pull in the same poll as LB's release stepping before the equip;
    - no `FIRE` or `AIM` level or edge from a consumed press, also when the
      ring closes first, under `DEFAULT` and `SOUTHPAW`, and in `TOGGLE`;
    - a left click no longer closing a `TOGGLE` ring, and Escape still
      cancelling it;
    - a trigger bound as the opener;
    - each device ignored by the other device's ring;
    - a second controller's trigger;
    - an unplug ending the trigger's mask;
    - the mouse wheel, the arrows and A / D still stepping;
    - the buttons and triggers firing and aiming as before outside the ring.

  The same harness, compiled for x64, passes the same cases. Each piece of the
  step-control logic was also reverted, one at a time, in a scratch copy of
  `sl_input.c`: every reverted copy fails at least one `pad-wheel` check.

  `tools/windows/wheelobjtest.py` checks:
  - the slot labels;
  - the paired-guns mark's shape;
  - that the mark, the word and `NO PAIR` fit inside the `AKIMBO` slots at
    every window size from 640 × 480 to 5120 × 1440.

  Its producer harness (`tools/windows/test-wheel-producer.c`) builds the
  real `src/native/sl_weapon_wheel.c` with the game's flags against stubbed
  game calls, with the statistics bits stubbed to the docs note's samples. It
  checks:
  - the category of every gun;
  - the used-up mark (the modem in the bag, drawn, placed and picked up again;
    grenades, mines and knives; the boundaries);
  - that the entry keeps its inventory index;
  - the beep: on equipment only, for a ring equip, a Q double tap and a
    replayed record alike; never on a no-op; at most once
    per equip.
- In play: a listening check of an earlier preview found the sound at normal
  speed during a long hold. The controller ring of the 2026-12-03 controller
  preview (the earlier slot order, with the highlight kept on the stick's
  release) worked in play. The current slot order was then played, and its
  sector positions work.

  That play showed three faults, all since corrected:
  - the beep on every equip;
  - a pistol in `LONGARM` with a `SIDEARM` count of 3;
  - an installed Covert Modem still offered.

  The corrections have **not** been played yet. The right-stick click, `Q`
  and A / D have not been confirmed in play, and final release validation is
  pending. The mouse-button and trigger steps have been checked only with
  synthetic input; they have not been played with a mouse or a controller.
