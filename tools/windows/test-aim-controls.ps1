<#
.SYNOPSIS
    The AIM CONTROLS (v0.6.1), asserted through the real input path on both
    architectures, with mutants.

.DESCRIPTION
    Run from an ordinary Windows PowerShell prompt at the repository root:

        .\tools\windows\test-aim-controls.ps1 -Architecture x64

    WHAT IT DECIDES. While the player is in sights, the keyboard controls that
    strafe and move back outside aim must lean him and crouch him instead, and
    nothing else about movement, the bound CROUCH control, the HOLD / TOGGLE
    modes or the controller may change. The assertions themselves live in
    tools/native/inputtest.c (INPUTTEST_CASE=aim-controls), which links the
    REAL src/platform/sl_input.c, sl_action.c, sl_bindings.c and sl_settings.c
    against stub SDL entry points - so what is asserted is the shipping
    translation and not a copy of it. This script is what makes that case
    trustworthy: it pins the game-side lines the design rests on, proves the
    production caller really calls the new query, refuses stale objects, and
    then breaks the implementation six ways and requires the case to FAIL on
    every one.

    WHY BOTH ARCHITECTURES. The shipping game is built x86 and x64 from these
    same files, and the x64 port's recorded failure mode is pointer width and
    implicit declarations (docs/backlog.md). -Werror=implicit-function-
    declaration is passed for the same reason.

    WHAT IT DOES NOT DO. It starts no game process, reads no ROM and touches no
    player data. The case's scratch config goes in this run's own folder:
    INPUTTEST_SCRATCH hands the case a fresh directory per invocation and the
    case points SL_CONFIG inside it, refusing outright if the file is already
    there, so no two runs share a path and nothing pre-existing is overwritten
    or deleted. Two checks carry that rather than prose - the case REPORTS the
    path it used and it must be the one handed in, under this run's folder; and
    no child of this run may leave a file on the shared fallback path the case
    uses when it is given no folder. The run-folder listing is an inventory for
    the record and proves nothing about writes elsewhere.
    The REPLAY half of the evidence - that a recorded stream reproduces the
    lean and the crouch through the real binary - is
    tools/windows/test-aim-replay.py, a separate case.

.PARAMETER Architecture
    x86 or x64. Default x86, so an invocation without the switch keeps the
    smaller of the two.

.PARAMETER Msys2Root
    Where MSYS2 lives, if it is not in one of the usual places. The
    SL_MSYS2_ROOT environment variable does the same thing. Same resolution
    order as build.ps1.

.PARAMETER OutDir
    Where to write the objects, the executables and the evidence. Defaults to
    a fresh build\diag\aim-controls-<arch>-<stamp> folder; the folder must not
    already exist, so no run can overwrite another's evidence.
#>
[CmdletBinding()]
param(
    [ValidateSet('x86', 'x64')][string]$Architecture = 'x86',
    [string]$Msys2Root,
    [string]$OutDir
)

$ErrorActionPreference = 'Stop'
$repo = Split-Path -Parent (Split-Path -Parent $PSScriptRoot)

# ---------------------------------------------------------------- toolchain --
if (-not $Msys2Root) { $Msys2Root = $env:SL_MSYS2_ROOT }
$roots = @()
if ($Msys2Root) { $roots += $Msys2Root }
$roots += @('C:\msys64', 'C:\msys2', "$env:SystemDrive\msys64")
if ($Architecture -eq 'x64') {
    $sub = 'mingw64\bin'; $gcc = 'x86_64-w64-mingw32-gcc.exe'; $mflag = '-m64'
} else {
    $sub = 'mingw32\bin'; $gcc = 'i686-w64-mingw32-gcc.exe'; $mflag = '-m32'
}
$mingwBin = $null
foreach ($r in $roots) {
    $cand = Join-Path $r $sub
    if (Test-Path (Join-Path $cand $gcc)) { $mingwBin = $cand; break }
}
if ($null -eq $mingwBin) {
    throw "test-aim-controls.ps1: no $sub toolchain found. Run tools\windows\setup.ps1."
}
$CC = Join-Path $mingwBin $gcc
$OBJDUMP = Join-Path $mingwBin 'objdump.exe'
if (-not (Test-Path $OBJDUMP)) {
    throw "test-aim-controls.ps1: no objdump in $mingwBin; the relocation check cannot run."
}

