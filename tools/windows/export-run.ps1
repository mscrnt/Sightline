<#
.SYNOPSIS
    Write a shareable, redacted copy of one recorded run as a ZIP.

.DESCRIPTION
    A recorded playthrough is PRIVATE EVIDENCE. Its `env` sidecar holds every
    SL_ variable the launch carried - including absolute paths and whatever
    else happened to be set - and its `log` holds the game's whole standard
    error, which names the folders it read. Measured on one local run: 6
    profile paths in `env`, 20 in `log`. Handing that folder to someone else
    hands over the account name and the layout of the machine.

    This script never modifies, moves or deletes the run folder, and it never
    replaces an archive it finds. It reads a run, stages a redacted copy,
    checks the copy, and writes a new ZIP under a fresh name.

    WHAT IT CHECKS - each of these is enforced and tested, not intended. None
    of them amounts to a promise that an archive is safe to send: the
    redaction covers the patterns listed here, and arbitrary text a build
    writes into a log is not a pattern. The archive says so, and asks the
    person to read it before sending it.

      neutral names      every archive entry is sightline-run/<file>, and the
                         ZIP's own name carries the export time. The run
                         folder's name is never reused and is itself redacted
                         out of the text, because a folder can be named
                         anything - including after its owner.
      key allowlist      `env` keeps ONLY listed keys whose value is a plain
                         scalar. Every other line is dropped entirely, name
                         included: a key name can carry a secret as easily as
                         a value can. The notes report how many went.
      redaction          profile paths, variable-rooted paths, drive-absolute
                         paths, account names and the run's own folder name are
                         replaced throughout the text files. Account names are
                         harvested from the content as well as the environment,
                         because the name in a shared archive is usually not
                         the one on the machine running this script.
      no untrusted names The notes name only files the manifest names. A file
                         the manifest does not know is reported as a COUNT, so
                         a file called after someone cannot travel in a report
                         about it.
      fail closed        after staging, every staged byte is searched for what
                         must not be there. On any hit NO ZIP IS WRITTEN and
                         the file and offset are named. A refusal is never
                         downgraded to a warning.
      no ROM, no assets  refused by extension and by name, before staging, and
                         anything over the size cap or not on the manifest is
                         refused as well.

    DIAGNOSTIC ONLY. The starting save and config are personal and are never
    packaged, and the state stream is never packaged either, so an archive
    from here cannot reproduce a session. There is no switch for it: an
    "exact replay" export would be a promise this cannot keep.

    A run that is still being written is refused rather than half-copied: the
    game holds its `log` and input stream open for the life of the process, so
    a file that cannot be opened exclusively means the session is still going.

.EXAMPLE
    & tools\windows\export-run.ps1 -RunPath "$env:LOCALAPPDATA\sightline\runs\20261210-223816-lvlboot"
#>
[CmdletBinding()]
param(
    [Parameter(Mandatory = $true)][string]$RunPath,
    [string]$OutDir,
    [switch]$Quiet,
    [string]$ResultFile
)

$ErrorActionPreference = 'Stop'

# Exit codes, which are the launcher's half of this contract:
#   0 an archive was written      3 the run is still being written
#   2 refused by the final scan   4 not a run folder
#   5 anything else
$EX_OK = 0; $EX_REFUSED = 2; $EX_ACTIVE = 3; $EX_NOTRUN = 4; $EX_ERROR = 5

$ARCHIVE_PREFIX = 'sightline-run'

function Write-Result {
    param([string]$Line)
    if ($ResultFile) {
        try { [System.IO.File]::WriteAllText($ResultFile, $Line, (New-Object System.Text.UTF8Encoding $false)) }
        catch { }
    }
}
function Say {
    param([string]$Text)
    if (-not $Quiet) { Write-Host $Text }
}
function Stop-With {
    param([int]$Code, [string]$Word, [string]$Text)
    Write-Result $Word
    Say "export-run.ps1: $Text"
    exit $Code
}

