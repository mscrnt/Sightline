<#
.SYNOPSIS
    Run the installer's upgrade cleanup code (upgradecleanup.iss) against
    synthetic folders.

.DESCRIPTION
    Compiles tools/windows/installer/test-upgradecleanup.iss, which includes
    the same upgradecleanup.iss the installer compiles, with the same Inno
    Setup compiler, and runs it. The test setup does its work in
    InitializeSetup and then stops: no wizard, no install, no uninstall entry.

    This script prepares, under build\installer-upgradecleanup-test\run-<id>\work:
      logs\    synthetic uninstall-log headers: the 32-bit and 64-bit install
               mode IDs measured on Inno Setup 6.7.1 logs, another AppId (in
               either mode), an AppId with a longer name, a short file, an
               unterminated AppId field, IDs with trailing bytes and a
               malformed file
      a\       an upgraded program folder: the earlier 32-bit uninstaller pair
               (with a .msg), this install's 64-bit pair, another
               application's 32-bit pair and program files
      b\       an earlier pair, this install's uninstaller without its log
      f1-f3\   an earlier pair, this install's uninstaller whose log is
               malformed, a 32-bit log, or another AppId's 64-bit log
      c\       an earlier log whose uninstaller name is a junction
      e\       the same with a file symbolic link, when one can be created
               (Developer Mode or elevation); otherwise reported as skipped
      d\       a program folder that is a junction
      group*\  Start-menu links: the earlier settings link, other links, a
               link to another program, one with other arguments, a
               junction with the link's name, a group folder that is a
               junction, one under a junction parent, and a link that opens
               the linked program folder d\
      s1-s7\   program folders for the empty-folder sweep: nested empty
               folders, a file deep in a tree, a folder and file of the
               player's own, junctions to full and empty folders, a linked
               program folder, a game-named file
      outside\ link targets that must survive
    and, in its own folder %TEMP%\sl-upgradecleanup-<id>, a group folder
    holding the earlier settings link, which the test setup reaches both
    through the system junction "%USERPROFILE%\Local Settings" and by its
    plain path. Setup follows that junction but not junctions this account
    creates (Inno Setup 6.7.1 fails them with error 448), so only this case
    shows the group-path check deciding on its own.
    It then checks independently that every file and folder under outside\
    is unchanged. Cleanup never descends into a junction: links are removed
    as links first.
#>
[CmdletBinding()]
param(
    [string]$InnoCompiler = 'C:\Program Files (x86)\Inno Setup 6\ISCC.exe'
)

$ErrorActionPreference = 'Stop'
$repo = Split-Path -Parent (Split-Path -Parent $PSScriptRoot)
if (-not (Test-Path -LiteralPath $InnoCompiler -PathType Leaf)) { throw "Inno Setup compiler is missing: $InnoCompiler" }

