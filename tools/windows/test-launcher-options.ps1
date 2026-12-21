<#
.SYNOPSIS
    Build and run the launcher's isolated settings test for every launcher variant.

.DESCRIPTION
    Compiles tools/windows/launcher/optionstest.c (which includes the launcher)
    with the launcher's own flags for the installed, installed-preview,
    portable-preview and portable builds, and runs each against a fresh
    scratch folder under build\launcher-optionstest. The test never opens,
    reads or writes a real player folder, a real config.ini or the registry;
    the installed builds' player folders are only resolved as paths. Each
    variant's scratch folder is removed after it passes and kept for
    inspection when it fails.
#>
[CmdletBinding()]
param(
    [string]$Msys2Root,
    [ValidateSet('x86', 'x64')][string]$Architecture = 'x64'
)

$ErrorActionPreference = 'Stop'
$repo = Split-Path -Parent (Split-Path -Parent $PSScriptRoot)
$roots = if ($Msys2Root) { @($Msys2Root) }
         elseif ($env:SL_MSYS2_ROOT) { @($env:SL_MSYS2_ROOT) }
         else { @("$env:SystemDrive\msys64", 'C:\msys64', 'C:\msys32', "$env:ProgramFiles\msys64") }
$mingwArch = if ($Architecture -eq 'x64') { 'mingw64' } else { 'mingw32' }
$compilerName = if ($Architecture -eq 'x64') { 'x86_64-w64-mingw32-gcc.exe' } else { 'i686-w64-mingw32-gcc.exe' }
$mingwBin = $null
foreach ($root in $roots) {
    $candidate = Join-Path $root "$mingwArch\bin"
    if (Test-Path -LiteralPath (Join-Path $candidate $compilerName)) { $mingwBin = $candidate; break }
}
if (-not $mingwBin) { throw "No MSYS2 $Architecture compiler found. Run tools/windows/setup.ps1." }
$gcc = Join-Path $mingwBin $compilerName
$pkgconf = Join-Path $mingwBin 'pkgconf.exe'
$sdlRaw = (& $pkgconf --cflags sdl2) -join ' '
if ($LASTEXITCODE -ne 0 -or -not $sdlRaw) { throw 'pkgconf could not describe sdl2.' }
$sdlFlags = @($sdlRaw -split '\s+' | Where-Object { $_ -ne '' -and $_ -ne '-Dmain=SDL_main' }) + '-DSDL_MAIN_HANDLED'
$launcherDir = Join-Path $PSScriptRoot 'launcher'
$sources = @((Join-Path $launcherDir 'optionstest.c'), (Join-Path $launcherDir 'launcher_store.c'),
             (Join-Path $launcherDir 'launcher_save.c')) +
    (@('sl_bindings.c', 'sl_bindings_editor.c', 'sl_window.c', 'sl_display.c', 'sl_save_lock.c') |
        ForEach-Object { Join-Path $repo "src\platform\$_" })
# The save checks compare the launcher's codec with the GAME'S OWN checksum:
# src/game/crc.c and the RNG step in src/game/sl_ported_asm.c, compiled with
# the game's flags into objects the test links. They also read an image made
# by tools/save/ge_unlock_save.py, the format tool matched against a save the
# game itself wrote.
$gameFlags = @('-DVERSION_US', '-DLANG_US', '-DREFRESH_NTSC', '-DLEFTOVERDEBUG', '-DLEFTOVERSPECTRUM',
    '-DBUGFIX_R0', '-DBYTEMATCH', '-DTARGET_N64', '-D_LANGUAGE_C', '-mno-ms-bitfields', '-std=gnu89',
    '-fms-extensions', '-fno-builtin', '-fno-common', '-w', '-O1', '-fno-strict-aliasing') +
    (@('.', 'include', 'include\PR', 'src', 'src\game', 'src\inflate', 'src\libultra') | ForEach-Object { '-I' + (Join-Path $repo $_) })
$python = Join-Path $repo '.venv\Scripts\python.exe'

# The game's side of "one writer per save": the race tests drive a stand-in
# that calls sl_save_lock exactly as the session does; this checks the real
# session does it - the lock taken in sl_eeprom_init_rw BEFORE the save is
# read, a session without it refused and exited before the read, and the
# commit gated on writability. test-save-startup.ps1 runs the built game.
$shim = Get-Content -Raw (Join-Path $repo 'src\platform\sl_ultra_shim.c')
$at = $shim.IndexOf('void sl_eeprom_init_rw(const char *path)')
$fn = if ($at -ge 0) { $shim.Substring($at, [Math]::Min(4000, $shim.Length - $at)) } else { '' }
$lockAt = $fn.IndexOf('sl_save_lock_acquire(path, SL_SAVE_LOCK_GAME_WAIT_MS, &sl_eeprom_lock)')
$refuseAt = $fn.IndexOf('exit(sl_save_lock_refuse_session(path, lock));')
$readAt = $fn.IndexOf('fopen(path, "rb")')
if (-not ($lockAt -ge 0 -and $refuseAt -gt $lockAt -and $readAt -gt $refuseAt -and
          $fn.Contains('if (lock != SL_SAVE_LOCK_HELD)') -and
          $shim.Contains("if (!sl_eeprom_writable || sl_eeprom_path[0] == '\0')"))) {
    throw 'sl_ultra_shim.c no longer takes the save lock before reading the save, or no longer refuses a session without it.'
}
Write-Output 'game save-lock wiring (sl_ultra_shim.c): pass'

