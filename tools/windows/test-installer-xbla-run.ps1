<#
.SYNOPSIS
    Run setup's XBLA preparation controller against synthetic converters.

.DESCRIPTION
    tools\windows\installer\prepare-xbla.ps1 is copied byte for byte into a
    synthetic toolkit whose prepare-textures.ps1 and prepare-xbla-assets.ps1
    are stand-ins: they print the same SL_PROGRESS records, write output into
    the folders they are given, and, depending on SLTEST_XBLA_MODE, start a
    nested child process that starts a long-running grandchild (the shape of
    PowerShell -> Python -> 7-Zip), fail part way, or write output outside
    the set's folder. No ROM, archive, Python or 7-Zip is used: the toolkit's
    vendor files and the "ROM" and "archive" are short text files.

    Each case starts the controller the way setup does (hidden, not waited
    on, with its own control folder and token) and plays setup's part by
    reading status.txt and creating skip.request. Player data starts with
    earlier XBLA artwork, a Community HD pack, a user file and an earlier
    run's cache folder; a case that does not finish must leave every one of
    them byte-identical, remove its own run folder, and leave none of the
    processes it started running.

    Promotion failures are injected with the controller's test-only
    -FailMoves: a failed promotion whose renames back succeed, and one where
    a rename back also fails (the backup must be kept, named, never deleted,
    and moved back by the next preparation). Each case's control folder holds
    the promotion.token setup writes before it starts the controller; a
    further case has setup take it first, and another plants earlier run
    folders (ended during promotion, holding a backup whose folder
    exists again, staged output only, a live controller's, an older marker,
    no marker) to check what the next preparation recovers, keeps and leaves
    alone.

    Also runs prepare-xbla.ps1 -SelfTest (the time-estimate cases).

    The setup page cases compile installer\test-xblaprep.iss (the installer's
    own xblaprep.iss in an otherwise empty setup) and run it on a separate
    desktop created for the test, so no window appears on the user's screen.
    There the harness reads the page's controls and clicks them through
    window messages the way a click arrives: the Skip button, the wizard's
    Cancel button, the title bar's close, and the answers to the questions
    they ask. Stand-in controllers check what setup does when one ignores a
    skip (setup ends it after 30 s), names a process it cannot prove to be
    itself (setup never ends that process), or has already taken the
    promotion token (setup neither ends it nor reports a skip). Others stay
    alive and ignore the skip while setup cannot authenticate their record
    (a creation time that is not theirs, an ended process's id, no record at
    all): setup must hold the token before it reports anything, end no
    process, and the stand-in's later attempt to take the token must fail,
    so nothing is put in place after the result. Setup's temporary folder is
    redirected into -WorkDir.

    The same file compiled with /DOutcomeTest also reports a failure as
    sightline.iss does and shows the Finish page with sightline.iss's start
    entry, which runs a stand-in game script. Outcome cases cover a new
    installation and an upgrade whose config.ini selects XBLA: ready, failed
    before promotion, failed after promotion began, and skipped. They check
    the failure message (no false fallback claim, the mixed-artwork warning
    and the launcher step when they apply) and that Sightline is offered
    and started at Finish after a ready or skipped preparation and not after
    a failed one.

    Everything is written under -WorkDir (default: a new folder under
    build\installer-xbla-run-test, removed when every check passes).
    -Part controller or -Part page runs only one half.
#>
[CmdletBinding()]
param(
    [string]$WorkDir,
    [switch]$KeepWork,
    [ValidateSet('all', 'controller', 'page')][string]$Part = 'all',
    [string]$InnoCompiler = 'C:\Program Files (x86)\Inno Setup 6\ISCC.exe'
)

$ErrorActionPreference = 'Stop'
$repo = Split-Path -Parent (Split-Path -Parent $PSScriptRoot)
$controllerSource = Join-Path $PSScriptRoot 'installer\prepare-xbla.ps1'
$base = [IO.Path]::GetFullPath((Join-Path $repo 'build\installer-xbla-run-test'))
if (-not $WorkDir) { $WorkDir = Join-Path $base ('run-' + [guid]::NewGuid().ToString('N')) }
$WorkDir = [IO.Path]::GetFullPath($WorkDir)
if (Test-Path -LiteralPath $WorkDir) { throw "WorkDir already exists: $WorkDir" }
New-Item -ItemType Directory -Path $WorkDir | Out-Null
$shell = Join-Path $PSHOME 'powershell.exe'
$script:started = New-Object System.Collections.Generic.List[object]
$script:checks = 0
$script:failures = New-Object System.Collections.Generic.List[string]
function Check([bool]$ok, [string]$what) {
    $script:checks++
    if ($ok) { Write-Output "ok   $what" } else { Write-Output "FAIL $what"; $script:failures.Add($what) }
}
function Wait-Until([scriptblock]$cond, [int]$seconds) {
    $deadline = [DateTime]::UtcNow.AddSeconds($seconds)
    while ([DateTime]::UtcNow -lt $deadline) { if (& $cond) { return $true }; Start-Sleep -Milliseconds 100 }
    return [bool](& $cond)
}
function Read-Status([string]$control) {
    $m = @{}
    $f = Join-Path $control 'status.txt'
    if (-not (Test-Path -LiteralPath $f)) { return $m }
    try { foreach ($l in [IO.File]::ReadAllLines($f)) { $i = $l.IndexOf('|'); if ($i -gt 0) { $m[$l.Substring(0, $i)] = $l.Substring($i + 1) } } } catch { }
    return $m
}
function Snapshot([string]$dir) {
    $rows = foreach ($f in @(Get-ChildItem -LiteralPath $dir -Recurse -Force -File | Where-Object { $_.FullName -notmatch '\\cache\\xbla-preparation\\run-' } | Sort-Object FullName)) {
        "$($f.FullName.Substring($dir.Length)) $((Get-FileHash -LiteralPath $f.FullName -Algorithm SHA256).Hash)"
    }
    ($rows -join "`n")
}
# Every file and folder below $dir, run folders included.
function Get-TreeDigest([string]$dir) {
    if (-not (Test-Path -LiteralPath $dir)) { return '<missing>' }
    $rows = foreach ($f in @(Get-ChildItem -LiteralPath $dir -Recurse -Force | Sort-Object FullName)) {
        if ($f.PSIsContainer) { "$($f.FullName.Substring($dir.Length)) <dir>" }
        else { "$($f.FullName.Substring($dir.Length)) $((Get-FileHash -LiteralPath $f.FullName -Algorithm SHA256).Hash)" }
    }
    ($rows -join "`n")
}
function Alive([int]$id) { [bool](Get-Process -Id $id -ErrorAction SilentlyContinue) }
# Process creation times (UTC FILETIME), as setup and the controller read them.
$procTimesCode = @'
using System;
using System.Runtime.InteropServices;
public static class SlTestProcTimes {
    [DllImport("kernel32.dll")] static extern IntPtr GetCurrentProcess();
    [DllImport("kernel32.dll")] static extern IntPtr OpenProcess(uint access, bool inherit, int pid);
    [DllImport("kernel32.dll")] static extern bool CloseHandle(IntPtr h);
    [DllImport("kernel32.dll")] static extern bool GetProcessTimes(IntPtr p, out long c, out long e, out long k, out long u);
    public static long Self() { long c, e, k, u; GetProcessTimes(GetCurrentProcess(), out c, out e, out k, out u); return c; }
    public static long Of(int pid) {
        IntPtr h = OpenProcess(0x1000, false, pid);
        if (h == IntPtr.Zero) return -1;
        try { long c, e, k, u; return GetProcessTimes(h, out c, out e, out k, out u) ? c : -1; } finally { CloseHandle(h); }
    }
}
'@
Add-Type -TypeDefinition $procTimesCode

# ---- the synthetic toolkit -----------------------------------------------------
$tk = Join-Path $WorkDir 'toolkit'
New-Item -ItemType Directory -Force -Path (Join-Path $tk 'tools\windows'), (Join-Path $tk 'vendor\python') | Out-Null
Copy-Item -LiteralPath $controllerSource -Destination (Join-Path $tk 'tools\windows\prepare-xbla.ps1')
[IO.File]::WriteAllText((Join-Path $tk 'vendor\python\python.exe'), "synthetic, never run`n")
[IO.File]::WriteAllText((Join-Path $tk 'vendor\7z.exe'), "synthetic, never run`n")
$nested = @'
function Start-Nested([string]$tag) {
    # A child PowerShell that starts a long-running grandchild and records both.
    # The worker and its child append to the same file, so a held file is retried.
    $pids = $env:SLTEST_XBLA_PIDS
    Add-PidLine $pids "$tag-worker $PID"
    $cmd = "`$g = Start-Process -FilePath ping.exe -ArgumentList '-n','900','127.0.0.1' -WindowStyle Hidden -PassThru; " +
           "for (`$i = 0; `$i -lt 100; `$i++) { try { [IO.File]::AppendAllText('$pids', '$tag-grandchild ' + `$g.Id + [char]13 + [char]10); break } catch { Start-Sleep -Milliseconds 50 } }; " +
           "Start-Sleep -Seconds 900"
    $c = Start-Process -FilePath (Join-Path $PSHOME 'powershell.exe') -ArgumentList '-NoProfile', '-Command', $cmd -WindowStyle Hidden -PassThru
    Add-PidLine $pids "$tag-child $($c.Id)"
}
function Add-PidLine([string]$path, [string]$line) {
    for ($i = 0; ; $i++) {
        try { [IO.File]::AppendAllText($path, "$line`r`n"); return } catch { if ($i -ge 100) { throw }; Start-Sleep -Milliseconds 50 }
    }
}
'@
$fakeTextures = @'
param([switch]$Xbla, [string]$XblaArchive, [string]$Out, [string]$WorkDir)
$ErrorActionPreference = 'Stop'
NESTED
$mode = $env:SLTEST_XBLA_MODE
New-Item -ItemType Directory -Force -Path (Join-Path $WorkDir 'xbla'), (Join-Path $Out 'xbla\uv') | Out-Null
[IO.File]::WriteAllText((Join-Path $WorkDir 'xbla\extracted.bin'), 'scratch')
[IO.File]::WriteAllText((Join-Path $Out 'xbla\0008.sltx'), 'new texture')
[IO.File]::WriteAllText((Join-Path $Out 'xbla\uv\dam.uv'), 'new uv')
if ($mode -eq 'hang-textures') { Start-Nested 'textures'; Start-Sleep -Seconds 900 }
if ($mode -eq 'fail-textures') { Write-Host 'synthetic texture failure'; exit 1 }
Write-Host 'synthetic textures done'
exit 0
'@.Replace('NESTED', $nested)
$fakeAssets = @'
param([switch]$All, [switch]$ProgressProtocol, [string]$XblaArchive, [string]$Out, [string]$WorkDir)
$ErrorActionPreference = 'Stop'
NESTED
$mode = $env:SLTEST_XBLA_MODE
New-Item -ItemType Directory -Force -Path (Join-Path $Out 'xbla\background'), $WorkDir | Out-Null
Write-Output 'SL_PROGRESS|1|6|Preparing world scenery|2 scenery pieces, then 2 missions.'
if ($mode -eq 'slow-hang-assets') {
    # Steps far enough apart for a measured time estimate, then a nested hang.
    Write-Output 'SL_PROGRESS|1|8|Preparing world scenery|Synthetic slow steps.'
    foreach ($i in 2..4) {
        Start-Sleep -Seconds 22
        Write-Output "SL_PROGRESS|$i|8|Step $i of 8|Synthetic slow step."
    }
    Start-Nested 'assets'
    Start-Sleep -Seconds 900
}
foreach ($i in 2..4) {
    Start-Sleep -Milliseconds 300
    [IO.File]::WriteAllText((Join-Path $Out "xbla\background\piece$i.slwa"), "new piece $i")
    Write-Output "SL_PROGRESS|$i|6|Step $i of 6|Synthetic step."
    if ($mode -eq 'hang-assets' -and $i -eq 3) { Start-Nested 'assets'; Start-Sleep -Seconds 900 }
    if ($mode -eq 'fail-assets' -and $i -eq 3) { Write-Host 'synthetic model failure'; exit 1 }
}
[IO.File]::WriteAllText((Join-Path $Out 'xbla\background\dam.slwa'), 'new dam')
[IO.File]::WriteAllText((Join-Path $Out 'xbla\environment.slen'), 'new environment')
if ($mode -eq 'extra-output') {
    New-Item -ItemType Directory -Force -Path (Join-Path $Out 'stray') | Out-Null
    [IO.File]::WriteAllText((Join-Path $Out 'stray\x.bin'), 'outside the set')
}
Write-Output 'SL_PROGRESS|5|6|Finishing environment colors|Final conversion step.'
Write-Output 'SL_PROGRESS|6|6|XBLA artwork ready|Finishing setup.'
exit 0
'@.Replace('NESTED', $nested)
[IO.File]::WriteAllText((Join-Path $tk 'tools\windows\prepare-textures.ps1'), $fakeTextures)
[IO.File]::WriteAllText((Join-Path $tk 'tools\windows\prepare-xbla-assets.ps1'), $fakeAssets)
$controller = Join-Path $tk 'tools\windows\prepare-xbla.ps1'
Check ((Get-FileHash -LiteralPath $controller).Hash -eq (Get-FileHash -LiteralPath $controllerSource).Hash) 'toolkit holds the repository prepare-xbla.ps1 unchanged'
$inputs = Join-Path $WorkDir 'inputs'
New-Item -ItemType Directory -Path $inputs | Out-Null
$rom = Join-Path $inputs 'game file.z64'; [IO.File]::WriteAllText($rom, 'synthetic game file')
$archive = Join-Path $inputs 'remaster source.7z'; [IO.File]::WriteAllText($archive, 'synthetic archive')
$inputHash = (Get-FileHash $rom).Hash + (Get-FileHash $archive).Hash