if ($env:SL_SDL_CFLAGS) {
    $sdlRaw = $env:SL_SDL_CFLAGS
} else {
    $pkgconf = $null
    foreach ($nm in @('pkgconf.exe', 'pkg-config.exe')) {
        $cand = Join-Path $mingwBin $nm
        if (Test-Path $cand) { $pkgconf = $cand; break }
    }
    if ($null -eq $pkgconf) {
        throw "test-aim-controls.ps1: no pkgconf/pkg-config in $mingwBin. Run setup.ps1."
    }
    $sdlRaw = (& $pkgconf --cflags sdl2) -join ' '
    if ($LASTEXITCODE -ne 0 -or -not $sdlRaw) {
        throw 'test-aim-controls.ps1: pkgconf could not describe sdl2. Run setup.ps1.'
    }
}
$SDL_CFLAGS = @($sdlRaw -split '\s+' |
                Where-Object { $_ -ne '' -and $_ -ne '-Dmain=SDL_main' })
$SDL_CFLAGS += '-DSDL_MAIN_HANDLED'

# ------------------------------------------------------------- run folder ----
if (-not $OutDir) {
    $stamp = (Get-Date).ToString('yyyyMMdd-HHmmss')
    $OutDir = Join-Path $repo "build\diag\aim-controls-$Architecture-$stamp"
}
if (Test-Path -LiteralPath $OutDir) {
    throw "test-aim-controls.ps1: $OutDir already exists; every run writes a fresh folder."
}
New-Item -ItemType Directory -Force -Path $OutDir | Out-Null
$mutDir = Join-Path $OutDir 'mutants'
New-Item -ItemType Directory -Force -Path $mutDir | Out-Null

$checks = 0
$fails = 0
$childPids = @()
function Check([bool]$ok, [string]$what, [string]$detail) {
    $script:checks++
    if ($ok) { Write-Host ("  ok    " + $what + " " + $detail) }
    else { $script:fails++; Write-Host ("  FAIL  " + $what + " " + $detail) }
}

$invocation = @(
    "tool      tools/windows/test-aim-controls.ps1",
    "arch      $Architecture",
    "cc        $CC",
    "objdump   $OBJDUMP",
    "repo      $repo",
    "out       $OutDir",
    "started   " + (Get-Date).ToString('o'),
    "sdl       " + ($SDL_CFLAGS -join ' ')
)
Set-Content -LiteralPath (Join-Path $OutDir 'invocation.txt') -Value $invocation -Encoding ascii

# The compiler is invoked with REPO-RELATIVE source paths, as build.ps1 and
# inputtest.ps1 do, so the working directory and PATH are set for this script's
# children and restored on the way out.
$savedPath = $env:PATH
$savedCwd = (Get-Location).Path
$env:PATH = "$mingwBin;$env:PATH"
Set-Location $repo

$SRC_INPUT  = Join-Path $repo 'src\platform\sl_input.c'
$SRC_ACTION = Join-Path $repo 'src\platform\sl_action.c'
$SRC_SEAM   = Join-Path $repo 'src\game\bondview2.c'