# Every launcher route that starts the game asks refuse_unusable_save first:
# the Play button before anything is saved, the no-window launch before the
# game process is created. The game process is created only inside
# start_game (both of its CreateProcessW calls), and start_game has one
# caller, the guarded launch.
$launcherSrc = Get-Content -Raw (Join-Path $launcherDir 'sightline_launcher.c')
$playAt = $launcherSrc.IndexOf("if (id == ID_PLAY) {`n")
$playFn = if ($playAt -ge 0) { $launcherSrc.Substring($playAt, 400) } else { '' }
$spawnAt = $launcherSrc.IndexOf('if (!start_game(game, command_line')
$guardAt = $launcherSrc.LastIndexOf('refuse_unusable_save(data_dir)', [Math]::Max(0, $spawnAt))
$startFnAt = $launcherSrc.IndexOf('static BOOL start_game(')
$mainAt = $launcherSrc.IndexOf('int WINAPI wWinMain(')
$gameSpawns = @([regex]::Matches($launcherSrc, 'CreateProcessW\(game,') | ForEach-Object Index)
$startCalls = @([regex]::Matches($launcherSrc, '\bstart_game\(') | ForEach-Object Index)
if (-not ($playFn.IndexOf('refuse_unusable_save(state->data_dir)') -ge 0 -and
          $playFn.IndexOf('refuse_unusable_save(state->data_dir)') -lt $playFn.IndexOf('save_all(state)') -and
          $spawnAt -gt 0 -and $guardAt -gt 0 -and ($spawnAt - $guardAt) -lt 600 -and
          $startFnAt -gt 0 -and $mainAt -gt $startFnAt -and $gameSpawns.Count -eq 2 -and
          @($gameSpawns | Where-Object { $_ -lt $startFnAt -or $_ -gt $mainAt }).Count -eq 0 -and
          $startCalls.Count -eq 2 -and
          -not $launcherSrc.Contains('save_in_use('))) {
    throw 'sightline_launcher.c no longer refuses an unreservable save on every route that starts the game.'
}
Write-Output 'launcher start-route save guard (sightline_launcher.c): pass'

# No update check is ever waited for without a limit: the check on start runs
# in the shown launcher's background or under run_start_check's phase limits,
# and nothing in the launcher waits on a process with INFINITE.
if ($launcherSrc.Contains('INFINITE') -or $launcherSrc.Contains('run_update_check(') -or
    -not $launcherSrc.Contains('else if (run_start_check(&launcher) == 10) return 0;') -or
    -not $launcherSrc.Contains('launcher.check_on_open = 1;')) {
    throw 'sightline_launcher.c waits on an update check without a limit, or no longer routes the check on start.'
}
Write-Output 'launcher update check bounded (sightline_launcher.c): pass'