$base = [IO.Path]::GetFullPath((Join-Path $repo 'build\installer-upgradecleanup-test'))
$id = [guid]::NewGuid().ToString('N').Substring(0, 12)
$root = [IO.Path]::GetFullPath((Join-Path $base "run-$id"))
if (-not $root.StartsWith($base + '\', [StringComparison]::OrdinalIgnoreCase)) { throw 'Run folder resolved outside the test root.' }
$work = Join-Path $root 'work'
$outside = Join-Path $work 'outside'
$appId = 'SightlineUpgradeCleanupTest'
# This run's own folder under %TEMP%, for the case reached through the
# system junction "%USERPROFILE%\Local Settings" (to %LOCALAPPDATA%). Setup
# follows that junction; it does not follow junctions this account creates
# (Inno Setup 6.7.1 fails them with error 448, ERROR_UNTRUSTED_MOUNT_POINT).
$tempLong = (Get-Item -LiteralPath $env:TEMP).FullName
$troot = Join-Path $tempLong "sl-upgradecleanup-$id"
if (Test-Path -LiteralPath $troot) { throw "Temporary run folder already exists: $troot" }

function Put([string]$path, [string]$text = 'x') {
    New-Item -ItemType Directory -Force -Path (Split-Path -Parent $path) | Out-Null
    [IO.File]::WriteAllText($path, $text)
}
function New-Folder([string]$path) { New-Item -ItemType Directory -Force -Path $path | Out-Null }
function Junction([string]$link, [string]$target) {
    New-Item -ItemType Directory -Force -Path (Split-Path -Parent $link) | Out-Null
    New-Item -ItemType Junction -Path $link -Target $target | Out-Null
}
# An uninstall-log header: 64-byte ID and 128-byte AppId fields, zero-padded,
# followed by zero bytes up to 512.
function Header([string]$path, [string]$logId, [string]$app, [int]$size = 512) {
    $b = New-Object byte[] ([Math]::Max($size, 1))
    $idBytes = [Text.Encoding]::ASCII.GetBytes($logId)
    [Array]::Copy($idBytes, 0, $b, 0, [Math]::Min($idBytes.Length, $b.Length))
    if ($b.Length -ge 192) {
        $appBytes = [Text.Encoding]::ASCII.GetBytes($app)
        [Array]::Copy($appBytes, 0, $b, 64, [Math]::Min($appBytes.Length, 128))
    }
    New-Item -ItemType Directory -Force -Path (Split-Path -Parent $path) | Out-Null
    [IO.File]::WriteAllBytes($path, $b)
}
function Shortcut([string]$path, [string]$target, [string]$arguments) {
    New-Item -ItemType Directory -Force -Path (Split-Path -Parent $path) | Out-Null
    $s = (New-Object -ComObject WScript.Shell).CreateShortcut($path)
    $s.TargetPath = $target
    $s.Arguments = $arguments
    $s.Save()
}
# Removes $path without ever following a link: links are deleted as links,
# then files, then folders bottom-up. Only paths under $root or $troot.
function Remove-NoFollow([string]$path) {
    if (-not ($path.StartsWith($root, [StringComparison]::OrdinalIgnoreCase) -or
              $path.StartsWith($troot, [StringComparison]::OrdinalIgnoreCase))) { throw "refusing to remove outside the run folders: $path" }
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
function Get-OutsidePrint {
    @(Get-ChildItem -LiteralPath $outside -Recurse -Force | Sort-Object FullName | ForEach-Object {
        if ($_.PSIsContainer) { "D $($_.FullName)" } else { "F $($_.FullName) $((Get-FileHash -LiteralPath $_.FullName).Hash)" }
    })
}

$id32 = 'Inno Setup Uninstall Log (b)'
$id64 = 'Inno Setup Uninstall Log (b) 64-bit'
New-Item -ItemType Directory -Force -Path $work, $outside | Out-Null
$failed = $true
try {
    # outside: link targets
    Put (Join-Path $outside 'exe-target\keep.txt')
    Put (Join-Path $outside 'lnk-target\keep.txt')
    Put (Join-Path $outside 'tree-target\keep.txt')
    New-Folder (Join-Path $outside 'empty-target')
    New-Folder (Join-Path $outside 's5-target\data\empty')
    Header (Join-Path $outside 'd-target\unins000.dat') $id32 $appId
    Put (Join-Path $outside 'd-target\unins000.exe')
    Header (Join-Path $outside 'd-target\unins001.dat') $id64 $appId
    Put (Join-Path $outside 'd-target\unins001.exe')
    # logs: header cases
    $l = Join-Path $work 'logs'
    Header (Join-Path $l 'h32.dat') $id32 $appId
    Header (Join-Path $l 'h64.dat') $id64 $appId
    Header (Join-Path $l 'other.dat') $id32 'SightlineSomethingElse'
    Header (Join-Path $l 'prefix.dat') $id32 ($appId + 'Extra')
    Header (Join-Path $l 'short.dat') $id32 $appId 100
    Header (Join-Path $l 'noterm.dat') $id32 ('Z' * 128)
    Header (Join-Path $l 'idtail.dat') ($id32 + 'X') $appId
    Header (Join-Path $l 'other64.dat') $id64 'SightlineSomethingElse'
    Header (Join-Path $l 'idtail64.dat') ($id64 + 'X') $appId
    Put (Join-Path $l 'garbage.dat') ('MZ' + ('?' * 600))
    # f1-f3: the earlier pair, and this install's uninstaller whose log is
    # malformed, a 32-bit log, or another AppId's 64-bit log
    $own = @{ 'f1' = $null; 'f2' = @($id32, $appId); 'f3' = @($id64, 'SightlineSomethingElse') }
    foreach ($k in $own.Keys) {
        $f = Join-Path $work $k
        Header (Join-Path $f 'unins000.dat') $id32 $appId
        Put (Join-Path $f 'unins000.exe'); Put (Join-Path $f 'unins000.msg'); Put (Join-Path $f 'unins001.exe')
        if ($null -eq $own[$k]) { Put (Join-Path $f 'unins001.dat') ('Inno Setup' + ('?' * 600)) }
        else { Header (Join-Path $f 'unins001.dat') $own[$k][0] $own[$k][1] }
    }
    # a: an upgraded program folder
    $a = Join-Path $work 'a'
    Header (Join-Path $a 'unins000.dat') $id32 $appId
    Put (Join-Path $a 'unins000.exe'); Put (Join-Path $a 'unins000.msg')
    Header (Join-Path $a 'unins001.dat') $id64 $appId
    Put (Join-Path $a 'unins001.exe')
    Header (Join-Path $a 'unins002.dat') $id32 'SightlineSomethingElse'
    Put (Join-Path $a 'unins002.exe')
    Put (Join-Path $a 'Sightline.exe'); Put (Join-Path $a 'tools\keep.txt')
    # b: own log missing
    $b = Join-Path $work 'b'
    Header (Join-Path $b 'unins000.dat') $id32 $appId
    Put (Join-Path $b 'unins000.exe'); Put (Join-Path $b 'unins001.exe')
    # c: earlier uninstaller name is a junction
    $c = Join-Path $work 'c'
    Header (Join-Path $c 'unins000.dat') $id32 $appId
    Junction (Join-Path $c 'unins000.exe') (Join-Path $outside 'exe-target')
    Header (Join-Path $c 'unins001.dat') $id64 $appId
    Put (Join-Path $c 'unins001.exe')
    # e: earlier uninstaller name is a file symbolic link (needs Developer
    # Mode or elevation; without it the case is reported as not created)
    $e = Join-Path $work 'e'
    Put (Join-Path $outside 'exe-file.bin')
    Header (Join-Path $e 'unins000.dat') $id32 $appId
    Header (Join-Path $e 'unins001.dat') $id64 $appId
    Put (Join-Path $e 'unins001.exe')
    $fileLink = '0'
    try {
        New-Item -ItemType SymbolicLink -Path (Join-Path $e 'unins000.exe') -Target (Join-Path $outside 'exe-file.bin') -ErrorAction Stop | Out-Null
        $fileLink = '1'
    } catch { Write-Output 'note: file symbolic link not created (needs Developer Mode or elevation); junction cases still run' }
    # d: linked program folder
    Junction (Join-Path $work 'd') (Join-Path $outside 'd-target')
    # group links
    $g = Join-Path $work 'group'
    Shortcut (Join-Path $g 'Sightline settings.lnk') (Join-Path $a 'Sightline.exe') '--settings'
    Shortcut (Join-Path $g 'Sightline.lnk') (Join-Path $a 'Sightline.exe') ''
    Shortcut (Join-Path $g 'Sightline Launcher.lnk') (Join-Path $a 'Sightline.exe') ''
    Put (Join-Path $work 'other\Sightline.exe')
    Shortcut (Join-Path $work 'group-other-target\Sightline settings.lnk') (Join-Path $work 'other\Sightline.exe') '--settings'
    Shortcut (Join-Path $work 'group-other-args\Sightline settings.lnk') (Join-Path $a 'Sightline.exe') '--change-rom'
    Junction (Join-Path $work 'group-junction\Sightline settings.lnk') (Join-Path $outside 'lnk-target')
    # a group folder that is a junction, and one under a junction parent; each
    # target holds a link that would otherwise match
    Shortcut (Join-Path $outside 'glink-target\Sightline settings.lnk') (Join-Path $a 'Sightline.exe') '--settings'
    Junction (Join-Path $work 'group-linked') (Join-Path $outside 'glink-target')
    Shortcut (Join-Path $outside 'gparent-target\Sightline\Sightline settings.lnk') (Join-Path $a 'Sightline.exe') '--settings'
    Junction (Join-Path $work 'group-parent') (Join-Path $outside 'gparent-target')
    # a link that opens Sightline.exe in the linked program folder d\
    Put (Join-Path $outside 'd-target\Sightline.exe')
    Shortcut (Join-Path $work 'group-appdir\Sightline settings.lnk') (Join-Path $work 'd\Sightline.exe') '--settings'
    # sweep cases
    $s = Join-Path $work 's1'
    New-Folder (Join-Path $s 'data\asset-overrides\boot'); New-Folder (Join-Path $s 'tools\xbla\vendor\python\Lib')
    Put (Join-Path $s 'LICENSES\third-party\keep.txt'); New-Folder (Join-Path $s 'LICENSES\empty')
    $s = Join-Path $work 's2'
    New-Folder (Join-Path $s 'data\x'); New-Folder (Join-Path $s 'tools\y\z'); New-Folder (Join-Path $s 'LICENSES')
    $s = Join-Path $work 's3'
    New-Folder (Join-Path $s 'mine'); Put (Join-Path $s 'notes.txt'); New-Folder (Join-Path $s 'data\a')
    $s = Join-Path $work 's4'
    Junction (Join-Path $s 'tools\linked') (Join-Path $outside 'tree-target')
    Junction (Join-Path $s 'tools\linked-empty') (Join-Path $outside 'empty-target')
    New-Folder (Join-Path $s 'data\z')
    Junction (Join-Path $work 's5') (Join-Path $outside 's5-target')
    $s = Join-Path $work 's7'
    Put (Join-Path $s 'baserom.u.z64') 'synthetic'; New-Folder (Join-Path $s 'tools\a')

    # t: the trusted-junction case. Used only when Local Settings is a
    # reparse point and the link is visible through it.
    $trusted = ''
    $tgroup = Join-Path $troot 'group'
    Shortcut (Join-Path $tgroup 'Sightline settings.lnk') (Join-Path $a 'Sightline.exe') '--settings'
    $ls = Join-Path $env:USERPROFILE 'Local Settings'
    $lsItem = Get-Item -LiteralPath $ls -Force -ErrorAction SilentlyContinue
    $tvia = ''
    if ($lsItem -and ($lsItem.Attributes -band [IO.FileAttributes]::ReparsePoint) -and
        $tempLong.StartsWith($env:LOCALAPPDATA + '\', [StringComparison]::OrdinalIgnoreCase)) {
        $tvia = $ls + $troot.Substring($env:LOCALAPPDATA.Length)
        if ([IO.File]::Exists((Join-Path $tvia 'group\Sightline settings.lnk'))) { $trusted = '1' }
    }
    if ($trusted -ne '1') { Write-Output 'note: Local Settings junction not usable; the trusted-junction case is reported as skipped' }

    $outsideBefore = Get-OutsidePrint
    & $InnoCompiler /Q "/O$root" (Join-Path $PSScriptRoot 'installer\test-upgradecleanup.iss')
    if ($LASTEXITCODE -ne 0) { throw 'test-upgradecleanup.iss did not compile.' }
    $setup = Join-Path $root 'test-upgradecleanup.exe'
    $p = Start-Process -FilePath $setup -ArgumentList @('/VERYSILENT', '/SUPPRESSMSGBOXES', '/NORESTART', "/WORK=`"$work`"", "/FILELINK=$fileLink", "/TVIA=`"$tvia`"", "/TPLAIN=`"$troot`"", "/TRUSTED=$trusted") -Wait -PassThru
    $report = Join-Path $work 'result.txt'
    if (-not (Test-Path -LiteralPath $report)) { throw "The test setup wrote no report (exit $($p.ExitCode))." }
    $lines = @(Get-Content -LiteralPath $report)
    $outsideAfter = Get-OutsidePrint
    $same = ($outsideBefore -join "`n") -ceq ($outsideAfter -join "`n")
    $lines += "$(if ($same) { 'ok  ' } else { 'FAIL' })  runner: every link target outside the test folders unchanged ($($outsideAfter.Count) entries)"
    $lines | ForEach-Object { Write-Output $_ }
    $checks = @($lines | Where-Object { $_ -match '^(ok|FAIL)\s' }).Count
    $fails = @($lines | Where-Object { $_ -match '^FAIL\s' }).Count
    $failed = ($fails -ne 0) -or ($checks -ne 45) -or (-not ($lines -contains 'failures=0'))
    Write-Output ("installer upgrade cleanup: {0} checks, {1} failed" -f $checks, $fails)
} finally {
    Remove-NoFollow $root
    Remove-NoFollow $troot
}
if ($failed) { throw 'Installer upgrade cleanup test failed.' }
