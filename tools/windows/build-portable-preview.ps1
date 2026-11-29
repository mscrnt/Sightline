<#
.SYNOPSIS
    Build a no-install portable ZIP from a validated Windows game package.

.DESCRIPTION
    The player supplies the ROM; saves and settings stay inside the extracted
    folder's player-data directory. Preview mode uses an isolated unsigned
    launcher. Release mode requires the production portable launcher and game
    binary to be signed by the expected publisher before packaging.
#>
[CmdletBinding()]
param(
    [Parameter(Mandatory = $true)][string]$PackageDir,
    [Parameter(Mandatory = $true)][string]$PackageVersion,
    [string]$Rom,
    [switch]$Release,
    [string]$SignedLauncherPath,
    [string]$ExpectedPublisherSubject,
    [string]$ExpectedProfileEkuOid
)

$ErrorActionPreference = 'Stop'
$repo = Split-Path -Parent (Split-Path -Parent $PSScriptRoot)
$package = (Resolve-Path -LiteralPath $PackageDir).ProviderPath
if ($PackageVersion -notmatch '^\d+\.\d+\.\d+$') { throw 'PackageVersion must be X.Y.Z.' }
if ((Split-Path -Leaf $package) -ne "Sightline-v$PackageVersion-win32") {
    throw 'Package directory name and version differ.'
}
if ($Release -and [version]$PackageVersion -lt [version]'0.5.0') {
    throw 'The production portable package begins at version 0.5.0.'
}
if ($Release -and -not $Rom) { throw 'A release portable package requires the ROM-derived excerpt scan.' }
$validation = @{ Path = $package; Version = $PackageVersion }
if ($Rom) { $validation.Rom = $Rom }
& (Join-Path $PSScriptRoot 'validate-package.ps1') @validation
if ($LASTEXITCODE -ne 0) { throw 'Package validation failed; refusing to build portable ZIP.' }

