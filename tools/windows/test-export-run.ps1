<#
.SYNOPSIS
    Canary tests for export-run.ps1: nothing private may reach the archive.

.DESCRIPTION
    Builds synthetic run folders in which every private-looking value is one
    this script invented - an account name, several path spellings of it, a
    secret environment value, a secret environment KEY NAME, a run folder named
    after the account, an unknown file named after the account - and then
    proves none of them is in the ZIP: not in a file, not in an entry name, not
    in the notes, not in the archive's own name. Synthetic, because a test that
    looks for the real account name can only run on one machine and cannot
    print what it found.

    The cases:

      default        the archive carries the diagnostics under a neutral
                     prefix, omits the personal save and config, refuses
                     cartridge and asset content, counts rather than names
                     anything the manifest does not know, and contains none of
                     the canary values.
      named run      a run folder named after the account exports cleanly and
                     the folder's name appears nowhere.
      no overwrite   a second export writes a second archive; the first is
                     still there, byte for byte.
      still running  a run whose log is held open is refused: exit 3, no
                     archive.
      leftover       a canary name planted inside a BYTE-FOR-BYTE sidecar,
                     which is never rewritten, must make the exporter fail
                     closed: no archive at all.
      action sidecar a run recorded before input.act existed exports exactly as
                     it did; a run that has one carries it byte for byte and
                     changes nothing else; and a canary planted inside it still
                     fails the export closed.

    Also asserted: the source run folder is byte-identical afterwards. The
    exporter reads private evidence and must never write to it.

    Writes only inside its own timestamped folder under build\export-test, and
    never deletes a previous run.
#>
[CmdletBinding()]
param()

$ErrorActionPreference = 'Stop'
$repo = Split-Path -Parent (Split-Path -Parent $PSScriptRoot)
$tool = Join-Path $PSScriptRoot 'export-run.ps1'
if (-not (Test-Path -LiteralPath $tool)) { throw "missing $tool" }

$root = Join-Path $repo 'build\export-test'
New-Item -ItemType Directory -Force -Path $root | Out-Null
$stamp = (Get-Date).ToString('yyyyMMdd-HHmmss')
$scratch = Join-Path $root $stamp
$bump = 0
while (Test-Path -LiteralPath $scratch) {
    $bump++
    if ($bump -gt 99) { throw 'test-export-run.ps1: no free run directory.' }
    $scratch = Join-Path $root ('{0}-{1:d2}' -f $stamp, $bump)
}
New-Item -ItemType Directory -Path $scratch | Out-Null

Add-Type -AssemblyName System.IO.Compression.FileSystem

# ---------------------------------------------------------------- canaries --
# Every private-looking value below is invented here. None of it is read out of
# the environment, so a failure names a literal this file owns.
$acct = 'CanaryUser7'
$redactionCanary = 'canary-sekrit-2f8d1c-token'
$secretKey = 'SL_CANARYKEY_9b2f'
$profileWin = 'C:' + '\Users\' + $acct
$profileSlash = 'c:' + '/users/' + $acct.ToLowerInvariant()
$profileUpper = 'C:' + '\USERS\' + $acct.ToUpperInvariant()
$unknownName = "notes-$acct.txt"
# Markers planted INSIDE the files that must never be packaged, so the test
# proves their content is absent rather than only their names.
$romMark = 'ROMCANARY-5e2b'
$audioMark = 'AUDIOCANARY-77c4'
$stateMark = 'STATECANARY-91df'
$blobMark = 'BLOBCANARY-3a6e'
$saveMark = 'SAVECANARY-4c17'
$forbidden = @(
    $acct, $redactionCanary, $secretKey, $unknownName,
    $profileWin, $profileSlash, $profileUpper,
    'example.invalid', $romMark, $audioMark, $stateMark, $blobMark, $saveMark
)

$fails = 0
$checks = 0
function Confirm-Case {
    param([string]$What, [bool]$Ok, [string]$Detail = '')
    $script:checks++
    if ($Ok) { Write-Host ("  {0,-62} ok    {1}" -f $What, $Detail) }
    else { $script:fails++; Write-Host ("  {0,-62} FAIL  {1}" -f $What, $Detail) }
}

function New-Blob {
    param([string]$Path, [int]$Length, [int]$Seed)
    $b = New-Object byte[] $Length
    for ($i = 0; $i -lt $Length; $i++) { $b[$i] = [byte](($i * 37 + $Seed * 11) % 256) }
    [System.IO.File]::WriteAllBytes($Path, $b)
}
function New-MarkedBlob {
    param([string]$Path, [int]$Length, [int]$Seed, [string]$Mark)
    New-Blob $Path $Length $Seed
    $b = [System.IO.File]::ReadAllBytes($Path)
    $m = [System.Text.Encoding]::ASCII.GetBytes($Mark)
    [Array]::Copy($m, 0, $b, 8, $m.Length)
    [System.IO.File]::WriteAllBytes($Path, $b)
}
# A held-action sidecar with the recorder's real shape: the "SLAC" magic, the
# 40-byte record size and the version, then one record per retrace with an
# action held. Shaped rather than opaque so the fixture is the same kind of
# file the game writes - a stand-in blob would still pass an exporter that
# treats the name as text.
function New-ActSidecar {
    param([string]$Path, [int]$Records = 120)
    $out = New-Object System.Collections.Generic.List[byte]
    $out.AddRange([byte[]]@(0x53, 0x4C, 0x41, 0x43, 0, 0, 0, 40, 0, 0, 0, 1))
    for ($r = 0; $r -lt $Records; $r++) {
        $rec = New-Object byte[] 40
        $rec[0] = 1      # flags: the record is active
        $rec[7] = 0x80   # held: one action down for the whole stream
        $out.AddRange($rec)
    }
    [System.IO.File]::WriteAllBytes($Path, $out.ToArray())
}
function New-Text {
    param([string]$Path, [string[]]$Lines)
    [System.IO.File]::WriteAllText($Path, (($Lines -join "`n") + "`n"),
                                   (New-Object System.Text.ASCIIEncoding))
}

