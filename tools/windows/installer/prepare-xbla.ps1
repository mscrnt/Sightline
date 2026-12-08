<#
.SYNOPSIS
    Internal artwork preparation step invoked by Sightline setup.

.DESCRIPTION
    Setup supplies the player's own ROM and remaster archive. Converted output
    goes only to that player's data folder; none is shipped with Sightline.

    Setup starts this script without waiting for it (xblaprep.iss) and the two
    talk through files in -ControlDir, a folder inside setup's own temporary
    folder:
      controller.txt  written first: "<token> <process id> <creation time>",
                      the creation time as a UTC FILETIME from GetProcessTimes,
                      so setup can prove an opened process is this one
      promotion.token written by setup before it starts this script: the
                      right to put prepared artwork in place. This script
                      takes it by renaming it to promotion.controller before
                      the first artwork rename; setup takes it by renaming it
                      to promotion.setup before it ends this script or reports
                      a skip. Only one rename of the file can succeed, and a
                      missing token (taken by setup, or deleted with setup's
                      temporary folder) means nothing is put in place
      status.txt      rewritten while the conversion runs; "key|value" lines
      skip.request    created by setup when the player skips the conversion
      log.txt         progress and outcome lines for the setup log
      worker.log      the conversion's own output

    The conversion runs in a separate process (this script with -Worker) that
    is started suspended inside a Windows job object and only then resumed, so
    every PowerShell, Python and 7-Zip process it starts belongs to the job.
    Skipping terminates the job. The job is also closed when this process
    ends for any reason (JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE), so no part of
    the conversion can outlive it.

    Output is staged under <PlayerData>\cache\xbla-preparation\run-<token>.
    Only a conversion that finished and whose required files are present
    replaces assets\texpacks\xbla and assets\worldassets\xbla, each by a
    directory rename; the earlier folders are first renamed into the run
    folder's "previous" folder. If a rename fails, the renames already made
    are undone in reverse order. A backup in "previous" is deleted only after
    the new artwork is verified in place; when a rename back fails, the run
    folder is kept and the failure message names the backup's exact path.
    A skipped or failed run removes only its own run folder, recognised by
    the marker file written when the folder was created; earlier artwork, the
    archive, the ROM and every other file stay as they were. A reparse point
    (junction or symbolic link) on any of these paths below the player data
    folder is refused, and the run folder is removed without following any
    link inside it.

    Earlier run folders (left when a run was ended from outside, or kept
    after a failed rename back) are recovered when the next preparation
    starts, before it converts anything: only a folder whose marker names a
    controller that is provably no longer running (its process id with that
    creation time is gone). Backups in it are renamed back only to an
    artwork folder that is missing, never over one that exists; a folder
    still holding a backup is kept and its path logged; any other recovered
    folder is removed. Folders with an older or unreadable marker are left.

    The time estimate uses only measured time: the seconds per step of the
    most recent completed steps (up to six) times the steps left, counting
    down while a step runs but never below the steps not yet started. An
    early estimate, labelled as such, needs at least two completed steps
    over at least 20 seconds; it becomes the measured estimate after at
    least three steps over at least a minute. One step is never a pace, so
    the single textures step (whose step count is a placeholder) shows no
    estimate. A change in the step count or a step going backwards starts
    the measurement again. Only a progress record, never the clock, moves
    the estimate to "finishing".

    Exit codes: 0 prepared, 3 skipped, 1 failed.

.PARAMETER SelfTest
    Run the time-estimate cases with synthetic progress and exit 0 if all pass.

.PARAMETER FailMoves
    Tests only (tools\windows\test-installer-xbla-run.ps1); setup never passes
    it. Comma-separated ordinals of the folder renames, counted in the order
    they are attempted (promotion, then any renames back), that fail.
#>
[CmdletBinding()]
param(
    [string]$Rom,
    [string]$Archive,
    [string]$PlayerData,
    [string]$ControlDir,
    [string]$Token,
    [switch]$Worker,
    [string]$StageRoot,
    [string]$WorkRoot,
    [switch]$SelfTest,
    [string]$FailMoves
)

$ErrorActionPreference = 'Stop'
$root = Split-Path -Parent (Split-Path -Parent $PSScriptRoot)
$python = Join-Path $root 'vendor\python\python.exe'
$seven = Join-Path $root 'vendor\7z.exe'

# ---- time estimate -----------------------------------------------------------
function New-XblaEta {
    [pscustomobject]@{ Total = -1; LastPos = -1; Points = (New-Object System.Collections.Generic.List[double[]]) }
}

function Update-XblaEta($Eta, [double]$Now, [int]$Position, [int]$Total) {
    if ($Total -ne $Eta.Total -or $Position -lt $Eta.LastPos) {
        $Eta.Total = $Total
        $Eta.Points.Clear()
        $Eta.Points.Add([double[]]@($Now, $Position))
        $Eta.LastPos = $Position
    } elseif ($Position -gt $Eta.LastPos) {
        $Eta.Points.Add([double[]]@($Now, $Position))
        $Eta.LastPos = $Position
    }
}

# True while the measurement is shorter than three completed steps or a
# minute: any estimate shown then is labelled early.
function Test-XblaEtaEarly($Eta) {
    if ($Eta.Points.Count -lt 1) { return $true }
    $first = $Eta.Points[0]
    $last = $Eta.Points[$Eta.Points.Count - 1]
    return (($last[1] - $first[1]) -lt 3 -or ($last[0] - $first[0]) -lt 60)
}

# Seconds left, or -1 still estimating, -2 finishing (no steps left), -3 the
# last step has run past the measured pace.
function Get-XblaEtaSeconds($Eta, [double]$Now) {
    if ($Eta.Total -lt 1 -or $Eta.Points.Count -lt 1) { return -1 }
    $remaining = $Eta.Total - $Eta.LastPos
    if ($remaining -le 0) { return -2 }
    $first = $Eta.Points[0]
    $last = $Eta.Points[$Eta.Points.Count - 1]
    if (($last[1] - $first[1]) -lt 2 -or ($last[0] - $first[0]) -lt 20) { return -1 }
    # Steps cost different amounts (scenery pieces, then missions), so the
    # pace is the most recent steps', up to six of them, at least three once
    # measured (at least two for an early estimate).
    $least = if (Test-XblaEtaEarly $Eta) { 2 } else { 3 }
    $start = $first
    for ($i = $Eta.Points.Count - 2; $i -ge 0; $i--) {
        if (($last[1] - $Eta.Points[$i][1]) -gt 6) { break }
        if (($last[1] - $Eta.Points[$i][1]) -ge $least) { $start = $Eta.Points[$i] }
    }
    $perStep = ($last[0] - $start[0]) / ($last[1] - $start[1])
    $left = $perStep * $remaining - ($Now - $last[0])
    $floor = $perStep * ($remaining - 1)
    if ($left -lt $floor) { $left = $floor }
    if ($left -le 0) { return -3 }
    return $left
}

