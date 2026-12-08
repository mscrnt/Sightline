# Win64 port status

The v0.6.0 target is a native 64-bit Windows build of the existing game. The
v0.5.0 Win32 release is the behavior baseline. A linked executable and a
headless run are development gates, not evidence that the release is ready.

## Implemented on the working branch (2026-11-29)

`tools/windows/build.ps1 -Architecture x64` builds PE32+ with the 64-bit
MinGW/SDL2 toolchain into `build/win64`. The x86 build remains available in
`build/win32`. Host pointers are preserved in the task mirror, animation
headers, audio bank, model graph, and several gameplay paths; ROM fields and
segment tokens stay 32-bit.

The setup loader decodes big-endian wire sections into native path, waypoint,
AI, name, pad, intro, credit, and prop records in a bounded stage arena. The
raw source bytes remain unchanged. The model loader decodes 512 compatible
USA ROM model files into typed native nodes, data, textures, vertices, and
image table entries. Its sidecars are bound to the runtime model headers.
The Win32 loaders retain their existing paths. `docs/doc-routing.json`
identifies the source notes used for setup and model formats.

The Win64 crash reporter records full-width addresses and native register
state. The headless runner uses isolated save and settings paths, no window,
and no audio device. It is a reachability check, not a gameplay, visual, or
audio acceptance test.

Long runs exposed two more 32-bit assumptions. The player body allocation
reserved the old 192-byte Model slot and wrote runtime data into the wider
Win64 structure; its native allocation now uses `sizeof(Model)` and
pointer-sized runtime entries. Intro camera code indexed 32-byte cartridge
swirl records directly, although the native decoder stores commands at a
larger fixed stride. It now accesses records through the bound sequence.
The original `__sgi` camera path remains separate.

Model display lists now have separate, model-owned host storage. The loader
keeps the cartridge file unchanged, expands its eight-byte packets into
16-byte native `Gfx` records in a temporary buffer, copies the used bytes to
owned storage, then replaces node links with full-width host pointers. The
temporary writer capacity is derived before writing from a conservative
64-output-record bound per source packet (the largest texture path is below
that bound), with overflow checks on the resulting size. The
weapon hand also keeps a separate native Model and pointer-width runtime
slots; its matrix link is set explicitly instead of relying on an overlap
inside the old 32-bit hand layout.

The destroyed-object vertex store now returns `Vertex *` and retains
full-width model and vertex pointers. Its arena allocations use native
`sizeof(Vertex)` and block sizes; Win64 vertices are 24 bytes, so the old
16-byte count underallocated them. Deformation copies the whole native
vertex. The gunbarrel intro also exposed a 153-record model against the
140-record preallocated spare. A free native model slot now grows its runtime
record array in the stage arena when the fixed spare is too small.
The destroyed-object deformation path had one remaining 16-byte assumption:
its height scan advanced by `sizeof(Vertex)` but stopped at
`numVertices * 16`. It now stops after `numVertices` entries. A same-source
Facility tank-room recording matches Win32 pixel for pixel in all 17 sampled
frames, including the damaged tank frames that previously differed.
`python tools/windows/verify-win64-object-damage.py` now rebuilds both Windows
architectures, reproduces that tank-room sequence, and requires 219 matching
native state ticks plus exact pixels in all 17 captures. A pre-fix paired build
fails with up to 1,237 different pixels even though its state ticks match;
this is why native state parity alone was insufficient for the defect.
The historical cartridge `make trace-verify` recipe cannot replay natively in
this Windows checkout: its recorded traces require per-level ROM images that are
absent from `build/u/direct`. Its recipe now reports the missing image by trace
name instead of exiting silently. The native damage gate does not claim to
replace that cartridge gate. The gate itself was later run from Windows against
the archived Ubuntu checkout; see "Cartridge trace gate, run from Windows
(2026-12-03)".
The title's later attract-mode demo reached a ROM-copy helper that aligned
and returned its destination through `s32`. Win64 now aligns and returns
full-width host pointers in that helper; the other demo record and write
alignment sites also preserve full-width addresses.
An AI weapon check also used a character-record byte-array overlay to read a
weapon number. That overlay reaches the correct byte on Win32 but a different
field in the wider Win64 layout. Win64 now reads the typed weapon field. A
diagnostic pointer plausibility check uses `uintptr_t` so it does not discard
the high half of a host address.

The setup guard-attribute record mixes a 16-bit field with two 8-bit fields.
The Win32 setup swapper had reversed the entire second word, moving the
grenade-probability byte away from its declared slot. The six Jungle records
carry byte 11 = 204 in the USA ROM; the swapper now changes only the 16-bit
field and preserves both bytes. Another character-action byte overlay read
the go-to-position speed from byte 45 of the 32-bit action union. Wider
waypoint pointers move that field on Win64, so the Win64 action now reads
`act_gopos.unk59` directly.

The guard movement scaler had another pointer-width assumption: it compared
an animation pointer with an address inside the cartridge table. On Win64,
animation records are decoded into separate host objects, so those comparisons
always fell through to the default scale. A guard in stage 41 consequently
advanced only about 2.29 units per tick where Win32 advanced about 5.48.
Win64 now compares against the decoded animation objects. The original Win32
comparison order, including its duplicate case, remains unchanged.
The same audit found other guard-action comparisons, animation end-frame
reads, and one explosion-animation lookup that still treated cartridge table
addresses as native animation objects. Win64 now uses decoded animation
objects for those paths; the Win32 source paths remain intact.

The windowed renderer reads native `Gfx` packets at their Win64 16-byte stride
and retains the full-width second word for pointer operands. Cartridge display
list tokens remain 32-bit. A native model list can have a low address whose
bits resemble a segment token, so the model runtime records its owned display
list range and the walker checks that provenance before decoding a segment.
The owned range is released with the model. Windows memory-region probes,
segment bases, projection addresses, and native address translation now use
`uintptr_t`; otherwise `VirtualQuery` saw only the low half of Win64 matrix
addresses. Before that correction, 57 of 259 matrix commands were unresolved
and the seeded Dam frame drew 2,817 triangles; afterward all 259 resolve and
the 3,181 triangle count matches Win32. The address-probe span also rejects
an end that would wrap `uintptr_t`.

The renderer's native vertex batches use the Win64 `Vertex` stride, and model
static display lists are decoded from cartridge packets into full-width host
records. A first-frame census across the 19 playable stage IDs found one
remaining geometry mismatch on stage 25. An object placement call passed a
four-byte `f32` local where `chraiGetCollisionBounds` writes a pointer; the
eight-byte Win64 write overwrote the next local matrix element. The caller
now uses the declared pointer and integer output types. Stage 25 now draws
the same 3,305 vertices and 1,950 triangles with identical x/y/z bounds on
both builds. Matrix buffer arithmetic in `bondview2.c` also retains the
full-width host address.

## Checks completed

- `tools/windows/test-win64-setup.ps1` passes synthetic x86/x64 checks and
  the in-memory census of all 34 compatible USA setup files. The census
  covers 6,367 props, 7,053 pads, and 613 intro commands.
- `tools/windows/test-win64-model-wire.ps1` passes x86/x64 synthetic checks
  and the 512-file model census, including 5,779 reachable nodes, 110,526
  render vertices, and 34,580 collision vertices.
- Both Windows architectures build. With seed `000000003231b8a1`, 20 stage
  IDs (9, 20, 22–30, 32–37, 39, 41, 90) survive 1,800 headless
  frames on Win64. Stages 20, 33, 37, and 90 also have surviving x86 control
  runs. Stage 37 originally exposed the truncated vertex-store pointer;
  stage 90 exposed the undersized gunbarrel model slot. Both passed after the
  fixes. Stage 37 also passes on both builds with `SL_DESTROYED_KEEP=0`,
  exercising the cartridge-sized vertex store. Other playable stages
  survived the earlier 300-frame x64 sweep.
  These are limited automated controls, not a complete campaign pass.
- A longer title/attract-mode control survived 12,000 headless frames on x64
  after the ROM-copy pointer fix; the corresponding x86 run survived 7,200.
  Stage 37 survived 3,600 frames on x64. The 20-stage 1,800-frame sweep and
  12,000-frame title control also passed after the model writer bound changed.
- Paired native state traces with the same seed and isolated settings/save
  paths show 449 of 449 exact composite ticks on the title (stage 90). On
  stage 37, a Win64 weapon-number overlay caused 40 extra random draws during
  initialization. After correcting that overlay and the mixed-field setup
  swap, the next mismatch was at tick 725: the Win64 guard selected walking
  rather than running because byte 45 no longer referred to the go-to-position
  speed. After the typed-field correction, all 1,799 paired Jungle ticks in
  a 3,600-frame headless run agree on frame counter, player, props, guard
  entities, and composite state hashes. This proves that bounded scenario's
  Win32/Win64 parity, not cartridge parity or live gameplay acceptance.
- A paired 1,800-frame matrix with the same seed records 899 of 899 exact
  native state ticks on stages 9, 20, 26, 33, and 90. Stage 41 initially
  diverged when the animation scaler failed to identify a running guard;
  after the decoded-pointer correction it also records 899 of 899 exact
  ticks. Clean, diagnostic-free rebuilds retain 899 of 899 exact ticks on
  stage 41 and 1,799 of 1,799 on stage 37. These checks do not assert audio,
  rendering, or cartridge parity.
- After the wider guard-action animation audit, clean Win32 and Win64
  builds survive 1,800 headless frames in each of 20 stage IDs (9, 20,
  22–30, 32–37, 39, 41, 90). Their native state logs agree on every
  recorded frame and entity: 899 of 899 ticks per stage, except the longer
  3,600-frame stage 37 run, which agrees on 1,799 of 1,799 ticks. The
  scripts still do not exercise live input, visual output, or audio output.
  `python tools/windows/verify-win64-parity.py` repeats the 20-stage pair,
  checks complete tick counts and exact records, and saves binary hashes and
  evidence paths in an ignored JSON report under `build/win64/`. The latest
  paired report after the renderer address changes is
  `build/win64/parity-b39a627c9351.json`; this clean-build rerun includes
  the stage 25 object placement fix.
- A windowed Dam first-frame check (`verify-win64-render-start.py`) passed
  20 independent Win64 process starts, including starts where native model
  lists landed in the low address range that resembles segmented addresses.
  Each had nonzero geometry, zero rejected vertices and unknown opcodes, and
  no display-list guard stop. Its latest report is
  `build/win64/render-start-a7e96791/report.json`.
- A seeded 640x480 screenshot comparison runs without image libraries
  (`verify-win64-render-parity.py`). Dam initially differed at 15,927 of
  307,200 pixels (`build/win64/render-parity-3a3cf1a4/`); after the display-list
  fixes below, its captured frame has zero differing pixels
  (`build/win64/render-parity-52f6d6ce/report.json`). The same check reports
  zero changed pixels at seeded frames for stages 25, 37, and 41
  (`render-parity-9425f679`, `render-parity-14880477`, and
  `render-parity-b7bc86ac` under `build/win64/`). These are bounded captures,
  not full-stage visual checks.
- `python tools/windows/verify-win64-render-geometry.py` runs an isolated
  first-windowed-frame process on both builds for each of the 19 playable
  stage IDs. All 19 agree on display-list command count, vertex count,
  triangle count, and x/y/z bounds, with no rejected vertices, unknown
  commands, or display-list guard stops. The command-count check catches
  dropped setup commands even when geometry matches. Stage 25 matches after
  the collision-bounds output fix. The latest report is
  `build/win64/geometry-parity-14f0f7ec1d5f.json`. This is first-frame
  reachability and coarse geometry parity, not pixel or cartridge parity.
- The automated save and reopen route now passes on both Windows builds. It
  enters stage 35, saves, exits, starts again, and finds the same five valid
  save folders (`32, 128, 224, 320, 416`). The Win64 run initially exposed
  several pointer-width failures: a missing pointer-return declaration for
  `fileGetSaveForFoldernum`, a watch model stored in the old player overlay,
  undersized temporary models and runtime slots in watch/weapon rendering,
  byte-offset indexing of weapon switch pointers, and a group animation
  function that cast its parent node and matrix through `s32`. Those paths now
  use typed pointers and native-sized storage. The test checks persistence on
  one automated mission route; it does not prove every save transition.
- After those fixes, clean Win32 and Win64 builds retain exact state parity
  across the 20-stage bounded matrix: 899 ticks for each stage except Jungle,
  which matches for 1,799 ticks. The latest report is
  `build/win64/parity-2dffd5adcd49.json`. A fresh first-frame geometry pass
  matches on all 19 playable stages (`geometry-parity-3ac197793c34.json`).
- Extending every stage to 3,600 pumped frames exposed a head-animation
  transition that the shorter run missed. The original player layout embeds
  the head model: `field_5C0` aliases its current animation frame, and
  `animFlipFlag` aliases its flip byte. Win64 stores the model separately, so
  the transition now reads the frame through `modelGetAnimFrame` and keeps
  the model flip byte synchronized when the callback toggles the player flag.
  With these fixes, all 20 paired stages agree on every native state record
  for 1,799 ticks each. The diagnostic-free rebuild also passed this matrix
  (`build/win64/parity-d97f44ecd344.json`), all 19 first-frame geometry
  comparisons (`build/win64/geometry-parity-defdd08022b0.json`), and the
  Win64 save/reopen route (`build/win64/save-reopen-final/`). This remains
  bounded Win32/Win64 state parity, not cartridge or live-play acceptance.
- The first fixed-seed Win64 audio comparison exposed an SFX indexing bug.
  The legacy Win32 instrument overlay starts its sound array four bytes
  before the real array, so its one-based SFX ID selects a zero-based slot.
  On Win64, pointer alignment erased that offset and selected the following
  sound. `sndPlaySfx` now uses the real instrument layout and subtracts one
  from the SFX ID on both builds. Stage 33's 1,800-frame raw PCM and audio
  command counts then matched. The scheduler's notification cadence also reads the
  typed field written by `osScAddClient`, replacing a hardcoded 32-bit word
  offset that read half a pointer on Win64. `verify-win64-parity.py --audio`
  passed all
  20 bounded stage routes, including 3,600 frames for Jungle, with exact
  native state and byte-identical raw PCM
  (`build/win64/parity-584930e6f7b6.json`). The audio interpreter still
  reports unaccepted ADPCM and resampler behavior. This is Win32/Win64
  parity evidence, not cartridge accuracy or audible output acceptance.
  Isolated diagnostic builds also report `notifyWord=1` on both architectures,
  with 30 of 30 qualifying retraces enqueued, 30 of 30 other retraces silent,
  and zero cadence violations in the 120-frame stage 33 route
  (`build/diag/audio-x86/smoke-sched-typed-flag/` and
  `build/diag/audio-x64/smoke-sched-typed-flag/`).
- The isolated Win64 save/reopen route still passes after the audio and
  scheduler changes, preserving the same five valid folders across two
  launches (`build/win64/save-reopen-audio-fixed/`).
- A bounded Win64 windowed stage 33 run opened the real SDL audio device at
  22,050 Hz stereo, submitted 261,760 bytes over 89 buffers, and exited
  cleanly. At the final report, 7,808 bytes remained queued, showing the
  device had consumed the rest. The queue measured 0.100 s after one second
  and 0.112 s after two seconds. Evidence is under
  `build/win64/audio-device-09b2cefc/`. This checks device open and drain,
  not sound quality or the complete campaign audio path.
- A 3,600-frame stage 33 (Dam) replay, inadvertently paired with the Facility
  controller stream, exposed two paths missed by the neutral stage matrix.
  This was a valid same-input Win32/Win64 comparison but not a Facility replay.
  At frame 1,520, the 64-bit background ray walker read 32-bit command words
  out of the 16-byte host `Gfx` record, missed a wall, and put a bullet effect
  far outside the level. It now reads each command field and texture pointer
  at its native width. Separately, fixed byte offsets into the player's hand
  structure put an ejected casing at an impossible position on Win64, so its
  floor-impact sound never played. The casing code now reads the named hand
  matrices and their translation fields; Win32's offsets were measured to
  agree with those fields. The 32-bit PCM hash was unchanged by both fixes.
  The harness now checks each input stream's `.spec` level against the direct
  boot stage, so it rejects that mistaken pairing. Correctly paired Dam
  (stage 33) and Facility (stage 34) 3,600-frame replays pass 1,799 state
  ticks and byte-identical PCM (`build/win64/parity-472811aaf5ac.json` and
  `build/win64/parity-56d7abe78b88.json`). These are recorded-input parity
  checks, not live controls, cartridge traces, or audible-quality tests.
- The Control (stage 23) recorded-input replay found another 64-bit vertex
  stride error in the background ray walker. Its room vertices are packed
  16-byte records, while the native `Vertex` structure is 24 bytes on Win64.
  The triangle loops now advance through the packed records by byte stride;
  the correctly paired 3,600-frame Control replay passes state and PCM parity
  (`build/win64/parity-78940f260e81.json`).
- The correctly paired Egypt (stage 32) replay then found an audio mismatch
  in its final two audio tasks. Both builds agreed on native state, but a
  guard's ricochet played at a different volume because the Win64 guard aim
  read four animation fields by Win32 byte position after a pointer field.
  `chrlvUpdateAimendbackShoulders` now reads the named aim limits and arm
  fractions. The 3,600-frame Egypt replay passes all 1,799 state ticks and
  byte-identical 2,642,944-byte PCM; the Win32 PCM hash did not change
  (`build/win64/parity-43cf72d8667e.json`). The 20-stage neutral state/PCM
  matrix passes after the same fix (`build/win64/parity-5f05581a7595.json`).
- The Caverns (stage 39) recorded replay exposed a character collision test
  reading `ChrRecord.chrflags` through an `ObjectRecord.model` alias. Those
  fields overlap in the 32-bit layout but not in the 64-bit layout. The test
  now reads the typed character flag for character and viewer props. The
  remaining PCM mismatch came from `field_A48`, a second gun sound handle
  declared as `s32`: the 8-byte Win64 pointer write overwrote the adjacent
  `field_A4C` sound timer, causing extra gun sound events. Declaring the slot
  as `ALSoundState *` preserves its Win32 layout and fixes its Win64 width.
  The 3,600-frame recorded replay now matches all 1,799 state ticks and all
  2,642,944 PCM bytes; the Win32 PCM hash is unchanged
  (`build/win64/parity-0bd2983c7d4f.json`).
- The Frigate (stage 26) recorded replay first diverged at frame 804 on one
  door's `PROPFLAG_ONSCREEN`. The camera angle difference began when the watch
  animation entered: Win32's `pause_watch_related_adjust` overlays the watch
  model's `animframe1`, while Win64 stores the watch model separately and left
  that legacy field at zero. Five readers now use the named watch model frame.
  The 3,600-frame replay matches all 1,799 state ticks and byte-identical PCM
  after this correction (`build/win64/parity-95c48c04b289.json`). The
  20-stage neutral state/PCM matrix also passes after both corrections
  (`build/win64/parity-31631ff8705c.json`). The Archives (stage 24)
  recorded input changes the frame schedule during its exit and logo sequence:
  both builds capture 1,798 consecutive ticks in 3,600 pumped frames, while
  a neutral run captures 1,799. The verifier now accepts an explicit
  `--expected-ticks` value for recorded streams and keeps that expected count
  in its evidence; this replay must use `--expected-ticks 1798`. It still
  requires equal state and PCM on both architectures
  (`build/win64/parity-02dce6a656d6.json`).

The Frigate windowed renderer exposed a separate Win64 display-list word-order
ambiguity. A native 16-byte command's pointer bytes resembled a swapped
two-command list ending in `B8`; the decoder's end bonus made it stop before
the first room. The bonus now requires a run of at least three commands.
Caverns revealed a third packet layout: its already-decoded bank list retains
eight-byte host-order commands, which the Win64 walker had read as 16-byte
commands, dropping seven texture setup packets. The decoder now scores all
three layouts and reads this list at its actual width. The Caverns water still
moved differently: `sub_GAME_7F092E50` updated command 4 through `u32[8]`,
which addresses command 2 on Win64 and overwrote its tile-size word. The
update now names command 4's `w0` directly. The former Win32 Caverns capture
hash is unchanged. After the fix, all 189,108 Caverns texture-command trace
entries have the same fields after normalizing host addresses, and the final
Win32/Win64 Caverns, Frigate, and Dam 640x480
captures are pixel identical (`build/win64/render-parity-f6cdae0e/report.json`,
`build/win64/render-parity-69498556/report.json`, and
`build/win64/render-parity-52f6d6ce/report.json`). All 19 playable stage
first-frame command and geometry comparisons pass
(`build/win64/geometry-parity-14f0f7ec1d5f.json`); the 20-stage neutral
state and PCM comparison also passes (`build/win64/parity-a4bfd57671ca.json`).
These captures cover bounded seeded moments, not the full campaign.

## Player playthrough follow-up (2026-11-30)

The isolated player recording at `build/diag/user-playthrough-20261130`
contains 22,576 VI input records and a zero-byte crash report. The recording
ended normally. The player's screenshot showed a flat blue pause/watch screen
with no hand or watch model; they also reported that ladders could not be
climbed and that sound arrived a few frames late. This is a bounded report,
not a completed campaign validation.

The watch model was present but its first four rendered matrices became zero
on Win64. The renderer read `watch_scale_destination`, a legacy player field
that aliases the watch `Model.scale` only in the 32-bit layout. Win64 stores
that model separately. Reading the model's own scale restores the matrices.
The cuff switch table also needs pointer-sized indexing, and the watch
background allocation needs room for native `Gfx` records. The recorded
Frigate watch replay now has eight pixel-identical Win32/Win64 captures under
`build/win64/watch-parity-9665ee74`; the repeatable guard is
`tools/windows/verify-win64-watch-parity.py`. Frigate native state and raw
PCM also match on the bounded 899-tick replay.

The ladder query previously used a 32-bit linked-tile pointer expression and
an overlapping callback record whose pointer field widened on Win64. The
linked offset is now applied in byte units to the host tile pointer, and the
two special-tile flags have separate native storage. Its callback signature
now matches the traversal function. The 27 compatible ROM clipping files
pass the bounded wire scan (94 region offsets, 34,111 tiles). The 20-stage
neutral state and raw PCM comparison also passes after these changes
(`build/win64/parity-ff8e91c02263.json`). A replay of the player's full
recorded input from the current save agrees for the first 526 native state
ticks, then diverges at the first level transition; the original starting
save was not retained. It cannot validate the later ladder encounter. A live
climb through a ladder is still required before calling the movement defect
fixed.

An isolated 640x480 audio-device replay measured a queued duration of about
0.19–0.23 s on Win64 and 0.11–0.16 s on Win32. A later live recording showed
that instantaneous music-stop retraces accumulated additional queued audio,
and host playback used the requested 22050 Hz instead of the achieved 22047 Hz
DAC rate. Both paths were corrected. The player reports the delay is gone; the
new eight-minute live run stayed between 0.033 and 0.155 s queued. The player
also confirmed Paintball Mode was off when colored impacts appeared, so the
cheat alone does not explain that visual defect.

`make trace-verify` was attempted on Windows. Adding Git's Unix tools to the
child process path lets its base-ROM preflight pass, but the trace recipe then
exits at the per-level ROM selection without running a comparison. The
matching-ROM and Unix emulator dependencies below still apply. The bounded Win32/Win64
state, PCM, watch-image, and ROM wire checks are useful evidence but do not
replace that required gate. The gate was run on 2026-12-03 through the archived
Ubuntu environment instead; see the next section.

## Cartridge trace gate, run from Windows (2026-12-03)

The cartridge trace gate was run from this Windows checkout through
`tools/windows/trace-verify-wsl.ps1`. That script captures each recorded trace
inside the archived Ubuntu checkout (`/mnt/projects/sightline`), with the
`parallel_n64_libretro.so` core and the per-level ROM images the baselines were
recorded on, then diffs each capture against the unchanged baseline in
`tools/trace/traces`. It is the environment the baselines name, not a
substitute: no ROM was swapped and no baseline was rebaselined or altered.

- **Full run:** `build/diag/codex-trace-gate-r077-all/report.json`, SHA-256
  `2b2949ff66c650d8d881e540802d4e3ddd9c305e71c7c7964fe3860e47cfda52`.
  - HEAD `b3018377095f94cc90ebee877fe33478cf270a24`, state schema 13, core
    SHA-1 `ae85301abbd4f1bdf926edc8cd7faff638803afa`, host environment, 300 s
    per-capture cap.
  - 124 selected: 122 IDENTICAL and 2 TIMEOUT (`aztec-sweep-007agent`,
    `caverns-sweep-007agent`, both stopped at the cap while still capturing).
  - The run's own result is FAIL.
- **Targeted rerun of the two TIMEOUTs:**
  `build/diag/codex-trace-gate-r092-timeouts/report.json`, SHA-256
  `3416f7d553ccf43b457ba1a1a8e95d44eda0598eedbcad1232710decaead206e`.
  - Same HEAD, schema, core and environment, with a 900 s cap.
  - `aztec-sweep-007agent` IDENTICAL in 298.1 s and
    `caverns-sweep-007agent` IDENTICAL in 314 s; result PASS, 2 of 2.
- **Combined verdict:**
  `python -I -B tools/windows/tracegatemerge.py <full run report> <targeted rerun report>`
  exits 0 with `after: IDENTICAL 124` and `VERDICT: PASS`.
  - That tool replaces a TIMEOUT row only with an IDENTICAL row of the same
    HEAD, schema, core, environment and baseline provenance.
  - This is a combined gate verdict. It is not a claim that the single full run
    passed.
  - It says nothing about the matching build, live play or the remaining
    release gates below.

## Remaining release gates

The new windowed controls prove bounded first-frame geometry across the
playable stages. They do not exercise real input or establish full visual
fidelity across the campaign and presentation modes. The model display-list
writer's largest branch emits at most 47 native `Gfx` records per input packet:
one pipe sync, one texture command, two nine-command texture loads, one tile
sync, four tile-definition commands, seven LODs of three commands each, and
one optional water command. The model loader reserves 64 records per packet.
The writer was later run over the USA ROM's 512 model files on x86 and x64:
the largest expansion of any real packet is 25 records, and DETAIL and LOD
packets, the source of the 47-record branch, never occur in those models
(single-player release evidence below). That measures one ROM's model corpus,
not the rasterised frames, other compatible images, or caller-provided model
buffers.

Audit remaining pointer and
wire domains, including graphics
packets, audio command buffers, and diagnostics.

The cartridge trace gate has a combined PASS from 2026-12-03 (the section
above). `make trace-verify` itself still cannot run natively on this Windows
host, for the reasons below, measured 2026-12-02 against the 124 recorded traces
in `tools/trace/traces` (all state schema 13, all with an input stream). The
2026-12-03 run met them by capturing inside the archived Ubuntu checkout rather
than on the host:

- Its recipe needs `make` and a POSIX shell. `make` is not on the PATH here.
  The interpreter default `.venv/bin/python3` is overridable, and `xvfb-run`
  is used only when `DISPLAY` is empty.
- ROM images: each trace names the SHA-1 of the image it was recorded on, and
  `trace.py rom-for` accepts only an exact match from `build/u/direct` or the
  matching build. `build/u/direct` is empty, and 0 of the 124 traces were
  recorded on `build/u/ge007.u.z64`, which is the base ROM
  (abe01e4aeb033b6c0836819f549c791b26cfde83). So the first step fails on every
  trace (MISSING EXACT TRACE ROM). Building per-level images needs `make`, the
  IDO-recompiled toolchain and a MIPS linker, none of which is present.
- Emulator core: all 124 fingerprints read
  `libretro core=parallel_n64_libretro.so sha1=ae85301abbd4 sampling=retro_run env=host`,
  a Linux core. The Windows harness loads `parallel_n64_libretro.dll`
  (sha1 c1c03b9fdff1), so 0 of 124 match. `Trace.comparable_with`
  (`tools/trace/sltrace/traceio.py`) refuses such a comparison by design.

Do not substitute a different ROM or rebaseline the traces. Running the gate
needs either the environment the baselines were recorded in, meaning the `.so`
core, `make`, the toolchain and the per-level images, or a separately reviewed
Windows baseline. `tools/windows/trace-verify-wsl.ps1` uses the first, the
archived recording environment. A Windows baseline would first have to establish
that the `.dll` core reproduces the `.so` hashes, and it would have to be built
on the exact images. Native Win64 replay checks are a different gate and do not
substitute for this one. The trace gate covers recorded cartridge behaviour, not
the matching build (not run in this checkout) or the native build's live play.
Complete live campaign,
controls, audio-device, presentation-mode, installer, portable-package, and
updater validation before proposing a release.

