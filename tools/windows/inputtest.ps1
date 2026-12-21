<#
.SYNOPSIS
    Build and run the headless keyboard / mouse / pointer translation test.

.DESCRIPTION
    Run from an ordinary Windows PowerShell prompt at the repository root:

        .\tools\windows\inputtest.ps1

    The Windows counterpart of tools/native/inputtest.sh, and the same idea:
    it links the REAL src/platform/sl_input.c against the stub SDL and stub
    front-end queries in tools/native/inputtest.c, so what is asserted is the
    shipping translation and not a second copy of it. No window, no ROM, no
    pointer, no compositor - which is the point, because every attempt to drive
    this path with a real pointer has produced contradictory readings.

    It exits 0 when every case and the main run pass, and non-zero when any
    of them fails. B-096 (docs/backlog.md), the long-standing set of failures
    in the main run, is RESOLVED as of 2026-12-03; see the end of this history.

    HISTORY. From 2026-09-06 until 2026-12-03 the script exited 1 on a clean
    tree, and that was a finding rather than a breakage in this script.
    tools/native/inputtest.c had last been updated at fbcc3a48;
    src/platform/sl_input.c had three commits after it, two of which changed
    behaviour the harness pinned - the per-platform mouse sign default
    (7936cbd0, B-071) and the removal of the mouse-becomes-the-stick aim
    routing (911603cc). 14 of 80 checks failed for those two reasons, all of
    them in the gameplay mouse-look sections. Making them match the binary's
    output then would have been a re-baseline of a playtest-validated hand
    measurement, which is its own commit touching nothing else.
    Recorded as B-096 in docs/backlog.md. 2026-09-17 (#38): the harness linked
    again (two link stubs it had rotted past) and gained the native action
    section, 12 checks, all passing; the pre-existing failures were unchanged
    in kind (22 of 117 then: the 14 above plus the 8 watch-stick checks that
    predated SL_WATCH_STICK = 70, 76e9404e). 2026-09-18 (#42): the SPRINT
    section, 8 checks, all passing; 22 of 125 pre-existing. 2026-09-18 (#46
    playtest): the INVERT MOUSE Y precedence cases - SL_MOUSE_INVERT
    against an ACTIVE store (the config governs, the env is ignored, the
    setter writes, the consumer's sign follows the state) and an INACTIVE
    one (the env seeds) - run as two extra PROCESSES before the main run,
    9 + 5 checks, all passing; the main run stayed 225 with the 22 above.
    2026-09-19 (#50): the MOUSE SENSITIVITY / SCOPED SENSITIVITY case
    (mouse-sens) runs as a third process - the default identity against the
    cc3a418a measurement, the step grid and clamps, lower / higher, the
    scoped percent under the game's scope predicate only, Invert Y composing,
    the watch pointer and the pad sticks unaffected. 2026-09-20 (#63 round
    6): the modern-pad case grew from 96 to 124 checks (the d-pad's four
    registry sources, the bumpers' scope-aware cycle and its stale rule,
    the held zoom level, the re-seeded presets); the main run was then 219
    with the same 22 B-096 failures (the wheel-onto-INTERACT case became two).
    2026-09-20 (#51): the CONTROLLER TUNING cases (pad-tune, and pad-tune-
    invert with SL_LOOK_INVERT=1) run as two more processes - the default
    identity against the 04b92554 transfer table, the look sensitivity and
    the two deadzones, the four stick layouts, the negative controls.
    2026-09-20 (#56): the HOLD / TOGGLE case (hold-toggle) runs as one more
    process - the HOLD identity against the 68fd4d1e table, the CROUCH and
    SPRINT toggle latches, the menu / watch isolation, the mode change, the
    resets, the remap and the negatives.
    2026-12-03: B-096 RESOLVED. The harness's assertions were rewritten
    against the current contracts, with no game source changed (the details
    are in B-096, docs/backlog.md):
      - the per-host mouse sign pair (B-071);
      - map_kbm's one look path with the N64 stick neutral;
      - the per-menu stick magnitudes;
      - the WEAPON WHEEL sources.
    Measured on the working tree before it was committed:
      - the main run was 258 checks, 0 failed, and the script exited 0;
      - with the pad-wheel case added, all nine processes passed, pad-wheel
        at 117 checks.

    Having no Windows runner is exactly why that rot went unnoticed, which is
    the case for this script existing rather than against it.

.PARAMETER Msys2Root
    Where MSYS2 lives, if it is not in one of the usual places. The
    SL_MSYS2_ROOT environment variable does the same thing. Same resolution
    order as build.ps1.
#>
[CmdletBinding()]
param([string]$Msys2Root)

$ErrorActionPreference = 'Stop'

$repo = Split-Path -Parent (Split-Path -Parent $PSScriptRoot)
$OUT  = Join-Path $repo 'build\win32'

# Same toolchain ladder as build.ps1: MSYS2 is a TOOLCHAIN PROVIDER only, and
# PATH is set for this script's children and restored on the way out.
if (-not $Msys2Root) { $Msys2Root = $env:SL_MSYS2_ROOT }
$roots = @()
if ($Msys2Root) { $roots += $Msys2Root }
$roots += @('C:\msys64', 'C:\msys2', "$env:SystemDrive\msys64")
$mingwBin = $null
foreach ($r in $roots) {
    $cand = Join-Path $r 'mingw32\bin'
    if (Test-Path (Join-Path $cand 'i686-w64-mingw32-gcc.exe')) { $mingwBin = $cand; break }
}
if ($null -eq $mingwBin) {
    Write-Error "inputtest.ps1: no mingw32 toolchain found. Run tools\windows\setup.ps1."
}
$CC = Join-Path $mingwBin 'i686-w64-mingw32-gcc.exe'

# SDL2 headers only - the harness DEFINES the SDL entry points it needs, so
# nothing links against the real library. -Dmain=SDL_main is stripped for the
# same reason build.ps1 strips it: it would rewrite this file's own main.
if ($env:SL_SDL_CFLAGS) {
    $sdlRaw = $env:SL_SDL_CFLAGS
} else {
    $pkgconf = $null
    foreach ($nm in @('pkgconf.exe', 'pkg-config.exe')) {
        $cand = Join-Path $mingwBin $nm
        if (Test-Path $cand) { $pkgconf = $cand; break }
    }
    if ($null -eq $pkgconf) {
        Write-Error "inputtest.ps1: no pkgconf/pkg-config in $mingwBin. Run setup.ps1."
    }
    $sdlRaw = (& $pkgconf --cflags sdl2) -join ' '
    if ($LASTEXITCODE -ne 0 -or -not $sdlRaw) {
        Write-Error "inputtest.ps1: pkgconf could not describe sdl2. Run setup.ps1."
    }
}
$SDL_CFLAGS = @($sdlRaw -split '\s+' |
                Where-Object { $_ -ne '' -and $_ -ne '-Dmain=SDL_main' })
$SDL_CFLAGS += '-DSDL_MAIN_HANDLED'

New-Item -ItemType Directory -Force -Path $OUT | Out-Null
$exe = Join-Path $OUT 'inputtest.exe'

# The harness restates the weapon wheel's three slot tables because
# src/native/sl_weapon_wheel.c needs the game and is not linked. Refuse to
# build if the restatement has drifted from the production initialisers.
function Get-WheelTable([string]$text, [string]$name) {
    $m = [regex]::Match($text, [regex]::Escape($name) + '\[SL_WHEEL_SLOTS\]\s*=\s*\{(.*?)\};', 'Singleline')
    if (-not $m.Success) { return $null }
    return (($m.Groups[1].Value -replace '/\*.*?\*/', '') -replace '\s+', '')
}
$prodText = Get-Content -Raw -LiteralPath (Join-Path $repo 'src\native\sl_weapon_wheel.c')
$stubText = Get-Content -Raw -LiteralPath (Join-Path $repo 'tools\native\inputtest.c')
foreach ($t in @('sl_wheel_slot_class', 'sl_wheel_slot_quick', 'sl_wheel_slot_hand_of')) {
    $p = Get-WheelTable $prodText $t
    $s = Get-WheelTable $stubText $t
    if ($null -eq $p -or $null -eq $s -or $p -ne $s) {
        throw "inputtest.ps1: the harness's $t differs from src/native/sl_weapon_wheel.c (production '$p', harness '$s')"
    }
}

# The sprint-transition case models the movement seam's cap rule, because the
# rule sits inside bondviewProcessInput and the game cannot be linked here.
# Refuse to build if the production rule no longer has the shape the model
# mirrors: a model that drifts proves nothing about the code it stands in for.
$seamText = Get-Content -Raw -LiteralPath (Join-Path $repo 'src\game\bondview2.c')
foreach ($line in @(
        '#define SL_SPRINT_Q 1.08f',
        'g_CurrentPlayer->speedforwards *= 1.08f;',
        'g_CurrentPlayer->speedforwards *= g_CurrentPlayer->speedboost;',
        'f32 sl_f = g_CurrentPlayer->speedforwards;',
        'f32 sl_s = g_CurrentPlayer->speedsideways * SL_SPRINT_Q;',
        'f32 sl_fmax = 1.08f * g_CurrentPlayer->speedboost;',
        'f32 sl_req = sqrtf(sl_f * sl_f + sl_s * sl_s);',
        'f32 sl_cap = sqrtf(sl_fmax * sl_fmax + SL_SPRINT_Q * SL_SPRINT_Q);',
        'if (sl_req > 0.0f && sl_req < sl_cap)')) {
    if (-not $seamText.Contains($line)) {
        throw "inputtest.ps1: the sprint seam in src/game/bondview2.c no longer contains '$line'; update the model in tools/native/inputtest.c (seam_speed) with it"
    }
}
# The seam must stay native-only, so the cartridge build sees none of it.
$guard = [regex]::Match($seamText, '#ifndef __sgi(?:(?!#endif).)*?sl_req < sl_cap', 'Singleline')
if (-not $guard.Success) {
    throw 'inputtest.ps1: the sprint seam is no longer inside a #ifndef __sgi guard.'
}

$savedPath = $env:PATH
$savedCwd  = (Get-Location).Path
try {
    $env:PATH = "$mingwBin;$env:PATH"
    Set-Location $repo
    # The decomp's own string routines (src/str.c) OVERRIDE the C library's in
    # the native link, and its strncpy writes n + 1 bytes for a short source
    # (Rare's, kept). Linked here too, so the harness runs the same strcpy /
    # strncpy / strcmp / strncmp the game runs - measured 2026-09-18 (#46): a
    # one-byte overflow that only the game showed. Compiled on its own against
    # the N64 include tree (str.h wants ultra64.h), which must not reach the
    # host-header files below.
    $strObj = Join-Path $OUT 'inputtest_str.o'
    & $CC @('-m32', '-O0', '-w', '-mno-ms-bitfields', '-Isrc', '-Iinclude',
            '-c', 'src/str.c', '-o', $strObj)
    if ($LASTEXITCODE -ne 0) { throw "inputtest.ps1: compile of src/str.c failed (exit $LASTEXITCODE)" }
    & $CC (@('-m32', '-O0', '-g', '-Wall', '-Wno-unused-parameter',
             '-mno-ms-bitfields', '-o', $exe,
             'tools/native/inputtest.c', 'src/platform/sl_input.c',
             'src/platform/sl_action.c', 'src/platform/sl_bindings.c',
             'src/platform/sl_bindings_editor.c', 'src/platform/sl_settings.c',
             'src/gfx/sl_wheel_objlayout.c', $strObj) + $SDL_CFLAGS)
    if ($LASTEXITCODE -ne 0) { throw "inputtest.ps1: compile failed (exit $LASTEXITCODE)" }
    # The INVERT MOUSE Y precedence cases run in their OWN processes first
    # (the settings store is a once-only singleton and read_env runs once per
    # process): a failure there is the exit code; the main run follows either
    # way, so a failure in either place stays visible in the output.
    $rcCases = 0
    foreach ($case in @('mouse-invert-store', 'mouse-invert-nostore', 'mouse-sens', 'modern-pad', 'pad-tune', 'pad-tune-invert', 'hold-toggle', 'pad-wheel', 'sprint-transition', 'aim-controls')) {
        $env:INPUTTEST_CASE = $case
        & $exe
        if ($LASTEXITCODE -ne 0) { $rcCases = $LASTEXITCODE }
    }
    Remove-Item Env:INPUTTEST_CASE -ErrorAction SilentlyContinue
    & $exe
    $rc = $LASTEXITCODE
    if ($rcCases -ne 0) {
        Write-Host "inputtest.ps1: an INVERT MOUSE Y / MOUSE SENSITIVITY case FAILED"
        $rc = $rcCases
    }
} finally {
    Set-Location $savedCwd
    $env:PATH = $savedPath
}
exit $rc
