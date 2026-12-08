<#
.SYNOPSIS
    Run the cartridge trace gate (make trace-verify) from the Windows checkout,
    using an installed WSL distro as an isolated historical test oracle.

.DESCRIPTION
    The recorded traces in tools/trace/traces were captured with the Linux
    parallel_n64 libretro core on exact per-level ROM images. Their headers
    name the ROM SHA-1, the state schema, the cartridge save and the emulator
    fingerprint, and tools/trace/trace.py diff refuses any comparison where
    those differ. This script runs that same gate without moving development
    back to Linux: the archived images and core stay where they are inside the
    distro, the CURRENT checkout's tools/trace/trace.py does the capture and
    the diff, and every output goes to a fresh build\diag folder.

    For each selected trace it checks, BEFORE any capture, and fails closed on
    any mismatch:
      - the baseline's format and that its state schema equals the current
        tools/trace/sltrace/state.py SCHEMA_VERSION;
      - the input sidecar tools/trace/inputs/<level>.input exists;
      - the save sidecar tools/trace/inputs/<level>.eeprom, when the header
        names a save, exists and has exactly that SHA-1;
      - an archived ROM whose SHA-1 equals the header's, chosen like the
        Makefile's `trace.py rom-for` (the per-level direct-boot image, then
        the matching build), and the .map beside it;
      - the libretro core's file name and SHA-1 prefix, and the execution
        environment (host or container), against the header's fingerprint.
    It then captures with the same arguments the Makefile recipe uses
    (--level, --replay, --eeprom when the sidecar exists, --rom), under
    `timeout` inside the distro and a wall-clock cap on the Windows side, and
    runs `trace.py diff` against the unchanged baseline. Exit 0 from the diff
    is the only pass.

    Nothing is copied out of the distro, nothing is written into the archive
    or into tools/trace, and nothing is rebaselined. Not a substitute for, nor
    affected by, native Win32/Win64 parity checks.

    Usage, from the repository root:
        .\tools\windows\trace-verify-wsl.ps1 -Level dam
        .\tools\windows\trace-verify-wsl.ps1 -Level dam,facility -TimeoutSec 1200
        .\tools\windows\trace-verify-wsl.ps1 -All -TimeoutSec 1800 -MaxTotalMinutes 600

    Exit codes: 0 every selected trace IDENTICAL; 1 at least one failed
    (identity, capture, timeout, divergence, not comparable, or skipped by the
    budget); 2 the run could not start (arguments, output folder, the distro
    probe).

.PARAMETER Level
    One or more trace names (tools/trace/traces/<name>.sltrace).