An unsigned local Win64 package with the display-list and water fixes is staged
at `build/win64-preview-water-20261129/stage/Sightline-v0.6.0-win64` and passes
package validation, including the ROM-derived excerpt scan. An unsigned
portable preview ZIP is at
`build/portable-preview-win64/Sightline-v0.6.0-preview-win64-portable.zip`;
the isolated portable launcher process test passes for ROM routing, player
data paths, and hidden console. An earlier installer preview was built from
the previous package and needs rebuilding after the current fixes. These
checks do not establish installer installation, live gameplay, audio device
output, or release acceptance.

The watch and ladder changes have a separate unsigned local package at
`build/diag/v060-watch-ladder-preview-20261130/stage/Sightline-v0.6.0-win64`.
Package validation passed, including the ROM-derived excerpt and PE import
checks. Its portable ZIP is
`build/diag/v060-watch-ladder-portable-20261130/Sightline-v0.6.0-preview-win64-portable.zip`
(SHA-256 `4902AF71AFF47CD2F9D64E5FA26FBFE0C48C07B50556C882BC7AF70F43A4262F`).
This is an isolated test preview, not a signed or published v0.6.0 release.

### Single-player Win64 release evidence (2026-12-04)

These checks ran on HEAD `5a0b1232` plus uncommitted entries. The r155-r158
rows below ran with five: the portrait repair, its test, this document, and
the model-wire test step. The r164-r167 rows add the two native `image.c`
repairs and their tests, ten entries in all. Each row has an ignored manifest
under `build/diag/`.

Two kinds of evidence appear here and are kept apart:
- **ROM-gated tests** read the user's ROM and drive real game objects (or a
  real decode path) in a test harness: the model census, the writer corpus,
  `test-texture-scratch`, `test-zlib-pool-fit`. They show what one function
  or loader does with real data. They are not play.
- **Headless runs** boot real stages with no window or input: parity and the
  seeded occupancy and light-fixture runs. They cover the first few hundred
  to few thousand frames of a direct boot, not a mission.

No row below is a live play of the integrated build.

- **Model display lists: census** (`v060-model-corpus-r155/manifest.md`).
  `tools/windows/test-win64-model-wire.ps1` passes on x86 and x64. Its USA ROM
  census covers 512 model files, 3,470 switches and 5,779 nodes. The census
  checks the node graph, switches and vertex spans; it does not run the
  display-list writer. A step added to the same script runs the real
  `texLoadFromGdl` on a maximal synthetic texture packet
  (`tools/windows/test-texgdl-bound.c`). The packet expands to 40 records on
  both architectures, within the source-counted bound of 47 and the 64 records
  the loader reserves per packet. A copy of `tex.c` that adds records fails at
  48.
- **Model display lists: writer corpus** (`v060-model-writer-corpus-r164/manifest.md`).
  A harness compiled from the current tree loads each of the USA ROM's 512
  model files through the game's own load, bind and writer path, on x86 and
  x64. Both measure 2,302 writer calls over 58,279 source packets; the largest
  per-packet expansion is 25 records against the 64 reserved, and no write
  leaves its destination. DETAIL and LOD packets never occur, so the
  47-record branch is not reached by this data. The debug-only detail-edit
  path was not exercised. This is a harness run, not a rendered frame.
- **Texture 0x9C0 decode scratch** (`v060-texture-stack-overrun-r165/manifest.md`).
  Of the USA ROM's 2,698 textures, decoded through the game's `texLoad` on both
  architectures, only texture 0x9C0 (2496) overruns `texInflateNonZlib`'s
  8 KiB stack scratch, writing 16 KiB. Its only reference is prop model 318,
  which no setup, BG room or code path found loads. Natively the scratch is
  sized to the bound any image header allows (65,820 bytes); the cartridge
  view keeps the original. `tools/windows/test-texture-scratch.ps1` faults on
  the previous objects and passes on the repaired ones, x86 and x64.
- **zlib texture-pool fit** (`v060-zlib-pool-guard-r166/manifest.md`).
  `texLoad` admits a zlib texture with 2,600 free bytes, but 16 tape textures
  (386-393, 1401-1408) need up to 2,728 with their record, and with free
  space in between the decode overwrote older texture records. Seeded headless
  runs of all 20 campaign stages, x86 and x64, never reached that window, and
  the lowest free space seen was 52,208 bytes. Natively,
  `sl_texInflateZlibFitted` decodes in place when the bound fits; otherwise it
  stages the decode and either copies back a result that fits or takes Rare's
  no-room path. `tools/windows/test-zlib-pool-fit.ps1` covers every free size
  across the window in the Bunker 2 stage-pool and hand-pool sizes: the
  previous objects fail, the repaired ones pass with identical x86 and x64
  digests. Texture loads logged in 40 seeded headless runs are
  byte-identical before and after.
- **Model light-fixture range** (`v060-lightfixture-r167/manifest.md`). On
  x64 a light-fixture entry opened during a model load keeps a range into the
  freed native display-list block. Its only reader, `lightFixtureBreak`,
  dereferences the range only when a background hit command falls inside it,
  and every such command lies in a room list in the game heap, a separate
  `VirtualAlloc` reservation. Headless seeded runs of Archives, Surface,
  Surface 2, Dam and Facility found no overlap at any room load. The entry is
  inert under the current allocator layout. No production code changed; a
  future native change that put room lists or hit commands in CRT-heap memory
  would invalidate this.
- **Unsigned preview from the dirty tree** (`v060-win64-preview-r156/manifest.md`).
  - `package-release.ps1 -Preview -Architecture x64` staged the package;
    `VERSION.txt` marks it as a local preview with five uncommitted entries.
  - A separate `validate-package.ps1` run passed: the ROM-derived excerpt scan,
    every image x64, and the import walk.
  - An unsigned portable preview and an unsigned installer preview were built
    from it, with the launchers and the XBLA toolkit rebuilt from the current
    sources.
  - The release fixture tests passed: architecture 21 with 1 skip, which needs
    a signed x64 sample; checksums 25.
  - None of these files is signed or carries a release asset name.
- **Offline native regression** (`v060-win64-regression-r157/manifest.md`).
  - 19 tracked test scripts in 35 x86 and x64 runs: every exit 0 and no
    failed check. The only skips are three in `test-monitor-image.ps1` on x86,
    which cannot place an arena above 4 GB.
  - `check_layering.py`: 282 violations, equal to the baseline.
  - From the trace-gate HEAD `b3018377` to the working tree, all 314
    cartridge-side C files are identical in the preprocessed cartridge view.
    A mutated control tree reports 313 of 314. This compares preprocessor
    output; it is not a MIPS compile or a trace replay.
- **Native parity** (`v060-win64-parity-r158/manifest.md`).
  `tools/windows/verify-win64-parity.py --audio` ran on the preview's x86 and
  x64 game binaries over the 21 default headless stages: 21 of 21 have equal
  state traces at the expected tick counts and byte-identical PCM. This is
  bounded headless parity, not live input, video or an audio device.

- **Checkpoint on the ten-entry tree** (`v060-checkpoint-r168/manifest.md`).
  - x86 and x64 builds are current with the source.
  - 22 test scripts in 40 runs exit 0 with no failed check, including
    `test-portrait-vertex`, `test-win64-model-wire`, `test-texture-scratch`
    (with `-Corpus`) and `test-zlib-pool-fit`. The only skips are the three
    x86 `test-monitor-image` cases that need an arena above 4 GB.
  - `verify-win64-parity.py --audio`: 21 of 21 stages.
  - `check_layering.py`: 282, equal to the baseline.
  - The cartridge view from `b3018377`: 314 of 314 identical; a mutated
    control gives 313.
  - Release fixture tests: architecture 21 with 1 skip, checksums 25.

The r156 preview, r157 regression and r158 parity rows predate the two
`image.c` repairs.

**Still open.**
- No full playtest of the final integrated build is recorded, and no
  acceptance play of any preview from this list.
- Texture 2537 is the one non-zlib texture larger than its 0x10CC admission
  guard. No model in the corpus and no BG room in the 28-level walk references
  it, and it is unchanged.
- The archived cartridge trace run replays recorded ROM images; it does not
  compile this tree, so it is no evidence for these native changes.
- Not done in these rows: the clean committed package (done 2026-12-05, next
  section), signing, the in-place v0.5.0 upgrade, and the live audio-device,
  video and presentation-mode checks.
- Out of scope here: multiplayer, the history-dependent missing room geometry,
  replay, and the Unreal work.
- None of this shows that every pointer-width domain is converted or that the
  build is ready to release.

### Release-stage evidence from clean commits (2026-12-05)

Each row ran on a clean `sightline/v0.6-win64` tree (0 status entries) unless
it says otherwise, and has an ignored manifest under `build/diag/`. Nothing
here is signed, and none of it is the v0.5.0 upgrade test.

- **Installed preview under a unique test identity** (`r175/manifest.md`).
  - Built from `67c02720` plus the uncommitted test-identity change (later
    committed as `09df12c6`), before the launcher presets. The payload is the
    validated r173 stage.
  - `build-installer-preview.ps1 -TestIdentity 76b30ce6` gives an unsigned
    x64 installer with its own AppId, install folder,
    `%LOCALAPPDATA%\sightline-test-76b30ce6` and
    `HKCU\Software\SightlineTest-76b30ce6`. The script refuses a test identity
    with `-Release` or any signing input (`build-installer-preview.ps1:43-46`).
  - `test-installer-test-identity.ps1`: 37 checks pass, and 10 of 10 mutants
    are killed.
  - Silent install exited 0, and `verify-install.txt` reports 0 failures over
    2,305 installed files. A settings, save and Dam smoke followed; its
    launcher-started and direct shots are byte-identical pairs. The silent
    uninstall removed the install; the test player data and key were left in
    place.
  - It exercises neither the production AppId nor a signature.
- **Launcher presets** (`r176/manifest.md`; run on the uncommitted change
  over `09df12c6`, then committed as `dc435be9`).
  - `test-launcher-options.ps1` passes all four variants on x64 and x86:
    481,360 checks for the installed variants and 466,683 for the portable
    ones.
  - 10 of 10 mutants are killed.
- **Portable play copy with the presets** (`r177/manifest.md`, from
  `dc435be9`).
  - The unsigned portable preview ZIP is `d896390a…2793`, with launcher
    `ff8e14e6…1522` and game `69a8a3dd…c8c8`. Its images are x64 and
    NotSigned.
  - 23 launches of the packaged launcher in a separate test copy checked each
    tier, Custom, Save, Cancel and reopen against `config.ini`.
  - A Dam boot through PLAY gave shots byte-identical to a direct boot with
    the same settings. A `presentation=0` control differed.
  - `r177/play/` is a copy for play whose `player-data\assets` links the
    repository's texture and world-asset packs by directory junction. It is a
    portable copy, not an install.
- **Clean release-mode stage** (`r178/manifest.md`, from `dc435be9`).
  - A fresh 308-object compile and the incremental build give byte-identical
    stripped game images.
  - `package-release.ps1 -Architecture x64` without `-Preview` gives
    `Sightline-v0.6.0-win64.zip` (`e58ffa1d…434a`). Its `VERSION.txt` reads
    `package-mode release candidate` and `canonical-commit dc435be9…`.
  - `validate-package.ps1` passes on the stage and on the ZIP. Every image is
    x64 and NotSigned, and no ROM, save, player data or pack is included.
  - The stage equals r177's except `VERSION.txt` (mode, preview-only
    source-state line, date, game hash row) and the game's PE TimeDateStamp
    and CheckSum, which `strip` sets to its own run time.
  - Gates: release architecture 21 passed with 1 skip (a signed x64 sample),
    checksums 25 of 25, launcher options x64 466,683 checks with 0 failed.
  - The production launchers (`build\launcher-win64`,
    `build\launcher-portable-win64`) were rebuilt at `dc435be9`. They are x64
    and unsigned and carry only the production identity; `--verify-rom`
    returns 0, 12, 13 and 11 for a compatible, short, wrong and missing file.
  - `test-installer-romplace.ps1` with the rebuilt production launcher:
    14 checks, 0 failed, and the ROM was only read
    (`r178/romplace-review.log`).
- **This machine's profile** (`r178/prereq-metadata.txt`).
  - No production Sightline is installed: there is no
    `{740259D3-20B6-4BB2-AE8C-424065E63AE5}_is1` uninstall key in HKCU, HKLM
    or WOW6432Node, and `%LOCALAPPDATA%\Programs\Sightline` is absent. The
    only installed copy is an older Sightline Preview (0.4.1-preview) under
    the preview AppId.
  - The production player data does exist: `%LOCALAPPDATA%\sightline` holds
    `config.ini` and `eeprom.bin`, and `HKCU\Software\Sightline` holds launcher
    values. A production-AppId install or upgrade test here would read and
    write them.
  - The local copies of the published v0.5.0 `setup.exe` (`11279a82…c7b4`)
    carry a valid, timestamped signature.
  - No Windows Sandbox, VirtualBox, VMware or 32-bit Windows was found.

No complete player test of a `dc435be9` build is recorded.

### Isolated install, portable and wizard checks (2026-12-05)

Each row ran on a clean `sightline/v0.6-win64` tree and has an ignored
manifest under `build/diag/`. Nothing here is signed or uses the production
AppId. Three kinds of evidence are kept apart:
- **Automated rendering:** a script starts the real game, through the launcher
  or directly, runs it with scripted input to a bounded Dam frame, then
  compares and measures the shots.
- **UI automation:** the launcher or the installer wizard is driven by window
  messages, and its controls are read back.
- **Owner play:** none of these rows.

- **Three presentations in an isolated install, model root pinned**
  (`r180/manifest.md`, `408daf0f`).
  - Test identity `d27fa3a5`. After a silent install, `verify-install.txt`
    reports 0 failures.
  - Automated rendering: Original, Community HD and XBLA each rendered Dam
    frames 500 and 800 through the installed launcher. Between modes,
    80.2-91.5% of pixels differ (`run/step-final.log`).
  - The smoke set `SL_ASSET_OVERRIDE_DIR` to the test data folder itself
    (`r180/smoke.ps1:71`), so it measured nothing about the launcher's default
    model root.
  - Read from source during that round: no isolated launcher set the
    variable, so an isolated copy would fall back to the production
    `%LOCALAPPDATA%\sightline\assets` model overrides.
- **Default model root in isolated launchers** (commit `50807a29`,
  `docs/asset-overrides.md`, logs in `r181/logs/`).
  - Applies to the installed preview, test-identity and portable launchers.
    `prepare_asset_override_dir` (`tools/windows/launcher/sightline_launcher.c:286`,
    called at `:319`) sets `SL_ASSET_OVERRIDE_DIR=<data>\assets` when the
    variable is unset or empty. It keeps an inherited value, and refuses a
    value longer than 510 ANSI bytes.
  - `test-asset-override-isolation.ps1` runs against a decoy LOCALAPPDATA:
    - before the fix, 24 checks fail and the decoy model loads
      (`isolation-x64-HEAD.log`);
    - with the fix, 40 of 40 pass on x64 and on x86 (`isolation-x64-fixed.log`,
      `isolation-x86-fixed.log`).
  - The test uses a stand-in game that links the game's own override code. It
    is not the real game.
- **The corrected default in the real game** (`r182/manifest.md`, `50807a29`).
  Automated rendering of two copies, both started with no inherited variable:
  the installed identity `b69e1b96`, and an extraction of the portable ZIP
  `81a7addc…0fce`.
  - The run environment reads `SL_ASSET_OVERRIDE_DIR=<copy data>\assets`.
  - The Community HD Dam frames equal the direct boot and r180's: 0 of
    691,200 pixels differ.
  - An intro run loaded the boot-logo models from the copy's packaged
    `data\asset-overrides`. A model placed in `<data>\assets\boot` loaded from
    there instead.
  - The production boot models' last-access times did not move. An in-situ
    control on the copy's own files moved exactly on the files the game
    loaded.
  - The portable ZIP has 23 entries, all x64 and NotSigned. It holds no ROM,
    save, config, player data or pack (`r182/verify-portable.txt`).
- **Interactive installer wizard** (`r183/manifest.md`, `50807a29`). UI
  automation, then automated rendering. Identity `9451ad84`, installer
  `41028882…b4f9`, run without `/SILENT`.
  - Observed in the wizard:
    - the page order;
    - every game-file and XBLA-archive validation message, using self-made
      fixtures;
    - Back keeping the chosen path;
    - the Move confirmation (answered No);
    - the first-run options;
    - Cancel: "Exit Setup?", exit code 2, nothing created.
  - One install, with "Use the game file in its current location", Widescreen
    and Sprint:
    - `config.ini` holds exactly those choices, `RomPath` names the chosen
      file, and `CheckUpdates=0`;
    - `verify-install.txt` reports 0 failures over 2,305 files.
  - The installed launcher, started with no `SL_ROM`, used the stored path.
    The game loaded that config and rendered Original Dam at 1280x720.
  - Not exercised:
    - the Community HD download and XBLA source-archive conversion
      (`tools/windows/installer/sightline.iss:208`, `:212`);
    - ROM Copy and Move placement (`:191-192`);
    - the Browse dialogs and a non-default folder;
    - an install over an existing one;
    - the uninstall screens (the uninstall was silent).
- **Owner play copy** (`r184/manifest.md`).
  - A fresh extraction of the r182 ZIP, checked file by file against it, with
    canonical commit `50807a29`. Its launcher is
    `build/diag/r184/play/Sightline-v0.6.0-preview-win64-portable/Sightline.exe`.
  - `player-data` holds only `assets\texpacks` and `assets\worldassets`,
    directory junctions to the repository's pack folders.
  - The playtest card is `build/diag/r184/PLAYTEST.md`.
  - It has not been played.

## Caverns completion crash and live check (2026-11-30)

The player's previous portable preview crashed on the mission-end menu path
while `load_walletbond` called `bgApplyDynamicCCRMLUT`. The private dump recorded
an access violation at `0x4c4d0008`. Its wallet record had `Primary =
0x52f952e0`, a valid expanded Win64 `Gfx` list ending with `G_ENDDL`, but the
legacy `BaseAddr + (Primary & 0xffffff)` calculation produced `0x4c475d18`.
That unrelated region contained zeros, so the LUT scan ran off its end.
`load_walletbond` now passes the expanded pointer directly on Win64 and retains
the original arithmetic on Win32/N64.

The isolated build `build/diag/v060-fix-caverns-audio-20261130` completed,
and bounded Caverns and menu-stage headless runs exited normally. The crashed
recording's input and timing sidecars were incomplete or mismatched, so it
could not provide an exact replay of the fault. A new validated portable
preview is under `build/diag/v060-player-preview-r3-20261130`; its ZIP passed
the package and ROM-derived excerpt checks. The player reports completing the
first 18 Agent missions without another crash. The latest recorded session
closed normally, with an empty crash report. This is strong live evidence for
the menu-path correction, but the remaining missions and known visual defects
still need checking before release.

## Bunker 1 crosshair crash and current validation (2026-11-30)

The older player preview (`sightline-game.exe` SHA-256
`1C4089B845A5718EC8D6FBB05D6B9EA30EFAAB576073679F7600E52E10A02DDA`)
crashed in `texSetRenderMode` while drawing the crosshair. Its full-memory dump
under `build/diag/v060-player-preview-package-20261130/play/` shows the
`gunDrawSight` caller at `0x1400a8669`. The caller read only 32 bits of its
incoming `Gfx *` and stored them in the local `sp54`: the incoming pointer was
`0x4e61fa28`, but the local held `0xda4e61fa28` because its upper bytes were
stale stack data. `texSelect` passed that invalid pointer to `texSetRenderMode`,
which faulted on a write. The old source declared the local as `s32`; it is now
`Gfx *`, and the current Win64 executable reads and stores all 64 bits at this
site. This is a specific cause for that recorded crash, not proof that every
gameplay crash is fixed.

On 2026-11-30 the isolated playtest copy was under
`build/diag/v060-current-playtest-20261130/` (`sightline-game.exe` SHA-256
`2C6E42934E6A85FE07DE2FE6CB5AED8C7FDAA13BAD0FC0FD39EA80D4B0D1E54C`). It is
superseded; the current owner copy is listed under "Gate status" below.
Its `Play-and-Record.cmd` enables run capture and an isolated player-data
directory for a full playthrough. A short teleport-and-fire Bunker 1 check
survived 2,600 frames in both the old and current binaries, so it is not a
discriminating regression test. A separate current-source Facility tank damage
gate captured 17 Win32/Win64 frames with zero differing pixels and identical
state ticks (`build/diag/object-damage-gate-b03539df09/report.json`). Recent
automated Dam bullet-impact frames were byte-identical across Win32/Win64,
and the corrected explosion capture shows a fireball without the former
blue-striped geometry. Player confirmation of sustained play and the remaining
release gates above are still required.

The same unsigned game package passed `validate-package.ps1` with the
ROM-derived excerpt and PE import scans, then compiled into a Win64 Inno
preview at `build/installer-preview-win64/candidate-a723bb5dc1104dc89ff37cf1a6ff5153/`.
This proves package and installer compilation, not installation or gameplay.
An older Sightline Preview is already installed under the same preview app ID,
so the new candidate has not been installed over it for a lifecycle test.
The current updater script passed four isolated signed-fixture cases using the
already published 0.5.0 launcher and installer: accepted update, bad checksum,
missing installer, and already current
(`build/updater-test/run-594dc56cd89a4b3993a3f35ef4189486`). This tests the
update decision and signature path, not a signed 0.6.0 installer.

## Watch controller matrix address (2026-12-01)

`watchRenderController` had two matrix copies that cast `render_pos` to `u32`
before adding an index. That loses the upper half of a Win64 address. Both
copies now use the typed `RenderPosView.pos` member. The Win32 and Win64 builds
passed, and the Frigate watch fixture produced eight byte-identical captures
(`build/win64/watch-parity-8c765d34/report.json`). The broader campaign parity
check passed all 20 stages with audio enabled
(`build/win64/parity-96b39702efa9.json`). These bounded checks do not establish
that a long playthrough is crash-free.

A new validated portable preview with this correction is at
`build/diag/v060-watchfix-playtest-20261201/portable/play/` (`sightline-game.exe`
SHA-256 `3A2744B090B05236A3AEBB51DD5C7CED3BE1EF4C4DBCF3316B0F49A147B516E8`).
Its isolated `Play-and-Record.cmd` enables run diagnostics. The portable
launcher path test passed with a stand-in game. The package has not yet had a
full player playthrough; that live check is still pending.

## Native pointer declarations and player preview (2026-12-01)

The Win64 source audit found that `dynAllocate`, `dynAllocateMatrix`, and
`dynAllocateLights` were called in several game files without their declaration
in scope. In C89 that gives an implicit `int` return, truncating a Win64
pointer. The callers now include `dyn.h`; `bg.c` likewise includes `mema.h`
for `memaAlloc`. Four camera matrix slots in `Player` previously stored
allocated addresses in `s32` fields and are now pointer typed. Cross-file
watch, inventory, briefing, animation, and monitor-render functions also now
have declarations at their call sites. These are ABI corrections, not new game
behavior.

Both Windows builds passed. The 20-stage Win32/Win64 audio parity check passed
(`build/win64/parity-a03fd232bdda.json`), as did eight byte-identical Frigate
watch captures (`build/win64/watch-parity-4d547d90/report.json`). The staged
preview passed ROM-derived excerpt and PE import scans. On 2026-12-01 the
isolated player copy was `build/diag/v060-reviewed-playtest-20261201/portable/play/`,
game exe SHA-256 `D0F094FD3FEB2CA1C52C8016960827BFA7A8F77C428112F36A77AE1606B4FC15`,
and the player was asked to use its `Play-and-Record.cmd`. It is superseded;
the current owner copy and the remaining release gates are under "Gate
status" below.

The audit aid `tools/windows/audit-win64-pointer-width.py` writes findings to
`build/diag/win64-pointer-width-audit-20261201.json`. It still reports many
casts and implicit declarations, including deliberate cartridge-format offsets
and legacy declarations; its counts are a triage input, not a passing gate or
evidence that every reported line is a runtime defect. Each remaining
pointer-return call needs classification before release.

## Control crash and isolated self-test (2026-12-01)

The player's Control recording under
`build/diag/v060-reviewed-playtest-20261201/portable/play/` ended in
`zlib_inflate_codes` while entering room 46. Its Win64 unread-input overlap
check converted both pointers to 32-bit integers. The check now compares full
`uintptr_t` addresses on Win64. The image stream continuation APIs
`rzipGetSomething` and `texSetBitstring` now pass a byte pointer on Win64 as
well, avoiding a separate 64-to-32-bit truncation. These source corrections
are not a reproduction of the player's late crash. The original run and save
remain untouched.

The isolated Win64 binary is
`build/diag/v060-control-inflate-fix-20261201/sightline.exe` (SHA-256
`88682301ef799a6e1c9a3ed73875e5b25cdf674edadafa85473b4bd171160af4`).
Its paired Win32 binary is under
`build/diag/v060-control-inflate-fix-x86-20261201/` (SHA-256
`5f639caf89dce58e9e7aa8aba6c77feed90e85174da390872ed856dc29ba64ea`).
Both native builds passed. A scripted windowed Control run survived 12,000
pumped frames. All 20 campaign stages passed 1,800-frame paired Win32/Win64
state and audio comparison, except Jungle which ran 3,600 frames; Surface 2
is included in this set (`parity-8aba9e5074aa.json` in the Win64 diagnostic
directory). The separate title check also passed. Eight Frigate watch captures
were byte-identical (`watch-parity-6722b849/report.json`). Seeded render
captures at Aztec and Surface 2 passed (`render-extra-stage-9/report.json` and
`render-extra-stage-43/report.json`). The former was pixel-identical; the
latter differed by eight pixels out of 307,200. These are bounded regression
checks, not a full playthrough or proof that effects render correctly.

A fresh teleport to the Control crash position survived 6,000 frames in the
old binary as well. Position alone does not recreate the late crash. The
player's recorded input also diverges before mission entry at tick 863: the
replay enters the mission while the original remains in a menu. The run's log
records a new save, so the absent starting EEPROM is expected. The movement
sidecar records movement and look channels, but does not record the absolute
menu pointer; that is a likely source of this replay drift. The original run
therefore cannot currently establish an exact crash regression. The Silo seam
is also absent from both old and new binaries when started at its screenshot
position, so its live-history cause is unresolved. The colored impacts,
explosions, and other reported visual faults remain open release checks.

The current source was also built into the ordinary Win64 output and staged
as an **unsigned local preview** under
`build/diag/v060-control-inflate-fix-20261201/package-preview/stage/`.
`validate-package.ps1` passed the ROM-derived excerpt and PE import scans.
The stripped staged game executable (SHA-256
`0BE0680AFE9BDB110AA83B2E21FAF02895023D71B9ED20B67DD222291310E570`)
survived a separate 12,000-frame windowed Control input run, and its seeded
Control render capture was pixel-identical to Win32. The portable preview ZIP
is under `build/diag/v060-control-inflate-fix-20261201/portable-preview/`
(SHA-256 `0A01015BDEC84952745CC28DAFE41BC4FF0E180A256ACD007C358B5EE007CE38`).
The Win64 portable launcher passed its isolated launch-path process probe.
The package has not been accepted by a player or signed as a release.

## Native menu capture and current self-test (2026-12-01)

New native runs now write `input.pointer` beside the pad, movement, frame-tick,
and VI-target streams. Each VI record contains pointer validity, ownership,
window coordinates and dimensions, and the motion serial. Replays discover it
automatically; an older input stream without this file retains its old behavior.
The replay presents pointer sample N one VI before pad sample N because SDL
updates the live cursor before the game polls the click, while the front-end
hit-tests before moving its cursor. Without this phase correction, a synthetic
live click at file select entered a different menu during replay despite an
identical coarse state trace. `tools/windows/verify-pointer-sidecar.py` now
requires the same three-menu route and byte-identical state trace on Win32 and
Win64, and checks the pointer record count and re-recorded prefix. It passed
with evidence at `build/diag/pointer-sidecar-090692cb/`; the state SHA-256 was
`3785EA311D8E4496C1EFBF3C0FE1AAA02D94107C1F900DE3A2B7ACC941BFD723`.
An isolated `SL_RUN=1` title test also wrote the `.pointer` file automatically
with 120 records matching its 120 pad records. The legacy Frigate watch fixture
still produced eight pixel-identical Win32/Win64 captures
(`build/diag/v060-pointer-sidecar-x64-20261201/watch-parity-086ddefa/report.json`).
The existing player Control recording predates this sidecar, so this change
cannot restore its lost menu path or establish a crash regression for that run.
Watch pages also have direct click handling; the menu route test does not yet
prove exact replay of watch clicks.