# One synthetic run folder, with every file class the manifest knows plus the
# ones that must never be packaged and one it has never heard of.
function New-CanaryRun {
    param([string]$Dir)
    New-Item -ItemType Directory -Force -Path $Dir | Out-Null
    New-Text (Join-Path $Dir 'env') @(
        'SL_AUDIO=1'
        'SL_AUDIO_STATS=1'
        'SL_RNG_SEED=0x5f3759df'
        'SL_WINDOW_SIZE=1920x1080'
        'SL_UNLOCK_ALL_LEVELS=1'
        "SL_ROM=$profileWin\Games\Sightline\baserom.u.z64"
        "SL_RUN_DIR=$profileSlash/AppData/Local/sightline/runs"
        'SL_EEPROM_RW=%LOCALAPPDATA%\sightline\save\eeprom.bin'
        "SL_TRACE_OUT=$profileUpper\AppData\Local\sightline\runs\x\state.bin"
        "SL_SECRET_TOKEN=$redactionCanary"
        "SL_WEBHOOK=https://example.invalid/hook/$redactionCanary"
        "$secretKey=1"
    )
    New-Text (Join-Path $Dir 'log') @(
        "sightline: this run -> $profileWin\AppData\Local\sightline\runs\$(Split-Path -Leaf $Dir)"
        "sightline audio: module hint $profileWin\AppData\Local\sightline\SDL2.dll size 2412441"
        'sightline audio: driver "wasapi", 2 output device(s)'
        "opened $profileSlash/documents/notes.ini"
        "player $acct pressed start"
        "asset root $profileUpper\AppData\Local\sightline\assets\texpacks"
        'D:\Projects\elsewhere\src\file.c:12: note'
        'AUDIOLAT wall=  1.00s queued=4096 B = 0.046s empty_at_submit=0 sampled=30'
        # Captured from the bounded hidden-GL slow-frame probe (r038). These
        # numeric diagnostics must survive the shareable-run redactor.
        'SLOWFRAME record=613 audio_ord=305 mono_s=1513102.408858 wall_ms=29.836 a_ms=29.639 b_ms=29.244 walk_ms=28.313 c_ms=0.197 d_ms=0.000 vi_ms=0.006 audio_ms=0.000 boundary_ms=0.000 uploads=13'
        'SLOWFRAMESUM threshold_ms=15.000 emitted=5 suppressed=0 cap=64 max_ms=289.912 max_record=2'
        # THE EXCURSION RECORD, COPIED VERBATIM from what the shipped emitter
        # wrote in a fixture run - not retyped from the format string. A
        # hand-written approximation of a log line has twice let a reader's
        # pattern pass against text no build produces, so these two are the
        # real bytes. They are the widest lines the emitter can write, and the
        # case below asserts both survive redaction whole and that neither
        # carries a path.
        ('AUDIOEV #1 kind=gap from_wall=133.457 to_wall=143.426 span=9.968 ' +
         'from_ord=4001 to_ord=4300 submits=276 q_pre_min=0B=0.0000s ' +
         'q_pre_max=4080B=0.0463s q_post_min=2940B=0.0333s ' +
         'q_post_max=7024B=0.0796s gap_max=0.1727s gap_max_ord=4001 ' +
         'gap_max_wall=133.457 gap_mean=0.0338s blk_min=0.0333s ' +
         'blk_max=0.0333s ppm_min=+16.9 ppm_max=+1500.0 n_empty=2 n_low=274 ' +
         'n_deep=0 n_gap=1 n_qfail=0 n_sat=272 n_floor=0 open=0 continued=1')
        ('AUDIOEVSUM on=1 submits=11995 observed=11994 episodes=6 emitted=6 ' +
         'suppressed=0 cap=256 span=10.0s trig_empty=2 trig_low=552 ' +
         'trig_deep=0 trig_gap=1 trig_qfail=0 trig_sat=2255 trig_floor=0 ' +
         'gap_worst=0.1727s gap_worst_ord=4001 gap_worst_wall=133.457 ' +
         'q_lowest=0B=0.0000s q_lowest_ord=4001 q_lowest_wall=133.457 ' +
         'q_highest=14220B=0.1612s q_highest_ord=40 q_highest_wall=1.267 ' +
         'thr_low=4096B thr_deep=18432B=0.2090s thr_gap=per-block ' +
         'clock=seam bytes=2506')
        # THE DRAIN ATTRIBUTION AND THE POST-GAP HOLD, the same way and for the
        # same reason: these are the bytes the shipped emitters wrote in fixture
        # arms, not text retyped from the format strings. The AUDIODRAIN line is
        # the one the arm above emitted, so the two agree on ord 4001, wall
        # 133.457 and the 0.1727 s gap; the HOSTGAPHOLD line is taken from the
        # arm where the hold actually FIRED, because the off-by-default line
        # carries no numbers for a redactor to damage. Both end in free text
        # inside why="", which is the only part of either line that is not a
        # number or a fixed key - so it is the part the privacy case below has
        # to examine rather than assume.
        ('AUDIODRAIN observed=11994 drains=35985 span=35979 window=399.960s ' +
         'per_submit=3.00 svc_mean=0.0111s svc_max=0.0576s svc_max_ord=4001 ' +
         'svc_max_wall=133.457 svc_max_gap=0.1727s svc_max_drains=3 ' +
         'svc_ratio=5.2 gap_worst=0.1727s gap_worst_ord=4001 ' +
         'gap_worst_drains=3')
        ('HOSTGAPHOLD on=1 ceiling=1.0000s min_gap=0.0000s holds=1 ' +
         'held_submits=3 held_s=0.1000 longest_s=0.1000 ceiling_hits=0 ' +
         'floor_skips=0 still_held=0 lines=2 lines_dropped=0 ' +
         'why="the reserve is back"')
        # THE PER-WINDOW TRANSPORT RECORD, staged the same way and for the same
        # reason: these are the bytes the shipped emitter wrote in the fixture's
        # commanded device-pause arm, not text retyped from the format string.
        # The window line is the one the pause fell in, so its attrib=drain and
        # its nodrain_max=56 are a real verdict on a real arm rather than
        # plausible-looking numbers - which matters here because the case below
        # asserts the redactor left each field alone, and a field no build
        # produces cannot establish that.
        ('AUDIOWIN #14 from_wall=130.018 to_wall=140.019 span=10.001 ' +
         'from_ord=3903 to_ord=4202 submits=300 prod=10.0014s ' +
         'prod_rate=1.00000 cons=8.1281s cons_rate=0.81270 fed_s=10.0014s ' +
         'fed_runs=1 cons_fed_rate=0.81270 corr=-0.0063s ' +
         'dq=+1.8670s q_from=0.1277s q_to=1.9947s q_min=0.0929s q_max=2.0383s ' +
         'gap_mean=0.0333s gap_p50=0.0333s gap_p90=0.0333s gap_p99=0.0333s ' +
         'gap_max=0.0333s gaps=300 gaps_over=0 nodrain_max=56 ' +
         'nodrain_s=1.8669s nodrain_exp=2 drains=897 svc_mean=0.0111s ' +
         'ppm_min=-1500.0 ppm_max=+94.6 n_floor=0 tol_prod=0.00333 ' +
         'tol_cons=0.00464 attrib=drain open=0')
        ('AUDIOWINSUM on=1 windows=40 emitted=40 suppressed=0 cap=256 ' +
         'win_s=10.0 observed=11998 run_span=399.954s run_prod=399.9544s ' +
         'run_prod_rate=1.000000 run_cons=398.0906s run_cons_rate=0.995340 ' +
         'run_corr=-0.3026s run_dq=+1.5612s run_fed_s=399.954s ' +
         'run_fed_runs=1 run_cons_fed=398.0906s run_cons_fed_rate=0.995340 ' +
         'run_q_min=0.0004s tol_prod=0.000083 ' +
         'tol_cons=0.000116 n_neither=39 n_producer=0 n_drain=1 n_both=0 ' +
         'n_unmeasured=0 nodrain_max=56 nodrain_s=1.8669s nodrain_ord=4056 ' +
         'nodrain_wall=135.152 clock=seam bytes=22522')
    )
    New-Text (Join-Path $Dir 'events') @('# record  event', '     120  level-restart (timer 9 -> 0)')
    New-Text (Join-Path $Dir 'input.spec') @('w=1920 h=1080 vi=1.00')
    [System.IO.File]::WriteAllBytes((Join-Path $Dir 'crash.txt'), (New-Object byte[] 0))
    $i = 1
    foreach ($n in @('input', 'input.vis', 'input.ticks', 'input.move',
                     'input.pointer', 'input.wheel', 'input.wfill')) {
        New-Blob (Join-Path $Dir $n) (512 * $i) $i
        $i++
    }
    New-MarkedBlob (Join-Path $Dir 'start-eeprom.bin') 2048 9 $saveMark   # personal: never
    New-Text (Join-Path $Dir 'start-config.ini') @(
        '[rom]', "path=$profileWin\Games\Sightline\baserom.u.z64", 'volume=7')
    New-MarkedBlob (Join-Path $Dir 'audio.s16') 4096 3 $audioMark   # game audio: never
    New-MarkedBlob (Join-Path $Dir 'baserom.u.z64') 64 4 $romMark   # cartridge: never
    New-MarkedBlob (Join-Path $Dir 'state.bin') 128 5 $stateMark    # engine state: never
    New-MarkedBlob (Join-Path $Dir $unknownName) 64 6 $blobMark     # unknown NAME and content
}

