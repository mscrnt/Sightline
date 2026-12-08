<#
.SYNOPSIS
    Check mema - the free-space allocator the room loader uses - on the
    game's own compiled object, in arenas below and above 4 GB.

.DESCRIPTION
    Links build\win64's (x64) or build\win32's (x86) src_mema.o - build it
    with tools/windows/build.ps1 first - with tools/windows/test-mema.c. See
    test-mema.c for the scripts and the arenas; each scenario runs in its
    own process under a 60 s watchdog. mema.o references only debTryAdd and
    sl_fatalf, which the test supplies (sl_fatalf as exit 4). The outside-*
    scenarios pass only on exit 4 with mema's message; every other scenario
    passes only on exit 0.

    -MemaObject takes the object from another path (a build of other
    sources). The scratch folder is removed after a pass and kept after a
    failure. No game data is read or written and the game is not started.
#>
[CmdletBinding()]
param(
    [string]$Msys2Root,
    [ValidateSet('x86', 'x64')][string]$Architecture = 'x64',
    [string]$MemaObject
)

$ErrorActionPreference = 'Stop'
$repo = Split-Path -Parent (Split-Path -Parent $PSScriptRoot)
$roots = if ($Msys2Root) { @($Msys2Root) }
         elseif ($env:SL_MSYS2_ROOT) { @($env:SL_MSYS2_ROOT) }
         else { @("$env:SystemDrive\msys64", 'C:\msys64', 'C:\msys32', "$env:ProgramFiles\msys64") }
$mingwArch = if ($Architecture -eq 'x64') { 'mingw64' } else { 'mingw32' }
$prefix = if ($Architecture -eq 'x64') { 'x86_64-w64-mingw32' } else { 'i686-w64-mingw32' }
$mingwBin = $null
foreach ($root in $roots) {
    $candidate = Join-Path $root "$mingwArch\bin"
    if (Test-Path -LiteralPath (Join-Path $candidate "$prefix-gcc.exe")) { $mingwBin = $candidate; break }
}
if (-not $mingwBin) { throw "No MSYS2 $Architecture compiler found. Run tools/windows/setup.ps1." }
$gcc = Join-Path $mingwBin "$prefix-gcc.exe"
$archFlag = if ($Architecture -eq 'x64') { '-m64' } else { '-m32' }
$out = Join-Path $repo ('build\' + $(if ($Architecture -eq 'x64') { 'win64' } else { 'win32' }))
$mema = if ($MemaObject) { $MemaObject } else { Join-Path $out 'src_mema.o' }
if (-not (Test-Path -LiteralPath $mema)) { throw "No $mema. Build the game with tools/windows/build.ps1 -Architecture $Architecture first." }

$base = [IO.Path]::GetFullPath((Join-Path $repo 'build\mema-test'))
New-Item -ItemType Directory -Force -Path $base | Out-Null
$dir = [IO.Path]::GetFullPath((Join-Path $base ("$Architecture-" + [guid]::NewGuid().ToString('N'))))
if (-not $dir.StartsWith($base + '\', [StringComparison]::OrdinalIgnoreCase)) { throw 'Scratch folder resolved outside the test root.' }
New-Item -ItemType Directory -Path $dir | Out-Null

$priorPath = $env:PATH
$code = 1
$priorLocation = Get-Location
try {
    $env:PATH = "$mingwBin;$priorPath"
    Set-Location -LiteralPath $repo
    $exe = Join-Path $dir 'test-mema.exe'
    $flags = @($archFlag, '-std=c11', '-O2', '-Wall', '-Wextra', '-no-pie', '-mconsole')
    if ($Architecture -eq 'x86') { $flags += '-Wl,--large-address-aware' }
    & $gcc $flags (Join-Path $PSScriptRoot 'test-mema.c') $mema -o $exe
    if ($LASTEXITCODE -ne 0) { throw "test-mema ($Architecture) did not link." }

    $scen = if ($Architecture -eq 'x64') {
        @('low', 'high', 'highoff', 'edge', 'large-scaled', 'large-low', 'large-high', 'large-edge')
    } else { @('low', 'upper', 'large-scaled', 'large-low', 'large-upper') }
    # A free outside the region must end the process through sl_fatalf, which
    # the test supplies as exit 4.
    $scen += @('outside-end', 'outside-below')
    $bad = 0
    foreach ($s in $scen) {
        # System.Diagnostics.Process keeps the exit code of a child that ends
        # before it is first queried; Start-Process -PassThru can report none.
        $psi = New-Object System.Diagnostics.ProcessStartInfo
        $psi.FileName = $exe
        $psi.Arguments = $s
        $psi.UseShellExecute = $false
        $psi.RedirectStandardOutput = $true
        $psi.RedirectStandardError = $true
        $run = [System.Diagnostics.Process]::Start($psi)
        $stdoutTask = $run.StandardOutput.ReadToEndAsync()
        $stderrTask = $run.StandardError.ReadToEndAsync()
        if (-not $run.WaitForExit(60000)) {
            $run.Kill(); $run.WaitForExit()
            $rc = 'killed after 60 s'
        } else { $run.WaitForExit(); $rc = $run.ExitCode }
        Write-Output "== $s"
        $text = $stdoutTask.Result
        Write-Output $text.TrimEnd()
        $err = $stderrTask.Result
        if ($err) { Write-Output ("  stderr: " + $err.Trim()) }
        $ok = if ($s -like 'outside-*') {
            $rc -is [int] -and $rc -eq 4 -and $text -match '(?m)^  sl_fatalf: sightline native: mema free outside its region'
        } else { $rc -is [int] -and $rc -eq 0 }
        if (-not $ok) { $bad++ }
        Write-Output ("  {0}  scenario {1}: exit {2}" -f $(if ($ok) { 'ok  ' } else { 'FAIL' }), $s, $rc)
    }
    $code = if ($bad -eq 0) { 0 } else { 1 }
    Write-Output ("mema ({0}): {1}" -f $Architecture, $(if ($code -eq 0) { 'pass' } else { 'FAIL' }))
} finally {
    Set-Location $priorLocation
    $env:PATH = $priorPath
    if ($code -eq 0) { Remove-Item -LiteralPath $dir -Recurse -Force }
    else { Write-Output "scratch kept: $dir" }
}
exit $code