# ---------------------------------------------------- the source invariants --
# The aim lean hands the game an N64 BUTTON and changes nothing in src/game, so
# every line of the lean itself is Rare's. That is only true while these lines
# say what they say: if the game stops deriving the lean from the d-pad / C
# left-right pair under insightaimmode, or stops re-centring the sway every
# tick, this design is wrong and the harness must refuse rather than pass.
Write-Host ''
Write-Host '== the game-side lines this design rests on (refuse on drift) =='
$seam = Get-Content -Raw -LiteralPath $SRC_SEAM
$seamLines = @(
    # the lean, derived from the pair under aim (bondview2.c:5624-5628)
    'moveData.rLeanLeft = (g_CurrentPlayer->insightaimmode)',
    'moveData.rLeanRight = (g_CurrentPlayer->insightaimmode)',
    '&& ((buttons & (L_JPAD | L_CBUTTONS)));',
    '&& ((buttons & (R_JPAD | R_CBUTTONS)));',
    # the lean is a PER-TICK target with an unconditional re-centre, which is
    # why no lean can stick across a menu, a focus loss or an aim transition
    'if (moveData.rLeanLeft)',
    'currentPlayerSetSwayTarget(-1);',
    'currentPlayerSetSwayTarget(1);',
    'currentPlayerSetSwayTarget(0);',
    # out of aim the same pair is a STEP, and it is !aiming-gated, which is why
    # the emitter may raise it only while aiming
    'moveData.digitalStepLeft = (!g_CurrentPlayer->insightaimmode)',
    'moveData.digitalStepRight = (!g_CurrentPlayer->insightaimmode)',
    # the native crouch arm the aim row feeds: hold to crouch, release to rise
    'if (sl_held & SL_ACTCH_CROUCH)',
    'moveData.crouchDown = 1;',
    'moveData.crouchUp = 1;',
    # aim mode withholds walk and strafe, which is why the aim keys cannot step
    'if (g_CurrentPlayer->insightaimmode == 0)',
    # THE CROUCH CONSUMER IS AN IF / ELSE, DOWN FIRST. This is what makes the
    # cartridge's crouchUp row harmless to the native crouch: Rare derives
    # crouchUp from "C-up is NOT held" (:5620-5622), which is true on almost
    # every aim tick, so a tick can legitimately carry BOTH flags. The step is
    # taken from crouchDown when it is set and only otherwise from crouchUp -
    # one adjustment per tick, no flicker and no fight. If this ever became two
    # independent ifs, a held aim crouch would be lowered and raised on the
    # same tick and this design would be wrong.
    'if (moveData.crouchDown)',
    'currentPlayerAdjustCrouchPos(-2);',
    'else if (moveData.crouchUp)',
    'currentPlayerAdjustCrouchPos(2);',
    '&& ((~buttons & (U_JPAD | U_CBUTTONS)));'
)
foreach ($line in $seamLines) {
    Check ($seam.Contains($line)) "src/game/bondview2.c still contains the line" "'$line'"
}
# and it all stays native-only / cartridge-untouched where it must
Check ($seam -match '(?s)#ifndef __sgi(?:(?!#endif).)*?sl_held & SL_ACTCH_CROUCH') `
      "the native crouch arm is inside a #ifndef __sgi guard" ''

Write-Host ''
Write-Host '== the keyboard d-pad passthrough, and the controller gate (refuse on drift) =='
$inp = Get-Content -Raw -LiteralPath $SRC_INPUT
# The emitter raises the SAME bits the arrow keys already raise, which is the
# whole argument that no new code path becomes reachable from a keyboard.
Check ($inp.Contains('if (k[SDL_SCANCODE_LEFT])  in->dpad |= SL_BTN_DLEFT;')) `
      "the arrow keys still raise the d-pad bits" ''
Check ($inp.Contains('unsigned short b = in->dpad;')) `
      "map_kbm still passes the keyboard d-pad through during play" ''
# ...and the pad's own d-pad is still menus-only, so the controller cannot be
# reached by anything this change does.
Check ($inp.Contains('unsigned short b = menu ? in->dpad : 0;')) `
      "map_pad_modern still passes the PAD d-pad in menus only" ''
Check ($inp.Contains('if (act[SL_ACT_STRAFE_LEFT].held_kbm)  bk |= SL_BTN_DLEFT;')) `
      "the aim-lean emitter reads the KEYBOARD level only (left)" ''
Check ($inp.Contains('if (act[SL_ACT_STRAFE_RIGHT].held_kbm) bk |= SL_BTN_DRIGHT;')) `
      "the aim-lean emitter reads the KEYBOARD level only (right)" ''
