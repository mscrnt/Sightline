<#
.SYNOPSIS
  Run native and synthetic installer gates on a trusted Windows runner.
.DESCRIPTION
  The owned ROM stays outside the checkout. A temporary checked copy gives
  the existing tests their expected path, and this script removes that copy.
  No package is signed, installed, or published by this script.
#>
[CmdletBinding()]
param(
    [Parameter(Mandatory = $true)][string]$RomPath,
    [string]$ExpectedHead = '',
    [switch]$PreflightOnly
)

$ErrorActionPreference = 'Stop'
$repo = [IO.Path]::GetFullPath((Join-Path $PSScriptRoot '..\..'))
$romCopy = Join-Path $repo 'baserom.u.z64'
$expectedRomHash = '2cdcec8a9f0cb6e36337f3ee39d8ad105dc8afa6ba1c02d466e8f5b771f9a162'
$inno = 'C:\Program Files (x86)\Inno Setup 6\ISCC.exe'
$createdCopy = $false
$oldRom = $env:SL_ROM
$failed = New-Object System.Collections.Generic.List[string]

function Invoke-Checked([string]$Name, [string]$Script, [string[]]$Arguments) {
    Write-Host "==> $Name"
    & powershell.exe -NoProfile -ExecutionPolicy Bypass -File $Script @Arguments
    if ($LASTEXITCODE -ne 0) {
        $script:failed.Add("$Name exited $LASTEXITCODE")
        Write-Host "FAIL: $Name exited $LASTEXITCODE"
    }
}

if (-not [Environment]::Is64BitOperatingSystem) { throw 'Requires 64-bit Windows.' }
if (-not (Test-Path -LiteralPath $RomPath -PathType Leaf)) { throw "ROM is missing: $RomPath" }
$rom = (Resolve-Path -LiteralPath $RomPath).ProviderPath
if ((Get-Item -LiteralPath $rom).Length -ne 12582912) { throw 'ROM size does not match the compatible USA file.' }
$romHash = (Get-FileHash -LiteralPath $rom -Algorithm SHA256).Hash.ToLowerInvariant()
if ($romHash -ne $expectedRomHash) { throw 'ROM hash does not match the compatible USA file.' }
if (Get-Item -LiteralPath $romCopy -Force -ErrorAction SilentlyContinue) {
    throw "Checkout already has $romCopy; refusing to replace it."
}
if (-not (Test-Path -LiteralPath (Join-Path $repo '.venv\Scripts\python.exe'))) {
    throw 'Missing .venv Python; create it with python -m venv .venv.'
}
if (-not (Test-Path -LiteralPath $inno -PathType Leaf)) { throw "Missing Inno Setup compiler: $inno" }
$head = (& git -C $repo rev-parse HEAD).Trim()
if ($LASTEXITCODE -ne 0) { throw 'Cannot read checkout HEAD.' }
if ($ExpectedHead -and $head -cne $ExpectedHead) {
    throw "Checkout HEAD $head differs from selected commit $ExpectedHead"
}
if (@(& git -C $repo status --porcelain=v1).Count -ne 0) { throw 'Checkout is dirty before tests.' }
Write-Host "Windows gate preflight OK: HEAD $head; private ROM hash $romHash"
if ($PreflightOnly) { return }

try {
    Copy-Item -LiteralPath $rom -Destination $romCopy -ErrorAction Stop
    $createdCopy = $true
    if ((Get-FileHash -LiteralPath $romCopy -Algorithm SHA256).Hash.ToLowerInvariant() -ne $expectedRomHash) {
        throw 'Temporary ROM copy failed verification.'
    }
    $env:SL_ROM = $rom
    Push-Location -LiteralPath $repo
    try {
        Invoke-Checked 'Windows test inventory' 'ci/windows/check-test-inventory.ps1' @()
        if ($failed.Count -gt 0) { throw 'Windows test inventory must pass before running the suite.' }
        Invoke-Checked 'Win32 and Win64 headless full gate' 'tools/windows/verify-win64-headless.ps1' @('-Profile', 'full')
        Invoke-Checked 'Pinned native stage and wheel regressions' 'tools/windows/verify-native-regression.ps1' @()
        Invoke-Checked 'Release architecture and package isolation' 'tools/windows/test-release-architecture.ps1' @()
        Invoke-Checked 'Installer test identity' 'tools/windows/test-installer-test-identity.ps1' @()
        Invoke-Checked 'Installer upgrade cleanup' 'tools/windows/test-installer-upgradecleanup.ps1' @()
        Invoke-Checked 'Installer player-data choice' 'tools/windows/test-installer-playerdata.ps1' @()
        $cases = @(Get-ChildItem -LiteralPath 'ci/windows/cases' -Filter '*.ps1' -File |
            Sort-Object Name)
        if ($cases.Count -eq 0) { throw 'No auto-discovered Windows cases were found.' }
        foreach ($case in $cases) {
            Invoke-Checked "Windows case $($case.BaseName)" $case.FullName @()
        }
    } finally {
        Pop-Location
    }
} finally {
    $env:SL_ROM = $oldRom
    if ($createdCopy) {
        $item = Get-Item -LiteralPath $romCopy -Force -ErrorAction Stop
        if ($item.Attributes -band [IO.FileAttributes]::ReparsePoint) {
            throw "Temporary ROM copy changed into a link; inspect $romCopy manually."
        }
        if ((Get-FileHash -LiteralPath $romCopy -Algorithm SHA256).Hash.ToLowerInvariant() -ne $expectedRomHash) {
            throw "Temporary ROM copy changed during tests; inspect $romCopy manually."
        }
        [IO.File]::Delete($romCopy)
    }
}

if ($failed.Count -gt 0) {
    throw ("Windows release gate failed: " + ($failed -join '; '))
}
Write-Host "Windows release gate PASS at $head."
exit 0
