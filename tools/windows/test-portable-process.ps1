<#
.SYNOPSIS
    Exercise the portable launcher against a stand-in game in an isolated folder.

.DESCRIPTION
    Uses a compatible ROM read-only. The real game never starts, and the test
    writes no registry values or live player data.
#>
[CmdletBinding()]
param(
    [Parameter(Mandatory = $true)][string]$Rom,
    [ValidateSet('x86', 'x64')][string]$Architecture = 'x86'
)

$ErrorActionPreference = 'Stop'
$repo = Split-Path -Parent (Split-Path -Parent $PSScriptRoot)
$romPath = (Resolve-Path -LiteralPath $Rom).ProviderPath
& (Join-Path $PSScriptRoot 'build-launcher.ps1') -Architecture $Architecture -Portable -PreviewIsolated
if ($LASTEXITCODE -ne 0) { throw 'Portable launcher build failed.' }

$buildFolder = if ($Architecture -eq 'x64') { 'launcher-portable-preview-win64' } else { 'launcher-portable-preview' }
$build = [IO.Path]::GetFullPath((Join-Path $repo "build\$buildFolder")).TrimEnd('\')
$fixture = [IO.Path]::GetFullPath((Join-Path $build ('probe-' + [guid]::NewGuid().ToString('N'))))
if (-not $fixture.StartsWith($build + '\', [StringComparison]::OrdinalIgnoreCase)) {
    throw 'Portable probe escaped its build directory.'
}
$gcc = if ($Architecture -eq 'x64') { 'C:\msys64\mingw64\bin\x86_64-w64-mingw32-gcc.exe' }
       else { 'C:\msys64\mingw32\bin\i686-w64-mingw32-gcc.exe' }
if (-not (Test-Path -LiteralPath $gcc -PathType Leaf)) { throw "MSYS2 $Architecture compiler is missing." }

$oldRom = $env:SL_ROM
$oldProbe = $env:SL_PROBE_OUT
$oldPath = $env:PATH
New-Item -ItemType Directory -Path $fixture | Out-Null
$marker = Join-Path $fixture '.sightline-portable-probe'
[IO.File]::WriteAllText($marker, 'owned by test-portable-process.ps1')
try {
    $env:PATH = "$(Split-Path -Parent $gcc);$oldPath"
    Copy-Item -LiteralPath (Join-Path $build 'Sightline.exe') -Destination (Join-Path $fixture 'Sightline.exe')
    $stub = Join-Path $fixture 'sightline-game.exe'
    & $gcc -std=c11 -O2 -Wall -Wextra -Werror -mconsole -static-libgcc `
        (Join-Path $PSScriptRoot 'launcher\launch_probe.c') -o $stub
    if ($LASTEXITCODE -ne 0) { throw 'Probe compile failed.' }

    $playerData = Join-Path $fixture 'player-data'
    New-Item -ItemType Directory -Path $playerData | Out-Null
    [IO.File]::WriteAllText((Join-Path $playerData 'launcher.ini'), "[Launcher]`r`nShowLauncher=0`r`n")
    $result = Join-Path $fixture 'probe.txt'
    $env:SL_ROM = $romPath
    $env:SL_PROBE_OUT = $result
    $process = Start-Process -FilePath (Join-Path $fixture 'Sightline.exe') `
        -WindowStyle Hidden -Wait -PassThru
    if ($process.ExitCode -ne 0) { throw "Portable launcher returned $($process.ExitCode)." }
    $deadline = (Get-Date).AddSeconds(10)
    while (-not (Test-Path -LiteralPath $result) -and (Get-Date) -lt $deadline) {
        Start-Sleep -Milliseconds 100
    }
    if (-not (Test-Path -LiteralPath $result)) { throw 'Probe game did not run.' }

    $rows = @{}
    foreach ($line in (Get-Content -LiteralPath $result)) {
        $at = $line.IndexOf('=')
        if ($at -gt 0) { $rows[$line.Substring(0, $at)] = $line.Substring($at + 1) }
    }
    $expected = @{
        cwd = $fixture; console = '0'; SL_ROM = $romPath
        SL_EEPROM_RW = (Join-Path $playerData 'eeprom.bin')
        SL_CONFIG = (Join-Path $playerData 'config.ini')
        SL_TEXPACK_ROOT = (Join-Path $playerData 'assets\texpacks')
        SL_WORLDASSET_ROOT = (Join-Path $playerData 'assets\worldassets')
        SL_ASSET_OVERRIDE_DIR = (Join-Path $playerData 'assets')
        SL_WINDOW = '1'; SL_WINDOW_SIZE = '960x720'; SL_RUN = '0'
    }
    foreach ($key in $expected.Keys) {
        if ($rows[$key] -cne $expected[$key]) {
            throw "$key was '$($rows[$key])', expected '$($expected[$key])'"
        }
    }
    if ((Get-Content -LiteralPath (Join-Path $playerData 'launcher.ini') -Raw) -notmatch 'RomPath=') {
        throw 'Portable ROM path was not recorded.'
    }
    Write-Output 'Portable launch paths, ROM, and hidden console: pass'
} finally {
    $env:SL_ROM = $oldRom
    $env:SL_PROBE_OUT = $oldProbe
    $env:PATH = $oldPath
    if (Test-Path -LiteralPath $marker) {
        $item = Get-Item -LiteralPath $fixture -Force
        if ($item.FullName -ne $fixture -or
            ($item.Attributes -band [IO.FileAttributes]::ReparsePoint) -ne 0) {
            throw 'Portable probe cleanup target changed.'
        }
        Remove-Item -LiteralPath $fixture -Recurse -Force
    }
}