if ($Release) {
    if (-not $SignedLauncherPath -or -not $ExpectedPublisherSubject -or -not $ExpectedProfileEkuOid) {
        throw 'A signed production portable launcher and expected signing identity are required.'
    }
    $launcher = (Resolve-Path -LiteralPath $SignedLauncherPath).ProviderPath
    $productionLauncher = Join-Path $repo 'build\launcher-portable\Sightline.exe'
    if ($launcher -ine $productionLauncher) {
        throw 'Release portable package requires the production portable launcher build output.'
    }
    & (Join-Path $PSScriptRoot 'verify-release-signatures.ps1') `
        -Path @($launcher, (Join-Path $package 'sightline.exe')) `
        -ExpectedPublisherSubject $ExpectedPublisherSubject `
        -ExpectedProfileEkuOid $ExpectedProfileEkuOid
    if ($LASTEXITCODE -ne 0) { throw 'Release signatures did not verify.' }
    $out = Join-Path $repo 'build\portable-release'
    $folderName = "Sightline-v$PackageVersion-portable"
} else {
    & (Join-Path $PSScriptRoot 'build-launcher.ps1') -Portable -PreviewIsolated
    if ($LASTEXITCODE -ne 0) { throw 'Portable launcher build failed.' }
    $launcher = Join-Path $repo 'build\launcher-portable-preview\Sightline.exe'
    $out = Join-Path $repo 'build\portable-preview'
    $folderName = "Sightline-v$PackageVersion-preview-portable"
}
New-Item -ItemType Directory -Force -Path $out | Out-Null
$stageRoot = Join-Path $out ('stage-' + [guid]::NewGuid().ToString('N'))
$folder = Join-Path $stageRoot $folderName
$zip = Join-Path $out ($folderName + '.zip')
if ($Release -and (Test-Path -LiteralPath $zip)) { throw "Refusing to replace existing release ZIP: $zip" }
New-Item -ItemType Directory -Force -Path $folder | Out-Null
try {
    Copy-Item -LiteralPath $launcher -Destination (Join-Path $folder 'Sightline.exe')
    Copy-Item -LiteralPath (Join-Path $package 'sightline.exe') `
        -Destination (Join-Path $folder 'sightline-game.exe')
    Copy-Item -LiteralPath (Join-Path $package 'VERSION.txt') `
        -Destination (Join-Path $folder 'VERSION.txt')
    Get-ChildItem -LiteralPath $package -Filter '*.dll' -File | ForEach-Object {
        Copy-Item -LiteralPath $_.FullName -Destination (Join-Path $folder $_.Name)
    }
    New-Item -ItemType Directory -Force -Path (Join-Path $folder 'data') | Out-Null
    Copy-Item -LiteralPath (Join-Path $package 'data\asset-overrides') `
        -Destination (Join-Path $folder 'data\asset-overrides') -Recurse
    Copy-Item -LiteralPath (Join-Path $package 'LICENSES') `
        -Destination (Join-Path $folder 'LICENSES') -Recurse
    Copy-Item -LiteralPath (Join-Path $PSScriptRoot 'release\Get-Textures-Portable.cmd') `
        -Destination (Join-Path $folder 'Get-Textures.cmd')
    New-Item -ItemType Directory -Force -Path (Join-Path $folder 'tools\mapping') | Out-Null
    foreach ($textureFile in @('get-textures.ps1', 'community-source.json', 'mapping\community.json')) {
        Copy-Item -LiteralPath (Join-Path (Join-Path $package 'tools') $textureFile) `
            -Destination (Join-Path (Join-Path $folder 'tools') $textureFile)
    }
    $readmeTemplate = Join-Path $PSScriptRoot 'release\Portable-README.txt'
    $readme = [System.IO.File]::ReadAllText($readmeTemplate).Replace('{{VERSION}}', "v$PackageVersion")
    if ($Release) {
        $readme = $readme.Replace('{{PREVIEW_LABEL}}', '').Replace('{{UPDATE_NOTE}}',
            'This portable copy does not check for or install updates. To use a' + "`r`n" +
            'newer release, download its ZIP and follow the copy steps above.')
        if ($readme.Contains('preview')) { throw 'Portable release README still describes a preview.' }
    } else {
        $readme = $readme.Replace('{{PREVIEW_LABEL}}', ' PREVIEW').Replace('{{UPDATE_NOTE}}',
            'This portable preview does not check for or install updates. To try a' + "`r`n" +
            'newer portable preview, download its ZIP and follow the copy steps above.')
    }
    if ($readme.Contains('{{')) { throw 'Portable README has an unresolved placeholder.' }
    [System.IO.File]::WriteAllText((Join-Path $folder 'README.txt'), $readme, [System.Text.Encoding]::ASCII)
    if ($Release) {
        Compress-Archive -LiteralPath $folder -DestinationPath $zip -CompressionLevel Optimal
    } else {
        Compress-Archive -LiteralPath $folder -DestinationPath $zip -CompressionLevel Optimal -Force
    }
    Add-Type -AssemblyName System.IO.Compression.FileSystem
    $archive = [System.IO.Compression.ZipFile]::OpenRead($zip)
    try {
        $entries = @($archive.Entries | ForEach-Object { $_.FullName.Replace('\', '/') })
        foreach ($required in @('Sightline.exe', 'sightline-game.exe', 'VERSION.txt',
                                'SDL2.dll', 'libwinpthread-1.dll', 'README.txt',
                                'Get-Textures.cmd', 'tools/get-textures.ps1',
                                'tools/community-source.json', 'tools/mapping/community.json')) {
            if (($entries | Where-Object { $_ -eq "$folderName/$required" }).Count -ne 1) {
                throw "Portable ZIP is missing $required or has an unexpected root."
            }
        }
        if ($entries | Where-Object { $_ -match '(?i)(^|/)baserom\.|\.z64$|eeprom\.bin$' }) {
            throw 'Portable ZIP unexpectedly contains a game file or save.'
        }
    } finally {
        $archive.Dispose()
    }
    $hash = (Get-FileHash -LiteralPath $zip -Algorithm SHA256).Hash
    if ($Release) { Write-Output "Built signed-binary portable release candidate: $zip" }
    else { Write-Output "Built portable preview: $zip" }
    Write-Output "SHA-256: $hash"
} finally {
    $resolvedOut = (Resolve-Path -LiteralPath $out).ProviderPath.TrimEnd('\')
    $resolvedStage = (Resolve-Path -LiteralPath $stageRoot).ProviderPath
    if (-not $resolvedStage.StartsWith($resolvedOut + '\', [StringComparison]::OrdinalIgnoreCase)) {
        throw 'Refusing to remove a staging folder outside portable output.'
    }
    Remove-Item -LiteralPath $resolvedStage -Recurse -Force
}