function Get-TreeHash {
    param([string]$Dir)
    $acc = New-Object System.Collections.Generic.List[string]
    foreach ($f in (Get-ChildItem -LiteralPath $Dir -File -Force | Sort-Object Name)) {
        $acc.Add("$($f.Name) $($f.Length) $((Get-FileHash -Algorithm SHA256 -LiteralPath $f.FullName).Hash)")
    }
    return ($acc -join "`n")
}

function Invoke-Export {
    param([string]$Name, [string]$RunDir, [string]$OutOverride)
    $caseDir = Join-Path $scratch $Name
    New-Item -ItemType Directory -Force -Path $caseDir | Out-Null
    $out = $OutOverride
    if (-not $out) { $out = Join-Path $caseDir 'out' }
    New-Item -ItemType Directory -Force -Path $out | Out-Null
    $logFile = Join-Path $caseDir 'tool.txt'
    $resultFile = Join-Path $caseDir 'result.txt'
    $argList = @('-NoProfile', '-ExecutionPolicy', 'Bypass', '-File', $tool,
                 '-RunPath', $RunDir, '-OutDir', $out, '-ResultFile', $resultFile)
    $p = Start-Process -FilePath 'powershell.exe' -ArgumentList $argList -NoNewWindow `
                       -PassThru -RedirectStandardOutput $logFile `
                       -RedirectStandardError (Join-Path $caseDir 'tool.err.txt')
    $null = $p.Handle
    $p.WaitForExit()
    $text = (Get-Content -Raw -LiteralPath $logFile) + "`n" +
            (Get-Content -Raw -LiteralPath (Join-Path $caseDir 'tool.err.txt'))
    $result = ''
    if (Test-Path -LiteralPath $resultFile) { $result = (Get-Content -Raw -LiteralPath $resultFile) }
    $zips = @(Get-ChildItem -LiteralPath $out -Filter *.zip -File | Sort-Object Name)
    $extract = $null
    if ($zips.Count -gt 0) {
        $extract = Join-Path $caseDir 'extracted'
        if (Test-Path -LiteralPath $extract) { $extract = Join-Path $caseDir ('extracted-' + $zips.Count) }
        [System.IO.Compression.ZipFile]::ExtractToDirectory($zips[-1].FullName, $extract)
    }
    [pscustomobject]@{
        Name = $Name; Exit = $p.ExitCode; Text = $text; Result = $result
        Zip = if ($zips.Count -gt 0) { $zips[-1] } else { $null }
        Zips = $zips; Out = $out; Extract = $extract; CaseDir = $caseDir
    }
}

# Searches every byte of every extracted file, every archive entry name and the
# archive's own file name for a literal this test invented.
function Find-Forbidden {
    param([string]$ZipFile, [string]$ExtractDir)
    $hits = New-Object System.Collections.Generic.List[string]
    foreach ($lit in $forbidden) {
        if ((Split-Path -Leaf $ZipFile).IndexOf($lit, [StringComparison]::OrdinalIgnoreCase) -ge 0) {
            $hits.Add("archive file name")
        }
    }
    $zip = [System.IO.Compression.ZipFile]::OpenRead($ZipFile)
    try {
        foreach ($e in $zip.Entries) {
            foreach ($lit in $forbidden) {
                if ($e.FullName.IndexOf($lit, [StringComparison]::OrdinalIgnoreCase) -ge 0) {
                    $hits.Add("entry name: $($e.FullName)")
                }
            }
            if ($e.FullName -notlike 'sightline-run/*' -or $e.FullName -match '\.\.') {
                $hits.Add("entry name is not a neutral relative name: $($e.FullName)")
            }
        }
    } finally { $zip.Dispose() }
    foreach ($f in (Get-ChildItem -LiteralPath $ExtractDir -File -Recurse -Force)) {
        $bytes = [System.IO.File]::ReadAllBytes($f.FullName)
        $ascii = [System.Text.Encoding]::ASCII.GetString($bytes)
        $wide = [System.Text.Encoding]::Unicode.GetString($bytes)
        foreach ($lit in $forbidden) {
            if ($ascii.IndexOf($lit, [StringComparison]::OrdinalIgnoreCase) -ge 0) { $hits.Add("$($f.Name): ascii") }
            if ($wide.IndexOf($lit, [StringComparison]::OrdinalIgnoreCase) -ge 0) { $hits.Add("$($f.Name): utf-16") }
        }
    }
    return $hits
}

Write-Host "export-run canary tests ($stamp)"

