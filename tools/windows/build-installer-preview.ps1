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

    -Architecture is required with -Release; a preview still defaults to x86.
    The launcher (installed as Sightline.exe, Sightline Launcher.exe and the
    setup-time ROM check) must be an image of the same width as every .exe and
    .dll of the package, and is checked before the installer is compiled.

    -TestIdentity <8 lowercase hex> builds a DISPOSABLE unsigned test preview:
    AppId SightlineTestPreview-<id>, install folder
    %LOCALAPPDATA%\Programs\Sightline Test <id>, player data
    %LOCALAPPDATA%\sightline-test-<id>, registry HKCU\Software\SightlineTest-<id>,
    Start menu group "Sightline Test <id>", no desktop shortcut, and a launcher
    built for that identity. It is refused with -Release, -SignReleaseInstaller
    and every signing input, and writes to build\installer-test-<id>[-win64].
#>
[CmdletBinding()]
param(
    [Parameter(Mandatory = $true)][string]$PackageDir,
    [Parameter(Mandatory = $true)][string]$PackageVersion,
    [Parameter(Mandatory = $true)][string]$XblaToolkitDir,
    [ValidateSet('x86', 'x64')][string]$Architecture = 'x86',
    [string]$Rom,
    [switch]$Release,
    [switch]$SignReleaseInstaller,
    [string]$SignedLauncherPath,
    [string]$ExpectedPublisherSubject,
    [string]$ExpectedProfileEkuOid,
    [string]$TestIdentity,
    [string]$InnoCompiler = 'C:\Program Files (x86)\Inno Setup 6\ISCC.exe'
)

$ErrorActionPreference = 'Stop'
if ($PSBoundParameters.ContainsKey('TestIdentity')) {
    if ($TestIdentity -cnotmatch '^[0-9a-f]{8}$') { throw 'TestIdentity must be exactly 8 lowercase hexadecimal characters.' }
    if ($Release -or $SignReleaseInstaller -or $SignedLauncherPath -or $ExpectedPublisherSubject -or $ExpectedProfileEkuOid) {
        throw 'TestIdentity is an unsigned preview only; refusing it with -Release or any signing input.'
    }
}
if ($Release -and -not $PSBoundParameters.ContainsKey('Architecture')) {
    throw 'A release installer needs an explicit -Architecture x86 or -Architecture x64; refusing before anything is built.'
}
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
# The toolkit's vendor runtime, including the 7-Zip helper that setup runs
# from {tmp}, is x64 for both installer widths (build-xbla-runtime.ps1).
& (Join-Path $PSScriptRoot 'validate-package.ps1') -Path (Join-Path $xblaToolkit 'vendor') -Architecture x64 -ImageOnly
if ($LASTEXITCODE -ne 0) { throw 'XBLA toolkit vendor images must all be x64; refusing to build the installer.' }
if (-not (Test-Path -LiteralPath $InnoCompiler -PathType Leaf)) { throw "Inno Setup compiler is missing: $InnoCompiler" }
if ($PackageVersion -notmatch '^\d+\.\d+\.\d+$') { throw 'PackageVersion must be X.Y.Z.' }
if ($SignReleaseInstaller -and -not $Release) { throw 'Local installer signing requires -Release.' }
$packageArch = if ($Architecture -eq 'x64') { 'win64' } else { 'win32' }
if ((Split-Path -Leaf $package) -ne "Sightline-v$PackageVersion-$packageArch") { throw 'Package directory name and version differ.' }
if ($Release -and -not $Rom) { throw 'A release installer requires the ROM-derived excerpt scan.' }

$validator = Join-Path $PSScriptRoot 'validate-package.ps1'
$validation = @{ Path = $package; Version = $PackageVersion; Architecture = $Architecture }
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
    $launcherFolder = if ($Architecture -eq 'x64') { 'launcher-win64' } else { 'launcher' }
    $productionLauncher = Join-Path $repo "build\$launcherFolder\Sightline.exe"
    if ($launcher -ine $productionLauncher) {
        throw 'Release installer requires the production launcher build output.'
    }
    $signing = @{
        Path = @($launcher, (Join-Path $package 'sightline.exe'))
        ExpectedPublisherSubject = $ExpectedPublisherSubject
        ExpectedProfileEkuOid = $ExpectedProfileEkuOid
    }
    & (Join-Path $PSScriptRoot 'verify-release-signatures.ps1') @signing
    $outputFolder = if ($Architecture -eq 'x64') { 'installer-release-win64' } else { 'installer-release' }
    $outputRoot = Join-Path $repo "build\$outputFolder"
    $installerVersion = $PackageVersion
} elseif ($TestIdentity) {
    & (Join-Path $PSScriptRoot 'build-launcher.ps1') -Architecture $Architecture -PreviewIsolated -TestIdentity $TestIdentity
    if ($LASTEXITCODE -ne 0) { throw 'Launcher build failed.' }
    $suffix = if ($Architecture -eq 'x64') { '-win64' } else { '' }
    $launcher = Join-Path $repo "build\launcher-test-$TestIdentity$suffix\Sightline.exe"
    $outputRoot = Join-Path $repo "build\installer-test-$TestIdentity$suffix"
    $installerVersion = "$PackageVersion-test-$TestIdentity"
} else {
    & (Join-Path $PSScriptRoot 'build-launcher.ps1') -Architecture $Architecture -PreviewIsolated
    if ($LASTEXITCODE -ne 0) { throw 'Launcher build failed.' }
    $launcherFolder = if ($Architecture -eq 'x64') { 'launcher-preview-win64' } else { 'launcher-preview' }
    $outputFolder = if ($Architecture -eq 'x64') { 'installer-preview-win64' } else { 'installer-preview' }
    $launcher = Join-Path $repo "build\$launcherFolder\Sightline.exe"
    $outputRoot = Join-Path $repo "build\$outputFolder"
    $installerVersion = "$PackageVersion-preview"
}
& $validator -Path $launcher -Architecture $Architecture -ImageOnly
if ($LASTEXITCODE -ne 0) { throw "Launcher $launcher is not $Architecture; refusing a mixed-architecture installer." }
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
# The artwork page links to the pack's project page for its credits. It is
# the pin's own upstream, accepted only as the GitHub page of the pinned
# repository (whose name the check above limits to safe characters).
$communityProjectUrl = "https://github.com/$($pin.repo)"
if (-not ($pin.upstream -is [string]) -or $pin.upstream -cne $communityProjectUrl) {
    throw 'Community HD pin upstream must be the GitHub page of the pinned repository.'
}
$communityUrl = "https://github.com/$($pin.repo)/releases/download/$($pin.pinned.tag)/$($pin.pinned.asset)"
$args = @("/DPayloadDir=$package", "/DLauncherPath=$launcher", "/DPreviewVersion=$installerVersion",
    "/DCommunityUrl=$communityUrl", "/DCommunitySha=$($pin.pinned.sha256)",
    "/DCommunityProjectUrl=$communityProjectUrl",
    "/DXblaToolkitDir=$xblaToolkit", "/O$output", $script)
if ($Architecture -eq 'x64') { $args += '/DWin64Payload=1' }
if (-not $Release) { $args += '/DPreviewIsolated=1' }
if ($TestIdentity) { $args += "/DTestIdentity=$TestIdentity" }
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