function Format-XblaEta([double]$Seconds, [switch]$Early) {
    if ($Seconds -eq -1) { return 'Approximate time remaining: estimating (shown after a few steps finish)' }
    if ($Seconds -eq -2) { return 'Approximate time remaining: finishing' }
    if ($Seconds -eq -3) { return 'Approximate time remaining: the last step is taking longer than the others' }
    $note = if ($Early) { ' (early estimate)' } else { '' }
    if ($Seconds -lt 60) { return "Approximate time remaining: less than a minute$note" }
    $minutes = [math]::Ceiling($Seconds / 60)
    if ($minutes -lt 10) {
        if ($minutes -eq 1) { return "Approximate time remaining: about 1 minute$note" }
        return "Approximate time remaining: about $minutes minutes$note"
    }
    if ($minutes -lt 60) { return "Approximate time remaining: about $([math]::Ceiling($minutes / 5) * 5) minutes$note" }
    $minutes = [math]::Ceiling($minutes / 15) * 15
    $h = [math]::Floor($minutes / 60); $m = $minutes % 60
    $hours = if ($h -eq 1) { '1 hour' } else { "$h hours" }
    if ($m -eq 0) { return "Approximate time remaining: about $hours$note" }
    return "Approximate time remaining: about $hours $m minutes$note"
}

# The text setup shows: the estimate, labelled early while it is.
function Get-XblaEtaText($Eta, [double]$Now) {
    return (Format-XblaEta (Get-XblaEtaSeconds $Eta $Now) -Early:(Test-XblaEtaEarly $Eta))
}

function Format-XblaElapsed([double]$Seconds) {
    $minutes = [math]::Floor($Seconds / 60)
    if ($minutes -lt 1) { return 'Elapsed: less than a minute' }
    if ($minutes -lt 60) { return "Elapsed: $minutes min" }
    return "Elapsed: $([math]::Floor($minutes / 60)) hr $($minutes % 60) min"
}