# The game logs these fixed configuration KEY names. Their path VALUES must
# still be omitted and treated as secrets; naming a key cannot block a safe
# export of an otherwise ordinary run.
$runPathKeys = Join-Path $scratch '20261210-115900-lvlboot'
New-CanaryRun $runPathKeys
$privateTexRoot = "$profileWin\Games\Sightline\assets\texpacks"
$privateWorldRoot = "$profileWin\Games\Sightline\assets\worldassets"
Add-Content -LiteralPath (Join-Path $runPathKeys 'env') -Value @(
    "SL_TEXPACK_ROOT=$privateTexRoot"
    "SL_WORLDASSET_ROOT=$privateWorldRoot"
)
Add-Content -LiteralPath (Join-Path $runPathKeys 'log') -Value @(
    "SL_TEXPACK_ROOT=$privateTexRoot"
    "SL_WORLDASSET_ROOT=$privateWorldRoot"
)
$pathKeys = Invoke-Export -Name 'path-keys' -RunDir $runPathKeys
Confirm-Case 'logged standard path keys do not block a safe export' `
    ($pathKeys.Exit -eq 0 -and $null -ne $pathKeys.Zip) "exit=$($pathKeys.Exit)"
if ($pathKeys.Zip) {
    $pathKeyEnv = Get-Content -Raw -LiteralPath (Join-Path $pathKeys.Extract 'sightline-run\env')
    $pathKeyLog = Get-Content -Raw -LiteralPath (Join-Path $pathKeys.Extract 'sightline-run\log')
    Confirm-Case 'path values and private account remain absent' `
        (($pathKeyEnv -notmatch 'SL_TEXPACK_ROOT|SL_WORLDASSET_ROOT') -and
         ($pathKeyLog -match 'SL_TEXPACK_ROOT|SL_WORLDASSET_ROOT') -and
         ($pathKeyLog -notmatch [regex]::Escape($privateTexRoot)) -and
         ($pathKeyLog -notmatch [regex]::Escape($privateWorldRoot)) -and
         ((Find-Forbidden $pathKeys.Zip.FullName $pathKeys.Extract).Count -eq 0)) ''
}

# ------------------------------------------------------------ the default --
$runA = Join-Path $scratch '20261210-120000-lvldam'
New-CanaryRun $runA
$beforeA = Get-TreeHash $runA
$a = Invoke-Export -Name 'default' -RunDir $runA

Confirm-Case 'default export exits 0' ($a.Exit -eq 0) "exit=$($a.Exit)"
Confirm-Case 'an archive was written' ($null -ne $a.Zip) "$(if ($a.Zip) { $a.Zip.Name } else { '(none)' })"
Confirm-Case 'the result file reports the archive path' `
    ($a.Result -match '^ok .+\.zip') ''
Confirm-Case 'the source run folder is byte-identical afterwards' `
    ((Get-TreeHash $runA) -eq $beforeA) ''

