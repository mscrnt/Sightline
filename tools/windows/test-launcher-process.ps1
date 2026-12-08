<#
.SYNOPSIS
    Exercise the preview launch path without running Sightline or touching live player data.

.PARAMETER Rom
    A local compatible ROM. It is only read.
#>
[CmdletBinding()]
param([Parameter(Mandatory = $true)][string]$Rom)

$ErrorActionPreference = 'Stop'
$repo = Split-Path -Parent (Split-Path -Parent $PSScriptRoot)
$romPath = (Resolve-Path -LiteralPath $Rom).ProviderPath
$previewData = [System.IO.Path]::GetFullPath((Join-Path $env:LOCALAPPDATA 'sightline-preview'))
$localData = [System.IO.Path]::GetFullPath($env:LOCALAPPDATA).TrimEnd('\')
if ((Split-Path -Parent $previewData) -ne $localData -or
    (Split-Path -Leaf $previewData) -ne 'sightline-preview') {
    throw 'Preview data path resolved unexpectedly.'
}
if (Test-Path -LiteralPath $previewData) { throw 'Existing preview player data: test refuses to alter it.' }
if (Test-Path 'HKCU:\Software\SightlinePreview') { throw 'Existing preview ROM setting: test refuses to alter it.' }

& (Join-Path $PSScriptRoot 'build-launcher.ps1') -PreviewIsolated
if ($LASTEXITCODE -ne 0) { throw 'Preview launcher build failed.' }
$launcher = Join-Path $repo 'build\launcher-preview\Sightline.exe'
$gcc = 'C:\msys64\mingw32\bin\i686-w64-mingw32-gcc.exe'
if (-not (Test-Path -LiteralPath $gcc)) { throw 'MSYS2 i686 compiler is missing.' }
$fixtureRoot = [System.IO.Path]::GetFullPath((Join-Path $repo 'build\launcher-preview'))
$fixture = [System.IO.Path]::GetFullPath((Join-Path $fixtureRoot ('probe-' + [guid]::NewGuid().ToString('N'))))
if (-not $fixture.StartsWith($fixtureRoot + '\', [StringComparison]::OrdinalIgnoreCase)) {
    throw 'Fixture resolved outside the preview build directory.'
}
New-Item -ItemType Directory -Path $fixture | Out-Null
$previewKey = 'HKCU:\Software\SightlinePreview'
New-Item -Path $previewKey | Out-Null
New-ItemProperty -LiteralPath $previewKey -Name ShowLauncher -Value 0 -PropertyType DWord | Out-Null
$oldRom = $env:SL_ROM
$oldProbe = $env:SL_PROBE_OUT
$oldPath = $env:PATH
try {
    $env:PATH = "$(Split-Path -Parent $gcc);$oldPath"
    Copy-Item -LiteralPath $launcher -Destination (Join-Path $fixture 'Sightline.exe')
    $stub = Join-Path $fixture 'sightline-game.exe'
    & $gcc -std=c11 -O2 -Wall -Wextra -Werror -mconsole -static-libgcc `
        (Join-Path $PSScriptRoot 'launcher\launch_probe.c') -o $stub
    if ($LASTEXITCODE -ne 0) { throw 'Probe compile failed.' }
    $result = Join-Path $fixture 'probe.txt'
    $env:SL_ROM = $romPath
    $env:SL_PROBE_OUT = $result
    $process = Start-Process -FilePath (Join-Path $fixture 'Sightline.exe') `
        -WindowStyle Hidden -Wait -PassThru
    if ($process.ExitCode -ne 0) { throw "Launcher returned $($process.ExitCode)" }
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
        SL_EEPROM_RW = (Join-Path $previewData 'eeprom.bin')
        SL_CONFIG = (Join-Path $previewData 'config.ini')
        SL_TEXPACK_ROOT = (Join-Path $previewData 'assets\texpacks')
        SL_WORLDASSET_ROOT = (Join-Path $previewData 'assets\worldassets')
        SL_ASSET_OVERRIDE_DIR = (Join-Path $previewData 'assets')
        SL_WINDOW = '1'; SL_WINDOW_SIZE = '960x720'; SL_RUN = '0'
        # NUL on all three standard handles (a character device, type 2), not
        # the windowless console that made each stderr line a slow write.
        stdin_console = '0'; stdout_console = '0'; stderr_console = '0'
        stdin_type = '2'; stdout_type = '2'; stderr_type = '2'
    }
    foreach ($key in $expected.Keys) {
        if ($rows[$key] -cne $expected[$key]) {
            throw "$key was '$($rows[$key])', expected '$($expected[$key])'"
        }
    }
    if ((Get-ItemPropertyValue -Path 'HKCU:\Software\SightlinePreview' -Name RomPath) -cne $romPath) {
        throw 'Preview ROM path was not recorded.'
    }
    Write-Output 'Preview launcher process, paths, hidden console and NUL standard handles: pass'
} finally {
    $env:SL_ROM = $oldRom
    $env:SL_PROBE_OUT = $oldProbe
    $env:PATH = $oldPath
    if (Test-Path -LiteralPath $fixture) { Remove-Item -LiteralPath $fixture -Recurse -Force }
    if (Test-Path -LiteralPath $previewData) {
        $previewItem = Get-Item -LiteralPath $previewData -Force
        if (($previewItem.Attributes -band [IO.FileAttributes]::ReparsePoint) -ne 0 -or
            $previewItem.FullName -ne $previewData) {
            throw 'Preview data cleanup target changed; refusing recursive removal.'
        }
        Remove-Item -LiteralPath $previewData -Recurse -Force
    }
    if (Test-Path -LiteralPath $previewKey) {
        Remove-Item -LiteralPath $previewKey -Recurse -Force
    }
}
