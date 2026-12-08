<#
.SYNOPSIS
    Seal a signed Windows game package for release.

.DESCRIPTION
    The normal packager records hashes before Authenticode signing. This script
    verifies the signed game, writes a fresh file census for the signed bytes,
    validates the result, and creates a new ZIP and SHA-256 file. It never
    overwrites the unsigned package or an existing sealed output.

    -Architecture has no default: x86 seals Sightline-vX.Y.Z-win32 and x64
    seals Sightline-vX.Y.Z-win64. Every .exe and .dll of the signed package is
    checked against it before any output is created, and both validations of
    the sealed result run with it.
#>
[CmdletBinding()]
param(
    [Parameter(Mandatory = $true)][string]$SignedPackageDir,
    [Parameter(Mandatory = $true)][string]$Version,
    [Parameter(Mandatory = $true)][ValidateSet('x86', 'x64')][string]$Architecture,
    [Parameter(Mandatory = $true)][string]$Rom,
    [Parameter(Mandatory = $true)][string]$ExpectedPublisherSubject,
    [Parameter(Mandatory = $true)][string]$ExpectedProfileEkuOid,
    [Parameter(Mandatory = $true)][string]$OutDir
)

$ErrorActionPreference = 'Stop'
if ($Version -notmatch '^\d+\.\d+\.\d+$') { throw 'Version must be X.Y.Z.' }
$source = (Resolve-Path -LiteralPath $SignedPackageDir).ProviderPath.TrimEnd('\')
$packageArch = if ($Architecture -eq 'x64') { 'win64' } else { 'win32' }
$name = "Sightline-v$Version-$packageArch"
if ((Split-Path -Leaf $source) -cne $name) {
    throw "Package directory '$(Split-Path -Leaf $source)' does not match version $Version and architecture $Architecture (expected '$name')."
}
$repo = Split-Path -Parent (Split-Path -Parent $PSScriptRoot)
$build = (Resolve-Path -LiteralPath (Join-Path $repo 'build')).ProviderPath.TrimEnd('\')
$target = [IO.Path]::GetFullPath($OutDir).TrimEnd('\')
if (-not $target.StartsWith($build + '\', [StringComparison]::OrdinalIgnoreCase)) {
    throw 'Sealed output must be inside this repository build directory.'
}
if (Test-Path -LiteralPath $target) { throw 'Sealed output already exists; choose a fresh directory.' }

$validator = Join-Path $PSScriptRoot 'validate-package.ps1'
& $validator -Path $source -Architecture $Architecture -ImageOnly
if ($LASTEXITCODE -ne 0) { throw "Signed package holds an image that is not $Architecture; refusing to seal." }

& (Join-Path $PSScriptRoot 'verify-release-signatures.ps1') `
    -Path (Join-Path $source 'sightline.exe') `
    -ExpectedPublisherSubject $ExpectedPublisherSubject `
    -ExpectedProfileEkuOid $ExpectedProfileEkuOid

$versionFile = Join-Path $source 'VERSION.txt'
$lines = [IO.File]::ReadAllLines($versionFile)
$marker = [Array]::IndexOf($lines, 'files (sha256  size  path)')
if ($marker -lt 1) { throw 'VERSION.txt has no file census.' }
$header = @($lines[0..$marker])
if (($header | Where-Object { $_ -cmatch '^version\s+' }).Count -ne 1 -or
    -not ($header | Where-Object { $_ -cmatch "^version\s+$([regex]::Escape($Version))\s*$" })) {
    throw 'VERSION.txt has the wrong release version.'
}

$stageParent = Join-Path $target 'stage'
$stage = Join-Path $stageParent $name
$zip = Join-Path $target ($name + '.zip')
$shaFile = $zip + '.sha256'
New-Item -ItemType Directory -Path $stageParent -Force | Out-Null
Copy-Item -LiteralPath $source -Destination $stage -Recurse
if (-not (Test-Path -LiteralPath (Join-Path $stage 'sightline.exe'))) {
    throw 'Package copy did not retain the expected root.'
}

$stagePrefix = $stage.TrimEnd('\') + '\'
$census = New-Object System.Collections.Generic.List[string]
foreach ($line in $header) { $census.Add($line) }
foreach ($file in (Get-ChildItem -LiteralPath $stage -Recurse -File | Sort-Object FullName)) {
    if ($file.Name -ceq 'VERSION.txt' -and $file.DirectoryName -ceq $stage) { continue }
    $relative = $file.FullName.Substring($stagePrefix.Length).Replace('\', '/')
    $hash = (Get-FileHash -LiteralPath $file.FullName -Algorithm SHA256).Hash.ToLowerInvariant()
    $census.Add(('{0}  {1,10}  {2}' -f $hash, $file.Length, $relative))
}
$census.Add(('(this file)  {0,10}  VERSION.txt' -f ''))
[IO.File]::WriteAllText((Join-Path $stage 'VERSION.txt'),
    (($census -join "`n") + "`n"), (New-Object Text.UTF8Encoding($false)))

& $validator -Path $stage -Version $Version -Architecture $Architecture -Rom $Rom
if ($LASTEXITCODE -ne 0) { throw 'Signed stage failed package validation.' }
Compress-Archive -LiteralPath $stage -DestinationPath $zip -CompressionLevel Optimal
& $validator -Path $zip -Version $Version -Architecture $Architecture -Rom $Rom
if ($LASTEXITCODE -ne 0) { throw 'Signed ZIP failed package validation.' }
$zipHash = (Get-FileHash -LiteralPath $zip -Algorithm SHA256).Hash.ToLowerInvariant()
[IO.File]::WriteAllText($shaFile, "$zipHash  $name.zip`n", (New-Object Text.UTF8Encoding($false)))
Write-Output "Sealed signed package: $zip"
Write-Output "SHA-256: $zipHash"
