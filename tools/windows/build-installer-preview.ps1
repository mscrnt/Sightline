<#
.SYNOPSIS
    Compile an installer from a validated game package and XBLA toolkit.

.DESCRIPTION
    By default this builds an isolated, unsigned preview. -Release requires
    a validated package with a signed game executable and a separately signed
    production launcher. With -SignReleaseInstaller, Inno signs both its setup
    image and embedded uninstaller through the local Azure CLI signing helper.
    Without that switch it compiles an unsigned candidate. This script never
    publishes or installs.
#>
[CmdletBinding()]
param(
    [Parameter(Mandatory = $true)][string]$PackageDir,
    [Parameter(Mandatory = $true)][string]$PackageVersion,
    [Parameter(Mandatory = $true)][string]$XblaToolkitDir,
    [string]$Rom,
    [switch]$Release,
    [switch]$SignReleaseInstaller,
    [string]$SignedLauncherPath,
    [string]$ExpectedPublisherSubject,
    [string]$ExpectedProfileEkuOid,
    [string]$InnoCompiler = 'C:\Program Files (x86)\Inno Setup 6\ISCC.exe'
)

$ErrorActionPreference = 'Stop'
$repo = Split-Path -Parent (Split-Path -Parent $PSScriptRoot)
$package = (Resolve-Path -LiteralPath $PackageDir).ProviderPath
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
if (-not (Test-Path -LiteralPath $InnoCompiler -PathType Leaf)) { throw "Inno Setup compiler is missing: $InnoCompiler" }
if ($PackageVersion -notmatch '^\d+\.\d+\.\d+$') { throw 'PackageVersion must be X.Y.Z.' }
if ($SignReleaseInstaller -and -not $Release) { throw 'Local installer signing requires -Release.' }
if ((Split-Path -Leaf $package) -ne "Sightline-v$PackageVersion-win32") { throw 'Package directory name and version differ.' }
if ($Release -and -not $Rom) { throw 'A release installer requires the ROM-derived excerpt scan.' }

$validator = Join-Path $PSScriptRoot 'validate-package.ps1'
$validation = @{ Path = $package; Version = $PackageVersion }
if ($Rom) { $validation.Rom = $Rom }
& $validator @validation
if ($LASTEXITCODE -ne 0) { throw 'Package validation failed; refusing to build installer.' }

if ($Release) {
    if ([version]$PackageVersion -lt [version]'0.5.0') {
        throw 'The production installer begins at version 0.5.0.'
    }
    if (-not $SignedLauncherPath -or -not $ExpectedPublisherSubject -or -not $ExpectedProfileEkuOid) {
        throw 'A signed production launcher and expected signing identity are required.'
    }
    $launcher = (Resolve-Path -LiteralPath $SignedLauncherPath).ProviderPath
    $productionLauncher = Join-Path $repo 'build\launcher\Sightline.exe'
    if ($launcher -ine $productionLauncher) {
        throw 'Release installer requires the production launcher build output.'
    }
    $signing = @{
        Path = @($launcher, (Join-Path $package 'sightline.exe'))
        ExpectedPublisherSubject = $ExpectedPublisherSubject
        ExpectedProfileEkuOid = $ExpectedProfileEkuOid
    }
    & (Join-Path $PSScriptRoot 'verify-release-signatures.ps1') @signing
    $outputRoot = Join-Path $repo 'build\installer-release'
    $installerVersion = $PackageVersion
} else {
    & (Join-Path $PSScriptRoot 'build-launcher.ps1') -PreviewIsolated
    if ($LASTEXITCODE -ne 0) { throw 'Launcher build failed.' }
    $launcher = Join-Path $repo 'build\launcher-preview\Sightline.exe'
    $outputRoot = Join-Path $repo 'build\installer-preview'
    $installerVersion = "$PackageVersion-preview"
}
$output = Join-Path $outputRoot ('candidate-' + [guid]::NewGuid().ToString('N'))
New-Item -ItemType Directory -Force -Path $output | Out-Null
$script = Join-Path $PSScriptRoot 'installer\sightline.iss'
$pin = Get-Content -LiteralPath (Join-Path $package 'tools\community-source.json') -Raw | ConvertFrom-Json
if ($pin.repo -notmatch '^[A-Za-z0-9._-]+/[A-Za-z0-9._-]+$' -or
    $pin.pinned.tag -notmatch '^[A-Za-z0-9._-]+$' -or
    $pin.pinned.asset -notmatch '^[A-Za-z0-9._-]+$' -or
    $pin.pinned.sha256 -notmatch '^[a-fA-F0-9]{64}$') {
    throw 'Community HD pin has an invalid repository, tag, asset name, or SHA-256.'
}
$communityUrl = "https://github.com/$($pin.repo)/releases/download/$($pin.pinned.tag)/$($pin.pinned.asset)"
$args = @("/DPayloadDir=$package", "/DLauncherPath=$launcher", "/DPreviewVersion=$installerVersion",
    "/DCommunityUrl=$communityUrl", "/DCommunitySha=$($pin.pinned.sha256)",
    "/DXblaToolkitDir=$xblaToolkit", "/O$output", $script)
