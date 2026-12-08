<#
.SYNOPSIS
  Fail when a Windows test is added without a known gate or an explicit exception.
#>
[CmdletBinding()]
param(
    [string]$ToolsDir = '',
    [string]$InventoryPath = ''
)

$ErrorActionPreference = 'Stop'
$repo = [IO.Path]::GetFullPath((Join-Path $PSScriptRoot '..\..'))
if (-not $ToolsDir) { $ToolsDir = Join-Path $repo 'tools\windows' }
if (-not $InventoryPath) { $InventoryPath = Join-Path $PSScriptRoot 'test-inventory.json' }
$inventory = Get-Content -LiteralPath $InventoryPath -Raw | ConvertFrom-Json
$actual = @(Get-ChildItem -LiteralPath $ToolsDir -File |
    Where-Object { $_.Name -match '^test-.*\.(ps1|py)$' } |
    ForEach-Object Name)
$listed = @($inventory.headless) + @($inventory.wrapper) + @($inventory.cases) +
    @($inventory.separate.PSObject.Properties.Name) + @($inventory.python.PSObject.Properties.Name)
$duplicate = @($listed | Group-Object | Where-Object Count -gt 1 | ForEach-Object Name)
if ($duplicate.Count) { throw "Tests classified more than once: $($duplicate -join ', ')" }
$missing = @($actual | Where-Object { $listed -cnotcontains $_ } | Sort-Object)
$stale = @($listed | Where-Object { $actual -cnotcontains $_ } | Sort-Object)
if ($missing.Count -or $stale.Count) {
    throw "Windows test inventory mismatch. Unclassified: $($missing -join ', '); stale: $($stale -join ', ')"
}

$headless = Get-Content -LiteralPath (Join-Path $repo 'tools\windows\verify-win64-headless.ps1') -Raw
$wrapper = Get-Content -LiteralPath (Join-Path $PSScriptRoot 'run-release-tests.ps1') -Raw
$caseFiles = @(Get-ChildItem -LiteralPath (Join-Path $PSScriptRoot 'cases') -Filter '*.ps1' -File)
if ($caseFiles.Count -eq 0) { throw 'No auto-discovered Windows test cases.' }
$caseText = ($caseFiles | ForEach-Object { Get-Content -LiteralPath $_.FullName -Raw }) -join "`n"
foreach ($name in $inventory.headless) {
    if ($headless -cnotmatch [regex]::Escape([IO.Path]::GetFileNameWithoutExtension($name))) {
        throw "Headless gate has no invocation for $name"
    }
}
foreach ($name in $inventory.wrapper) {
    if ($wrapper -cnotmatch [regex]::Escape($name)) { throw "Wrapper test has no invocation: $name" }
}
foreach ($name in $inventory.cases) {
    if ($caseText -cnotmatch [regex]::Escape($name)) { throw "Auto-discovered cases do not invoke $name" }
}
foreach ($entry in $inventory.python.PSObject.Properties) {
    $parent = Join-Path $ToolsDir $entry.Value
    if (-not (Test-Path -LiteralPath $parent -PathType Leaf)) { throw "Python test parent is missing: $($entry.Name) -> $($entry.Value)" }
    if ((Get-Content -LiteralPath $parent -Raw) -cnotmatch [regex]::Escape($entry.Name)) {
        throw "Python test has no invocation: $($entry.Name) -> $($entry.Value)"
    }
}
foreach ($entry in $inventory.separate.PSObject.Properties) {
    if (-not $entry.Value.Trim()) { throw "Separate test needs a reason: $($entry.Name)" }
}
Write-Host "Windows test inventory PASS: $($actual.Count) classified tests; $($caseFiles.Count) auto-discovered cases."
