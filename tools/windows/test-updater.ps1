<#
.SYNOPSIS
    Exercise the installed update checker with signed local fixtures.

.DESCRIPTION
    The test intercepts only network calls and process start. It runs the
    production updater script in a child PowerShell with real Authenticode
    verification, a signed launcher, and a signed installer. No installer is
    executed and no public release is required.
#>
[CmdletBinding()]
param(
    [Parameter(Mandatory = $true)][string]$SignedLauncherPath,
    [Parameter(Mandatory = $true)][string]$SignedInstallerPath
)

$ErrorActionPreference = 'Stop'
$repo = Split-Path -Parent (Split-Path -Parent $PSScriptRoot)
$launcher = (Resolve-Path -LiteralPath $SignedLauncherPath).ProviderPath
$installer = (Resolve-Path -LiteralPath $SignedInstallerPath).ProviderPath
$launcherSig = Get-AuthenticodeSignature -LiteralPath $launcher
$installerSig = Get-AuthenticodeSignature -LiteralPath $installer
if ($launcherSig.Status -ne 'Valid' -or $installerSig.Status -ne 'Valid' -or
    $launcherSig.SignerCertificate.Subject -cne $installerSig.SignerCertificate.Subject) {
    throw 'The test needs a valid, same-publisher launcher and installer.'
}

$root = Join-Path $repo ('build\updater-test\run-' + [guid]::NewGuid().ToString('N'))
$app = Join-Path $root 'app'
$tools = Join-Path $app 'tools'
$localData = Join-Path $root 'local-data'
New-Item -ItemType Directory -Force -Path $tools, $localData | Out-Null
Copy-Item -LiteralPath $launcher -Destination (Join-Path $app 'Sightline.exe')
Copy-Item -LiteralPath (Join-Path $PSScriptRoot 'launcher\update-sightline.ps1') `
    -Destination (Join-Path $tools 'update-sightline.ps1')
[IO.File]::WriteAllText((Join-Path $app 'VERSION.txt'), "version            0.4.9`n")
$fixtureInstaller = Join-Path $root 'signed-installer.exe'
Copy-Item -LiteralPath $installer -Destination $fixtureInstaller
$hash = (Get-FileHash -LiteralPath $fixtureInstaller -Algorithm SHA256).Hash.ToLowerInvariant()
$child = Join-Path $root 'run-case.ps1'
@'
param($Updater, $ReleaseFixture, $InstallerFixture, $LaunchRecord, $LocalData)
$env:LOCALAPPDATA = $LocalData
function Invoke-RestMethod {
    param($Uri, $Headers, $TimeoutSec)
    Get-Content -LiteralPath $ReleaseFixture -Raw | ConvertFrom-Json
}
function Invoke-WebRequest {
    param($Uri, $OutFile, $Headers, $TimeoutSec)
    Copy-Item -LiteralPath $InstallerFixture -Destination $OutFile
}
function Start-Process {
    param($FilePath, $WorkingDirectory)
    [IO.File]::WriteAllText($LaunchRecord, $FilePath)
}
& $Updater -Quiet -AcceptUpdate
exit $LASTEXITCODE
'@ | Set-Content -LiteralPath $child -Encoding UTF8

function Run-Case {
    param([string]$Name, [string]$Tag, [string]$Digest, [bool]$HasAsset,
          [int]$ExpectedExit)
    $record = Join-Path $root ($Name + '.started')
    $releaseFile = Join-Path $root ($Name + '.json')
    $assetName = "Sightline-v$Tag-setup.exe"
    $assets = if ($HasAsset) {
        @(@{
            name = $assetName
            digest = "sha256:$Digest"
            browser_download_url = "https://github.com/mscrnt/Sightline/releases/download/v$Tag/$assetName"
        })
    } else { @() }
    @{ tag_name = "v$Tag"; draft = $false; prerelease = $false; assets = $assets } |
        ConvertTo-Json -Depth 5 | Set-Content -LiteralPath $releaseFile -Encoding UTF8
    & "$env:SystemRoot\System32\WindowsPowerShell\v1.0\powershell.exe" -NoProfile `
        -ExecutionPolicy Bypass -File $child (Join-Path $tools 'update-sightline.ps1') `
        $releaseFile $fixtureInstaller $record $localData
    $exit = $LASTEXITCODE
    if ($exit -ne $ExpectedExit) { throw "$Name returned $exit, expected $ExpectedExit." }
    if (($ExpectedExit -eq 10) -ne (Test-Path -LiteralPath $record)) {
        throw "$Name launched an installer unexpectedly or failed to launch it."
    }
    if ($ExpectedExit -eq 10) {
        $started = [IO.File]::ReadAllText($record)
        if ((Get-FileHash -LiteralPath $started -Algorithm SHA256).Hash.ToLowerInvariant() -cne $hash) {
            throw "$Name launched a different installer."
        }
    }
    Write-Output "$Name`: pass"
}

Run-Case -Name 'signed-update' -Tag '0.5.0' -Digest $hash -HasAsset $true -ExpectedExit 10
Run-Case -Name 'bad-checksum' -Tag '0.5.0' -Digest ('0' * 64) -HasAsset $true -ExpectedExit 1
Run-Case -Name 'missing-installer' -Tag '0.5.0' -Digest $hash -HasAsset $false -ExpectedExit 0
Run-Case -Name 'already-current' -Tag '0.4.9' -Digest $hash -HasAsset $true -ExpectedExit 0
Write-Output "Fixtures: $root"