function Invoke-XblaEtaSelfTest {
    function Expect([string]$what, [string]$got, [string]$want) {
        if ($got -ceq $want) { Write-Host "ok   $what" } else { Write-Host "FAIL $what : got [$got] want [$want]"; $script:etaFails++ }
    }
    $script:etaFails = 0
    $e = New-XblaEta
    Expect 'no progress yet' (Format-XblaEta (Get-XblaEtaSeconds $e 0)) 'Approximate time remaining: estimating (shown after a few steps finish)'
    Update-XblaEta $e 0 0 10
    Expect 'zero steps done' (Format-XblaEta (Get-XblaEtaSeconds $e 500)) 'Approximate time remaining: estimating (shown after a few steps finish)'
    Update-XblaEta $e 120 1 10
    Expect 'one step done' (Format-XblaEta (Get-XblaEtaSeconds $e 130)) 'Approximate time remaining: estimating (shown after a few steps finish)'
    $e = New-XblaEta
    Update-XblaEta $e 0 0 10; Update-XblaEta $e 10 1 10; Update-XblaEta $e 20 2 10; Update-XblaEta $e 30 3 10
    Expect 'three quick steps under a minute: early seconds' ([string](Get-XblaEtaSeconds $e 30)) '70'
    Expect 'three quick steps under a minute: labelled early' (Get-XblaEtaText $e 30) 'Approximate time remaining: about 2 minutes (early estimate)'
    $e = New-XblaEta
    foreach ($s in 0..4) { Update-XblaEta $e ($s * 60) $s 10 }
    Expect 'steady 60 s steps, 6 left' ([string](Get-XblaEtaSeconds $e 240)) '360'
    Expect 'steady pace text' (Format-XblaEta (Get-XblaEtaSeconds $e 240)) 'Approximate time remaining: about 6 minutes'
    Expect 'measured estimate is not labelled early' (Get-XblaEtaText $e 240) 'Approximate time remaining: about 6 minutes'
    Expect 'counts down between steps' ([string](Get-XblaEtaSeconds $e 270)) '330'
    Expect 'never below the steps not started' ([string](Get-XblaEtaSeconds $e 5000)) '300'
    Update-XblaEta $e 300 5 10
    Expect 'next step on pace' ([string](Get-XblaEtaSeconds $e 300)) '300'
    Update-XblaEta $e 310 5 12
    Expect 'step count change restarts' (Format-XblaEta (Get-XblaEtaSeconds $e 400)) 'Approximate time remaining: estimating (shown after a few steps finish)'
    $e = New-XblaEta
    foreach ($s in 0..4) { Update-XblaEta $e ($s * 60) $s 10 }
    Update-XblaEta $e 250 2 10
    Expect 'step going backwards restarts' (Format-XblaEta (Get-XblaEtaSeconds $e 260)) 'Approximate time remaining: estimating (shown after a few steps finish)'
    $e = New-XblaEta
    foreach ($s in 0..10) { Update-XblaEta $e ($s * 60) $s 10 }
    Expect 'all steps done' (Format-XblaEta (Get-XblaEtaSeconds $e 700)) 'Approximate time remaining: finishing'
    $e = New-XblaEta
    foreach ($s in 0..9) { Update-XblaEta $e ($s * 60) $s 10 }
    Expect 'last step on pace' ([string](Get-XblaEtaSeconds $e 560)) '40'
    Expect 'last step past its pace' (Format-XblaEta (Get-XblaEtaSeconds $e 2000)) 'Approximate time remaining: the last step is taking longer than the others'
    # Three slow steps (10 min each), then six quick ones (1 min each): the
    # estimate follows the recent pace, 1 min per step for the 11 left.
    $e = New-XblaEta
    $t = 0; Update-XblaEta $e $t 0 20
    foreach ($s in 1..3) { $t += 600; Update-XblaEta $e $t $s 20 }
    foreach ($s in 4..9) { $t += 60; Update-XblaEta $e $t $s 20 }
    Expect 'recent pace after a slow phase' ([string](Get-XblaEtaSeconds $e $t)) '660'
    # The controller's own textures step: one long step of a placeholder 50.
    # One step is never a pace, so no estimate, however long it took.
    $e = New-XblaEta
    Update-XblaEta $e 0 0 50; Update-XblaEta $e 900 1 50
    Expect 'textures placeholder step: no estimate' (Get-XblaEtaText $e 950) 'Approximate time remaining: estimating (shown after a few steps finish)'
    # Scenery starts with a new step count (1 of 48): the measurement restarts
    # there; one 10 s piece is not enough, two pieces over 20 s give an early
    # estimate at once, counting down while the next piece runs.
    Update-XblaEta $e 1000 1 48; Update-XblaEta $e 1010 2 48
    Expect 'phase change, one new step: no estimate' (Get-XblaEtaText $e 1012) 'Approximate time remaining: estimating (shown after a few steps finish)'
    Update-XblaEta $e 1020 3 48
    Expect 'early estimate after two steps over 20 s' ([string](Get-XblaEtaSeconds $e 1020)) '450'
    Expect 'early estimate text' (Get-XblaEtaText $e 1020) 'Approximate time remaining: about 8 minutes (early estimate)'
    Expect 'early estimate counts down while a step runs' ([string](Get-XblaEtaSeconds $e 1025)) '445'
    Expect 'early estimate never below the steps not started' ([string](Get-XblaEtaSeconds $e 4000)) '440'
    # Quick 3 s pieces: two of them (6 s) are too short a measurement; after
    # 21 s the early estimate uses the most recent six; after a minute it is
    # the measured estimate, without the label.
    $e = New-XblaEta
    Update-XblaEta $e 0 1 48; Update-XblaEta $e 3 2 48; Update-XblaEta $e 6 3 48
    Expect 'two quick steps under 20 s: no estimate' (Get-XblaEtaText $e 6) 'Approximate time remaining: estimating (shown after a few steps finish)'
    foreach ($s in 4..8) { Update-XblaEta $e (($s - 1) * 3) $s 48 }
    Expect 'quick steps after 21 s: early seconds' ([string](Get-XblaEtaSeconds $e 21)) '120'
    Expect 'quick steps after 21 s: early text' (Get-XblaEtaText $e 21) 'Approximate time remaining: about 2 minutes (early estimate)'
    foreach ($s in 9..28) { Update-XblaEta $e (($s - 1) * 3) $s 48 }
    Expect 'after a minute: measured, not early' (Get-XblaEtaText $e 81) 'Approximate time remaining: about 1 minute'
    # Scenery to missions keeps the step count, so there is no blank: one 60 s
    # mission after the quick pieces already raises the estimate (recent six
    # steps: 75 s over 6), and six missions give the missions' own pace.
    Update-XblaEta $e 141 29 48
    Expect 'first slow mission raises the estimate' ([string](Get-XblaEtaSeconds $e 141)) '237.5'
    foreach ($s in 30..34) { Update-XblaEta $e (141 + ($s - 29) * 60) $s 48 }
    Expect 'six missions: the missions pace' ([string](Get-XblaEtaSeconds $e 441)) '840'
    Expect 'six missions: text' (Get-XblaEtaText $e 441) 'Approximate time remaining: about 15 minutes'
    # The clock alone never claims the end: an early estimate whose last step
    # overruns reports that step, not "finishing".
    $e = New-XblaEta
    Update-XblaEta $e 0 0 3; Update-XblaEta $e 10 1 3; Update-XblaEta $e 20 2 3
    Expect 'early, last step overruns: not finishing' (Get-XblaEtaText $e 5000) 'Approximate time remaining: the last step is taking longer than the others'
    Update-XblaEta $e 5001 3 3
    Expect 'finishing only from the last progress record' (Get-XblaEtaText $e 5001) 'Approximate time remaining: finishing'
    Expect 'format early under a minute' (Format-XblaEta 59 -Early) 'Approximate time remaining: less than a minute (early estimate)'
    Expect 'format early hours' (Format-XblaEta (75 * 60) -Early) 'Approximate time remaining: about 1 hour 15 minutes (early estimate)'
    Expect 'format early never labels estimating' (Format-XblaEta -1 -Early) 'Approximate time remaining: estimating (shown after a few steps finish)'
    Expect 'format under a minute' (Format-XblaEta 59) 'Approximate time remaining: less than a minute'
    Expect 'format one minute' (Format-XblaEta 60) 'Approximate time remaining: about 1 minute'
    Expect 'format rounds up to the minute' (Format-XblaEta 61) 'Approximate time remaining: about 2 minutes'
    Expect 'format rounds up to 5 minutes' (Format-XblaEta (25.2 * 60)) 'Approximate time remaining: about 30 minutes'
    Expect 'format hours' (Format-XblaEta (75 * 60)) 'Approximate time remaining: about 1 hour 15 minutes'
    Expect 'format whole hours' (Format-XblaEta (119 * 60)) 'Approximate time remaining: about 2 hours'
    Expect 'elapsed under a minute' (Format-XblaElapsed 59) 'Elapsed: less than a minute'
    Expect 'elapsed minutes' (Format-XblaElapsed 754) 'Elapsed: 12 min'
    Expect 'elapsed hours' (Format-XblaElapsed 3960) 'Elapsed: 1 hr 6 min'
    Write-Host "prepare-xbla self-test: $(if ($script:etaFails) { "$($script:etaFails) FAILED" } else { 'all passed' })"
    return $script:etaFails
}

if ($SelfTest) {
    $n = Invoke-XblaEtaSelfTest
    exit $(if ($n -eq 0) { 0 } else { 1 })
}

# ---- worker: the conversion itself, into the run's staging folder ---------------
if ($Worker) {
    foreach ($path in @($python, $seven, $Rom, $Archive)) {
        if (-not $path -or -not (Test-Path -LiteralPath $path -PathType Leaf)) { throw "Missing XBLA preparation input: $path" }
    }
    if ([System.IO.Path]::GetExtension($Archive) -ine '.7z') { throw 'XBLA source must be a .7z archive.' }
    if (-not $StageRoot -or -not $WorkRoot) { throw 'The worker needs -StageRoot and -WorkRoot.' }
    $env:SL_PYTHON = $python
    $env:SL_SEVENZIP = $seven
    $env:SL_ROM = (Resolve-Path -LiteralPath $Rom).ProviderPath
    $env:PYTHONDONTWRITEBYTECODE = '1'
    $source = (Resolve-Path -LiteralPath $Archive).ProviderPath
    $texOut = Join-Path $StageRoot 'texpacks'
    $worldOut = Join-Path $StageRoot 'worldassets'
    Write-Output 'SL_PROGRESS|0|50|Reading XBLA textures|Scenery and mission models follow.'
    & (Join-Path $PSScriptRoot 'prepare-textures.ps1') -Xbla -XblaArchive $source -Out $texOut -WorkDir (Join-Path $WorkRoot 'textures')
    if ($LASTEXITCODE -ne 0) { throw 'XBLA texture preparation failed.' }
    Write-Output 'SL_PROGRESS|1|50|Textures ready|Preparing scenery and mission models next.'
    & (Join-Path $PSScriptRoot 'prepare-xbla-assets.ps1') -All -ProgressProtocol -XblaArchive $source -Out $worldOut -WorkDir (Join-Path $WorkRoot 'worldassets')
    if ($LASTEXITCODE -ne 0) { throw 'XBLA world-asset preparation failed.' }
    foreach ($required in @(
        (Join-Path $texOut 'xbla\0008.sltx'),
        (Join-Path $worldOut 'xbla\environment.slen'),
        (Join-Path $worldOut 'xbla\background\dam.slwa')
    )) {
        if (-not (Test-Path -LiteralPath $required -PathType Leaf)) {
            throw "XBLA artwork is incomplete: $required"
        }
    }
    Write-Output 'XBLA artwork converted from the player-supplied archive.'
    exit 0
}