The latest isolated Win64 source build under
`build/diag/v060-pointer-sidecar-x64-20261201/` survived a 12,000-frame
windowed Control start. At the old player's Bunker 1 blue-room mark 2 pose,
fresh teleports in the old preview, latest Win64, and latest Win32 all drew
the room; the latest two captures were pixel-identical with three primary
rooms drawn and 15 triangles at the centre. Thus the fresh pose does not
reproduce the old blue-room report, which appears to depend on preceding play.
A scripted watch open/close check restored the world-draw gate to 1 afterward;
it did not reproduce that report either. The late Control crash, visual seams,
and reported effects remain release blockers until the corresponding live
history or a stronger automated witness is validated.

## Further isolated checks (2026-12-01)

`texReadUncompressed` aligned native destination pointers after first casting
them to 32 bits. The Win64 path now uses `uintptr_t` for all three alignment
expressions; the original console path is unchanged. Isolated Win32 and Win64
builds passed. On the rebuilt binaries, the 1,800-frame paired state and audio
check passed at Bunker 1, Control, Dam, Silo, and Surface 1
(`parity-c72e4d78aa96.json`), and the Facility tank damage check passed with
17 pixel-identical frames (`object-damage-gate-797b30821d/report.json`).
These checks do not force the texture destination above 4 GiB, so they are
regression coverage rather than direct proof of the high-address case.

An automated first-person Dam run fired six PP7 shots at a fixed ground/barrier
view. All 26 captured frames were byte-identical between the rebuilt Win32 and
Win64 binaries and the shipped v0.5.0 Win32 binary. This shot did not reproduce
the reported colorful impacts and does not close that issue. The old Bunker 1
blue-room recording contains no C-button input through mark 2, ruling out the
debug-menu background toggle for that run. A fresh teleport to the mark's pose
still draws the room. Its preceding live-history cause remains unknown.

The rebuilt Win64 executable also completed a bounded 20,000-frame windowed
Control start with no crash
(`build/diag/v060-texalign-x64-20261201/control-windowed-20000/`). It did not
follow the player's late mission history, so this result
does not establish a regression for the reported Control crash.

The Facility tank fixture was then rerun through a recorded four-byte-per-VI
pad stream shared by the current Win64 binary and the shipped v0.5.0 Win32
binary. All 17 captured frames matched byte for byte. This establishes that
the fixture's tank-damage picture has not changed since v0.5.0; it does not
exercise the corrupted explosion effect from the player's screenshots.

## History-dependent missing room geometry (2026-12-01)

The player's nine marked frames in
`build/diag/v060-reviewed-playtest-20261201/portable/play/` include two blue
Bunker 1 rooms and three Frigate views with the ship missing. Frigate marks 6,
7, and 9 still requested visible rooms, and their room table listed loaded
primary display lists, yet the renderer submitted no room list. Mark 8, only
37 recorded VI retraces before mark 9, did submit and draw room 55. The
recorded pad stream had no buttons held in that interval; there is no evidence
of a player-invoked debug toggle. The older mark format did not sample the
world-pass and room-filter gates, so the cause of the missing submissions is
not yet identified.

Fresh Win64 teleports to the three Frigate mark poses drew ship geometry.
A stronger self-test sliced the player's 1,723 Frigate pad and movement records
at its level transition and replayed them from a fresh direct Frigate start.
It traversed the same room numbers (including 58, 50, 55, and 54), drew every
requested primary room after loading, and exited normally. This is movement
coverage, not exact replay: the run starts without the preceding campaign
state, and the old recording lacks the pointer sidecar. Evidence is under
`build/diag/v060-roomgate-20261201/frigate-move-slice/`. A separate recorded
Frigate watch test showed the world-pass gate intentionally disabled only while
the watch was open and restored when it closed, under
`build/diag/v060-roomgate-20261201/watch-gate-selftest/`. The native
`SL_ROOM_DBG` probe now reports requested rooms, draw gates, and watch state
alongside its existing room counters to make the next live anomaly diagnosable.

The current diagnostic-only Win64 build at
`build/diag/v060-roomgate-v2-20261201/sightline.exe` passed seeded 640x480
Win32/Win64 pixel comparisons for Bunker 1 (9), Silo (20), Control (23),
Frigate (26), and Surface 1 (36): each capture was byte-identical across all
307,200 pixels. Reports are under that diagnostic directory as
`render-stage-<stage>/report.json`. A separate paired state and raw PCM sweep
of all 21 stage starts passed on the preceding diagnostic build
(`build/diag/v060-roomgate-20261201/parity-d3257f331581.json`), with 1,800
pumped frames per stage except 3,600 for Jungle. These fresh starts guard
against port regressions but do not recreate the missing-geometry history or
the late Control crash.

## Language-bank pointer width and bounded rocket effect (2026-12-01)

The language-bank array held host pointers in `s32` entries, and `langGet`
converted its bank pointer back through a `u32`. On Win64, both conversions
could discard the upper address bits. The array now holds pointers and text
offsets are added in bytes to the full pointer. This corrects a definite
width defect, but the old Control crash has not been reproduced after the
change, so that crash is still open. Isolated Win32 and Win64 builds passed.
All 21 paired stage starts passed the 1,800-frame state and raw PCM sweep
(Jungle: 3,600 frames) in
`build/diag/v060-langptr-x64-20261201/parity-47169d2e75d2.json`.
The Control frame comparison changed zero of 307,200 pixels
(`render-control/report.json` in the same directory). The Facility rocket
fixture still matched all 90 captures (`rocket-effect/report.json`).

The seeded Facility rocket fixture in
`tools/windows/verify-win64-rocket-explosion.py` equips a rocket launcher,
fires into the tank room, and captures 90 frames around the visible blast.
The preceding frame has no bright fire pixels, the post-shot frames contain
the large yellow effect, and all 90 captures match Win32 and Win64 byte for
byte (`build/diag/rocket-effect-b1717db65af3/report.json`). This is a useful
regression check for that effect only. It does not recreate the reported
space-shuttle blast, box explosions, or colored bullet impacts.

## Front-end briefing buffer boundary (2026-12-01)

`init_menus_or_reset` allocates 0x78000 bytes for the shared front-end buffer.
`load_briefing_text_for_stage` starts at byte 0xa000, reserves 0x200 bytes for
the briefing, then passes the remaining 0x6de00 bytes to the language loader.
The old code advanced a `Gfx *` by `0x200 / 8` entries. `Gfx` is 8 bytes on
Win32 but 16 on Win64, so the Win64 language target began 0x200 bytes too
late. `load_resource` places its compressed input at the *end* of the passed
capacity; this made the input copy end 0x200 bytes beyond the allocation on
Win64. The file-select base address also went through an `s32` cast.

Both front-end pointers now use byte arithmetic. The Win64 and Win32 builds
under `build/diag/v060-briefbound-*-20261201/` passed the automated five-step
Runway front-end route, which loads a briefing and enters the mission, then
reopened the isolated save with valid cartridge checksums. Both runs reported
the same route steps in the same order. This fixes the identified out-of-bounds
write. The old Control recording cannot be replayed exactly, so it does not
yet prove that the late Control hang is gone.

## Control front-end route and rolling model witness (2026-12-01)

The automated `control` route now enters mission 15 / stage 23 through file
select, mode select, mission select, difficulty, and briefing. The isolated
save/reopen check passed on both Win32 and Win64 for two 3,600-frame launches.
The final Win64 diagnostic build also passed two 12,000-frame Control launches
with the model witness enabled (`build/diag/v060-modelwatch-final-x64-20261201/`
and its `control-long-run` subdirectory). The witness observed the title-to-
Control pool transition and found no noncanonical model pointer in that fresh
route. These runs do not reproduce the player's full campaign history, including
the failed and repeated Archive attempt before the Control crash.

The Win64 playtest recorder now keeps a 256-change ring for pointer fields in
live model slots when `SL_RUN_TRACE=1` or `SL_MODEL_WATCH=1`. It reports the first
sampled noncanonical pointer immediately and appends the most recent 64 changes
to a crash report. The sample is once per pumped frame, so an error that appears
and is consumed within one frame may still escape the witness. The ring can
identify when a value first appeared in sampled state, not the exact writing
instruction. It also does not validate the contents of mapped textures or
geometry. This is diagnostic coverage for a future player run, not proof that
the reported Control hang or visual corruption has been fixed.

`make trace-verify LEVEL=control` cannot run natively in this Windows checkout.
The available MSYS2 shell lacks `xxd` and other tools used by `verify_rom.sh`,
and the per-level ROM reference images expected by the trace gate are absent.
The native Win32/Win64 parity checks above do not replace that gate. All six
Control traces (`control` and its five sweeps) were IDENTICAL in the 2026-12-03
cartridge trace gate (see that section). Those traces replay recorded cartridge
input, so they are no test of the late Control hang from the native
playtest.

## Host-pointer corrections from the width sweep (2026-12-04)

A width sweep compiled all 307 Win64 translation units with each class's own
flags, replacing the decomp class's blanket `-w` with width warnings and
recording every prototype through `-aux-info`. It then classified the
instruction after each of 5,361 calls in the built objects to functions
returning a pointer, a 64-bit value or a float. The executable has no
DYNAMIC_BASE or HIGH_ENTROPY_VA, so it always loads at 0x140000000 and its
statics sit above 4 GB. Three defects followed from that.

- **Asset bridge.** The character, rigid-prop and view-model seams stored
  `(u32)` of a record in their static rings into `Gfx.words.w1`. The renderer
  reads that word at full width, and `sl_chr_draw_ok` / `sl_vm_draw_ok` compare
  the whole pointer, so every bridge draw was refused on Win64. All three now
  emit through `sl_asset_bridge_emit`, which stores `(uintptr_t)`.
  `tools/windows/test-asset-bridge.ps1` links the game's own two objects (only
  the rings renamed) at the game's fixed base. It checks that the emitted
  operand equals the ring address above 4 GB and that the validator accepts it.
  A `(u32)` mutant of the writer fails four of its checks.
- **`getenv`.** `include/stdlib.h` is the decomp's stub, with its body under
  `#if 0`, so six native modules called `getenv` with an implicit `int` return,
  and the built code sign-extended `eax`. `sl_asset_override.c` reads
  `LOCALAPPDATA`, `USERPROFILE` and `TEMP` this way at startup.
  `src/native/sl_host_alloc.h` now declares `getenv` beside the allocators, and
  the six modules include it. The rebuilt objects keep all 477 used `getenv`
  results at full width, and no translation unit has an implicit `getenv`.
- **Early fault observer.** `sl_early_fault.c` carried `Rip`, the faulting
  address and the allocation base through Windows' 32-bit `unsigned long`.
  Those, and the host `region` callback, now use the 64-bit `sl_efd_addr`, and
  addresses print at the pointer's width: eight nibbles on Win32 as before,
  sixteen on Win64. `tools/windows/earlyfaulttest.ps1 -Architecture x64` runs
  the suite on the Win64 path, including a `wide` mode with an eip, a fault
  address and an allocation base above 4 GB.

None of these changes reaches the cartridge build. The changed headers'
declarations do not appear when the game files that include them are
preprocessed in the cartridge view.

**Not changed here.** The same sweep found many other pointers carried through
32-bit integers in decomp code. Each of them points into the 16 MB game heap,
which `sl_native_heap` keeps in `[0x10000000, 0x80000000)`, exiting if it
cannot, so none can lose bits today. They depend on that placement rather than
being converted.

### First game-heap slice converted (2026-12-04)

`SL_HOST_ADDR` (`include/PR/ultratypes.h`) is the integer type of a game
variable that holds a host address as a number. It is `s32` in the cartridge
build, unchanged, and `intptr_t` natively: exactly `s32` on Win32 and 64 bits
on Win64. Being a macro, it leaves the cartridge's preprocessed source as it
was.

The following paths now keep whole addresses natively:

- **`vtxstore_allocate`** in `chrCreateBloodStain` and **`setupFindObjForReuse`**
  in `weaponCreate` / `hatCreate`. Both are now declared where they are called:
  `vtxstore.h` in `chr.c`, and a new native prototype in `loadobjectmodel.h`,
  included by `propobj.c`.
- **`z_buffer`** (`viewport.c`), the parameter of `zbufSetBuffer`, now declared
  in `viewport.h`, and `zbufInit`'s depth-image local. Its one caller,
  `init_menu18_displaycast` in `front.c`, aligns at full width instead of
  through `ALIGN64_V2`'s `u32` cast.
- **`g_gfxRdpOutputBufferStart` / `End`** (`rsp.c`).
- **`ptr_menu_videobuffer`** (`front.c`, `front.h`).
- **`resolution`** (`bondview.c`, `bondview.h`, `bondview_internal.h`), whose
  allocation in `bondview_r.c` no longer passes through an `(s32)` cast.

**Tests.**

- `tools/windows/test-heap-pointer-width.ps1` links the game's own
  `viewport.o` and `rsp.o`, serves `mempAllocBytesInBank` from memory committed
  above 4 GB, and runs the producers and display-list consumers.
- On x64 it also reads the call ABI of the six paths it does not run.
- The pre-change objects fail every check: `cltq`, `mov %eax,%edx` and
  `mov %eax,%ecx` at the calls, and the low half in every runtime value.
- All 314 cartridge-side C files preprocess byte-identically in the cartridge
  view before and after.
- The 21-stage Win32/Win64 state and raw-PCM parity sweep passes.

The heap placement itself is unchanged and still covers the paths not yet
converted.

### The game heap's root and memory pools (2026-12-04)

Before this change, the heap's start lost its upper half twice on its way into
the pools:

- `bossInitMainthreadData` stored `sl_native_heap()` in the cartridge's
  `u32 start`;
- `mempSetBankStarts` held the pool area's base in `s32 mempStart` and added
  each bank's offset to that integer.

Natively the start now stays a pointer. `boss.c` passes the heap as `u8 *`;
`mempCheckMemflagTokens` takes `u8 *` (`memp.h`, `memp.c`); and `mempStart` is
a `u8 *`, so each bank's start and end are the base pointer plus a byte
offset. The offsets in `bankstarts[]`, the length `mempLen` and the bank sizes
stay integer sizes. The cartridge's declarations are unchanged under
`#ifdef __sgi`. `MemoryPool`'s fields were already `u8 *`, and
`mempAllocBytesInBank` indexes them in pointer units, so neither changed.

`mempAllocPackedBytesInBank`, which returns an allocation as `u32`, has no
caller anywhere in the tree. It is left as it is.

**Tests.**

- `tools/windows/test-heap-pointer-width.ps1` now links the game's own
  `memp.o` and hands the real pool setup a 16 MB heap committed above 4 GB.
- It checks the pool area and every bank boundary, reset, allocation, in-place
  resize and room left, and then fills r119's variables from those real pools.
- Against the pre-change `memp.o` and `boss.o` it fails every pool-layout
  check: a heap whose low 32 bits are zero leaves the pools NULL, and the
  allocator would then spin in its `while (1)`.
- Its x64 ABI gate shows `boss.c` storing and passing the heap as
  `mov %eax,...` before the change; afterwards it keeps the full register.
- All 314 cartridge-side C files preprocess byte-identically in the cartridge
  view before and after.

### Glass matrices, a portal-array loop bound, and the texture boundary (2026-12-04)

- **Glass matrices.** `glassRenderShards` closes with two `G_MTX` commands
  whose operand is the matrix's address (ucode05.txt `01`; `gDma1p` stores it
  as `uintptr_t`). It cast `currentPlayerGetProjectionMatrix()` and
  `currentPlayerGetMatrix10C8()` through `(u32)`, and the second of these had no
  declaration in scope. Natively both now go through `osVirtualToPhysical`,
  whole, as the function's own earlier `G_MTX` does, and `bondview.h` declares
  `currentPlayerGetMatrix10C8`.
- **Portal-array loop bound.** `sub_GAME_7F0B37EC` (`bg.c`) bounds its walk of
  the static `specialportalarray` with `(u32)ptr < (u32)end`. The fixed-base
  Win64 image places that array above 4 GB. Natively the two pointers are now
  compared directly.
- **Tests.**
  - `test-heap-pointer-width.ps1` now also runs the game's own `glass.o` with
    matrices above 4 GB, and on x64 checks that the loop's back-edge compares
    64-bit values.
  - The pre-change objects fail all three new checks; their loop bound reads
    `cmp %eax,%edx`.
- **The texture boundary is not converted.** `texLoad` writes
  `osVirtualToPhysical(tex->data)`, a host pointer, into `*updateword`, an
  `s32`. Each producer of that word stores it in a field whose 32-bit width is
  fixed by a format:
  - the `w1` of an 8-byte wire `G_SETTIMG` (`texLoadFromDisplayList`), whose
    list pointer also passes through `(s32)`;
  - `ModelFileTextures.TextureID` (`u32`, `texLoadFromModelFileHeader`);
  - `sImageTableEntry.index` (`u32`; `image_bank.c`'s `genericimage`,
    `explosion_smokeimages` and `scattered_explosions`, read back as a pointer
    by `texSelect`, `othermodemicrocode.c:372`).

  A texture pool above 4 GB would therefore be truncated in those words. It is
  correct today only because the pools lie in the game heap, which stays below
  2 GB. Converting it needs a representation change at the boundary, not a
  wider cast: either native decoded records with pointer-width fields, or a
  32-bit texture handle in the format word that each consumer resolves to the
  host pointer (`texSelect`, the renderer's `G_SETTIMG` operand, the model
  expansion). `image_bank.c:225`'s `(u32)pGlobalimagetable + 0xFE000000`
  belongs to the same boundary.

### Texture-address words (2026-12-04)

**Format.** The word `texLoad` rewrites is 32 bits by format in three places:
- the 0xC-byte image declaration ("images text and font/image declarations.txt",
  0x0: "image ID, or offset to image if already loaded to rdram");
- `w1` of the global image bank's ABCD-tagged 8-byte FD commands ("load global
  image bank.txt", ucode05.txt `FD`);
- a model file's `ModelFileTextures.TextureID`.

None of these can be widened. The declaration record is also read at a fixed
12-byte stride (`glass2.c`) and is decoded from model files into
`sImageTableEntry`.

**Representation.** The native word is now a value issued by
`src/native/sl_texword.c`, and every reader resolves it there.
- **Win64.** The word is a handle: base + slot in an append-only, deduplicated
  table of the addresses `texLoad` stored.
  - A word resolves to exactly the address it was issued for, for the life of
    the process. That includes stale words after a pool reset, as with the
    pointer word.
  - The handle window is address space reserved and never committed, inside
    `[0x10000000, 0x7FFE0000)`. No object can lie there, so a value in it is
    unambiguous. Every handle is positive as `s32`, which the signed
    `TextureID < MAX_TEXTURES` test in `texLoadFromModelFileHeader` depends on.
    It also lies above every texture number, outside the segmented range, and
    is never ABCD-tagged.
  - The table holds 262144 addresses. Exhausting it ends the process with exit
    code 8, rather than storing a word that names the wrong address.
- **Win32.** The word is the address itself, as before.
- **Cartridge.** The text is unchanged.

**Producers.** `texLoad`'s two stores: the normal path and the out-of-memory
fallback (`pool->start`).

**Readers converted:**
- `texSelect`: its `aa[-4]` texnum read, and both `gDPSetTextureImage` operands;
- the renderer's `tex_operand`, which resolves a handle first;
- the `SL_CHR_PRES` TextureID diagnostic.

**Not readers of the word:**
- the room and model lists. `texLoadFromGdl` expands the C0 image command into
  `gDPSetTextureImage(tex->data)` in native 16-byte `Gfx`, so the `bg.c` and
  `propobj.c` ray walkers read full-width operands;
- `spark->unk0C` and the bank record pointers, which hold record addresses and
  reach the word only through `texSelect`.

**Same boundary, also converted:**
- `texLoadFromDisplayList`'s `(s32)bytes`;
- `texFreeBytesInBuffer`'s `(u32)` subtraction;
- the bank's 4 KB alignment;
- `globalbank_rdram_offset`. It is now `SL_HOST_ADDR`, natively the bank's
  address less 0x02000000, which is the same value modulo 2^32 on Win32;
- the ammo HUD's `imageoffset` locals (`gunfire.c`).

**Tests.** `tools/windows/test-texture-words.ps1` runs the game's own
`image.o`, `image_bank.o` and `othermodemicrocode.o`, and the renderer's own
`tex_operand`, with every pool, the bank and the declarations above 4 GB. It
covers:
- load, the out-of-memory fallback, the model table and `texReset`'s bank;
- the handle window's reservation and the exhaustion exit;
- on x64, the widths of the ammo-HUD addition and the diagnostic call.

The pre-change producers fail the word checks and the bank, and the
pre-change renderer fails to resolve handles. Pre-change objects pass on x86.

**Still low-heap.** This makes the texture words independent of the heap's
placement; it does not make the heap movable. The remaining dependencies are
listed in the r121 inventory above.

### Menu text and font pointers (2026-12-04)

