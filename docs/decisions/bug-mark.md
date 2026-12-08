# Live bug mark (F8)

**Status:** shipped 2026-09-08, on `sightline/full-sp-native`.
**Hardened 2026-09-08** (v2) — stale telemetry removed, room semantics made
truthful, centre pixel and depth recorded, source provenance added.

## The problem it replaces

Diagnosis of rendering defects kept routing through the same loop: a manual
playtest finds something wrong, and then somebody tries to reproduce it. F9 was
built for that loop — it writes `mark <n> read <index>` into the run directory
so a replay can jump straight to the moment.

The loop does not close, because the replay is not the run. Measured on this
branch: a native recording and its replay agree for roughly the first 1400
samples, are 202 world units apart by sample 4201, and reach 26,464 units apart
at worst. A mark that names only a MOMENT therefore points into a playthrough
that never happened. Five rounds went into making replay faithful and produced
no progress on the actual rendering defects; that work is now parked as
tooling/evidence debt (Gitea #7).

F8 removes the replay from the path entirely. It captures the answer in the
live run, at the instant the defect is on screen.

## What it does

Press F8 while playing. Into the run's own directory:

```
<run>/mark-NNN.txt    the record, in stable sections
<run>/mark-NNN.bmp    the framebuffer of THAT SAME FRAME
```

No environment variable, no replay, no controller, no command prompt during
play. `SL_MARK_BOX` optionally resizes the centre box; the default is what
ships and what the acceptance runs used.

Sections, in order:

```
[mark]            number, run dir, screenshot, pumped frame, VI/record index
[camera]          eye position, basis, matrices, look angles, render origin
[projection]      the game's near/far/fov/aspect and its framebuffer/view
[rooms]           four separate room facts - see below
[centre-pixel]    what the marked framebuffer actually holds at its centre
[renderer]        framebuffer, viewports, scissor, projection matrix, counts
[candidate-draws] every draw whose projection meets the centre box
```

## v2: what was wrong, and what replaced it

Three fields were carried by v1 that were measured to be untrue. None was
documented around; each was corrected or removed.

### `camera-world-pos` — REMOVED

It printed `pl->pos`, whose own declaration (`bondview.h:305`) is a guess:
*"canonical memcampos ?"*. Measured across three marks in one run it was
byte-identical — `16011.993 613.779 19719.410` every time — while the player
plainly moved and `viewtoworldmtxf`'s translation row tracked the movement
correctly on each mark.

Replaced by **`eye-world-pos`**, read from `viewtoworldmtxf` `m[3]`, and the
record now **names that matrix as the single authority**. That it is in world
units is established rather than assumed: `bondview.c:967-1002` builds every
frustum plane offset as a dot product of a basis row with `m[3]`, and
`bondview.c:1092` tests that offset against prop **world** positions — a plane
test only closes if both operands are in the same space.

There is deliberately no second position field left to disagree with it. A
confidently-named stale value is worse than no value.

### `player-model-pos` — RENAMED to `render-origin`

It was never the player. `bondview2.c:8380` assigns `current_model_pos` from
`getRoomPositionScaledByIndex(room)` — the scaled **origin of the player's
current room** — and `bgroomtrans.c:216` subtracts it from each room's own
scaled origin to build that room's transform. It is the offset world geometry
is drawn relative to. The measurement agreed: it was exactly
`current_room_pos * 4.28008`, which is the scale factor, not a coincidence.

### `visibility-packet` — RELABELLED, and no longer leads the section

`bgCopyVisibleRoomsToList` reads the *current* visibility packet
(`bg.c:4569`), which the portal traversal fills and then leaves at whatever the
last packet produced. A mark taken at a frame boundary routinely finds it
empty: it read **0 on a frame with six rooms loaded and four drawing at the
centre of the screen**. It is now `visibility-snapshot`, captioned as a
frame-boundary snapshot that is routinely empty, with that measurement quoted
inline so a 0 cannot be read as "no room was visible".

## Four room facts, never one number

The failure above was one number silently standing for four different things.
The record now separates them and never lets "0 rooms" mean all of them:

| fact | where it comes from |
|---|---|
| **visibility decision** | `visibility-snapshot` — the packet, explicitly caveated |
| **requested for render** | `requested-primary` / `requested-secondary`, from `dword_CODE_bss_8007FFA0[0..g_BgNumberOfRoomsDrawn)`; both `bg.c` passes walk the same array, so there is one requested set, not two |
| **actually submitted** | `submitted-lists` — every depth-1 `G_DL` branch the interpreter was **handed**, recorded at the branch |
| **actually drawn** | the `tris=` count on each submitted list; `tris=0` prints `[DREW NOTHING]` |

A list that was submitted and emitted nothing is now a readable outcome rather
than an absence — which is exactly what a room disappearing looks like from the
renderer's side.

Measured on a Dam frame: 68 depth-1 branches submitted, 64 drew, 4 executed and
emitted nothing; rooms 132, 133, 134, 124, 125 and 135 all resolved.

## `[centre-pixel]`: what the pixel IS, not only what could have painted it

A candidate list cannot separate these four, and they are different diagnoses:

```
sky / clear colour at far depth     nothing was drawn here
opaque world colour at mid depth    geometry drew, and drew wrong
blended colour at mid depth         an effect or alpha surface is on top
a depth step across the 5x5         the centre is on an edge or a seam
```

So the record reads the centre pixel of the marked framebuffer — RGBA, window
depth, the eye-space distance that depth converts to through the projection
that was in force — plus a bounded 5×5 neighbourhood of colours and depths and
its depth spread. Bounded on purpose: a framebuffer dump is not evidence,
because nobody reads it.

`glReadPixels` and `glGetIntegerv` read; they do not draw. The probe runs after
the walk has finished and before the swap, so nothing it does can reach the
image it is reading.

## The load-bearing part: source provenance, not just "which list"

The seam investigation got as far as `tri=50 dl=20026730` and then spent hours
by hand turning that into *which command in that list, which `G_VTX` load,
which point-table entries, which source coordinates*. v2 makes that step free.

Every candidate draw now carries:

- the depth-1 list **and the byte offset of the triangle command within it**
- the innermost list and offset, nesting depth, branch ordinal
- per vertex: the RSP slot, the `G_VTX` segment operand **and the index within
  that load**, the offset of the `G_VTX` command in its list, the host address,
  and the source coordinates, `s`/`t` and RGBA as interpreted
- per vertex: eye space, clip space (with `w`), NDC, and projected window pixels
- material: combiner words, cycle, geometry mode, `om_l`, fog class
- depth test, depth write, z-offset mode, blend enable and both factors
- cull state, scissor rectangle, viewport
- texture dimensions, tile, format, cache slot, GL name and source address

This is **passive bookkeeping**: one pointer store per display-list command,
five stores per loaded vertex. No vertex datum is altered and the display list
executes identically whether or not the record is kept.

It works. On a live Dam mark, a room-135 candidate resolved to
`src=0e003120+10` with source coordinates `391 -189 87` — the exact T-junction
endpoint the seam round had to dig out by hand.

## Classification: confident answers only

A depth-1 list that IS a room's primary or secondary geometry is named as such,
because the resolver reads `g_BgRoomInfo` and that is a lookup, not an
inference. Everything else is `class=unknown`, with the segment number recorded
so a reader can look it up.

No object-name resolver was built and none is wanted. Naming a segment-5 list
"a character or a prop" would be an inference dressed as a reading, and this
record has already been wrong once that way.

The 2D and HUD passes go through the texture-rectangle path and never reach
`emit_tri`, so they cannot appear as candidates at all. A centre painted by one
of those reads as "no candidate draws" plus a `[centre-pixel]` colour, which is
the honest shape of that answer.

## Centre candidates are a FILTER

A triangle is listed when the projected bounding box over its in-front vertices
meets the centre box. That over-reports: a large triangle straddling the centre
is listed even when the centre pixel belongs to something else, and source
vertices may sit far outside the viewport. Over-reporting is the safe
direction — the alternative is a mark that silently omits the draw being
hunted. The header says so where it will be read, and a nearest-first ranking by
eye distance is printed so the reader knows where to look.

Deliberately NOT built: clipping-aware CPU rasterisation, exact GPU fragment
attribution, RenderDoc-style capture, framebuffer command replay.

## It must not alter the rendering under test

`SL_TRI_ID` and `SL_GLASS_MARK` answer "which draw covers this pixel" by
replacing the draw's colour or dropping its texture — and `tex_apply`'s own
comment records the resulting error: a TRI_ID capture was read as evidence that
a quad covered a region, when disabling texturing is what made the quad visible.

**Static proof, re-run 2026-09-08 over the whole v2 feature** (`mark_note_tri`,
`dl_off_at`, `mark_class`, `sl_mark_render`, `sl_mark_depth_to_eye`,
`sl_mark_game_render`, `sl_mark_player_room_safe`, `sl_run_mark_full`,
`sl_mark_centre_probe`): **zero render-state-writing GL calls**. The only GL in
the entire path is inside the centre probe and is `glGetError`, `glPixelStorei`
(the client-side pack alignment, which affects read-back only) and
`glReadPixels` — all reads, all after the walk.

Empirically: across 27 live marks the centre RGB in the text matched the centre
pixel of that mark's own BMP **exactly, 27 times out of 27**, verified by an
independent BMP parser that does not share code with the engine.

## No continuous cost

The always-on bookkeeping was A/B'd against the pre-change build, windowed Dam,
900 pumped frames, three runs each:

```
baseline (56cb4092)   16.51 s avg   54.5 fps
with provenance       16.20 s avg   55.6 fps
```

The new build measured marginally faster, i.e. the difference is inside
run-to-run noise — both series contain a 15.18 s run. The several-hundred-ms
census hitch fixed in `83e472ea` is not reintroduced; nothing per-frame was
added.

## A crash was found and fixed

Pressing F8 on the boot or title screens took an **ACCESS VIOLATION reading
0x00000003**, resolved to `bondviewGetCurrentPlayersRoom+0x34` called from
`sl_mark_game_render`. The accessor (`bondview2.c:9800`) reads
`field_488.current_tile_ptr_for_portals->room` with no null check, and outside a
level that pointer is null — `0x3` is `room`'s offset within `StandTile`.
`g_CurrentPlayer` is non-null there, so the existing `pl == NULL` guard never
fired. The mark wrote its `.bmp` and then died before its `.txt`.

This is pre-existing: v1 called the same accessor the same way. The game
function is **not touched** (rule 5) — every in-level caller satisfies its
preconditions and faulting there is Rare's behaviour. The guard belongs to the
reader, so `sl_mark_player_room_safe` restates the accessor's own two branches
and checks the pointer each is about to follow, printing `UNKNOWN` when there
is no tile to ask. Ten front-end marks now write cleanly with an empty
`crash.txt`.

## Same-frame correspondence is structural

`sl_gfx_frame_dl` arms the capture at the top of one display list and sets
"ready" when that walk ends. `sl_run_mark_full` is called from `sdl_end`
*before* `SDL_GL_SwapWindow`, so the buffer `glReadPixels` returns is the one
that walk just filled. The B-101 witness re-walk is excluded by construction —
it is the same frame twice, and arming on it would pair pass two's triangles
with pass one's screenshot.

## Verification (2026-09-08, v2)

27 live marks across five windowed runs, F8 delivered as real
`WM_KEYDOWN`/`WM_KEYUP`.

| | in-level marks | background marks |
|---|---|---|
| eye position | moved between marks, matrix and translation row agreeing | — |
| `basis-row-dots` | 1.000000 1.000000 1.000000 | — |
| centre depth | 0.730723 … 0.996300 (eye 18.55 … 675.59) | 1.000000000 |
| far-plane note | not printed | printed |
| candidate draws | 20 … 400 at centre, with full provenance | 0, and said so in as many words |
| rooms | 68 submitted / 64 drew / 4 empty | player-room `UNKNOWN, tile pointer is NULL` |
| centre RGB vs BMP | match | match |

Two marks resolving to different geometry gave genuinely different provenance:
top-level lists `05006050` vs `05001a00`/`05000520`, vertex loads
`050075b8 @+0x00e8` vs `05001a00 @+0x00a8`, rooms 132 vs 135.

Both background branches fired live and are distinguishable from an
opaque-world centre: depth exactly 1.0 with the far-plane note and zero
candidates, against depth 0.73–0.996 with candidates carrying provenance. One
background mark reported "NO TRIANGLES WERE EMITTED AT ALL" and three reported
"triangles emitted, none at the centre" — the two negative results stay
distinct.

## A trap found on the way, worth recording

`include/math.h` declares `sqrtf(float)` to GCC but **not** `sqrt(double)` —
`gcc -E -P -Iinclude` over a file calling both emits the `sqrtf` prototype and
no `sqrt` prototype. So `sqrt()` in any translation unit built without `__sgi`
is an implicit declaration returning `int`, and the value it yields is nonsense:
the first version of the basis check printed `30680096.000000` for a row whose
three unit-length components were on the line above it.

A tree-wide `grep -rn "[^a-zA-Z_]sqrt(" src/ --include=*.c --include=*.h` finds
exactly one other occurrence and it is inside a comment, so nothing that shipped
was affected — but the next caller would have been. The check now uses the dot
product, which needs no library call and is exact.

## Deliberately not built

Frame capture and replay, GPU command serialisation, a GUI, an editor, a large
trace format, per-pixel provenance, an asset database for friendly names, a
visibility debugger. Addresses, indices and source offsets are enough.

## v3: POINT INSPECTION, because the centre was not where the defect was

**Added 2026-12-01.** Everything above is unchanged; this is an additional
section in the record and two additional files beside it.

### The measured gap

A Dam mark taken on a frame with a large blue hole AT THE GATE reported
`[rooms]` primary `want=8 drew=8` and an opaque wall colour at `[centre-pixel]`.
Every field in it was true. None of them was about the hole, because the screen
centre landed on ordinary geometry and the centre is the only place v2 looks:
`[centre-pixel]` reads a 5x5 block there and `[candidate-draws]` filters on a
box around it. The same shape appears in a Surface 1 skyline seam and a Bunker 1
doorway seam.

So an off-centre defect was not investigable from a mark at all, and the frame
it happened on is gone by the time anyone reads the file. `SL_MARK_CX`/`CY` move
the box, but that requires knowing where to aim BEFORE the mark is taken, which
is the thing a playtest cannot do.

### What a mark now carries

```
<run>/mark-NNN.txt    the record, with a new [point-inspection] section
<run>/mark-NNN.bmp    the framebuffer of that frame          (unchanged)
<run>/mark-NNN.pt     the full-frame window depth plane, plus a bounded,
                      versioned catalog of every projected triangle, plus the
                      submission table
```

`src/gfx/sl_markpt.h` is the format specification: a magic, a file version,
length-prefixed chunks, and a closing `ENDF` chunk carrying the byte count and
a CRC-32 of everything before it. Record sizes are written into the file and
checked by the reader, so a layout change is a detected mismatch rather than a
silent reinterpretation.

`ENDF` is the part that matters most in practice. A mark is written from inside
a live session that can fault, fill a disk or be killed, and a reader that
accepted a file without it would answer from a depth plane that stops half way
down the screen. A sidecar that fails its own length or checksum test is
REPORTED and no pixel question is answered from it.

### The reader

```
.venv\Scripts\python.exe -I -B tools\sightline\markpoint.py <mark>.txt -x 840 -y 120
```

X and Y are the `.bmp`'s own top-left origin - what an image viewer shows with
the cursor on the defect. Standard library only.

It reports the pixel's colour (from the `.bmp`), its window depth (from the
sidecar), every catalogued triangle whose projection contains it, which of
those owns the depth plane, and a room ledger joining the requested set to the
submitted set to what drew.