function New-PlayerData([string]$name, [bool]$existing) {
    $pd = Join-Path $WorkDir "player-$name"
    New-Item -ItemType Directory -Force -Path (Join-Path $pd 'assets\texpacks\community'), (Join-Path $pd 'cache\xbla-preparation\textures') | Out-Null
    [IO.File]::WriteAllText((Join-Path $pd 'assets\texpacks\community\0008.sltx'), 'community pack')
    [IO.File]::WriteAllText((Join-Path $pd 'config.ini'), "version=1`r`npresentation=2`r`n")
    [IO.File]::WriteAllText((Join-Path $pd 'notes.txt'), 'a user file')
    [IO.File]::WriteAllText((Join-Path $pd 'cache\xbla-preparation\textures\xbla.stamp'), 'an earlier run')
    if ($existing) {
        New-Item -ItemType Directory -Force -Path (Join-Path $pd 'assets\texpacks\xbla'), (Join-Path $pd 'assets\worldassets\xbla\background') | Out-Null
        [IO.File]::WriteAllText((Join-Path $pd 'assets\texpacks\xbla\0008.sltx'), 'earlier texture')
        [IO.File]::WriteAllText((Join-Path $pd 'assets\texpacks\xbla\1234.sltx'), 'earlier only')
        [IO.File]::WriteAllText((Join-Path $pd 'assets\worldassets\xbla\background\dam.slwa'), 'earlier dam')
        [IO.File]::WriteAllText((Join-Path $pd 'assets\worldassets\xbla\environment.slen'), 'earlier environment')
    }
    return $pd
}

function Start-Controller([string]$name, [string]$pd, [string]$mode, [switch]$PreSkip, [switch]$PreClaim, [string]$FailMoves) {
    $control = Join-Path $WorkDir "control-$name"
    New-Item -ItemType Directory -Path $control | Out-Null
    $token = ('t' + [guid]::NewGuid().ToString('N')).Substring(0, 20)
    if ($PreSkip) { [IO.File]::WriteAllText((Join-Path $control 'skip.request'), 'skip') }
    # Setup writes promotion.token before it starts the controller; -PreClaim is
    # setup having taken it (renamed to promotion.setup) before the controller can.
    if ($PreClaim) { [IO.File]::WriteAllText((Join-Path $control 'promotion.setup'), $token) }
    else { [IO.File]::WriteAllText((Join-Path $control 'promotion.token'), $token) }
    $env:SLTEST_XBLA_MODE = $mode
    $env:SLTEST_XBLA_PIDS = Join-Path $control 'test-pids.txt'
    [IO.File]::WriteAllText($env:SLTEST_XBLA_PIDS, '')
    $argv = @('-NoProfile', '-NonInteractive', '-ExecutionPolicy', 'Bypass', '-File', "`"$controller`"", '-Rom', "`"$rom`"",
              '-Archive', "`"$archive`"", '-PlayerData', "`"$pd`"", '-ControlDir', "`"$control`"", '-Token', $token)
    if ($FailMoves) { $argv += @('-FailMoves', $FailMoves) }
    $p = Start-Process -FilePath $shell -ArgumentList $argv -WindowStyle Hidden -PassThru
    $null = $p.Handle
    $script:started.Add([pscustomobject]@{ Process = $p; Pids = $env:SLTEST_XBLA_PIDS })
    return [pscustomobject]@{ Process = $p; Control = $control; Token = $token; PlayerData = $pd; Started = [DateTime]::UtcNow }
}
function Read-Shared([string]$path) {
    # Test processes append to these files while they are read; retry a held file.
    if (-not (Test-Path -LiteralPath $path)) { return '' }
    for ($try = 0; ; $try++) {
        try {
            $f = New-Object IO.FileStream($path, [IO.FileMode]::Open, [IO.FileAccess]::Read, ([IO.FileShare]::ReadWrite -bor [IO.FileShare]::Delete))
            try { return (New-Object IO.StreamReader($f)).ReadToEnd() } finally { $f.Dispose() }
        } catch [IO.IOException] {
            if ($try -ge 40) { throw }
            Start-Sleep -Milliseconds 50
        }
    }
}
function Read-PidFile([string]$path) {
    @((Read-Shared $path) -split '\r?\n' | Where-Object { $_ -match '^\S+ \d+$' } | ForEach-Object { $a = $_.Split(' '); [pscustomobject]@{ Name = $a[0]; Id = [int]$a[1] } })
}
function Test-Pids([string]$control) { Read-PidFile (Join-Path $control 'test-pids.txt') }
function Finish($run, [int]$seconds) {
    $done = $run.Process.WaitForExit($seconds * 1000)
    $run | Add-Member -NotePropertyName Done -NotePropertyValue $done
    $run | Add-Member -NotePropertyName Exit -NotePropertyValue $(if ($done) { $run.Process.ExitCode } else { -999 })
    $run | Add-Member -NotePropertyName Status -NotePropertyValue (Read-Status $run.Control)
    $run | Add-Member -NotePropertyName Seconds -NotePropertyValue ([math]::Round(([DateTime]::UtcNow - $run.Started).TotalSeconds, 1))
    $run
}
function Check-Leftovers($run, [string]$name) {
    $pids = @(Test-Pids $run.Control)
    $alive = @($pids | Where-Object { Alive $_.Id })
    Check ($alive.Count -eq 0) "${name}: none of the $($pids.Count) recorded processes is still running$(if ($alive.Count) { ' (alive: ' + (($alive | ForEach-Object { "$($_.Name) $($_.Id)" }) -join ', ') + ')' })"
    foreach ($p in $alive) { Stop-Process -Id $p.Id -Force -ErrorAction SilentlyContinue }
    $runs = @(Get-ChildItem -LiteralPath (Join-Path $run.PlayerData 'cache\xbla-preparation') -Directory -Filter 'run-*' -ErrorAction SilentlyContinue)
    Check ($runs.Count -eq 0) "${name}: the run folder is removed"
    Check ((Get-FileHash $rom).Hash + (Get-FileHash $archive).Hash -eq $inputHash) "${name}: game file and archive unchanged"
}

$results = New-Object System.Collections.Generic.List[string]
function Record($run, [string]$name) {
    $line = "$name exit=$($run.Exit) state=$($run.Status['state']) seconds=$($run.Seconds) eta=[$($run.Status['eta'])] message=[$($run.Status['message'])]"
    $results.Add($line); Write-Output "  $line"
    Copy-Item -LiteralPath (Join-Path $run.Control 'log.txt') -Destination (Join-Path $WorkDir "log-$name.txt") -ErrorAction SilentlyContinue
}

# ---- the setup page, on a desktop of its own -------------------------------------
$deskCode = @'
using System;
using System.Collections.Generic;
using System.ComponentModel;
using System.Runtime.InteropServices;
using System.Text;
using System.Threading;