**Format.** No ROM field is involved. The font file's per-character +0x14 word
is a file-relative offset ("images text and font/Fonts/7F0ACBAC - allocate and
initialize font tables.txt"). On Win64 `slLoadFontNative` already parses it
into host-width `struct fontchar` records. The four font globals are pointers,
and `langGet` returns a pointer into a heap-allocated language bank.

**Carriers converted.** These integer variables, parameters and fields carried
a text or font address from a pointer producer to a pointer consumer. Each is
now `SL_HOST_ADDR`: `s32` in the cartridge view, `intptr_t` natively.
- `front.c`: `frontPrintText`'s two font-table parameters,
  `display_aligned_white_text_to_screen`'s two (prototype and definition), and
  the no-controller screen's `text` local;
- `options.c`: the `pFontFile`/`pFontChars` and string locals of
  `draw_abort_cancel_confirm`, `draw_text_mission_status`,
  `draw_text_q_watch_v201_beta`, both inventory pages,
  `draw_watch_control_options_page` and `draw_watch_game_options_page`, and
  `display_text_buttons_dual_control`'s `textptr_aux`;
- `mpmenu.c`: `mp_watch_menu_display`'s `q` and `h2`, and the four
  `(s32) langGet` casts that fill them. `q` also carries `TEXTCOLORS` values
  into the `s32` `colour`, which keeps the same 32 bits;
- `bondview.h`: `struct player`'s `ptr_text_first_mp_award` and
  `ptr_text_second_mp_award`, filled by `mpCalculateAwards`. No reader depends
  on their offsets, and the native `struct player` already differs from the
  cartridge layout;
- the `frontPrintText` declarations and the `FONT`/`FONT_CHARS`/`TFONT`/
  `TFONT_CHARS` macros in `sl_brief_plan.c`, `sl_front_bindings.c` and
  `sl_front_options.c`.

`draw_watch_controller` cast its button-position table, a stack local, to `s32`
for `watchRenderControllerOpaque`. The native path now passes the pointer
itself, and the cartridge keeps the cast.

The cartridge-view preprocessed text of all 314 cartridge-side C files is
unchanged.

**Unreachable natively.** `draw_watch_control_options_page` returns through
`sl_watch_layout_rows_draw` before its original text block. Its two retyped
locals therefore run only in the cartridge build.

**Tests.** `tools/windows/test-menu-text.ps1` links the game's own `options.o`,
`front.o`, `mpmenu.o`, `textrelated.o` and `sl_brief_plan.o`. It places both
fonts, every `langGet` string and the player records above 4 GB:
- the real `load_font_tables` loads a synthetic font file;
- `langGet` returns `~` strings, a glyph no menu prints by itself.

Each of the 13 menu scenarios must load the `~` glyph's pixels from the font
that path uses, and every texture load must name a loaded glyph. On x64 it also
reads from the objects:
- the width of the font arguments passed to `frontPrintText` in
  `sl_front_bindings.c` and `sl_front_options.c`;
- `draw_watch_controller`'s table argument.

Results:
- Objects built from the pre-change sources fail all 13 menu scenarios on x64,
  faulting at the truncated low halves of the addresses, and fail all three
  width checks.
- The same build procedure applied to the changed sources passes.
- On x86, both the pre-change and the changed objects pass.

**Still low-heap.** Text and font addresses now travel at full width through
these menus. This does not make the heap movable. Candidates outside this slice
found by the same sweep:
- `title.c`'s gun-barrel buffer pointers;
- the `(s32) ptr_animation_table` offsets in `front.c`, `bondview2.c`,
  `model.c` and `chraction.c`;
- `setupRarewareLogoData`'s `s32` address;
- `bondview2.c`'s `(s32)` collision pointer;
- the remaining `image_bank.c`, `bg.c`, `stan.c`, `propobj.c`, `crash.c` and
  init-file warnings.

### Title and intro pointers (2026-12-04)

**Format.** The Rareware logo segment is copied whole into RAM and addressed
through segment 2: its display lists and images are `02xxxxxx` words ("Display
Lists and Object Generation/Objects/Rare Logo/Load and mem locations.txt").
Those words keep their 32-bit format. What was narrow is the host variable that
holds the RAM copy's address, which becomes the segment base. `unknown2` and
`unknown2_end` (the folder background) and `_rarewarelogoSegmentRomStart` are
absolute ROM addresses in `segments.o`. `ANIM_DATA_bond_eye_walk` (0x4144) and
`ANIM_DATA_bond_eye_fire` (0x4298) are absolute offsets into the animation
table, which is a heap allocation.

**Path.** `front.c` hands one intro buffer, `ptr_logo_and_walletbond_DL`, to
three `title.c` producers:
- menu 02: `setupRarewareLogoData` stores it in `virtualaddress`, copies the
  logo segment there, and `retrieve_display_rareware_logo` binds segment 2 to
  it. `src/native/sl_texref.c` also reads `virtualaddress`;
- menu 05: `sub_GAME_7F008DE4` stores the folder image (buffer + 40960) in
  `dword_CODE_bss_8006958C` and its compressed copy (+ 0x40400) in
  `dword_CODE_bss_80069588`. `romCopy` and `rle_expand_8bit` fill them, and
  `titleRenderFolderMenuBackgroundLines` loads every texture line from the
  image;
- menu 03: `initializeGunBarrelIntro` stores the buffer in
  `barrelDisplayListPtr`, `createGunbarrelRenderHole` writes the aperture
  vertices there, and `sub_GAME_7F01BFF8` names them in its vertex loads. The
  same function, and the eye-intro tick `sub_GAME_7F007F30`, form the walk and
  fire animation addresses by adding the table and the offset as `s32`.

**Carriers converted.**
- `barrelDisplayListPtr`, `dword_CODE_bss_80069588`,
  `dword_CODE_bss_8006958C` and `virtualaddress` (`title.c`, `title.h`), and
  `setupRarewareLogoData`'s `address` parameter, are now `SL_HOST_ADDR`.
- `title.h` declares `setupRarewareLogoData` natively. `front.c` called it
  through an implicit declaration, which passes the pointer argument whole on
  x64 but converts nothing; the definition's `s32` parameter dropped the
  upper half.
- The two animation addresses are indexed into the table natively,
  `&ptr_animation_table->data[(uintptr_t) &ANIM_DATA_...]`. The cartridge
  expressions are kept verbatim under `#ifdef __sgi`.

The cartridge-view preprocessed text of all 314 cartridge-side C files is
unchanged.

**Not changed.** `(void *)(s32)&unknown2` and `(u32)&unknown2_end -
(u32)&unknown2` are ROM addresses below 4 GB. `(u32)&_rarewarelogoSegmentEnd -
(u32)&_rarewarelogoSegmentStart` is a length. `front.c` passes the buffer to
`initializeGunBarrelIntro` and `sub_GAME_7F008DE4` through implicit
declarations; both take pointers and receive the whole register.

**Tests.** `tools/windows/test-title-intro.ps1` links the game's own
`title.o`, `title2.o`, `title3.o` and `front.o`. It places the intro buffer,
the animation table and the two intro models above 4 GB, and enters each path
through its real `front.c` caller:
- `rare`: the logo copy's `romCopy` target and the segment-2 command carry the
  buffer's whole address;
- `folder`: the `romCopy` and `rle_expand_8bit` operands, and every
  background texture load, lie in the expanded image;
- `barrel`: the first aperture vertex lies at the buffer, both vertex loads
  name the aperture, the folder image follows the list, and the walk animation
  is the table's own entry;
- `eyefire`: at `BOND_EYE_ANIM_START` the fire animation is the table's own
  entry.

On x64 it also reads two calls from the objects: the buffer passed by
`init_menu02_rarelogo` and `virtualaddress` passed to `romCopy`.

Results:
- Objects built from the pre-change sources fail all four scenarios on x64.
  The copies target the truncated low half, and `createGunbarrelRenderHole`
  faults writing to it. `romCopy` receives a sign-extended `virtualaddress`
  (`cltq`).
- `front.c`'s call passes the whole pointer even before the change. The
  truncation was in the definition.
- The same build procedure applied to the changed sources passes.
- On x86, both the pre-change and the changed objects pass.

**Still low-heap.** These intro paths now carry their buffers at full width.
This does not make the heap movable. Remaining candidates include:
- the `(s32) ptr_animation_table` offsets in `front.c`'s cast screen,
  `bondview2.c`, `model.c` and `chraction.c`;
- `bondview2.c`'s `(s32)` collision pointer;
- the remaining `image_bank.c`, `bg.c`, `stan.c`, `propobj.c`, `crash.c` and
  init-file warnings.

### Animation-table addresses (2026-12-04)

**Format.** An animation ID (`PTR_ANIM_*`, `ANIM_DATA_*`, the `s32`/`u32`
offsets in the death, firing and Bond-move tables) is a byte offset into
the animation table, below 0xE7E0. The table is one heap allocation, copied
from ROM 0x28E980. Its 20-byte big-endian headers are relocated by
`7F000A00`: the base is added to the entry and to the header's +0x08 and
+0x10 words, and the ROM base 0x124AC0 is added to +0 ("Actor-Specific Data
and Animations/Animation/7F000A00 - expand animation table entries.txt",
"7F000AAC - allocate, load, and expand animation tables.txt"). Only
"table + offset", and the native records decoded from it, are host
addresses.

**Native representation (unchanged).**
- On x86 the loader relocates the table in place, as the cartridge does.
- On Win64 the table keeps its big-endian headers. `sl_anim_from_offset`
  decodes a header into a native `ModelAnimation` on first use.
  `sl_anim_resolve` maps a table address to that record, and is called by
  `modelSetAnimation`, `modelSetAnimation2` and `sub_GAME_7F0062C0`.

**Audit.** Each file holding an animation-table reference was preprocessed
with the x64 flags to list the lines the native build compiles. About forty
`&ptr_animation_table->data[(s32)&ANIM_DATA_x]` arguments in `chraction.c`,
`bondview2.c` and `initBondDATAdefaults.c` are already full width: the
`(s32)` applies to the absolute offset symbol, which is then added to a
full-width table pointer. The truncating sites were the following.

**Converted.**
- `initBondDATAdefaults.c` `sets_a_bunch_of_BONDdata_values_to_default`
  formed both Bond move animations, and the head animation, as
  `(s32)anim_id + (s32)&ptr_animation_table->data`. The table term is now
  `(SL_HOST_ADDR)`.
- `bondview2.c` `playerTick`, the remote-player body animation:
  - `anim` and `cur` are now `SL_HOST_ADDR`, and so is `struct player`'s
    `players_cur_animation` (`bondview.h`);
  - the death and firing-group offsets add `(SL_HOST_ADDR)
    ptr_animation_table`;
  - natively, the firing table's animation is read through its `anim.anim`
    member. That member holds the record `initResolveAnimGroupTable` stores.
    The cartridge's `*((s32 *) firingtable)` is kept under `#ifdef __sgi`.

  This block runs only when `get_debug_render_raster()` is set; otherwise
  remote bodies return through `chrTick` first.
- `title.c` `initializeGunBarrelIntro` reads the walk animation's frame
  count before `modelSetAnimation`. On Win64 it read the raw big-endian
  header, so the count came out byte-reversed. The start frame it derived
  was a different number, but equal modulo the true count. The Win64 arm now
  takes the decoded record from `sl_anim_from_offset`, as `chraction.c`'s
  frame-count reads already do.

  The boot-intro captures (frames 1780 to 2920) are byte-identical before
  and after this change on both architectures, so the reversed count had no
  visible effect there. Those captures also carry a separate x86/x64
  difference, unchanged by this edit: 41 to 102 pixels in a band at Bond's
  feet and shadow (y 311 to 319), from frame 2500 on.

The cartridge-view preprocessed text of all 314 cartridge-side C files is
unchanged.

**Tests.**
- `tools/windows/test-anim-table.ps1` links the game's own
  `initanitable.o`, `initBondDATAdefaults.o` and `bondview2.o`. The real
  loader builds the table above 4 GB from a synthetic segment, and the
  player and character records are allocated above 4 GB. Scenarios:
  - `loader`;
  - `bondhead`: the motion reader receives both move animations as the
    table's own, and the head model receives the idle and move animations
    at the table's whole address;
  - `mpdeath`, `mpfire` and `mpoffset`: `playerTick` gives the body, and
    records as current, the whole death entry, the firing table's record,
    and table + group offset.
- `test-title-intro` now links `initanitable.o` and builds its table with
  the real loader. The walk must be the decoded record (Win64) or the
  in-place entry (x86), and must start at the frame derived from the true
  count.

Results:
- Objects built from the pre-change sources fail on x64:
  - `bondhead` exits through `sl_anim_resolve` ("animation pointer outside
    decoded table") on the truncated low half;
  - all three `playerTick` scenarios record the low half;
  - the walk reads 25600 frames instead of 100 and starts at 25532.
- `loader` passes before and after; `initanitable.c` did not change.
- On x86, both the pre-change and the changed objects pass.

**Still low-heap, or outside this slice.**
- The decoded records are `calloc`'d by the CRT, not taken from the game
  heap. They are full-width pointers.
- `chraction.c`'s `(s32)left != 0` and `(s32)right_2 == 0` tests check a
  prop pointer's low 32 bits for NULL (nine sites). Converted in the next
  section.
- `chraction.c:2300/2304` compare the low halves of two hit-reaction
  pointers. Converted in the next section.
- `model.c`'s model-file promotion (`PROMOTE`, `s32 diff`,
  `modelPromoteNodeOffsetsToPointers(u32 vma, u32 fileramaddr)`). See
  "Model-file load boundary" below: Win64 never reached it.
- `bondview2.c`'s `(s32)` collision pointer. It is not a pointer; see "Tank
  entry-polygon edge count" below.
- The remaining `image_bank.c`, `bg.c`, `stan.c`, `propobj.c`, `crash.c` and
  init-file warnings.

### Held-weapon prop tests and hit-reaction compares (2026-12-04)

**Sites.** `grep -rnE "\(s32\) *(left|right_2)" src/game/chraction.c` gives
nine lines. All test a `PropRecord *` from `chrGetEquippedWeaponProp` or
`chrGetEquippedWeaponPropWithCheck` (a prop-pool host pointer) for NULL
through an `(s32)` cast:

| lines | function | what the test decides |
|---|---|---|
| 1596, 1618 | `chrlvInitActAttackWalk` | firing side (`act_attackwalk.unk48`) and animation flip; the side loop then reads the chosen hand's prop through `->chr` |
| 1737, 1745, 1752 | `chrlvInitActAttackRoll` | rolling side (`act_attackroll.unk38`), the `D_80030078` entry and the flip; the side loop reads the chosen hand's prop |
| 3654, 3660 | `get_sound_at_range` | animation flip |
| 3831, 3837 | `chrlvWalkingAnimationRelated` | animation flip |

On Win64, a prop whose address has a zero low half is taken for an empty
hand. The choice then flips to the other side, and in the two attack inits
the side loop dereferences the empty hand's NULL prop. The only match
outside chraction.c, `sl_weapon_wheel.c:752 (s32) left`, is an `int` weapon
id.

`grep -rn "(s32)&g_HitReactionTable\|(s32) *something_ani" src` gives the
two compares in `triggered_on_shot_hit`, lines 2300 and 2304. A left-hand
hit (row 9) is remapped to the left-arm row (10) when a left weapon is held,
and a right-hand hit (row 12) is remapped to the right-arm row (13) when a
right weapon is held (rows keyed by `HITTARGET`, `chr.c:76`). Both operands
are rows of one 17-row static table, so their low halves differ whenever the
rows do. The truncation is therefore a width defect with no reachable
behaviour difference.

**Converted.** All eleven casts are now `(SL_HOST_ADDR)`, which is `s32` in
the cartridge view and `intptr_t` natively. No ROM offset or size changed
width.
- The cartridge-view text of chraction.c is byte-identical before and after
  (sha256 de621173…), and all 314 cartridge-side C files are unchanged.
- The x86 disassembly of chraction.o is identical before and after.
- On x64 each line now compares at 64 bits (`cmpq $0x0`, `cmp %rax,%rdx`).
  It used to compare at 32 (`test %eax,%eax`, `cmp %eax,%edx`).

**Test.** `tools/windows/test-chraction-ptrs.ps1` links the game's own
`chraction.o`. Weapon props are placed above 4 GB:
- `PZ` at 0x700000000, a non-NULL pointer whose low half equals NULL's;
- `PL`, with a non-zero low half.

It runs one scenario per site: `walk1596`, `walk1618`, `roll1737`,
`roll1745`, `roll1752`, `sound3654`, `sound3660`, `walk3831`, `walk3837`,
`hit2300` and `hit2304`. The hit scenarios use equal full pointers: row 9 or
12 against itself. A `controls` scenario covers the cases the edit must not
move:
- right hand only;
- a left prop at `PL`;
- both hands held, and neither (the random flip);
- row 9 without a left weapon;
- row 12 with only a left weapon;
- rows 10 and 11 (unequal full pointers).

On x64 the test also reads the compiled code of each of the 11 source
lines.

Results:
- Objects built from the pre-change sources fail on x64 in all nine
  NULL-test scenarios:
  - four ask for the empty hand's prop (the NULL dereference);
  - five record the wrong flip, side or `D_80030078` entry;
  - all 11 lines compare at 32 bits.
- On those same objects, `hit2300`, `hit2304` and `controls` pass, as the
  table layout implies.
- On x86, both the pre-change and the changed objects pass.

**Still low-heap in chraction.c.**
- `if_actor_able_set_on_path(ChrRecord *, s32 pathid)`. Its caller
  (`chrai.c:1663`, `AI_StartPatrol`) passes a `PathRecord *` from
  `pathFindById`. Line 4996 hands the `s32` on to
  `set_actor_on_path(ChrRecord *, struct patrol_path *)`, so a path above
  2 GB is truncated and sign-extended. Converted in the next section.
- The x64 width sweep of chraction.c drops from 61 to 48 warnings. Of the
  48:
  - 37 are `(s32)&ANIM_DATA_x` absolute-offset symbols (above);
  - 10 are pointer-type mismatches with no width change;
  - 1 is the path id above.

### Patrol-path pointer (2026-12-04)

**Format.** "Paths/path dissection.txt" gives the setup's path table as
`struct PathTable { long Offset; u8 ID; u8 NULL1; u8 NULL2; u8 NULL3; }`.
Action block type 20 reads it directly; there are at most 255 paths, and
`ID` equals the index. The path ID is a byte. The record's `Offset` becomes
an address at load. The decomp declares this one record twice, as
`PathRecord { s32 *waypoints; u8 ID; u8 isLoop; u16 len; }` and
`struct patrol_path { s32 *data; u8 unk04; u8 flags; u16 len; }`. The
native decoder fills it as `SlSetupHostPath`, the same shape with a host
pointer.

**Chain.**
1. `AI_StartPatrol`'s `PATH_NUM` byte.
2. `pathFindById` (chrai.c:804) returns `&g_CurrentSetup.patrolpaths[i]`.
   Natively that array is the stage decode arena, taken from
   `mempAllocBytesInBank(..., MEMPOOL_STAGE)` (prop.c), so it lives on the
   game heap.
3. `if_actor_able_set_on_path(ChrRecord *, s32 pathid)` received it.
4. `set_actor_on_path(ChrRecord *, struct patrol_path *)` received the
   `s32`, walked `path->data[]`, and stored it as `act_patrol.path`.

On Win64, the `s32` at step 3 truncated the record's address. A record at
or above 2 GB came back sign-extended, and one with a zero low half arrived
as NULL, so the patrol silently never started.

Callers: `grep -rn "if_actor_able_set_on_path" src include tools` finds
chrai.c:1663, and aicommands.def:1806. The aicommands.def body compiles
only under `USECMDBUILDER`, and `grep -rn USECMDBUILDER src include tools`
finds only the two `#if`s that test it. Both callers pass the same
`PathRecord *`. `AI_VehicleStartPath` stores its record in a pointer field
and does not pass through this boundary.

**Converted.**
- Natively, `if_actor_able_set_on_path` takes the producer's type,
  `PathRecord *path`, in chraction.h and chraction.c. It hands the record to
  `set_actor_on_path` as `struct patrol_path *`.
- A compile-time array-size check fails the build if the two declarations
  stop agreeing on size or on the offsets of the address and `len`.
- The cartridge declaration and definition (`s32 pathid`) stay under
  `#ifdef __sgi`. Callers, the path ID, the AI-list record and the setup
  format are unchanged.

Equivalence evidence:
- The cartridge-view text of chraction.c and chrai.c is byte-identical
  before and after, and all 314 cartridge-side files are unchanged.
- The x86 disassembly of chraction.o and chrai.o is identical before and
  after.
- On x64, both hand-overs now pass `%rdx` whole. They used to pass it
  through `mov %eax,%edx` and `cltq`.
- In the x64 width sweep, exactly two warnings are removed: chrai.c:1663 and
  chraction.c:4996.

**Test.** `tools/windows/test-patrol-path.ps1` links the game's own
`chrai.o` and `chraction.o`. The real `ai()` runs a three-byte AI list
(StartPatrol, path id, Yield) for a standing guard. The patrol-path table
straddles 0x700000000, with one record on each side of the boundary and one
on it:

| scenario | record address | low half |
|---|---|---|
| `path0` | 0x6FFFFFFF0 | 0xFFFFFFF0 |
| `path1` | 0x700000000 | zero |
| `path2` | 0x700000010 | 0x10 |
| `missing` | no record | — |

Each started patrol must leave the guard in `ACT_PATROL`, with
`act_patrol.path` equal in full to the record's address.

Results:
- Objects built from the pre-change sources fail on x64:
  - `path0` faults reading 0xFFFFFFFFFFFFFFF0;
  - `path1` leaves the guard standing;
  - `path2` faults at 0x10;
  - both hand-overs are 32-bit.
- On those same objects `missing` passes.
- On x86, both the pre-change and the changed objects pass.

### Model-file load boundary (2026-12-04)

**Format.** "Objects/Object headers.txt" gives the object header's object
table (+0), offset block (+8) and image declarations (+0x18) as reserved for
runtime: they are filled when the file is loaded. Inside the file every
reference is a 32-bit segment-5 address (`0x05xxxxxx`). A node is 24 bytes:
a 16-bit opcode, then five such words (data, parent, next, previous, child).
On Win64 `ModelNode` and `ModelRoData` hold 8-byte pointers, so the file's
4-byte slots cannot hold host addresses, and promotion in place is not
representable there.

**Chain.** `load_object_fill_header` (objecthandler_2.c) inflates the file and
binds it to its header.

| build | boundary | width |
|---|---|---|
| cartridge, x86 | `sub_GAME_7F075A90(header, 0x5000000, file)` rewrites each segment reference in place as `(u32)ref + diff` (`PROMOTE`), through `modelPromoteNodeOffsetsToPointers`; x86 byte-swaps each field first through the `sl_model_*_swap` hooks | 32-bit addresses, which is full width there |
| Win64 | `sl_model_runtime_bind` → `sl_model_decode_file` / `sl_model_decode_graph` / `sl_model_wire_*` read the references as file offsets and build host-width node, rodata, span and texture records; `BaseAddr` is the file; display-list words keep the segment token until `sub_GAME_7F0762E0` rewrites them to host display lists | full width; the file is never written |

`grep -rn "sub_GAME_7F075A90\|modelPromoteNodeOffsetsToPointers" src` finds the
definitions, the model.h declarations, and one call, objecthandler_2.c's,
inside the `#else` of `#ifdef _WIN64`. The swap hooks are called only from
that promotion and from sl_swap_model.c's x86 self-test. So on Win64 the
in-place promotion was compiled but never reached. It was also wrong there:
`PROMOTE` truncates through `u32`, and the hooks would swap 4 bytes of
8-byte pointer slots.

**The consumer that was wrong on Win64.** `sl_texref.c`'s `prop_bytes`
derived the file base as `Textures - numSwitches * 4`. That holds when
`Textures` points into the file (x86). On Win64 `Textures` is the decoder's
own array, so the Nintendo logo texel pointer (`sl_texref_resolve
("nintendo.logo_i8")`, from sl_asset_override.c) was computed from the
wrong base.

**Converted.**
- model.h / model.c: `PROMOTE`, the swap-hook declarations,
  `modelPromoteNodeOffsetsToPointers` and `sub_GAME_7F075A90` compile only
  `#ifndef _WIN64`. A Win64 reference now fails to build instead of
  truncating.
- sl_swap_model.c: the promotion hooks and the skeleton relocation they call
  compile only `#ifndef _WIN64`. On Win64 the header's `Skeleton` is the
  compiled `&SKELETON(...)` of `New_ModelFileHeader`, and the relocation had
  no Win64 caller.
- sl_texref.c: on Win64 the file base is `sl_model_runtime_wire(header)`.
  A header that was never bound (for example a copy) is refused.
- model.c `subdraw`: natively the not-initialised message prints the object
  pointer with `%p`; native `osSyncPrintf` formats through the CRT.
- model.c `sub_GAME_7F074790` (unreferenced): natively it passes its
  `ModelRenderData *` to `subdraw` without the `(s32)` cast.
- The cartridge text of each line is kept under `#ifdef __sgi`. No file
  format, serialized field or decoder changed.

Equivalence evidence:
- All 314 cartridge-side C files are byte-identical in the cartridge view.
- In the native x86 view, objecthandler_2.c, sl_swap_model.c and
  sl_texref.c are unchanged. model.c differs only in the two native lines
  above, which x86 compiles too: its `.text` is identical before and after
  (the same instructions for `(void *)` and `(u32)`, and for `arg0` with or
  without `(s32)`), while `.rdata` carries the `%p` format string. An
  earlier statement that the whole x86 view was identical came from a
  preprocessing run in which the i686 compiler could not start (no output
  on either side). It was corrected on 2026-12-04 by a rerun with each
  compiler's own bin directory on `PATH`.
- The native x64 text differs only in the removed promotion code, the two
  model.c lines above, and the texref base.
- In the x64 width sweep, model.c drops from 94 warnings (24 lines) to 12,
  and sl_swap_model.c from 1 to 0.

**Test.** `tools/windows/test-model-promotion.ps1` links the game's own
`model.o`, `objecthandler_2.o`, `sl_swap_model.o`, `sl_texref.o` and
`sl_gfx_tex.o`, and on x64 the native decoder objects. A synthetic file sits
at 0x800000000 on x64 (low half zero) and at 0x90000000 on x86. It holds a
group root, two display-list children (one with a secondary list), vertices,
a switch and an I8 32x32 texture, with every reference at a non-zero
segment offset. `calloc`, `malloc`, `realloc` and `free` are wrapped onto an
arena at 0x900000000 (0xA0000000 on x86). The game's
`load_object_fill_header` loads the file. The test then checks:
- every node link, the switch, the group's child, vertices, `BaseAddr` and
  the texture record;
- on x64, that every record is a host allocation above 4 GB and the file is
  unchanged; on x86, the exact in-place addresses;
- the game's `modelIterateDisplayLists` over the loaded graph: on x64, three
  whole host display-list pointers above 4 GB inside the model's own
  storage, each holding its own packets; on x86, the three segment tokens;
- `sl_texref_resolve("nintendo.logo_i8")`: all 1024 texels must be the
  file's;
- for a copied header, x64 must refuse and x86 must serve it from the file;
- on x64, that the promotion symbols are absent from the objects, that
  subdraw's message uses `%p`, and that `sub_GAME_7F074790` passes `%rcx`
  whole; on x86, that the promotion symbols are present.

Results:
- Objects built from the pre-change sources fail on x64:
  - every resolved texel but four is wrong (0x3fc of 1024);
  - the copied header is served from the wrong base instead of being
    refused;
  - the eight promotion symbols are present;
  - the message uses `0x%X`;
  - the pointer is passed through `cltq`.
- On those same objects the loaded graph and the display-list walk pass:
  the Win64 decoder was already full width.
- On x86, both the pre-change and the changed objects pass.

**Still low-address in model.c.** The x64 sweep's 12 remaining warnings:
- 1608, 1613, 1620, 1625: `sub_GAME_7F06DEC0(..., model->unk34 ...)`;
- 2848: `animflipfunc = callback`;
- 5190, 5199, 5217, 5223: `sub_GAME_7F0737FC(data, ...)`;
- 5772: `return modelFind...(...)`;
- 5828, 5835: `loadAnimationFrame`, where `dest` is already `uintptr_t` on
  Win64 and the source is a ROM offset (`s32`).

None is on the model-file load path, and they have not been classified
further. The decoder's records are `calloc`'d by the CRT, not taken from the
game heap.

### Tank entry-polygon edge count (2026-12-04)

**Format.** "Setup File Microcodes and Paths/objects/object block types.txt",
type 0x2D (tank), lists 0x80 within the standard object block, with the tank's
own fields from 0xD8 (ammo, at most 0x32). "Objects and Attributes/Expansion/
2D Tank/2D tank object expansion.txt" (7F004814) does not write 0x80. The
setup files hold zero there, and `sl_setup_tank_decode` refuses a non-zero
word.

**Classification: an edge count, not an address.** `TankRecord.collision`
was declared `collision_data *`, but nothing stores an address in it:
- Writer: the tank render (propobj.c, the `PROPDEF_TANK` arm) calls
  `sub_GAME_7F03F540(bbox, mtx, &tank->rect, (collision_data *) &tank->collision)`.
  Through `sub_GAME_7F03ECC0` (chrprop.c) that stores `collision->edges`,
  the number of points in the entry box's projected hull, into the word
  itself, and the points through the `rect` argument. For a level box the
  count is 4. For a pitched box it is more (6 measured), and points past the
  fourth go into the words after `rect`, as on the cartridge.
- Reader: `bondviewCalcUpdatePlayerCollision` (bondview2.c) passes
  `(s32) tank->collision` as `chrpropTestPointInPolygon`'s edge count over
  `&tank->rect`. The result sets `g_BondCanEnterTank`.

`collision_data` is `{ s32 edges; coord2d polygon[8]; ... }`, so the cast in
the writer treats the field as `edges` and `rect` as `polygon`. That holds
when the field is 4 bytes and `rect` directly follows it.

Absence search:
- `grep -rnE "(->|\.)collision\b" src` finds only bondview2.c (the reader),
  propobj.c (the writer), sl_swap_setup.c (the x86 byte swap, `SW32`) and
  sl_setup_decode_objects.c (the zero check).
- `grep -rnE "(->|\.)rect\b" src` finds the same reader and writer.
- No other `TankRecord` or `PROPDEF_TANK` site reads the field.
- `SlSetupHostTank` is used by prop.c's layout asserts,
  sl_setup_prop_sequence.c, test-setup-decode-objects.c and
  test-setup-wire-rom.py.

**Before.** On Win64 the field was an 8-byte pointer slot and `rect`
followed it by 8 bytes. The writer still stored the count in the slot's low
half, and the reader's `(s32)` read that half back, so entry worked. It
worked by accident: the declared type described an address that never
existed, and the layout did not match the `collision_data` overlay.

**Converted.**
- bondtypes.h: natively `TankRecord.collision` is `s32`, with `rect` at
  +4. The cartridge declaration is kept under `#ifdef __sgi`. The reader's
  `(s32)` cast is now a no-op, and the writer is unchanged.
- sl_setup_decode_objects.h: `SlSetupHostTank.collision` is `signed int`.
  The ctypes mirror in test-setup-wire-rom.py is `c_int`.
- prop.c: an x64 assert that the field is as wide as `collision_data.edges`
  and that `rect` follows it by `offsetof(collision_data, polygon)`.
- No file format, serialized field, decoder rule or cartridge behaviour
  changed.

Equivalence evidence:
- All 314 cartridge-side C files are byte-identical in the cartridge view.
- In the native x64 and x86 views, bondview2.c, propobj.c, prop.c,
  sl_setup_decode_objects.c and sl_setup_prop_sequence.c differ only in the
  field declarations and, on x64, prop.c's assert.
- On x86, `.text` is identical for chrprop.o, propobj.o and prop.o. In
  bondview2.o one 30-byte hunk differs in register allocation only: the same
  0x80 word, `rect` at 0x84 and player position reach the same argument
  slots, and the code size is unchanged.
- In the x64 width sweep, bondview2.c drops from 7 warnings to 6 (the
  reader). propobj.c (8), prop.c (2) and chrprop.c (1) are unchanged.

**Test.** `tools/windows/test-tank-collision.ps1` links the game's own
`bondview2.o` and `chrprop.o` with a fixture built from the game headers. The
tank record, prop, model and player sit at 0x700000000 on x64 and
0x90000000 on x86. The fixture fills `rect` and the eight words after it
with a sentinel, runs the tank render's call with a real bounding box and
matrix, and counts the hull points stored. Then the game's
`bondviewCalcUpdatePlayerCollision` runs to its entry decision. Scenarios:
- `layout`: the field is 4 bytes and `rect` follows it by 4;
- `inside` and `outside`: a level box, 4 edges, entry and no entry;
- `rotated`: a 90-degree box, one point in and one out;
- `tilted`: a pitched box, more than 4 points, and the field equals the
  points stored;
- `unset`: the file's zero, no entry for a point inside `rect`.

Each scenario also checks the tank prop, the early return, and that the
ammo and firing words are untouched. An address in the field would fail the
count checks: a host address above 4 GB is not 4 or 6.

Results:
- The changed objects pass on x64 and x86.
- Objects built from the pre-change sources pass every behaviour scenario
  on both architectures. On x64 they fail `layout`: the field is 8 bytes and
  `rect` follows it by 8.

### High-heap probe (2026-12-04)

`sl_native_heap` keeps the 16 MB game heap in `[0x10000000, 0x80000000)`.
Every path that still carries a heap address through 32 bits depends on
that. To find those paths by running the game, a diagnostic placement puts
the heap above 4 GB.

**The diagnostic placement.**
- It is compiled only when `SL_DIAG_HIGH_HEAP` is defined. Build it into its
  own tree:
  `SL_TRACE_DEFS=-DSL_DIAG_HIGH_HEAP tools/windows/build.ps1 -Architecture x64 -DiagOut <name>`.
- It is active only with `SL_HEAP_HIGH=1`. It commits the heap at the first
  free 16 MB from 0x200000000 and prints the base.
- If nothing above 4 GB can be committed, the process exits with status 7.
  It never falls back to a low placement, so a run that reports a high heap
  had one.
- The default build does not contain the block. `sl_ultra_shim.c` preprocesses
  identically before and after in the native x64 and x86 views, and the default
  executables contain no `SL_HEAP_HIGH` string.

**First fault: texture row padding.** On the Dam stage boot (headless, seeded,
heap at 0x200000000) the game faulted:
- a WRITE at 0x9d738, in `texAlignIndices` (image.c), called from
  `texInflateZlib`;
- `texAlignIndices` pads each row of palette indices to 8 bytes by rounding
  the output pointer through `u32`;
- the first row went to the pool at 0x20009d738, and every later row went to
  the low half.

`texReadUncompressed`, in the same file, had already been converted to round
at `uintptr_t`. `texAlignIndices` now does the same natively. The cartridge
text is kept under `#ifdef __sgi`.

Evidence:
- All 314 cartridge-side C files are identical in the cartridge view.
- In the native views, image.c differs only in that line.
- On x86, `image.o`'s `.text` is identical before and after.
- On x64, only `texAlignIndices` changed: `add $0x7,%eax; mov %eax,%eax`
  became `add $0x7,%rax`.
- `tools/windows/test-tex-align.ps1` links the game's `image.o` and pads a
  CI8 20x6 and a CI4 13x5 block into 0x20009d738 (0x9009d738 on x86). A
  vectored handler reports any stray write.
  - The pre-change x64 object faults at 0x9d750 in both scenarios, which is
    the second row's low half.
  - The changed object passes on x64 and x86, and the pre-change x86 object
    passes.

**After that fix.** All runs used the same diagnostic binary, with the heap
low (the default placement) or high:

| run | heap low | heap high |
|---|---|---|
| headless, title (stage 90), 600 frames | exit 0 | exit 0; state trace byte-identical to low |
| headless, Dam (33), 600 frames | exit 0 | exit 0; state trace byte-identical to low |
| windowed, title, 160 frames, frame 100-104 capture | census and capture equal | equal |
| windowed, Dam, frame 1 census | 5875 commands, 3181 triangles | 1633 commands, 6 triangles; 258142 of 307200 pixels differ |
| windowed, front-end route (`SL_AUTO_ROUTE=runway`): title, mode, mission, difficulty, briefing, Runway | route done; rooms wanted 2010, drawn 2010 | route done; rooms wanted 2009, drawn 0 |

The headless state trace does not cover room loading, because the rooms are
loaded only when the frame is drawn.

**Divergence: no room loads.** With the heap high, `bgRenderRoomPrimary`
requests every visible room and `bgLoadRoomModelData` runs (`SL_ROOM_DBG`:
`primary-no-load` equals `want`, no budget exhaustion). No room is ever
marked loaded.

The room loader takes its memory from mema (`src/mema.c`), and mema keeps
every address as a 32-bit integer:
- `memaspace.addr` and `g_MemaHeapStart` are `s32`;
- `memaAlloc` returns `(void *)` of an `s32`;
- `_memaFree` and `memaRealloc` take `s32`, and `memaGrow` takes `u32`;
- 0 marks an empty slot.

Measured:
- In the windowed stage boot, mema's region is the STAGE bank's base, so the
  heap's base. A temporary diagnostic print (since removed) showed the first
  room buffer at the heap base, 0x4c420000, with the heap low.
- With the heap at 0x200000000, the region's `s32` is 0, the empty-slot
  value. The same print showed `allocsize 0` and `data NULL` for every room,
  so `bgLoadRoomModelData` leaves at `data == NULL`. No memory is written.
- The game's `mema.o`, driven directly with a region at 0x200000000, gives
  `memaGetLongestFree() == 0` and `memaAlloc() == NULL`.
- With the region at 0x2001c9068 (the STAGE bank's last allocation in the
  headless crash run), it returns 0x1c9068: outside the region, in memory
  that is not mapped there.

So the outcome depends on where the region lands. Either nothing loads, or
the loader receives a wild low pointer. mema is runtime bookkeeping only:
no file or serialized structure contains it.

**Still low-address-dependent.**
- mema (measured above). Converted in "mema at full width" below.
- Everything after mema on the room path had not run with a high heap at
  this point. The next section's runs cover it.
- The decomp files and earlier slices list the unconverted paths:
  `image_bank.c`, `bg.c`, `stan.c`, `propobj.c`, `init*.c`, `crash.c`,
  `chrai.c` and the remaining `model.c`, `bondview2.c` and `propobj.c` sweep
  warnings. None of them faulted in these runs. That is not evidence that
  they are full width: each run covers only the frames and levels named
  above.

The default placement is unchanged. These runs do not show that the heap
can move, or that the build is ready to release.

### mema at full width (2026-12-04)

**What changed.** Natively, mema (`src/mema.c`) now holds host addresses at
full width. The cartridge text of every changed line is kept under
`#ifdef __sgi`.
- `memaspace.addr` and `g_MemaHeapStart` are `uintptr_t`.
- These are `uintptr_t` too:
  - the `memaAlloc` and `memaSwap` locals;
  - `memaDefragPass`'s running address;
  - `_memaFree`'s address;
  - `memaGrow`'s address, local and return value;
  - `memaRealloc`'s address;
  - the address argument of `mema7000A2F8`'s callback.
- The end markers are `MEMA_END`, all ones at the pointer's width. On the
  cartridge they are 0xffffffff, the largest u32. The `curr->addr == -1` tests
  still match them. The three `== 0xffffffff` tests and the two assignments
  use `MEMA_END`.
- `memaSearch` orders addresses without the `(u32)` casts. Its order stays
  unsigned: the cartridge compares as u32, and native code compares as
  `uintptr_t`.
- `_memaFree` takes the offset into the region at full width. Its slot
  arithmetic is covered in "mema free-slot arithmetic" below.
- Sizes, slot count, empty-slot value 0, allocation order, best-fit scan,
  merge and defrag passes are unchanged.
- mema.h's `memaRealloc` prototype, bg.c's local prototype and its
  `(s32)data` argument, and the `test-roomload-fail.c` stub take the address
  as `uintptr_t`.
- A whole-tree search for `memaRealloc|memaGrow|_memaFree|memaAlloc|memaFree|memaReset`
  in `src` finds no other callers.

**Equivalence.**
- All 314 cartridge-side C files are identical in the cartridge view.
- The native views differ only in the lines above. boss.c differs through
  mema.h's prototype.
- On x86, `bg.o` and `boss.o` have identical `.text`.
- On x86, `mema.o` differs in register use and moves only. Every function
  keeps the same set and count of conditional jumps, so no compare changed
  signedness.

**Test.** `tools/windows/test-mema.ps1` links the game's `mema.o` and runs
one script in several arenas. The script covers:
- reset;
- best-fit allocation;
- a free into its computed slot, and the exact fit reused;
- grow in place and shrink through `memaRealloc`;
- the defrag result after freeing everything (the cartridge leaves the
  longest space at 0x35f00 of 0x40000);
- allocations that reach the end markers;
- a grow with no space after the block;
- `mema7000A2F8`'s walk over the table's 508 slots.

Every result is checked at its exact offset from the region base. The
expected values are the cartridge algorithm's: the pre-change x86 object
reproduces them all.

Arenas:
- x64: 0x20000000; 0x200000000; 0x2001c9070; and 0xfffe0000, which crosses
  4 GB;
- x86: 0x20000000 and 0x90000000.

Results:
- The pre-change x64 object passes only the low arena.
  - At 0x200000000 every allocation is NULL and the longest space is 0.
  - At 0x2001c9070 the allocations come back at 0x1c9070.
  - At 0xfffe0000 they come back sign-extended to 0xfffffffffffe0000.
- The changed objects pass every arena on x64 and x86.

**High-heap result.** These runs used the `highheap-r132` diagnostic build
(see "High-heap probe" above), comparing the heap low (the default
placement) against `SL_HEAP_HIGH=1` (0x200000000):

| run | result |
|---|---|
| headless title and Dam, 600 frames | state traces identical |
| windowed, 21 stages (the parity set), 160 frames each | frame-1 display-list census and frame 100-104 capture identical on every stage |
| windowed Dam, frame 1 | 5875 commands, 3181 triangles in both (r131 high: 1633, 6) |
| windowed front-end route to Runway, `SL_VI_CATCHUP=0`, fixed seed, 3600 frames | state trace identical for low, a second low run and high; rooms 2501 wanted, 2501 drawn in each |
| windowed replays of `tools/trace/inputs/dam.input` and `facility.input`, 1800 frames | state traces identical; rooms drawn 6278 (Dam) and 2307 (Facility), none left unloaded |

No divergence was found in these runs.

**Still not established.** The default placement is unchanged and stays
pinned. These runs cover 21 stage boots, two short replays and one menu
route. They do not show that the heap can move, or that the build is ready
to release.

Unconverted sites that carry heap addresses in 32 bits remain on paths these
runs may not reach:
- the remaining sweep warnings in `bg.c`, `image_bank.c`, `stan.c`,
  `propobj.c`, `chrai.c`, `model.c` and `bondview2.c`;
- the `init*.c` and `crash.c` files.

### mema free-slot arithmetic (2026-12-04)

**The cartridge arithmetic.** `_memaFree` records a free space near slot
`offset * (ALLOCATIONS_LENGTH-1) / size`, which is `offset * 508 / size` on
this version, and forms the product as an `s32`. The product passes 2^31 once
the offset passes 0x408103 (about 4.2 MB). The index then goes negative, and
the space is written before the table.

**The stage regions never get there.** boss.c sizes mema's region from the
stage's `-ma` value in `memallocstringtable`, in KB. The largest is `-ma400`,
0x64000.
- The native PI token probe (`osPiReadIo` at 0xFFB000) reads as empty.
- A tree-wide search of `src` for `tokenSetString` and `-ma` finds no other
  source.
- Measured with a stderr print in `memaReset`, in a copy of the tree:
  - the 21 parity stages get 0x400 (title) to 0x57800 (Surface 2, `-ma350`);
  - every stage's offset × 508 stays below 2^31.

**What changed natively.**
- The product is formed at 64 bits. For every offset where the `s32` product
  is defined, this gives the same index.
- An address outside the region has no slot, so `sl_fatalf` stops the
  process. On the cartridge, a free at the region's end indexes the end
  marker, and a free below the base lands in slot 0.
- The cartridge text is unchanged under `__sgi`.
- mema.h's native `memaRealloc` declaration names its sizes in the
  definition's order: `oldsize`, then `newsize`.

**Test.** `tools/windows/test-mema.ps1` adds three kinds of scenario.
- A large script sizes every block in units of the region / 256, so each slot
  hint is the same at every region size. It runs:
  - in 16 MB regions at 0x20000000, 0x200000000 and 0xff800000 (crosses 4 GB)
    on x64;
  - in 16 MB regions at 0x20000000 and 0x90000000 on x86;
  - scaled to 256 KB (`large-scaled`).
- The large script frees at 64/256 of the region (0x400000, below the
  overflow) and at 65/256 (0x410000, above it), plus a block at 80/256 and a
  `memaRealloc` tail at 160/256. It checks:
  - the slot each free lands in (127, 128, 158, 317);
  - each space's reuse;
  - the end markers;
  - two grows with no space;
  - the merge after freeing everything;
  - the walk.
- `outside-end` and `outside-below` free just past the region's end and just
  below its base. They pass only when the process stops through `sl_fatalf`.
  The last in-range byte lands in slot 507.

Results:
- The pre-change x86 object passes `large-scaled`, where its arithmetic is
  exact. The expected slots and offsets are therefore the cartridge
  algorithm's.
- In the 16 MB regions, the previous objects (x64 and x86), and the pre-r132
  x86 object, record the free at 0x400000 in slot 127. They then fault on the
  free at 0x410000: index -127, 2032 bytes before the table on x64.
- The changed objects pass every scenario on x64 and x86.

A separate differential ran 96 (size, seed) pairs of 20000 random
allocations, frees, reallocations, defrag passes and walks.
- Sizes: 0x64000, 0x57800, 0x400 and 0x400000. All are below the overflow.
- The transcripts, as offsets from the base, are identical across all runs:
  - the pre-r132 x86 object;
  - the previous x86 and x64 objects;
  - the changed x86 and x64 objects, at bases 0x20000000, 0x90000000,
    0x200000000 and 0xffff0000.

**Equivalence.**
- All 314 cartridge-side C files are identical in the cartridge view.
- `bg.o` and `boss.o` `.text` are unchanged on x64 and x86.

**High-heap result** (`highheap-r133`, heap low against `SL_HEAP_HIGH=1`):

| run | result |
|---|---|
| windowed, 21 parity stages, 160 frames each | frame-1 census and frame 100-104 capture identical on every stage |
| windowed front-end route to Runway, 3600 frames | state trace identical for low, a second low run and high (the same trace as in the previous section) |
| windowed replays of all 20 mission inputs (`tools/trace/inputs/<mission>.input`), 1800 frames each | state trace and room counters identical for low and high on every mission; Dam and Facility traces match the previous section's; no run reached the new stop |

In three replays some wanted primary rooms were not loaded when drawn, the
same in low and high. Summed over frames (`SL_ROOM_DBG` `primary-no-load`)
they were Silo 2, Cradle 51 and Aztec 1. These runs do not show the cause.

The default placement is unchanged. These runs do not show that the heap can
move, or that the build is ready to release.

### Global image bank (2026-12-04)

**Format.** Per "load global image bank.txt" and "image declarations.txt":
- The bank is 0x1400 bytes at ROM 0x29D160.
- The first 0xAC8 bytes are the 17 `globalDL_*` display lists.
- From `s_genericimage` (segment-2 offset 0xAC8) to 0x13F8 there are 196
  0xC-byte declarations. Only the leading u32 of each is word data. It holds
  the image ID, then the update word once the image is loaded.
- Eight bytes of padding follow.

Natively, `_GlobalimagetableSegmentStart`/`End` bound a real 0x1400-byte
buffer in the executable. The `s_*` and `globalDL_*` symbols are absolute
values 0x02000xxx, i.e. segment-2 offsets (`tools/native/gen_segments.py`).

**Every narrowing in `image_bank.c`, from the x64 sweep (56 warnings):**

| site | class |
|---|---|
| `texReset` size, `(u32)&_GlobalimagetableSegmentEnd - (u32)&...Start` (2) | Host addresses of the executable's buffer. The modular difference is exact (0x1400), and above 4 GB in every x64 run. |
| `(u32)&s_*`, `(u32)&globalDL_*`, the declaration offset (49) | Segment-2 wire offsets: exact. |
| `texLoadFromDisplayList(globalbank_rdram_offset + ...)` (1) | The callee is undeclared here. In the object, each of the 17 calls forms the address at 64 bits and passes a zeroed pool. |
| `texLoad((s32 *) ...)` on generic, smoke and scattered records (3) | The intentional 32-bit update word at offset 0 (see "Texture-address words"). |

`globalbank_rdram_offset` is the bank's host address minus 0x02000000, at
host width. Each record pointer is that value plus a segment-2 symbol.

**Consumers** (searched over `src`, `include` and `tools` for each of the 32
record names and `pGlobalimagetable`):
- Pointer uses only: `gunfire.c`, `explosion.c`, `glass.c`/`glass2.c`,
  `sky.c`, `radar.c`, `front.c`, `propobj.c`, `sl_watch_pointer.c` and
  `sl_world_assets.c`.
- `explosion.c` sets segment 2's base from `osVirtualToPhysical(pGlobalimagetable)`.
  Its object stores all 64 bits at 3 of 3 sites.
- `gunfire.c`'s ammo-icon offsets are held in `uintptr_t`.
- `front.c` reads `mpcharselimages[].index` as a texture number. `texSelect`
  takes an index below `NUM_TEXTURES` as a number and resolves anything else
  through `sl_texword_addr`.
- `propobj.c`'s `(u32)screen->tconfig < 100` sees one bank record,
  `crosshairimage`. That is the 4 KB-aligned bank plus 0xD2C, so its low bits
  are never below 100.

No native pointer-width defect was measured, so no game source changed.

**Test.** `tools/windows/test-texture-words.ps1` adds a `records` scenario on
the game's own objects, with the bank and the texture pool above 4 GB on x64.
- Each of the 32 globals equals the bank plus its segment-2 offset. Together
  they tile 0xAC8..0x13F8.
- With segment 2 set as `explosion.c` sets it, the renderer's `tex_operand`
  resolves every record's and every list's segment-2 address to the host
  record.
- `texSelect` on all 196 declarations, by group, reads the fields through the
  pointer and loads the image. Its `G_SETTIMG` operand, the update word and
  the renderer's resolution all name the loaded data. On x64 that is through
  a handle, with the data above 4 GB.

On i386, the static `tex_operand` takes its operand in `%eax`. The test
declares it `regparm(3)`, and the script checks the object's entry.

Results:
- x64 passes 36 of 36 checks, x86 34 of 34.
- An unmodified recompile of `image_bank.c` with the build's flags is
  text-identical to the build object, and passes.
- A copy whose bank offset is narrowed to 32 bits faults in the `bank` and
  `records` scenarios.

**High-heap result** (`highheap-r134`, heap low against `SL_HEAP_HIGH=1`, one
capture every N input records, compared pixel for pixel):

| run | state trace | captures |
|---|---|---|
| `facility-fire.input`, records 0-1700 every 10 | equal | 170 of 170 identical; impacts, sparks, muzzle flashes, smoke and the ammo HUD visible |
| `facility-gas.input`, records 0-11300 every 40 | equal | 188 of 188 identical; impacts, smoke, a full-screen explosion and then the health ring visible |
| front-end route to Runway, records 0-4000 every 30 | equal | 61 of 61 identical; title, intro, mission and watch menu |
| the same route, records 300-900 every 4 | equal | 150 of 150 identical; file-select and briefing folder screens |

The captures show what was drawn; the state traces show only that the
simulation agreed. The multiplayer-only records (radar, character and stage
select) and the monitor, sky and glass records are covered by the `records`
scenario, not by a windowed run. The default placement is unchanged. These
runs do not show that the heap can move, or that the build is ready to
release.

### Clipping (stan) files (2026-12-04)

**Format.** Per "Clipping (stan) Files/clipping files.txt" and "tile
roving.txt":
- The file opens with a list of 32-bit offsets: the first is NULL, the second
  is the first tile, and a NULL ends the list.
- The tiles follow, each 0x20-0x58 bytes depending on its point count.
- An edge's connection value is (tile offset - first tile + 0x80) / 8.
- A NULL tile header ends the tile list.

The loaders differ by build:
- **Win64:** `bg.c` loads the file through `stanNativeLoadFile`. It validates
  the file with `sl_stan_wire_scan` and decodes the offsets into a separate
  native pointer table in the stage bank, then swaps the tiles in place.
- **Win32 and the cartridge:** `sl_stan_file_swap`, `stanDetermineEOF` and
  `stanLoadFile` promote the offsets in place. Natively these three are
  reached only from `bg.c`'s non-`_WIN64` branch (searched over `src` and
  `tools`).

**Classification** (x64 sweep of `stan.c`: 20 warnings; x86: 14):

| site | class |
|---|---|
| `stanDetermineEOF` `(s32)` arithmetic, `stanLoadFile` (including the undeclared `tokenFind`) | Win32 and cartridge only; exact at 32 bits. |
| `ptr_firstroom_0 = (s32)(uintptr_t)regions[0]` | Diagnostics only. Its readers are `#ifdef DEBUG`, which no native build defines. |
| tile links: `standTileStart + link * 8` in `stan.c`, `bondview2.c` (8-byte `dummy_struct`) | The link is a wire value; the base is a full pointer. Exact. |
| `stanIsSpecialBit1Set`, `stanCheckLinkedSpecialTile`, `stanTileDistanceRelated` | Already two typed words (`StanSpecialTileFlags`) under `_WIN64`. |
| pad and bound-pad `stan` slots | Native setup slots, full width. |
| incompatible-pointer warnings (`stanMatchTileName`, `sub_GAME_7F0B31A4`, callback B) | Same-width pointer types. `sub_GAME_7F0B31A4` and `sub_GAME_7F0B2F00` have no callers. |

**Defect: `bgRoomCalcBB`'s stan test.** For a room with no point table,
`bg.c` takes the room's bounds from the stan data when the room has a first
stan tile. The cartridge writes that null test as
`(s32) firststaninroom[room] != x % 1`. The x64 object loaded the 64-bit
pointer and then tested only `%eax`, so a first tile at a multiple of 4 GB
read as "no stans". Under `_WIN64` the test is now
`firststaninroom[room] != NULL`.
- The x86 `bg.o` text is unchanged.
- In the x64 object, after addresses are normalized, only `test %eax,%eax`
  became `test %rax,%rax` (plus one alignment `nop`).

**Tests.**
- `tools/windows/test-roomload-fail.c` (run by `roomloadtest.py`, real `bg.c`)
  adds the no-point-table case with no tile, an ordinary tile, and a tile on a
  committed page at 0x100000000. The pre-change `bg.c`, passed with `--bg`,
  fails the 4 GB case; the changed one passes.
- `tools/windows/test-stan-native.ps1` extracts all 27 clipping files from the
  ROM into a scratch folder that is removed after a pass. It links the built
  `stan.o` and `sl_stan_wire.o`:
  - on x64, it loads each file into a stage arena at 0x700000000 through
    `stanNativeLoadFile`;
  - on x86, it loads each file in place through the Win32 path, as the oracle.
- Each file's transcript records:
  - the region offsets, the tile-list bounds, and the rooms' first tiles and
    bounds;
  - for the first 400 tiles of each file (10,011 in all): the name lookup,
    midpoint height, tile below, rooms within 100, special-tile flags and
    `stanTestVolume`;
  - for each linked edge (23,267): a tile walk and `stanTestLineUnobstructed`
    to the neighbour.
- The x86 and x64 transcripts are identical (64,840 lines). Every pointer the
  x64 loader and queries produced lies inside the file above 4 GB.
- An unmodified recompile of `stan.c` is text-identical to the build object.
  A copy whose region table keeps only the low 32 bits faults on x64.

**Equivalence.** All 314 cartridge-side C files are identical in the
cartridge view.

**High-heap result** (`highheap-r135`, heap low against `SL_HEAP_HIGH=1`, a
capture every 60 input records):

| run | state trace | captures |
|---|---|---|
| `facility.input` | equal | 167 of 167 identical (vent crawl, impacts) |
| `dam.input` | equal | 134 of 134 identical (yard, stairs, barriers, guards) |

The diagnostic heap starts at 0x200000000, so no stan tile there lies at a
multiple of 4 GB. These runs could not reach the corrected test's failing
case. The default placement is unchanged. These runs do not show that the
heap can move, or that the build is ready to release.

### Background room and portal tables (2026-12-04)

**Format.** Per "Background File Data/background data.txt":
- The header holds the room table at 0x4, the portal table at 0x8 and the
  global visibility commands at 0xC. Each offset is 24 bits under a 0x0F
  scope byte.
- Room entries are 0x18 bytes. Each holds a position, then point-table,
  primary and secondary offsets. Sizes come from the next entry, and a dummy
  entry ends the table.
- Portal entries are 8 bytes: a polygon offset, two rooms and two control
  bytes. A NULL entry ends the table.
- The visibility command `64000000 0Fxxxxxx` names portal data by file offset.

The load paths differ by build:
- **Win64:** `load_bg_file` decodes the header, room table and portal table
  through `sl_bg_wire` into native tables in the stage bank. The room table
  keeps the wire tokens (`0x0Fxxxxxx`). Portal polygons become full-width
  pointers into the loaded prefix.
- **Win32 and the cartridge:** the file is promoted in place with
  `BG_SEG_TO_PTR`.

**Classification.** Searches over `src` found every consumer of the room
table. Each reader of a token masks it with `0x00ffffff` under `_WIN64`.
None of the 13 callees `bg.c` declares implicitly returns a pointer (`bool`
is `s32`).

| site | class |
|---|---|
| `sub_GAME_7F0B37EC` `(u32)ptr < (u32)end` | `__sgi` only. Native code compares the whole pointers into the static `specialportalarray`. |
| `s_bound_info.next` (`sub_GAME_7F0B39BC`) | Carries only the s32 flag parameter and is read back as int. Exact. |
| `load_bg_file` prefix size from `pPointTableBin` | The non-`_WIN64` branch. Win64 takes `prefix_bytes` from `sl_bg_wire_header_read`. |
| `csize_*` = `(s32)` token differences | Differences of wire offsets on Win64. Exact. |
| header words 0xC/0x10 through `BG_SEG_TO_PTR` | The `_WIN64` macro adds the masked offset to a full-width base. |
| visibility type 100 (`ENVIRONMENTDATA_ALT`) | `getIndexOfPORTALID(uintptr_t)` compares whole pointers and stores an s32 portal index. After load, the command stream holds only indices. |
| `i = (s32) &D_800442FC[portalnum]` | `VERSION_EU` only. The US function uses `u8 *visited_depth`. |
| `PortalCache` against `unk_portalstruct` | Both are 20 bytes with no pointers. |
| `texLoadFromGdl(..., (Gfx *)expanded_size, ...)` | The Win32 room path only. Win64 uses the bounded writer. |

No native defect was found in this domain.

**Test.** `tools/windows/test-bg-native.ps1` extracts the ROM's 25 background
and 27 clipping files into a scratch folder that is removed after a pass. It
links the built `bg.o`, `sl_bg_wire.o`, the room display-list objects, the
clipping objects, `matrixmath.o` and `sl_ported_asm.o`.

For each of the 28 `levelinfotable` entries with files, it runs
`load_bg_file`:
- x64: the stage bank at 0x700000000 and room blocks at 0x900000000;
- x86: low memory, through the Win32 path, as the oracle.

The transcript records:
- the room table, its sizes and bounds;
- the portal table: polygon offsets, rooms, control bytes, ordered points
  and plane metrics;
- the visibility commands with resolved portal indices;
- crossing queries between each portal's rooms;
- every room loaded and released through `bgLoadRoomModelData`, with vertex
  bytes, packet counts and batch bounds;
- 96 viewpoints per level, drawn from the game's RNG (`randomGetNext`) with
  its state set to the level seed: `SL_RNG_SEED` when given, otherwise the
  native boot state `0x00000000000f4241`.

At each viewpoint, `bgRoomVisibilityRelated` walks the current room through
a step across one of the room's portals. `bgDetermineVisibleRooms` then
traverses from it with a fixed 320x240, 60-degree camera. The transcript
records the marked rooms, portal visit depths, the portal screen cache and
the visible list.

Results:
- The x86 and x64 transcripts are identical at both seeds tried
  (`0x...0f4241` and `0x...3231b8a1`), at 15,795 lines each.
- Every pointer the x64 load produced lies inside its arena above 4 GB.
- At the boot seed the viewpoints mark 1-39 rooms (3.8 on average) and
  descend through up to 287 portals. 192 of them change the current room.
- An unmodified recompile of `bg.c` is text-identical to the build object
  and passes. Copies that keep only the low 32 bits of the portal polygon
  pointer, or of the visibility list pointer, fault on x64.

The traversal is tested headlessly, from seeded viewpoints. Windowed
play-throughs of recorded inputs are not used as evidence here: a single
state-hash tick that differs between two such runs cannot be resolved
without slow reruns, and recorded inputs reach few rooms.

**Equivalence.** All 314 cartridge-side C files are identical in the
cartridge view, and `bg.o` is text-identical on both architectures.

The default heap placement is unchanged. None of this shows that the heap
can move, or that the build is ready to release.

### Prop, object and weapon host pointers (2026-12-04)

**Format.** Per "Setup File Microcodes and Paths/objects/object block types.txt",
the monitor record's runtime block is four-byte fields: `0x80` the animation
routine pointer and `0x88` "monitor image# or p->image header" - one slot that
holds either a small image number or an image-table pointer. The same file's
per-type tables, and "Action block microcode/Action Block Types.txt" for record
length, govern the propdef records `propobj.c` reads.

Per "Actor-Specific Data and Animations/Animation/7F000A00 - expand animation
table entries.txt", the animation table's +0 word is relocated by adding the ROM
base 0x124AC0 ("offset->ROM address"), so `ModelAnimation.address` is a ROM
address and not a host address. `initanitable.c:297` refuses a decoded entry
whose ROM term exceeds `INT32_MAX`, so natively it is always below 2 GB.

**Audit.** `propobj.c` and seventeen direct object, model and weapon consumers
were compiled for both architectures with the decomp class's own flags, `-w`
replaced by the width warnings. Twelve `-Wpointer-to-int-cast` or
`-Wint-to-pointer-cast` diagnostics appear on x64 at nine source lines and none
on x86, where a pointer and an `s32` are the same width. The twenty x64
`-Wint-conversion` sites with a pointer on one side were classified with them.

| site | class |
|---|---|
| `propobj.c:9959` `(s32) hitnode`, `chrprop.c:1374`, `chr.h:298` | **Native pointer defect.** Corrected below. |
| `propobj.c:15165` `(s32)s0->Vertices != (s32)*new_var` | **Native pointer defect.** Corrected below. |
| `gunfire.c:4063`/`4067` into `u32`, dereferenced at `4070` | **Native pointer defect, not corrected here.** See the barrier below. |
| `propobj.c:7204` `(u32)screen->tconfig < 100`, `:7206` `monitorimages[(s32)screen->tconfig]` | Numeric ID/index. The discriminator over the note's own `0x88` slot. Its only two writers are `propobj.c:7016`, a 0-99 image number, and `gunfire.c:1621`, `crosshairimage`, which `image_bank.c:177` takes from `mempAllocBytesInBank(MEMPOOL_STAGE)`. The value is therefore in the game heap and the cast is exact at the current placement, not by construction. |
| `propobj.c:258` `save_img_index_to_obj_ani_slot(screen, SL_MON_NUM(m))` | Numeric ID/index. The image number the `0x88` slot allows. |
| `propobj.c:7692`, `:7810` `(int) obj->model` | Native-only diagnostic. Both sit in `#ifndef __sgi` blocks behind `SL_PROP_DBG` and `SL_TABLE_DBG`; the narrowed value is printed and never dereferenced. The column is not a model id on either architecture. |
| `lightfixture.c:396`, `:421` `((u32)vertex - (u32)g_BgRoomInfo[r].vertices) >> 4` | Numeric ID/index. A pointer difference taken modulo 2^32, which equals the exact difference for two addresses in one vertex block, so x86 and x64 compute the same index. |
| `model.c:5828` `romCopy((void *) dest, (void *) source, size)` | Cartridge ROM address. `dest` is already `uintptr_t`; `source` is the ROM address above. |
| `model.c:5800` `anim->address & 0x80000000` | Unreachable legacy path. The decoded entry's ROM term is bounded below `INT32_MAX`, so the KSEG0 branch cannot be taken natively. |
| `model.c:5190`, `:5199`, `:5217`, `:5223` pass `data` through `s32 param_1` | Unreachable legacy path. All four callees (`model.c:4578`, `:4844`, `:4850`, `:5162`) have empty bodies, so the narrowed value is never read. |
| `model.c:5772` returns `u32` as `u32 *` | Unreachable legacy path. `sub_GAME_7F07549C` has no caller; `grep -rn sub_GAME_7F07549C src/` finds only its definition. |
| `model.c:2848`, `:5835` | Already full width: both ends are `uintptr_t` from the animation-table slice. |
| `gunfire.c:1944` passes `s32` as `Gfx *` and `Mtxf *` | Unreachable legacy path. `sub_GAME_7F0634D8`'s only caller is `sub_GAME_7F0634FC`, which the source marks unreferenced and which `grep -rn sub_GAME_7F063 src/` finds no caller for. |
| `prop.c:2386`, `:2408` `ailistFindById(pdef_veh->ailist)` | Cartridge wire data. The slot holds the setup record's AI-list number when it is read; the resolved `AIRecord *` is stored back at full width. |

**The defect.** `BulletHit.unk44` (`bondtypes.h:1692`) is a `struct ModelNode *`.
It is written only by `chrprop.c:1374`, from `chrpropAddBulletHit`'s parameter,
and read only by `propobj.c:10151` and `:10175`, which compare it at full width
against `obj->model->obj->Switches[3]` (the door) and `Switches[1]` (the CCTV's
glass, worth 100x damage and `objBreakCCTVGlass`). Its producers are
`propobj.c:9959` and `chr.c:3499`.

The parameter was `s32`. On Win64 the node is one of the records
`sl_model_decode_graph.c` allocates with `calloc`, which is not confined below
4 GB, so the hop truncated the address and the assignment then sign-extended it:
neither reader could match, and the two special cases could not fire. A
tree-wide search found no other writer or reader of the field.

**Converted.**
- `chr.h` and `chrprop.c`: the parameter is `SL_HOST_ADDR`. The assignment into
  the `ModelNode *` field is then lossless, and `chr.c:3499`, which passes the
  node with no cast, needs no edit.
- `propobj.c:9959`: the cast is `(SL_HOST_ADDR)`.
- `propobj.c:15165`: both sides of the collision-vertex identity test are
  `(SL_HOST_ADDR)`. That test can only fail one way - two different allocations
  whose low 32 bits agree read as one block and the prop is not freed.

`SL_HOST_ADDR` is `s32` under `__sgi`, so each line's cartridge text is what it
was.

**Test.** `tools/windows/test-propobj-ptrs.ps1` links the game's own
`chrprop.o` and `segments.o` and a fixture built with the game's headers, so the
fixture's call carries the width that tree's own prototype declares. Nodes are
committed in two arenas 4 GB apart: `ZN` at `0x700000000`, whose low 32 bits are
zero; `AN` and `BN` at the same offset into `0x700000000` and `0x800000000`,
different nodes with identical low halves; and `LN` with an ordinary low half.
Scenarios `carry`, `alias`, `lowhalf` and `controls` require the whole address to
be recorded, the readers' compare to match the node that was hit and no other,
and the eight other recorded fields and the slot choice to be unmoved.

On x64 the script also reads the code compiled for the collision-vertex line and
requires a 64-bit compare there and no 32-bit one. That site has no behavioural
scenario: its failure needs two live allocations sharing a low half, which the
harness cannot arrange through the function's real entry conditions.

Results:
- x64 and x86 both pass; 30 checks across the four scenarios, and the line
  compares with `cmp %rax,%rdx`.
- `chrprop.c` and `propobj.c` recompiled unchanged pass on both architectures,
  and their text equals the build objects'.
- Copies with the 32-bit cut put back fail on x64 - nine behavioural checks
  across all four scenarios, and the line compares with `cmp %eax,%edx` - and
  pass on x86, where `s32` is the whole width of a host address.

The scenarios are headless and seeded by construction. Windowed replays are not
used as evidence here.

**Equivalence.** All 314 cartridge-side C files are identical in the cartridge
view. `parity --audio` is OK on every stage, and `check_layering` reports 282
violations against its 282 baseline.

**The next barrier.** `gunfire.c`'s `gunTickHandState` holds a keyframe table in
the `u32` local `var_a0_2` (`:2730`) and passes it as
`Weapon1PTransformKeyframe *` to `gunSample1PTransform` (`:4070`). The tables are
`gun.c`'s `D_80034CA4` and `D_80034E0C`; in the built x64 executable they are at
`0x1402697e0` and `0x140269960`, under an image base of `0x140000000` whose
`DllCharacteristics` is `0x0100`, so neither `DYNAMIC_BASE` nor
`HIGH_ENTROPY_VA` is set and the addresses are fixed above 4 GB. The low half is
an unmapped address, and unlike every site above it is dereferenced rather than
compared. The path is the knife's slash-1 states. This was measured statically,
from the diagnostics and the linked image's symbols; it was not driven.

It is left here because the local is `u32`, and `SL_HOST_ADDR` is `s32` under
`__sgi`: using it would change the cartridge's type. The site needs either an
unsigned host-address type, which does not exist yet, or a native arm for the
local, inside a function whose local layout the matching build depends on.

**Still unresolved in this domain.** `propobj.c:7204`'s discriminator is exact
only while the global image bank is in the game heap. The two diagnostic prints
at `propobj.c:7692` and `:7810` still truncate what they print.

The default heap placement is unchanged. None of this shows that the heap can
move, or that the build is ready to release.

### The knife-slash keyframe tables (2026-12-04)

This is the barrier the section above left open, closed.

**The site.** `gunTickHandState`'s knife-slash arm picks one of `gun.c`'s two
raw keyframe tables - `D_80034CA4` for slash 1, `D_80034E0C` for slash 2 - into
the local `var_a0_2` and passes it to `gunSample1PTransform`, which walks and
dereferences it. The tables are `u32` arrays in `gun.c`, declared `extern u32
D_80034CA4[]` in `gunfire.c`, so the assignment is an array-to-pointer decay
into an integer and the call converts it back. The local was `u32`.

In the built Win64 executable the tables are at `0x1402697e0` and
`0x140269960`: `ImageBase 0x140000000`, `DllCharacteristics 0x0100`, so neither
`DYNAMIC_BASE` nor `HIGH_ENTROPY_VA` is set and they are always above 4 GB.
Unlike every site the previous section classified, the value is dereferenced
rather than compared, and it is a static rather than a game-heap allocation, so
the heap's placement cannot save it.

The compiled x64 code showed the cut directly. Before:

```
gunfire.c:4063   mov  0x0(%rip),%rax      # the table's address
                 mov  %eax,0x10c(%rbp)    # 32 of its bits are stored
gunfire.c:4070   mov  0x10c(%rbp),%eax    # 32 bits are read back
                 mov  %rax,%rcx           # and passed as the keyframe pointer
```

**All uses of the local.** A tree-wide search finds `var_a0_2` only in
`gunfire.c`: three declarations, one per `VERSION_US` / `VERSION_JP` /
`VERSION_EU` block of the same function, and three uses - the two assignments
and the one call. It holds nothing else: no count, index, flag or time is ever
put in it, so widening it cannot confuse numeric state with a host address.
`D_80034CA4` and `D_80034E0C` likewise appear only at their definitions
(`gun.c:134`, `:160`), their `extern` declarations (`gunfire.c:100`, `:101`)
and those two assignments.

**The type.** `SL_HOST_UADDR` (`include/PR/ultratypes.h`) is `SL_HOST_ADDR`'s
unsigned counterpart, for a host-address variable the decomp declares
unsigned: `u32` under `__sgi`, `uintptr_t` natively. A second macro is needed
because `SL_HOST_ADDR` is `s32` on the cartridge, and substituting it for a
`u32` would change the cartridge build's type.

No cast was added at either assignment. `(SL_HOST_UADDR)` would read as
`(u32)` in the cartridge view, which would change that file's preprocessed
source for no gain: the implicit conversion is already exact at the local's
new width. The three diagnostics the width sweep raises at these lines
therefore remain, but they now read `assignment to 'uintptr_t' ... from
'u32 *'` rather than `assignment to 'u32'`.

**Converted.** `var_a0_2` is `SL_HOST_UADDR` in all three version blocks, and
the selection carries a note saying why. Nothing else in the file changed. The
same code afterwards:

```
gunfire.c:4069   mov  0x0(%rip),%rax
                 mov  %rax,0x118(%rbp)    # the whole address is stored
gunfire.c:4076   mov  0x118(%rbp),%rax    # and read back whole
                 mov  %rax,%rcx
```

With frame offsets and symbol addresses normalised away, the whole x64
`gunfire.o` text difference is those three instructions, one fewer instruction
in total, a frame that grew from `0x1c8` to `0x1d8`, and one indexed frame
access that moved with it. The x86 text of `gunfire.o`, `gun.o`,
`matrixmath.o`, `matrixmath_misc.o` and `quaternion.o` is identical before and
after, because `uintptr_t` is `u32`'s width there.

**Test.** `tools/windows/test-gun-keyframe.ps1` links the build's own
`src_game_gunfire.o`, `src_game_gun.o`, `src_game_matrixmath.o`,
`src_game_matrixmath_misc.o`, `src_game_quaternion.o` and
`src_game_sl_ported_asm.o` with a fixture built from the game's headers, under
the game's own `-no-pie`, so the test executable has the same image base and
the same `DllCharacteristics` as `sightline.exe` and the tables are linked
above 4 GB for the same reason. The test refuses to pass unless the addresses
it reads are above 4 GB with non-zero low halves; it prints both images'
header values beside each other.

It drives the real `gunTickHandState` through its real entry - the player
record, the hand record, the animation state and the animation time. With a
knife-slash state every other arm of the function is excluded by its own
condition, so the path from the entry to the sampler is the game's. The
reference is the same sampler on the same table reached as a pointer
throughout; equality is bit-exact over all 16 matrix words compared as
integers. Five scenarios:

- `tables` - the addresses, and every keyframe decoded through
  `Weapon1PTransformKeyframe`. Both tables hold ten keys with durations
  8, 8, 8, 8, 8, 10, 10, 20, 20 and `interpParam` 0.5, and a stop key at index
  9 whose position, rotation, duration and `interpParam` are all zero.
- `slash1` and `slash2` - the three SLASH1 and three SLASH2 states at several
  times, both hands. Each requires the tick's matrix to equal the direct sample
  of the expected table, to differ from the other table's (so the check
  discriminates), and the sampler's return value to produce its own side
  effect: `field_92C` set with the state kept, or a return to IDLE with the
  timer cleared.