### The four outcomes it keeps apart

A defect looks the same on screen in all four of these and the fix is different
in each:

| | what the record shows |
|---|---|
| **(a) never requested** | the room is in the mark's room table and not in the render request - no gate, submission or draw downstream of the request can explain it |
| **(b) requested, never submitted** | the request names the room and no submission's operand resolves to its list |
| **(c) submitted, no coverage here** | the room drew, and no triangle of it contains this pixel |
| **(d) covered, did not become the pixel** | a catalogued triangle contains the pixel and did not write the depth plane. WHICH draw wrote it is named only when exactly one depth-writing cover matches it; several matching writers are reported as an ambiguity, and a matching cover that writes no depth is named coincident and never the writer |

### Why the depth interpolation is exact rather than approximate

Window depth is `0.5*(z_clip/w_clip) + 0.5`, and `z_clip/w_clip` is an affine
function of window x and y over a planar triangle, so interpolating it
barycentrically in WINDOW space reproduces what the rasteriser interpolated, to
float rounding. That is why the catalog stores window positions and window
depth rather than eye or clip space. Measured on a live Dam mark: five pixels,
all five interpolating to within 2e-07 of the GPU's own depth value, the
closest 1.7e-08.

No other interpolated quantity has that property. Colour and texture
coordinates are perspective-corrected and are deliberately not recorded.

