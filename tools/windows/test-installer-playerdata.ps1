<#
.SYNOPSIS
    Run the uninstaller's own player-data removal code against synthetic
    folders and a scratch registry key.

.DESCRIPTION
    Compiles tools/windows/installer/test-playerdata.iss, which includes the
    same playerdata.iss the installer compiles, with the same Inno Setup
    compiler, and runs it. The test setup does its work in InitializeSetup and
    then stops: no wizard, no install, no uninstall entry.

    This script prepares the folders the test removes from, under
    build\installer-playerdata-test\run-<id>\work:
      lad\       a stand-in LocalAppData holding sightline-pd-* data folders:
                 an ordinary one with same-prefix siblings (A), one with
                 junctions, an optional file symbolic link and unexpected
                 entries (B), one that is itself a junction (C), one with
                 game-shaped files (D), ones with protected paths (E, F, G),
                 one with a read-only file (H), ones whose protected paths
                 are named through junction aliases (K, L, M), through a
                 junction whose target is gone (N), through a link inside
                 the folder (O) and through a drive alias (P)
      outside\   link targets that must survive
    and work\lad-alias, a junction to lad\ (case M). For case P it maps a
    free drive letter (Q: to Y:) to lad\ with subst for the length of the
    test and removes it afterwards; without one the P cases are skipped.
    and a key name HKCU\Software\SightlinePlayerDataTest-<id> that the test
    creates and removes. That name is compiled into the test build as
    PlayerRegPath, the same define an installer build compiles its own key
    from, so the settings guard under test is the exact-key guard. It then
    checks independently that every file under outside\ is byte-identical,
    that no test key is left, and that every other HKCU\Software\Sightline*
    key (production, preview, test identities) is byte-identical: names,
    value kinds and values, read only and compared by hash.

    The cases cover the uninstall decision (silent keeps, the default keeps,
    remove, cancel), the scope of the folder and key, links never followed,
    game files and protected paths kept (also when named through a junction
    alias), and the report text. Cleanup never
    descends into a junction or link: links are removed as links first.
#>
[CmdletBinding()]
param(
    [string]$InnoCompiler = 'C:\Program Files (x86)\Inno Setup 6\ISCC.exe'
)

$ErrorActionPreference = 'Stop'
$repo = Split-Path -Parent (Split-Path -Parent $PSScriptRoot)
if (-not (Test-Path -LiteralPath $InnoCompiler -PathType Leaf)) { throw "Inno Setup compiler is missing: $InnoCompiler" }