public static class SlTestDesk {
    delegate bool EnumProc(IntPtr hwnd, IntPtr lParam);
    [DllImport("user32.dll", CharSet = CharSet.Unicode, SetLastError = true)]
    static extern IntPtr CreateDesktopW(string name, IntPtr device, IntPtr devmode, uint flags, uint access, IntPtr security);
    [DllImport("user32.dll", SetLastError = true)] static extern bool CloseDesktop(IntPtr desktop);
    [DllImport("user32.dll", SetLastError = true)] static extern bool SetThreadDesktop(IntPtr desktop);
    [DllImport("user32.dll")] static extern bool EnumDesktopWindows(IntPtr desktop, EnumProc proc, IntPtr lParam);
    [DllImport("user32.dll")] static extern bool EnumChildWindows(IntPtr parent, EnumProc proc, IntPtr lParam);
    [DllImport("user32.dll", CharSet = CharSet.Unicode)] static extern int GetClassNameW(IntPtr hwnd, StringBuilder name, int size);
    [DllImport("user32.dll", CharSet = CharSet.Unicode)] static extern int InternalGetWindowText(IntPtr hwnd, StringBuilder text, int size);
    [DllImport("user32.dll")] static extern bool IsWindowEnabled(IntPtr hwnd);
    [DllImport("user32.dll")] static extern bool IsWindowVisible(IntPtr hwnd);
    [DllImport("user32.dll")] static extern IntPtr GetParent(IntPtr hwnd);
    [DllImport("user32.dll")] static extern int GetDlgCtrlID(IntPtr hwnd);
    [DllImport("user32.dll")] static extern bool PostMessageW(IntPtr hwnd, uint msg, IntPtr wParam, IntPtr lParam);
    [DllImport("user32.dll")]
    static extern IntPtr SendMessageTimeoutW(IntPtr hwnd, uint msg, IntPtr wParam, IntPtr lParam, uint flags, uint timeout, out IntPtr result);
    [StructLayout(LayoutKind.Sequential, CharSet = CharSet.Unicode)]
    struct StartupInfo {
        public int cb; public string reserved; public string desktop; public string title;
        public int x, y, xSize, ySize, xChars, yChars, fill, flags; public short show, reserved2Size;
        public IntPtr reserved2, stdIn, stdOut, stdErr;
    }
    [StructLayout(LayoutKind.Sequential)]
    struct ProcessInfo { public IntPtr process, thread; public int processId, threadId; }
    [DllImport("kernel32.dll", CharSet = CharSet.Unicode, SetLastError = true)]
    static extern bool CreateProcessW(string application, StringBuilder commandLine, IntPtr processAttributes, IntPtr threadAttributes,
        bool inheritHandles, uint flags, IntPtr environment, string directory, ref StartupInfo startup, out ProcessInfo info);
    [DllImport("kernel32.dll")] static extern bool CloseHandle(IntPtr handle);

    static IntPtr desk = IntPtr.Zero;
    static string deskName;

    public static void Create(string name) {
        desk = CreateDesktopW(name, IntPtr.Zero, IntPtr.Zero, 0, 0x10000000, IntPtr.Zero);
        if (desk == IntPtr.Zero) throw new Win32Exception();
        deskName = name;
    }
    public static void Destroy() { if (desk != IntPtr.Zero) { CloseDesktop(desk); desk = IntPtr.Zero; } }

    // Starts a process whose windows open on the test desktop.
    public static int Start(string commandLine, string directory) {
        StartupInfo si = new StartupInfo();
        si.cb = Marshal.SizeOf(typeof(StartupInfo));
        si.desktop = "WinSta0\\" + deskName;
        ProcessInfo pi;
        if (!CreateProcessW(null, new StringBuilder(commandLine), IntPtr.Zero, IntPtr.Zero, false, 0, IntPtr.Zero, directory, ref si, out pi))
            throw new Win32Exception();
        CloseHandle(pi.thread);
        CloseHandle(pi.process);
        return pi.processId;
    }

    // Window calls run on a fresh thread attached to the test desktop.
    static T OnDesk<T>(Func<T> f) {
        T result = default(T);
        Exception error = null;
        Thread t = new Thread(() => {
            try { if (!SetThreadDesktop(desk)) throw new Win32Exception(); result = f(); }
            catch (Exception e) { error = e; }
        });
        t.Start();
        t.Join();
        if (error != null) throw error;
        return result;
    }
    static string Describe(IntPtr hwnd, IntPtr top) {
        StringBuilder c = new StringBuilder(256);
        GetClassNameW(hwnd, c, 256);
        StringBuilder s = new StringBuilder(2048);
        InternalGetWindowText(hwnd, s, 2048);
        return string.Format("{0}|{1}|{2}|{3}|{4}|{5}", hwnd.ToInt64(), top.ToInt64(), c, IsWindowEnabled(hwnd) ? 1 : 0,
            IsWindowVisible(hwnd) ? 1 : 0, s.ToString().Replace("\r", " ").Replace("\n", " ").Replace("|", " "));
    }
    // "hwnd|top-level hwnd|class|enabled|visible|text" for every visible
    // top-level window of the desktop and each of its descendants.
    public static string[] Windows() {
        return OnDesk(() => {
            List<IntPtr> tops = new List<IntPtr>();
            EnumDesktopWindows(desk, (h, l) => { tops.Add(h); return true; }, IntPtr.Zero);
            List<string> rows = new List<string>();
            foreach (IntPtr top in tops) {
                if (!IsWindowVisible(top)) continue;
                rows.Add(Describe(top, top));
                List<IntPtr> kids = new List<IntPtr>();
                EnumChildWindows(top, (h, l) => { kids.Add(h); return true; }, IntPtr.Zero);
                foreach (IntPtr k in kids) rows.Add(Describe(k, top));
            }
            return rows.ToArray();
        });
    }
    // A button click as the parent receives it (WM_COMMAND, BN_CLICKED), queued.
    public static bool Click(long hwnd) {
        return OnDesk(() => {
            IntPtr h = new IntPtr(hwnd);
            return PostMessageW(GetParent(h), 0x0111, (IntPtr)(GetDlgCtrlID(h) & 0xFFFF), h);
        });
    }
    public static bool PostClose(long hwnd) {
        return OnDesk(() => PostMessageW(new IntPtr(hwnd), 0x0010, IntPtr.Zero, IntPtr.Zero));
    }
    // Milliseconds until the window's thread handles a WM_NULL, or -1 after 5 s.
    public static int Ping(long hwnd) {
        return OnDesk(() => {
            IntPtr r;
            DateTime t = DateTime.UtcNow;
            if (SendMessageTimeoutW(new IntPtr(hwnd), 0, IntPtr.Zero, IntPtr.Zero, 0x0002, 5000, out r) == IntPtr.Zero) return -1;
            return (int)(DateTime.UtcNow - t).TotalMilliseconds;
        });
    }
}
'@

$standInController = @'
# Stands in for prepare-xbla.ps1 on the setup page, by SLTEST_XBLA_MODE:
#   hung    proves its identity, reports "running", ignores skip.request
#   decoy   names another live PowerShell process (SLTEST_XBLA_DECOY) in
#           controller.txt, as a reused process id would, then ends
#   claims  proves its identity and takes promotion.token (as a controller
#           that has begun putting artwork in place), still reporting
#           "running"; ignores skip.request, then fails after 45 s
# The unproved modes stay alive and keep rewriting status.txt, but give setup
# a controller record it cannot authenticate, and log to <pids file>.standin.txt:
#   unproved-time    its own id with a creation time that is not its own
#   unproved-pid     the id of a process that has ended (SLTEST_XBLA_DEADPID)
#   unproved-silent  no controller record and no status at all for 100 s
#     These ignore skip.request and keep working until setup holds the token
#     (or 240 s pass), then try to take it, as a controller that finished
#     converting would before its first rename; taken, they write a marker
#     into player data's XBLA textures.
#   unproved-claims  an unproved record; takes the token at once, then fails
#                    after 60 s
param([string]$Rom, [string]$Archive, [string]$PlayerData, [string]$ControlDir, [string]$Token)
$mode = $env:SLTEST_XBLA_MODE
Add-Content -LiteralPath $env:SLTEST_XBLA_PIDS -Value "$mode-controller $PID"
Add-Type -TypeDefinition @"
PROCTIMES
"@
$enc = New-Object System.Text.UTF8Encoding($true)
function Status([string]$state, [string]$message, [string]$elapsed = 'Elapsed: less than a minute') {
    try {
        [IO.File]::WriteAllLines((Join-Path $ControlDir 'status.txt'), [string[]]@("state|$state", "title|A $mode stand-in controller",
            'detail|Synthetic.', 'position|1', 'total|4', 'eta|Approximate time remaining: estimating (shown after a few steps finish)',
            "elapsed|$elapsed", "message|$message"), $enc)
    } catch { }
}
$standinLog = "$env:SLTEST_XBLA_PIDS.standin.txt"
function Note([string]$text) { Add-Content -LiteralPath $standinLog -Value $text }
$tokenPath = Join-Path $ControlDir 'promotion.token'
$setupHolds = Join-Path $ControlDir 'promotion.setup'
function Get-Token {
    try { [IO.File]::Move($tokenPath, (Join-Path $ControlDir 'promotion.controller')); return $true } catch { return $false }
}
if ($mode -eq 'decoy') {
    [IO.File]::WriteAllLines((Join-Path $ControlDir 'controller.txt'), [string[]]@("$Token $env:SLTEST_XBLA_DECOY $([SlTestProcTimes]::Self())"), $enc)
    Status 'running' ''
    exit 0
}
if ($mode -like 'unproved-*') {
    $self = [SlTestProcTimes]::Self()
    if ($mode -eq 'unproved-pid') { $record = "$Token $env:SLTEST_XBLA_DEADPID $self" } else { $record = "$Token $PID $($self + 1)" }
    if ($mode -ne 'unproved-silent') {
        [IO.File]::WriteAllLines((Join-Path $ControlDir 'controller.txt'), [string[]]@($record), $enc)
        Note "record: $record"
    }
    if ($mode -eq 'unproved-claims') {
        if (Get-Token) { Note 'token taken at once' } else { Note 'token refused at once' }
        for ($i = 0; $i -lt 60; $i++) { Status 'running' '' "Elapsed: $i s"; Start-Sleep -Seconds 1 }
        Status 'failed' 'synthetic failure while putting artwork in place'
        Note 'ended normally'
        exit 1
    }
    $quietUntil = [DateTime]::UtcNow.AddSeconds(100)
    $deadline = [DateTime]::UtcNow.AddSeconds(240)
    for ($n = 0; [DateTime]::UtcNow -lt $deadline; $n++) {
        if ($mode -eq 'unproved-silent') { if ([DateTime]::UtcNow -ge $quietUntil) { break } }
        elseif ((Test-Path -LiteralPath $setupHolds) -or -not (Test-Path -LiteralPath $tokenPath)) { break }
        elseif ($n % 10 -eq 0) { Status 'running' '' "Elapsed: $($n / 10) s" }
        Start-Sleep -Milliseconds 100
    }
    # Converting has finished: the moment before a controller's first rename.
    if (Get-Token) {
        Note 'token taken'
        New-Item -ItemType Directory -Force -Path (Join-Path $PlayerData 'assets\texpacks\xbla') | Out-Null
        [IO.File]::WriteAllText((Join-Path $PlayerData 'assets\texpacks\xbla\promoted-by-standin.sltx'), 'promoted')
    } else { Note 'token refused' }
    Note 'ended normally'
    exit 0
}
[IO.File]::WriteAllLines((Join-Path $ControlDir 'controller.txt'), [string[]]@("$Token $PID $([SlTestProcTimes]::Self())"), $enc)
if ($mode -eq 'claims') { if (-not (Get-Token)) { Note 'token refused' } }
Status 'running' ''
if ($mode -eq 'claims') {
    Start-Sleep -Seconds 45
    Status 'failed' 'synthetic failure while putting artwork in place'
    exit 1
}
Start-Sleep -Seconds 900
'@.Replace('PROCTIMES', $procTimesCode)

