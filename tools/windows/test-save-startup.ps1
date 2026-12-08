<#
.SYNOPSIS
    Run the built game's startup against a save it cannot reserve.

.DESCRIPTION
    Compiles tools/windows/test-save-startup.c with the game's own
    src/platform/sl_save_lock.c and runs it against build\win64\sightline.exe
    (or build\win32 for -Architecture x86; build.ps1 output). Every game run is
    isolated: a scratch save and scratch profile folders under
    build\save-startup-test, a clean environment block, and an SL_ROM that does
    not exist - a session that gets past its save stops at the ROM, before any
    window or gameplay. The real player save, config and ROM are never named.
    The scratch folder is removed after a pass and kept after a failure.

    The game's refusal dialog appears for a moment during the busy and failed
    runs; the test reads it and dismisses it.
#>
[CmdletBinding()]
param(
    [string]$Msys2Root,
    [ValidateSet('x86', 'x64')][string]$Architecture = 'x64',
    [string]$Game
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
if (-not $Game) {
    $Game = Join-Path $repo ("build\" + $(if ($Architecture -eq 'x64') { 'win64' } else { 'win32' }) + '\sightline.exe')
}
if (-not (Test-Path -LiteralPath $Game)) { throw "No game at $Game. Build it with tools/windows/build.ps1 first." }

$base = [System.IO.Path]::GetFullPath((Join-Path $repo 'build\save-startup-test'))
New-Item -ItemType Directory -Force -Path $base | Out-Null
$dir = [System.IO.Path]::GetFullPath((Join-Path $base ("$Architecture-" + [guid]::NewGuid().ToString('N'))))
if (-not $dir.StartsWith($base + '\', [StringComparison]::OrdinalIgnoreCase)) { throw 'Scratch folder resolved outside the test root.' }
New-Item -ItemType Directory -Path $dir | Out-Null
$exe = Join-Path $dir 'test-save-startup.exe'
$priorPath = $env:PATH
try {
    $env:PATH = "$mingwBin;$priorPath"
    & $gcc -std=c11 -O2 -Wall -Wextra -Werror -municode -mconsole -static-libgcc `
        (Join-Path $PSScriptRoot 'test-save-startup.c') (Join-Path $repo 'src\platform\sl_save_lock.c') `
        -luser32 -o $exe
    if ($LASTEXITCODE -ne 0) { throw "test-save-startup ($Architecture) did not compile." }
    Write-Output "== $Architecture game: $Game"
    & $exe $Game (Join-Path $dir 'run')
    $code = $LASTEXITCODE
} finally {
    $env:PATH = $priorPath
}
if ($code -ne 0) { throw "Save startup test failed ($Architecture, exit $code, kept at $dir)." }
$item = Get-Item -LiteralPath $dir -Force
if (($item.Attributes -band [IO.FileAttributes]::ReparsePoint) -eq 0 -and
    $item.FullName.StartsWith($base + '\', [StringComparison]::OrdinalIgnoreCase)) {
    Remove-Item -LiteralPath $dir -Recurse -Force
}
Write-Output "save startup ($Architecture): pass"
