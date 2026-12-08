<#
.SYNOPSIS
    Verify the Windows GUI launcher's ROM acceptance boundary without starting the game.

.PARAMETER Rom
    A local, compatible GoldenEye 007 (USA) .z64 file. It is only read.
#>
[CmdletBinding()]
param(
    [Parameter(Mandatory = $true)][string]$Rom,
    [ValidateSet('x86', 'x64')][string]$Architecture = 'x86'
)

$ErrorActionPreference = 'Stop'
$romPath = (Resolve-Path -LiteralPath $Rom).ProviderPath
$repo = Split-Path -Parent (Split-Path -Parent $PSScriptRoot)
$launcherFolder = if ($Architecture -eq 'x64') { 'launcher-preview-win64' } else { 'launcher' }
$exe = Join-Path $repo "build\$launcherFolder\Sightline.exe"
if (-not (Test-Path -LiteralPath $exe)) { throw 'Build the launcher first.' }
$testDir = Join-Path $repo "build\$launcherFolder\verify-fixture"
New-Item -ItemType Directory -Force -Path $testDir | Out-Null

function Assert-RomResult {
    param([string]$Label, [string]$Path, [int]$Expected)
    $args = @('--verify-rom', ('"' + $Path + '"'))
    $process = Start-Process -FilePath $exe -ArgumentList $args -WindowStyle Hidden -PassThru -Wait
    if ($process.ExitCode -ne $Expected) {
        throw "$Label returned $($process.ExitCode), expected $Expected"
    }
    Write-Output "$Label`: pass"
}

$short = Join-Path $testDir 'too-small.z64'
$wrong = Join-Path $testDir 'wrong-content.z64'
$missing = Join-Path $testDir 'missing.z64'
if ((Test-Path -LiteralPath $short) -or (Test-Path -LiteralPath $wrong) -or
    (Test-Path -LiteralPath $missing)) { throw 'Refusing to overwrite fixture files.' }
try {
    [System.IO.File]::WriteAllBytes($short, [byte[]](0, 0, 0, 0))
    $stream = [System.IO.File]::Create($wrong)
    try { $stream.SetLength(12582912) } finally { $stream.Dispose() }
    Assert-RomResult 'compatible ROM' $romPath 0
    Assert-RomResult 'wrong size' $short 12
    Assert-RomResult 'wrong hash' $wrong 13
    Assert-RomResult 'missing file' $missing 11
} finally {
    Remove-Item -LiteralPath $short, $wrong -ErrorAction SilentlyContinue
}
