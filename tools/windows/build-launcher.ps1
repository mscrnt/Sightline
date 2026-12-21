<#
.SYNOPSIS
    Build the graphical Windows launcher for the planned v0.5.0 installer.

.DESCRIPTION
    Produces build\launcher\Sightline.exe. The installer will place this file
    beside the game binary renamed to sightline-game.exe. The launcher needs
    only Windows system DLLs and reads the player's ROM from its existing path.
    This script does not package, install, or run the game.

    -TestIdentity <8 lowercase hex> builds a disposable installed-preview test
    launcher (SL_TEST_IDENTITY): its own player data folder
    (%LOCALAPPDATA%\sightline-test-<id>) and registry key
    (HKCU\Software\SightlineTest-<id>), written to its own output folder
    build\launcher-test-<id>[-win64]. It requires -PreviewIsolated and refuses
    -Portable; without it the build is unchanged.
#>
[CmdletBinding()]
param(
    [string]$Msys2Root,
    [ValidateSet('x86', 'x64')][string]$Architecture = 'x86',
    [switch]$PreviewIsolated,
    [switch]$Portable,
    [string]$TestIdentity
)

$ErrorActionPreference = 'Stop'
if ($PSBoundParameters.ContainsKey('TestIdentity')) {
    if ($TestIdentity -cnotmatch '^[0-9a-f]{8}$') { throw 'TestIdentity must be exactly 8 lowercase hexadecimal characters.' }
    if (-not $PreviewIsolated -or $Portable) { throw 'TestIdentity needs -PreviewIsolated and cannot be portable.' }
}
$repo = Split-Path -Parent (Split-Path -Parent $PSScriptRoot)
$roots = if ($Msys2Root) { @($Msys2Root) }
         elseif ($env:SL_MSYS2_ROOT) { @($env:SL_MSYS2_ROOT) }
         else { @("$env:SystemDrive\msys64", 'C:\msys64', 'C:\msys32', "$env:ProgramFiles\msys64") }
$mingwBin = $null
$mingwArch = if ($Architecture -eq 'x64') { 'mingw64' } else { 'mingw32' }
$compilerName = if ($Architecture -eq 'x64') { 'x86_64-w64-mingw32-gcc.exe' } else { 'i686-w64-mingw32-gcc.exe' }
foreach ($root in $roots) {
    $candidate = Join-Path $root "$mingwArch\bin"
    if (Test-Path -LiteralPath (Join-Path $candidate $compilerName)) {
        $mingwBin = $candidate
        break
    }
}
if (-not $mingwBin) { throw "No MSYS2 $Architecture compiler found. Run tools/windows/setup.ps1." }

$gcc = Join-Path $mingwBin $compilerName
$windres = Join-Path $mingwBin 'windres.exe'
$objdump = Join-Path $mingwBin 'objdump.exe'
$pkgconf = Join-Path $mingwBin 'pkgconf.exe'
foreach ($tool in @($windres, $objdump, $pkgconf)) {
    if (-not (Test-Path -LiteralPath $tool)) { throw "Missing Windows build tool: $tool" }
}
# The settings pages run the game's own settings table, binding registry,
# window lists and display maths (src/platform). Those files name SDL's key,
# button and axis constants, so the compile needs SDL2's HEADERS; nothing
# links SDL2 - the launcher defines the four SDL entry points the registry's
# unused capture path names (launcher_store.c), and the import check below
# still admits Windows system DLLs only. -Dmain=SDL_main is dropped: the
# launcher's entry point is wWinMain.
$sdlRaw = (& $pkgconf --cflags sdl2) -join ' '
if ($LASTEXITCODE -ne 0 -or -not $sdlRaw) { throw 'pkgconf could not describe sdl2. Run tools/windows/setup.ps1.' }
$sdlFlags = @($sdlRaw -split '\s+' | Where-Object { $_ -ne '' -and $_ -ne '-Dmain=SDL_main' }) + '-DSDL_MAIN_HANDLED'
$gameSources = @('sl_bindings.c', 'sl_bindings_editor.c', 'sl_window.c', 'sl_display.c', 'sl_save_lock.c') |
    ForEach-Object { Join-Path $repo "src\platform\$_" }