if ($a.Zip) {
    $hits = Find-Forbidden $a.Zip.FullName $a.Extract
    Confirm-Case 'no canary value in the archive, its entries or its name' `
        ($hits.Count -eq 0) ($hits -join '; ')
    Confirm-Case 'the archive name carries no run id' `
        ($a.Zip.Name -match '^sightline-run-\d{8}-\d{6}(-\d\d)?\.zip$') $a.Zip.Name
    $inner = Join-Path $a.Extract 'sightline-run'
    Confirm-Case 'entries live under the neutral prefix' `
        ((Test-Path -LiteralPath $inner) -and
         ((Get-ChildItem -LiteralPath $a.Extract -File -Force).Count -eq 0)) ''
    $names = (Get-ChildItem -LiteralPath $inner -File -Force | Sort-Object Name).Name
    Confirm-Case 'cartridge, game audio and state stream are absent' `
        (($names -notcontains 'baserom.u.z64') -and ($names -notcontains 'audio.s16') -and
         ($names -notcontains 'state.bin')) ''
    Confirm-Case 'the save and config are absent, with no switch to add them' `
        (($names -notcontains 'start-eeprom.bin') -and ($names -notcontains 'start-config.ini') -and
         ((Get-Content -Raw -LiteralPath $tool) -notmatch 'IncludeSaveAndConfig')) ''
    Confirm-Case 'the unknown file was not packaged' ($names -notcontains $unknownName) ''
    Confirm-Case 'the diagnostics are present' `
        (($names -contains 'env') -and ($names -contains 'log') -and
         ($names -contains 'events') -and ($names -contains 'EXPORT-NOTES.txt')) ''
    $envTxt = Get-Content -Raw -LiteralPath (Join-Path $inner 'env')
    Confirm-Case 'allowlisted env values survive' `
        (($envTxt -match 'SL_AUDIO=1') -and ($envTxt -match 'SL_RNG_SEED=0x5f3759df') -and
         ($envTxt -match 'SL_WINDOW_SIZE=1920x1080')) ''
    Confirm-Case 'every other env line is dropped whole, key name included' `
        (($envTxt -notmatch 'SL_SECRET_TOKEN') -and ($envTxt -notmatch 'SL_ROM') -and
         ($envTxt -notmatch 'SL_WEBHOOK') -and ($envTxt -notmatch 'SL_TRACE_OUT') -and
         ($envTxt -notmatch 'CANARYKEY')) ''
    Confirm-Case 'env holds only the allowlisted lines' `
        (((Get-Content -LiteralPath (Join-Path $inner 'env')).Count) -eq 5) ''
    $notes = Get-Content -Raw -LiteralPath (Join-Path $inner 'EXPORT-NOTES.txt')
    Confirm-Case 'the archive says diagnostic only' ($notes -match 'DIAGNOSTIC ONLY') ''
    Confirm-Case 'the archive never calls the raw run sanitized' `
        (($notes -match 'NOT sanitized') -and ($notes -notmatch 'raw run folder is sanitized')) ''
    Confirm-Case 'the notes count the unknown file instead of naming it' `
        (($notes -match 'not on the manifest, not packaged: 1 file') -and
         ($notes -notmatch [regex]::Escape($unknownName))) ''
    Confirm-Case 'the notes name only recorder files for what was refused' `
        (($notes -match 'audio\.s16') -and ($notes -match 'state\.bin') -and
         ($notes -notmatch 'baserom') -and
         ($notes -match '1 unnamed file\(s\) refused as cartridge or asset content')) ''
    Confirm-Case 'the notes report how many env lines went' `
        ($notes -match 'env: 5 allowlisted value\(s\) kept; 7 line\(s\) dropped whole') ''
    $same = $true
    foreach ($n in @('input', 'input.vis', 'input.pointer', 'input.wheel')) {
        $h1 = (Get-FileHash -Algorithm SHA256 -LiteralPath (Join-Path $runA $n)).Hash
        $h2 = (Get-FileHash -Algorithm SHA256 -LiteralPath (Join-Path $inner $n)).Hash
        if ($h1 -ne $h2) { $same = $false }
    }
    Confirm-Case 'binary sidecars are byte for byte' $same ''
    $logTxt = Get-Content -Raw -LiteralPath (Join-Path $inner 'log')
    Confirm-Case 'the log keeps its diagnostic content' `
        (($logTxt -match 'module hint') -and ($logTxt -match 'SDL2\.dll') -and
         ($logTxt -match 'AUDIOLAT') -and ($logTxt -match 'wasapi')) ''
    Confirm-Case 'no drive-absolute path survives in the log' `
        ($logTxt -notmatch '(?i)[a-z]:[\\/]') ''
    Confirm-Case 'the run folder name is redacted out of the log' `
        ($logTxt -notmatch '20261210-120000-lvldam') ''
    # THE EXCURSION RECORD SURVIVES THE REDACTOR WHOLE. It carries numbers and
    # fixed words and no path, so nothing in it should be rewritten - and a
    # redactor that truncated or substituted inside it would silently destroy
    # the evidence the lines exist to carry. Asserted field by field on the
    # staged copy, against the verbatim bytes the emitter wrote, rather than by
    # matching the word AUDIOEV.
    $evStaged = @([regex]::Matches($logTxt, '(?m)^AUDIOEV #\d+ [^\r\n]*') |
                  ForEach-Object { $_.Value })
    $evSumStaged = [regex]::Match($logTxt, '(?m)^AUDIOEVSUM [^\r\n]*').Value
    Confirm-Case 'the excursion episode line survives redaction unchanged' `
        ($evStaged.Count -eq 1 -and
         $evStaged[0] -match 'kind=gap' -and
         $evStaged[0] -match 'from_ord=4001 to_ord=4300 submits=276' -and
         $evStaged[0] -match 'gap_max=0\.1727s gap_max_ord=4001 gap_max_wall=133\.457' -and
         $evStaged[0] -match 'n_empty=2 n_low=274 n_deep=0 n_gap=1' -and
         $evStaged[0] -match 'open=0 continued=1$') `
        "$($evStaged.Count) line(s), $($evStaged[0].Length) B"
    Confirm-Case 'the excursion summary line survives redaction unchanged' `
        ($evSumStaged -match 'observed=11994 episodes=6 emitted=6 suppressed=0 cap=256' -and
         $evSumStaged -match 'trig_empty=2 trig_low=552 trig_deep=0 trig_gap=1' -and
         $evSumStaged -match 'thr_low=4096B thr_deep=18432B=0\.2090s' -and
         $evSumStaged -match 'clock=seam bytes=2506$') `
        "$($evSumStaged.Length) B"
    # ...and it introduced no new private surface: the only reason the two
    # lines above can survive untouched is that they contain nothing the
    # redactor is looking for.
    #
    # THE TWO LINES ARE REQUIRED TO BE PRESENT FIRST, and the detail names what
    # was examined. A set of -notmatch clauses over a line that was never found
    # is a conjunction of truths about nothing: with $evStaged empty, every
    # clause below holds and the case passes having measured no bytes at all.
    # That is the "a zero that meant nothing measured" failure this round
    # already hit once in its own comparison script.
    $evPrivLines = @(@($evStaged) + @($evSumStaged) | Where-Object { $_ })
    $evPrivBad = @($evPrivLines | Where-Object {
        $_ -match '(?i)[a-z]:[\\/]' -or $_ -match '%' -or
        $_ -match '(?i)ACCOUNT' -or $_ -match '(?i)\bRUN\b' })
    Confirm-Case 'the excursion lines carry no path, name or variable root' `
        ($evPrivLines.Count -eq 2 -and $evPrivBad.Count -eq 0) `
        ("$($evPrivLines.Count) of 2 line(s) examined, " +
         "$([int](($evPrivLines | Measure-Object -Property Length -Sum).Sum)) B, " +
         "$($evPrivBad.Count) carrying a path, '%', ACCOUNT or RUN")
    # THE DRAIN ATTRIBUTION AND THE POST-GAP HOLD, held to the same two
    # obligations as the record above: survive the redactor field for field, and
    # introduce no private surface. They are separate cases because they are
    # separate emitters - a reader that lumped them together would pass on a
    # redactor that destroyed one of them.
    $drStaged = [regex]::Match($logTxt, '(?m)^AUDIODRAIN [^\r\n]*').Value
    $hdStaged = [regex]::Match($logTxt, '(?m)^HOSTGAPHOLD [^\r\n]*').Value
    Confirm-Case 'the drain attribution line survives redaction unchanged' `
        ($drStaged -match 'observed=11994 drains=35985 span=35979 window=399\.960s' -and
         $drStaged -match 'per_submit=3\.00 svc_mean=0\.0111s svc_max=0\.0576s' -and
         $drStaged -match 'svc_max_ord=4001 svc_max_wall=133\.457 svc_max_gap=0\.1727s' -and
         $drStaged -match 'svc_max_drains=3 svc_ratio=5\.2' -and
         $drStaged -match 'gap_worst=0\.1727s gap_worst_ord=4001 gap_worst_drains=3$') `
        "$($drStaged.Length) B"
    Confirm-Case 'the post-gap hold line survives redaction unchanged' `
        ($hdStaged -match 'on=1 ceiling=1\.0000s min_gap=0\.0000s holds=1 held_submits=3' -and
         $hdStaged -match 'held_s=0\.1000 longest_s=0\.1000 ceiling_hits=0' -and
         $hdStaged -match 'floor_skips=0 still_held=0 lines=2 lines_dropped=0' -and
         $hdStaged -match 'why="the reserve is back"$') `
        "$($hdStaged.Length) B"
    # AND NO NEW PRIVATE SURFACE. Both lines are required present first, for the
    # reason given above: with neither found, every -notmatch clause below holds
    # over nothing and the case would pass having examined no bytes. The free
    # text inside why="" is included in what is examined, since that is the only
    # part of either line that is not a number or a fixed key.
    $dhPrivLines = @(@($drStaged) + @($hdStaged) | Where-Object { $_ })
    $dhPrivBad = @($dhPrivLines | Where-Object {
        $_ -match '(?i)[a-z]:[\\/]' -or $_ -match '%' -or
        $_ -match '(?i)ACCOUNT' -or $_ -match '(?i)\bRUN\b' })
    Confirm-Case 'the drain and hold lines carry no path, name or variable root' `
        ($dhPrivLines.Count -eq 2 -and $dhPrivBad.Count -eq 0) `
        ("$($dhPrivLines.Count) of 2 line(s) examined, " +
         "$([int](($dhPrivLines | Measure-Object -Property Length -Sum).Sum)) B, " +
         "$($dhPrivBad.Count) carrying a path, '%', ACCOUNT or RUN")
    # THE PER-WINDOW TRANSPORT RECORD, held to the same two obligations as the
    # three emitters above and as a separate pair of cases for the same reason:
    # a reader that lumped them together would pass on a redactor that destroyed
    # one of them. The attribution field is examined by name, because it is the
    # one field on either line that is a WORD and not a number - so it is the
    # one a path-shaped redaction could plausibly rewrite.
    $wnStaged = [regex]::Match($logTxt, '(?m)^AUDIOWIN #\d+ [^\r\n]*').Value
    $wnSumStaged = [regex]::Match($logTxt, '(?m)^AUDIOWINSUM [^\r\n]*').Value
    Confirm-Case 'the per-window record line survives redaction unchanged' `
        ($wnStaged -match 'from_ord=3903 to_ord=4202 submits=300' -and
         $wnStaged -match 'prod=10\.0014s prod_rate=1\.00000 cons=8\.1281s cons_rate=0\.81270' -and
         $wnStaged -match 'fed_s=10\.0014s fed_runs=1 cons_fed_rate=0\.81270' -and
         $wnStaged -match 'q_min=0\.0929s q_max=2\.0383s' -and
         $wnStaged -match 'gap_p50=0\.0333s gap_p90=0\.0333s gap_p99=0\.0333s' -and
         $wnStaged -match 'nodrain_max=56 nodrain_s=1\.8669s nodrain_exp=2' -and
         $wnStaged -match 'tol_prod=0\.00333 tol_cons=0\.00464 attrib=drain open=0$') `
        "$($wnStaged.Length) B"
    Confirm-Case 'the per-window summary line survives redaction unchanged' `
        ($wnSumStaged -match 'windows=40 emitted=40 suppressed=0 cap=256 win_s=10\.0' -and
         $wnSumStaged -match 'run_prod_rate=1\.000000 run_cons=398\.0906s run_cons_rate=0\.995340' -and
         $wnSumStaged -match 'run_fed_s=399\.954s run_fed_runs=1 run_cons_fed=398\.0906s run_cons_fed_rate=0\.995340' -and
         $wnSumStaged -match 'run_q_min=0\.0004s tol_prod=0\.000083 tol_cons=0\.000116' -and
         $wnSumStaged -match 'n_neither=39 n_producer=0 n_drain=1 n_both=0 n_unmeasured=0' -and
         $wnSumStaged -match 'clock=seam bytes=22522$') `
        "$($wnSumStaged.Length) B"
    # AND NO NEW PRIVATE SURFACE. Both lines required present first, for the
    # reason the two cases above give: with neither found, every -notmatch
    # clause below holds over nothing and the case would pass having examined
    # no bytes at all.
    $wnPrivLines = @(@($wnStaged) + @($wnSumStaged) | Where-Object { $_ })
    $wnPrivBad = @($wnPrivLines | Where-Object {
        $_ -match '(?i)[a-z]:[\\/]' -or $_ -match '%' -or
        $_ -match '(?i)ACCOUNT' -or $_ -match '(?i)\bRUN\b' })
    Confirm-Case 'the per-window lines carry no path, name or variable root' `
        ($wnPrivLines.Count -eq 2 -and $wnPrivBad.Count -eq 0) `
        ("$($wnPrivLines.Count) of 2 line(s) examined, " +
         "$([int](($wnPrivLines | Measure-Object -Property Length -Sum).Sum)) B, " +
         "$($wnPrivBad.Count) carrying a path, '%', ACCOUNT or RUN")
    $sfStaged = [regex]::Match($logTxt, '(?m)^SLOWFRAME record=\d+ [^\r\n]*').Value
    $sfSumStaged = [regex]::Match($logTxt, '(?m)^SLOWFRAMESUM [^\r\n]*').Value
    Confirm-Case 'slow-frame line survives redaction with same-frame buckets' `
        ($sfStaged -match 'record=613 audio_ord=305 mono_s=1513102\.408858 wall_ms=29\.836' -and
         $sfStaged -match 'a_ms=29\.639 b_ms=29\.244 walk_ms=28\.313 c_ms=0\.197 d_ms=0\.000' -and
         $sfStaged -match 'vi_ms=0\.006 audio_ms=0\.000 boundary_ms=0\.000 uploads=13$')
    Confirm-Case 'slow-frame cap and worst frame survive redaction' `
        ($sfSumStaged -match 'threshold_ms=15\.000 emitted=5 suppressed=0 cap=64 max_ms=289\.912 max_record=2$')
    Confirm-Case 'slow-frame diagnostics contain no private path or variable' `
        ($sfStaged -ne '' -and $sfSumStaged -ne '' -and
         (@($sfStaged, $sfSumStaged | Where-Object {
             $_ -match '(?i)[a-z]:[\\/]' -or $_ -match '%' -or $_ -match '(?i)ACCOUNT'
         }).Count -eq 0))
}

# ------------------------------------------------- a run named after a person --
$runB = Join-Path $scratch "$acct-recording"
New-CanaryRun $runB
$b = Invoke-Export -Name 'named-run' -RunDir $runB
Confirm-Case 'a run folder named after the account still exports' ($b.Exit -eq 0) "exit=$($b.Exit)"
if ($b.Zip) {
    $hits = Find-Forbidden $b.Zip.FullName $b.Extract
    Confirm-Case 'that folder name appears nowhere in the archive' ($hits.Count -eq 0) ($hits -join '; ')
}

# ------------------------------------------------------------- no overwrite --
# A second export into the same folder must add an archive, not replace one.
$firstHash = (Get-FileHash -Algorithm SHA256 -LiteralPath $a.Zip.FullName).Hash
$c = Invoke-Export -Name 'again' -RunDir $runA -OutOverride $a.Out
Confirm-Case 'a second export exits 0' ($c.Exit -eq 0) "exit=$($c.Exit)"
Confirm-Case 'the second export added an archive' ($c.Zips.Count -ge 2) "zips=$($c.Zips.Count)"
Confirm-Case 'the first archive is untouched' `
    ((Test-Path -LiteralPath $a.Zip.FullName) -and
     ((Get-FileHash -Algorithm SHA256 -LiteralPath $a.Zip.FullName).Hash -eq $firstHash)) ''
Confirm-Case 'the exporter has no overwrite switch and deletes no archive' `
    (((Get-Content -Raw -LiteralPath $tool) -notmatch '\$Force') -and
     ((Get-Content -Raw -LiteralPath $tool) -notmatch 'Remove-Item -LiteralPath \$zipPath')) ''

# ------------------------------------------------------- a run still running --
# The game holds its log open for the life of the process. Held open here the
# same way - shared read/write, as a C runtime write handle is - the run must
# be refused rather than half-copied.
$runD = Join-Path $scratch '20261210-140000-lvldam'
New-CanaryRun $runD
$held = [System.IO.File]::Open((Join-Path $runD 'log'), [System.IO.FileMode]::Open,
                               [System.IO.FileAccess]::Write,
                               [System.IO.FileShare]::ReadWrite)
try {
    $d = Invoke-Export -Name 'still-running' -RunDir $runD
} finally { $held.Dispose() }
Confirm-Case 'a run still being written is refused' ($d.Exit -eq 3) "exit=$($d.Exit)"
Confirm-Case 'no archive was written for a live run' ($null -eq $d.Zip) ''
Confirm-Case 'the result file says the run is active' ($d.Result.Trim() -eq 'active') "result=$($d.Result.Trim())"
# ...and the same run exports once nothing holds it.
$d2 = Invoke-Export -Name 'still-running-released' -RunDir $runD
Confirm-Case 'the same run exports once it is released' ($d2.Exit -eq 0) "exit=$($d2.Exit)"

# ----------------------------------------------------------- fail closed --
# The account name goes into a sidecar that is copied byte for byte and never
# rewritten, so only the final scan can catch it.
$runE = Join-Path $scratch '20261210-130000-lvldam'
New-CanaryRun $runE
$bytes = [System.IO.File]::ReadAllBytes((Join-Path $runE 'input'))
$plant = [System.Text.Encoding]::ASCII.GetBytes($acct)
[Array]::Copy($plant, 0, $bytes, 100, $plant.Length)
[System.IO.File]::WriteAllBytes((Join-Path $runE 'input'), $bytes)
$e = Invoke-Export -Name 'leftover' -RunDir $runE
Confirm-Case 'a leftover in a byte-for-byte sidecar fails closed' ($e.Exit -eq 2) "exit=$($e.Exit)"
Confirm-Case 'no archive was written on refusal' ($null -eq $e.Zip) ''
Confirm-Case 'the result file says refused' ($e.Result.Trim() -eq 'refused') "result=$($e.Result.Trim())"
Confirm-Case 'the refusal names the file and the offset' `
    (($e.Text -match 'REFUSING to write an archive') -and ($e.Text -match 'input: a redacted literal survived at byte')) ''

# --------------------------------------------------- the held-action sidecar --
# input.act arrived after runs were already being recorded, so both shapes of
# run folder exist on disk and both have to work: one recorded before the
# format existed, and one recorded after. Three things are asserted - a run
# without it exports exactly as it did before, the file itself travels byte for
# byte, and the closing canary scan reaches inside it. The third is what makes
# the sidecar classification safe to give it.
$runI = Join-Path $scratch '20261210-160000-lvldam'
New-CanaryRun $runI
$i = Invoke-Export -Name 'act-absent' -RunDir $runI
Confirm-Case 'a run with no held-action sidecar exports' ($i.Exit -eq 0) "exit=$($i.Exit)"
$notesI = @()
if ($i.Zip) {
    $innerI = Join-Path $i.Extract 'sightline-run'
    $namesI = @((Get-ChildItem -LiteralPath $innerI -File -Force | Sort-Object Name).Name)
    $notesI = @(Get-Content -LiteralPath (Join-Path $innerI 'EXPORT-NOTES.txt'))
    Confirm-Case 'nothing claims a held-action sidecar that was not there' `
        (($namesI -notcontains 'input.act') -and
         (($notesI -join "`n") -notmatch 'input\.act')) ''
}

$runJ = Join-Path $scratch '20261210-170000-lvldam'
New-CanaryRun $runJ
New-ActSidecar (Join-Path $runJ 'input.act')
$j = Invoke-Export -Name 'act-present' -RunDir $runJ
Confirm-Case 'a run with a held-action sidecar exports' ($j.Exit -eq 0) "exit=$($j.Exit)"
if ($j.Zip) {
    $hits = Find-Forbidden $j.Zip.FullName $j.Extract
    Confirm-Case 'no canary value in an archive carrying the action sidecar' `
        ($hits.Count -eq 0) ($hits -join '; ')
    $innerJ = Join-Path $j.Extract 'sightline-run'
    $namesJ = @((Get-ChildItem -LiteralPath $innerJ -File -Force | Sort-Object Name).Name)
    Confirm-Case 'the held-action sidecar is in the archive' `
        ($namesJ -contains 'input.act') ($namesJ -join ',')
    $srcHash = (Get-FileHash -Algorithm SHA256 -LiteralPath (Join-Path $runJ 'input.act')).Hash
    $outHash = $null
    if ($namesJ -contains 'input.act') {
        $outHash = (Get-FileHash -Algorithm SHA256 -LiteralPath (Join-Path $innerJ 'input.act')).Hash
    }
    Confirm-Case 'it is byte for byte, header and all' `
        ($outHash -eq $srcHash) "src=$($srcHash.Substring(0,12))"
    # The two exports came from run folders that differ ONLY by this file, so
    # the one added line is the whole measured difference in what was packaged.
    $notesJ = @(Get-Content -LiteralPath (Join-Path $innerJ 'EXPORT-NOTES.txt'))
    $delta = @(Compare-Object -ReferenceObject $notesI -DifferenceObject $notesJ |
               ForEach-Object { $_.InputObject })
    Confirm-Case 'adding the sidecar changed nothing else about the export' `
        (($delta.Count -eq 1) -and ($delta[0].Trim() -eq 'input.act (byte for byte)')) `
        ($delta -join ' | ')
    $otherI = @($namesI | Where-Object { $_ -ne 'input.act' })
    $otherJ = @($namesJ | Where-Object { $_ -ne 'input.act' })
    Confirm-Case 'the rest of the archive holds the same files as before' `
        (($otherI -join ',') -eq ($otherJ -join ',')) ''
}

# ...and the scan that protects every other byte-for-byte sidecar protects
# this one: a planted account name must stop the export, not ride along.
$runK = Join-Path $scratch '20261210-180000-lvldam'
New-CanaryRun $runK
New-ActSidecar (Join-Path $runK 'input.act')
$actBytes = [System.IO.File]::ReadAllBytes((Join-Path $runK 'input.act'))
$plantAct = [System.Text.Encoding]::ASCII.GetBytes($acct)
[Array]::Copy($plantAct, 0, $actBytes, 200, $plantAct.Length)
[System.IO.File]::WriteAllBytes((Join-Path $runK 'input.act'), $actBytes)
$k = Invoke-Export -Name 'act-leftover' -RunDir $runK
Confirm-Case 'a leftover inside the held-action sidecar fails closed' ($k.Exit -eq 2) "exit=$($k.Exit)"
Confirm-Case 'no archive was written for it' ($null -eq $k.Zip) ''
Confirm-Case 'the refusal names input.act and the offset' `
    (($k.Result.Trim() -eq 'refused') -and
     ($k.Text -match 'input\.act: a redacted literal survived at byte')) "result=$($k.Result.Trim())"

# ------------------------------------------------------------------- links --
# A junction or symlink makes a name point somewhere else, so a linked sidecar
# would pull unrelated content into a copy called shareable. Both arrangements
# are built here out of this test's own folders only, and both must be refused
# before anything is read.
#
# LIMIT, measured on this machine: a FILE symlink needs elevation
# ("Administrator privilege required for this operation"), so the file-link
# shape could not be created. A directory junction needs none, and the
# exporter's guard is one attribute test over one enumeration of every child,
# so the arrangement below exercises the same predicate and the same code path
# that a file symlink would reach.
$linkTarget = Join-Path $scratch 'link-target'
New-CanaryRun $linkTarget
# Deliberately NOT one of the case names below: a case folder named after the
# junction would be written straight through it, which is the whole hazard.
$linkedRun = Join-Path $scratch 'link-run'
$junctionOk = $true
try { New-Item -ItemType Junction -Path $linkedRun -Target $linkTarget -ErrorAction Stop | Out-Null }
catch { $junctionOk = $false }
if (-not $junctionOk) {
    Confirm-Case 'LINK CASES NOT RUN: this account cannot create a junction' $false 'the guard was not exercised'
} else {
    $beforeLink = Get-TreeHash $linkTarget
    $g = Invoke-Export -Name 'linked-run' -RunDir $linkedRun
    Confirm-Case 'a run folder that is a link is refused' ($g.Exit -eq 2) "exit=$($g.Exit)"
    Confirm-Case 'no archive was written for a linked run folder' ($null -eq $g.Zip) ''
    Confirm-Case 'the refusal says it is a link and that nothing was read' `
        (($g.Result.Trim() -eq 'refused') -and ($g.Text -match 'is a link') -and
         ($g.Text -match 'Nothing was read')) "result=$($g.Result.Trim())"
    Confirm-Case 'the folder the link pointed at is untouched' `
        ((Get-TreeHash $linkTarget) -eq $beforeLink) ''

    # ...and a link INSIDE an otherwise ordinary run.
    $runH = Join-Path $scratch '20261210-150000-lvldam'
    New-CanaryRun $runH
    Remove-Item -LiteralPath (Join-Path $runH 'events') -Force
    $elsewhere = Join-Path $scratch 'elsewhere'
    New-Item -ItemType Directory -Force -Path $elsewhere | Out-Null
    New-Text (Join-Path $elsewhere 'secret.txt') @("$acct was here", $redactionCanary)
    New-Item -ItemType Junction -Path (Join-Path $runH 'events') -Target $elsewhere | Out-Null
    $h = Invoke-Export -Name 'linked-sidecar' -RunDir $runH
    Confirm-Case 'a recording holding a link is refused' ($h.Exit -eq 2) "exit=$($h.Exit)"
    Confirm-Case 'no archive was written for a recording holding a link' ($null -eq $h.Zip) ''
    Confirm-Case 'the refusal counts the links without naming them' `
        (($h.Text -match 'that recording holds 1 link\(s\) to content somewhere else') -and
         ($h.Text -notmatch 'events') -and ($h.Text -match 'Nothing was read')) ''
}