# The phases the launcher acts on, in update-sightline.ps1's own order (its
# signed and networked paths cannot run here): "asking" before the question,
# "downloading" with the partial file's name before the download, "started"
# only after the installer was started, and a result file only written, never
# created.
$checker = Get-Content -Raw (Join-Path $launcherDir 'update-sightline.ps1')
$askAt = $checker.IndexOf('Report "asking $next"')
$questionAt = $checker.IndexOf('Download and install it now?')
$dlAt = $checker.IndexOf('Report "downloading $next $partial"')
$partialAt = $checker.IndexOf('$partial = Join-Path $updates')
$fetchAt = $checker.IndexOf('Invoke-WebRequest -Uri $expectedUrl')
$launchAt = $checker.IndexOf('Start-Process -FilePath $installer')
$startedAt = $checker.IndexOf('Report "started $next"')
if (-not ($askAt -ge 0 -and $askAt -lt $questionAt -and $partialAt -ge 0 -and $partialAt -lt $dlAt -and
          $dlAt -lt $fetchAt -and $launchAt -ge 0 -and $launchAt -lt $startedAt -and
          $checker.Contains("[System.IO.File]::Open(`$ResultFile, 'Open', 'Write'"))) {
    throw 'update-sightline.ps1 no longer reports its phases where the launcher relies on them.'
}
Write-Output 'update checker phase reports (update-sightline.ps1): pass'
# Share recording runs tools\export-run.ps1 beside the launcher, hidden, with
# the parameter names the real exporter declares, and promises nothing the
# exporter leaves out (the audio capture is never packaged). The exporter's
# own behaviour is tools/windows/test-export-run.ps1.
$exporter = Get-Content -Raw (Join-Path $PSScriptRoot 'export-run.ps1')
$paramAt = $exporter.IndexOf("param(`r`n")
if ($paramAt -lt 0) { $paramAt = $exporter.IndexOf("param(`n") }
$paramEnd = if ($paramAt -ge 0) { $exporter.IndexOf("`n)", $paramAt) } else { -1 }
$paramBlock = if ($paramEnd -gt $paramAt) { $exporter.Substring($paramAt, $paramEnd - $paramAt) } else { '' }
$shareAt = $launcherSrc.IndexOf('static void share_start(')
$shareCmd = if ($shareAt -ge 0) { $launcherSrc.Substring($shareAt, [Math]::Min(3000, $launcherSrc.Length - $shareAt)) } else { '' }
foreach ($name in 'RunPath', 'OutDir', 'Quiet', 'ResultFile') {
    if (-not $paramBlock.Contains("`$$name")) {
        throw "export-run.ps1 no longer declares a -$name parameter the launcher passes."
    }
    if (-not $shareCmd.Contains("-$name ")) { throw "The launcher no longer passes -$name to the exporter." }
}
if (-not ($shareCmd.Contains('tools\\export-run.ps1') -and $shareCmd.Contains('SW_HIDE') -and
          $shareCmd.Contains('CREATE_NO_WINDOW') -and $shareCmd.Contains('-NonInteractive') -and
          $shareCmd.Contains('WaitForSingleObject(process.hProcess, 180000)'))) {
    throw 'sightline_launcher.c no longer runs the staged exporter hidden, non-interactive and with a limit.'
}
if ($launcherSrc.Contains('audio.s16')) {
    throw 'sightline_launcher.c names audio.s16, which the exporter never packages.'
}
Write-Output 'launcher share-recording invocation (sightline_launcher.c, export-run.ps1): pass'

# The exporter is staged where the launcher looks, in both packages.
$staging = @{
    'build-launcher.ps1'            = "Join-Path `$toolsOut 'export-run.ps1'"
    'installer\sightline.iss'       = 'Source: "..\export-run.ps1"; DestDir: "{app}\tools"'
    'build-portable-preview.ps1'    = "Join-Path `$folder 'tools\export-run.ps1'"
}
foreach ($file in $staging.Keys) {
    $text = Get-Content -Raw (Join-Path $PSScriptRoot $file)
    if (-not $text.Contains($staging[$file])) { throw "$file no longer stages tools\export-run.ps1." }
}
# The installer's Source path is relative to the .iss file; a typo there only
# shows when the installer is compiled, so it is resolved here.
$issDir = Join-Path $PSScriptRoot 'installer'
foreach ($line in (Get-Content -LiteralPath (Join-Path $issDir 'sightline.iss'))) {
    if ($line -cnotmatch '^Source: "(\.\.[^"]+)"') { continue }
    $resolved = [IO.Path]::GetFullPath((Join-Path $issDir $Matches[1]))
    if (-not (Test-Path -LiteralPath $resolved -PathType Leaf)) {
        throw "sightline.iss stages a file that is not there: $($Matches[1])"
    }
}
$portable = Get-Content -Raw (Join-Path $PSScriptRoot 'build-portable-preview.ps1')
if (-not $portable.Contains("'tools/export-run.ps1'")) {
    throw 'build-portable-preview.ps1 no longer requires tools/export-run.ps1 in the ZIP it verifies.'
}
Write-Output 'exporter staged in both packages (build-launcher, installer, portable): pass'
$base = [System.IO.Path]::GetFullPath((Join-Path $repo 'build\launcher-optionstest'))
New-Item -ItemType Directory -Force -Path $base | Out-Null