$act = Get-Content -Raw -LiteralPath $SRC_ACTION
Check ($act.Contains('if (dev->aim && out[SL_ACT_MOVE_BACK].held_kbm) {')) `
      "the aim row reads the KEYBOARD level of MOVE BACK only" ''

# ------------------------------------------------------------ compile, run --
# Native stderr is never redirected with '2>&1' in this script. Windows
# PowerShell 5.1 wraps each line of a redirected native stderr in an
# ErrorRecord, so with $ErrorActionPreference = 'Stop' a single compiler WARNING
# becomes a thrown NativeCommandError; and the pipeline form writes no file at
# all when the tool is silent, which is how a clean build left no compile.txt
# behind for the diagnostics check to read. Start-Process redirects both streams
# into real files, and the combined text is written to the log UNCONDITIONALLY,
# so a silent tool leaves an EMPTY log rather than a missing one.
function Invoke-Native([string]$exe, [string[]]$argv, [string]$log) {
    $o = "$log.out"
    $e = "$log.err"
    $sp = @{ FilePath = $exe; WorkingDirectory = $repo; NoNewWindow = $true
             PassThru = $true; RedirectStandardOutput = $o; RedirectStandardError = $e }
    # ArgumentList rejects an empty array, and the case executable takes none.
    if ($argv.Count -gt 0) { $sp['ArgumentList'] = $argv }
    $p = Start-Process @sp
    # Reading Handle before the wait keeps ExitCode populated (a -PassThru
    # process object otherwise reports a null ExitCode once it has exited).
    $null = $p.Handle
    # Every child's process id is kept, because the case names its fallback
    # scratch file after its own pid: that is what lets the end of the run
    # prove THIS run left nothing on the shared path, without looking at files
    # other runs may have left there.
    $script:childPids += $p.Id
    $p.WaitForExit()
    $rc = $p.ExitCode
    $text = @()
    foreach ($f in @($o, $e)) {
        if (Test-Path -LiteralPath $f) { $text += @(Get-Content -LiteralPath $f) }
    }
    [IO.File]::WriteAllText($log, (($text -join "`r`n")))
    return @{ rc = $rc; text = @($text) }
}

function New-Harness([string]$tag, [string]$inputSrc, [string]$actionSrc, [string[]]$extraInc) {
    $dir = Join-Path $OutDir $tag
    New-Item -ItemType Directory -Force -Path $dir | Out-Null
    $strObj = Join-Path $dir 'str.o'
    $s = Invoke-Native $CC @($mflag, '-O0', '-w', '-mno-ms-bitfields', '-Isrc', '-Iinclude',
                             '-c', 'src/str.c', '-o', $strObj) (Join-Path $dir 'compile-str.txt')
    if ($s.rc -ne 0) {
        $s.text | Write-Host
        throw "test-aim-controls.ps1: ${tag}: compile of src/str.c failed (exit $($s.rc))"
    }
    $exe = Join-Path $dir 'inputtest.exe'
    $ccArgs = @($mflag, '-O0', '-g', '-Wall', '-Wno-unused-parameter',
                '-Werror=implicit-function-declaration', '-mno-ms-bitfields',
                '-o', $exe,
                'tools/native/inputtest.c', $inputSrc, $actionSrc,
                'src/platform/sl_bindings.c', 'src/platform/sl_bindings_editor.c',
                'src/platform/sl_settings.c', 'src/gfx/sl_wheel_objlayout.c', $strObj)
    $ccArgs += $extraInc
    $ccArgs += $SDL_CFLAGS
    $c = Invoke-Native $CC $ccArgs (Join-Path $dir 'compile.txt')
    return @{ dir = $dir; exe = $exe; rc = $c.rc; str = $strObj; text = $c.text }
}

function Invoke-Case([string]$exe, [string]$log) {
    # Two things are arranged here. No inherited SL_* variable may reach the
    # case, so a developer's own environment cannot change what it measures;
    # and INPUTTEST_SCRATCH points the case's scratch config at a FRESH folder
    # of this run's own, so nothing the run writes lands on a shared path and
    # nothing outside the run folder is created, overwritten or deleted.
    $scratch = Join-Path (Split-Path -Parent $log) ('scratch-' + (Split-Path -Leaf $log).Replace('.txt', ''))
    New-Item -ItemType Directory -Force -Path $scratch | Out-Null
    $saved = @{}
    foreach ($v in @(Get-ChildItem Env: | Where-Object { $_.Name -like 'SL_*' })) {
        $saved[$v.Name] = $v.Value
        Remove-Item ("Env:" + $v.Name)
    }
    $env:INPUTTEST_CASE = 'aim-controls'
    $env:INPUTTEST_SCRATCH = $scratch
    try {
        $r = Invoke-Native $exe @() $log
        $rc = $r.rc
    } finally {
        Remove-Item Env:INPUTTEST_CASE -ErrorAction SilentlyContinue
        Remove-Item Env:INPUTTEST_SCRATCH -ErrorAction SilentlyContinue
        foreach ($k in $saved.Keys) { Set-Item ("Env:" + $k) $saved[$k] }
    }
    return @{ rc = $rc; scratch = $scratch; cfg = (Join-Path $scratch 'aim-controls-config.ini') }
}

Write-Host ''
Write-Host "== the production build ($Architecture) =="
$prod = New-Harness 'production' 'src/platform/sl_input.c' 'src/platform/sl_action.c' @()
Check ($prod.rc -eq 0) "the harness builds clean against the production sources" "exit $($prod.rc)"
if ($prod.rc -ne 0) {
    $prod.text | Write-Host
    throw 'test-aim-controls.ps1: the production build failed; nothing below can be trusted.'
}
# A warning is a failure here: the x64 port's recorded defect class is an
# implicit declaration truncating a pointer (docs/backlog.md).
$warn = @($prod.text | Where-Object { $_ -match 'warning:|error:' })
Check ($warn.Count -eq 0) "no compiler diagnostics" ($warn -join ' | ')

# STALE OBJECTS. Every object must be newer than every source that went into
# it, or the run is reporting on code that is not in the tree.
Write-Host ''
Write-Host '== stale-object refusal =='
$srcs = @('tools/native/inputtest.c', 'src/platform/sl_input.c', 'src/platform/sl_action.c',
          'src/platform/sl_bindings.c', 'src/platform/sl_bindings_editor.c',
          'src/platform/sl_settings.c', 'src/platform/sl_input.h', 'src/platform/sl_action.h',
          'src/platform/sl_bindings.h', 'src/str.c') |
        ForEach-Object { Join-Path $repo $_ }
$newestSrc = ($srcs | ForEach-Object { (Get-Item -LiteralPath $_).LastWriteTimeUtc } |
              Sort-Object -Descending | Select-Object -First 1)
foreach ($obj in @($prod.exe, $prod.str)) {
    $t = (Get-Item -LiteralPath $obj).LastWriteTimeUtc
    Check ($t -ge $newestSrc) ("the object is not older than its newest source: " + (Split-Path -Leaf $obj)) `
          ("obj " + $t.ToString('o') + " src " + $newestSrc.ToString('o'))
}