### Idle cost, and what the armed frame pays

Idle: nothing. The per-triangle entry point is inside the interpreter's
existing `if (g_mark_on)` branch, so an unmarked frame does not test a second
flag; the depth read-back is behind the `sl_mark_ready()` test the mark writer
already performs; and the catalog is not allocated until a mark arms.

Armed frame: one `malloc` of 3.1 MB for the catalog, one 96-byte store per
emitted triangle, one 32-byte store per submission, one full-frame
`glReadPixels` of `GL_DEPTH_COMPONENT` (8.3 MB at 1920x1080), and one file
write. Freed as soon as the sidecar is written. The read-back is a read, after
the walk and before the swap, on the same terms as the centre probe - nothing
it does can reach the image it is reading.

### Measured on a live frame, 2026-12-01

Windowed Dam, 960x720, PRESENTATION ORIGINAL, optimized rendering on, mark
armed programmatically at display-list frame 600 (pumped frame 1201). The frame
emitted 3289 triangles; all 3289 were catalogued, 75 submissions recorded, zero
lost, zero unattributed.

| pixel (image) | colour | depth | verdict |
|---|---|---|---|
| 480,360 centre | `#0f151e` | 0.995986 | room 135 primary, `4c576db0+0x0f60` |
| 120,120 | `#171717` | 0.986847 | room 132 primary, `4c568f10+0x2030` |
| 840,120 | `#323232` | 0.985540 | room 132 primary, `4c568f10+0x1e70` |
| 120,600 | `#342712` | 0.983919 | room 132 primary, `4c568f10+0x0280` |
| 840,600 | `#111111` | 0.980322 | room 132 primary, `4c568f10+0x1b90` |
| 480,45 sky | `#8997ad` | 1.000000 | no catalogued cover, far plane |
| 480,10 letterbox | `#000000` | 1.000000 | no catalogued cover, far plane |