$variants = @(
    @{ Name = 'installed'; Defines = @() },
    @{ Name = 'installed-preview'; Defines = @('-DSL_PREVIEW_ISOLATED') },
    @{ Name = 'portable-preview'; Defines = @('-DSL_PORTABLE', '-DSL_PREVIEW_ISOLATED') },
    @{ Name = 'portable'; Defines = @('-DSL_PORTABLE') }
)
$failed = @()
$priorPath = $env:PATH
try {
    $env:PATH = "$mingwBin;$priorPath"
    foreach ($v in $variants) {
        $dir = [System.IO.Path]::GetFullPath((Join-Path $base ("$Architecture-$($v.Name)-" + [guid]::NewGuid().ToString('N'))))
        if (-not $dir.StartsWith($base + '\', [StringComparison]::OrdinalIgnoreCase)) { throw 'Scratch folder resolved outside the test root.' }
        $data = Join-Path $dir 'data'
        New-Item -ItemType Directory -Path $data | Out-Null
        $exe = Join-Path $dir 'optionstest.exe'
        $oracle = @()
        foreach ($g in 'crc', 'sl_ported_asm') {
            $obj = Join-Path $dir "oracle-$g.o"
            & $gcc @gameFlags -c (Join-Path $repo "src\game\$g.c") -o $obj
            if ($LASTEXITCODE -ne 0) { throw "The game's $g.c did not compile for the oracle." }
            $oracle += $obj
        }
        $geImage = Join-Path $dir 'ge-format-tool.eep'
        & $python -I -B (Join-Path $repo 'tools\save\ge_unlock_save.py') --out $geImage --no-backup | Out-Null
        if ($LASTEXITCODE -ne 0) { throw 'ge_unlock_save.py did not write its image.' }
        $gccArgs = @('-std=c11', '-O2', '-Wall', '-Wextra', '-Werror', '-mconsole', '-static-libgcc') +
            $v.Defines + $sdlFlags + $sources + $oracle + @('-lcomdlg32', '-lshell32', '-ladvapi32', '-lgdiplus', '-lole32', '-lgdi32', '-luser32', '-o', $exe)
        & $gcc @gccArgs
        if ($LASTEXITCODE -ne 0) { throw "optionstest ($Architecture $($v.Name)) did not compile." }
        Write-Output "== $Architecture $($v.Name)"
        & $exe $data $geImage
        $code = $LASTEXITCODE
        if ($code -eq 0 -and $v.Name -eq 'installed') {
            # The real update checker beside an unsigned launcher (this test's
            # own program, copied as Sightline.exe): it stops at the signature
            # check, before any network request, and reports "unsigned" through
            # the -ResultFile the launcher's Check now reads.
            $realApp = Join-Path $dir 'real-checker'
            New-Item -ItemType Directory -Path (Join-Path $realApp 'tools') | Out-Null
            Copy-Item -LiteralPath (Join-Path $launcherDir 'update-sightline.ps1') -Destination (Join-Path $realApp 'tools\update-sightline.ps1')
            Copy-Item -LiteralPath $exe -Destination (Join-Path $realApp 'Sightline.exe')
            # The launcher makes the result file; the checker only writes into
            # one that exists, so a launcher that let go of a check (and
            # deleted its file) gets nothing more.
            $resultFile = Join-Path $realApp 'result.txt'
            [IO.File]::WriteAllText($resultFile, '')
            $shell = "$env:SystemRoot\System32\WindowsPowerShell\v1.0\powershell.exe"
            & $shell -NoProfile -NonInteractive -ExecutionPolicy Bypass `
                -File (Join-Path $realApp 'tools\update-sightline.ps1') -Quiet -ResultFile $resultFile
            $checkerExit = $LASTEXITCODE
            $said = if (Test-Path -LiteralPath $resultFile) { [IO.File]::ReadAllText($resultFile) } else { '' }
            $goneFile = Join-Path $realApp 'let-go.txt'
            & $shell -NoProfile -NonInteractive -ExecutionPolicy Bypass `
                -File (Join-Path $realApp 'tools\update-sightline.ps1') -Quiet -ResultFile $goneFile
            $goneExit = $LASTEXITCODE
            if ($checkerExit -ne 0 -or $said -ne 'unsigned' -or $goneExit -ne 0 -or (Test-Path -LiteralPath $goneFile)) {
                Write-Output "  FAIL  real update checker on an unsigned copy: exit $checkerExit, result '$said'; missing file: exit $goneExit, created $(Test-Path -LiteralPath $goneFile)"
                $code = 1
            } else {
                Write-Output '  real update checker on an unsigned copy: exit 0, result "unsigned" (no network); a missing result file is not created'
            }
        }
        if ($code -ne 0) {
            $failed += "$Architecture $($v.Name) (exit $code, kept at $dir)"
        } else {
            $item = Get-Item -LiteralPath $dir -Force
            if (($item.Attributes -band [IO.FileAttributes]::ReparsePoint) -eq 0 -and
                $item.FullName.StartsWith($base + '\', [StringComparison]::OrdinalIgnoreCase)) {
                Remove-Item -LiteralPath $dir -Recurse -Force
            }
        }
    }
} finally {
    $env:PATH = $priorPath
}
if ($failed.Count) { throw ('Launcher options test failed: ' + ($failed -join '; ')) }
Write-Output "launcher options ($Architecture, 4 variants): pass"
