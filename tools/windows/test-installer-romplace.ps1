<#
.SYNOPSIS
    Run the installer's own game-file placement code against synthetic folders.

.DESCRIPTION
    Compiles tools/windows/installer/test-romplace.iss, which includes the
    same romplace.iss the installer compiles, with the same Inno Setup
    compiler, and runs it. The test setup does its work in InitializeSetup and
    then stops: no wizard, no install, no uninstall entry, no registry value.

    The cases cover an ordinary copy, a stale reserved temp left by an
    interrupted setup (partial, complete, and one that cannot be removed), the
    chosen game file being that temp (by the same name, under another spelling,
    or as a hard link to it), an existing valid or invalid baserom.u.z64, a
    chosen file that no longer verifies, and the chosen file already being the
    destination. (A junction is not a case: setup does not follow a junction a
    user created - measured, the test setup could not see a file through one.)
    It also checks the game-file page's message for each verifier result: a
    removed file or folder (a stale pre-filled RomPath on reinstall) is
    reported as moved or missing, not as a mismatch.

    The ROM is only read: it is copied once into the run's own folder under
    build\installer-romplace-test, whose copies are deleted at the end. The
    verifier is the launcher the installer embeds as rom-check.exe.
#>
[CmdletBinding()]
param(
    [Parameter(Mandatory = $true)][string]$Rom,
    [string]$Verifier,
    [string]$InnoCompiler = 'C:\Program Files (x86)\Inno Setup 6\ISCC.exe'
)

$ErrorActionPreference = 'Stop'
$repo = Split-Path -Parent (Split-Path -Parent $PSScriptRoot)
if (-not $Verifier) { $Verifier = Join-Path $repo 'build\launcher-preview-win64\Sightline.exe' }
$romPath = (Resolve-Path -LiteralPath $Rom).ProviderPath
$tool = (Resolve-Path -LiteralPath $Verifier).ProviderPath
if (-not (Test-Path -LiteralPath $InnoCompiler -PathType Leaf)) { throw "Inno Setup compiler is missing: $InnoCompiler" }
$romHash = (Get-FileHash -LiteralPath $romPath).Hash
$romTime = (Get-Item -LiteralPath $romPath).LastWriteTimeUtc

$base = [IO.Path]::GetFullPath((Join-Path $repo 'build\installer-romplace-test'))
$root = [IO.Path]::GetFullPath((Join-Path $base ('run-' + [guid]::NewGuid().ToString('N'))))
if (-not $root.StartsWith($base + '\', [StringComparison]::OrdinalIgnoreCase)) { throw 'Run folder resolved outside the test root.' }
$work = Join-Path $root 'work'
New-Item -ItemType Directory -Force -Path $work | Out-Null
$failed = $true
try {
    & $InnoCompiler /Q "/O$root" (Join-Path $PSScriptRoot 'installer\test-romplace.iss')
    if ($LASTEXITCODE -ne 0) { throw 'test-romplace.iss did not compile.' }
    $valid = Join-Path $work 'valid.z64'
    Copy-Item -LiteralPath $romPath -Destination $valid
    $setup = Join-Path $root 'test-romplace.exe'
    $setupArgs = @('/VERYSILENT', '/SUPPRESSMSGBOXES', '/NORESTART', "/WORK=`"$work`"", "/ROMFILE=`"$valid`"", "/TOOL=`"$tool`"")
    $p = Start-Process -FilePath $setup -ArgumentList $setupArgs -Wait -PassThru
    $report = Join-Path $work 'result.txt'
    if (-not (Test-Path -LiteralPath $report)) { throw "The test setup wrote no report (exit $($p.ExitCode))." }
    $lines = @(Get-Content -LiteralPath $report)
    $lines | ForEach-Object { Write-Output $_ }
    $checks = @($lines | Where-Object { $_ -match '^(ok|FAIL)\s' }).Count
    $fails = @($lines | Where-Object { $_ -match '^FAIL\s' }).Count
    $romSame = ((Get-FileHash -LiteralPath $romPath).Hash -eq $romHash) -and
               ((Get-Item -LiteralPath $romPath).LastWriteTimeUtc -eq $romTime)
    Write-Output ("the given ROM only read: {0}" -f $romSame)
    $failed = ($fails -ne 0) -or ($checks -ne 20) -or (-not $romSame) -or
              (-not ($lines -contains 'failures=0'))
    Write-Output ("installer game-file placement: {0} checks, {1} failed" -f $checks, $fails)
} finally {
    Get-ChildItem -LiteralPath $root -Recurse -File -Force -ErrorAction SilentlyContinue |
        ForEach-Object { $_.Attributes = 'Normal' }
    $item = Get-Item -LiteralPath $root -Force -ErrorAction SilentlyContinue
    if ($item -and ($item.Attributes -band [IO.FileAttributes]::ReparsePoint) -eq 0 -and
        $item.FullName.StartsWith($base + '\', [StringComparison]::OrdinalIgnoreCase)) {
        Remove-Item -LiteralPath $root -Recurse -Force
    }
}
if ($failed) { throw 'Installer game-file placement test failed.' }