- `sweep` - 64 `(hand, state, time)` draws from the game's own `randomGetNext`,
  seeded from `sl_ported_asm.c`'s boot state or from `SL_RNG_SEED`.
- `controls` - the punch arm, which reaches the same sampler through a local
  that is already a `Weapon1PTransformKeyframe *` and so was never narrowed;
  the hand fields the preamble writes; and an idle hand, which reaches no
  sampler at all.

On x64 it also reads `gunfire.o`'s code for the two assignment lines and the
call line, and requires the local's frame slot to be written and read at 64
bits with no 32-bit access to that slot anywhere in the function.

Results:

- x64 passes 151 checks across the five scenarios and the width gate reads
  `mov %rax,0x118(%rbp)` twice and `mov 0x118(%rbp),%rax` once, with no 32-bit
  access to that slot; x86 passes 141 (the three above-4 GB preamble checks are
  compiled out there).
- The 64 seeded draws produce the same matrix digest, `0xce404da7056cb38a`, on
  Win32 and Win64 from the same seed. `-ExpectDigest` makes that a gate on both
  sides rather than an observation.
- `gunfire.c` and `gun.c` recompiled unchanged pass on both architectures, and
  their text equals the build objects'.
- A copy with the 32-bit cut put back fails on x64: four of the five scenarios
  die with `0xc0000005` reading `0x4002a1a4` and `0x4002a324` - the low halves
  of the two table addresses plus `0x44`, which is `keyframes[1].duration`, the
  sampler's first read - and the width gate reads `mov %eax,0x10c(%rbp)`. The
  `tables` scenario still passes there, because it never enters the function.
  The same mutant passes on x86, where `u32` is the whole width of a host
  address.

