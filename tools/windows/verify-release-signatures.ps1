<#
.SYNOPSIS
    Require valid, timestamped Authenticode signatures from one profile.

.DESCRIPTION
    Run after signing the final game executable and installer, and again on
    downloaded update installers before executing them. The expected publisher
    subject and profile EKU come from the approved Sightline certificate profile;
    do not infer either expected value from the file being checked.
#>
[CmdletBinding()]
param(
    [Parameter(Mandatory = $true)][string[]]$Path,
    [Parameter(Mandatory = $true)][string]$ExpectedPublisherSubject,
    [Parameter(Mandatory = $true)][string]$ExpectedProfileEkuOid
)

$ErrorActionPreference = 'Stop'
if ($ExpectedPublisherSubject.Trim().Length -eq 0) {
    throw 'ExpectedPublisherSubject cannot be empty.'
}
if ($ExpectedProfileEkuOid -notmatch '^\d+(\.\d+)+$') {
    throw 'ExpectedProfileEkuOid must be a numeric dotted OID.'
}

foreach ($item in $Path) {
    $file = (Resolve-Path -LiteralPath $item -ErrorAction Stop).Path
    if (-not (Test-Path -LiteralPath $file -PathType Leaf)) {
        throw "Not a file: $file"
    }
    $signature = Get-AuthenticodeSignature -LiteralPath $file
    if ($signature.Status -ne 'Valid') {
        throw "Invalid Authenticode signature on $file`: $($signature.Status) $($signature.StatusMessage)"
    }
    if ($null -eq $signature.SignerCertificate -or
        $signature.SignerCertificate.Subject -cne $ExpectedPublisherSubject) {
        $actual = if ($signature.SignerCertificate) { $signature.SignerCertificate.Subject } else { '<none>' }
        throw "Unexpected signer on $file`: $actual"
    }
    if ($null -eq $signature.TimeStamperCertificate) {
        throw "Missing timestamp on $file"
    }
    $ekus = @($signature.SignerCertificate.Extensions |
        Where-Object { $_.Oid.Value -eq '2.5.29.37' } |
        ForEach-Object {
            ([System.Security.Cryptography.X509Certificates.X509EnhancedKeyUsageExtension]$_).EnhancedKeyUsages |
                ForEach-Object { $_.Value }
        })
    if ($ExpectedProfileEkuOid -cnotin $ekus) {
        throw "Expected profile EKU $ExpectedProfileEkuOid is missing on $file"
    }
    Write-Host "Verified: $file"
}