$base = [IO.Path]::GetFullPath((Join-Path $repo 'build\installer-playerdata-test'))
$id = [guid]::NewGuid().ToString('N').Substring(0, 12)
$root = [IO.Path]::GetFullPath((Join-Path $base "run-$id"))
if (-not $root.StartsWith($base + '\', [StringComparison]::OrdinalIgnoreCase)) { throw 'Run folder resolved outside the test root.' }
$work = Join-Path $root 'work'
$lad = Join-Path $work 'lad'
$outside = Join-Path $work 'outside'
$regKey = "Software\SightlinePlayerDataTest-$id"
foreach ($k in "HKCU:\$regKey", "HKCU:\$regKey-other") { if (Test-Path -LiteralPath $k) { throw "Test key already exists: $k" } }

# A read-only fingerprint of every HKCU\Software\Sightline* key except this
# run's own: key paths, value names, kinds and values, hashed. Values are
# never printed.
function Get-OtherKeysPrint {
    $rows = New-Object System.Collections.Generic.List[string]
    $mine = "SightlinePlayerDataTest-$id"
    foreach ($k in @(Get-ChildItem -LiteralPath 'HKCU:\Software' | Where-Object { $_.PSChildName -like 'Sightline*' -and -not $_.PSChildName.StartsWith($mine, [StringComparison]::OrdinalIgnoreCase) })) {
        foreach ($key in @($k) + @(Get-ChildItem -LiteralPath $k.PSPath -Recurse -ErrorAction SilentlyContinue)) {
            $rows.Add("K $($key.Name)")
            foreach ($n in @($key.GetValueNames() | Sort-Object)) {
                $v = $key.GetValue($n, $null, [Microsoft.Win32.RegistryValueOptions]::DoNotExpandEnvironmentNames)
                $t = if ($v -is [byte[]]) { [BitConverter]::ToString($v) } elseif ($v -is [string[]]) { $v -join "`0" } else { "$v" }
                $rows.Add("V $($key.Name)|$n|$($key.GetValueKind($n))|$t")
            }
        }
    }
    $text = ($rows | Sort-Object) -join "`n"
    $hash = -join ([Security.Cryptography.SHA256]::Create().ComputeHash([Text.Encoding]::UTF8.GetBytes($text)) | ForEach-Object { $_.ToString('x2') })
    [pscustomobject]@{ Keys = @($rows | Where-Object { $_.StartsWith('K ') }).Count; Hash = $hash }
}

function Put([string]$path, [string]$text = 'x') {
    New-Item -ItemType Directory -Force -Path (Split-Path -Parent $path) | Out-Null
    [IO.File]::WriteAllText($path, $text)
}
function Junction([string]$link, [string]$target) {
    New-Item -ItemType Directory -Force -Path (Split-Path -Parent $link) | Out-Null
    New-Item -ItemType Junction -Path $link -Target $target | Out-Null
}
# Removes $path without ever following a link: links are deleted as links,
# then files, then folders bottom-up. Only paths under $root.
# Attributes are read without following the link, so a junction whose target
# is gone is still found and removed.
function Remove-NoFollow([string]$path) {
    if (-not $path.StartsWith($root, [StringComparison]::OrdinalIgnoreCase)) { throw "refusing to remove outside the run folder: $path" }
    try { $attr = [IO.File]::GetAttributes($path) } catch { if (Test-Path -LiteralPath $path) { throw }; return }
    $isDir = [bool]($attr -band [IO.FileAttributes]::Directory)
    if ($attr -band [IO.FileAttributes]::ReparsePoint) {
        if ($isDir) { [IO.Directory]::Delete($path, $false) } else { [IO.File]::Delete($path) }
        return
    }
    if ($isDir) {
        foreach ($child in [IO.Directory]::GetFileSystemEntries($path)) { Remove-NoFollow $child }
        [IO.Directory]::Delete($path, $false)
    } else {
        [IO.File]::SetAttributes($path, [IO.FileAttributes]::Normal)
        [IO.File]::Delete($path)
    }
}

New-Item -ItemType Directory -Force -Path $lad, $outside | Out-Null
$failed = $true
$substDrive = ''
try {
    # outside: link targets
    Put (Join-Path $outside 'packs\p.sltx') 'pack'
    Put (Join-Path $outside 'f.txt') 'file target'
    Put (Join-Path $outside 'runs-target\t.txt') 'run target'
    Put (Join-Path $outside 'c-target\config.ini') 'version=1'
    Put (Join-Path $outside 'c-target\eeprom.bin') 'save'
    # A: ordinary folder and same-prefix siblings
    $a = Join-Path $lad 'sightline-pd-a'
    foreach ($f in 'config.ini', 'config.ini.launcher.1.2.tmp', 'eeprom.bin', 'eeprom.bin.lock', 'eeprom.bin.style',
                   'runs\r1\log', 'runs\r1\state.bin', 'crashes\c.txt', 'cache\community-hd.zip',
                   'assets\boot\m.slmodel', 'assets\texpacks\community\0001.sltx', 'updates\Sightline-1.download.exe') { Put (Join-Path $a $f) }
    Put (Join-Path $lad 'sightline-pd-a-other\keep.txt')
    Put (Join-Path $lad 'sightline-pd-a.bak')
    Put (Join-Path $lad 'unrelated\keep.txt')
    # B: links inside, unexpected entries
    $b = Join-Path $lad 'sightline-pd-b'
    Put (Join-Path $b 'eeprom.bin')
    Junction (Join-Path $b 'assets\texpacks') (Join-Path $outside 'packs')
    Junction (Join-Path $b 'runs') (Join-Path $outside 'runs-target')
    Put (Join-Path $b 'notes.txt')
    Put (Join-Path $b 'private\x.txt')
    $fileLink = '0'
    try {
        New-Item -ItemType SymbolicLink -Path (Join-Path $b 'assets\linked.txt') -Target (Join-Path $outside 'f.txt') -ErrorAction Stop | Out-Null
        $fileLink = '1'
    } catch { Write-Output 'note: file symbolic link not created (needs Developer Mode or elevation); junction cases still run' }
    # C: the data folder is a junction
    Junction (Join-Path $lad 'sightline-pd-c') (Join-Path $outside 'c-target')
    # D: game-shaped files (synthetic bytes, not a game file)
    $d = Join-Path $lad 'sightline-pd-d'
    Put (Join-Path $d 'eeprom.bin'); Put (Join-Path $d 'runs\r\log')
    Put (Join-Path $d 'assets\game\copy.z64'); Put (Join-Path $d 'cache\x.v64')
    New-Item -ItemType Directory -Force -Path (Join-Path $d 'assets') | Out-Null
    [IO.File]::WriteAllBytes((Join-Path $d 'assets\renamed.bin'), (New-Object byte[] 12582912))
    # E: protected file and folder
    $e = Join-Path $lad 'sightline-pd-e'
    foreach ($f in 'eeprom.bin', 'config.ini', 'assets\override\m.slmodel', 'assets\other.slmodel') { Put (Join-Path $e $f) }
    # F, G: protected parent; protected path in another spelling
    Put (Join-Path $lad 'sightline-pd-f\config.ini')
    Put (Join-Path $lad 'sightline-pd-g\config.ini'); Put (Join-Path $lad 'sightline-pd-g\eeprom.bin')
    # H: read-only file
    Put (Join-Path $lad 'sightline-pd-h\runs\r\ro.txt')
    (Get-Item -LiteralPath (Join-Path $lad 'sightline-pd-h\runs\r\ro.txt')).Attributes = 'ReadOnly'
    # K, L, M: protected paths named through junction aliases of a data
    # folder, a folder inside one, and the stand-in LocalAppData itself
    Put (Join-Path $lad 'sightline-pd-k\config.ini'); Put (Join-Path $lad 'sightline-pd-k\eeprom.bin')
    Junction (Join-Path $lad 'alias-k') (Join-Path $lad 'sightline-pd-k')
    $l = Join-Path $lad 'sightline-pd-l'
    foreach ($f in 'assets\texpacks\community\0001.sltx', 'assets\other.slmodel', 'runs\r\log') { Put (Join-Path $l $f) }
    Junction (Join-Path $lad 'alias-l') (Join-Path $l 'assets')
    Put (Join-Path $lad 'sightline-pd-m\config.ini')
    Junction (Join-Path $work 'lad-alias') $lad
    # N: a junction whose target is gone
    Put (Join-Path $lad 'sightline-pd-n\config.ini')
    New-Item -ItemType Directory -Force -Path (Join-Path $outside 'gone') | Out-Null
    Junction (Join-Path $lad 'dangling-n') (Join-Path $outside 'gone')
    [IO.Directory]::Delete((Join-Path $outside 'gone'), $false)
    # O: a link inside the data folder that a protected path runs through
    Put (Join-Path $lad 'sightline-pd-o\eeprom.bin')
    Junction (Join-Path $lad 'sightline-pd-o\assets\texpacks') (Join-Path $outside 'packs')
    # P: protected paths through a drive alias of lad (subst), which resolves
    $p = Join-Path $lad 'sightline-pd-p'
    foreach ($f in 'config.ini', 'eeprom.bin', 'assets\texpacks\community\0001.sltx', 'assets\other.slmodel', 'runs\r\log') { Put (Join-Path $p $f) }
    Put (Join-Path $lad 'sightline-pd-p2\config.ini')
    $used = @([IO.DriveInfo]::GetDrives() | ForEach-Object { $_.Name.Substring(0, 2).ToUpperInvariant() })
    $free = @('Q', 'R', 'S', 'T', 'U', 'V', 'W', 'X', 'Y') | ForEach-Object { "${_}:" } | Where-Object { $used -notcontains $_ } | Select-Object -First 1
    if ($free) {
        & "$env:SystemRoot\System32\subst.exe" $free $lad
        if ($LASTEXITCODE -eq 0 -and (Test-Path -LiteralPath "$free\sightline-pd-p\config.ini")) { $substDrive = $free }
        else { Write-Output "note: subst $free failed; drive alias cases skipped" }
    } else { Write-Output 'note: no free drive letter for subst; drive alias cases skipped' }

    $outsideBefore = @(Get-ChildItem -LiteralPath $outside -Recurse -File | Sort-Object FullName | ForEach-Object { "$($_.FullName) $((Get-FileHash -LiteralPath $_.FullName).Hash)" })

    $keysBefore = Get-OtherKeysPrint
    & $InnoCompiler /Q "/O$root" "/DPlayerRegPath=$regKey" (Join-Path $PSScriptRoot 'installer\test-playerdata.iss')
    if ($LASTEXITCODE -ne 0) { throw 'test-playerdata.iss did not compile.' }
    $setup = Join-Path $root 'test-playerdata.exe'
    $setupArgs = @('/VERYSILENT', '/SUPPRESSMSGBOXES', '/NORESTART', "/WORK=`"$work`"", "/FILELINK=$fileLink", "/SUBST=$substDrive")
    $p = Start-Process -FilePath $setup -ArgumentList $setupArgs -Wait -PassThru
    $report = Join-Path $work 'result.txt'
    if (-not (Test-Path -LiteralPath $report)) { throw "The test setup wrote no report (exit $($p.ExitCode))." }
    $lines = @(Get-Content -LiteralPath $report)

    $outsideAfter = @(Get-ChildItem -LiteralPath $outside -Recurse -File | Sort-Object FullName | ForEach-Object { "$($_.FullName) $((Get-FileHash -LiteralPath $_.FullName).Hash)" })
    $same = ($outsideBefore -join "`n") -ceq ($outsideAfter -join "`n")
    $lines += "$(if ($same) { 'ok  ' } else { 'FAIL' })  runner: every link target outside the data folders byte-identical ($($outsideAfter.Count) files)"
    $keysGone = -not (Test-Path -LiteralPath "HKCU:\$regKey") -and -not (Test-Path -LiteralPath "HKCU:\$regKey-other")
    $lines += "$(if ($keysGone) { 'ok  ' } else { 'FAIL' })  runner: no test registry key left"
    $keysAfter = Get-OtherKeysPrint
    $keysSame = ($keysBefore.Hash -ceq $keysAfter.Hash) -and ($keysBefore.Keys -eq $keysAfter.Keys)
    $lines += "$(if ($keysSame) { 'ok  ' } else { 'FAIL' })  runner: every other HKCU\Software\Sightline* key byte-identical ($($keysAfter.Keys) keys)"
    $lines | ForEach-Object { Write-Output $_ }
    $checks = @($lines | Where-Object { $_ -match '^(ok|FAIL)\s' }).Count
    $fails = @($lines | Where-Object { $_ -match '^FAIL\s' }).Count
    $failed = ($fails -ne 0) -or ($checks -ne 37) -or (-not ($lines -contains 'failures=0'))
    Write-Output ("uninstaller player-data removal: {0} checks, {1} failed" -f $checks, $fails)
} finally {
    # the drive letter is removed only while it still maps to this run's lad
    if ($substDrive) {
        $map = @(& "$env:SystemRoot\System32\subst.exe") | Where-Object { $_ -like "$substDrive\: => *" }
        if ($map -and ($map -replace '^.*=> ', '') -ieq $lad) { & "$env:SystemRoot\System32\subst.exe" $substDrive /D }
        else { Write-Output "note: $substDrive no longer maps to this run; left as is" }
    }
    foreach ($k in "HKCU:\$regKey", "HKCU:\$regKey-other") {
        if (Test-Path -LiteralPath $k) { Remove-Item -LiteralPath $k -Recurse -Force }
    }
    Remove-NoFollow $root
}
if ($failed) { throw 'Uninstaller player-data removal test failed.' }
