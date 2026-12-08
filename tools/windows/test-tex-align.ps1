<#
.SYNOPSIS
    Check texAlignIndices - the paletted-texture row padding texInflateZlib
    writes into the texture pool - on the game's own compiled object, with
    the output above 4 GB on Win64.

.DESCRIPTION
    Links build\win64's (x64) or build\win32's (x86) src_game_image.o - build
    it with tools/windows/build.ps1 first - with tools/windows/test-tex-align.c.
    See test-tex-align.c for the scenarios; each runs in its own process under
    a 60 s watchdog.

    The object references the rest of the game. Every symbol the link reports
    undefined is given a placeholder: a function that returns 0 when the
    object CALLS it (found from its call relocations), zeroed storage
    otherwise. texAlignIndices calls none of them.

    -ImageObject takes the object from another path (a build of other
    sources). The scratch folder is removed after a pass and kept after a
    failure. No game data is read or written and the game is not started.
#>
[CmdletBinding()]
param(
    [string]$Msys2Root,
    [ValidateSet('x86', 'x64')][string]$Architecture = 'x64',
    [string]$ImageObject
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
$objdump = Join-Path $mingwBin 'objdump.exe'
$archFlag = if ($Architecture -eq 'x64') { '-m64' } else { '-m32' }
$out = Join-Path $repo ('build\' + $(if ($Architecture -eq 'x64') { 'win64' } else { 'win32' }))
$image = if ($ImageObject) { $ImageObject } else { Join-Path $out 'src_game_image.o' }
if (-not (Test-Path -LiteralPath $image)) { throw "No $image. Build the game with tools/windows/build.ps1 -Architecture $Architecture first." }

$base = [IO.Path]::GetFullPath((Join-Path $repo 'build\tex-align-test'))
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

    # functions = what the object calls
    $called = New-Object 'System.Collections.Generic.HashSet[string]'
    $lines = @(& $objdump -d -r $image)
    for ($i = 0; $i -lt $lines.Count - 1; $i++) {
        if ($lines[$i] -match '\scall\s' -and $lines[$i + 1] -match '(?:IMAGE_REL_AMD64_REL32|IMAGE_REL_I386_REL32|DISP32)\s+(\S+)') {
            [void]$called.Add(($Matches[1] -replace '^_', ''))
        }
    }
    $test = Join-Path $PSScriptRoot 'test-tex-align.c'
    $exe = Join-Path $dir 'test-tex-align.exe'
    $common = @($archFlag, '-std=c11', '-O2', '-Wall', '-Wextra', '-no-pie', '-mconsole')
    if ($Architecture -eq 'x86') { $common += '-Wl,--large-address-aware' }
    # The placeholder set grows until the link succeeds; the failing links'
    # errors are the data, so they must not stop the script.
    $stub = Join-Path $dir 'placeholders.c'
    $set = New-Object 'System.Collections.Generic.SortedSet[string]'
    $linked = $false
    for ($round = 0; $round -lt 12 -and -not $linked; $round++) {
        $fn = @($set | Where-Object { $called.Contains($_) })
        $data = @($set | Where-Object { -not $called.Contains($_) })
        $text = "/* placeholders for game symbols the object references */`n" +
                (($fn | ForEach-Object { "long long $_(void) { return 0; }" }) -join "`n") + "`n" +
                (($data | ForEach-Object { "char $_[1 << 16] __attribute__((aligned(64)));" }) -join "`n") + "`n"
        [IO.File]::WriteAllText($stub, $text)
        $ErrorActionPreference = 'Continue'
        $log = & $gcc ($common + @('-w')) $test $stub $image -o $exe 2>&1 | Out-String
        $rc = $LASTEXITCODE
        $ErrorActionPreference = 'Stop'
        if ($rc -eq 0) { $linked = $true; break }
        $flat = $log -replace '\s+', ' '
        $new = @([regex]::Matches($flat, "undefined reference to ``([^']+)'") | ForEach-Object { $_.Groups[1].Value })
        $before = $set.Count
        foreach ($n in $new) { [void]$set.Add($n) }
        if ($set.Count -eq $before) { Write-Output $log; throw "test-tex-align ($Architecture) did not link." }
    }
    if (-not $linked) { throw "test-tex-align ($Architecture) did not link." }
    Write-Output "== $Architecture texture align: $($fn.Count) function and $($data.Count) data placeholders"

    $bad = 0
    foreach ($s in @('ci8', 'ci4')) {
        $o = Join-Path $dir "$s.out"
        $run = Start-Process -FilePath $exe -ArgumentList $s -NoNewWindow -PassThru `
                             -RedirectStandardOutput $o -RedirectStandardError "$o.err"
        $null = $run.Handle
        if (-not $run.WaitForExit(60000)) {
            $run.Kill(); $run.WaitForExit()
            $rc = 'killed after 60 s'
        } else { $rc = $run.ExitCode }
        Get-Content -LiteralPath $o | ForEach-Object { Write-Output $_ }
        $err = (Get-Content -LiteralPath "$o.err" -Raw)
        if ($err) { Write-Output ("  stderr: " + $err.Trim()) }
        $ok = ($rc -is [int] -and $rc -eq 0)
        if (-not $ok) { $bad++ }
        Write-Output ("  {0}  scenario {1}: exit {2}" -f $(if ($ok) { 'ok  ' } else { 'FAIL' }), $s, $rc)
    }
    $code = if ($bad -eq 0) { 0 } else { 1 }
    Write-Output ("texture align ({0}): {1}" -f $Architecture, $(if ($code -eq 0) { 'pass' } else { 'FAIL' }))
} finally {
    Set-Location $priorLocation
    $env:PATH = $priorPath
    if ($code -eq 0) { Remove-Item -LiteralPath $dir -Recurse -Force }
    else { Write-Output "scratch kept: $dir" }
}
exit $code