# THE OBJECT RELOCATION CHECK. The harness drives sl_input_live_poll, and the
# whole aim-lean argument is that the PRODUCTION poll asks the game whether it
# is in the tank and evaluates the binding registry. Prove it from the object:
# the relocation must sit inside the body of sl_input_live_poll, attach to a
# CALL instruction, and name the function called. An optional leading
# underscore (x86 COFF) is accepted, and so are both spellings of the
# relocation type: objdump prints a bare DISP32 for pe-i386 and
# IMAGE_REL_AMD64_REL32 for pe-x86-64, so the type is matched without a word
# boundary in front of it.
Write-Host ''
Write-Host '== object relocations: the production caller really calls them =='
$inputObj = Join-Path $prod.dir 'sl_input.o'
$oc = Invoke-Native $CC (@($mflag, '-O0', '-g', '-Wall', '-mno-ms-bitfields', '-c',
                           'src/platform/sl_input.c', '-o', $inputObj) + $SDL_CFLAGS) `
                    (Join-Path $prod.dir 'compile-reloc.txt')
if ($oc.rc -ne 0) {
    $oc.text | Write-Host
    throw 'test-aim-controls.ps1: could not compile sl_input.c on its own for the relocation check.'
}
$disPath = Join-Path $prod.dir 'sl_input.dis.txt'
$od = Invoke-Native $OBJDUMP @('-dr', '--no-show-raw-insn', $inputObj) $disPath
if ($od.rc -ne 0) { throw 'test-aim-controls.ps1: objdump failed.' }
$dis = @($od.text)
function Get-Callees([string]$fn) {
    $inFn = $false
    $lastWasCall = $false
    $out = @{}
    foreach ($l in $dis) {
        if ($l -match '^[0-9a-fA-F]+ <(.+)>:$') {
            $inFn = ($Matches[1] -eq $fn -or $Matches[1] -eq ('_' + $fn))
            $lastWasCall = $false
            continue
        }
        if (-not $inFn) { continue }
        # A relocation line is indented past the instruction it belongs to, so
        # the mnemonic seen last says whether this symbol is CALLED or merely
        # addressed. Only a call counts.
        if ($l -match '(DISP32|REL32|PLT32|PC32|DIR32)\s+_?([A-Za-z_][A-Za-z0-9_]*)') {
            if ($lastWasCall) { $out[$Matches[2]] = $true }
            continue
        }
        if ($l -match '^\s*[0-9a-fA-F]+:\s') { $lastWasCall = ($l -match '\bcall\b') }
    }
    return $out
}
$callees = Get-Callees 'sl_input_live_poll'
Check ($callees.Count -gt 0) "sl_input_live_poll was found in the object with relocations" "$($callees.Count) symbol(s)"
foreach ($sym in @('sl_game_in_tank', 'sl_game_aim_mode', 'sl_action_eval', 'sl_action_modes_apply')) {
    Check ($callees.ContainsKey($sym)) "sl_input_live_poll calls $sym (a call relocation in its own body)" ''
}

Write-Host ''
Write-Host "== the aim-controls case, production ($Architecture) =="
$prodLog = Join-Path $prod.dir 'aim-controls.txt'
$prodCase = Invoke-Case $prod.exe $prodLog
$prodRc = $prodCase.rc
$caseText = @(Get-Content -LiteralPath $prodLog)
$summary = @($caseText | Where-Object { $_ -match '^\d+ checks, \d+ failed$' })
$caseText | Write-Host
Check ($prodRc -eq 0) "the production aim-controls case passes" ("exit $prodRc; " + ($summary -join ' '))

# WHERE THE CASE WROTE. The case prints the scratch config it used. It must be
# the path this run handed it, and that path must be inside the run folder:
# that, and not an inventory of the run folder, is what shows the test wrote
# its config where this run told it to.
$said = @($caseText | Where-Object { $_ -match '^scratch config: ' } |
          ForEach-Object { $_ -replace '^scratch config: ', '' })
Check ($said.Count -eq 1 -and $said[0] -eq $prodCase.cfg) `
      "the case used the scratch config this run handed it" (($said -join ' | ') + " vs " + $prodCase.cfg)
