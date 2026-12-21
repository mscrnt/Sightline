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
# Most gate tools are not named test-*, so the file sweep above cannot see
# them, and a tool invoked by the gate without a recorded role is exactly how a
# recorded MEASUREMENT comes to be read as a pass/fail verdict. Each one
# therefore declares its parent, its profile, its kind and the note that says
# what its exit status does and does not mean - and the parent must really
# invoke it.
#
# A tool the sweep DOES see belongs here as well when its role is the thing
# that could be misread: a measurement and a verdict sit in the same gate, one
# tick apart in the report, and the only thing that distinguishes them is this
# declaration. Such a tool appears in its own section above too, so its parent
# is checked there as well; the two records are not in conflict, because the
# duplicate check covers the sections the sweep compares against and not this
# block.
$gateTools = @($inventory.gate_tools.PSObject.Properties)
if ($gateTools.Count -eq 0) { throw 'No Windows gate tools are classified.' }
foreach ($entry in $gateTools) {
    $tool = Join-Path $ToolsDir $entry.Name
    if (-not (Test-Path -LiteralPath $tool -PathType Leaf)) {
        throw "Gate tool is missing: $($entry.Name)"
    }
    foreach ($field in @('parent', 'profile', 'kind', 'note')) {
        if (-not ("$($entry.Value.$field)").Trim()) {
            throw "Gate tool $($entry.Name) needs a $field"
        }
    }
    if ($entry.Value.kind -cnotin @('verifier', 'measurement')) {
        throw "Gate tool $($entry.Name) has an unknown kind: $($entry.Value.kind)"
    }
    if ($entry.Value.profile -cnotin @('quick', 'full')) {
        throw "Gate tool $($entry.Name) has an unknown profile: $($entry.Value.profile)"
    }
    $parent = Join-Path $ToolsDir $entry.Value.parent
    if (-not (Test-Path -LiteralPath $parent -PathType Leaf)) {
        throw "Gate tool parent is missing: $($entry.Name) -> $($entry.Value.parent)"
    }
    if ((Get-Content -LiteralPath $parent -Raw) -cnotmatch [regex]::Escape($entry.Name)) {
        throw "Gate tool has no invocation: $($entry.Name) -> $($entry.Value.parent)"
    }
    if ($entry.Value.kind -ceq 'measurement' -and
        (Get-Content -LiteralPath $parent -Raw) -cnotmatch 'no speed verdict') {
        throw ("Gate tool $($entry.Name) is a measurement, so $($entry.Value.parent) " +
               'must say in its own output that it carries no speed verdict')
    }
}
Write-Host ("Windows test inventory PASS: $($actual.Count) classified tests; " +
    "$($caseFiles.Count) auto-discovered cases; $($gateTools.Count) gate tools.")