**Not tested.** No gameplay replay was run. The test drives one function per
process with the clock delta held at zero; it does not cover the sound
sub-block the BEGIN states enter past `WHEN_11_FLD890_1`, the transition into
a slash state, or the renderer's use of the matrix afterwards. The x86 oracle
is the same harness on the other architecture, not the matching build.

**Equivalence.** All 314 cartridge-side C files are identical in the cartridge
view (120 of them compared through their cpp diagnostics). `check_layering`
reports 282 violations against its 282 baseline. The 21-stage Win32/Win64
state and raw-PCM parity sweep is OK on every stage. Fourteen pointer-width
suites pass on both architectures, together with `test-stan-native`,
`test-bg-native`, `test-win64-setup`, `test-win64-model-wire`, `modeltest` and
`roomloadtest`.

**The remaining surface, measured.** A tree-wide x64 sweep of the decomp-class
sources with the width warnings in place of `-w` records 638 pointer-width
diagnostics: 245 narrowing a pointer into an integer implicitly, 182 making a
pointer from an integer implicitly, 187 explicit narrowing casts and 24
explicit widening casts. That total is an upper bound on what is left, not a
defect count: the
diagnostic fires on the missing cast, not on a lost bit, so it also covers
sites already converted - 177 of the 245 are in `front.c`, and its largest
family passes `ptrFontZurichBoldChars` and `ptrFontZurichBold` into parameters
that are already `SL_HOST_ADDR`.

Narrowing the sweep to assignments whose destination GCC names as a 32-bit
type leaves six sites, and `gunfire.c`'s two are no longer among them:
`bg.c:589`, `blood_decrypt.c:179` and `:180`, `chr_b.c:59`,
`initactorpropstuff.c:209` and `initunk_0009E0.c:9`. They are the next
barriers of exactly this class. None is classified here; whether each loses a
bit depends on where its value comes from, which this round did not establish.

**Still unresolved in this domain.** `propobj.c:7204`'s monitor-image
discriminator is unchanged and still exact only while the global image bank is
in the game heap. The two diagnostic prints at `propobj.c:7692` and `:7810`
still truncate what they print.

The default heap placement is unchanged. None of this shows that the heap can
move, or that the build is ready to release.

### The six narrow-destination sites, classified (2026-12-04)

The six assignments the previous sweep left unclassified were each traced from
the value's producer to its last consumer before being called a defect or not.
Two carry a host address and are corrected; three carry something that is not
one; one has no consumer at all. Re-measured at this round's HEAD, all six sat
at the line numbers the sweep recorded.

The discriminator is where the value comes from, not what it looks like:

| site | what the value is | class |
|---|---|---|
| `chr_b.c:59` | `&Switches[4]->Opcode`, a decoded-graph node | host address - **defect** |
| `blood_decrypt.c:179`, `:180` | `src + count`, bounds of a `dynAllocate` frame | host address - **defect** |
| `bg.c:589` | the room entry's `next` flag word | numeric flags in a `void *` field |
| `initactorpropstuff.c:209` | an animation-table offset awaiting relocation | cartridge wire value |
| `initunk_0009E0.c:9` | `&animMsgQ` written to a global nothing reads | dead store |

**The head-position node (`chr_b.c`).** `makeonebody` takes
`&bodyHeader->Switches[4]->Opcode`, tests it against zero, and passes it to
`modelAttachHead` as a `ModelNode *`; `modelAttachPart` then writes
`pnode->Child` through it and re-reads it through `modelGetNodeRwData`. So the
value is dereferenced and written through, not merely tested. `Switches` index
4 is the ACTOR body's head-position node - `GE Object Offsets.txt` lists the
ACTOR switch table as `0x10 head position or placeholder (17)`, and
`chr.c:2756`, `gunfire.c:1806` and `propobj.c:6173` all null-test
`Switches[4]` as a pointer, which makes this site the one that does not.
Natively `Switches` is the decoded graph's `calloc`'d `ModelNode *` array
(`sl_model_runtime.c:107`), so the value is a host address at host width, and
it was carried in `s32`. The local is now `SL_HOST_ADDR`. Because `Opcode` is
`ModelNode`'s field at offset 0, the expression is the node's own address and
not an interior pointer; the test asserts that offset rather than assuming it.

**The transpose walk's bounds (`blood_decrypt.c`).** `bloodImgTranspose`
converts the decoded blood frame from column-major to row-major and keeps its
three bounds - `src + pixelcount`, `src + srcwidth`, and the per-row copy of
the second - as `u32`, comparing `(u32) var_v1` against them. Its one caller in
the whole tree is `blood_animation.c:245`, whose source and destination are
both `dynAllocate(80 * 96)`, so the bounds are host addresses. The three locals
are now `SL_HOST_UADDR` and the two comparison casts follow them. This is a
width defect with a boundary rather than an unconditional one: low-32-bit
comparison still orders correctly inside a buffer that does not cross a
multiple of 2^32, which is why the in-range case is kept as a control.

**`bg.c:589` is not a defect.** `s_bound_info.next` is declared `void *` in
the non-EU layout, but it is a flag word: the only writes in the tree are
`bg.c:594`, `:611` and `:626`, all from `sub_GAME_7F0B39BC`'s `next` argument,
and every call site passes `0`, `1`, or
`g_BgPortals[].controlbytes1 & PORTALFLAG_SPECIAL`, which `bondconstants.h`
defines as `0x02`. The only read is the site itself, and its result is OR-ed
with the next flag and returned as the function's `s32`. `sl_game_query.c`,
the only other reader of the array, reads `roomid` and `bbox` and not `next`
(`grep -rn '\.next' src/native/sl_game_query.c` is empty). Nothing is lost
when a value in `{0, 1, 2}` round-trips through eight bytes of storage. The
field's type is the decomp's artifact, and retyping it would change the
cartridge build's preprocessed source, so it is left alone.

**`initactorpropstuff.c:209` is not a defect.** `StruckAnim.struck_anim` is
declared `ModelAnimation *` but holds a cartridge offset until
`initResolveAnimTable` relocates it; the `_WIN64` arm of the very next
statement passes that value to `sl_anim_from_offset`, which rejects any offset
outside `sl_native_anim_bytes`. The value read into `s32 address` is therefore
a wire offset bounded by the table's size, and `s32` is the right width for it.

**`initunk_0009E0.c:9` is not a defect.** `initAnimationsBuffer` stores its
`OSMesgQueue *` argument into `s32 D_80036418`. That global is written only
there. `grep -rn D_80036418 src/ include/ tools/ data/ docs/ assets/` returns
three lines - this write, the definition at `objecthandler.c:312` and the
declaration at `objecthandler.h:102` - and no read anywhere in the tree. The
comment at the site already calls the queue unused, and the measurement agrees:
the truncated value has no consumer. Its neighbour `D_8003641C` is the same.
Only `D_80036414`, the buffer pointer, is read, and it is already a pointer.

**Test.** `tools/windows/test-narrow-dest.ps1` links the build's own
`chr_b.o`, `blood_decrypt.o`, `cobjdata.o` and `sl_ported_asm.o` - no
placeholder was needed on either architecture - with a fixture built from the
game's headers. Both sites carry addresses of runtime allocations rather than
of statics, so each scenario reserves its own arena at a fixed address with
`VirtualAlloc` instead of relying on the image's layout; that is what lets the
low 32 bits of the carried value be chosen rather than observed. The real
`c_item_entries` table supplies the `hasHead`, `scale` and `pov` the function
branches on, the game's own `randomGetNext` seeds the blood frame, and the
fixture's `modelAttachHead` records the pointer that actually crossed the call.

Scenarios: `facts` (the representation both sites rest on), `head-ordinary`,
`head-lowzero` and `head-signbit` (the node at an arena address whose low 32
bits are ordinary, exactly zero, or `0x80000000`), `blood-high` (the in-range
control, which must pass either way and carries the cross-architecture digest)
and `blood-wrap` (the frame placed so `src`'s low 32 bits plus the pixel count
pass 2^32). On x64 it also reads both objects' code per source line and
requires every frame slot holding a carried address to be written and read at
64 bits with no 32-bit access to it anywhere in its function, and the
`modelAttachHead` call line to forward the node without sign-extending.

Results:

- x64 passes 50 checks across the six scenarios and nine width-gate checks;
  x86 passes 18, with the three above-4 GB scenarios reported as skipped
  because a 4-byte pointer cannot hold such an address at all.
- The seeded frame transposes to the same digest, `0x7d1141ab1e78623f`, on
  Win32 and Win64 from the same seed. `-ExpectDigest` makes that a gate.
- Both files recompiled unchanged pass on both architectures, and their text
  equals the build objects'.
- A copy with the 32-bit cut put back fails on x64 and passes on x86. The
  measured x64 failures are the point: `modelAttachHead` receives `0x3000`
  instead of `0x700003000`; with the node's low 32 bits zero it receives
  `0x0`, the head file is never prepared and `numRecords` goes 100 to 93, so
  the head is silently not attached and the record count underflows with no
  fault at all; with them `0x80000000` it receives `0xffffffff80000000`; the
  wrapped frame transposes 106 of 7,680 bytes correctly - one row of 80 plus
  26 coincidental matches against the fill - and the in-range frame still
  passes, digest included, which is what shows the correction changes nothing
  inside 4 GB.
- The width gate on the pre-change objects reads `mov %eax,-0x8(%rbp)` at
  `chr_b.c`, three 32-bit bound stores at `blood_decrypt.c`, and
  `mov -0x8(%rbp),%eax ; cltq` at the `modelAttachHead` call. Afterwards the
  same slots read `mov %rax,...` and the call forwards `mov -0x10(%rbp),%rdx`.

**Not tested.** No gameplay replay was run, windowed or headless. The test
drives one function per process. For `chr_b.c` it does not cover what
`modelAttachPart` then does with the node, the `sunglasses == 0` arm that
reaches `modelGetNodeRwData`, the `hasHead != 0` and `head < 0` branches that
never take the address, or a model file decoded from real wire bytes: the
headers and the switch table are laid out in the arena by the fixture. For
`blood_decrypt.c` it covers `bloodImgTranspose` alone, not the decode, the two
averaging passes or the nibble pack that follow it at the call site, and not
the frame reaching the RDP. The x86 oracle is the same harness on the other
architecture, not the matching build. A buffer that straddles a multiple of
2^32 is constructed here deliberately; nothing measures how often the host
allocator would produce one.

**Equivalence.** All 314 cartridge-side C files are identical in the cartridge
view (120 of them compared through their cpp diagnostics). Both changed files'
x86 object text is byte-identical to the start state's, and on x64 only those
two objects changed. `check_layering` reports 282 violations against its 282
baseline. The 21-stage Win32/Win64 state and raw-PCM parity sweep is OK on
every stage. Fifteen pointer-width suites pass on both architectures, together
with `test-stan-native`, `test-bg-native`, `test-win64-setup`,
`test-win64-model-wire`, `modeltest` and `roomloadtest`.

**The remaining surface, re-measured.** The same tree-wide x64 sweep now
records 636 pointer-width diagnostics, down from 638: the two explicit
`(u32)` comparison casts in `bloodImgTranspose` are gone, because the casts are
now to `uintptr_t` and no longer change size. The implicit counts are
unchanged at 245 narrowing and 182 widening, because the diagnostic fires on
the missing cast and not on a lost bit - both corrected sites still warn, with
the destination named `intptr_t` and `uintptr_t` instead of `s32` and `u32`.
No cast was added, because `(SL_HOST_ADDR)` would read as `(s32)` in the
cartridge view. Narrowing the sweep to assignments whose destination GCC names
as a 32-bit type now leaves three, and they are the three classified above as
non-defects: `bg.c:589`, `initactorpropstuff.c:209` and `initunk_0009E0.c:9`.
This class of barrier is therefore closed, not merely reduced; the 430
remaining narrowings reach integers that GCC already names at pointer width.

One limit of the sweep itself: `src/crash.c` exits non-zero on three `invalid
initializer` errors unrelated to width, as it did in the previous round. Its 13
pointer-width lines are still emitted and none has a 32-bit named destination,
but its diagnostics are produced by a failing compile.

**Still unresolved in this domain.** `propobj.c:7204`'s monitor-image
discriminator is unchanged and still exact only while the global image bank is
in the game heap (`mempAllocBytesInBank(MEMPOOL_STAGE)`); correcting it would
be a heap-placement change rather than a width one, so it is left recorded.
The two diagnostic prints at `propobj.c:7692` and `:7810` still truncate what
they print. `image_bank.c` (52 lines), `front.c` (189) and `options.c` (139)
remain the largest width families, all of them reaching integers already named
at pointer width or into the game heap.

The default heap placement is unchanged. None of this shows that the heap can
move, or that the build is ready to release.

## The monitor-image discriminator and its twin record (2026-12-04)

`MonitorRecord`'s `0x88` slot is a two-domain tag: either an image number
into `monitorimages[]` or a host pointer to an image declaration. The
discriminator tested the slot's LOW HALF (`(u32)screen->tconfig < 100`). It
now tests the whole host address, and `struct object_animation_controller` -
a second declaration of the same record, which is what reaches the same
function from `gunfire.c` - now has `MonitorRecord`'s layout at host pointer
width instead of diverging from it by four bytes per field.