# ---- controller ----------------------------------------------------------------
if (-not $ControlDir -or -not (Test-Path -LiteralPath $ControlDir -PathType Container)) { throw 'Missing -ControlDir.' }
if ($Token -cnotmatch '^[A-Za-z0-9]{8,40}$') { throw 'Invalid -Token.' }
$control = [System.IO.Path]::GetFullPath($ControlDir)
$utf8 = New-Object System.Text.UTF8Encoding($true)
$logPath = Join-Path $control 'log.txt'
$skipPath = Join-Path $control 'skip.request'

function Note([string]$Line) {
    [System.IO.File]::AppendAllText($logPath, "$((Get-Date).ToUniversalTime().ToString('HH:mm:ss')) $Line`r`n", $utf8)
}

function Write-ControlFile([string]$Name, [string[]]$Lines) {
    $target = Join-Path $control $Name
    $temp = "$target.tmp"
    [System.IO.File]::WriteAllLines($temp, $Lines, $utf8)
    for ($try = 0; $try -lt 20; $try++) {
        try {
            if (Test-Path -LiteralPath $target) { [System.IO.File]::Replace($temp, $target, [NullString]::Value) }
            else { [System.IO.File]::Move($temp, $target) }
            return
        } catch { Start-Sleep -Milliseconds 25 }
    }
}

$status = [ordered]@{ state = 'starting'; title = 'Starting XBLA artwork preparation'; detail = ''
    position = 0; total = 0; eta = (Format-XblaEta -1); elapsed = (Format-XblaElapsed 0); message = '' }
function Write-Status {
    $lines = foreach ($k in $status.Keys) { "$k|$(([string]$status[$k]) -replace '[\r\n|]', ' ')" }
    Write-ControlFile 'status.txt' ([string[]]$lines)
}

function Test-Reparse([string]$Path) {
    (Test-Path -LiteralPath $Path) -and (((Get-Item -LiteralPath $Path -Force).Attributes -band [System.IO.FileAttributes]::ReparsePoint) -ne 0)
}