if (-not $Release) { $args += '/DPreviewIsolated=1' }
if ($SignReleaseInstaller) {
    $signTemp = Join-Path $repo ('build\installer-signing-temp\run-' + [guid]::NewGuid().ToString('N'))
    New-Item -ItemType Directory -Force -Path $signTemp | Out-Null
    $signer = Join-Path $PSScriptRoot 'sign-inno-local.cmd'
    if ($signer.Contains(' ')) { throw 'Local Inno signing requires a checkout path without spaces.' }
    $signCommand = 'SightlineLocal=' + $signer + ' $f'
    $args = @("/S$signCommand", '/DSignReleaseInstaller=1') + $args
    $oldTemp = $env:TEMP
    $oldTmp = $env:TMP
    $oldSignTenant = $env:SL_SIGN_TENANT_ID
    $oldSignPublisher = $env:SL_SIGN_PUBLISHER
    $oldSignEku = $env:SL_SIGN_EKU
    try {
        $env:TEMP = $signTemp
        $env:TMP = $signTemp
        $env:SL_SIGN_TENANT_ID = '23ff68fa-86dc-4ec6-950b-7d081888d720'
        $env:SL_SIGN_PUBLISHER = $ExpectedPublisherSubject
        $env:SL_SIGN_EKU = $ExpectedProfileEkuOid
        & $InnoCompiler @args
        $compileExit = $LASTEXITCODE
    } finally {
        $env:TEMP = $oldTemp
        $env:TMP = $oldTmp
        $env:SL_SIGN_TENANT_ID = $oldSignTenant
        $env:SL_SIGN_PUBLISHER = $oldSignPublisher
        $env:SL_SIGN_EKU = $oldSignEku
    }
} else {
    & $InnoCompiler @args
    $compileExit = $LASTEXITCODE
}
if ($compileExit -ne 0) { throw 'Installer compilation failed.' }
$installer = Join-Path $output "Sightline-v$installerVersion-setup.exe"
if (-not (Test-Path -LiteralPath $installer -PathType Leaf)) { throw 'Expected installer output is missing.' }
if ($Release) {
    if ($SignReleaseInstaller) {
        & (Join-Path $PSScriptRoot 'verify-release-signatures.ps1') `
            -Path @($installer) `
            -ExpectedPublisherSubject $ExpectedPublisherSubject `
            -ExpectedProfileEkuOid $ExpectedProfileEkuOid
        Write-Output "Built signed release installer with signed uninstaller: $installer"
    } else {
        Write-Output "Built unsigned release installer candidate for signing: $installer"
    }
} else {
    Write-Output "Built unsigned preview: $installer"
}