**Format authority, consulted before the slot was interpreted.** `gedocs.py
for src/game/propobj.c` routes to `setup-objects`, `display-lists` and
`turrets`. The slot's own authority is narrower: `Objects and
Attributes/Data and Features/0A 0B Monitors/monitor animations.txt` gives the
command set, and its entry

```
Use image:
00000007        000000xx
xx is image number in global image list, starting with 0=BOND
```

is the numeric domain - one byte, an index into the global image list - while
the same note's `Jump to Routine: 00000009 pppppppp` is a pointer and goes to
`0x80` (`cmdlist`), not to this slot. `images text and font/image
declarations.txt` gives what the pointer domain points at: `0xC` bytes per
entry, `0x0 4 image ID, or offset to image if already loaded to rdram` - the
same ID-or-address idiom one level down, which this port already answered
with `sl_texword` handles rather than a wider field. `0A 0B
Monitors/wallscreens.txt` lists the individual screen images `00`..`4E`, so
the documented index range is 0..78, inside the decomp's bound of 100. The
repository's own table measures 50: `enum MONIMGIDS` has 50 enumerators, and
the bank's `s_monitorimages` (`0x2000d5c`) to `s_skywaterimages`
(`0x2000fb4`) is `0x258` bytes of `0xC`.

**The chain, re-measured tree-wide at this HEAD.** The slot has exactly one
direct writer, `save_img_index_to_obj_ani_slot`, and exactly one reader, the
discriminator. Two producers reach the writer:

| producer | domain |
|---|---|
| `propobj.c` `case TVCMD_SETTEXTURE` in the command loop, `save_img_index_to_obj_ani_slot(screen, SL_MON_NUM(m))` | an image number, converted int-to-pointer by the game's own code |
| `gunfire.c`'s rocket-launcher arm, `save_img_index_to_obj_ani_slot(&g_UnknownAnimController, crosshairimage)` | a real `sImageTableEntry *` in the global image bank |

`save_ptr_monitor_ani_code_to_obj_ani_slot`, which the previous round's audit
named alongside it, writes `0x80` and not this slot; the only other writers
are the struct copies that initialise a monitor record, which clear it. In
the cartridge representation the slot is never carried by a setup record at
all: the Win64 decoder `sl_setup_monitor_fields_decode` REFUSES a record
whose words at `+0x00` and `+0x08` are non-zero and never writes the field,
and `test-setup-wire-rom.py` asserts both are zero for every real record. The
in-place 32-bit swapper that swaps the field, `sl_swap_setup.c`, is excluded
from the x64 build (`build.ps1`), so it only ever sees the Win32 image.

**Can a host pointer with a low half in 0..99 reach the numeric branch?** As
a property of the code, yes, and the new test demonstrates it: with the
low-half test in place, a real declaration at `0x700000040` is read as image
number 64 and silently indexes the table, and one at `0x700000000` as image
number 0 - no fault, just the wrong picture. As a property of the one pointer
producer that exists today, no, and the reason is an alignment accident worth
recording rather than relying on. `texReset` rounds `pGlobalimagetable` up to
a 4 KB boundary; `crosshairimage` is `globalbank_rdram_offset + (u32)
&s_crosshairimage`, which is that base plus `0xd2c` because the segment
symbol is `0x2000d2c` and the offset is `base - 0x02000000`; the add is done
at host width. So the stored pointer is congruent to `0xd2c` modulo `0x1000`
and its low half cannot be below `0xd2c = 3372` at ANY heap placement,
including above 4 GB. The previous round recorded this site as exact only
while the bank is in the game heap, and as a heap-placement question rather
than a width one. Both halves of that are now superseded: the guarantee comes
from the bank's 4 KB alignment and a fixed `0xC`-aligned offset, not from the
heap's address, and the correction is a width change.

**The twin, which is a live defect and not a latent one.** `struct
object_animation_controller` declares `MonitorRecord` again under the field
names of the three standalone controllers. Every field name of it occurs
exactly once in the tree - its own declaration - because the struct is only
ever written through that layout by `write_monitor_ani_control_blocks`'s
initial copies, and every later access goes through `MonitorRecord *`. Its
`0x08` slot was `u32`. Measured with the game's own headers and flags: on x86
the two layouts are identical (116 bytes, every probed offset equal); on x64
they were not - 120 bytes against 128, with the image tag at 12 against 16,
`rot` at 16 against 24, `red` at 100 against 108, `colfrac` at 112 against 120
and `colinc` at 116 against 124. The narrower, less strictly aligned `u32`
therefore moved the tag itself 4 bytes early and every field after it 8 bytes
early, and left the struct 8 bytes short. So on Win64 the initial values
landed in the wrong fields,
and a `MonitorRecord`-width write of `colfrac`/`colinc` - which
`TVCMD_SETCOLOUR` performs, and the taser's command list carries - ran 8
bytes past the object. Declaring the slot `SL_HOST_UADDR` gives it host width
and the four bytes of padding that follow, which puts every field back where
`MonitorRecord` has it: measured 128 bytes and every probed offset equal on
x64, unchanged on x86. `prop.c` now asserts the size and four offsets at
compile time, beside the existing setup-record assertions, so the twin cannot
drift again without failing the build.

**The change.** `(u32)` became `(SL_HOST_UADDR)` and `(s32)` became
`(SL_HOST_ADDR)` at the two cast sites, and `u32 imagenum` became
`SL_HOST_UADDR imagenum`. Both macros are `u32`/`s32` under `__sgi`, so the
cartridge keeps the same single-word test and the same twin layout, and on
Win32 `uintptr_t` and `intptr_t` are the same width as before. The two edits
land together on purpose: with the twin still short, the full-width test
would read the initial copy's `{rotation, curzoomx}` bytes as the pointer
`0x3f80000000000000` instead of as the number 0, and whether that reaches the
discriminator would depend on a command list happening to carry `00000007`
first. The number-or-pointer bound of 100 is Rare's and is unchanged; a
number of 100 or more still takes the pointer branch, and rule 5 keeps it.

**What the correction is measured by.** `tools/windows/test-monitor-image.ps1`
links the build's own `src_game_propobj.o` with a fixture built from the
game's headers and flags, and drives the real setter, the real command loop
and the real discriminator. The fixture supplies `monitorimages` and
`texSelect`, so the declaration that actually crosses the `texSelect` call
names the branch that ran, and its width and height name the index. Image
declarations are placed at addresses the test CHOOSES: `0x700000040` (low
half 64, inside the numeric domain), `0x700000000` (low half 0),
`0x700002240` and one below 4 GB at `0x30000030`. x64 passes 77 checks across
eight scenarios, none failed, plus the three x64 width-gate lines, which are
asserted on the disassembly rather than counted among the 77; x86 passes 35
with none failed and reports the three above-4 GB scenarios as skipped.

Controls. The unchanged recompile passes on both architectures and its object
text equals the build object's (33,365 and 32,209 lines). Three mutants, each
read back after the edit so an unapplied mutation refuses instead of
"passing":

- the whole round reverted - x64 fails 15 checks across `layout`,
  `ptr-lowtag`, `ptr-zerotag` and `twin` plus both width-gate lines; x86
  passes every arm;
- only the casts reverted - x64 fails exactly the two scenarios whose
  declaration has a low half inside 0..99, six checks, and reads `cmp
  $0x63,%eax` and `movslq %eax,%rdx` at the two sites; the layout scenarios
  still pass;
- only the twin reverted - x64 fails `layout` and `twin`, nine checks; every
  pointer scenario still passes.

That the two mutants fail disjoint sets of checks is what shows the two edits
are independent corrections rather than one restated twice.

**Equivalence.** All 314 cartridge-side C files are identical in the
cartridge view - raw preprocessed bytes, not a normalised form, and including
the discriminator's own file after the trailing space was removed from the
edited line. That the removal is invisible there is measured rather than
reasoned: the same unit preprocessed from the start-state tree and from the
working tree yields 866,463 bytes, 30,077 lines and 75,902 tokens on both
sides with equal cpp diagnostics, and a two-line probe differing only by a
trailing space preprocesses to identical bytes, because this cpp emits no
trailing horizontal whitespace. Source text carrying trailing whitespace is
therefore not a cartridge-parity concern, and keeping it for that purpose
buys nothing. On x86 every one of the seven translation units that name
either record - the three edited files plus `initobjects.c`, `chrprop.c`,
`gunfire.c` and `chrai.c` - compiles to byte-identical text against the start
state. On x64, with hex literals and branch targets normalised, `prop.c`,
`chr_b.c`, `gunfire.c` and `chrai.c` are identical; `chrprop.c` differs in no
instruction, only in the `.bss` offsets of the two enlarged globals;
`initobjects.c` differs only inside `write_monitor_ani_control_blocks`, where
each controller copy now moves 128 bytes rather than 120; and `propobj.c`
differs in nine instructions at the two sites - `cmp $0x63,%eax` became `cmp
$0x63,%rax`, and the index no longer sign-extends a half through `movslq`.
Because `bondtypes.h` is included by the whole tree, a per-file claim would not
cover it, so the same comparison was repeated over every unit the build
compiles: on x86 all 308 units are text-identical, and on x64 307 units
compare, 305 of them identical, with `initobjects.c` and `propobj.c` the only
two that differ. The one unit not compared is `src/native/sl_swap_setup.c`,
which the x64 build excludes and which stops its own compile through
`SL_STRIDE` on both sides equally, since the cartridge record strides it
asserts do not hold at host pointer width.
`check_layering` reports 282 violations against its 282 baseline. The
21-stage Win32/Win64 state and raw-PCM parity sweep is OK on every stage.
Sixteen pointer-width suites pass on both architectures, together with
`test-stan-native`, `test-bg-native`, `test-win64-setup`,
`test-win64-model-wire`, `modeltest` and `roomloadtest`.

**Not tested.** No gameplay replay was run, windowed or headless, and no
windowed launch was made. The test drives one function per process and
reaches the discriminator through a command list and a node the fixture lays
out in its own arena, not through a model decoded from real wire bytes or a
prop placed by a stage setup. It does not cover the rest of the function's
output - the display list it builds, the vertices it computes, or the frame
reaching the RDP - and it does not drive the `>= 100` arm, whose dereference
is Rare's behaviour. The x86 oracle is the same harness on the other
architecture, not the matching build. Declarations above 4 GB with a low half
inside 0..99 are constructed here deliberately; nothing measures whether the
host allocator would ever place the image bank so that one arose, and the
alignment argument above says it would not for the one producer that exists.

**Remaining barriers in this domain.** The two diagnostic prints at
`propobj.c` still truncate what they print. `image_bank.c` still computes
every bank pointer as `globalbank_rdram_offset + (u32)&s_symbol`, which is
exact only because `gen_segments.py` gives those symbols absolute segment-2
addresses; a symbol that ever became a real static in the image would
truncate there, and nothing asserts that it has not. `front.c` and
`options.c` remain the largest width families. The `sl_swap_setup.c` walk
still describes the cartridge record through native-width structs and is
excluded from the x64 build rather than made representation-explicit.

The default heap placement is unchanged, no serialized or wire record was
widened, and nothing was pinned low. None of this shows that the heap can
move, or that the build is ready to release.

## The front.c width family, classified (2026-12-04)

`front.c` was the larger of the two remaining broad width families. **No
narrowing defect was verified in the audited family** — the pointer-width
warning set, plus the cast and bulk-copy searches recorded below — and every
diagnostic in that set reaches a carrier that is already at pointer width.
That is a bounded result about what was examined, not a proof that no
narrowing path exists in the file; "Limits of the search" below states what
the audit covers and what it does not. The one pointer-width defect the file
is shown to contain is a struct SIZE divergence that does not depend on where
the heap sits, and it is measured rather than argued.

**Format authority, consulted before any slot was interpreted.** `gedocs.py
for src/game/front.c` routes to `objectives`, `cheats`, `front-end-menus`,
`multiplayer` and `intro-boot-sequence`; `topic front-end-menus` gives the
mode-select geometry and the cursor return positions. Nothing in this round
reinterpreted a format, offset or packed field, so no note is cited as
authority for a layout change.

**The family, enumerated from the compiler.** `build.ps1`'s decomp-class
flags with `-w` replaced by the width warnings give 189 pointer-width
diagnostics for `front.c` on x64 and 190 on x86. The x64 set is 177 "makes
integer from pointer" and 12 "makes pointer from integer". Three further
counts bound what the sweep could have hidden: 0 explicit narrowing-cast
diagnostics, 0 implicit function declarations, and 0 assignments whose
destination GCC names as a 32-bit type.

| family | sites | class | evidence |
|---|---|---|---|
| `frontPrintText` args 5 and 6 | 172 (86 call sites) | non-defect | both parameters are `SL_HOST_ADDR` at `front.c:1036`; the diagnostic is the missing cast, not a lost bit |
| `display_aligned_white_text_to_screen` args 7 and 8 | 2 (`:1828`) | non-defect | both parameters are `SL_HOST_ADDR` at `front.c:1681` |
| `setupRarewareLogoData` arg 1 | 1 (`:2108`) | non-defect | parameter is `SL_HOST_ADDR` and declared in `title.h` |
| assignment to `intptr_t` from `u8 *` | 2 (`:8409`, `:8427`) | non-defect | the no-controller screen's `text` local is `SL_HOST_ADDR`; GCC names it `long long int` on x64 and `int` on x86 |
| `textRender`/`textRenderOutlined` font args | 6 (`:1045`, `:1046`, `:1061`, `:1062`, `:1694`×2) | non-defect | the integer side is `SL_HOST_ADDR`, so the conversion widens |
| `textMeasure` arg 3, `textRender` arg 4 | 4 (`:8411`, `:8420`, `:8429`, `:8438`) | non-defect | same `SL_HOST_ADDR` local |
| `modelSetAnimation` arg 2 | 1 (`:8645`) | non-defect | `animation_table_ptrs1` is `uintptr_t[]` on Win64 (`initanitable.h:35`) |
| `viSetFrameBuf2` arg 1 | 1 (`:9213`) | non-defect | `ptr_menu_videobuffer` already keeps whole addresses |
| `Gfx *` from `int` | 1, x86 only (`:2473`) | non-defect | the `_WIN64` arm assigns the expanded pointer-width list; only the cartridge-shaped `#else` arm forms a 32-bit word |
| `Wincompatible-pointer-types` | 64 | non-defect for width | every pair is pointer-to-pointer, so the address travels whole, and the aliased records were MEASURED rather than read: see below |

**Limits of the search.** The counts above bound only what the compiler and
the searches match, and the boundary is worth stating exactly, because the
searches are narrower than a reader would assume.

- The compiler's **0** `-Wpointer-to-int-cast` and **0**
  `-Wint-to-pointer-cast` is the load-bearing evidence in this class: it
  covers every explicit cast whose operand is of pointer type, wherever that
  operand came from.
- `grep -nE "\((s32|u32|int|unsigned|long|intptr_t|uintptr_t)\) *&"
  src/game/front.c` returns 0 hits, but it requires a `&` immediately after
  the cast. `front.c` in fact holds **65** casts to a 32-bit type whose
  operand is something other than an address-of expression, so this regex
  bounds far less than its empty result suggests and is reported here only as
  agreeing with the compiler, not as independent coverage.
- `grep -nE "memcpy|bcopy|memmove|bzero|memset" src/game/front.c` returns 0
  hits, so no bulk copy moves an address into a narrow slot without a
  conversion.
- **What neither the warnings nor a cast regex can see** is a two-step
  narrowing: a host address converted first into a pointer-width integer and
  then cast down to 32 bits. The narrowing step is integer-to-integer, so no
  pointer-cast warning fires, and the cast's operand is a plain identifier, so
  no `(type)&` pattern matches. That path was therefore checked by name
  instead. `front.c` declares six pointer-width carriers:
  `ptr_menu_videobuffer` (`:382`), `frontPrintText`'s two font parameters
  (`:1036`), `display_aligned_white_text_to_screen`'s two (`:1029` and
  `:1681`) and the no-controller screen's `text` (`:8392`). **None of the six
  is cast to a 32-bit type anywhere in the file.** The file's only other
  pointer-width expression is the alignment cast at `:8553`, which widens
  into `zbufSetBuffer` and narrows nothing.
- That by-name check is itself bounded: it enumerates carriers DECLARED in
  `front.c`. A host address arriving from another translation unit already
  held in a 32-bit-typed parameter, struct field or global would have been
  narrowed at its origin, outside this file, and would not appear in any count
  here.

So the result for this file is "no narrowing defect verified in the audited
family", with the family and its edges named — not "no narrowing exists".

**The aliased records, measured.** A pointer passed as the wrong pointer type
keeps every bit, so the width risk this class was examined for is a TWIN
DECLARATION whose layout diverges at pointer width — the shape that cost four
bytes per field in the monitor record above. All 64 pairs were enumerated and
each was classified; a risk of some other kind in this class would not have
been looked for. The 24 `sndPlaySfx` sites are exactly that
shape: `ALBank` (`include/PR/libaudio.h:259`) and `struct ALBankAlt_s`
(`src/snd.h:155`) are two declarations of one bank record, each carrying two
`ALInstrument *` members. They were measured, not compared by eye:
`sizeof` is 24 and 24 on x64 and 16 and 16 on x86, and `instCount`, `flags`,
`sampleRate`, `percussion` and `instArray` sit at the same offset in both on
both architectures (0, 2, 4, 8, 16 on x64; 0, 2, 4, 8, 12 on x86). The twins
widen together, so the alias is a non-defect. The remaining pairs —
`f32 (*)[2]` for `f32 *`, `Mtxf *` for `f32 (*)[4]` and `s32 (*)[4]`,
`union RenderPosView *` for `RenderPosView *`, `char (*)[3000]` for `char *`,
`s8 *` for `Mtxf *` — reinterpret 2- and 4-byte elements and hold no pointer
member, so no offset in them moves with pointer width. `Vtx *` for `Vertex *`
is the one pair that does move, and it is the subject of the next section.

### The portrait vertices: a pointer-width defect that is not a narrowing

**Path.** `bondtypes.h:724` calls `Vertex` (declared at `:727`) "binary
compatible with gbi Vtx". Its `0x8` slot is a union overlaying the
`s16 s`/`s16 t` texture
coordinates with `struct Vertex *LinkedTo` and `void
*CollisionRelatedNode`, so at 8-byte pointer width the union is 8 bytes and
the record is 24 rather than 16. At HEAD `5a0b1232`, before the repair,
`frontRenderCharacterPortrait` (`front.c:5725`) declared `Vertex *spCC`
(`:5729`), filled it from `dynAllocateVertices(16)` (`:5746`), wrote
`spCC[0..15]` (`:5774` to `:5807`) and handed the buffer to
`gSPVertex(DL++, spCC, 16, 0)` (`:5817`); those line numbers are that
commit's.
The producer `dynAllocateVertices` (`dyn.c:82`) advances `g_GfxMemPos` by
`count * sizeof(Vtx)`, and the consumer named by `gSPVertex` reads 16
records of `Vtx`. Both ends are 16 bytes; only the writer's stride grew.

**Measured, not inferred.** The real x64 `src_game_front.o` forms the element
address as `movslq`, `add %rax,%rax`, `add %rdx,%rax`, `shl $0x3,%rax`, a
24-byte stride; the real x86 object uses `shl $0x4,%eax`, 16. A probe linking
the build's own `src_game_front.o` and `src_game_dyn.o`, with Rare's
allocator rather than a stub, driving the function over a poisoned arena and
locating the 16 `coord.AsArray[2] = -5` markers, records:

| arm | `sizeof(Vertex)` | stride | reserved | written | overrun | checks |
|---|---|---|---|---|---|---|
| x64, arena 0x240000000 | 24 | 24 | 256 | 380 | 124 | 6 ok, 1 FAIL |
| x64, arena 0x30000000 | 24 | 24 | 256 | 380 | 124 | 6 ok, 1 FAIL |
| x64, recompiled | 24 | 24 | 256 | 380 | 124 | 6 ok, 1 FAIL |
| x86 | 16 | 16 | 256 | 256 | 0 | 7 ok, 0 FAIL |

`sizeof(Vtx)` is 16 in every arm. The stride is uniform across all 16
markers in every arm.

**Why this is not an address narrowing.** The low-address arm is the same
binary as the high-address arm and reports the same stride, the same
380-byte extent and the same 124-byte overrun. The stride is a compile-time
constant, so the defect is present at every heap placement and is not
evidence about whether the heap can move. It is recorded here because its
CAUSE is the same pointer widening the rest of this document tracks: a host
pointer inside a union that the cartridge sized at four bytes.

**Not changed, and why.** `dynAllocateVertices` has eight call sites. Five
(`explosion.c:990`, `:1095`, `glass2.c:641`, `gunfire.c:1312`, `:1316`) assign
to `Vtx *`. Two (`options.c:2099`, `:2100`) assign to `struct WatchVertex *`,
which holds no pointer and measures 16 bytes on both architectures, so it
coincides with `Vtx` as intended. Of those eight, `front.c:5746` (at
`5a0b1232`, before the repair) was the only one whose record changed size at
pointer width. Two repairs exist and they have
different blast radii — rewriting the write loop against `Vtx`'s own members,
which is confined to `front.c` but is a render-path member mapping, or making
`Vertex`'s `0x8` union width-stable in `bondtypes.h`, which is one
declaration but reaches every collision and openflight record that reads
`LinkedTo` or `CollisionRelatedNode`. Choosing between them was a
representation decision, so neither was applied. The repair took a third
route, native-only and confined to `front.c`; see "The portrait vertices:
repaired natively (2026-12-04)" below.

**Which gate applies depends on what the repair changes.** The defect exists
only at 8-byte pointer width, so a repair that leaves the cartridge view
byte-identical is native-only. Its gate is the evidence that can observe it:
- a native regression on the real objects that fails on the previous source;
- the x86 oracle;
- native Win32/Win64 parity;
- `romtree`, showing the cartridge view is unchanged.

A full cartridge trace run does not apply to such a repair.
`tools/windows/trace-verify-wsl.ps1` replays archived ROM images whose SHA-1
must equal each baseline header, and it never compiles the working tree. Its
result is therefore the same before and after any source edit. On 2026-12-04
it was started three times for this repair, with `-All` over 124 traces. Each
attempt's report is under `build/diag/v060-win64-portrait-r146/`:

| started (PST) | report | result | outcome |
|---|---|---|---|
| 16:44 | `trace-gate/report.json` | FAIL | 22 IDENTICAL; `bunker2-sweep-secret` DIFF_FAILED (diff exit 0xC0000142); 101 CAPTURE_FAILED |
| 17:27 | `trace-gate-final/report.json` | INCOMPLETE | 33 IDENTICAL; `control-sweep-agent` CAPTURE_FAILED (exit −1 at 60.1 s); 90 never started |
| 18:27 | `trace-gate-final2/report.json` | INCOMPLETE | no trace completed; `archives` CAPTURE_FAILED (exit −1 at 42.2 s); 123 never started |

None of the three is a passing gate result. All three began before the final native
`front.c` existed, and none could have observed it. A repair that changed the
cartridge view would need cartridge-side evidence that compiles the new
source, which that wrapper does not provide.

For scoping the native work when it is undertaken: under `__sgi` the pointer
is four bytes, so `Vertex` already coincides with `Vtx` on the cartridge and
the size divergence is native-only. The second option's native blast radius
is every reader of `LinkedTo` and `CollisionRelatedNode` — the collision and
openflight records — which is the surface a native-only width-stable union
would have to be verified against.

**Not tested.** No replay was run, windowed or headless, and no windowed
launch was made. The probe drives one function per process with four
externals stubbed, so it does not cover what the renderer does with the
display list afterwards, nor what the overrun lands on in a real frame — the
function's own two matrices precede the vertices, so the 124 bytes reach
whatever the next allocation in the frame takes. The x86 arm is the same
harness on the other architecture, not the matching build.

No source file changed in this round, so the cartridge view is unchanged by
construction. The default heap placement is unchanged, no serialized or wire
record was widened, and nothing was pinned low. None of this shows that the
heap can move, or that the build is ready to release.

### The portrait vertices: repaired natively (2026-12-04)

**Repair.** The repair is native-only and confined to `front.c`.
- Under `__sgi`, `SL_PORTRAIT_VERTEX` is `Vertex`. The function's text is
  the cartridge's, so the cartridge view is byte-identical.
- Natively, `spCC` is a `sl_portrait_vertex`. That record keeps `Vertex`'s
  member names and offsets but has no pointer union, so it is 16 bytes at
  either pointer width. Static asserts beside it tie its size to `Vtx` and
  its members to `Vtx_t`:

| `sl_portrait_vertex` member | offset | `Vtx_t` member |
|---|---|---|
| `coord.AsArray[0..2]` (s16) | 0x0 | `ob[0..2]` (short) |
| `index` (s16) | 0x6 | `flag` (u16) |
| `s`, `t` (s16) | 0x8, 0xa | `tc[0]`, `tc[1]` |
| `r`, `g`, `b`, `a` (u8) | 0xc..0xf | `cn[0..3]` |

`Vertex`, `bondtypes.h` and every collision and openflight reader of
`LinkedTo` and `CollisionRelatedNode` are untouched.

**The consumer.** The native display-list walker (`src/gfx/sl_gfx_dl.c`,
`OP_VTX`) decodes `n = ((w0 >> 20) & 0xf) + 1` and `nbyte = w0 & 0xffff`, and
rejects the command unless `nbyte == n * 16`. A dyn buffer is not a
registered model file, so `sl_model_runtime_pack_render_vertices` returns 0
and the walker copies `n * 16` bytes from the operand. The writer, the
reservation and the reader now all use the same 16-byte stride at either
pointer width.

**Measured.** `tools/windows/test-portrait-vertex.ps1` links the build's
`src_game_front.o` and `src_game_dyn.o` and drives the function over a
poisoned arena. It checks:
- the reservation;
- the writer's extent and stride;
- that no byte past the reservation is disturbed;
- the decoded `G_VTX` command;
- all 16 slots as the walker's record reads them, against the values
  `front.c` computes.

Pointed with `-ObjectDir` at objects compiled from the previous source with
`build.ps1`'s flags, it fails:

| objects | arena | written / reserved | stride | guard bytes disturbed | walker slots intended |
|---|---|---|---|---|---|
| previous source, x64 | 0x240000000 and 0x30000000 | 380 / 256 | 24 | 83 | 1 of 16 |
| repaired, x64 | 0x240000000 and 0x30000000 | 256 / 256 | 16 | 0 | 16 of 16 |
| repaired, x86 | 0x30000000 | 256 / 256 | 16 | 0 | 16 of 16 |
| previous source, x86 | 0x30000000 | 256 / 256 | 16 | 0 | 16 of 16 |

Further results:
- The x86 `.text` compiled from the previous source is byte-identical to the
  repaired x86 `.text`.
- The 256 bytes the walker copies are identical in all four passing rows.
- The cartridge view is unchanged: `romtree` reports 314 of 314
  cartridge-side files identical in preprocessed output and cpp
  diagnostics, `front.c` included.
- Native Win32/Win64 parity with audio is OK on all 21 stages.

**Limits.**
- The test stubs four externals (`microcode_constructor`, `guOrtho`,
  `guRotate`, `texSelect`). It covers the bytes handed to the renderer, not
  the rasterised frame.
- The character-select screen was not launched, and parity's headless
  stages do not reach the portrait.
- The matching cartridge build was not compiled. "Unchanged" rests on the
  byte-identical preprocessed view.
- The default heap placement is unchanged. Nothing here shows that the heap
  can move or that the build is ready to release.

## Planned v0.6.0 release assets (policy selected 2026-12-02)

No v0.6.0 release exists. The selected policy for a future v0.6.0 release is
the 64-bit Windows build only, as exactly these three planned assets, each
with a `<name>.sha256` beside it, plus one `SHA256SUMS.txt`:

| Planned asset | Contents | Name produced at |
| --- | --- | --- |
| `Sightline-v0.6.0-setup.exe` | Win64 installer | `build-installer-preview.ps1:166`, from `sightline.iss:47` |
| `Sightline-v0.6.0-win64-portable.zip` | Win64 portable | `build-portable-preview.ps1:66` |
| `Sightline-v0.6.0-win64.zip` | Win64 raw package | `package-release.ps1:144` |

`write-release-checksums.ps1:97` accepts exactly these three names. No Win32
asset is planned for v0.6.0. The Win32 build stays buildable
(`build.ps1 -Architecture x86`) as the parity reference, but it is not planned
as a v0.6.0 download. Line numbers here are those of the `tools/windows/`
scripts in the working tree on 2026-12-02.

**Why the installer keeps the unqualified name.** An installed v0.5.0 copy
checks for updates only when the player presses "Check now", or on start when
"Check for updates on start" is enabled; that option is off by default
(`sightline_launcher.c:883` and `:1141` at the v0.5.0 tag). The check runs
`tools/windows/launcher/update-sightline.ps1`. Its update rules are unchanged
since the v0.5.0 tag. v0.6.0 adds only an optional `-ResultFile` that reports
the phase and outcome to the launcher's Updates page (`:31-42`), so the
launcher can show it, cancel an unaccepted check, and let an accepted one
finish. Line numbers below are those of the working tree on 2026-12-03:

- It reads `releases/latest` (`:61`).
- It accepts only an asset named exactly `Sightline-v<next>-setup.exe`
  (`:72-78`).
- It checks the downloaded file's SHA-256 against the release record
  (`:107-108`).
- It requires a valid Authenticode signature whose subject equals the
  installed launcher's (`:109-113`), then starts the installer.
- It never reads the OS or binary architecture.

Whatever a v0.6.0 release names `Sightline-v0.6.0-setup.exe` is therefore what
an installed v0.5.0 copy will offer when it checks for updates, so that name is
reserved for the Win64 installer. A `-win64` installer name would make such a
check report "no installer yet" (`:49-51`). This is the asset policy only. It
does not show that an in-place upgrade works.

**Target systems.** Windows 10 or 11, x64. The x64 installer build sets
`ArchitecturesAllowed=x64compatible` and
`ArchitecturesInstallIn64BitMode=x64compatible` (`sightline.iss:59-60`,
enabled by `/DWin64Payload`, `build-installer-preview.ps1:158`; both at
`22dc5109`). It keeps v0.5.0's release AppId, per-user install directory and
`HKCU\Software\Sightline` values (`sightline.iss:46-50, 54, 62`; line numbers
at `dc435be9`). These are meant
to let it install over v0.5.0 in place; that has not been observed.

**Source and focused-test findings; these do not establish production
in-place upgrade behavior:**

- the updater's name, digest and signer checks, above;
- the installer's x64 gate;
- the asset names each builder produces;
- rejection of a mixed-architecture payload and of a release build without an
  explicit `-Architecture` (`validate-package.ps1`, `seal-signed-package.ps1`,
  the builders);
- the architecture-aware package README;
- the save is a fixed 0x800-byte EEPROM image
  (`src/platform/sl_ultra_shim.c:3639`), and settings are a text key=value
  file (`src/platform/sl_settings.c`). Neither format depends on pointer
  width. Whether a v0.5.0 save and settings actually load in v0.6.0 is left to
  the live upgrade test below.

**Observed only under a test identity, not for the production identity:**

- uninstall of a fresh test-identity install at `23aec282`
  (`r191/manifest.md`): an interactive Keep (also the Enter default) and a
  silent uninstall kept the data folder and settings key, and Remove deleted
  only Sightline's own entries and listed the rest.

**Not yet observed for the production identity or an in-place upgrade:**

- whether the x64 installer, downloaded by an old updater on 32-bit Windows,
  refuses to run without leaving a partial install;
- an upgrade from v0.5.0 to v0.6.0 in place;
- whether the ROM path, `config.ini` and `eeprom.bin` carry across that
  upgrade;
- any production-identity uninstall, including whether uninstall keeps saves
  after such an upgrade;
- reinstalling v0.5.0 over v0.6.0. Rollback is not implemented and not tested.