The centre and the four corners resolve to DIFFERENT rooms and different
triangle commands, which is the capability the section exists for.
The display-list addresses are that process's own heap addresses and move
between launches; the room, the byte offset within the list and the triangle
number do not. The sky pixel
is the honest negative: `sky.c` builds its RDP primitives by hand and they never
reach `emit_tri`, so the catalog has no cover for it and says so rather than
inventing one.

### A defect this found in itself, worth recording

The first live mark reported `resolution 320x240` beside a 960x720 depth plane
and a 960x720 `.bmp`. The window size was being taken from the interpreter's
DECLARED framebuffer, which is the cartridge's own 320x240 and is not the
window - so every pixel coordinate in the record was bounds-checked against the
wrong frame. The window size now comes from whoever read the framebuffer back,
which is the same source the `.bmp`'s header is written from, and both numbers
are recorded under separate names. No synthetic test would have caught it: the
fixtures make the two equal, and a fixture that makes them equal cannot tell
them apart.

### The self-test

```
.venv\Scripts\python.exe -I -B tools\windows\markpointtest.py
```

63 checks, exit 0 on all. Three properties of it are deliberate:

**The fixtures come from the production writer.** `tools/windows/test-markpt.c`
links `src/gfx/sl_markpt.c` and drives the same API the interpreter drives, so
the bytes under test are the bytes the game writes. A fixture from a
hand-written encoder proves the encoder and the reader agree and says nothing
about either agreeing with what ships. Its scenes are `base`, `nodepth`, `cap`,
`unknownroom`, `noenv`, `nozwrite`, `ambiguous`, `decal` and `subslost`, each
isolating one way a reader can be certain and wrong.