Check ($prodCase.cfg.StartsWith($OutDir, [StringComparison]::OrdinalIgnoreCase)) `
      "that scratch config is inside this run's folder" $prodCase.cfg
Check (Test-Path -LiteralPath $prodCase.cfg) "and it is still there as evidence" ''
# A case that asserted nothing is not a pass.
$caseChecks = 0
if ($summary.Count -eq 1 -and $summary[0] -match '^(\d+) checks, (\d+) failed$') {
    $caseChecks = [int]$Matches[1]
}
Check ($caseChecks -ge 60) "the case really ran its assertions" "$caseChecks checks"

# ------------------------------------------------------------------ mutants --
# Each mutant is an EXACT string replacement in a copy of a production source.
# Three things are required of every one, and a failure of any of them is a
# HARNESS error rather than a caught defect:
#   the replacement APPLIED (the text was found exactly once),
#   the mutant COMPILED,
#   and the case then FAILED.
Write-Host ''
Write-Host '== mutants: the case must fail on each of these =='
$mutants = @(
    @{ name = 'base-no-aim-rows'
       why  = 'the behaviour before this change: no aim row, no lean emitter'
       edits = @(
         @{ file = 'action'; from = 'if (dev->aim && out[SL_ACT_MOVE_BACK].held_kbm) {'
            to = 'if (0 && out[SL_ACT_MOVE_BACK].held_kbm) {' },
         @{ file = 'input'; from = 'if (act_on && !sl_bindings_capture_blocking() && aim'
            to = 'if (0 && act_on && !sl_bindings_capture_blocking() && aim' }) },
    @{ name = 'sticky-crouch'
       why  = 'the stuck crouch a raw aim + C-down synthesis produces: the level latches until aim ends, so releasing S alone does not stand the player up'
       edits = @(
         @{ file = 'action'; from = 'static unsigned char g_prev_held[SL_ACT_COUNT];'
            to = 'static unsigned char g_prev_held[SL_ACT_COUNT];' + "`n" + 'static int g_mut_sticky;' },
         @{ file = 'action'; from = 'if (dev->aim && out[SL_ACT_MOVE_BACK].held_kbm) {'
            to = 'if (!dev->aim) g_mut_sticky = 0;' + "`n" +
                 '    if (dev->aim && out[SL_ACT_MOVE_BACK].held_kbm) g_mut_sticky = 1;' + "`n" +
                 '    if (dev->aim && g_mut_sticky) {' }) },
    @{ name = 'lean-not-aim-gated'
       why  = 'the lean bits emitted out of aim too, which would turn a strafe into a d-pad step as well'
       edits = @(
         @{ file = 'input'; from = 'if (act_on && !sl_bindings_capture_blocking() && aim'
            to = 'if (act_on && !sl_bindings_capture_blocking() && (aim || 1)' }) },
    @{ name = 'crouch-any-device'
       why  = 'the aim row reading any device, so a pad source bound by hand to MOVE BACK would crouch'
       edits = @(
         @{ file = 'action'; from = 'if (dev->aim && out[SL_ACT_MOVE_BACK].held_kbm) {'
            to = 'if (dev->aim && out[SL_ACT_MOVE_BACK].held) {' }) },
    @{ name = 'lean-in-tank'
       why  = 'the tank gate dropped, where the same pair turns the turret and no lean is consumed'
       edits = @(
         @{ file = 'input'; from = '&& sl_game_in_tank() == 0) {'
            to = '&& (sl_game_in_tank() == 0 || 1)) {' }) },
    @{ name = 'lean-on-c-buttons'
       why  = 'the C pair emitted instead of the d-pad, which would make the keyboard reach code paths it has never reached'
       edits = @(
         @{ file = 'input'; from = 'if (act[SL_ACT_STRAFE_LEFT].held_kbm)  bk |= SL_BTN_DLEFT;'
            to = 'if (act[SL_ACT_STRAFE_LEFT].held_kbm)  bk |= SL_BTN_CLEFT;' },
         @{ file = 'input'; from = 'if (act[SL_ACT_STRAFE_RIGHT].held_kbm) bk |= SL_BTN_DRIGHT;'
            to = 'if (act[SL_ACT_STRAFE_RIGHT].held_kbm) bk |= SL_BTN_CRIGHT;' }) }
)

