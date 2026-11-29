<#
.SYNOPSIS
    Build the graphical Windows launcher for the planned v0.5.0 installer.

.DESCRIPTION
    Produces build\launcher\Sightline.exe. The installer will place this file
    beside the game binary renamed to sightline-game.exe. The launcher needs
    only Windows system DLLs and reads the player's ROM from its existing path.
    This script does not package, install, or run the game.
#>
[CmdletBinding()]
param([string]$Msys2Root, [switch]$PreviewIsolated, [switch]$Portable)

$ErrorActionPreference = 'Stop'
$repo = Split-Path -Parent (Split-Path -Parent $PSScriptRoot)
$roots = if ($Msys2Root) { @($Msys2Root) }
         elseif ($env:SL_MSYS2_ROOT) { @($env:SL_MSYS2_ROOT) }
         else { @("$env:SystemDrive\msys64", 'C:\msys64', 'C:\msys32', "$env:ProgramFiles\msys64") }
$mingwBin = $null
foreach ($root in $roots) {
    $candidate = Join-Path $root 'mingw32\bin'
    if (Test-Path -LiteralPath (Join-Path $candidate 'i686-w64-mingw32-gcc.exe')) {
        $mingwBin = $candidate
        break
    }
}
if (-not $mingwBin) { throw 'No MSYS2 i686 compiler found. Run tools/windows/setup.ps1.' }

$gcc = Join-Path $mingwBin 'i686-w64-mingw32-gcc.exe'
$windres = Join-Path $mingwBin 'windres.exe'
$objdump = Join-Path $mingwBin 'objdump.exe'
foreach ($tool in @($windres, $objdump)) {
    if (-not (Test-Path -LiteralPath $tool)) { throw "Missing Windows build tool: $tool" }
}
$outName = if ($Portable -and $PreviewIsolated) { 'launcher-portable-preview' }
           elseif ($Portable) { 'launcher-portable' }
           elseif ($PreviewIsolated) { 'launcher-preview' }
           else { 'launcher' }
$out = Join-Path $repo "build\$outName"
New-Item -ItemType Directory -Force -Path $out | Out-Null
$source = Join-Path $PSScriptRoot 'launcher\sightline_launcher.c'
$rcDir = Join-Path $PSScriptRoot 'launcher'
$rc = Join-Path $rcDir 'sightline_launcher.rc'
$res = Join-Path $out 'sightline_launcher_res.o'
$exe = Join-Path $out 'Sightline.exe'
$updateTool = Join-Path $PSScriptRoot 'launcher\update-sightline.ps1'
$priorPath = $env:PATH
try {
    $env:PATH = "$mingwBin;$priorPath"
    & $windres -F pe-i386 "--include-dir=$rcDir" -i $rc -o $res
    if ($LASTEXITCODE -ne 0) { throw 'Launcher icon resource build failed.' }
    $gccArgs = @('-std=c11', '-O2', '-Wall', '-Wextra', '-Werror', '-municode',
        '-mwindows', '-static-libgcc')
    if ($PreviewIsolated) { $gccArgs += '-DSL_PREVIEW_ISOLATED' }
    if ($Portable) { $gccArgs += '-DSL_PORTABLE' }
    $gccArgs += @($source, $res, '-lcomdlg32', '-lshell32', '-ladvapi32',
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
    Write-Output "Built $exe"
    Write-Output ('Imports: ' + ($imports -join ', '))
} finally {
    $env:PATH = $priorPath
}