**The scene is off-centre and carries its own negative control.** Its centre is
ordinary wall geometry and its defect is a rectangle elsewhere. The suite asks
about the hole, asks again about the centre, and asserts the centre's answer is
wrong about the hole - so a centre-only implementation fails the suite rather
than passing it quietly. A further check asserts that all four of (a)-(d)
appear, and no `indeterminate` verdict appears, in one complete-evidence
report: the softening above must not have cost the distinctions it protects.

**An earlier reader is run on the same fixtures and must FAIL.** Passed with
`--old-reader <path>`, the suite runs the production fixtures through a kept
copy of the pre-correction reader and asserts it reaches the wrong answer -
naming a `ZWRITE`-clear cover the owner, naming one owner out of two coplanar
writers, printing a categorical `NEVER SUBMITTED` on a truncated submission
table, claiming `(a)` on an incomplete request list, and accepting a header
that claims a depth plane the file does not carry. A correction nobody can see
failing before it is applied is not demonstrably a correction, and the pair of
assertions stops agreeing if a later change reverts a rule.

The companion record's room lines are formatted with printf format strings
EXTRACTED from `src/native/sl_game_query.c` and `src/gfx/sl_gfx_dl.c` at test
time, not retyped, because the reader parses the room table, the request set
and the section boundary out of the mark's text. A format change there changes
the fixture, and one that breaks the parser fails the test.