# ------------------------------------------------- the archive is in one piece --
# The bytes go to a .PARTIAL name and are renamed onto the .zip name, so a name
# ending in .zip is a whole archive or is not there. Nothing may be left under
# a .PARTIAL name after a successful export.
Confirm-Case 'a successful export leaves no partial behind' `
    (@(Get-ChildItem -LiteralPath $a.Out -File -Force |
       Where-Object { $_.Name -like '*.PARTIAL' }).Count -eq 0) ''
$toolText = Get-Content -Raw -LiteralPath $tool
Confirm-Case 'the archive name is only ever reached by a rename' `
    (($toolText -match '\[System\.IO\.File\]::Move\(\$partialPath, \$zipPath\)') -and
     ($toolText -notmatch '::Open\(\$zipPath')) ''
# The no-overwrite property of that rename, against the same API the exporter
# calls, in this test's own folder.
$moveProbe = Join-Path $scratch 'move-probe'
New-Item -ItemType Directory -Force -Path $moveProbe | Out-Null
New-Text (Join-Path $moveProbe 'a.PARTIAL') @('new')
New-Text (Join-Path $moveProbe 'a.zip') @('old')
$moveRefused = $false
try { [System.IO.File]::Move((Join-Path $moveProbe 'a.PARTIAL'), (Join-Path $moveProbe 'a.zip')) }
catch { $moveRefused = $true }
Confirm-Case 'that rename cannot overwrite an archive already there' `
    ($moveRefused -and ((Get-Content -Raw -LiteralPath (Join-Path $moveProbe 'a.zip')).Trim() -eq 'old')) ''

# A REAL WRITE FAILURE. The output folder is denied "create files" for this
# account, so the .PARTIAL cannot be opened at all. The arrangement is probed
# first and the case is skipped, loudly, if the deny does not bite - a fault
# test that silently stops faulting is worse than none.
$faultOut = Join-Path $scratch 'fault-out'
New-Item -ItemType Directory -Force -Path $faultOut | Out-Null
$who = "$env:USERDOMAIN\$env:USERNAME"
$denied = $false
try {
    & icacls $faultOut /deny "${who}:(WD)" | Out-Null
    try {
        $probe = [System.IO.File]::Open((Join-Path $faultOut 'probe.tmp'),
                                        [System.IO.FileMode]::CreateNew,
                                        [System.IO.FileAccess]::Write,
                                        [System.IO.FileShare]::None)
        $probe.Dispose()
    } catch { $denied = $true }
    if (-not $denied) {
        Confirm-Case 'FAULT CASE NOT RUN: the output folder stayed writable' $false 'the write-failure path was not exercised'
    } else {
        $runI = Join-Path $scratch '20261210-160000-lvldam'
        New-CanaryRun $runI
        $beforeI = Get-TreeHash $runI
        $i = Invoke-Export -Name 'write-fails' -RunDir $runI -OutOverride $faultOut
        Confirm-Case 'an output folder that cannot be written gives an error' `
            (($i.Exit -eq 5) -and ($i.Result.Trim() -eq 'error')) "exit=$($i.Exit) result=$($i.Result.Trim())"
        Confirm-Case 'the failed export wrote no archive and left no partial' `
            (@(Get-ChildItem -LiteralPath $faultOut -File -Force).Count -eq 0) ''
        Confirm-Case 'the failure says nothing was half-written, and why' `
            (($i.Text -match 'the archive could not be written') -and
             ($i.Text -match 'nothing was half-written')) ''
        Confirm-Case 'the run folder is untouched by the failed export' `
            ((Get-TreeHash $runI) -eq $beforeI) ''
    }
} finally {
    # Only the deny entries this test added, on this one folder, so the scratch
    # stays readable and removable afterwards.
    & icacls $faultOut /remove:d "$who" | Out-Null
}

# ---------------------------------------------------------------- wording --
# The archive must ask to be read rather than call itself safe.
if ($a.Zip) {
    $notesA = Get-Content -Raw -LiteralPath (Join-Path (Join-Path $a.Extract 'sightline-run') 'EXPORT-NOTES.txt')
    Confirm-Case 'the archive tells the player to look inside before sending' `
        ($notesA -match 'LOOK INSIDE THIS ARCHIVE BEFORE YOU SEND IT') ''
    Confirm-Case 'the archive makes no categorical safety claim' `
        (($notesA -notmatch 'safe to pass on') -and ($notesA -notmatch 'is safe to share') -and
         ($notesA -match 'cannot promise')) ''
}

# --------------------------------------------------------- not a run folder --
$runF = Join-Path $scratch 'not-a-run'
New-Item -ItemType Directory -Force -Path $runF | Out-Null
New-Text (Join-Path $runF 'readme.txt') @('nothing here')
$f = Invoke-Export -Name 'not-a-run' -RunDir $runF
Confirm-Case 'a folder that is not a run is refused' ($f.Exit -eq 4 -and $null -eq $f.Zip) "exit=$($f.Exit)"

Write-Host ''
if ($fails -gt 0) {
    Write-Host "EXPORT TESTS FAILED: $fails of $checks check(s). Scratch kept at $scratch"
    exit 1
}
Write-Host "export tests passed: $checks check(s). Scratch at $scratch"
exit 0