**Done without signing** (2026-12-05, "Release-stage evidence from clean
commits" above): the clean committed release-mode stage at `dc435be9` and its
validation, the unsigned production launchers built at that commit, the
unsigned release fixture gates, and the installer ROM-placement test. Every
signed step below starts from a fresh stage at the release commit; the r178
stage is evidence for `dc435be9` only.

**Required before publication.** Each item has its own precondition, and none
stands in for another.
- **Incomplete:** every check that needs a signed release candidate. No
  signed v0.6.0 file exists, so items 1, 2 (on the candidate), 4, 5 and 6
  have not run.
- **Partial evidence already recorded:**
  - the unsigned package, launcher and installer checks under "Done" in the
    gate status below;
  - the partial installed-build play under item 8.

1. **Signing authorization, then a signed Win64 dry run.** The run starts only
   once signing is authorized for the chosen release commit:
   - production launchers (`build\launcher-win64`,
     `build\launcher-portable-win64`; `build-installer-preview.ps1:112`,
     `build-portable-preview.ps1:54` at `22dc5109`);
   - the game and both launchers signed;
   - `seal-signed-package.ps1 -Architecture x64`;
   - the `-Release -Architecture x64` installer with a signed setup image and
     uninstaller, and the `-Release -Architecture x64` portable;
   - `verify-release-signatures.ps1` on each;
   - `write-release-checksums.ps1`, then its `-VerifyDir`.
2. Confirm that the v0.6.0 candidate's signing subject equals v0.5.0's, and
   that `verify-release-signatures.ps1` accepts the expected profile EKU. The
   updater compares the subject only.
3. **A clean Windows x64 guest.**
   - **Why not this machine's profile:** its production player data and
     `HKCU\Software\Sightline` exist although the production app is not
     installed (above), so a production-AppId test here would use them.
   - **Nothing usable without an administrator step on this machine**
     (`r245/manifest.md`, 2026-12-06):
     - **Windows Sandbox** (`Containers-DisposableClientVM`) is disabled.
       Enabling it needs elevation and a restart. It gives one disposable
       session with no checkpoints.
     - **Hyper-V** is enabled, but `Get-VM` and `Get-VMHost` refuse in a
       non-elevated session.
       - So any existing VMs could not be listed, and none is known to
         exist or not to exist.
       - `hvc list` returned no compute-system rows to this account.
       - A file-name search of selected folders found no Windows-like guest
         image. The folders were Downloads, `D:\` to depth 1, and the standard
         Hyper-V, `VMs` and `ISO` folders; the Hyper-V ProgramData folder
         was not listable. Other locations were not searched.
       - Using Hyper-V needs elevated management or Hyper-V Administrators
         membership, a Windows guest (an existing VM or installation media)
         and a licence.
       - It gives checkpoints, and can also host the 32-bit Windows that
         item 7 needs.
     - **Docker Desktop** gives no desktop profile for a per-user Inno
       install.
4. **Direct in-place upgrade in that guest, before publication.**
   - **Isolation:** the installer is per-user (`sightline.iss:63,65`), so the
     production AppId touches only the guest's profile.
   - **Steps:**
     - install the published v0.5.0 setup (`11279a82…c7b4`, above);
     - give it a ROM, a save and changed settings;
     - take a checkpoint, if the guest has them;
     - run the signed v0.6.0 candidate `setup.exe` directly.
   - **Scope:** this is the file the v0.5.0 updater starts after its checks
     (`Start-Process`, `update-sightline.ps1:85` at the `v0.5.0` tag). It does
     not exercise the updater itself.
   - **Go needs every one of these observed:**
     - the setup's signature is Valid, with v0.5.0's subject;
     - setup runs in 64-bit install mode into the same `Programs\Sightline`
       folder;
     - the installed images are x64 apart from the x86 Inno support programs;
     - the uninstall entry names the new uninstaller;
     - v0.5.0's `unins000` pair and "Sightline settings" link are retired
       ("Upgrade from v0.5.0's 32-bit install mode" below);
     - the ROM path, `config.ini` and `eeprom.bin` are unchanged, and a level
       loads with them.

     Any other outcome is no-go.
5. **Uninstall and reinstall, on the same guest.**
   - Keep, and a silent uninstall, should leave the save, settings and ROM
     path in place; record what each actually leaves.
   - Then reinstall v0.5.0 over v0.6.0 and record what happens. Rollback is
     not implemented.
6. **Updater logic, from fixtures only.** There are two separate fixture
   tests, one run and one open. Neither is a network upgrade, and neither
   starts a setup.
   - **The tagged v0.5.0 script: run, with its HTTP requests stubbed.**
     - **What it does:** `test-updater-v050.ps1` (`cf74cdbf`) exports the
       exact `v0.5.0`-tagged updater (blob `9a09d12d`, checked by hash). It
       runs it with:
       - the network calls and `Start-Process` replaced by logging stubs;
       - a dead default proxy;
       - a fresh per-case `LOCALAPPDATA` under `build\updater-test`.
     - **Fixtures:** the published signed v0.5.0 setup, standing in for a
       v0.6.0 installer, and the launcher from the published v0.5.0 portable
       ZIP. Both are Valid, with one subject.
     - **Result (`r249/manifest.md`):** 7 of 7 cases pass. They are: stable
       offer among decoy assets, bad digest, missing asset, already current,
       draft, prerelease and wrong URL. Six edits of the exported script each
       make the run fail. An independent review rerun of the seven cases also
       exited 0.
     - **What it shows:** the tagged script's release-record decisions only.
       No signed v0.6.0 installer was involved. The updater's HTTP requests
       were stubbed, so no live release query or download took place. The
       process as a whole was not isolated from the network: Windows'
       certificate chain and revocation lookups during the signature checks
       were not intercepted or measured.
   - **The working-tree script with the signed candidate: open.**
     - **What runs:** `test-updater.ps1` with the signed launcher and setup,
       in four cases: accepted update, bad checksum, missing installer, and
       already current.
     - **What it is not:** the test runs the working tree's copy of the
       updater with `Invoke-RestMethod`, `Invoke-WebRequest` and
       `Start-Process` replaced by local stubs (`test-updater.ps1:44-56`). So
       it is evidence for the decision logic and the signature check only. It
       is not a network upgrade, does not run the installed v0.5.0 copy, and
       starts no setup.
     - **Why it is open:** it needs the signed candidate (item 1).
7. **The 32-bit refusal.**
   - On a 32-bit Windows, if one is available: the old updater's download of
     the x64 installer. Observe whether it refuses and leaves no partial
     install.
   - Otherwise, record it as untested. Before a release decision it is either
     tested or explicitly accepted as a documented gap.
8. **Play of an installed build: partial, still open.** This is the "Open,
   owner play of an installed build" item under the gate status below.
   - Earlier controller previews were played (backlog B-132). Their later
     corrections and controls remain unconfirmed in play.
   - No play report has been received for the current r239 build.
   - It is separate from signing and from items 3-7.

These are in addition to the gates above. The cartridge trace gate has a
combined PASS (2026-12-03, recorded above).

**Only after publication: the v0.5.0 updater network smoke test.**
- **Why it cannot run earlier.** v0.5.0's updater
  (`tools/windows/launcher/update-sightline.ps1` at the `v0.5.0` tag, blob
  `9a09d12d`):
  - takes only `-Quiet` and `-AcceptUpdate` (`:8`). No parameter,
    environment variable or settings file selects another endpoint;
  - reads `https://api.github.com/repos/mscrnt/Sightline/releases/latest`
    (`:37`), and refuses a record marked draft or prerelease (`:39`);
  - requires an asset named `Sightline-v<next>-setup.exe`, at exactly the
    public download URL, with a `sha256:` digest (`:47-57`).

  A draft, a prerelease or an unpublished candidate therefore never reaches
  it. It can meet v0.6.0 only once v0.6.0 is the public latest release. The
  working tree's copy keeps these rules and adds only `-ResultFile` (above).
- **The test:**
  - restore the guest to its v0.5.0 state;
  - press "Check now" in the installed v0.5.0 launcher.
- **What to observe:**
  - the offer names 0.6.0;
  - the download lands in `%LOCALAPPDATA%\sightline\updates`;
  - the digest and subject checks pass and setup starts;
  - then everything listed for item 4.
- **Status:** open until it is run on the published release. Nothing before
  publication closes it.
- **If it fails: a possible mitigation, untested, with no guaranteed cutoff.**
  Responding to a failure is an incident decision taken at that time. One
  option is to mark the release prerelease or return it to draft:
  - **Why it might help:** GitHub's "Get the latest release" returns "the
    most recent non-prerelease, non-draft release, sorted by the created_at
    attribute"
    (https://docs.github.com/en/rest/releases/releases#get-the-latest-release,
    read 2026-12-06), and the updater refuses both kinds (`:39`). Later
    checks could therefore stop being offered v0.6.0.
  - **What is not known:** how quickly that takes effect has not been
    verified, including for cached responses and for checks or downloads
    already in progress.
  - **What it cannot do:** roll back copies that have already upgraded.
    Going back to v0.5.0 from them is only as good as what item 5 observed.

**Image width of the installed program (checkpoint `22dc5109`,
`r196/manifest.md`).**
- **x64:** the game, both launchers, `SDL2.dll`, `libwinpthread-1.dll`, and
  every image of the bundled XBLA converter runtime (embedded amd64 Python,
  its wheels, and the 7-Zip helper).
- **The 7-Zip helper** `tools\xbla\vendor\7z.exe` is `x64\7za.exe` from
  7-Zip Extra 26.06, SHA-256
  `dd3757f31c97e33776f2590317d4fb12f2da075db3dbb1e3f94d0f2a01d84ffa`.
  `build-xbla-runtime.ps1` extracts it from the pinned `7z2606-extra.7z` and
  checks that pin. The x86 `7zr` that opens the archive at build time is not
  shipped; toolkit stages built before `22dc5109` shipped it.
- **x86 support programs:** Inno Setup's `setup.exe` and its uninstaller
  `unins000.exe` stay x86.
  - Inno Setup 6.7.1 always builds Setup, and the uninstaller generated from
    it, as a 32-bit program (its 6.7.0 release notes).
  - Replacing Inno would put the v0.5.0 AppId and in-place upgrade path at
    risk.
  - The installer is therefore not 100 % x64.
- **Measured** in an isolated unsigned test-identity install (`7875d6c3`,
  package staged at `9e1361c6`): 66 PE images (`.exe`, `.dll`, `.pyd`), 65
  x64 and one x86, `unins000.exe`.
- **Enforced:**
  - **Image width.** The runtime and toolkit builders and
    `build-installer-preview.ps1` refuse any non-x64 `.exe`, `.dll` or `.pyd`
    vendor image and name its path (`validate-package.ps1 -ImageOnly`).
    - A `.pyd` is a Python extension module, a DLL that `python.exe` loads.
      The vendored runtime holds 47 of them, from the hash-pinned amd64
      inputs (`build-xbla-runtime.ps1:20-22`). Up to `e1b2ce06`, `-ImageOnly`
      checked `.exe` and `.dll` only.
    - The current toolkit and runtime stages pass with 60 images each.
    - A staged package checked without `-ImageOnly` is still width-checked on
      `.exe` and `.dll` only. It ships no Python.
  - **Install mode.** `test-release-architecture.ps1` preprocesses
    `sightline.iss` with the defines `build-installer-preview.ps1` passes, for
    the release, signed, preview and test-identity scripts. It stops before
    compiling.
    - Each Win64 script must hold exactly one
      `ArchitecturesAllowed=x64compatible` and one
      `ArchitecturesInstallIn64BitMode=x64compatible` in `[Setup]`. The x86
      scripts must hold neither.
    - Five mutated copies of the script must each fail for the named reason:
      the mode line deleted, commented out, set to `x64os`, or overridden by
      a later empty line, and the allow rule deleted.
  - **Gate:** 41 passed and 1 signed-sample skip (`r235/manifest.md`).
    Removing the mode line from a copy of the script fails the 4 Win64
    script checks. Running the harness against the `e1b2ce06` validator
    fails the 7 `.pyd` checks.
    - Earlier 23-check runs: `22dc5109` (`r197/manifest.md`) and `df00005a`
      (`r234/manifest.md`).
  - **Limits:**
    - The test passes `Win64Payload` itself. That the builder passes it for
      `-Architecture x64` (`build-installer-preview.ps1:158`) is not exercised
      by compiling a setup.
    - The mode of a compiled setup is shown by its install log ("64-bit
      install mode: Yes", `r233`), not by this test.
- **Census at `df00005a`** (`r234/manifest.md`; `r234/pecensus.py` reads every
  file by MZ/PE signature, not extension, and also opens ZIP and wheel
  members):
  - **Shipped, x64:**
    - the installed r233 payload: 65 x64 images plus the x86 `unins000.exe`;
    - the package stage: 3 images;
    - the XBLA toolkit and runtime stages: 60 images each;
    - the production, portable and test launchers.
  - **Helpers started at run time are x64.** Setup runs
    `{sys}\WindowsPowerShell\v1.0\powershell.exe` for XBLA preparation
    (`sightline.iss:334,351`):
    - in 64-bit install mode (`sightline.iss:60`), a probe Inno program measured
      that this is the 64-bit System32 PowerShell, and so is the nested
      `$PSHOME` PowerShell that `tools/windows/installer/prepare-xbla.ps1:612`
      starts;
    - without that line the same call runs the 32-bit SysWOW64 PowerShell, so
      `sightline.iss:60` is what keeps XBLA preparation x64. At `df00005a` no
      test asserted it; the install-mode check above now does;
    - everything else started at run time is x64: setup's `rom-check.exe` (the
      launcher) and `7z.exe`, the vendored `python.exe`, and the 7-Zip helper the
      converter calls (`tools/worldasset/stagechars.py:719`);
    - the launcher's update check uses the System32 PowerShell of an x64
      process;
    - the game starts no process.
  - **x86 by design:**
    - the Inno Setup wrapper `setup.exe`, its transient inner setup program, and
      `unins000.exe`;
    - not shipped: the parity oracle `build/win32` and the x86 launcher builds
      in `build/launcher`, which `build.ps1` and `build-launcher.ps1` still
      produce by default;
    - not shipped: the build-time `7zr-26.06.exe`.
  - **Not removed:** toolkit and runtime stages built before `22dc5109` still
    hold the x86 7-Zip helper, and the installer builder refuses them.
  - **Scope:** a PE census shows image widths and the measured helper chain.
    It does not prove every gameplay or installer path.
- **`test-xbla-sevenzip.ps1`** runs, on synthetic archives, the exact
  commands of three callers and compares every result with `7zr`:
  - setup's archive check, also started from a 32-bit parent as Inno starts
    it;
  - the converters' index and extractions;
  - the runtime builder's extraction.

  It gives 18 of 18 on the toolkit copy and on the installed copy (r196), and
  on the toolkit copy again at `22dc5109` (r197). That shows command and exit
  code compatibility on synthetic archives only.
- **Not tested:** a real XBLA conversion, which needs a player-supplied
  archive, and setup's archive check through the interactive wizard.

**Upgrade from v0.5.0's 32-bit install mode (r236-r238).** Inno keeps the
32-bit and 64-bit uninstall logs of one AppId apart ("the 32-bit and 64-bit
uninstall logs are kept separate",
https://jrsoftware.org/inno-setup/documentation/topic_sameappnotes.htm).
- **Measured without a fix (r236, again as r237 baseline B2):** a 64-bit mode
  install over v0.5.0 writes a new `unins001.*` and points the uninstall entry
  at it. Its uninstall then leaves `unins000.exe`, `unins000.dat`, 682 empty
  folders and v0.5.0's "Sightline settings" Start-menu link.
- **Fix (`tools/windows/installer/upgradecleanup.iss`):**
  - after a 64-bit mode install, the earlier uninstaller is retired: its
    `.exe`, `.msg` and `.dat` are deleted only when the `.dat` header is a
    32-bit mode log of this AppId, this install's own log is exactly a 64-bit
    mode log of this AppId, and the uninstall entry names this install's
    uninstaller. The old uninstaller is never run;
  - v0.5.0's settings link is deleted only when it opens
    `<app>\Sightline.exe --settings`, the program folder is a plain folder,
    and neither the group folder nor any folder above it is a reparse point;
  - after uninstall, empty folders under `data`, `LICENSES` and `tools`, then
    the program folder if empty, are removed. Nothing holding a file is
    removed, and no deletion follows a junction or symbolic link.
- **Measured (r238):** inside Setup, a path through a junction created by a
  non-administrator account fails with error 448
  (`ERROR_UNTRUSTED_MOUNT_POINT`), while the junction itself stays readable;
  the system junctions `%USERPROFILE%\Local Settings` and `Application Data`
  are followed. The group-path check is therefore shown deciding on its own
  through `Local Settings` (`test-installer-upgradecleanup.ps1`, case T); a
  group folder that is itself a followed junction cannot be created on a
  non-administrator account, so that case is checked on the path function
  alone.
- **Evidence (`r237/manifest.md`, `r238/manifest.md`):** unsigned
  disposable test identities, both installers built from the v0.5.0 tag and
  the working tree. Upgrade then Keep
  or Remove leaves no program folder, entry or link; Keep preserves save and
  settings byte for byte. A player file under `tools\xbla` survives with its
  folders. Fresh install, reinstall and uninstall logs match the unfixed
  build apart from the added import lines. A setup aborted midway leaves the
  v0.5.0 entry, uninstaller and links in place, and a rerun completes.
- **Limits:** file symbolic links cannot be created on the test account, so
  that guard is checked only by inspection. A file that only v0.5.0
  installed would no longer be removed by an uninstaller (none was measured).
  Empty folders a player created under `data`, `LICENSES` or `tools` are also
  removed. The published v0.5.0 setup and the updater path were not run.
  Folders above the program folder are not checked for links: the retired
  uninstaller and swept folders lie inside it, on the path Setup itself
  installed through. Subst and mapped drive letters are not reparse points
  and are not detected.

**Gate status (2026-12-06, clean HEAD `766b5a29`; items through r212 were
recorded at `fdd9abc1`):**
- **Done (unsigned x64, automated or isolated):**
  - at `766b5a29`, the r239 isolated installed preview (`r239/manifest.md`):
    - built from the clean tree: `package-release.ps1 -Preview -Architecture
      x64` (22 files, validator PASS), a fresh XBLA toolkit, and
      `build-installer-preview.ps1 -Architecture x64 -TestIdentity cc7a7fb9`;
      the installed `VERSION.txt` records canonical commit `766b5a29`;
    - the game equals r233's in every PE section (only the stamp and
      checksum differ), and the toolkit equals r233's in all 2,281 files;
    - a silent install to the default per-user folder: 64-bit install mode,
      66 PE images, 65 x64 and one x86 (`unins000.exe`), every installed file
      equal to the stages, and nothing of the identity left after uninstall;
    - an upgrade from a synthetic v0.5.0-style 32-bit installer of the same
      test identity (the v0.5.0 tag with only the identity replaced), with
      the r238 scenarios: Keep and Remove uninstall, reinstall, a player file
      in the program folder, and an upgrade aborted midway. The obsolete
      `unins000` pair and "Sightline settings" link were removed; saves,
      settings and `RomPath` were unchanged; all 7 scenarios passed;
    - the installer gates and `test-release-architecture.ps1` (41 passed, 1
      signed-sample skip);
    - the cleanup itself and its guards: "Upgrade from v0.5.0's 32-bit
      install mode" above (`r237/manifest.md`, `r238/manifest.md`);
  - at `50807a29`, the installed and portable checks in "Isolated install,
    portable and wizard checks" above:
    - silent and interactive installs under test identities;
    - each copy's own model root measured in the real game;
    - Original, Community HD and XBLA rendered;
    - wizard validation, cancel, and a first launch from the wizard's
      settings;
    - the portable package's contents;
  - at `23aec282`, the test-identity uninstall choices listed under "Observed
    only under a test identity", and an installed launch into Dam
    (`r191/manifest.md`);
  - at `22dc5109`, the x64 7-Zip helper above;
  - at `fdd9abc1`, clean tree, headless (`r209/manifest.md`):
    - the full headless profile, 49 of 49;
    - the romtree cartridge-view comparison, 314 of 314 identical to r157's
      `pre-b3018377`, with its mutant control at 313;
    - neither is owner play;
  - at `fdd9abc1`, an unsigned release-mode stage (`r210/manifest.md`):
    - a fresh 308-object x64 compile;
    - `package-release.ps1 -Architecture x64`, not `-Preview`: 22 files and 3
      PE images, all x64 and unsigned;
    - the package validator passes on the stage and on the ZIP;
    - the game image equals the `dc435be9` release stage's apart from the PE
      timestamp and checksum;
    - it is pre-signing evidence, not a release candidate. Signing modifies
      files in place, so the signed run stages afresh;
  - at `fdd9abc1`, the production launchers rebuilt (`r211/manifest.md`):
    - `build-launcher.ps1 -Architecture x64`, with and without `-Portable`;
    - x64 and unsigned, reproducible apart from the PE timestamp and checksum;
    - `test-launcher-options.ps1 -Architecture x64`: 466,690 checks, 0
      failed;
    - image-only validation passes on both;
    - `test-release-architecture.ps1`: 23 passed, 1 signed-sample skip;
    - `--verify-rom`: 8 of 8;
  - the signing inputs at `fdd9abc1`, with full hashes, and the B1-B11 order
    corrected for them (`r212/PACKET.md`):
    - r195's toolkit `stage-a91e5722…` ships the x86 7-Zip helper, which
      `build-installer-preview.ps1:87-89` refuses;
    - the x64 toolkit `stage-676338c7…` verifies, with 2,280 rows and 0
      mismatches;
    - nothing was signed.
- **Untested through the wizard:**
  - the Community HD download;
  - XBLA source-archive conversion;
  - ROM Copy and Move placement. The placement code itself is covered by
    `test-installer-romplace.ps1` (r178).
- **Open:**
  - the signed candidate (item 1), with release signing, sealing and the
    signed installer and portable packages. No signed v0.6.0 file exists;
    every stage, launcher and installer above is unsigned;
  - which commit is signed and tagged. v0.5.0's package records a `master`
    commit and the tag `v0.5.0`. If the signed commit is not `fdd9abc1`, the
    r209-r211 runs repeat at that commit (`r212/PACKET.md`);
  - its signing subject and EKU (item 2). Three things are kept apart:
    - **Preflight observation (2026-12-06, read-only; `r241/PACKET.md`
      section 2, corrected by `r242/ADDENDUM.md`):**
      - the profile's own certificate records identify its profile-specific
        EKU, which stays the same for the profile's lifetime and changes only
        if the profile is recreated;
      - each record's subject equals v0.5.0's;
      - the Azure CLI was signed in, and the profile read as Active.
      - This supersedes the earlier "EKU recorded nowhere; read from the
        portal" (`r195/manifest.md`, `r205/SIGNING-INPUTS.md`). Values are kept
        in those records, not here.
    - **Freshness at signing time:**
      - re-read the profile immediately before signing: it is Active, and its
        newest certificate lists that EKU and v0.5.0's subject;
      - the CLI session must still be valid then. Its lifetime was not
        measured, so it may need a new sign-in.
    - **Authorization:** the signing run itself is still unauthorized.

    The signing, sealing, checksum and updater scripts are unchanged since
    the r159 preflight (rechecked at `fdd9abc1`, `r212/collect.txt`);
  - the clean x64 guest, and in it the direct in-place v0.5.0 to v0.6.0
    upgrade, uninstall and reinstall (items 3-5). No guest is usable without
    an administrator step on this machine (`r245/manifest.md`, 2026-12-06;
    earlier `r205/env-check.txt`, `r195/owner-inputs.txt`):
    - Windows Sandbox is disabled;
    - Hyper-V is enabled, but its VMs cannot be listed without elevation, so
      whether any exist is unknown. A search of selected folders found no
      Windows-like guest image; other locations were not searched;
    - VirtualBox, VMware and QEMU are absent;
    - this machine's profile is unsuitable (above).

    The r236-r239 upgrades ran unsigned installers rebuilt from source under
    disposable test identities. They do not cover the published signed
    v0.5.0 setup, the production AppId, folders and key, v0.5.0's updater,
    or a signed v0.6.0 setup, so this gate stays open;
  - the updater fixtures (item 6), logic evidence only:
    - **the tagged v0.5.0 script's fixture, with its HTTP requests stubbed:
      run.** 7 of 7 cases pass, and six mutation controls fail as required
      (`r249/manifest.md`). It used a v0.5.0 stand-in installer, not a
      signed v0.6.0 one;
    - **the working-tree `test-updater.ps1` run with the signed candidate:
      open;**
- **Possible only after publication:** the v0.5.0 updater network smoke test
  ("Only after publication" above). No fixture or stubbed run stands in for
  it.
- **Untested:** the 32-bit refusal (item 7).
  - No 32-bit Windows is available here (`r178/prereq-metadata.txt`, rechecked
    in `r195/owner-inputs.txt`).
  - Before a release decision it is either tested on x86 Windows 10, or
    explicitly accepted as a documented untested gap.
- **Open, owner play of an installed build:**
  - what to cover:
    - the campaign, including Control after a failed or aborted Archives
      attempt;
    - audio, controllers, presentations, display and the launcher pages;
    - the wizard paths listed above;
  - the current copy is the isolated, unsigned test-identity installer
    `build/diag/r239/owner-play/Sightline-v0.6.0-test-cc7a7fb9-setup.exe`,
    with the card `build/diag/r239/PLAYTEST.md` (`r239/manifest.md`):
    - SHA-256
      `c7ca164863e34e07712a12935da20c919a4c41fe9cfb26ddda6d0873e9b91353`,
      29,348,052 bytes, not signed; the same bytes are at
      `build/installer-test-cc7a7fb9-win64/candidate-150890d2db4f4614b32aa0adf557142e/`;
    - built at `766b5a29`; its isolated checks are listed under "Done"
      above;
    - it installs under AppId `SightlineTestPreview-cc7a7fb9`, with its own
      program folder (`Programs\Sightline Test cc7a7fb9`), data folder
      (`sightline-test-cc7a7fb9`) and settings key
      (`Software\SightlineTest-cc7a7fb9`), apart from production and the
      other test copies; installing it is a fresh install, not an upgrade of
      the player's v0.5.0;
    - setup (`setup.exe` and its transient inner program) and the uninstaller
      `unins000.exe` are x86 Inno Setup support programs. The shipped game,
      both launchers, the DLLs and the runtime helpers (the vendored Python,
      its extension modules and `7z.exe`) are x64;
    - its identity objects were absent after the r239 checks, so the first
      install is a fresh one;
    - the card marks as untested: the update check of an unsigned build
      (it only reports "unsigned"), the real signed updater, a real v0.5.0
      production upgrade, and the wizard and Keep/Remove dialog driven by
      hand;
  - no owner play report has been received for this build;
  - earlier copies, superseded for owner play:
    - r233 `Sightline-v0.6.0-test-115b0723-setup.exe` (`r233/manifest.md`,
      SHA-256
      `f4970a25685afffee7d7a4c1fe77644ea368bf3a8916330dd24b0ea7ab57a9a0`,
      built at `df00005a`). Same game and toolkit as r239 without the
      upgrade cleanup. r233's own isolated checks installed and removed it;
      its identity objects were absent before and after r239 (2026-12-06),
      which shows only that it is not installed now;
    - r203 `Sightline-v0.6.0-test-7875d6c3-setup.exe` (`r203/manifest.md`,
      SHA-256
      `c6c3f3fd4543caf65f117af926af653130d36f9ebfaf75528eb65770cf8c06f7`,
      r196's build, package staged at `9e1361c6`).
      Measured 2026-12-06 by metadata only: its program folder was created
      at 02:00:49 UTC that day, its uninstall entry reads
      `0.6.0-test-7875d6c3`, and its data folder holds one run folder. No
      play report for it is recorded here;
    - no play report was received for the r184 portable copy that r203
      replaced. Its `player-data` folder held only the `assets` junctions
      created with it (`r197/manifest.md`);
  - earlier controller previews were played (backlog B-132). B-132's
    corrections after the Dam play, and its unconfirmed controls, remain
    unconfirmed in play.
- **Open, the late Control hang from the native playtest:**
  - the bounded native Control runs recorded above (2026-12-01 builds) did not
    reproduce it;
  - the bounded headless Archives-to-Control probe
    `tools/windows/check-control-history.py` (`r201/manifest.md`,
    `r202/manifest.md`):
    - it passes on x86 and x64;
    - its no-fire negative control fails only the firing checks;
    - it boots Archives directly and teleports, drives an open-loop input
      script, and does not replay the player's history;
    - it does not reproduce the hang, and it is not a fix;
  - the old recording cannot be replayed exactly;
  - the cartridge Control traces replay cartridge input only;
  - no Control play of a `dc435be9`, `50807a29` or later build is recorded.
- **Not evidence for the native candidate:** the cartridge trace gate's
  combined PASS (above) replays archived per-level ROM images in the archived
  Ubuntu checkout. It does not compile this tree or run the native Win64 game.

v0.6.0 is not release-ready.