**The fixtures come from the production writer.** `tools/windows/test-markpt.c`
links `src/gfx/sl_markpt.c` and drives the same API the interpreter drives, so
the bytes under test are the bytes the game writes. A fixture from a
hand-written encoder proves the encoder and the reader agree and says nothing
about either agreeing with what ships.

**The scene is off-centre and carries its own negative control.** Its centre is
ordinary wall geometry and its defect is a rectangle elsewhere. The suite asks
about the hole, asks again about the centre, and asserts the centre's answer is
wrong about the hole - so a centre-only implementation fails the suite rather
than passing it quietly.

The companion record's room lines are formatted with printf format strings
EXTRACTED from `src/native/sl_game_query.c` at test time, not retyped, because
the reader parses the room table out of the mark's text. A format change there
changes the fixture, and one that breaks the parser fails the test.

The failure paths are each a way a reader could answer confidently from data it
does not have: no depth read-back, a catalog at its cap, a list no room owns, a
sidecar truncated mid-depth-plane, a sidecar truncated before its `ENDF`, one
corrupted byte, a record size from another format version, an `ENDF` that lies
about its own length, a missing sidecar, a missing record, a record with no room
section, and a pixel outside the frame.

### Three false certainties, and the rule each one became

Found by reviewing the reader against what the record can actually support, and
corrected 2026-12-01. Each had the same shape: a field the reader printed as a
conclusion while the data behind it supported something weaker. Each now has a
case in the self-test that an earlier reader FAILS, so the correction can be
seen failing before it is applied.

**1. A match is not an owner.** The rule was "the cover nearest the depth
plane, within tolerance, owns it". That is wrong in two ways the record can
see. A draw with `ZWRITE` CLEAR cannot have written the value however exactly
it interpolates to it - and a blended decal lying on the surface it decorates
interpolates to it exactly, by construction. And coplanar depth writers are
ordinary, not contrived: a room's own geometry and a second pass over the same
quad land on the same value, and picking the numerically nearest of several
equal matches names one arbitrarily.

The rule now: only a cover whose RECORDED STATE can write depth is a candidate;
EXACTLY ONE candidate with nothing in the record undermining it is named the
writer; several are reported as `CASE (d), AMBIGUOUS` with all of them listed;
a matching cover with `ZWRITE` clear is named coincident and never the writer.
What counts as undermining is itself read out of the record - a
near-plane-crossing triangle the report cannot place, or a truncated catalog -
and a sole match with either present is printed as `SOLE DEPTH-WRITE CANDIDATE,
NOT PROVEN` with the reason. A draw with the depth test off is still named when
it is the only candidate, with a note that the depth plane then orders it
against nothing nearer.