function Get-DeskWindows {
    foreach ($l in [SlTestDesk]::Windows()) {
        $a = $l.Split('|', 6)
        [pscustomobject]@{ Hwnd = [long]$a[0]; Top = [long]$a[1]; Class = $a[2]; Enabled = ($a[3] -eq '1'); Visible = ($a[4] -eq '1'); Text = $a[5] }
    }
}
function Find-DeskControl([string]$text) {
    @(Get-DeskWindows | Where-Object { $_.Hwnd -ne $_.Top -and $_.Visible -and $_.Text -eq $text }) | Select-Object -First 1
}
function Find-DeskQuestion([string]$like) {
    # A visible top-level window, other than the wizard, whose own or child text matches.
    $w = @(Get-DeskWindows)
    $wizardTops = @($w | Where-Object { $_.Text -eq 'Skip XBLA artwork' } | ForEach-Object { $_.Top })
    $hit = @($w | Where-Object { $_.Top -notin $wizardTops -and $_.Text -like $like }) | Select-Object -First 1
    if ($hit) { [pscustomobject]@{ Hwnd = $hit.Top; Text = (@($w | Where-Object { $_.Top -eq $hit.Top -and $_.Text } | ForEach-Object { $_.Text }) -join ' / ') } }
}
function Save-DeskWindows([string]$name) {
    $f = Join-Path $WorkDir "page-$name.windows.txt"
    try { [IO.File]::WriteAllLines($f, [string[]]@([SlTestDesk]::Windows())) } catch { [IO.File]::WriteAllText($f, $_.Exception.Message) }
}
function Start-PageSetup([string]$name, [string]$pd, [string]$mode, [string]$script, [string]$exe, [string]$extra) {
    if (-not $exe) { $exe = $setup }
    $tmp = Join-Path $WorkDir "page-$name-tmp"
    New-Item -ItemType Directory -Path $tmp | Out-Null
    $s = [pscustomobject]@{ Name = $name; PlayerData = $pd; Tmp = $tmp; Started = [DateTime]::UtcNow
        Result = (Join-Path $WorkDir "page-$name.result.txt"); Log = (Join-Path $WorkDir "page-$name.setup.log")
        Pids = (Join-Path $WorkDir "page-$name.pids.txt"); Process = $null }
    [IO.File]::WriteAllText($s.Pids, '')
    $env:SLTEST_XBLA_MODE = $mode
    $env:SLTEST_XBLA_PIDS = $s.Pids
    $saved = @($env:TEMP, $env:TMP)
    $env:TEMP = $tmp; $env:TMP = $tmp
    try {
        $cmd = "`"$exe`" /LOG=`"$($s.Log)`" /SHELL=`"$shell`" /SCRIPT=`"$script`" /ROM=`"$rom`" /ARCHIVE=`"$archive`" " +
               "/PLAYERDATA=`"$pd`" /RESULT=`"$($s.Result)`""
        if ($extra) { $cmd += " $extra" }
        $id = [SlTestDesk]::Start($cmd, $WorkDir)
    } finally { $env:TEMP = $saved[0]; $env:TMP = $saved[1] }
    $s.Process = Get-Process -Id $id
    $null = $s.Process.Handle
    $script:started.Add([pscustomobject]@{ Process = $s.Process; Pids = $s.Pids })
    # With every other page disabled, setup still opens on its Ready page.
    $script:install = $null
    $ready = Wait-Until { $script:install = Find-DeskControl '&Install'; [bool]$script:install } 60
    if ($ready) { $null = [SlTestDesk]::Click($script:install.Hwnd) } else { Save-DeskWindows "$name-ready" }
    $s
}
function Stop-PageSetup($s) {
    # Only this case's setup, its child (setup.tmp) and the recorded test processes.
    $ids = @($s.Process.Id) + @(Get-CimInstance Win32_Process -Filter "ParentProcessId=$($s.Process.Id)" | ForEach-Object { [int]$_.ProcessId })
    $ids += @(Get-PagePids $s | ForEach-Object { $_.Id })
    foreach ($id in $ids) { Stop-Process -Id $id -Force -ErrorAction SilentlyContinue }
}
function Get-PagePids($s) { Read-PidFile $s.Pids }
function Complete-PageCase($s, [int]$seconds) {
    $done = $s.Process.WaitForExit($seconds * 1000)
    if (-not $done) { Save-DeskWindows $s.Name; Stop-PageSetup $s }
    $text = Read-Shared $s.Result
    $log = Read-Shared $s.Log
    $s | Add-Member -NotePropertyName Done -NotePropertyValue $done
    $s | Add-Member -NotePropertyName Exit -NotePropertyValue $(if ($done) { $s.Process.ExitCode } else { -999 })
    $s | Add-Member -NotePropertyName Report -NotePropertyValue $text
    $s | Add-Member -NotePropertyName SetupLog -NotePropertyValue $log
    $s | Add-Member -NotePropertyName Seconds -NotePropertyValue ([math]::Round(([DateTime]::UtcNow - $s.Started).TotalSeconds, 1))
    $line = "page-$($s.Name) exit=$($s.Exit) seconds=$($s.Seconds) report=[$($text.Trim() -replace '\r?\n', '; ')]"
    # Write-Host: this function's output is the case object its callers test.
    $results.Add($line); Write-Host "  $line"
    $s
}
function Assert-PageLeftovers($s) {
    $n = $s.Name
    $pids = @(Get-PagePids $s)
    $null = Wait-Until { @($pids | Where-Object { Alive $_.Id }).Count -eq 0 } 10
    $alive = @($pids | Where-Object { Alive $_.Id })
    Check ($alive.Count -eq 0) "page-${n}: none of the $($pids.Count) recorded processes is still running$(if ($alive.Count) { ' (alive: ' + (($alive | ForEach-Object { "$($_.Name) $($_.Id)" }) -join ', ') + ')' })"
    foreach ($p in $alive) { Stop-Process -Id $p.Id -Force -ErrorAction SilentlyContinue }
    $runs = @(Get-ChildItem -LiteralPath (Join-Path $s.PlayerData 'cache\xbla-preparation') -Directory -Filter 'run-*' -ErrorAction SilentlyContinue)
    Check ($runs.Count -eq 0) "page-${n}: the run folder is removed"
    $left = @(Get-ChildItem -LiteralPath $s.Tmp -Force -ErrorAction SilentlyContinue)
    Check ($left.Count -eq 0) "page-${n}: setup removed its temporary folder (control files included)"
}
function Invoke-QuestionAnswer([string]$name, [string]$what, [string]$answer) {
    # Sets $script:answered. Inno's question is its own window (TTaskDialogForm)
    # with real buttons, so the answer is a click on one of them.
    $script:answered = $false
    $script:q = $null
    $seen = Wait-Until { $script:q = Find-DeskQuestion '*Skip XBLA artwork[?]*'; [bool]$script:q } 15
    Check $seen "page-${name}: $what asks to skip ($(if ($script:q) { $script:q.Text }))"
    if (-not $seen) { Save-DeskWindows "$name-question"; return }
    $button = @(Get-DeskWindows | Where-Object { $_.Top -eq $script:q.Hwnd -and $_.Text -eq $answer -and $_.Visible -and $_.Enabled }) | Select-Object -First 1
    Check ([bool]$button) "page-${name}: the question offers $answer"
    if (-not $button) { Save-DeskWindows "$name-answer"; return }
    $null = [SlTestDesk]::Click($button.Hwnd)
    $script:answered = Wait-Until { -not (Find-DeskQuestion '*Skip XBLA artwork[?]*') } 15
    Check $script:answered "page-${name}: the question closes after $answer"
}

