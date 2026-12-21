<#
.SYNOPSIS
    Build a no-install portable ZIP from a validated Windows game package.

.DESCRIPTION
    The player supplies the ROM; saves and settings stay inside the extracted
    folder's player-data directory. Preview mode uses an isolated unsigned
    launcher. Release mode requires the production portable launcher and game
    binary to be signed by the expected publisher before packaging.

    -Architecture is required with -Release; a preview still defaults to x86.
    The launcher must be an image of the same width as every .exe and .dll of
    the package, and is checked before anything is staged.
#>
[CmdletBinding()]
param(
    [Parameter(Mandatory = $true)][string]$PackageDir,
    [Parameter(Mandatory = $true)][string]$PackageVersion,
    [string]$XblaToolkitDir,
    [ValidateSet('x86', 'x64')][string]$Architecture = 'x86',
    [string]$Rom,
    [switch]$Release,
    [string]$PreviewOutDir,
    [string]$SignedLauncherPath,
    [string]$ExpectedPublisherSubject,
    [string]$ExpectedProfileEkuOid
)

$ErrorActionPreference = 'Stop'
if ($Release -and -not $PSBoundParameters.ContainsKey('Architecture')) {
    throw 'A release portable package needs an explicit -Architecture x86 or -Architecture x64; refusing before anything is staged.'
}
$repo = Split-Path -Parent (Split-Path -Parent $PSScriptRoot)
$package = (Resolve-Path -LiteralPath $PackageDir).ProviderPath
if (-not $XblaToolkitDir) { throw 'Portable packages require a verified -XblaToolkitDir.' }
$xblaToolkit = (Resolve-Path -LiteralPath $XblaToolkitDir).ProviderPath
foreach ($required in @('vendor\python\python.exe', 'vendor\7z.exe',
                        'tools\windows\prepare-xbla.ps1', 'tools\worldasset\prepare.py',
                        'tools\texpack\prepare.py')) {
    if (-not (Test-Path -LiteralPath (Join-Path $xblaToolkit $required) -PathType Leaf)) {
        throw "XBLA toolkit is incomplete: $required"
    }
}
$manifest = Join-Path $xblaToolkit 'xbla-toolkit-files.sha256'
if (-not (Test-Path -LiteralPath $manifest -PathType Leaf)) { throw 'XBLA toolkit has no file manifest.' }
$expected = @{}
foreach ($line in (Get-Content -LiteralPath $manifest)) {
    if ($line -cnotmatch '^([a-f0-9]{64})  (.+)$') { throw 'Invalid XBLA toolkit manifest row.' }
    $relative = $Matches[2]
    if ($relative -match '(^|/)\.\.(/|$)|^/|:' -or $expected.ContainsKey($relative)) {
        throw "Unsafe or duplicate XBLA toolkit manifest path: $relative"
    }
    $expected[$relative] = $Matches[1]
}
$actualFiles = @(Get-ChildItem -LiteralPath $xblaToolkit -Recurse -File |
    Where-Object { $_.FullName -ne $manifest })
