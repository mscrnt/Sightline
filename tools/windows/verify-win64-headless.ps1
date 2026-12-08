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

$perArch = @('test-asset-bridge', 'test-heap-pointer-width', 'test-menu-text',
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
if ($Profile -eq 'full') {
    Run-Case 'test-win64-setup' 'powershell.exe' @('-NoProfile', '-ExecutionPolicy',
        'Bypass', '-File', 'tools/windows/test-win64-setup.ps1')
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