# Every existing component from below $Base down to $Path must be an ordinary
# folder or file.
function Assert-NoLinkBelow([string]$Base, [string]$Path) {
    $b = [System.IO.Path]::GetFullPath($Base).TrimEnd('\')
    $p = [System.IO.Path]::GetFullPath($Path).TrimEnd('\')
    if (-not $p.StartsWith($b + '\', [StringComparison]::OrdinalIgnoreCase)) { throw "Path is outside the player data folder: $p" }
    while ($p.Length -gt $b.Length) {
        if (Test-Reparse $p) { throw "A linked folder is in the way: $p" }
        $p = [System.IO.Path]::GetDirectoryName($p)
    }
}

# Remove a folder tree without following links: a junction or symbolic link is
# removed as a link only.
function Remove-TreeNoFollow([string]$Path) {
    $item = Get-Item -LiteralPath $Path -Force
    if (($item.Attributes -band [System.IO.FileAttributes]::ReparsePoint) -ne 0) {
        if ($item.PSIsContainer) { [System.IO.Directory]::Delete($Path, $false) } else { [System.IO.File]::Delete($Path) }
        return
    }
    if (-not $item.PSIsContainer) {
        if ($item.Attributes -band [System.IO.FileAttributes]::ReadOnly) { $item.Attributes = 'Normal' }
        [System.IO.File]::Delete($Path)
        return
    }
    foreach ($child in @(Get-ChildItem -LiteralPath $Path -Force)) { Remove-TreeNoFollow $child.FullName }
    [System.IO.Directory]::Delete($Path, $false)
}

$runRootBase = $null
$runDir = $null
$markerText = $null     # "sightline-xbla-run 2 <token> <process id> <creation time>", set once the job type is loaded
$promoted = $false      # the new artwork is verified in place: backups in "previous" may go
$keepRun = $false       # a backup could not be moved back: the run folder must stay
$failMoveList = @(if ($FailMoves) { $FailMoves.Split(',') | ForEach-Object { [int]$_ } })
$moveCount = 0

# A folder rename, retried briefly (a scanner can hold a file for a moment).
function Move-XblaFolder([string]$From, [string]$To) {
    $script:moveCount++
    $n = $script:moveCount
    for ($try = 1; ; $try++) {
        try {
            if ($failMoveList -contains $n) { throw [System.IO.IOException]::new("rename $n failed (test)") }
            [System.IO.Directory]::Move($From, $To)
            return
        } catch {
            if ($try -ge 5) { throw }
            Start-Sleep -Milliseconds 200
        }
    }
}

# Removes a run folder only when nothing on the way to it is a link, its
# marker reads exactly $Marker, and its "previous" folder holds no backup
# (unless $AllowBackups: the new artwork is verified in place).
function Remove-ProvenRunFolder([string]$Dir, [string]$Marker, [bool]$AllowBackups) {
    try { Assert-NoLinkBelow $PlayerData $Dir } catch { Note "cleanup refused: $($_.Exception.Message)"; return $false }
    $markerPath = Join-Path $Dir 'sightline-xbla-run.txt'
    if (-not (Test-Path -LiteralPath $markerPath -PathType Leaf) -or
        ([System.IO.File]::ReadAllText($markerPath).Trim() -cne $Marker)) {
        Note "cleanup refused: the marker of $Dir is missing or names another run"; return $false
    }
    $previous = Join-Path $Dir 'previous'
    if (-not $AllowBackups -and (Test-Path -LiteralPath $previous) -and @(Get-ChildItem -LiteralPath $previous -Force).Count -gt 0) {
        Note "cleanup refused: $previous holds earlier artwork; it is kept"; return $false
    }
    try {
        foreach ($child in @(Get-ChildItem -LiteralPath $Dir -Force | Where-Object { $_.Name -ne 'sightline-xbla-run.txt' })) {
            Remove-TreeNoFollow $child.FullName
        }
        [System.IO.File]::Delete($markerPath)
        [System.IO.Directory]::Delete($Dir, $false)
        return $true
    } catch {
        Note "$Dir could not be fully removed: $($_.Exception.Message)"
        return $false
    }
}

# This run's folder: exactly its own path, kept when a backup could not be
# moved back.
function Remove-RunFolder {
    if (-not $runDir -or -not (Test-Path -LiteralPath $runDir)) { return }
    if ($keepRun) { Note "run folder kept: $runDir"; return }
    $expected = Join-Path $runRootBase "run-$Token"
    if (-not ([System.IO.Path]::GetFullPath($runDir)).Equals([System.IO.Path]::GetFullPath($expected), [StringComparison]::OrdinalIgnoreCase)) {
        Note "cleanup refused: unexpected run folder path"; return
    }
    if (Remove-ProvenRunFolder $runDir $markerText $promoted) { Note 'run folder removed' }
}

# Earlier runs' folders whose controller is provably gone (see the header).
function Invoke-StaleRunRecovery {
    foreach ($d in @(Get-ChildItem -LiteralPath $runRootBase -Directory -Force |
                     Where-Object { $_.Name -cmatch '^run-[A-Za-z0-9]{8,40}$' -and $_.Name -cne "run-$Token" })) {
        $dir = $d.FullName
        try {
            if (($d.Attributes -band [System.IO.FileAttributes]::ReparsePoint) -ne 0) { Note "earlier run folder left (it is a link): $dir"; continue }
            $markerPath = Join-Path $dir 'sightline-xbla-run.txt'
            $m = if (Test-Path -LiteralPath $markerPath -PathType Leaf) { [System.IO.File]::ReadAllText($markerPath).Trim() } else { '' }
            $f = $m.Split(' ')
            $runPid = 0; $runStart = [long]0
            if ($f.Count -ne 5 -or $f[0] -cne 'sightline-xbla-run' -or $f[1] -cne '2' -or "run-$($f[2])" -cne $d.Name -or
                -not [int]::TryParse($f[3], [ref]$runPid) -or -not [long]::TryParse($f[4], [ref]$runStart)) {
                Note "earlier run folder left (its marker is not one this version can prove): $dir"; continue
            }
            $now = [SlXblaJob]::StartTime($runPid)
            if ($now -eq $runStart -or $now -eq -2) { Note "earlier run folder left (its controller may still be running): $dir"; continue }
            $kept = New-Object System.Collections.Generic.List[string]
            foreach ($pair in @(@('texpacks-xbla', 'assets\texpacks\xbla'), @('worldassets-xbla', 'assets\worldassets\xbla'))) {
                $backup = Join-Path $dir "previous\$($pair[0])"
                $dest = Join-Path $PlayerData $pair[1]
                if (-not (Test-Path -LiteralPath $backup)) { continue }
                if ((Test-Reparse $backup) -or (Test-Path -LiteralPath $dest)) { $kept.Add($backup); continue }
                New-Item -ItemType Directory -Force -Path (Split-Path -Parent $dest) | Out-Null
                Assert-NoLinkBelow $PlayerData $dest
                [System.IO.Directory]::Move($backup, $dest)
                Note "earlier XBLA artwork moved back from $backup to $dest"
            }
            if ($kept.Count -gt 0) {
                Note "earlier run folder kept at ${dir}: it holds earlier artwork whose folder exists again ($($kept -join '; '))"
                continue
            }
            if (Remove-ProvenRunFolder $dir $m $false) { Note "earlier run folder removed: $dir" }
        } catch {
            Note "earlier run folder left at ${dir}: $($_.Exception.Message)"
        }
    }
}

Add-Type -TypeDefinition @'
using System;
using System.ComponentModel;
using System.Runtime.InteropServices;

public static class SlXblaJob {
    [StructLayout(LayoutKind.Sequential)] struct BasicLimit {
        public long PerProcessUserTimeLimit; public long PerJobUserTimeLimit; public uint LimitFlags;
        public UIntPtr MinimumWorkingSetSize; public UIntPtr MaximumWorkingSetSize; public uint ActiveProcessLimit;
        public UIntPtr Affinity; public uint PriorityClass; public uint SchedulingClass; }
    [StructLayout(LayoutKind.Sequential)] struct IoCounters { public ulong R, W, O, RB, WB, OB; }
    [StructLayout(LayoutKind.Sequential)] struct ExtendedLimit {
        public BasicLimit Basic; public IoCounters Io; public UIntPtr ProcessMemoryLimit; public UIntPtr JobMemoryLimit;
        public UIntPtr PeakProcessMemoryUsed; public UIntPtr PeakJobMemoryUsed; }
    [StructLayout(LayoutKind.Sequential)] struct Accounting {
        public long TotalUserTime, TotalKernelTime, ThisPeriodTotalUserTime, ThisPeriodTotalKernelTime;
        public uint TotalPageFaultCount, TotalProcesses, ActiveProcesses, TotalTerminatedProcesses; }
    [StructLayout(LayoutKind.Sequential, CharSet = CharSet.Unicode)] struct StartupInfo {
        public int cb; public string lpReserved, lpDesktop, lpTitle;
        public int dwX, dwY, dwXSize, dwYSize, dwXCountChars, dwYCountChars, dwFillAttribute, dwFlags;
        public short wShowWindow, cbReserved2; public IntPtr lpReserved2, hStdInput, hStdOutput, hStdError; }
    [StructLayout(LayoutKind.Sequential)] struct ProcessInformation { public IntPtr hProcess, hThread; public int dwProcessId, dwThreadId; }
    [StructLayout(LayoutKind.Sequential)] struct SecurityAttributes { public int nLength; public IntPtr lpSecurityDescriptor; public int bInheritHandle; }

    [DllImport("kernel32.dll", SetLastError = true, CharSet = CharSet.Unicode)] static extern IntPtr CreateJobObjectW(IntPtr a, string n);
    [DllImport("kernel32.dll", SetLastError = true)] static extern bool SetInformationJobObject(IntPtr j, int c, ref ExtendedLimit i, int l);
    [DllImport("kernel32.dll", SetLastError = true)] static extern bool QueryInformationJobObject(IntPtr j, int c, out Accounting i, int l, IntPtr r);
    [DllImport("kernel32.dll", SetLastError = true)] static extern bool QueryInformationJobObject(IntPtr j, int c, IntPtr i, int l, IntPtr r);
    [DllImport("kernel32.dll", SetLastError = true)] static extern bool AssignProcessToJobObject(IntPtr j, IntPtr p);
    [DllImport("kernel32.dll", SetLastError = true)] static extern bool TerminateJobObject(IntPtr j, uint code);
    [DllImport("kernel32.dll", SetLastError = true, CharSet = CharSet.Unicode)] static extern bool CreateProcessW(string app, System.Text.StringBuilder cmd,
        IntPtr pa, IntPtr ta, bool inherit, uint flags, IntPtr env, string dir, ref StartupInfo si, out ProcessInformation pi);
    [DllImport("kernel32.dll", SetLastError = true, CharSet = CharSet.Unicode)] static extern IntPtr CreateFileW(string name, uint access, uint share,
        ref SecurityAttributes sa, uint disposition, uint flags, IntPtr template);
    [DllImport("kernel32.dll", SetLastError = true)] static extern uint ResumeThread(IntPtr t);
    [DllImport("kernel32.dll", SetLastError = true)] static extern bool TerminateProcess(IntPtr p, uint code);
    [DllImport("kernel32.dll", SetLastError = true)] static extern bool CloseHandle(IntPtr h);
    [DllImport("kernel32.dll", SetLastError = true)] static extern uint WaitForSingleObject(IntPtr h, uint ms);
    [DllImport("kernel32.dll", SetLastError = true)] static extern bool GetExitCodeProcess(IntPtr p, out uint code);
    [DllImport("kernel32.dll", SetLastError = true)] static extern IntPtr OpenProcess(uint access, bool inherit, int pid);
    [DllImport("kernel32.dll", SetLastError = true)] static extern IntPtr GetCurrentProcess();
    [DllImport("kernel32.dll", SetLastError = true)] static extern bool GetProcessTimes(IntPtr p, out long creation, out long exit, out long kernel, out long user);

    static IntPtr job = IntPtr.Zero, process = IntPtr.Zero;
    public static int ProcessId;

    // Creation time (UTC FILETIME) of this process.
    public static long SelfStartTime() {
        long c, e, k, u;
        if (!GetProcessTimes(GetCurrentProcess(), out c, out e, out k, out u)) throw new Win32Exception(Marshal.GetLastWin32Error(), "GetProcessTimes");
        return c;
    }
    // Creation time of a running process; -1 when no process has this id,
    // -2 when it cannot be determined.
    public static long StartTime(int pid) {
        IntPtr h = OpenProcess(0x1000, false, pid);   // PROCESS_QUERY_LIMITED_INFORMATION
        if (h == IntPtr.Zero) return Marshal.GetLastWin32Error() == 87 ? -1 : -2;   // ERROR_INVALID_PARAMETER: no such process
        try {
            long c, e, k, u;
            if (!GetProcessTimes(h, out c, out e, out k, out u)) return -2;
            uint code;
            if (GetExitCodeProcess(h, out code) && code != 259) return -1;   // ended (not STILL_ACTIVE)
            return c;
        } finally { CloseHandle(h); }
    }

    static IntPtr OpenInheritable(string name, uint access, uint disposition) {
        SecurityAttributes sa = new SecurityAttributes();
        sa.nLength = Marshal.SizeOf(typeof(SecurityAttributes)); sa.bInheritHandle = 1;
        IntPtr h = CreateFileW(name, access, 7, ref sa, disposition, 0x80, IntPtr.Zero);
        if (h == new IntPtr(-1)) throw new Win32Exception(Marshal.GetLastWin32Error(), "open " + name);
        return h;
    }

    // Start the command suspended, put it in a job that is killed when this
    // process closes it, then resume it. Output and errors go to outputPath.
    public static void Start(string commandLine, string workDir, string outputPath) {
        job = CreateJobObjectW(IntPtr.Zero, null);
        if (job == IntPtr.Zero) throw new Win32Exception(Marshal.GetLastWin32Error(), "CreateJobObject");
        ExtendedLimit info = new ExtendedLimit();
        info.Basic.LimitFlags = 0x2000; // JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE
        if (!SetInformationJobObject(job, 9, ref info, Marshal.SizeOf(typeof(ExtendedLimit))))
            throw new Win32Exception(Marshal.GetLastWin32Error(), "SetInformationJobObject");
        IntPtr output = OpenInheritable(outputPath, 0x40000000, 2);   // GENERIC_WRITE, CREATE_ALWAYS
        IntPtr input = OpenInheritable("NUL", 0x80000000, 3);         // GENERIC_READ, OPEN_EXISTING
        try {
            StartupInfo si = new StartupInfo();
            si.cb = Marshal.SizeOf(typeof(StartupInfo));
            si.dwFlags = 0x100; // STARTF_USESTDHANDLES
            si.hStdInput = input; si.hStdOutput = output; si.hStdError = output;
            ProcessInformation pi;
            // CREATE_SUSPENDED | CREATE_NO_WINDOW | CREATE_UNICODE_ENVIRONMENT
            if (!CreateProcessW(null, new System.Text.StringBuilder(commandLine), IntPtr.Zero, IntPtr.Zero, true,
                    0x00000004 | 0x08000000 | 0x00000400, IntPtr.Zero, workDir, ref si, out pi))
                throw new Win32Exception(Marshal.GetLastWin32Error(), "CreateProcess");
            if (!AssignProcessToJobObject(job, pi.hProcess)) {
                int e = Marshal.GetLastWin32Error();
                TerminateProcess(pi.hProcess, 1); CloseHandle(pi.hThread); CloseHandle(pi.hProcess);
                throw new Win32Exception(e, "AssignProcessToJobObject");
            }
            ResumeThread(pi.hThread);
            CloseHandle(pi.hThread);
            process = pi.hProcess;
            ProcessId = pi.dwProcessId;
        } finally { CloseHandle(output); CloseHandle(input); }
    }
    public static bool Exited() { return process != IntPtr.Zero && WaitForSingleObject(process, 0) == 0; }
    public static int ExitCode() { uint c; return GetExitCodeProcess(process, out c) ? (int)c : -1; }
    public static void Terminate(uint code) { if (job != IntPtr.Zero) TerminateJobObject(job, code); }
    public static int Active() {
        Accounting a;
        if (job == IntPtr.Zero || !QueryInformationJobObject(job, 1, out a, Marshal.SizeOf(typeof(Accounting)), IntPtr.Zero)) return -1;
        return (int)a.ActiveProcesses;
    }
    public static int Total() {
        Accounting a;
        if (job == IntPtr.Zero || !QueryInformationJobObject(job, 1, out a, Marshal.SizeOf(typeof(Accounting)), IntPtr.Zero)) return -1;
        return (int)a.TotalProcesses;
    }
    public static long[] ProcessIds() {
        int size = 8 + 1024 * IntPtr.Size;
        IntPtr buf = Marshal.AllocHGlobal(size);
        try {
            if (job == IntPtr.Zero || !QueryInformationJobObject(job, 3, buf, size, IntPtr.Zero)) return new long[0];
            int n = Marshal.ReadInt32(buf, 4);
            long[] ids = new long[n];
            for (int i = 0; i < n; i++) ids[i] = Marshal.ReadIntPtr(buf, 8 + i * IntPtr.Size).ToInt64();
            return ids;
        } finally { Marshal.FreeHGlobal(buf); }
    }
}
'@
$selfStart = [SlXblaJob]::SelfStartTime()
$markerText = "sightline-xbla-run 2 $Token $PID $selfStart"
$tokenPath = Join-Path $control 'promotion.token'
$tokenTaken = Join-Path $control 'promotion.controller'

# Takes the right to put artwork in place (see promotion.token above). Any
# failure, a missing token included, leaves nothing put in place.
function Get-PromotionToken {
    try {
        [System.IO.File]::Move($tokenPath, $tokenTaken)
        return $true
    } catch {
        Note "the promotion token could not be taken: $($_.Exception.Message)"
        return $false
    }
}

function Quote-Arg([string]$s) {
    if ($s -notmatch '[\s"]' -and $s.Length -gt 0) { return $s }
    $b = New-Object System.Text.StringBuilder
    [void]$b.Append('"')
    $slashes = 0
    foreach ($ch in $s.ToCharArray()) {
        if ($ch -eq [char]'\') { $slashes++; continue }
        if ($ch -eq [char]'"') { [void]$b.Append([char]'\', 2 * $slashes + 1); [void]$b.Append([char]'"'); $slashes = 0; continue }
        if ($slashes) { [void]$b.Append([char]'\', $slashes); $slashes = 0 }
        [void]$b.Append($ch)
    }
    if ($slashes) { [void]$b.Append([char]'\', 2 * $slashes) }
    [void]$b.Append('"')
    $b.ToString()
}

$exitCode = 1
$started = [System.Diagnostics.Stopwatch]::StartNew()
$workerStarted = $false
try {
    Write-ControlFile 'controller.txt' @("$Token $PID $selfStart")
    Note "controller started (token $Token, process $PID)"
    Write-Status
    if (Test-Path -LiteralPath $skipPath) { throw [System.OperationCanceledException]::new('skipped before the conversion started') }
    foreach ($path in @($python, $seven, $Rom, $Archive)) {
        if (-not $path -or -not (Test-Path -LiteralPath $path -PathType Leaf)) { throw "Missing XBLA preparation input: $path" }
    }
    if ([System.IO.Path]::GetExtension($Archive) -ine '.7z') { throw 'XBLA source must be a .7z archive.' }
    if (-not $PlayerData) { throw 'Missing -PlayerData.' }
    $PlayerData = [System.IO.Path]::GetFullPath($PlayerData).TrimEnd('\')
    $runRootBase = Join-Path $PlayerData 'cache\xbla-preparation'
    New-Item -ItemType Directory -Force -Path $runRootBase | Out-Null
    Assert-NoLinkBelow $PlayerData $runRootBase
    Invoke-StaleRunRecovery
    $candidate = Join-Path $runRootBase "run-$Token"
    if (Test-Path -LiteralPath $candidate) { throw "The run folder already exists: $candidate" }
    New-Item -ItemType Directory -Path $candidate | Out-Null
    $runDir = $candidate
    [System.IO.File]::WriteAllText((Join-Path $runDir 'sightline-xbla-run.txt'), $markerText)
    $stage = Join-Path $runDir 'out'
    $work = Join-Path $runDir 'work'
    New-Item -ItemType Directory -Path $stage, $work | Out-Null
    foreach ($d in @('assets\texpacks\xbla', 'assets\worldassets\xbla')) { Assert-NoLinkBelow $PlayerData (Join-Path $PlayerData $d) }

    $shell = Join-Path $PSHOME 'powershell.exe'
    $cmd = (@($shell, '-NoProfile', '-NonInteractive', '-ExecutionPolicy', 'Bypass', '-File', $PSCommandPath,
             '-Worker', '-Rom', $Rom, '-Archive', $Archive, '-StageRoot', $stage, '-WorkRoot', $work) |
            ForEach-Object { Quote-Arg $_ }) -join ' '
    $workerLog = Join-Path $control 'worker.log'
    [SlXblaJob]::Start($cmd, $root, $workerLog)
    $workerStarted = $true
    Note "conversion started (process $([SlXblaJob]::ProcessId))"
    $status.state = 'running'; $status.title = 'Reading XBLA textures'; $status.detail = 'Scenery and mission models follow.'
    Write-Status

    $eta = New-XblaEta
    $reader = New-Object System.IO.FileStream($workerLog, [System.IO.FileMode]::Open, [System.IO.FileAccess]::Read,
        ([System.IO.FileShare]::ReadWrite -bor [System.IO.FileShare]::Delete))
    $decoder = [System.Text.Encoding]::GetEncoding([Globalization.CultureInfo]::CurrentCulture.TextInfo.OEMCodePage)
    $pending = ''
    $tail = New-Object System.Collections.Generic.Queue[string]
    $buffer = New-Object byte[] 65536
    $skipped = $false
    $lastWrite = -1.0
    function Read-WorkerLines {
        $out = New-Object System.Collections.Generic.List[string]
        while (($n = $reader.Read($buffer, 0, $buffer.Length)) -gt 0) { $script:pending += $decoder.GetString($buffer, 0, $n) }
        $parts = $script:pending -split "`n"
        $script:pending = $parts[$parts.Count - 1]
        for ($i = 0; $i -lt $parts.Count - 1; $i++) { $out.Add($parts[$i].TrimEnd("`r")) }
        return ,$out
    }
    function Take-Lines($lines) {
        foreach ($line in $lines) {
            if ($line.StartsWith('SL_PROGRESS|')) {
                $p = $line.Split('|')
                $pos = 0; $tot = 0
                if ($p.Count -eq 5 -and [int]::TryParse($p[1], [ref]$pos) -and [int]::TryParse($p[2], [ref]$tot) -and
                    $tot -ge 1 -and $pos -ge 0 -and $pos -le $tot) {
                    Update-XblaEta $eta $started.Elapsed.TotalSeconds $pos $tot
                    $status.position = $pos; $status.total = $tot; $status.title = $p[3]; $status.detail = $p[4]
                    Note "progress $pos of ${tot}: $($p[3])"
                }
            } else {
                $tail.Enqueue($line)
                while ($tail.Count -gt 40) { [void]$tail.Dequeue() }
            }
        }
    }

    while ($true) {
        Take-Lines (Read-WorkerLines)
        if (Test-Path -LiteralPath $skipPath) {
            $skipped = $true
            Note 'skip requested: stopping the conversion'
            $status.state = 'stopping'; $status.title = 'Skipping XBLA artwork'; $status.detail = 'Stopping the conversion and removing its unfinished files.'
            $status.eta = ''; Write-Status
            [SlXblaJob]::Terminate(3)
            break
        }
        if ([SlXblaJob]::Exited()) { Take-Lines (Read-WorkerLines); break }
        $now = $started.Elapsed.TotalSeconds
        if ($now - $lastWrite -ge 1) {
            $status.eta = Get-XblaEtaText $eta $now
            $status.elapsed = Format-XblaElapsed $now
            Write-Status
            $lastWrite = $now
        }
        Start-Sleep -Milliseconds 200
    }
    # Nothing the conversion started may outlive it, finished or not.
    if ([SlXblaJob]::Active() -gt 0) { [SlXblaJob]::Terminate(3) }
    $deadline = [DateTime]::UtcNow.AddSeconds(20)
    while ([SlXblaJob]::Active() -gt 0 -and [DateTime]::UtcNow -lt $deadline) { Start-Sleep -Milliseconds 100 }
    $workerExit = if ([SlXblaJob]::Exited()) { [SlXblaJob]::ExitCode() } else { -1 }
    $reader.Dispose()
    Note "conversion ended: exit $workerExit, $([SlXblaJob]::Total()) process(es) in the job, $([SlXblaJob]::Active()) still running"
    if ([SlXblaJob]::Active() -ne 0) { throw 'Part of the conversion could not be stopped.' }

    if ($skipped) {
        $exitCode = 3
    } elseif ($workerExit -ne 0) {
        foreach ($line in $tail) { Note "  | $line" }
        throw "The conversion stopped with exit code $workerExit."
    } elseif (Test-Path -LiteralPath $skipPath) {
        Note 'skip requested after the conversion finished: nothing was put in place'
        $skipped = $true
        $exitCode = 3
    } elseif (-not (Get-PromotionToken)) {
        # Setup took the token first (or it is gone): nothing may be moved.
        Note 'setup stopped waiting for this run: nothing was put in place'
        $skipped = $true
        $exitCode = 3
    } else {
        # From here the result is put in place; a skip request is no longer taken,
        # and setup no longer ends this process.
        $status.state = 'finishing'; $status.title = 'Putting XBLA artwork in place'; $status.detail = 'Skipping is no longer possible.'
        $status.eta = Format-XblaEta -2; Write-Status
        $pairs = @(
            @{ Stage = (Join-Path $stage 'texpacks'); Dest = (Join-Path $PlayerData 'assets\texpacks\xbla'); Prev = (Join-Path $runDir 'previous\texpacks-xbla') },
            @{ Stage = (Join-Path $stage 'worldassets'); Dest = (Join-Path $PlayerData 'assets\worldassets\xbla'); Prev = (Join-Path $runDir 'previous\worldassets-xbla') })
        foreach ($p in $pairs) {
            $names = @(Get-ChildItem -LiteralPath $p.Stage -Force | ForEach-Object { $_.Name })
            if ($names.Count -ne 1 -or $names[0] -ne 'xbla') { throw "Unexpected conversion output in $($p.Stage): $($names -join ', ')" }
            if (Test-Reparse (Join-Path $p.Stage 'xbla')) { throw 'The conversion output is a link.' }
            New-Item -ItemType Directory -Force -Path (Split-Path -Parent $p.Dest) | Out-Null
            Assert-NoLinkBelow $PlayerData $p.Dest
        }
        New-Item -ItemType Directory -Force -Path (Join-Path $runDir 'previous') | Out-Null
        $done = New-Object System.Collections.Generic.List[object]
        try {
            foreach ($p in $pairs) {
                if (Test-Path -LiteralPath $p.Dest) {
                    Move-XblaFolder $p.Dest $p.Prev; $done.Add(@($p.Prev, $p.Dest))
                }
                Move-XblaFolder (Join-Path $p.Stage 'xbla') $p.Dest; $done.Add(@($p.Dest, (Join-Path $p.Stage 'xbla')))
            }
        } catch {
            $why = $_.Exception.Message
            Note "putting the artwork in place failed: $why"
            for ($i = $done.Count - 1; $i -ge 0; $i--) {
                try { Move-XblaFolder $done[$i][0] $done[$i][1] } catch { Note "could not move $($done[$i][0]) back to $($done[$i][1]): $($_.Exception.Message)" }
            }
            # Restoration is verified, not assumed: a backup still in "previous"
            # means its artwork folder was not restored, so the run folder stays.
            $left = @(foreach ($p in $pairs) { if (Test-Path -LiteralPath $p.Prev) { $p.Prev } })
            if ($left.Count -gt 0) {
                $script:keepRun = $true
                throw ("The prepared artwork could not be put in place ($why), and earlier XBLA artwork could not be moved back. " +
                       "It is kept unchanged at: $($left -join '; '). Setup moves it back the next time it prepares XBLA artwork " +
                       "if its folder under assets is still missing.")
            }
            throw "The prepared artwork could not be put in place: $why"
        }
        # Verified before the backups may go: the new sets are where the game reads them.
        $missing = @(foreach ($f in @('assets\texpacks\xbla\0008.sltx', 'assets\worldassets\xbla\environment.slen',
                                       'assets\worldassets\xbla\background\dam.slwa')) {
            if (-not (Test-Path -LiteralPath (Join-Path $PlayerData $f) -PathType Leaf)) { $f } })
        if ($missing.Count -gt 0) {
            $script:keepRun = $true
            throw "The artwork put in place is missing $($missing -join ', '); earlier artwork, if any, is kept in $(Join-Path $runDir 'previous')."
        }
        $script:promoted = $true
        Note 'XBLA artwork put in place'
        $exitCode = 0
    }
} catch [System.OperationCanceledException] {
    Note $_.Exception.Message
    $exitCode = 3
} catch {
    $status.message = $_.Exception.Message
    Note "failed: $($_.Exception.Message)"
    $exitCode = 1
} finally {
    if ($workerStarted) {
        [SlXblaJob]::Terminate(1)
        $deadline = [DateTime]::UtcNow.AddSeconds(20)
        while ([SlXblaJob]::Active() -gt 0 -and [DateTime]::UtcNow -lt $deadline) { Start-Sleep -Milliseconds 100 }
    }
    Remove-RunFolder
    if ($exitCode -eq 0) {
        $status.state = 'ready'; $status.title = 'XBLA artwork ready'; $status.detail = 'Finishing setup.'
    } elseif ($exitCode -eq 3) {
        $status.state = 'skipped'; $status.title = 'XBLA artwork skipped'; $status.detail = 'Setup continues with Original or Community HD artwork.'
    } else {
        $status.state = 'failed'; $status.title = 'XBLA artwork could not be prepared'; $status.detail = ''
    }
    $status.eta = ''
    $status.elapsed = Format-XblaElapsed $started.Elapsed.TotalSeconds
    Write-Status
    Note "result: $($status.state) (exit $exitCode)"
}
exit $exitCode