# ---------------------------------------------------------------- manifest --
# The authority on what a run folder holds, and the ONLY source of file names
# this script will print. A name that is not here is not packaged: a new file
# arrives with an unknown privacy class, and guessing in favour of inclusion is
# the mistake this script exists to prevent.
#   text     staged through the redactor
#   env      staged through the key allowlist, then the redactor
#   sidecar  staged byte for byte; the replay side reads these as bytes
#   private  personal game data: never packaged
#   never    not packaged, for a reason the notes give
$manifest = @(
    @{ Name = 'env';              Class = 'env' }
    @{ Name = 'log';              Class = 'text' }
    @{ Name = 'events';           Class = 'text' }
    @{ Name = 'crash.txt';        Class = 'text' }
    @{ Name = 'input.spec';       Class = 'text' }
    @{ Name = 'input';            Class = 'sidecar' }
    @{ Name = 'input.vis';        Class = 'sidecar' }
    @{ Name = 'input.ticks';      Class = 'sidecar' }
    @{ Name = 'input.move';       Class = 'sidecar' }
    # Held actions: the same shape of evidence as input.move, and needed with
    # it to replay a recording at all. It holds action state, never free text.
    @{ Name = 'input.act';        Class = 'sidecar' }
    @{ Name = 'input.pointer';    Class = 'sidecar' }
    @{ Name = 'input.wheel';      Class = 'sidecar' }
    @{ Name = 'input.wfill';      Class = 'sidecar' }
    @{ Name = 'start-eeprom.bin'; Class = 'private'; Why = 'personal game save' }
    @{ Name = 'start-config.ini'; Class = 'private'; Why = 'personal settings' }
    # Raw mixer output: game audio, derived from the cartridge.
    @{ Name = 'audio.s16';        Class = 'never'; Why = 'game audio derived from the cartridge' }
    # The pointer-free state stream: large, and of no use to a reader.
    @{ Name = 'state.bin';        Class = 'never'; Why = 'engine state stream, large and not needed to read a run' }
)

# Keys whose VALUE may be exported. Everything here is a scalar a reader needs
# to interpret the run; nothing here is a path. A key missing from this list is
# not a judgement about it - it simply has not been shown to be safe.
$envAllowKeys = @(
    'SL_AUDIO', 'SL_AUDIO_BE', 'SL_AUDIO_STATS', 'SL_AUDIO_PRIME',
    'SL_AUDIO_LAT_CAP', 'SL_AUDIO_DEVICE', 'SL_RUN', 'SL_RUN_TRACE',
    'SL_RNG_SEED', 'SL_BOOT_LEVEL', 'SL_WINDOW', 'SL_WINDOW_SIZE',
    'SL_UNLOCK_ALL_CHEATS', 'SL_UNLOCK_ALL_LEVELS', 'SL_VI_CATCHUP',
    'SL_SKIP_INTRO', 'SL_CHEATS', 'SL_FPS_CAP'
)
# These two fixed key names are printed by the game as diagnostics. Their
# values are paths and remain dropped, redacted and checked as secrets.
$publicDroppedKeys = @('SL_TEXPACK_ROOT', 'SL_WORLDASSET_ROOT')
# A value is exported only if it is also a plain scalar: no separator, no
# drive letter, no percent sign, nothing long enough to hide a path in.
$envValueOk = '^[A-Za-z0-9 ._,+()-]{1,96}$'

# Content that is never packaged whatever the manifest says. Checked by
# extension and by name fragment, so a cartridge copied into a run folder
# under any name the list knows is refused before it is staged.
$bannedExt = @('.z64', '.n64', '.v64', '.rom', '.u1', '.bps', '.ips', '.iso',
               '.wad', '.s16', '.wav', '.mp3', '.ogg', '.flac', '.png', '.dds',
               '.bmp', '.jpg', '.jpeg', '.tga', '.gif', '.obj', '.fbx', '.ttf',
               '.pak', '.zip', '.7z', '.rar')
$bannedNamePart = @('baserom', 'ge007', 'goldeneye', 'cartridge', 'texpack',
                    'worldasset')
$maxFileBytes = 4MB

# ------------------------------------------------------------------ inputs --
if (-not (Test-Path -LiteralPath $RunPath -PathType Container)) {
    Stop-With $EX_NOTRUN 'notrun' "not a run folder: $RunPath"
}
$run = (Resolve-Path -LiteralPath $RunPath).ProviderPath
$runLeaf = Split-Path -Leaf $run