if ($expected.Count -ne $actualFiles.Count) { throw 'XBLA toolkit changed after verification.' }
$prefix = $xblaToolkit.TrimEnd('\') + '\'
foreach ($file in $actualFiles) {
    if (($file.Attributes -band [IO.FileAttributes]::ReparsePoint) -ne 0) {
        throw "XBLA toolkit contains a reparse point: $($file.FullName)"
    }
    $relative = $file.FullName.Substring($prefix.Length).Replace('\', '/')
    $hash = (Get-FileHash -LiteralPath $file.FullName -Algorithm SHA256).Hash.ToLowerInvariant()
    if (-not $expected.ContainsKey($relative) -or $hash -cne $expected[$relative]) {
        throw "XBLA toolkit changed after verification: $relative"
    }
}
& (Join-Path $PSScriptRoot 'validate-package.ps1') -Path (Join-Path $xblaToolkit 'vendor') -Architecture x64 -ImageOnly
if ($LASTEXITCODE -ne 0) { throw 'XBLA toolkit vendor images must all be x64.' }
if ($PackageVersion -notmatch '^\d+\.\d+\.\d+$') { throw 'PackageVersion must be X.Y.Z.' }
$packageArch = if ($Architecture -eq 'x64') { 'win64' } else { 'win32' }
if ((Split-Path -Leaf $package) -ne "Sightline-v$PackageVersion-$packageArch") {
    throw 'Package directory name and version differ.'
}
if ($Release -and [version]$PackageVersion -lt [version]'0.5.0') {
    throw 'The production portable package begins at version 0.5.0.'
}
if ($Release -and -not $Rom) { throw 'A release portable package requires the ROM-derived excerpt scan.' }
if ($Release -and $PreviewOutDir) { throw 'PreviewOutDir is only for local previews.' }
$validation = @{ Path = $package; Version = $PackageVersion; Architecture = $Architecture }
if ($Rom) { $validation.Rom = $Rom }
& (Join-Path $PSScriptRoot 'validate-package.ps1') @validation
if ($LASTEXITCODE -ne 0) { throw 'Package validation failed; refusing to build portable ZIP.' }

if ($Release) {
    if (-not $SignedLauncherPath -or -not $ExpectedPublisherSubject -or -not $ExpectedProfileEkuOid) {
        throw 'A signed production portable launcher and expected signing identity are required.'
    }
    $launcher = (Resolve-Path -LiteralPath $SignedLauncherPath).ProviderPath
    $launcherFolder = if ($Architecture -eq 'x64') { 'launcher-portable-win64' } else { 'launcher-portable' }
    $productionLauncher = Join-Path $repo "build\$launcherFolder\Sightline.exe"
    if ($launcher -ine $productionLauncher) {
        throw 'Release portable package requires the production portable launcher build output.'
    }
    & (Join-Path $PSScriptRoot 'verify-release-signatures.ps1') `
        -Path @($launcher, (Join-Path $package 'sightline.exe')) `
        -ExpectedPublisherSubject $ExpectedPublisherSubject `
        -ExpectedProfileEkuOid $ExpectedProfileEkuOid
    if ($LASTEXITCODE -ne 0) { throw 'Release signatures did not verify.' }
    $outFolder = if ($Architecture -eq 'x64') { 'portable-release-win64' } else { 'portable-release' }
    $out = Join-Path $repo "build\$outFolder"
    $folderName = if ($Architecture -eq 'x64') { "Sightline-v$PackageVersion-win64-portable" } else { "Sightline-v$PackageVersion-portable" }
} else {
    & (Join-Path $PSScriptRoot 'build-launcher.ps1') -Architecture $Architecture -Portable -PreviewIsolated
    if ($LASTEXITCODE -ne 0) { throw 'Portable launcher build failed.' }
    $launcherFolder = if ($Architecture -eq 'x64') { 'launcher-portable-preview-win64' } else { 'launcher-portable-preview' }
    $outFolder = if ($Architecture -eq 'x64') { 'portable-preview-win64' } else { 'portable-preview' }
    $launcher = Join-Path $repo "build\$launcherFolder\Sightline.exe"
    $out = Join-Path $repo "build\$outFolder"
    $folderName = if ($Architecture -eq 'x64') { "Sightline-v$PackageVersion-preview-win64-portable" } else { "Sightline-v$PackageVersion-preview-portable" }
    if ($PreviewOutDir) {
        $buildRoot = (Resolve-Path -LiteralPath (Join-Path $repo 'build')).ProviderPath.TrimEnd('\')
        $out = (Resolve-Path -LiteralPath (New-Item -ItemType Directory -Force -Path $PreviewOutDir)).ProviderPath
        if (-not $out.StartsWith($buildRoot + '\', [StringComparison]::OrdinalIgnoreCase)) {
            throw 'PreviewOutDir must be inside this repository build folder.'
        }
    }
}
& (Join-Path $PSScriptRoot 'validate-package.ps1') -Path $launcher -Architecture $Architecture -ImageOnly
if ($LASTEXITCODE -ne 0) { throw "Portable launcher $launcher is not $Architecture; refusing a mixed-architecture ZIP." }
New-Item -ItemType Directory -Force -Path $out | Out-Null
$stageRoot = Join-Path $out ('stage-' + [guid]::NewGuid().ToString('N'))
$folder = Join-Path $stageRoot $folderName
$zip = Join-Path $out ($folderName + '.zip')
if ($Release -and (Test-Path -LiteralPath $zip)) { throw "Refusing to replace existing release ZIP: $zip" }
New-Item -ItemType Directory -Force -Path $folder | Out-Null
try {
    Copy-Item -LiteralPath $launcher -Destination (Join-Path $folder 'Sightline.exe')
    Copy-Item -LiteralPath $launcher -Destination (Join-Path $folder 'Sightline Launcher.exe')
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
    Copy-Item -LiteralPath (Join-Path $PSScriptRoot 'release\Prepare-XBLA-Portable.cmd') `
        -Destination (Join-Path $folder 'Prepare-XBLA.cmd')
    New-Item -ItemType Directory -Force -Path (Join-Path $folder 'tools') | Out-Null
    Copy-Item -LiteralPath (Join-Path $PSScriptRoot 'release\Prepare-XBLA-Portable.ps1') `
        -Destination (Join-Path $folder 'tools\Prepare-XBLA.ps1')
    Copy-Item -LiteralPath $xblaToolkit -Destination (Join-Path $folder 'tools\xbla') -Recurse
    # The launcher's Share recording button runs this from tools\ beside it.
    Copy-Item -LiteralPath (Join-Path $PSScriptRoot 'export-run.ps1') `
        -Destination (Join-Path $folder 'tools\export-run.ps1')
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
    foreach ($required in @('Sightline.exe', 'Sightline Launcher.exe', 'sightline-game.exe', 'VERSION.txt',
                                'SDL2.dll', 'libwinpthread-1.dll', 'README.txt',
                                'Get-Textures.cmd', 'Prepare-XBLA.cmd', 'tools/Prepare-XBLA.ps1',
                                'tools/xbla/xbla-toolkit-files.sha256',
                                'tools/xbla/tools/windows/prepare-xbla.ps1',
                                'tools/get-textures.ps1', 'tools/export-run.ps1',
                                'tools/community-source.json', 'tools/mapping/community.json')) {
            if (($entries | Where-Object { $_ -eq "$folderName/$required" }).Count -ne 1) {
                throw "Portable ZIP is missing $required or has an unexpected root."
            }
        }
        $toolkitEntries = @($entries | Where-Object { $_.StartsWith("$folderName/tools/xbla/", [StringComparison]::Ordinal) -and -not $_.EndsWith('/') })
        if ($toolkitEntries.Count -ne $expected.Count + 1) {
            throw 'Portable ZIP does not contain exactly the verified XBLA toolkit files.'
        }
        $toolkitEntryCounts = @{}
        foreach ($entry in $toolkitEntries) {
            if (-not $toolkitEntryCounts.ContainsKey($entry)) { $toolkitEntryCounts[$entry] = 0 }
            $toolkitEntryCounts[$entry]++
        }
        foreach ($relative in $expected.Keys) {
            $entry = "$folderName/tools/xbla/$relative"
            if (-not $toolkitEntryCounts.ContainsKey($entry) -or $toolkitEntryCounts[$entry] -ne 1) {
                throw "Portable ZIP is missing a verified XBLA toolkit file: $relative"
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
