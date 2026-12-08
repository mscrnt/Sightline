# Native replay regression checks

`tools/windows/verify-native-regression.ps1` runs two checks against the
executable you name, regardless of release version:

1. Replay every case in a pinned, private `sightline-native-playthrough/1`
   manifest. Input and sidecar hashes must match. The new native state trace
   must match the reference through its final tick; the runner reports the
   first changed tick, frame, and subsystem. A prefix is `PARTIAL`, not a pass.
2. Boot Dam in an isolated window and measure the 5 Hz weapon-wheel hold
   ending at 60 and 240 FPS presentation settings. The last held interval must
   be long and the first released interval must return to normal pacing. This
   exercises the presentation clock; it is separate from game-state replay.

Run the current Windows build:

```powershell
powershell -NoProfile -ExecutionPolicy Bypass -File tools/windows/verify-native-regression.ps1
```

Use `-Exe` to test another executable and `-OutDir` for a new evidence folder
under `build/diag`. Results include executable and ROM hashes, individual
logs, and `report.json`. The default corpus is
`%LOCALAPPDATA%\Sightline\regression-corpus\native-v1` (with its
`manifest-v3.json`, containing the 21 stage IDs used by the native parity
gate). These are bounded stage starts: Dam is 500 pumped frames and the other
20 cases are 1000 pumped frames. They give a fast state baseline, not a full
mission route. To establish one on
another machine, capture a deterministic private recording and catalog it:

```powershell
.venv\Scripts\python.exe -I -B tools/windows/verify-native-playthrough.py capture --out build/diag/native-dam-capture --frames 500 --capture-level 33
.venv\Scripts\python.exe -I -B tools/windows/verify-native-playthrough.py catalog --corpus build/diag/native-dam-capture/runs --manifest build/diag/native-dam-manifest.json
```

Then pass those paths as `-Corpus` and `-Manifest`. The capture is a **new
reference**, so review it before adopting it; never replace a failing
reference simply to make a new build pass. Keep the corpus and manifest
outside Git. The runner requires the owned local ROM but never copies it into
the corpus or output.

The two saved owner playthroughs with F8 marks contain seven marks in total
(one on 2026-12-05 and six on 2026-12-06). Their `input`, `input.vis`,
`input.ticks`, and `input.move` counts differ; the engine rejects both as exact
replays before tick one. Their screenshots, positions, and traces remain useful
for diagnosis and manual visual retests. The catalog pins their mark text and
hashes, and the runner reports these cases `INCOMPLETE`; they must not become
passing automated state cases by shortening them. This suite
does not compare pixels, prove XBLA or Community HD texture appearance, check
the installed package, or detect leaks. Use the existing visual, installer,
memory, parity, and cartridge trace gates alongside it. Future recordings
that close with matching sidecars can be added as manifest cases without
changing this runner.