.PARAMETER All
    Every tools/trace/traces/*.sltrace, in name order.
.PARAMETER TimeoutSec
    Per-trace capture limit, enforced by `timeout` inside the distro; the
    Windows side kills wsl.exe after TimeoutSec + GraceSec.
.PARAMETER MaxTotalMinutes
    Optional overall budget. Traces not started inside it are reported
    SKIPPED_BUDGET (a failure). 0 = no budget.
.PARAMETER ArchiveRoot
    The archived Linux checkout inside the distro that holds build/u and
    build/u/direct. Read only.
.PARAMETER Core
    Path of parallel_n64_libretro.so inside the distro. Default
    $HOME/.config/retroarch/cores/parallel_n64_libretro.so.
.PARAMETER Python
    Python inside the distro. Default <ArchiveRoot>/.venv/bin/python3.
.PARAMETER OutDir
    Fresh folder under build\diag. Default build\diag\trace-verify-wsl-<stamp>.
.PARAMETER WslExe
    The WSL launcher. Default wsl.exe.
#>
[CmdletBinding(DefaultParameterSetName = 'Level')]
param(
    [Parameter(ParameterSetName = 'Level', Mandatory = $true)][string[]]$Level,
    [Parameter(ParameterSetName = 'All', Mandatory = $true)][switch]$All,
    [ValidateRange(10, 86400)][int]$TimeoutSec = 1800,
    [ValidateRange(1, 600)][int]$GraceSec = 60,
    [ValidateRange(0, 100000)][int]$MaxTotalMinutes = 0,
    [string]$Distro = 'Ubuntu',
    [string]$ArchiveRoot = '/mnt/projects/sightline',
    [string]$Core = '',
    [string]$Python = '',
    [string]$OutDir = '',
    [string]$WslExe = 'wsl.exe'
)

$ErrorActionPreference = 'Stop'
$repo = Split-Path -Parent (Split-Path -Parent $PSScriptRoot)
$traceDir = Join-Path $repo 'tools\trace\traces'
$inputDir = Join-Path $repo 'tools\trace\inputs'

function Stop-Run([string]$why) {
    Write-Host "trace-verify-wsl: CANNOT RUN - $why"
    exit 2
}

# ---- paths ------------------------------------------------------------------
# Every path crosses into the distro as one argv element, so a space or a
# quote would be a quoting hazard; refuse rather than escape.
function Test-PlainPath([string]$p) { return ($p -notmatch '[\s"''`$;&|<>]') }

function ConvertTo-WslPath([string]$win) {
    $full = [IO.Path]::GetFullPath($win)
    if ($full -notmatch '^([A-Za-z]):\\(.*)$') { throw "not a drive path: $full" }
    return '/mnt/' + $Matches[1].ToLowerInvariant() + '/' + ($Matches[2] -replace '\\', '/')
}

function Join-Args([string[]]$a) {
    return (($a | ForEach-Object { if ($_ -match '\s') { '"' + $_ + '"' } else { $_ } }) -join ' ')
}

# ---- one bounded WSL call ---------------------------------------------------
$script:callN = 0
function Invoke-Wsl([string[]]$argv, [int]$limitSec, [string]$tag) {
    $script:callN++
    $base = Join-Path $OutDir ('wsl-{0:D4}-{1}' -f $script:callN, $tag)
    $all = @('-d', $Distro, '--exec') + $argv
    $p = Start-Process -FilePath $WslExe -ArgumentList (Join-Args $all) -NoNewWindow -PassThru `
        -RedirectStandardOutput "$base.out" -RedirectStandardError "$base.err"
    $null = $p.Handle
    $timedOut = $false
    if (-not $p.WaitForExit($limitSec * 1000)) {
        $timedOut = $true
        try { Stop-Process -Id $p.Id -Force } catch { }
        $p.WaitForExit()
    }
    $out = @(); $err = @()
    if (Test-Path -LiteralPath "$base.out") { $out = @(Get-Content -LiteralPath "$base.out") }
    if (Test-Path -LiteralPath "$base.err") { $err = @(Get-Content -LiteralPath "$base.err") }
    return [pscustomobject]@{ Exit = $(if ($timedOut) { -1 } else { $p.ExitCode }); TimedOut = $timedOut
                              Out = $out; Err = $err; Log = $base; Args = (Join-Args $all) }
}

# ---- baseline header (tools/trace/sltrace/traceio.py layout, format v2) -----
function Read-TraceHeader([string]$path) {
    $raw = [IO.File]::ReadAllBytes($path)
    if ($raw.Length -lt 14) { throw 'shorter than the trace preamble' }
    $magic = [Text.Encoding]::ASCII.GetString($raw, 0, 8)
    if ($magic -ne "SLTRACE`0") { throw 'not a Sightline trace (bad magic)' }
    $fmt = ([int]$raw[8] -shl 8) -bor [int]$raw[9]
    if ($fmt -ne 2) { throw "trace format v$fmt; this script reads v2" }
    $hlen = ([long]$raw[10] -shl 24) -bor ([long]$raw[11] -shl 16) -bor ([long]$raw[12] -shl 8) -bor [long]$raw[13]
    if (14 + $hlen -gt $raw.Length) { throw 'header length past end of file' }
    return ([Text.Encoding]::UTF8.GetString($raw, 14, [int]$hlen) | ConvertFrom-Json)
}

function Get-Sha1([string]$p) { return (Get-FileHash -Algorithm SHA1 -LiteralPath $p).Hash.ToLowerInvariant() }

# ---- arguments and output folder --------------------------------------------
if (-not (Test-Path -LiteralPath $traceDir)) { Stop-Run "no $traceDir" }
$stateSrc = Join-Path $repo 'tools\trace\sltrace\state.py'
$schemaLine = Select-String -LiteralPath $stateSrc -Pattern '^SCHEMA_VERSION\s*=\s*(\d+)' | Select-Object -First 1
if (-not $schemaLine) { Stop-Run "cannot read SCHEMA_VERSION from $stateSrc" }
$currentSchema = [int]$schemaLine.Matches[0].Groups[1].Value

if ($All) {
    $names = @(Get-ChildItem -LiteralPath $traceDir -Filter '*.sltrace' | Sort-Object Name | ForEach-Object { $_.BaseName })
} else {
    $names = @($Level | ForEach-Object { $_ -split ',' } | Where-Object { $_ -ne '' })
}
if ($names.Count -eq 0) { Stop-Run 'no traces selected' }
foreach ($n in $names) {
    if ($n -notmatch '^[A-Za-z0-9._-]+$') { Stop-Run "unsafe level name: $n" }
    if (-not (Test-Path -LiteralPath (Join-Path $traceDir "$n.sltrace"))) { Stop-Run "no recorded trace for level $n" }
}

$diagRoot = [IO.Path]::GetFullPath((Join-Path $repo 'build\diag')).TrimEnd('\')
if ($OutDir -eq '') { $OutDir = Join-Path $diagRoot ('trace-verify-wsl-' + (Get-Date -Format 'yyyyMMdd-HHmmss')) }
$OutDir = [IO.Path]::GetFullPath($OutDir).TrimEnd('\')
if (-not $OutDir.StartsWith($diagRoot + '\', [StringComparison]::OrdinalIgnoreCase)) { Stop-Run "OutDir must be below $diagRoot" }
if (Test-Path -LiteralPath $OutDir) { Stop-Run "OutDir already exists; choose a fresh one: $OutDir" }
foreach ($p in @($repo, $OutDir)) { if (-not (Test-PlainPath $p)) { Stop-Run "path contains a space or shell character: $p" } }
foreach ($p in @($ArchiveRoot, $Core, $Python, $Distro)) { if ($p -ne '' -and -not (Test-PlainPath $p)) { Stop-Run "argument contains a space or shell character: $p" } }
New-Item -ItemType Directory -Path $OutDir | Out-Null

$repoWsl = ConvertTo-WslPath $repo
$traceTool = "$repoWsl/tools/trace/trace.py"
$report = [ordered]@{
    tool = 'tools/windows/trace-verify-wsl.ps1'; started = (Get-Date).ToString('o'); finished = $null
    repo = $repo; head = ''; distro = $Distro; archive_root = $ArchiveRoot; core = ''; core_sha1 = ''
    python = ''; env = ''; display = ''; xvfb = $false; timeout_sec = $TimeoutSec; schema = $currentSchema
    selected = $names.Count; result = 'INCOMPLETE'; traces = @()
}
try { $report.head = (& git -C $repo rev-parse HEAD 2>$null) } catch { $report.head = '' }
$reportPath = Join-Path $OutDir 'report.json'
function Save-Report { $report | ConvertTo-Json -Depth 6 | Set-Content -LiteralPath $reportPath -Encoding UTF8 }

# ---- distro probe -----------------------------------------------------------
# One call: the home directory, DISPLAY, host/container, and whether
# xvfb-run and timeout exist. No double quotes, so the line survives
# Windows argument passing unchanged.
$probe = Invoke-Wsl @('sh', '-c', 'echo $HOME; echo ${DISPLAY:-}; if [ -e /.dockerenv ]; then echo container; else echo host; fi; command -v xvfb-run || echo none; command -v timeout || echo none') 120 'probe'
if ($probe.Exit -ne 0 -or $probe.Out.Count -lt 5) {
    Save-Report
    Stop-Run ("the distro probe failed (exit {0}); see {1}.out/.err" -f $probe.Exit, $probe.Log)
}
$homeDir = $probe.Out[0].Trim(); $display = $probe.Out[1].Trim(); $envName = $probe.Out[2].Trim()
$xvfbPath = $probe.Out[3].Trim(); $timeoutPath = $probe.Out[4].Trim()
if ($homeDir -notmatch '^/' -or -not (Test-PlainPath $homeDir)) { Save-Report; Stop-Run "unusable distro home: $homeDir" }
if ($timeoutPath -eq 'none') { Save-Report; Stop-Run 'the distro has no timeout command; a capture cannot be bounded' }
$useXvfb = $false
if ($display -eq '') {
    if ($xvfbPath -eq 'none') { Save-Report; Stop-Run 'DISPLAY is empty and xvfb-run is missing; the core needs a display' }
    $useXvfb = $true
}
if ($Core -eq '') { $Core = "$homeDir/.config/retroarch/cores/parallel_n64_libretro.so" }
if ($Python -eq '') { $Python = "$ArchiveRoot/.venv/bin/python3" }
foreach ($p in @($Core, $Python)) {
    if ($p -notmatch '^/' -or -not (Test-PlainPath $p)) { Save-Report; Stop-Run "distro path must be absolute and plain: $p" }
}
$report.core = $Core; $report.python = $Python; $report.env = $envName; $report.display = $display; $report.xvfb = $useXvfb

$py = Invoke-Wsl @($Python, '-V') 120 'python'
if ($py.Exit -ne 0) { Save-Report; Stop-Run "the distro Python does not run: $Python (exit $($py.Exit))" }

# ---- Windows-side identity, then the archived files' hashes -----------------
$rows = @()
foreach ($n in $names) {
    $row = [ordered]@{ level = $n; status = 'PENDING'; reason = ''; baseline = "tools/trace/traces/$n.sltrace"
                       baseline_rom_sha1 = ''; baseline_eeprom_sha1 = ''; fingerprint = ''; rom = ''; map = ''
                       eeprom_used = $false; capture = ''; capture_exit = $null; diff_exit = $null; seconds = 0 }
    try {
        $h = Read-TraceHeader (Join-Path $traceDir "$n.sltrace")
        $row.baseline_rom_sha1 = [string]$h.rom_sha1
        $row.baseline_eeprom_sha1 = [string]$h.eeprom_sha1
        $row.fingerprint = [string]$h.emu_fingerprint
        if ([int]$h.schema_version -ne $currentSchema) { throw "IDENTITY: baseline schema v$($h.schema_version), current schema v$currentSchema" }
        if ($row.baseline_rom_sha1 -notmatch '^[0-9a-f]{40}$') { throw 'IDENTITY: baseline ROM SHA-1 is malformed' }
        if ($row.fingerprint -notmatch '^libretro core=(\S+) sha1=([0-9a-f]{12}) sampling=retro_run env=(\S+)$') {
            throw "IDENTITY: fingerprint is not a libretro fingerprint: $($row.fingerprint)"
        }
        $row.fp_core = $Matches[1]; $row.fp_sha1 = $Matches[2]; $row.fp_env = $Matches[3]
        $inp = Join-Path $inputDir "$n.input"
        if (-not (Test-Path -LiteralPath $inp -PathType Leaf)) { throw "MISSING: input sidecar tools/trace/inputs/$n.input" }
        $sav = Join-Path $inputDir "$n.eeprom"
        $savExists = Test-Path -LiteralPath $sav -PathType Leaf
        if ($row.baseline_eeprom_sha1 -ne '') {
            if (-not $savExists) { throw "MISSING: the baseline names save $($row.baseline_eeprom_sha1.Substring(0,12)) but tools/trace/inputs/$n.eeprom is absent" }
            $s = Get-Sha1 $sav
            if ($s -ne $row.baseline_eeprom_sha1) { throw "IDENTITY: tools/trace/inputs/$n.eeprom SHA-1 $s differs from the baseline's $($row.baseline_eeprom_sha1)" }
        }
        $row.eeprom_used = $savExists
        $row.status = 'CHECKED'
    } catch {
        $row.status = $(if ($_.Exception.Message -match '^(\w+):') { $Matches[1] } else { 'IDENTITY' })
        $row.reason = $_.Exception.Message
    }
    $rows += , $row
}

# The core, every candidate image and every candidate map, hashed / listed in
# one call each. Candidates follow the Makefile: the per-level direct image,
# then the matching build image.
$cands = New-Object System.Collections.Generic.List[string]
foreach ($r in $rows) {
    foreach ($c in @("$ArchiveRoot/build/u/direct/ge007.u.$($r.level).z64", "$ArchiveRoot/build/u/ge007.u.z64")) {
        if (-not $cands.Contains($c)) { $cands.Add($c) }
    }
}
$hashOf = @{}
$hs = Invoke-Wsl (@('sha1sum', '--', $Core) + $cands.ToArray()) 1800 'sha1sum'
if ($hs.TimedOut) { Save-Report; Stop-Run 'hashing the archived files timed out' }
foreach ($line in $hs.Out) { if ($line -match '^([0-9a-f]{40})\s+\*?(\S+)$') { $hashOf[$Matches[2]] = $Matches[1] } }
if (-not $hashOf.ContainsKey($Core)) { Save-Report; Stop-Run "the core is missing or unreadable inside the distro: $Core" }
$report.core_sha1 = $hashOf[$Core]
$coreName = ($Core -split '/')[-1]

$maps = @($cands | ForEach-Object { $_ -replace '\.z64$', '.map' })
$ls = Invoke-Wsl (@('sh', '-c', 'for f; do if [ -f $f ]; then echo Y $f; else echo N $f; fi; done', 'sh') + $maps) 300 'maps'
$mapOk = @{}
foreach ($line in $ls.Out) { if ($line -match '^([YN]) (\S+)$') { $mapOk[$Matches[2]] = ($Matches[1] -eq 'Y') } }

foreach ($r in $rows) {
    if ($r.status -ne 'CHECKED') { continue }
    if ($coreName -ne $r.fp_core) { $r.status = 'IDENTITY'; $r.reason = "core file $coreName, baseline core $($r.fp_core)"; continue }
    if (-not $report.core_sha1.StartsWith($r.fp_sha1)) { $r.status = 'IDENTITY'; $r.reason = "core SHA-1 $($report.core_sha1) does not start with the baseline's $($r.fp_sha1)"; continue }
    if ($envName -ne $r.fp_env) { $r.status = 'IDENTITY'; $r.reason = "environment $envName, baseline env $($r.fp_env)"; continue }
    $pick = $null
    foreach ($c in @("$ArchiveRoot/build/u/direct/ge007.u.$($r.level).z64", "$ArchiveRoot/build/u/ge007.u.z64")) {
        if ($hashOf.ContainsKey($c) -and $hashOf[$c] -eq $r.baseline_rom_sha1) { $pick = $c; break }
    }
    if (-not $pick) { $r.status = 'MISSING'; $r.reason = "no archived image has the baseline's ROM SHA-1 $($r.baseline_rom_sha1)"; continue }
    $map = $pick -replace '\.z64$', '.map'
    if (-not ($mapOk.ContainsKey($map) -and $mapOk[$map])) { $r.status = 'MISSING'; $r.reason = "no symbol map beside $pick"; continue }
    $r.rom = $pick; $r.map = $map; $r.status = 'READY'
}
$report.traces = $rows
Save-Report

# ---- capture and diff -------------------------------------------------------
$t0 = Get-Date
foreach ($r in $rows) {
    if ($r.status -ne 'READY') { Write-Host ("  {0}: {1} - {2}" -f $r.level, $r.status, $r.reason); continue }
    if ($MaxTotalMinutes -gt 0 -and ((Get-Date) - $t0).TotalMinutes -ge $MaxTotalMinutes) {
        $r.status = 'SKIPPED_BUDGET'; $r.reason = "not started inside the $MaxTotalMinutes-minute budget"
        Write-Host ("  {0}: {1}" -f $r.level, $r.status); Save-Report; continue
    }
    $start = Get-Date
    $outWin = Join-Path $OutDir "$($r.level).sltrace"
    $outWsl = ConvertTo-WslPath $outWin
    $r.capture = $outWin
    $cap = @('timeout', '-k', '30', "$TimeoutSec")
    if ($useXvfb) { $cap += @('xvfb-run', '-a', '--server-args=-screen 0 640x480x24') }
    $cap += @('env', "SL_LIBRETRO_CORE=$Core", $Python, $traceTool, 'capture', '--out', $outWsl, '--level', $r.level,
              '--replay', "$repoWsl/tools/trace/inputs/$($r.level).input")
    if ($r.eeprom_used) { $cap += @('--eeprom', "$repoWsl/tools/trace/inputs/$($r.level).eeprom") }
    $cap += @('--rom', $r.rom)
    $c = Invoke-Wsl $cap ($TimeoutSec + $GraceSec) "capture-$($r.level)"
    $r.capture_exit = $c.Exit
    if ($c.TimedOut -or $c.Exit -eq 124 -or $c.Exit -eq 137) {
        $r.status = 'TIMEOUT'; $r.reason = "capture exceeded $TimeoutSec s (exit $($c.Exit)); log $($c.Log)"
    } elseif ($c.Exit -ne 0) {
        $r.status = 'CAPTURE_FAILED'; $r.reason = "capture exit $($c.Exit); log $($c.Log)"
    } elseif (-not (Test-Path -LiteralPath $outWin -PathType Leaf)) {
        $r.status = 'CAPTURE_FAILED'; $r.reason = "capture exited 0 but wrote no trace; log $($c.Log)"
    } else {
        $d = Invoke-Wsl @($Python, $traceTool, 'diff', '--no-color', "$repoWsl/tools/trace/traces/$($r.level).sltrace", $outWsl) 1800 "diff-$($r.level)"
        $r.diff_exit = $d.Exit
        switch ($d.Exit) {
            0 { $r.status = 'IDENTICAL'; $r.reason = (($d.Out | Select-Object -Last 1) -join '') }
            1 { $r.status = 'DIVERGED'; $r.reason = "trace.py diff reported a divergence; log $($d.Log)" }
            2 { $r.status = 'NOT_COMPARABLE'; $r.reason = "trace.py diff refused the comparison; log $($d.Log)" }
            default { $r.status = 'DIFF_FAILED'; $r.reason = "trace.py diff exit $($d.Exit); log $($d.Log)" }
        }
    }
    $r.seconds = [math]::Round(((Get-Date) - $start).TotalSeconds, 1)
    Write-Host ("  {0}: {1} ({2} s)" -f $r.level, $r.status, $r.seconds)
    Save-Report
}

$ok = @($rows | Where-Object { $_.status -eq 'IDENTICAL' }).Count
$report.result = $(if ($ok -eq $rows.Count) { 'PASS' } else { 'FAIL' })
$report.finished = (Get-Date).ToString('o')
Save-Report
Write-Host ("trace-verify-wsl: {0} - {1} of {2} identical; report {3}" -f $report.result, $ok, $rows.Count, $reportPath)
if ($report.result -eq 'PASS') { exit 0 } else { exit 1 }