# LINKS, BEFORE ANYTHING IS OPENED. A junction or a symlink makes a name point
# somewhere else, so a linked `log` or `input` would pull unrelated content
# into something this script then calls a shareable copy of one recording -
# and the redactor only knows the patterns a run folder is expected to hold.
# This has to come before the liveness probe below, which opens `log` itself,
# and before the account-name harvest, which reads `env` and `log`.
# The file list gathered here is the one used from then on, so nothing is
# enumerated a second time and judged against a second set of attributes.
if ((Get-Item -LiteralPath $run -Force).Attributes -band [System.IO.FileAttributes]::ReparsePoint) {
    Stop-With $EX_REFUSED 'refused' ('that path is a link (junction or symlink), not a recording folder. ' +
                                     'Export the folder it points at, by its own path. Nothing was read.')
}
# EVERY child, not only the files: a junction standing where a sidecar name
# belongs is a link whatever it resolves to, and the same attribute test
# catches a file symlink. Counted, not named - the name of something nobody
# put on the manifest may itself be private.
$children = @(Get-ChildItem -LiteralPath $run -Force)
$linkedCount = @($children | Where-Object {
    $_.Attributes -band [System.IO.FileAttributes]::ReparsePoint }).Count
if ($linkedCount -gt 0) {
    Stop-With $EX_REFUSED 'refused' ("that recording holds $linkedCount link(s) to content somewhere else. " +
                                     'Nothing was read and nothing was written.')
}
$sourceFiles = @($children | Where-Object { -not $_.PSIsContainer } | Sort-Object Name)
$sourceByName = @{}
foreach ($f in $sourceFiles) { $sourceByName[$f.Name] = $f }

if (-not $sourceByName.ContainsKey('env') -and -not $sourceByName.ContainsKey('log')) {
    Stop-With $EX_NOTRUN 'notrun' 'that folder has neither an env nor a log sidecar, so it is not a recorded run.'
}

# STILL RUNNING? The game holds its log and its input stream open for the life
# of the process, so an exclusive open is the test. A half-copied session would
# be reported as a whole one.
foreach ($live in @('log', 'input')) {
    if (-not $sourceByName.ContainsKey($live)) { continue }
    $p = $sourceByName[$live].FullName
    try {
        $h = [System.IO.File]::Open($p, [System.IO.FileMode]::Open,
                                    [System.IO.FileAccess]::Read,
                                    [System.IO.FileShare]::None)
        $h.Dispose()
    } catch [System.IO.IOException] {
        Stop-With $EX_ACTIVE 'active' 'that recording is still being written. Close Sightline and export it again.'
    }
}

if (-not $OutDir) { $OutDir = (Get-Location).ProviderPath }
New-Item -ItemType Directory -Force -Path $OutDir | Out-Null
$outRoot = (Resolve-Path -LiteralPath $OutDir).ProviderPath

# A FRESH DESTINATION, ALWAYS. An export never replaces an archive: the one
# already there may be the only copy of a session someone is waiting on.
$stamp = (Get-Date).ToString('yyyyMMdd-HHmmss')
$zipPath = Join-Path $outRoot "$ARCHIVE_PREFIX-$stamp.zip"
# The bytes land here first and are renamed into place. It is named so that
# nothing mistakes it for a finished archive: it does not end in .zip, and
# PARTIAL is in the name.
$partialPath = "$zipPath.PARTIAL"
$bump = 0
while ((Test-Path -LiteralPath $zipPath) -or (Test-Path -LiteralPath $partialPath)) {
    $bump++
    if ($bump -gt 99) {
        Stop-With $EX_ERROR 'error' "no free archive name under $outRoot; nothing was written."
    }
    $zipPath = Join-Path $outRoot ('{0}-{1}-{2:d2}.zip' -f $ARCHIVE_PREFIX, $stamp, $bump)
    $partialPath = "$zipPath.PARTIAL"
}