**2. A negative verdict is gated on the table it rests on.** The ledger printed
categorical `REQUESTED, NEVER SUBMITTED` and `drew, no coverage at this pixel`
rows even when the header above them said the submission table had overflowed
or the catalog had dropped records. A caveat at the top does not cure a
contradictory row: the row is what gets quoted and the caveat is what gets left
behind.

Those rows now read `indeterminate: NOT OBSERVED submitted in the recorded
portion` and `indeterminate: drew; coverage at this pixel NOT OBSERVED in the
recorded catalog` whenever the table the absence would rest on is a floor.
POSITIVE observations are never softened - a submission that is recorded is
recorded, and a triangle that covers the pixel covers it, however much else is
missing.

**3. Case (a) needs two whole lists, and the record is read for them.** "Never
requested" is a claim about the WHOLE request list and "every loaded room was
requested" about the whole room table. The record carries no completeness
field, so three things it does carry are used, and the conclusion is withheld
unless all three hold:

| signal | what it proves |
|---|---|
| `requested-primary N candidate room(s)` against the number of window rows | the request list is whole. Fewer rows than N means the 64-row print cap or a filled report buffer cut it |
| the room table's own `max=N` against the 256-room print scan | the table is the whole of what is loaded. The row COUNT proves nothing either way, because unloaded rooms are skipped |
| `[submitted-lists]` appearing after the last room-table row | the `[rooms]` section was not cut off. The game's half clamps silently and prints no marker of its own, so the next section's header is the only evidence that it finished |

When any of them is unmet the rooms are still NAMED - that is useful - and the
`(a)` conclusion reads `WITHHELD` with the reason. On the live Dam record all
three hold: 5 of 5 rows, `max=137`, and `[submitted-lists]` two lines after the
last table row.

**4. The header is checked against the chunks before any pixel question.**
EMPTY IS A FINDING in this record - "no catalogued triangle covers this pixel"
is one of the four answers it exists to give - so a header claiming a depth
plane, a catalog or a submission table that the file does not carry, or carries
at a different size, cannot be read as a frame where nothing drew. Eight
identities are checked and any failure is a refusal with exit 3: the depth flag
against the `DPTH` chunk in both directions, the depth plane's dimensions
against the window's, the header's catalogued and submission counts against the
record counts actually present, a claimed catalog or submission table with no
chunk at all, and the writer's own `front == stored + dropped` and
`front <= emitted` arithmetic.

The CRC cannot catch this class, which is why the fixtures for it are
production files edited and RESEALED with a valid checksum: that is exactly
what a writer with a counting bug produces, and what a deliberate edit
produces.

### What this still cannot prove

- **Which draw painted the COLOUR.** Depth identifies the nearest
  depth-writing cover. A later blended or depth-write-off draw can paint over
  it leaving the depth plane unchanged, and this record cannot order two such
  draws at a pixel beyond their submission order.
- **Anything about a pixel that no triangle reached.** The 2D texture- and
  fill-rectangle passes, the clear, and `sky.c`'s hand-built RDP primitives do
  not go through `emit_tri`. A pixel owned by one of them reads as "no
  catalogued cover", which is a statement about the catalog and not a claim
  that nothing drew.
- **That a room was absent.** Absence is absence from a BOUNDED catalog and a
  BOUNDED submission table. Both report their own truncation and a truncated
  one is a floor.
- **Exact coverage for a near-plane-crossing triangle.** The rasteriser drew a
  clipped shape; the record holds the unclipped projection. Those are listed as
  possible covers and never tested as exact ones.
- **Why** anything happened. It localises a defect to a room, a display list, a
  byte offset within it and a depth decision. The cause is still read out of the
  list and the notes.
- **Which of several coplanar depth writers wrote the value.** The record holds
  no draw order between writes at a pixel and no resolution below the depth
  tolerance, so a tie is reported as a tie.
- **That a room was not requested, or that every loaded room was,** unless the
  request list and the room table are both provably whole by the three signals
  above. Otherwise the rooms are named and the conclusion is withheld.
- **That a negative ledger row is a fact** when the table behind it is a floor.
  Those rows say what was not OBSERVED, which is a weaker and true statement.