$outName = if ($TestIdentity) { "launcher-test-$TestIdentity" }
           elseif ($Portable -and $PreviewIsolated) { 'launcher-portable-preview' }
           elseif ($Portable) { 'launcher-portable' }
           elseif ($PreviewIsolated) { 'launcher-preview' }
           else { 'launcher' }
if ($Architecture -eq 'x64') { $outName += '-win64' }
$out = Join-Path $repo "build\$outName"
New-Item -ItemType Directory -Force -Path $out | Out-Null
$source = Join-Path $PSScriptRoot 'launcher\sightline_launcher.c'
$store = Join-Path $PSScriptRoot 'launcher\launcher_store.c'
$saveCodec = Join-Path $PSScriptRoot 'launcher\launcher_save.c'
$rcDir = Join-Path $PSScriptRoot 'launcher'
$rc = Join-Path $rcDir 'sightline_launcher.rc'
$res = Join-Path $out 'sightline_launcher_res.o'
$exe = Join-Path $out 'Sightline.exe'
$updateTool = Join-Path $PSScriptRoot 'launcher\update-sightline.ps1'
# The launcher's Share recording button runs this, from {app}\tools. Both
# builds carry it: a portable copy records too.
$exportTool = Join-Path $PSScriptRoot 'export-run.ps1'
$priorPath = $env:PATH
try {
    $env:PATH = "$mingwBin;$priorPath"
    $resourceFormat = if ($Architecture -eq 'x64') { 'pe-x86-64' } else { 'pe-i386' }
    & $windres -F $resourceFormat "--include-dir=$rcDir" -i $rc -o $res
    if ($LASTEXITCODE -ne 0) { throw 'Launcher icon resource build failed.' }
    $gccArgs = @('-std=c11', '-O2', '-Wall', '-Wextra', '-Werror', '-municode',
        '-mwindows', '-static-libgcc')
    if ($PreviewIsolated) { $gccArgs += '-DSL_PREVIEW_ISOLATED' }
    if ($Portable) { $gccArgs += '-DSL_PORTABLE' }
    if ($TestIdentity) { $gccArgs += "-DSL_TEST_IDENTITY=$TestIdentity" }
    $gccArgs += $sdlFlags
    $gccArgs += @($source, $store, $saveCodec) + $gameSources
    $gccArgs += @($res, '-lcomdlg32', '-lshell32', '-ladvapi32',
        '-lgdiplus', '-lole32', '-o', $exe)
    & $gcc @gccArgs
    if ($LASTEXITCODE -ne 0) { throw 'Launcher compile failed.' }
    $imports = @(& $objdump -p $exe | Select-String 'DLL Name:\s*(\S+)' |
        ForEach-Object { $_.Matches[0].Groups[1].Value })
    $nonSystem = @($imports | Where-Object { $_ -notin @('KERNEL32.dll', 'msvcrt.dll', 'USER32.dll',
        'COMDLG32.dll', 'SHELL32.dll', 'ADVAPI32.dll', 'GDI32.dll',
        'gdiplus.dll', 'ole32.dll') })
    if ($nonSystem.Count -gt 0) {
        throw ('Launcher has unexpected DLL imports: ' + ($nonSystem -join ', '))
    }
    $toolsOut = Join-Path $out 'tools'
    New-Item -ItemType Directory -Force -Path $toolsOut | Out-Null
    Copy-Item -LiteralPath $updateTool -Destination (Join-Path $toolsOut 'update-sightline.ps1') -Force
    Copy-Item -LiteralPath $exportTool -Destination (Join-Path $toolsOut 'export-run.ps1') -Force
    Write-Output "Built $exe"
    Write-Output ('Imports: ' + ($imports -join ', '))
} finally {
    $env:PATH = $priorPath
}
