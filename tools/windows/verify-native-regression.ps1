# Run the pinned native replay and the Dam wheel-exit presentation check.
# Both checks are independent of a release version. Private recordings remain
# outside Git; absence is an explicit failure, never an implicit pass.
[CmdletBinding()]
param(
    [string]$Exe = '',
    [string]$Corpus = '',
    [string]$Manifest = '',
    [string]$OutDir = ''
)

$ErrorActionPreference = 'Stop'
$repo = [IO.Path]::GetFullPath((Join-Path $PSScriptRoot '..\..'))
$diag = [IO.Path]::GetFullPath((Join-Path $repo 'build\diag')).TrimEnd('\')
$private = Join-Path $env:LOCALAPPDATA 'Sightline\regression-corpus\native-v1'
if (-not $Exe) { $Exe = Join-Path $repo 'build\win64\sightline.exe' }
if (-not $Corpus) { $Corpus = Join-Path $private 'runs' }
if (-not $Manifest) { $Manifest = Join-Path $private 'manifest-v3.json' }
if (-not $OutDir) { $OutDir = Join-Path $diag ('native-regression-' + (Get-Date -Format 'yyyyMMdd-HHmmss')) }
$Exe = [IO.Path]::GetFullPath($Exe)
$Corpus = [IO.Path]::GetFullPath($Corpus)
$Manifest = [IO.Path]::GetFullPath($Manifest)
$OutDir = [IO.Path]::GetFullPath($OutDir).TrimEnd('\')
if (-not $OutDir.StartsWith($diag + '\', [StringComparison]::OrdinalIgnoreCase)) {
    throw "OutDir must be beneath $diag"
}
if (Test-Path -LiteralPath $OutDir) { throw "OutDir already exists: $OutDir" }
New-Item -ItemType Directory -Path $OutDir | Out-Null
$report = [ordered]@{
    tool = 'tools/windows/verify-native-regression.ps1'
    exe = $Exe
    corpus = $Corpus
    manifest = $Manifest
    result = 'INCOMPLETE'
    cases = @()
}
function Save-Report {
    $report | ConvertTo-Json -Depth 8 | Set-Content -LiteralPath (Join-Path $OutDir 'report.json') -Encoding UTF8
}
Save-Report
if (-not (Test-Path -LiteralPath $Exe -PathType Leaf) -or
    -not (Test-Path -LiteralPath $Corpus -PathType Container) -or
    -not (Test-Path -LiteralPath $Manifest -PathType Leaf)) {
    $report.cases += [ordered]@{ name = 'preflight'; result = 'INCOMPLETE';
        detail = 'Executable, private corpus or manifest is missing' }
    Save-Report
    Write-Error 'Native regression inputs missing. Run capture and catalog as described in docs/native-regression.md.'
    exit 2
}
$python = Join-Path $repo '.venv\Scripts\python.exe'
if (-not (Test-Path -LiteralPath $python -PathType Leaf)) {
    Write-Error "Python environment missing: $python"
    exit 2
}

& $python -I -B (Join-Path $repo 'tools\windows\verify-native-playthrough.py') run `
    --corpus $Corpus --manifest $Manifest --exe $Exe `
    --out (Join-Path $OutDir 'replay')
$replayCode = $LASTEXITCODE
$replayReport = Join-Path $OutDir 'replay\report.json'
$replay = if (Test-Path -LiteralPath $replayReport) {
    Get-Content -LiteralPath $replayReport -Raw | ConvertFrom-Json
} else { $null }
$report.cases += [ordered]@{ name = 'native-replay'; exit = $replayCode;
    result = if ($replayCode -eq 0) { 'PASS' } else { 'FAIL' };
    detail = if ($replay) { @($replay.cases | ForEach-Object { $_.result }) } else { @() } }
Save-Report

foreach ($fps in @(0, 240)) {
    & $python -I -B (Join-Path $repo 'tools\windows\test-wheel-release-pacing.py') `
        --exe $Exe --render-fps $fps --out (Join-Path $OutDir "wheel-exit-$fps")
    $wheelCode = $LASTEXITCODE
    $report.cases += [ordered]@{ name = "dam-wheel-exit-$fps"; exit = $wheelCode;
        result = if ($wheelCode -eq 0) { 'PASS' } else { 'FAIL' } }
    Save-Report
}
$report.result = if (@($report.cases | Where-Object { $_.result -ne 'PASS' }).Count -eq 0) { 'PASS' } else { 'FAIL' }
Save-Report
Write-Host "native regression: $($report.result) ($OutDir)"
if ($report.result -ne 'PASS') { exit 1 }
