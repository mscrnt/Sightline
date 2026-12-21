# Headless native Win64 checkpoint gate. This does not replace cartridge
# trace-verify or an owner's visual, audio-device, and controller playtest.
[CmdletBinding()]
param(
    [ValidateSet('quick', 'full')][string]$Profile = 'full',
    [string]$OutDir = '',
    [switch]$SkipBuild
)

$ErrorActionPreference = 'Stop'
$repo = [IO.Path]::GetFullPath((Join-Path $PSScriptRoot '..\..'))
$diag = [IO.Path]::GetFullPath((Join-Path $repo 'build\diag')).TrimEnd('\')
if ($OutDir -eq '') {
    $OutDir = Join-Path $diag ('win64-headless-' + (Get-Date -Format 'yyyyMMdd-HHmmss'))
}
$OutDir = [IO.Path]::GetFullPath($OutDir).TrimEnd('\')
if (-not $OutDir.StartsWith($diag + '\', [StringComparison]::OrdinalIgnoreCase)) {
    throw "OutDir must be inside $diag"
}
if (Test-Path -LiteralPath $OutDir) { throw "OutDir already exists: $OutDir" }
New-Item -ItemType Directory -Path $OutDir | Out-Null
$logs = Join-Path $OutDir 'logs'
New-Item -ItemType Directory -Path $logs | Out-Null

$branch = (& git -C $repo branch --show-current).Trim()
$head = (& git -C $repo rev-parse HEAD).Trim()
$sourceStatus = @(& git -C $repo status --porcelain=v1)
$rom = Join-Path $repo 'baserom.u.z64'
$romHash = if (Test-Path -LiteralPath $rom) {
    (Get-FileHash -LiteralPath $rom -Algorithm SHA256).Hash.ToLowerInvariant()
} else { '' }
$report = [ordered]@{
    tool = 'tools/windows/verify-win64-headless.ps1'
    started = (Get-Date).ToString('o')
    finished = $null
    branch = $branch
    head = $head
    working_tree = $sourceStatus
    rom_sha256 = $romHash
    profile = $Profile
    skip_build = [bool]$SkipBuild
    result = 'INCOMPLETE'
    cases = @()
}
$reportPath = Join-Path $OutDir 'report.json'
function Save-Report {
    $report | ConvertTo-Json -Depth 8 | Set-Content -LiteralPath $reportPath -Encoding UTF8
}
function Run-Case([string]$name, [string]$exe, [string[]]$argvList) {
    $out = Join-Path $logs "$name.stdout.txt"
    $err = Join-Path $logs "$name.stderr.txt"
    $clock = [Diagnostics.Stopwatch]::StartNew()
    $code = 1
    try {
        $proc = Start-Process -FilePath $exe -ArgumentList $argvList -WorkingDirectory $repo `
            -WindowStyle Hidden -RedirectStandardOutput $out -RedirectStandardError $err -PassThru
        $null = $proc.Handle
        $proc.WaitForExit()
        $code = $proc.ExitCode
    } catch {
        $_.ToString() | Set-Content -LiteralPath $err -Encoding UTF8
    }
    $clock.Stop()
    $entry = [ordered]@{
        name = $name
        exit = $code
        seconds = [math]::Round($clock.Elapsed.TotalSeconds, 2)
        stdout = "logs/$name.stdout.txt"
        stderr = "logs/$name.stderr.txt"
    }
    $report.cases += $entry
    Save-Report
    Write-Host ("{0,-34} exit={1} {2:F1}s" -f $name, $code, $entry.seconds)
    if ($code -ne 0) {
        foreach ($path in @($out, $err)) {
            if (Test-Path -LiteralPath $path) {
                Write-Host ("  {0} (last 80 lines):" -f [IO.Path]::GetFileName($path))
                Get-Content -LiteralPath $path -Tail 80 | ForEach-Object { Write-Host "  $_" }
            }
        }
    }
}

Save-Report
if (-not $SkipBuild) {
    foreach ($arch in @('x86', 'x64')) {
        Run-Case "build-$arch" 'powershell.exe' @('-NoProfile', '-ExecutionPolicy', 'Bypass',
            '-File', 'tools/windows/build.ps1', '-Architecture', $arch)
    }
}

# Before any case starts the game: the runners must give every game process
# its own asset-override and crash folders, never the player's
# %LOCALAPPDATA%\sightline. If they do not, no game process is started.
Run-Case 'headless-env-isolation' (Join-Path $repo '.venv\Scripts\python.exe') @(
    '-I', '-B', 'tools/windows/test-headless-env-isolation.py',
    '--out', (Join-Path $OutDir 'env-isolation'))
$isolated = ($report.cases[-1].exit -eq 0)

Run-Case 'inputtest' 'powershell.exe' @('-NoProfile', '-ExecutionPolicy', 'Bypass',
    '-File', 'tools/windows/inputtest.ps1')

$perArch = @('test-aim-controls',
    'test-asset-bridge', 'test-heap-pointer-width', 'test-menu-text',
    'test-front-audio', 'test-watch-audio',
    'test-title-intro', 'test-anim-table', 'test-chraction-ptrs', 'test-patrol-path',
    'test-model-promotion', 'test-tank-collision', 'test-mema', 'test-texture-words',
    'test-tex-align', 'test-propobj-ptrs', 'test-gun-keyframe', 'test-narrow-dest',
    'test-monitor-image', 'test-portrait-vertex')
$both = @('test-stan-native', 'test-bg-native')
$quick = @('test-portrait-vertex', 'test-texture-words', 'test-tex-align')
foreach ($name in $perArch) {
    if ($Profile -eq 'quick' -and $name -notin $quick) { continue }
    foreach ($arch in @('x86', 'x64')) {
        Run-Case "$name-$arch" 'powershell.exe' @('-NoProfile', '-ExecutionPolicy', 'Bypass',
            '-File', "tools/windows/$name.ps1", '-Architecture', $arch)
    }
}
if ($Profile -eq 'full') {
    foreach ($name in $both) {
        Run-Case "$name-both" 'powershell.exe' @('-NoProfile', '-ExecutionPolicy', 'Bypass',
            '-File', "tools/windows/$name.ps1")
    }
    Run-Case 'test-win64-model-wire' 'powershell.exe' @('-NoProfile', '-ExecutionPolicy',
        'Bypass', '-File', 'tools/windows/test-win64-model-wire.ps1')
}
Run-Case 'test-texture-scratch' 'powershell.exe' @('-NoProfile', '-ExecutionPolicy',
    'Bypass', '-File', 'tools/windows/test-texture-scratch.ps1')
if ($Profile -eq 'full') {
    Run-Case 'test-texture-scratch-corpus' 'powershell.exe' @('-NoProfile',
        '-ExecutionPolicy', 'Bypass', '-File', 'tools/windows/test-texture-scratch.ps1',
        '-Corpus')
}
Run-Case 'test-zlib-pool-fit' 'powershell.exe' @('-NoProfile', '-ExecutionPolicy',
    'Bypass', '-File', 'tools/windows/test-zlib-pool-fit.ps1')
Run-Case 'test-setup-reuse' 'powershell.exe' @('-NoProfile', '-ExecutionPolicy',
    'Bypass', '-File', 'tools/windows/test-setup-reuse.ps1')
if ($Profile -eq 'full') {
    Run-Case 'test-win64-setup' 'powershell.exe' @('-NoProfile', '-ExecutionPolicy',
        'Bypass', '-File', 'tools/windows/test-win64-setup.ps1')
}
# Tests that start NO game process: synthetic fixtures, a compiled audio
# fixture on SDL's dummy backend, and two pure-logic Python suites. They are
# full-profile only - the quick profile stays the short per-arch subset above -
# and they sit before the isolation guard precisely because none of them can
# reach a game process or player data.
if ($Profile -eq 'full') {
    # export-run.ps1's privacy canaries. Synthetic run folders under
    # build\export-test; no game, no build dependency, no player data read.
    Run-Case 'test-export-run' 'powershell.exe' @('-NoProfile', '-ExecutionPolicy',
        'Bypass', '-File', 'tools/windows/test-export-run.ps1')
    # The host audio queue fixture: compiled against src/platform/sl_audio.c and
    # run on SDL's dummy backend, which has a real drain thread. Needs the
    # staged SDL2.dll in build\win64, so it runs after the build cases.
    Run-Case 'test-host-queue-x64' 'powershell.exe' @('-NoProfile', '-ExecutionPolicy',
        'Bypass', '-File', 'tools/windows/test-host-queue.ps1', '-Architecture', 'x64')
    # BOTH ARCHITECTURES, because the host rate correction's kernel is
    # floating-point arithmetic over a 32-tap table and the two targets do not
    # use the same floating-point code generation. The x64 arm alone would not
    # see an x86-only difference in the resampler or in its identity at unity.
    Run-Case 'test-host-queue-x86' 'powershell.exe' @('-NoProfile', '-ExecutionPolicy',
        'Bypass', '-File', 'tools/windows/test-host-queue.ps1', '-Architecture', 'x86')
    # The portable XBLA helper's two-step pickers, read through the helper's own
    # AST. Nothing is shown, nothing real is read; its own output folder must
    # not already exist, so it is given one inside this run's folder.
    Run-Case 'test-prepare-xbla-portable' 'powershell.exe' @('-NoProfile',
        '-ExecutionPolicy', 'Bypass', '-File',
        'tools/windows/test-prepare-xbla-portable.ps1',
        '-OutDir', (Join-Path $OutDir 'prepare-xbla-portable'))
    # The playthrough catalog's sidecar handling, with the engine stubbed.
    Run-Case 'test-playthrough-sidecars' (Join-Path $repo '.venv\Scripts\python.exe') @(
        '-I', '-B', 'tools/windows/test-playthrough-sidecars.py')
    # The paired-route comparison gate, on synthetic series. No replay at all.
    Run-Case 'test-move-route-gate' (Join-Path $repo '.venv\Scripts\python.exe') @(
        '-I', '-B', 'tools/windows/test-move-route-gate.py')
}
if (-not $isolated) {
    $report.result = 'FAIL'
    $report.finished = (Get-Date).ToString('o')
    Save-Report
    Write-Host "headless-env-isolation failed: no game process was started; $reportPath"
    exit 1
}
if ($Profile -eq 'full') {
    foreach ($stage in @(33, 34)) {
        Run-Case "headless-memory-x64-stage$stage" (Join-Path $repo '.venv\Scripts\python.exe') @(
            '-I', '-B', 'tools/windows/measure-headless-memory.py',
            '--stage', "$stage", '--out', (Join-Path $OutDir "memory-x64-stage$stage"))
    }
    Run-Case 'render-geometry-x86-x64' (Join-Path $repo '.venv\Scripts\python.exe') @(
        '-I', '-B', 'tools/windows/verify-win64-render-geometry.py')
    Run-Case 'object-damage-pixels-x86-x64' (Join-Path $repo '.venv\Scripts\python.exe') @(
        '-I', '-B', 'tools/windows/verify-win64-object-damage.py',
        '--prebuilt-x86', 'build/win32/sightline.exe',
        '--prebuilt-x64', 'build/win64/sightline.exe')
    # ---- CASES THAT REPLAY THE GAME ------------------------------------
    # Both of these start game processes, so they sit AFTER the isolation
    # guard above, and each pins its own SL_ASSET_OVERRIDE_DIR, SL_CRASH_DIR,
    # SL_CRASH_LOG, SL_CONFIG, SL_EEPROM_RW and SL_TRACE_OUT per replay,
    # dropping every inherited SL_* variable first. One process at a time:
    # Run-Case waits for each, and each tool replays its own cases in series.
    # Both require the local compatible game file, as the parity case does.
    #
    # The held-action sidecar verifier. The stream is dam-seam-03 because the
    # frame-read checks need a recorded VI schedule beside the stream, which
    # the tool's own preflight requires and refuses without.
    Run-Case 'action-sidecar' (Join-Path $repo '.venv\Scripts\python.exe') @(
        '-I', '-B', 'tools/windows/verify-action-sidecar.py',
        '--stream', 'tools/trace/inputs/dam-seam-03.input',
        '--out', (Join-Path $OutDir 'action-sidecar'))
    # A RECORDED MEASUREMENT, NOT A SPRINT ACCEPTANCE GATE. This replays a
    # paired Dam route - sprint straight against sprint into a right and a
    # left diagonal - and records per-tick body displacement with the seam's
    # own req/cap/factor beside it. It holds NO speed threshold and returns no
    # speed verdict: its exit status reports only that the tool itself could
    # not produce a measurement - a truncated stretch, a clock that does not
    # fit, a broken pairing, or geometry inside a comparison window - which is
    # why that status is allowed to fail the gate. The figures it writes are
    # evidence to be read; the speed VERDICT is the separate case below.
    Write-Host 'move-routes: recorded measurement (no speed verdict); exit status covers tool failure and blocked routes only'
    Run-Case 'move-routes-measurement' (Join-Path $repo '.venv\Scripts\python.exe') @(
        '-I', '-B', 'tools/windows/measure-move-routes.py',
        '--out', (Join-Path $OutDir 'move-routes'),
        '--route', 'pair-straight', '--route', 'pair-right', '--route', 'pair-left',
        '--teleport', '20167.4,60.3,16892.6,90,0,135',
        '--lead', '250', '--hold', '260', '--run-up', '80',
        '--tail', '20', '--settle', '0', '--window', '30', '--sprint-probe')
    # THE SPRINT SPEED VERDICT. This one does hold thresholds and does decide:
    # it replays the four commanded sprint turns and the five controls, and
    # fails if a turn costs more speed than the measured tolerance allows, if a
    # turn goes above the envelope its own controls set, or if anything that is
    # not a sprinting turn is touched at all. Every threshold in it is either a
    # figure recorded from the base-source binary or one derived from the same
    # run's controls, and it asserts on measured body displacement rather than
    # on the correction's internals, so a different mechanism that still holds
    # the speed passes it unchanged. --repeat is passed because a zero
    # tolerance for run-to-run noise has to be measured on the day.
    Write-Host 'sprint-continuity: VERDICT case - sprint turn speed, two-sided, with controls'
    Run-Case 'sprint-continuity' (Join-Path $repo '.venv\Scripts\python.exe') @(
        '-I', '-B', 'tools/windows/test-sprint-continuity.py',
        '--exe', 'build/win64/sightline.exe',
        '--out', (Join-Path $OutDir 'sprint-continuity'), '--repeat')
    # THE AIM LEAN AND AIM CROUCH THROUGH A RECORDED STREAM (D-059). A
    # verifier: crafted .input bytes carry the aim button with and without a
    # d-pad left/right bit, one arm's crafted SLAC sidecar holds the CROUCH
    # action, and each arm is judged on the camera probe's own witness - the
    # button word the GAME's reader returns, aim mode, the signed sway target
    # and the eye - inside the held input window. The teleport is the same Dam
    # mark the move routes use, and it is what makes the short lead legal:
    # without one the stream would have to outlast the intro camera.
    Write-Host 'aim-replay: VERDICT case - the recorded lean and crouch, with two negative controls'
    Run-Case 'aim-replay' (Join-Path $repo '.venv\Scripts\python.exe') @(
        '-I', '-B', 'tools/windows/test-aim-replay.py',
        '--exe', 'build/win64/sightline.exe',
        '--out', (Join-Path $OutDir 'aim-replay'),
        '--teleport', '20167.4,60.3,16892.6,90,0,135',
        '--lead', '250', '--hold', '260', '--tail', '20')
}
Run-Case 'native-parity-audio' (Join-Path $repo '.venv\Scripts\python.exe') @(
    '-I', '-B', 'tools/windows/verify-win64-parity.py', '--audio')
Run-Case 'layering' (Join-Path $repo '.venv\Scripts\python.exe') @(
    '-I', '-B', 'tools/sightline/check_layering.py')

$failed = @($report.cases | Where-Object { $_.exit -ne 0 }).Count
$report.result = if ($failed -eq 0) { 'PASS' } else { 'FAIL' }
$report.finished = (Get-Date).ToString('o')
Save-Report
Write-Host "Win64 headless $Profile gate: $($report.result); $($report.cases.Count) cases, $failed failed; $reportPath"
if ($failed) { exit 1 }