foreach ($m in $mutants) {
    $dir = Join-Path $mutDir $m.name
    New-Item -ItemType Directory -Force -Path $dir | Out-Null
    $text = @{ input = (Get-Content -Raw -LiteralPath $SRC_INPUT)
               action = (Get-Content -Raw -LiteralPath $SRC_ACTION) }
    $applied = $true
    foreach ($e in $m.edits) {
        $t = $text[$e.file]
        $n = ([regex]::Matches($t, [regex]::Escape($e.from))).Count
        if ($n -ne 1) {
            Check $false ("MUTANT " + $m.name + ": the anchor occurs exactly once") `
                  ("found $n of '" + $e.from + "' in sl_" + $e.file + ".c")
            $applied = $false
            continue
        }
        $text[$e.file] = $t.Replace($e.from, $e.to)
    }
    if (-not $applied) { continue }
    $mi = Join-Path $dir 'sl_input.c'
    $ma = Join-Path $dir 'sl_action.c'
    # Written with LF and no BOM, and never under src/: the working tree is not
    # touched by a mutant.
    [IO.File]::WriteAllText($mi, ($text['input'] -replace "`r`n", "`n"))
    [IO.File]::WriteAllText($ma, ($text['action'] -replace "`r`n", "`n"))
    # -Isrc/platform makes the copies' own relative includes resolve
    # ("sl_input.h" directly, and "../native/..." / "../gfx/..." /
    # "../sl_asset_override.h" through that same directory), so a mutant is the
    # production file with one line changed and nothing else.
    $b = New-Harness ("mutants\" + $m.name + "\build") $mi $ma @('-Isrc/platform')
    Check ($b.rc -eq 0) ("MUTANT " + $m.name + " COMPILES (a mutant that does not is a harness error)") "exit $($b.rc)"
    if ($b.rc -ne 0) {
        $b.text | Write-Host
        continue
    }
    $log = Join-Path $dir 'aim-controls.txt'
    $rc = (Invoke-Case $b.exe $log).rc
    $failed = @(Get-Content -LiteralPath $log | Where-Object { $_ -match '^  FAIL ' })
    Check ($rc -ne 0) ("MUTANT " + $m.name + " is CAUGHT") `
          ("exit $rc; " + $failed.Count + " assertion(s) failed; " + $m.why)
    if ($rc -eq 0) { Get-Content -LiteralPath $log | Write-Host }
    else { $failed | Select-Object -First 4 | ForEach-Object { Write-Host ("        " + $_) } }
}

# ------------------------------------------------------- what the run wrote --
# An inventory, written for the record. It is NOT evidence that nothing was
# written elsewhere - it is a listing of one folder, and it could not say
# otherwise. The claims that do carry weight are above (the case used the
# scratch path this run handed it, inside this run's folder) and below (no
# child of this run left a file on the shared fallback path).
Write-Host ''
Write-Host '== inventory of run-folder files =='
$written = @(Get-ChildItem -LiteralPath $OutDir -Recurse -File | ForEach-Object { $_.FullName })
[IO.File]::WriteAllText((Join-Path $OutDir 'files.txt'), (($written -join "`r`n")))
Check ($written.Count -gt 0) "the run wrote evidence into its own folder" "$($written.Count) file(s); files.txt lists them"

# THE SHARED FALLBACK PATH. Without INPUTTEST_SCRATCH the case names its config
# after its OWN process id, so the only names THIS run could have created there
# are the ones carrying the pids of the children it started. Those are the only
# names checked: a file some other run left in TEMP is none of this run's
# business and must not decide its result.
Write-Host ''
Write-Host '== this run left nothing on the shared fallback path =='
$tempDir = $env:TEMP
$strays = @()
foreach ($cpid in $childPids) {
    $cand = Join-Path $tempDir ("sl_inputtest_aimcontrols-" + $cpid + ".ini")
    if (Test-Path -LiteralPath $cand) { $strays += $cand }
}
Check ($strays.Count -eq 0) `
      ("no fallback config under TEMP for any of this run's " + $childPids.Count + " child process(es)") `
      ($strays -join ' | ')

# -------------------------------------------------------------------- report --
$report = @(
    "AIM CONTROLS ($Architecture)",
    "  script checks : $checks",
    "  script fails  : $fails",
    "  case checks   : $caseChecks",
    "  case exit     : $prodRc",
    "  mutants       : " + ($mutants.Count),
    "  finished      : " + (Get-Date).ToString('o')
)
Set-Content -LiteralPath (Join-Path $OutDir 'report.txt') -Value $report -Encoding ascii
Set-Location $savedCwd
$env:PATH = $savedPath
Write-Host ''
$report | Write-Host
Write-Host ''
if ($fails -ne 0) {
    Write-Host "test-aim-controls.ps1: FAIL ($fails of $checks); evidence in $OutDir"
    exit 1
}
Write-Host "test-aim-controls.ps1: PASS ($checks checks, $($mutants.Count) mutants caught); evidence in $OutDir"
exit 0
