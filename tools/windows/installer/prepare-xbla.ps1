<#
.SYNOPSIS
    Internal artwork preparation step invoked by Sightline setup.

.DESCRIPTION
    Setup supplies the player's own ROM and remaster archive. Converted output
    goes only to that player's data folder; none is shipped with Sightline.
#>
[CmdletBinding()]
param(
    [Parameter(Mandatory = $true)][string]$Rom,
    [Parameter(Mandatory = $true)][string]$Archive,
    [Parameter(Mandatory = $true)][string]$PlayerData
)

$ErrorActionPreference = 'Stop'
$root = Split-Path -Parent (Split-Path -Parent $PSScriptRoot)
$python = Join-Path $root 'vendor\python\python.exe'
$seven = Join-Path $root 'vendor\7z.exe'
foreach ($path in @($python, $seven, $Rom, $Archive)) {
    if (-not (Test-Path -LiteralPath $path -PathType Leaf)) { throw "Missing XBLA preparation input: $path" }
}
if ([System.IO.Path]::GetExtension($Archive) -ine '.7z') { throw 'XBLA source must be a .7z archive.' }

$oldPython = $env:SL_PYTHON
$oldSeven = $env:SL_SEVENZIP
$oldRom = $env:SL_ROM
$oldNoBytecode = $env:PYTHONDONTWRITEBYTECODE
try {
    $env:SL_PYTHON = $python
    $env:SL_SEVENZIP = $seven
    $env:SL_ROM = (Resolve-Path -LiteralPath $Rom).ProviderPath
    $env:PYTHONDONTWRITEBYTECODE = '1'
    $source = (Resolve-Path -LiteralPath $Archive).ProviderPath
    $texOut = Join-Path $PlayerData 'assets\texpacks'
    $worldOut = Join-Path $PlayerData 'assets\worldassets'
    $workRoot = Join-Path $PlayerData 'cache\xbla-preparation'
    Write-Output 'SL_PROGRESS|0|50|Reading XBLA textures|The time left depends on your archive and PC.'
    & (Join-Path $PSScriptRoot 'prepare-textures.ps1') -Xbla -XblaArchive $source -Out $texOut -WorkDir (Join-Path $workRoot 'textures')
    if ($LASTEXITCODE -ne 0) { throw 'XBLA texture preparation failed.' }
    Write-Output 'SL_PROGRESS|1|50|Textures ready|Preparing scenery and mission models next.'
    & (Join-Path $PSScriptRoot 'prepare-xbla-assets.ps1') -All -ProgressProtocol -XblaArchive $source -Out $worldOut -WorkDir (Join-Path $workRoot 'worldassets')
    if ($LASTEXITCODE -ne 0) { throw 'XBLA world-asset preparation failed.' }
    foreach ($required in @(
        (Join-Path $texOut 'xbla\0008.sltx'),
        (Join-Path $worldOut 'xbla\environment.slen'),
        (Join-Path $worldOut 'xbla\background\dam.slwa')
    )) {
        if (-not (Test-Path -LiteralPath $required -PathType Leaf)) {
            throw "XBLA artwork is incomplete: $required"
        }
    }
    Write-Output 'XBLA artwork prepared from the player-supplied archive.'
} finally {
    $env:SL_PYTHON = $oldPython
    $env:SL_SEVENZIP = $oldSeven
    $env:SL_ROM = $oldRom
    $env:PYTHONDONTWRITEBYTECODE = $oldNoBytecode
}