# ---- after the page: what setup says and whether it offers to start Sightline ----------
# test-xblaoutcome.exe reports a failure the way sightline.iss does and shows the
# Finish page with sightline.iss's start entry (flags and Check), which runs
# standin-game.ps1; that records its start in SLTEST_GAME_MARK. Player data
# without config.ini is a new installation; with one, an upgrade (setup leaves it as
# it is). Returns the case with Box (the failure message, if any), RunList (the
# report's runlist= count) and Launched.
function Invoke-OutcomeCase([string]$name, [string]$pd, [string]$mode, [string]$script, [scriptblock]$during) {
    $mark = Join-Path $WorkDir "outcome-$name.game.txt"
    $env:SLTEST_GAME_MARK = $mark
    try { $s = Start-PageSetup "outcome-$name" $pd $mode $script $script:outcomeSetup "/GAME=`"$script:game`"" }
    finally { Remove-Item Env:\SLTEST_GAME_MARK -ErrorAction SilentlyContinue }
    if ($during) { & $during $s }
    $script:obox = $null; $script:ofin = $null
    $null = Wait-Until { $script:obox = Find-DeskQuestion '*XBLA artwork could not be prepared*'; $script:ofin = Find-DeskControl '&Finish'; [bool]$script:obox -or [bool]$script:ofin } 180
    $box = ''
    if ($script:obox) {
        $box = $script:obox.Text -replace '\r?\n', ' '
        $ok = @(Get-DeskWindows | Where-Object { $_.Top -eq $script:obox.Hwnd -and $_.Visible -and $_.Enabled -and ($_.Text -eq 'OK' -or $_.Text -eq '&OK') }) | Select-Object -First 1
        if ($ok) { $null = [SlTestDesk]::Click($ok.Hwnd) } else { Save-DeskWindows "outcome-$name-box" }
        $null = Wait-Until { $script:ofin = Find-DeskControl '&Finish'; [bool]$script:ofin } 30
    }
    Save-DeskWindows "outcome-$name-finished"
    if ($script:ofin) { $null = [SlTestDesk]::Click($script:ofin.Hwnd) }
    $s = Complete-PageCase $s 30
    $launched = Wait-Until { Test-Path -LiteralPath $mark } 15
    $runList = [regex]::Match($s.Report, '(?m)^runlist=(\d+)').Groups[1].Value
    $s | Add-Member -NotePropertyName Box -NotePropertyValue $box
    $s | Add-Member -NotePropertyName Finished -NotePropertyValue ([bool]$script:ofin)
    $s | Add-Member -NotePropertyName RunList -NotePropertyValue $runList
    $s | Add-Member -NotePropertyName Launched -NotePropertyValue $launched
    Write-Host "  outcome-$name box=[$box] runlist=$runList launched=$launched"
    $s
}
function New-OutcomeData([string]$name, [string]$config) {
    # $config: empty for a new installation (no config.ini), else its text.
    $pd = New-PlayerData "outcome-$name" $true
    $ini = Join-Path $pd 'config.ini'
    if (-not $config) { Remove-Item -LiteralPath $ini } else { [IO.File]::WriteAllText($ini, $config) }
    $pd
}
function Invoke-OutcomeCases([string]$standIn) {
    $skip = {
        param($s)
        $ok = Wait-Until { $script:btn = Find-DeskControl 'Skip XBLA artwork'; [bool]$script:btn -and @(Get-PagePids $s | Where-Object { $_.Name -eq 'textures-grandchild' }).Count -eq 1 } 60
        Check $ok "$($s.Name): the conversion is running when Skip is clicked"
        if ($ok) {
            $null = [SlTestDesk]::Click($script:btn.Hwnd)
            Invoke-QuestionAnswer $s.Name 'the Skip button' '&Yes'
        }
    }
    $xblaConfig = "version=1`r`npresentation=2`r`naspect_ratio=1`r`n"
    $noStart = 'Sightline is not started when setup closes'

    # ---- 20. a new installation that prepares XBLA artwork starts Sightline ---------------
    $pd = New-OutcomeData 'first-ready' $null
    $s = Invoke-OutcomeCase 'first-ready' $pd 'success' $controller $null
    Check ($s.Report -match '(?m)^result=0\r?$' -and -not $s.Box) 'outcome-first-ready: ready, no failure message'
    Check ($s.Report -match '(?m)^start=1\r?$' -and $s.RunList -eq '1' -and $s.Launched) "outcome-first-ready: the Finish page offers Start Sightline and it starts (runlist $($s.RunList))"
    Assert-PageLeftovers $s

    # ---- 21. a new installation whose preparation fails ----------------------------------
    $pd = New-OutcomeData 'first-fail' $null
    $before = Snapshot $pd
    $s = Invoke-OutcomeCase 'first-fail' $pd 'fail-textures' $controller $null
    Check ($s.Report -match '(?m)^result=1\r?$' -and $s.Box -like '*Sightline starts with Original artwork.*' -and $s.Box -notlike '*still select XBLA*' -and
           $s.Box -notlike '*mix of both*' -and $s.Box -like '*Details: The conversion stopped with exit code 1.*') 'outcome-first-fail: says Sightline starts with Original artwork, no mixed-artwork warning, with the details'
    Check ($s.Box -like "*$noStart*" -and $s.Report -match '(?m)^start=0\r?$' -and $s.Finished -and $s.RunList -eq '0' -and -not $s.Launched) "outcome-first-fail: Start Sightline is not offered and nothing starts (runlist $($s.RunList))"
    Check ((Snapshot $pd) -ceq $before) 'outcome-first-fail: player data byte-identical'
    Assert-PageLeftovers $s

    # ---- 22. an upgrade whose settings select XBLA; the preparation fails before promotion ---
    $pd = New-OutcomeData 'upgrade-fail' $xblaConfig
    $before = Snapshot $pd
    $s = Invoke-OutcomeCase 'upgrade-fail' $pd 'fail-textures' $controller $null
    Check ($s.Report -match '(?m)^result=1\r?$' -and $s.Box -like '*Your settings still select XBLA artwork. Nothing this run prepared was put in place, so any XBLA artwork prepared earlier is unchanged.*' -and
           $s.Box -notlike '*will use Original*' -and $s.Box -notlike '*starts with*') 'outcome-upgrade-fail: says XBLA is still selected and the earlier XBLA artwork is unchanged; no fallback claim'
    Check ($s.Box -like "*$noStart*" -and $s.Report -match '(?m)^start=0\r?$' -and $s.Finished -and $s.RunList -eq '0' -and -not $s.Launched) "outcome-upgrade-fail: Start Sightline is not offered and nothing starts (runlist $($s.RunList))"
    Check ((Snapshot $pd) -ceq $before) 'outcome-upgrade-fail: config.ini and player data byte-identical'
    Assert-PageLeftovers $s

    # ---- 23. an upgrade selecting XBLA (retired "textures" key); promotion had begun --------
    # The proved stand-in takes the promotion token and fails at 45 s.
    $pd = New-OutcomeData 'upgrade-mixed' "version=1`r`n# an older file`r`ntextures=2`r`n"
    $before = Snapshot $pd
    $s = Invoke-OutcomeCase 'upgrade-mixed' $pd 'claims' $standIn $null
    Check ($s.Report -match '(?m)^result=1\r?$' -and $s.Box -like '*Your settings still select XBLA artwork, and the XBLA artwork folders may now hold earlier artwork, new artwork or a mix of both.*' -and
           $s.Box -like '*open Sightline Launcher from the Start menu and set Presentation to Original or Community HD*' -and $s.Box -like '*Details: synthetic failure while putting artwork in place*') 'outcome-upgrade-mixed: warns of mixed artwork and gives the launcher step'
    Check ($s.Report -match '(?m)^start=0\r?$' -and $s.Finished -and $s.RunList -eq '0' -and -not $s.Launched) "outcome-upgrade-mixed: Start Sightline is not offered and nothing starts (runlist $($s.RunList))"
    Check ((Snapshot $pd) -ceq $before) 'outcome-upgrade-mixed: config.ini byte-identical (the stand-in moves nothing)'
    Assert-PageLeftovers $s

    # ---- 24. a new installation; promotion had begun ------------------------------------------
    $pd = New-OutcomeData 'first-mixed' $null
    $s = Invoke-OutcomeCase 'first-mixed' $pd 'claims' $standIn $null
    Check ($s.Report -match '(?m)^result=1\r?$' -and $s.Box -like '*Sightline starts with Original artwork. The XBLA artwork folders may now hold earlier artwork, new artwork or a mix of both, so do not switch to XBLA*') 'outcome-first-mixed: names the starting artwork and warns against switching to XBLA'
    Check ($s.Report -match '(?m)^start=0\r?$' -and $s.RunList -eq '0' -and -not $s.Launched) 'outcome-first-mixed: Start Sightline is not offered and nothing starts'
    Assert-PageLeftovers $s

    # ---- 25./26. Skip keeps the offer to start Sightline (new installation and upgrade) ------
    foreach ($case in @(@('first-skip', $null), @('upgrade-skip', $xblaConfig))) {
        $name = $case[0]
        $pd = New-OutcomeData $name $case[1]
        $before = Snapshot $pd
        $s = Invoke-OutcomeCase $name $pd 'hang-textures' $controller $skip
        Check ($s.Report -match '(?m)^result=3\r?$' -and -not $s.Box) "outcome-${name}: skipped, no failure message"
        Check ($s.Report -match '(?m)^start=1\r?$' -and $s.RunList -eq '1' -and $s.Launched) "outcome-${name}: the Finish page offers Start Sightline and it starts (runlist $($s.RunList))"
        Check ((Snapshot $pd) -ceq $before) "outcome-${name}: player data byte-identical$(if ($case[1]) { ', config.ini still selecting XBLA' })"
        Assert-PageLeftovers $s
    }
}

function Invoke-PageCases {
    if (-not (Test-Path -LiteralPath $InnoCompiler -PathType Leaf)) { throw "Inno Setup compiler is missing: $InnoCompiler" }
    Add-Type -TypeDefinition $deskCode
    $setupDir = Join-Path $WorkDir 'setup'
    New-Item -ItemType Directory -Path $setupDir | Out-Null
    & $InnoCompiler /Q "/O$setupDir" (Join-Path $PSScriptRoot 'installer\test-xblaprep.iss')
    Check ($LASTEXITCODE -eq 0) 'page: test-xblaprep.iss compiles with the installer''s xblaprep.iss'
    $script:setup = Join-Path $setupDir 'test-xblaprep.exe'
    if (-not (Test-Path -LiteralPath $script:setup)) { return }
    & $InnoCompiler /Q /DOutcomeTest "/O$setupDir" (Join-Path $PSScriptRoot 'installer\test-xblaprep.iss')
    Check ($LASTEXITCODE -eq 0) 'page: test-xblaprep.iss compiles as the outcome test (failure report and Finish page start entry)'
    $script:outcomeSetup = Join-Path $setupDir 'test-xblaoutcome.exe'
    $script:game = Join-Path $WorkDir 'standin-game.ps1'
    [IO.File]::WriteAllText($script:game, "[IO.File]::AppendAllText(`$env:SLTEST_GAME_MARK, `"started `$PID`r`n`")`r`n")
    $standIn = Join-Path $WorkDir 'standin-controller.ps1'
    [IO.File]::WriteAllText($standIn, $standInController)
    [SlTestDesk]::Create('sl-xbla-test-' + [guid]::NewGuid().ToString('N').Substring(0, 12))
    try {
        # ---- 11. the page prepares artwork and setup finishes -------------------------
        $pd = New-PlayerData 'page-success' $true
        $s = Complete-PageCase (Start-PageSetup 'success' $pd 'success' $controller) 120
        Check ($s.Done -and $s.Exit -eq 0) "page-success: setup finished on its own (exit $($s.Exit))"
        Check ($s.Report -match '(?m)^result=0\r?$') 'page-success: the page reports XBLA artwork ready'
        Check ([IO.File]::ReadAllText((Join-Path $pd 'assets\texpacks\xbla\0008.sltx')) -eq 'new texture') 'page-success: new textures in place'
        Check ($s.SetupLog -match 'XBLA: .*progress 6 of 6' -and $s.SetupLog -match 'XBLA: result 0') 'page-success: the controller log is copied into the setup log'
        Assert-PageLeftovers $s

        # ---- 12. Cancel and close ask instead; Skip stops a running conversion --------
        $pd = New-PlayerData 'page-skip' $true
        $before = Snapshot $pd
        $s = Start-PageSetup 'skip' $pd 'slow-hang-assets' $controller
        $script:btn = $null
        $shown = Wait-Until { $script:btn = Find-DeskControl 'Skip XBLA artwork'; [bool]$script:btn } 60
        Check $shown 'page-skip: the page shows a "Skip XBLA artwork" button'
        if (-not $shown) { Save-DeskWindows 'skip'; Stop-PageSetup $s; return }
        $wizard = @(Get-DeskWindows | Where-Object { $_.Hwnd -eq $script:btn.Top })[0]
        Check ($wizard.Enabled -and $script:btn.Enabled) "page-skip: the wizard window and the button accept input (wizard $($wizard.Enabled), button $($script:btn.Enabled))"
        $est = Wait-Until { [bool](Find-DeskControl 'Approximate time remaining: estimating (shown after a few steps finish)') } 30
        Check $est 'page-skip: before enough progress the page says the time remaining is being estimated'
        $pings = @(1..5 | ForEach-Object { [SlTestDesk]::Ping($wizard.Hwnd); Start-Sleep -Milliseconds 300 })
        Check (@($pings | Where-Object { $_ -lt 0 -or $_ -gt 1000 }).Count -eq 0) "page-skip: the wizard answers window messages while converting ($($pings -join ', ') ms)"
        Save-DeskWindows 'skip-running'
        $cancel = Find-DeskControl 'Cancel'
        $routed = 0
        if ($cancel -and $cancel.Enabled) {
            $null = [SlTestDesk]::Click($cancel.Hwnd)
            Invoke-QuestionAnswer 'skip' 'Cancel' '&No'
            if ($script:answered) { $routed++ }
        } else {
            Write-Output "  page-skip: measured: the wizard's Cancel button is $(if ($cancel) { 'disabled' } else { 'not shown' }) during this step"
        }
        # The title bar's close button.
        $null = [SlTestDesk]::PostClose($wizard.Hwnd)
        Start-Sleep -Seconds 3
        if (Find-DeskQuestion '*Skip XBLA artwork[?]*') {
            Invoke-QuestionAnswer 'skip' 'closing the window' '&No'
            if ($script:answered) { $routed++ }
        } else {
            Write-Output '  page-skip: measured: closing the window during this step neither asks nor ends setup'
        }
        Check (-not $s.Process.HasExited -and [bool](Find-DeskControl 'Skip XBLA artwork')) 'page-skip: closing the window ends neither setup nor the page'
        $null = [SlTestDesk]::Click((Find-DeskControl 'Skip XBLA artwork').Hwnd)
        Invoke-QuestionAnswer 'skip' 'the Skip button' '&No'
        Check (-not $s.Process.HasExited -and (Find-DeskControl 'Skip XBLA artwork').Enabled) 'page-skip: answering No keeps setup running and Skip available'
        $script:eta = $null
        $measured = Wait-Until { $script:eta = @(Get-DeskWindows | Where-Object { $_.Visible -and $_.Text -match '^Approximate time remaining: (about|less than)' }) | Select-Object -First 1; [bool]$script:eta } 150
        Check $measured "page-skip: a measured estimate replaces it once steps finish ($(if ($script:eta) { $script:eta.Text }))"
        $elapsed = @(Get-DeskWindows | Where-Object { $_.Visible -and $_.Text -like 'Elapsed: *' }) | Select-Object -First 1
        Check ([bool]$elapsed) "page-skip: elapsed time is shown ($(if ($elapsed) { $elapsed.Text }))"
        $nested = Wait-Until { @(Get-PagePids $s | Where-Object { $_.Name -eq 'assets-grandchild' }).Count -eq 1 } 60
        Check $nested 'page-skip: the nested grandchild started'
        Save-DeskWindows 'skip-estimate'
        $script:btn = Find-DeskControl 'Skip XBLA artwork'
        $null = [SlTestDesk]::Click($script:btn.Hwnd)
        $t0 = [DateTime]::UtcNow
        Invoke-QuestionAnswer 'skip' 'the Skip button' '&Yes'
        $s = Complete-PageCase $s 90
        $stop = [math]::Round(([DateTime]::UtcNow - $t0).TotalSeconds, 1)
        Check ($s.Done -and $s.Exit -eq 0 -and $s.Report -match '(?m)^result=3\r?$') "page-skip: setup finished with XBLA skipped, $stop s after the click"
        Check ($stop -lt 30) "page-skip: skipped promptly ($stop s)"
        Check (@([regex]::Matches($s.Report, '(?m)^cancel=1\r?$')).Count -eq $routed -and $s.Report -notmatch '(?m)^cancel=0') "page-skip: every Cancel/close during the step was handled by the page ($routed)"
        Check ($s.SetupLog -match 'XBLA: skip requested' -and $s.SetupLog -match 'XBLA: result 3') 'page-skip: the setup log records the skip'
        Check ((Snapshot $pd) -ceq $before) 'page-skip: player data byte-identical, earlier XBLA artwork kept'
        Assert-PageLeftovers $s

        # ---- 13. a controller that ignores the skip is ended by setup -----------------
        $pd = New-PlayerData 'page-forced' $true
        $before = Snapshot $pd
        $s = Start-PageSetup 'forced' $pd 'hung' $standIn
        $shown = Wait-Until { $script:btn = Find-DeskControl 'Skip XBLA artwork'; [bool]$script:btn -and @(Get-PagePids $s).Count -ge 1 -and [bool](Find-DeskControl 'A hung stand-in controller') } 60
        Check $shown 'page-forced: the page shows the running stand-in'
        if (-not $shown) { Save-DeskWindows 'forced'; Stop-PageSetup $s; return }
        $null = [SlTestDesk]::Click($script:btn.Hwnd)
        $t0 = [DateTime]::UtcNow
        Invoke-QuestionAnswer 'forced' 'the Skip button' '&Yes'
        $s = Complete-PageCase $s 90
        $stop = [math]::Round(([DateTime]::UtcNow - $t0).TotalSeconds, 1)
        Check ($s.Done -and $s.Exit -eq 0 -and $s.Report -match '(?m)^result=3\r?$') "page-forced: setup finished with XBLA skipped ($stop s after the click)"
        Check ($stop -ge 29 -and $stop -lt 50) "page-forced: setup waited about 30 s for the controller, then ended it ($stop s)"
        Check ($s.SetupLog -match 'did not stop within 30 s of the skip') 'page-forced: the setup log says setup ended it'
        Check ((Snapshot $pd) -ceq $before) 'page-forced: player data byte-identical'
        Check (@(Get-PagePids $s | Where-Object { $_.Name -eq 'hung-controller' }).Count -eq 1) 'page-forced: the stand-in recorded its process (checked below)'
        Assert-PageLeftovers $s

        # ---- 14. a reused process id: setup must not end a process it cannot prove -------
        # The stand-in names another live PowerShell process (the decoy) and ends, as
        # if its id had been reused; only the recorded creation time differs.
        $decoy = Start-Process -FilePath $shell -ArgumentList '-NoProfile', '-Command', 'Start-Sleep -Seconds 600' -WindowStyle Hidden -PassThru
        $null = $decoy.Handle
        $env:SLTEST_XBLA_DECOY = $decoy.Id
        try {
            $pd = New-PlayerData 'page-decoy' $true
            $before = Snapshot $pd
            $s = Start-PageSetup 'decoy' $pd 'decoy' $standIn
            $shown = Wait-Until { $script:btn = Find-DeskControl 'Skip XBLA artwork'; [bool]$script:btn -and [bool](Find-DeskControl 'A decoy stand-in controller') } 60
            Check $shown 'page-decoy: the page shows the stand-in''s status'
            if ($shown) {
                $null = [SlTestDesk]::Click($script:btn.Hwnd)
                Invoke-QuestionAnswer 'decoy' 'the Skip button' '&Yes'
            }
            $s = Complete-PageCase $s 150
            Check ($s.Done -and $s.Exit -eq 0 -and $s.Report -match '(?m)^result=3\r?$') "page-decoy: setup finished with XBLA skipped ($($s.Seconds) s)"
            Check (-not $decoy.HasExited) 'page-decoy: the process named by the reused id is still running'
            Check ($s.SetupLog -match 'could not be proved to be this preparation' -and $s.SetupLog -notmatch 'setup ends it') 'page-decoy: the setup log says it was not proved and setup did not end it'
            Check ((Snapshot $pd) -ceq $before) 'page-decoy: player data byte-identical'
        } finally {
            Stop-Process -Id $decoy.Id -Force -ErrorAction SilentlyContinue
            Remove-Item Env:\SLTEST_XBLA_DECOY -ErrorAction SilentlyContinue
        }

        # ---- 15. promotion has begun: a skip is neither forced nor reported ---------------
        # The stand-in holds the promotion token while its status still reads "running" (the
        # moment between setup's last status read and a force stop), then fails.
        $pd = New-PlayerData 'page-claims' $true
        $s = Start-PageSetup 'claims' $pd 'claims' $standIn
        $shown = Wait-Until { $script:btn = Find-DeskControl 'Skip XBLA artwork'; [bool]$script:btn -and [bool](Find-DeskControl 'A claims stand-in controller') } 60
        Check $shown 'page-claims: the page shows the stand-in''s status'
        if ($shown) {
            $null = [SlTestDesk]::Click($script:btn.Hwnd)
            Invoke-QuestionAnswer 'claims' 'the Skip button' '&Yes'
        }
        $s = Complete-PageCase $s 120
        Check ($s.Done -and $s.Exit -eq 0 -and $s.Report -match '(?m)^result=1\r?$') "page-claims: reported as failed, not skipped ($($s.Seconds) s)"
        Check ($s.SetupLog -match 'putting artwork in place; setup waits for it and does not end it' -and $s.SetupLog -notmatch 'setup ends it') 'page-claims: setup found the claim taken and did not end the controller'
        Check ($s.SetupLog -match 'not reported as skipped') 'page-claims: the setup log says why it is not a skip'
        Check ($s.Report -match 'synthetic failure while putting artwork in place') 'page-claims: the controller''s own failure message is passed on'
        Check ((Read-Shared $s.Pids) -match 'claims-controller' -and @(Get-PagePids $s | Where-Object { Alive $_.Id }).Count -eq 0) 'page-claims: the stand-in ended on its own'

        # ---- 16./17. a live controller whose record setup cannot authenticate ---------------
        # The stand-in keeps working and ignores the skip; its record names itself with a
        # creation time that is not its own (16), or a process that has ended (17). Setup
        # must hold the promotion token before it reports a skip, and end no process; the
        # stand-in then tries to take the token as a controller would before promotion.
        $dead = Start-Process -FilePath cmd.exe -ArgumentList '/c', 'exit' -WindowStyle Hidden -PassThru
        $null = $dead.Handle; $dead.WaitForExit()
        $env:SLTEST_XBLA_DEADPID = $dead.Id
        try {
            foreach ($case in @(@('unproved-time', 'could not be proved to be this preparation'), @('unproved-pid', 'could not be (opened|proved)'))) {
                $name = $case[0]
                $pd = New-PlayerData "page-$name" $true
                $before = Snapshot $pd
                $s = Start-PageSetup $name $pd $name $standIn
                $slogPath = "$($s.Pids).standin.txt"
                $shown = Wait-Until { $script:btn = Find-DeskControl 'Skip XBLA artwork'; [bool]$script:btn -and [bool](Find-DeskControl "A $name stand-in controller") } 60
                Check $shown "page-${name}: the page shows the live stand-in's status"
                $standinIds = @(Get-PagePids $s | Where-Object { $_.Name -eq "$name-controller" })
                Check ($standinIds.Count -eq 1 -and (Alive $standinIds[0].Id)) "page-${name}: the stand-in is running when Skip is clicked"
                if ($shown) {
                    $null = [SlTestDesk]::Click($script:btn.Hwnd)
                    Invoke-QuestionAnswer $name 'the Skip button' '&Yes'
                }
                $s = Complete-PageCase $s 120
                $ended = Wait-Until { (Read-Shared $slogPath) -match 'ended normally' } 30
                $slog = Read-Shared $slogPath
                Check ($s.Done -and $s.Exit -eq 0 -and $s.Report -match '(?m)^result=3\r?$') "page-${name}: setup finished with XBLA skipped ($($s.Seconds) s)"
                $how = [regex]::Match($s.SetupLog, 'process \d+ could not be (opened|proved)[^\r\n]*').Value
                Check ($s.SetupLog -match $case[1]) "page-${name}: the setup log says the record was not authenticated ($how)"
                Check ($s.SetupLog -match 'setup holds the promotion token and does not end any process' -and $s.SetupLog -notmatch 'setup ends it' -and
                       $s.SetupLog -match 'token held by setup 1, by the preparation 0') "page-${name}: setup held the token before reporting the skip and ended no process"
                Check ($ended -and $slog -match '(?m)^token refused\r?$' -and $slog -notmatch 'token taken') "page-${name}: the stand-in kept running past setup's result, was refused the token and ended on its own"
                Check (-not (Test-Path -LiteralPath (Join-Path $pd 'assets\texpacks\xbla\promoted-by-standin.sltx')) -and (Snapshot $pd) -ceq $before) "page-${name}: nothing was put in place after the skip; player data byte-identical"
                Assert-PageLeftovers $s
            }

            # ---- 18. no controller record or status at all (the no-start path) ------------------
            $pd = New-PlayerData 'page-unproved-silent' $true
            $before = Snapshot $pd
            $s = Start-PageSetup 'unproved-silent' $pd 'unproved-silent' $standIn
            $slogPath = "$($s.Pids).standin.txt"
            $s = Complete-PageCase $s 150
            $ended = Wait-Until { (Read-Shared $slogPath) -match 'ended normally' } 60
            $slog = Read-Shared $slogPath
            Check ($s.Done -and $s.Exit -eq 0 -and $s.Report -match '(?m)^result=1\r?$' -and $s.Report -match 'did not start within 90 s, and nothing was put in place') "page-unproved-silent: reported as failed with the reason ($($s.Seconds) s)"
            Check ($s.SetupLog -match 'token held by setup 1, by the preparation 0') 'page-unproved-silent: setup held the token before reporting'
            Check ($ended -and $slog -match '(?m)^token refused\r?$' -and $slog -notmatch 'token taken') 'page-unproved-silent: the late stand-in was refused the token and ended on its own'
            Check ((Snapshot $pd) -ceq $before) 'page-unproved-silent: nothing was put in place later; player data byte-identical'
            Assert-PageLeftovers $s

            # ---- 19. an unproved controller that already holds the token -------------------------
            $pd = New-PlayerData 'page-unproved-claims' $true
            $s = Start-PageSetup 'unproved-claims' $pd 'unproved-claims' $standIn
            $slogPath = "$($s.Pids).standin.txt"
            $shown = Wait-Until { $script:btn = Find-DeskControl 'Skip XBLA artwork'; [bool]$script:btn -and [bool](Find-DeskControl 'A unproved-claims stand-in controller') } 60
            Check $shown 'page-unproved-claims: the page shows the stand-in''s status'
            if ($shown) {
                $null = [SlTestDesk]::Click($script:btn.Hwnd)
                Invoke-QuestionAnswer 'unproved-claims' 'the Skip button' '&Yes'
            }
            $s = Complete-PageCase $s 150
            $ended = Wait-Until { (Read-Shared $slogPath) -match 'ended normally' } 30
            $slog = Read-Shared $slogPath
            Check ($s.Done -and $s.Exit -eq 0 -and $s.Report -match '(?m)^result=1\r?$') "page-unproved-claims: reported as failed, not skipped ($($s.Seconds) s)"
            Check ($s.SetupLog -match 'could not be proved to be this preparation' -and $s.SetupLog -match 'setup waits for it and does not end it' -and
                   $s.SetupLog -match 'not reported as skipped' -and $s.SetupLog -notmatch 'setup ends it' -and
                   $s.SetupLog -match 'token held by setup 0, by the preparation 1') 'page-unproved-claims: setup found the token taken, waited, ended no process and did not report a skip'
            Check ($s.Report -match 'synthetic failure while putting artwork in place') 'page-unproved-claims: the controller''s own failure message is passed on'
            Check ($ended -and $slog -match '(?m)^token taken at once\r?$') 'page-unproved-claims: the stand-in held the token and ended on its own'
            Assert-PageLeftovers $s
        } finally {
            Remove-Item Env:\SLTEST_XBLA_DEADPID -ErrorAction SilentlyContinue
        }
        if (Test-Path -LiteralPath $script:outcomeSetup) { Invoke-OutcomeCases $standIn }
    } finally {
        [SlTestDesk]::Destroy()
    }
}

try {
    if ($Part -ne 'page') {
        # ---- 0. the time-estimate cases --------------------------------------------
        $st = & $shell -NoProfile -ExecutionPolicy Bypass -File $controllerSource -SelfTest
        $stExit = $LASTEXITCODE
        $st | ForEach-Object { Write-Output "  self-test: $_" }
        Check ($stExit -eq 0 -and ($st -join "`n") -match 'all passed') 'prepare-xbla -SelfTest: every time-estimate case passes'

        # ---- 1. success over earlier artwork ------------------------------------------
        $pd = New-PlayerData 'success' $true
        $r = Finish (Start-Controller 'success' $pd 'success') 120
        Record $r 'success'
        Check ($r.Done -and $r.Exit -eq 0 -and $r.Status['state'] -eq 'ready') 'success: exit 0, state ready'
        Check ([IO.File]::ReadAllText((Join-Path $pd 'assets\texpacks\xbla\0008.sltx')) -eq 'new texture') 'success: new textures in place'
        Check (-not (Test-Path -LiteralPath (Join-Path $pd 'assets\texpacks\xbla\1234.sltx'))) 'success: the texture set is replaced as a whole'
        Check ([IO.File]::ReadAllText((Join-Path $pd 'assets\worldassets\xbla\background\dam.slwa')) -eq 'new dam') 'success: new models in place'
        Check ([IO.File]::ReadAllText((Join-Path $pd 'assets\texpacks\community\0008.sltx')) -eq 'community pack') 'success: Community HD untouched'
        Check ([IO.File]::ReadAllText((Join-Path $pd 'cache\xbla-preparation\textures\xbla.stamp')) -eq 'an earlier run') 'success: an earlier run''s cache untouched'
        Check ((Get-Content -Raw (Join-Path $r.Control 'log.txt')) -match 'progress 6 of 6') 'success: progress reached the setup log'
        Check-Leftovers $r 'success'

        # ---- 2. success with no earlier artwork ------------------------------------------
        $pd = New-PlayerData 'fresh' $false
        $r = Finish (Start-Controller 'fresh' $pd 'success') 120
        Record $r 'fresh'
        Check ($r.Exit -eq 0 -and (Test-Path -LiteralPath (Join-Path $pd 'assets\worldassets\xbla\environment.slen'))) 'fresh: prepared into empty player data'
        Check-Leftovers $r 'fresh'

        # ---- 3./4. skip while a nested child is running -----------------------------------
        foreach ($case in @(@('skip-textures', 'hang-textures', 'textures-grandchild'), @('skip-assets', 'hang-assets', 'assets-grandchild'))) {
            $name = $case[0]
            $pd = New-PlayerData $name $true
            $before = Snapshot $pd
            $run = Start-Controller $name $pd $case[1]
            $ready = Wait-Until { @(Test-Pids $run.Control | Where-Object { $_.Name -eq $case[2] }).Count -eq 1 } 60
            Check $ready "${name}: the nested grandchild started"
            $mid = Read-Status $run.Control
            Check ($mid['state'] -eq 'running') "${name}: running before the skip (title [$($mid['title'])], $($mid['position']) of $($mid['total']))"
            if ($name -eq 'skip-assets') {
                Check ([int]$mid['position'] -ge 2 -and [int]$mid['total'] -eq 6) 'skip-assets: progress arrived before the skip'
                Check ($mid['eta'] -like 'Approximate time remaining: *' -and $mid['elapsed'] -like 'Elapsed: *') "skip-assets: the time estimate is labelled ([$($mid['eta'])], [$($mid['elapsed'])])"
            }
            $t0 = [DateTime]::UtcNow
            [IO.File]::WriteAllText((Join-Path $run.Control 'skip.request'), 'skip')
            $r = Finish $run 60
            $stop = [math]::Round(([DateTime]::UtcNow - $t0).TotalSeconds, 1)
            Record $r $name
            Check ($r.Done -and $r.Exit -eq 3 -and $r.Status['state'] -eq 'skipped') "${name}: exit 3, state skipped, $stop s after the request"
            Check ($stop -lt 15) "${name}: stopped promptly ($stop s)"
            Check ((Snapshot $pd) -ceq $before) "${name}: player data byte-identical, earlier XBLA artwork kept"
            Check-Leftovers $r $name
        }

        # ---- 5. skip before the controller starts converting -------------------------------
        $pd = New-PlayerData 'preskip' $true
        $before = Snapshot $pd
        $r = Finish (Start-Controller 'preskip' $pd 'success' -PreSkip) 60
        Record $r 'preskip'
        Check ($r.Exit -eq 3 -and $r.Status['state'] -eq 'skipped') 'preskip: exit 3, state skipped'
        Check (-not (Test-Path -LiteralPath (Join-Path $r.Control 'worker.log'))) 'preskip: no conversion was started'
        Check ((Snapshot $pd) -ceq $before) 'preskip: player data byte-identical'
        Check-Leftovers $r 'preskip'

        # ---- 6./7./8. failures keep the earlier artwork ----------------------------------------
        foreach ($case in @(@('fail-textures', 'fail-textures'), @('fail-assets', 'fail-assets'), @('extra-output', 'extra-output'))) {
            $name = $case[0]
            $pd = New-PlayerData $name $true
            $before = Snapshot $pd
            $r = Finish (Start-Controller $name $pd $case[1]) 120
            Record $r $name
            Check ($r.Exit -eq 1 -and $r.Status['state'] -eq 'failed') "${name}: exit 1, state failed"
            Check ((Snapshot $pd) -ceq $before) "${name}: player data byte-identical"
            Check-Leftovers $r $name
        }

        # ---- 9. a linked artwork folder is refused --------------------------------------------
        $pd = New-PlayerData 'linked' $false
        $elsewhere = Join-Path $WorkDir 'linked-target'
        New-Item -ItemType Directory -Force -Path $elsewhere, (Join-Path $pd 'assets\texpacks') | Out-Null
        [IO.File]::WriteAllText((Join-Path $elsewhere 'keep.sltx'), 'linked content')
        New-Item -ItemType Junction -Path (Join-Path $pd 'assets\texpacks\xbla') -Target $elsewhere | Out-Null
        $r = Finish (Start-Controller 'linked' $pd 'success') 60
        Record $r 'linked'
        Check ($r.Exit -eq 1 -and $r.Status['message'] -match 'linked folder') 'linked: refused before converting'
        Check ((Test-Path -LiteralPath (Join-Path $elsewhere 'keep.sltx')) -and @(Get-ChildItem -LiteralPath $elsewhere).Count -eq 1) 'linked: the link target is untouched'
        Check (-not (Test-Path -LiteralPath (Join-Path $r.Control 'worker.log'))) 'linked: no conversion was started'
        Check-Leftovers $r 'linked'
        [IO.Directory]::Delete((Join-Path $pd 'assets\texpacks\xbla'), $false)

        # ---- 10. the controller itself ends unexpectedly ----------------------------------------
        $pd = New-PlayerData 'killed' $true
        $before = Snapshot $pd
        $run = Start-Controller 'killed' $pd 'hang-textures'
        $ready = Wait-Until { @(Test-Pids $run.Control | Where-Object { $_.Name -eq 'textures-grandchild' }).Count -eq 1 } 60
        Check $ready 'killed: the nested grandchild started'
        Stop-Process -Id $run.Process.Id -Force
        $gone = Wait-Until { @(Test-Pids $run.Control | Where-Object { Alive $_.Id }).Count -eq 0 } 15
        Check $gone 'killed: ending the controller ends every process of the conversion (job closed)'
        Check ((Snapshot $pd) -ceq $before) 'killed: player data outside the run folder byte-identical'
        $left = @(Get-ChildItem -LiteralPath (Join-Path $pd 'cache\xbla-preparation') -Directory -Filter 'run-*')
        Check ($left.Count -eq 1) 'killed: the unfinished run folder is left in the cache (not promoted)'
        foreach ($p in @(Test-Pids $run.Control | Where-Object { Alive $_.Id })) { Stop-Process -Id $p.Id -Force -ErrorAction SilentlyContinue }

        # ---- 11. promotion fails and so does a rename back: the backup is kept ----------------
        # Renames in order: 1 textures -> previous, 2 new textures -> assets, 3 models ->
        # previous, 4 new models -> assets (fails); back: 5 models, 6 new textures, 7 textures (fails).
        $pd = New-PlayerData 'rollback-fail' $true
        $before = Snapshot $pd
        $texBefore = Get-TreeDigest (Join-Path $pd 'assets\texpacks\xbla')
        $modBefore = Get-TreeDigest (Join-Path $pd 'assets\worldassets\xbla')
        $r = Finish (Start-Controller 'rollback-fail' $pd 'success' -FailMoves '4,7') 120
        Record $r 'rollback-fail'
        $runs = @(Get-ChildItem -LiteralPath (Join-Path $pd 'cache\xbla-preparation') -Directory -Filter 'run-*')
        $backup = if ($runs.Count -eq 1) { Join-Path $runs[0].FullName 'previous\texpacks-xbla' } else { '' }
        $log = Read-Shared (Join-Path $r.Control 'log.txt')
        Check ($r.Exit -eq 1 -and $r.Status['state'] -eq 'failed') 'rollback-fail: exit 1, state failed (not ready)'
        Check ($log -match 'rename 4 failed \(test\)' -and $log -match 'rename 7 failed \(test\)') 'rollback-fail: the promotion and one rename back both failed'
        Check ($runs.Count -eq 1 -and $backup -and (Test-Path -LiteralPath $backup)) 'rollback-fail: the run folder and the backup in it are kept'
        Check ($backup -and $r.Status['message'].Contains($backup)) "rollback-fail: the failure names the backup's exact path ($backup)"
        Check ($backup -and (Get-TreeDigest $backup) -ceq $texBefore) 'rollback-fail: the kept backup is byte-identical to the earlier textures'
        Check (-not (Test-Path -LiteralPath (Join-Path $pd 'assets\texpacks\xbla'))) 'rollback-fail: no new or partial textures took the place of the earlier ones'
        Check ((Get-TreeDigest (Join-Path $pd 'assets\worldassets\xbla')) -ceq $modBefore) 'rollback-fail: the earlier models were moved back byte-identical'
        $alive = @(Test-Pids $r.Control | Where-Object { Alive $_.Id })
        Check ($alive.Count -eq 0) 'rollback-fail: no recorded process is still running'

        # ---- 12. the next preparation moves the kept backup back --------------------------------
        $r = Finish (Start-Controller 'rollback-recover' $pd 'fail-textures') 120
        Record $r 'rollback-recover'
        $log = Read-Shared (Join-Path $r.Control 'log.txt')
        Check ($log -match [regex]::Escape("earlier XBLA artwork moved back from $backup")) 'rollback-recover: the next preparation moved the kept textures back before converting'
        Check ((Snapshot $pd) -ceq $before) 'rollback-recover: player data byte-identical to before the failed promotion'
        Check (@(Get-ChildItem -LiteralPath (Join-Path $pd 'cache\xbla-preparation') -Directory -Filter 'run-*').Count -eq 0) 'rollback-recover: the recovered run folder and the failed run''s own folder are removed'

        # ---- 13. promotion fails, every rename back succeeds ---------------------------------------
        $pd = New-PlayerData 'rollback-ok' $true
        $before = Snapshot $pd
        $r = Finish (Start-Controller 'rollback-ok' $pd 'success' -FailMoves '4') 120
        Record $r 'rollback-ok'
        Check ($r.Exit -eq 1 -and $r.Status['state'] -eq 'failed') 'rollback-ok: exit 1, state failed'
        Check ((Snapshot $pd) -ceq $before) 'rollback-ok: earlier artwork moved back, player data byte-identical'
        Check-Leftovers $r 'rollback-ok'

        # ---- 14. setup claimed first: nothing is put in place --------------------------------------
        $pd = New-PlayerData 'setup-claimed' $true
        $before = Snapshot $pd
        $r = Finish (Start-Controller 'setup-claimed' $pd 'success' -PreClaim) 120
        Record $r 'setup-claimed'
        Check ($r.Exit -eq 3 -and $r.Status['state'] -eq 'skipped') 'setup-claimed: a finished conversion is not put in place once setup holds the claim (exit 3)'
        Check ((Read-Shared (Join-Path $r.Control 'log.txt')) -match 'setup stopped waiting for this run') 'setup-claimed: the log says why'
        Check ((Snapshot $pd) -ceq $before) 'setup-claimed: player data byte-identical'
        Check-Leftovers $r 'setup-claimed'

        # ---- 15. earlier run folders: what the next preparation recovers --------------------------
        $pd = New-PlayerData 'stale' $true
        $before = Snapshot $pd
        $cacheRoot = Join-Path $pd 'cache\xbla-preparation'
        $dead = Start-Process -FilePath cmd.exe -ArgumentList '/c', 'exit' -WindowStyle Hidden -PassThru
        $null = $dead.Handle; $dead.WaitForExit()
        function New-StaleRun([string]$token, [string]$marker) {
            $dir = Join-Path $cacheRoot "run-$token"
            New-Item -ItemType Directory -Force -Path (Join-Path $dir 'out\texpacks\xbla') | Out-Null
            [IO.File]::WriteAllText((Join-Path $dir 'out\texpacks\xbla\staged.sltx'), "staged $token")
            if ($marker) { [IO.File]::WriteAllText((Join-Path $dir 'sightline-xbla-run.txt'), $marker) }
            $dir
        }
        # a. ended during promotion: the models folder is in its backup, assets has none
        $a = New-StaleRun 'deadAAAAAAAA' "sightline-xbla-run 2 deadAAAAAAAA $($dead.Id) 1"
        New-Item -ItemType Directory -Path (Join-Path $a 'previous') | Out-Null
        [IO.Directory]::Move((Join-Path $pd 'assets\worldassets\xbla'), (Join-Path $a 'previous\worldassets-xbla'))
        # b. ended with a backup whose folder exists again
        $b = New-StaleRun 'deadBBBBBBBB' "sightline-xbla-run 2 deadBBBBBBBB $($dead.Id) 1"
        New-Item -ItemType Directory -Force -Path (Join-Path $b 'previous\texpacks-xbla') | Out-Null
        [IO.File]::WriteAllText((Join-Path $b 'previous\texpacks-xbla\0008.sltx'), 'an older texture')
        # c. ended before promotion: staged output only
        $c = New-StaleRun 'deadCCCCCCCC' "sightline-xbla-run 2 deadCCCCCCCC $($dead.Id) 1"
        # d. a controller that is still running (this harness, with its own creation time)
        $d = New-StaleRun 'liveDDDDDDDD' "sightline-xbla-run 2 liveDDDDDDDD $PID $([SlTestProcTimes]::Self())"
        # e./f. an older marker format, and no marker
        $e = New-StaleRun 'oldEEEEEEEEE' 'sightline-xbla-run 1 oldEEEEEEEEE'
        $f = New-StaleRun 'nomarkFFFFFF' ''
        $kept = @{}
        foreach ($x in @($b, $d, $e, $f)) { $kept[$x] = Get-TreeDigest $x }
        $r = Finish (Start-Controller 'stale' $pd 'fail-textures') 120
        Record $r 'stale'
        $log = Read-Shared (Join-Path $r.Control 'log.txt')
        Check (-not (Test-Path -LiteralPath $a)) 'stale-a: a run ended during promotion: its backup is moved back to the missing folder and the run folder removed'
        Check ((Snapshot $pd) -ceq $before) 'stale-a: player data byte-identical (models restored, textures untouched)'
        Check ((Test-Path -LiteralPath $b) -and (Get-TreeDigest $b) -ceq $kept[$b]) 'stale-b: a backup whose folder exists again is kept, byte-identical'
        Check ($log -match [regex]::Escape("earlier run folder kept at ${b}")) 'stale-b: the log names the kept folder'
        Check (-not (Test-Path -LiteralPath $c)) 'stale-c: a run ended before promotion (staged output only) is removed'
        Check ((Get-TreeDigest $d) -ceq $kept[$d]) 'stale-d: the folder of a controller that is still running is left untouched'
        Check ((Get-TreeDigest $e) -ceq $kept[$e] -and (Get-TreeDigest $f) -ceq $kept[$f]) 'stale-e/f: folders with an older or missing marker are left untouched'
        # The run folder case 10 left behind (its controller was ended) is recovered the same way.
        $r = Finish (Start-Controller 'killed-recover' (Join-Path $WorkDir 'player-killed') 'fail-textures') 120
        Record $r 'killed-recover'
        Check (@(Get-ChildItem -LiteralPath (Join-Path $WorkDir 'player-killed\cache\xbla-preparation') -Directory -Filter 'run-*').Count -eq 0) 'killed-recover: the next preparation removes the folder left by the ended controller'
    }
    if ($Part -ne 'controller') { Invoke-PageCases }
} finally {
    Remove-Item Env:\SLTEST_XBLA_MODE, Env:\SLTEST_XBLA_PIDS -ErrorAction SilentlyContinue
    # A case that throws must not leave what it started running: its controller
    # or setup (whose job or child goes with it) and every recorded test process.
    foreach ($o in $script:started) {
        if ($o.Process -and -not $o.Process.HasExited) { Stop-Process -Id $o.Process.Id -Force -ErrorAction SilentlyContinue }
        foreach ($p in @(Read-PidFile $o.Pids)) { Stop-Process -Id $p.Id -Force -ErrorAction SilentlyContinue }
    }
}

[IO.File]::WriteAllLines((Join-Path $WorkDir 'results.txt'), [string[]]$results)
if ($script:failures.Count) {
    Write-Output "xbla preparation controller: $($script:failures.Count) of $($script:checks) checks FAILED (work kept at $WorkDir)"
    exit 1
}
Write-Output "xbla preparation controller: $($script:checks) checks pass"
if (-not $KeepWork -and $WorkDir.StartsWith($base + '\', [StringComparison]::OrdinalIgnoreCase)) {
    Remove-Item -LiteralPath $WorkDir -Recurse -Force
}
exit 0