function Remove-Partial {
    # This run's own half-written file, and only that: one file, no -Recurse,
    # the resolved path confirmed to be inside the output folder with the name
    # this run chose, and not a link. If any of that does not hold, or the
    # delete fails, the file STAYS and is reported as a partial - it is never
    # described as an archive that was written.
    if (-not (Test-Path -LiteralPath $partialPath -PathType Leaf)) { return $true }
    try {
        $resolved = (Resolve-Path -LiteralPath $partialPath).ProviderPath
        $root = $outRoot.TrimEnd('\', '/') + '\'
        if ($resolved.StartsWith($root, [StringComparison]::OrdinalIgnoreCase) -and
            (Split-Path -Leaf $resolved) -eq (Split-Path -Leaf $partialPath) -and
            ((Get-Item -LiteralPath $resolved -Force).Attributes -band
             [System.IO.FileAttributes]::ReparsePoint) -eq 0) {
            Remove-Item -LiteralPath $resolved -Force
            return (-not (Test-Path -LiteralPath $resolved))
        }
    } catch { }
    return $false
}

# --------------------------------------------------- what must not get out --
$secretLiterals = New-Object System.Collections.Generic.List[string]

function Read-FileBytes {
    param([string]$Path)
    $b = [System.IO.File]::ReadAllBytes($Path)
    if ($null -eq $b) { $b = New-Object byte[] 0 }
    # Wrapped: returning an empty array unrolls to $null, and an empty run
    # file - crash.txt on a run that did not crash - is the normal case.
    return , $b
}
function Read-FileAscii {
    param([string]$Path)
    return [System.Text.Encoding]::ASCII.GetString((Read-FileBytes $Path))
}

function Add-Secret {
    param([string]$Value, [int]$Min = 3)
    if ($Value -and $Value.Length -ge $Min -and -not $secretLiterals.Contains($Value)) {
        $secretLiterals.Add($Value)
    }
}
$pathVars = @('USERPROFILE', 'LOCALAPPDATA', 'APPDATA', 'TEMP', 'TMP', 'HOME',
              'OneDrive', 'PUBLIC')
$pathLiterals = New-Object System.Collections.Generic.List[string]
foreach ($v in $pathVars) {
    $val = [Environment]::GetEnvironmentVariable($v)
    if ($val -and $val.Length -ge 4 -and -not $pathLiterals.Contains($val)) {
        $pathLiterals.Add($val)
    }
}
foreach ($p in $pathLiterals) { Add-Secret $p 4 }
Add-Secret ([Environment]::GetEnvironmentVariable('USERNAME'))
Add-Secret ([Environment]::GetEnvironmentVariable('COMPUTERNAME'))
Add-Secret (Split-Path -Leaf ([Environment]::GetEnvironmentVariable('USERPROFILE')))
Add-Secret (Split-Path -Parent $run) 4
# The run folder's own name. The game writes its own run path into the log, so
# the leaf would otherwise survive as the tail of a redacted path - and a
# folder can be named after whoever owns it.
Add-Secret $runLeaf 2

# Account names visible in the content: ...\Users\<name>\... in any direction
# and any case. Harvested first, redacted everywhere afterwards - including
# where the name stands on its own, with no path around it.
$accountNames = New-Object System.Collections.Generic.List[string]
$usersRe = '(?i)[a-z]:[\\/]+users[\\/]+([^\\/\s"'':*?<>|]+)'
foreach ($entry in $manifest) {
    if ($entry.Class -notin @('env', 'text')) { continue }
    if (-not $sourceByName.ContainsKey($entry.Name)) { continue }
    # The vetted list only: a file that appeared since, or that is a link, is
    # not read here either.
    $src = $sourceByName[$entry.Name].FullName
    foreach ($m in [regex]::Matches((Read-FileAscii $src), $usersRe)) {
        $nm = $m.Groups[1].Value
        if ($nm.Length -ge 2 -and -not $accountNames.Contains($nm)) { $accountNames.Add($nm) }
    }
}
foreach ($nm in $accountNames) { Add-Secret $nm 2 }

# ----------------------------------------------------------------- staging --
Add-Type -AssemblyName System.IO.Compression
Add-Type -AssemblyName System.IO.Compression.FileSystem
$stageRoot = Join-Path ([System.IO.Path]::GetTempPath()) ("sl-export-" + [System.IO.Path]::GetRandomFileName())
$stage = Join-Path $stageRoot $ARCHIVE_PREFIX
New-Item -ItemType Directory -Path $stage -Force | Out-Null

function Remove-Stage {
    # Only ever this script's own staging folder, and only after the resolved
    # path is confirmed to be it: a recursive delete that trusts a variable is
    # how an unrelated tree gets removed. Nothing else in this script deletes
    # or moves anything, on either the input or the output side.
    if (-not (Test-Path -LiteralPath $stageRoot)) { return }
    $resolved = (Resolve-Path -LiteralPath $stageRoot).ProviderPath
    $tempRoot = [System.IO.Path]::GetTempPath().TrimEnd('\', '/')
    $leaf = Split-Path -Leaf $resolved
    if ($resolved -eq $stageRoot -and $leaf -like 'sl-export-*' -and
        $resolved.StartsWith($tempRoot, [StringComparison]::OrdinalIgnoreCase) -and
        -not ((Get-Item -LiteralPath $resolved -Force).Attributes -band
              [System.IO.FileAttributes]::ReparsePoint)) {
        Remove-Item -Recurse -Force -LiteralPath $resolved
    } else {
        Say 'export-run.ps1: staging folder not removed (path check failed).'
    }
}

function Convert-RunText {
    param([string]$Text)
    $t = $Text
    # Longest literals first, so a profile path is replaced before the account
    # name inside it is.
    foreach ($p in ($pathLiterals | Sort-Object { $_.Length } -Descending)) {
        $t = [regex]::Replace($t, [regex]::Escape($p), '%PROFILE%', 'IgnoreCase')
    }
    # Any remaining ...\Users\<name> form, including other accounts.
    $t = [regex]::Replace($t, $usersRe, '%PROFILE%')
    # A path rooted at a variable - the marker just written, or a
    # %LOCALAPPDATA% form the run wrote itself - keeps the root and the file
    # name. The folders between them are this machine's layout and are not
    # what a reader of a shared archive needs.
    $t = [regex]::Replace($t, '(?i)(%[A-Z_][A-Z0-9_]*%)(?:[\\/]+[^\\/\s"'':*?<>|]+)*[\\/]+([^\\/\s"'':*?<>|]+)',
                          '$1\...\$2')
    # Bare account names, bounded so a short name does not eat real words.
    foreach ($nm in ($accountNames | Sort-Object { $_.Length } -Descending)) {
        $t = [regex]::Replace($t, '(?<![A-Za-z0-9])' + [regex]::Escape($nm) + '(?![A-Za-z0-9])',
                              'ACCOUNT', 'IgnoreCase')
    }
    # The run folder's own name, wherever it appears.
    $t = [regex]::Replace($t, '(?<![A-Za-z0-9])' + [regex]::Escape($runLeaf) + '(?![A-Za-z0-9])',
                          'RUN', 'IgnoreCase')
    # Whatever drive-absolute path is left keeps only its last element: the
    # file name is the diagnostic part, the folders above it are the private
    # part.
    $t = [regex]::Replace($t, '(?i)[a-z]:[\\/]+(?:[^\\/\s"'':*?<>|]+[\\/]+)*([^\\/\s"'':*?<>|]*)',
                          '<path>\$1')
    return $t
}

function Convert-EnvText {
    param([string]$Text)
    $out = New-Object System.Collections.Generic.List[string]
    $kept = 0; $dropped = 0
    foreach ($line in ($Text -split "`r?`n")) {
        if ($line.Trim().Length -eq 0) { continue }
        $i = $line.IndexOf('=')
        $k = ''
        $v = $line
        if ($i -ge 1) { $k = $line.Substring(0, $i); $v = $line.Substring($i + 1) }
        if (($envAllowKeys -contains $k) -and ($v -match $envValueOk)) {
            $out.Add("$k=$v"); $kept++
        } else {
            # DROPPED WHOLE, name included: a key name can carry a secret as
            # easily as a value can. Both halves join the must-not-appear list
            # so neither can reappear through another file.
            $dropped++
            if ($k.Length -ge 6 -and $publicDroppedKeys -cnotcontains $k) { Add-Secret $k 6 }
            if ($v.Length -ge 6) { Add-Secret $v 6 }
        }
    }
    $script:envKept = $kept
    $script:envDropped = $dropped
    return ($out -join "`n") + "`n"
}

$included = New-Object System.Collections.Generic.List[string]
$omittedPrivate = New-Object System.Collections.Generic.List[string]
$refusedNamed = New-Object System.Collections.Generic.List[string]
$refusedAsset = 0
$refusedSize = 0
$skippedUnknown = 0
$script:envKept = 0
$script:envDropped = 0

try {
    $byName = @{}
    foreach ($entry in $manifest) { $byName[$entry.Name] = $entry }

    foreach ($file in $sourceFiles) {
        $name = $file.Name
        $entry = $byName[$name]
        $known = $null -ne $entry
        $ext = [System.IO.Path]::GetExtension($name).ToLowerInvariant()
        $lower = $name.ToLowerInvariant()

        # Refusals first, and they apply to every class. Only a name the
        # manifest knows is ever repeated in the notes; an unknown name is
        # counted, because the name itself may be private.
        $asset = ($bannedExt -contains $ext)
        foreach ($frag in $bannedNamePart) { if ($lower.Contains($frag)) { $asset = $true } }
        if ($asset) {
            if ($known) { $refusedNamed.Add("$name (cartridge or asset content)") } else { $refusedAsset++ }
            continue
        }
        if (-not $known) { $skippedUnknown++; continue }
        if ($entry.Class -eq 'never') { $refusedNamed.Add("$name ($($entry.Why))"); continue }
        if ($file.Length -gt $maxFileBytes) { $refusedSize++; $refusedNamed.Add("$name (over the size cap)"); continue }
        if ($entry.Class -eq 'private') { $omittedPrivate.Add("$name ($($entry.Why))"); continue }

        $dst = Join-Path $stage $name
        switch ($entry.Class) {
            'env' {
                $txt = Convert-RunText (Convert-EnvText (Read-FileAscii $file.FullName))
                [System.IO.File]::WriteAllText($dst, $txt, (New-Object System.Text.ASCIIEncoding))
                $included.Add("$name (allowlisted keys only)")
                break
            }
            'text' {
                $txt = Convert-RunText (Read-FileAscii $file.FullName)
                [System.IO.File]::WriteAllText($dst, $txt, (New-Object System.Text.ASCIIEncoding))
                $included.Add("$name (redacted)")
                break
            }
            default {
                Copy-Item -LiteralPath $file.FullName -Destination $dst
                $included.Add("$name (byte for byte)")
                break
            }
        }
    }

    $notes = New-Object System.Collections.Generic.List[string]
    $notes.Add('Sightline run export - a REDACTED COPY of one recorded run.')
    $notes.Add('')
    $notes.Add('Produced by tools/windows/export-run.ps1. The run folder it was made')
    $notes.Add('from is private evidence: it is NOT sanitized, it was not modified, and')
    $notes.Add('it should not be shared.')
    $notes.Add('')
    $notes.Add('LOOK INSIDE THIS ARCHIVE BEFORE YOU SEND IT. The redaction below removes')
    $notes.Add('the patterns it knows - profile paths, drive-absolute paths, account')
    $notes.Add('names, the run folder name - and the export refuses outright if one of')
    $notes.Add('them survives. It cannot promise that every other thing a build writes')
    $notes.Add('into a log is something you would want to pass on. The text files here')
    $notes.Add('are short and readable: read them, and decide for yourself.')
    $notes.Add('')
    $notes.Add('DIAGNOSTIC ONLY. The starting save and config are personal and are never')
    $notes.Add('packaged, and neither is the engine state stream, so this archive cannot')
    $notes.Add('reproduce the session. There is no option to add them.')
    $notes.Add('')
    $notes.Add("env: $($script:envKept) allowlisted value(s) kept; $($script:envDropped) line(s) dropped whole, key names included.")
    $notes.Add('Text files: profile paths, drive-absolute paths, account names and the')
    $notes.Add('run folder name replaced. Binary sidecars: byte for byte, and searched')
    $notes.Add('for the same literals.')
    $notes.Add('File names below are the recorder''s own. Anything else is counted only.')
    $notes.Add('')
    $notes.Add('included:')
    if ($included.Count -eq 0) { $notes.Add('  (none)') }
    foreach ($x in $included) { $notes.Add("  $x") }
    $notes.Add('omitted, personal:')
    if ($omittedPrivate.Count -eq 0) { $notes.Add('  (none)') }
    foreach ($x in $omittedPrivate) { $notes.Add("  $x") }
    $notes.Add('refused:')
    if ($refusedNamed.Count -eq 0 -and $refusedAsset -eq 0) { $notes.Add('  (none)') }
    foreach ($x in $refusedNamed) { $notes.Add("  $x") }
    if ($refusedAsset -gt 0) { $notes.Add("  $refusedAsset unnamed file(s) refused as cartridge or asset content") }
    $notes.Add("not on the manifest, not packaged: $skippedUnknown file(s)")
    [System.IO.File]::WriteAllText((Join-Path $stage 'EXPORT-NOTES.txt'),
        (($notes -join "`n") + "`n"), (New-Object System.Text.ASCIIEncoding))

    # ------------------------------------------------------- fail closed --
    # Every staged byte, including the byte-for-byte sidecars and these notes.
    # ASCII and UTF-16LE, because a name written by a Windows API is often the
    # latter. On any hit nothing is written.
    $problems = New-Object System.Collections.Generic.List[string]
    $staged = Get-ChildItem -LiteralPath $stage -File -Force | Sort-Object Name
    foreach ($f in $staged) {
        $bytes = Read-FileBytes $f.FullName
        $ascii = [System.Text.Encoding]::ASCII.GetString($bytes)
        $wide = [System.Text.Encoding]::Unicode.GetString($bytes)
        foreach ($lit in $secretLiterals) {
            $at = $ascii.IndexOf($lit, [StringComparison]::OrdinalIgnoreCase)
            if ($at -ge 0) {
                $problems.Add("$($f.Name): a redacted literal survived at byte $at")
                continue
            }
            $at = $wide.IndexOf($lit, [StringComparison]::OrdinalIgnoreCase)
            if ($at -ge 0) {
                $problems.Add("$($f.Name): a redacted literal survived as UTF-16 near byte $(2 * $at)")
            }
        }
        # Drive-absolute paths: none may survive in a text file, and in a
        # binary only a run that really looks like a path counts, so a chance
        # byte pair in a motion stream does not refuse a clean export.
        $entry = $byName[$f.Name]
        $isText = ($f.Name -eq 'EXPORT-NOTES.txt') -or
                  ($entry -and $entry.Class -in @('env', 'text'))
        if ($isText) {
            $m = [regex]::Match($ascii, '(?i)[a-z]:[\\/]')
            if ($m.Success) { $problems.Add("$($f.Name): an absolute path survived at byte $($m.Index)") }
        } else {
            $m = [regex]::Match($ascii, '(?i)[a-z]:[\\/][ -~]{1,200}?[\\/][ -~]{1,64}\.[a-z0-9]{1,8}')
            if ($m.Success) { $problems.Add("$($f.Name): an absolute path is embedded at byte $($m.Index)") }
        }
    }
    if ($problems.Count -gt 0) {
        Write-Result 'refused'
        Say 'export-run.ps1: REFUSING to write an archive. The staged copy still contains:'
        foreach ($p in $problems) { Say "  $p" }
        Say 'Nothing was written. The run folder is unchanged. Report the file and offset above; do not share the raw run folder.'
        exit $EX_REFUSED
    }

    # WRITTEN ENTRY BY ENTRY, with the names spelled here. CreateFromDirectory
    # on this PowerShell's framework writes entry names with BACKSLASHES,
    # which the ZIP format does not allow and some readers reject, so the
    # names are given explicitly with forward slashes. CreateNew also means
    # the destination cannot already exist - the uniqueness check above is
    # enforced by the file system too, not only by the loop.
    # BUILT IN THE STAGING FOLDER, THEN PUT IN PLACE IN TWO STEPS: the bytes
    # are written to a .PARTIAL name in the output folder, flushed and closed,
    # and only then renamed onto the .zip name. A rename is atomic and cannot
    # overwrite, so a name ending in .zip is a complete archive or does not
    # exist. Writing straight into the .zip name would leave a truncated file
    # under it if the copy failed part-way, while the message said nothing was
    # written.
    $count = 0
    $builtZip = Join-Path $stageRoot 'archive.zip'
    try {
        $fs = [System.IO.File]::Open($builtZip, [System.IO.FileMode]::CreateNew,
                                     [System.IO.FileAccess]::Write, [System.IO.FileShare]::None)
        try {
            $za = New-Object System.IO.Compression.ZipArchive(
                $fs, [System.IO.Compression.ZipArchiveMode]::Create, $true)
            try {
                foreach ($f in $staged) {
                    $entry = $za.CreateEntry("$ARCHIVE_PREFIX/$($f.Name)",
                                             [System.IO.Compression.CompressionLevel]::Optimal)
                    $es = $entry.Open()
                    try {
                        $bytes = Read-FileBytes $f.FullName
                        if ($bytes.Length -gt 0) { $es.Write($bytes, 0, $bytes.Length) }
                    } finally { $es.Dispose() }
                }
            } finally { $za.Dispose() }
        } finally { $fs.Dispose() }

        # Neutral, relative names only, checked by reading the archive back
        # rather than assumed from how it was built.
        $zip = [System.IO.Compression.ZipFile]::OpenRead($builtZip)
        try {
            foreach ($e in $zip.Entries) {
                if ($e.FullName -notlike "$ARCHIVE_PREFIX/*" -or $e.FullName -match '\.\.' -or
                    $e.FullName -match '\\' -or $e.FullName -match '^[A-Za-z]:') {
                    throw "archive entry is not a neutral relative name: $($e.FullName)"
                }
            }
            $count = $zip.Entries.Count
        } finally { $zip.Dispose() }

        # CreateNew for the .PARTIAL too: if something took either name
        # between the check above and here, this fails rather than replacing
        # it. Flush(true) pushes the bytes to the device before the rename, so
        # the name that appears is backed by the whole file.
        $want = (Get-Item -LiteralPath $builtZip).Length
        $dest = [System.IO.File]::Open($partialPath, [System.IO.FileMode]::CreateNew,
                                       [System.IO.FileAccess]::Write, [System.IO.FileShare]::None)
        try {
            $src = [System.IO.File]::OpenRead($builtZip)
            try { $src.CopyTo($dest) } finally { $src.Dispose() }
            $dest.Flush($true)
        } finally { $dest.Dispose() }
        $got = (Get-Item -LiteralPath $partialPath).Length
        if ($got -ne $want) { throw "the copy is $got byte(s), not $want" }
        # ATOMIC, AND IT CANNOT OVERWRITE: File.Move throws when the
        # destination exists on this framework, so an archive already under
        # that name is never replaced by this step.
        [System.IO.File]::Move($partialPath, $zipPath)
        if (-not (Test-Path -LiteralPath $zipPath -PathType Leaf)) {
            throw 'the archive is not at its name after the rename'
        }
    }
    catch {
        $why = $_.Exception.Message
        $gone = Remove-Partial
        $tail = if ($gone) {
            'No file was left under the archive name and nothing was half-written.'
        } else {
            "A partial file was left as $(Split-Path -Leaf $partialPath). It is NOT an archive: " +
            'delete it. Nothing was written under the archive name.'
        }
        Stop-With $EX_ERROR 'error' ("the archive could not be written ($why). " +
                                     "The run folder is unchanged and no earlier archive was touched. $tail")
    }

    Write-Result "ok $zipPath"
    Say "export-run.ps1: wrote $zipPath"
    Say ("  $count entry(ies) under $ARCHIVE_PREFIX/, $($included.Count) included, " +
         "$($omittedPrivate.Count) personal omitted, $($refusedNamed.Count + $refusedAsset) refused, " +
         "$skippedUnknown unknown")
    Say '  Diagnostic only: no save, config or state stream, so it cannot replay the session.'
    Say '  The run folder itself is unchanged and is still private.'
    Say '  Look inside before you send it: the redaction covers known patterns, not everything a log may hold.'
    exit $EX_OK
}
finally { Remove-Stage }
