<#
.SYNOPSIS
    Sign selected local build outputs using the Sightline Azure profile.

.DESCRIPTION
    Requires an Azure CLI login to the specified tenant and the Microsoft
    ArtifactSigning PowerShell module. It signs only unsigned files below this
    checkout's build directory, then verifies publisher, timestamp, and EKU.
    It does not package, install, or publish anything.
#>
[CmdletBinding()]
param(
    [Parameter(Mandatory = $true)][string[]]$Path,
    [Parameter(Mandatory = $true)][string]$TenantId,
    [Parameter(Mandatory = $true)][string]$ExpectedPublisherSubject,
    [Parameter(Mandatory = $true)][string]$ExpectedProfileEkuOid,
    [string]$ModulePath
)

$ErrorActionPreference = 'Stop'
$repo = Split-Path -Parent (Split-Path -Parent $PSScriptRoot)
$build = (Resolve-Path -LiteralPath (Join-Path $repo 'build')).ProviderPath.TrimEnd('\')
$az = Get-Command az -ErrorAction SilentlyContinue
if ($az) { $azPath = $az.Source }
else {
    $azPath = 'C:\Program Files\Microsoft SDKs\Azure\CLI2\wbin\az.cmd'
    if (-not (Test-Path -LiteralPath $azPath -PathType Leaf)) {
        throw 'Azure CLI is missing. Install it and sign in to the Sightline tenant first.'
    }
}
$priorErrorAction = $ErrorActionPreference
try {
    $ErrorActionPreference = 'Continue'
    $accountJson = & $azPath account show -o json 2>$null
    $azExit = $LASTEXITCODE
} finally {
    $ErrorActionPreference = $priorErrorAction
}
if ($azExit -ne 0 -or -not $accountJson) {
    throw 'Azure CLI has no active login. Run az login --tenant <Sightline tenant ID> --use-device-code.'
}
$account = $accountJson | ConvertFrom-Json
if ($account.tenantId -ine $TenantId) {
    throw "Azure CLI is signed in to tenant $($account.tenantId), expected $TenantId."
}

if (-not $ModulePath) {
    $ModulePath = Join-Path $build 'signing-tools\ArtifactSigning.0.1.22\ArtifactSigning.psd1'
}
if (-not (Test-Path -LiteralPath $ModulePath -PathType Leaf)) {
    throw 'The Microsoft ArtifactSigning module is missing.'
}
$resolved = @()
foreach ($item in $Path) {
    $file = (Resolve-Path -LiteralPath $item).ProviderPath
    if (-not $file.StartsWith($build + '\', [StringComparison]::OrdinalIgnoreCase)) {
        throw "Signing input is outside this checkout's build directory: $file"
    }
    if (-not (Test-Path -LiteralPath $file -PathType Leaf)) { throw "Not a file: $file" }
    $existing = Get-AuthenticodeSignature -LiteralPath $file
    if ($existing.Status -ne 'NotSigned') { throw "Signing input is already signed or invalid: $file" }
    $resolved += $file
}
if ($resolved.Count -ne ($resolved | Select-Object -Unique).Count) {
    throw 'Signing inputs must be unique.'
}

$oldTenant = $env:AZURE_TENANT_ID
$oldPath = $env:PATH
try {
    $env:AZURE_TENANT_ID = $TenantId
    $env:PATH = "$(Split-Path -Parent $azPath);$oldPath"
    Import-Module -Name $ModulePath -Force
    Invoke-ArtifactSigning -Endpoint 'https://eus.codesigning.azure.net/' `
        -CodeSigningAccountName 'sightline-signing' `
        -CertificateProfileName 'sightline' `
        -Files ($resolved -join ',') `
        -FileDigest SHA256 `
        -TimestampRfc3161 'http://timestamp.acs.microsoft.com' `
        -TimestampDigest SHA256 `
        -ExcludeEnvironmentCredential `
        -ExcludeWorkloadIdentityCredential `
        -ExcludeManagedIdentityCredential `
        -ExcludeSharedTokenCacheCredential `
        -ExcludeVisualStudioCredential `
        -ExcludeVisualStudioCodeCredential `
        -ExcludeAzurePowerShellCredential `
        -ExcludeAzureDeveloperCliCredential `
        -ExcludeInteractiveBrowserCredential `
        -Timeout 120 `
        -ErrorAction Stop
    & (Join-Path $PSScriptRoot 'verify-release-signatures.ps1') `
        -Path $resolved `
        -ExpectedPublisherSubject $ExpectedPublisherSubject `
        -ExpectedProfileEkuOid $ExpectedProfileEkuOid
} finally {
    $env:AZURE_TENANT_ID = $oldTenant
    $env:PATH = $oldPath
}
