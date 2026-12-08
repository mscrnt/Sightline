<#
.SYNOPSIS
    Check TankRecord.collision - the tank's entry-polygon edge count - on
    the game's own compiled objects, with the tank record above 4 GB on
    Win64.

.DESCRIPTION
    Links build\win64's (x64) or build\win32's (x86) src_game_bondview2.o
    and src_game_chrprop.o - build them with tools/windows/build.ps1 first -
    with tools/windows/test-tank-collision.c and
    test-tank-collision-fixture.c (built here with the game's headers and
    flags).

    The setup file holds zero at TankRecord offset 0x80. The tank render
    stores the entry polygon's edge count there through a collision_data
    overlay (sub_GAME_7F03F540, as propobj.c calls it) and the hull points
    in rect; bondviewCalcUpdatePlayerCollision reads the count back as
    chrpropTestPointInPolygon's edge count and decides g_BondCanEnterTank.
    The fixture runs that writer (the game's chrprop.o) on a tank record at
    0x700000000 (0x90000000 on x86), then the game's
    bondviewCalcUpdatePlayerCollision to its early return. Scenarios, each
    in its own process under a 60 s watchdog: 'layout' (the field is 4
    bytes and rect follows it by collision_data.polygon's offset), 'inside',
    'outside', 'rotated' (a turned tank: one point in, one out), 'tilted'
    (a pitched box: more than four hull points, counted independently from
    a sentinel fill) and 'unset' (the file's zero before the first draw).

    Every symbol the link reports undefined is given a placeholder: a
    function that returns its first argument when the objects CALL it, and
    zeroed storage otherwise. The fixture supplies the whole-tank polygon
    (propobj.c's sub_GAME_7F04F244) and the radius test
    (chrobjTestPointPolygonCollision).

    -ObjectDir takes the objects from another directory; -HeaderRoot builds
    the fixture against that tree's headers. The scratch folder is removed
    after a pass and kept after a failure. No game data is read or written
    and the game is not started.
#>
[CmdletBinding()]
param(
    [string]$Msys2Root,
    [ValidateSet('x86', 'x64')][string]$Architecture = 'x64',
    [string]$ObjectDir,
    [string]$HeaderRoot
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

$out = if ($ObjectDir) { $ObjectDir } else { Join-Path $repo ('build\' + $(if ($Architecture -eq 'x64') { 'win64' } else { 'win32' })) }
$names = @('src_game_bondview2.o', 'src_game_chrprop.o')
$objs = @($names | ForEach-Object { Join-Path $out $_ })
foreach ($o in $objs) {
    if (-not (Test-Path -LiteralPath $o)) { throw "No $o. Build the game with tools/windows/build.ps1 -Architecture $Architecture first." }
}

$base = [IO.Path]::GetFullPath((Join-Path $repo 'build\tank-collision-test'))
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

    # the fixture: the game's headers and decomp flags (tools/windows/build.ps1)
    $fixture = Join-Path $dir 'fixture.o'
    $gameFlags = @($archFlag, '-g', '-mno-ms-bitfields', '-std=gnu89', '-fno-toplevel-reorder',
                   '-fms-extensions', '-fno-builtin', '-fno-common', '-w', '-msse2', '-mfpmath=sse',
                   '-DVERSION_US', '-DLANG_US', '-DREFRESH_NTSC', '-DLEFTOVERDEBUG', '-DLEFTOVERSPECTRUM',
                   '-DBUGFIX_R0', '-DBYTEMATCH', '-DTARGET_N64', '-D_LANGUAGE_C',
                   '-I.', '-Iinclude', '-Iinclude/PR', '-Isrc', '-Isrc/game', '-Isrc/inflate', '-Isrc/libultra')
    if ($HeaderRoot) {
        $gameFlags = @($gameFlags | Where-Object { $_ -notlike '-I*' }) +
                     @('.', 'include', 'include\PR', 'src', 'src\game', 'src\inflate', 'src\libultra' | ForEach-Object { '-I' + (Join-Path $HeaderRoot $_) }) +
                     @($gameFlags | Where-Object { $_ -like '-I*' })
    }
    & $gcc $gameFlags -c (Join-Path $PSScriptRoot 'test-tank-collision-fixture.c') -o $fixture
    if ($LASTEXITCODE -ne 0) { throw 'The fixture did not compile.' }
    $objs += @($fixture)

    # functions = what the objects call
    $called = New-Object 'System.Collections.Generic.HashSet[string]'
    foreach ($o in $objs) {
        $lines = @(& $objdump -d -r $o)
        for ($i = 0; $i -lt $lines.Count - 1; $i++) {
            if ($lines[$i] -match '\s(call|jmp)\s' -and $lines[$i + 1] -match '(?:IMAGE_REL_AMD64_REL32|IMAGE_REL_I386_REL32|DISP32)\s+(\S+)') {
                [void]$called.Add(($Matches[1] -replace '^_', ''))
            }
        }
    }
    $test = Join-Path $PSScriptRoot 'test-tank-collision.c'
    $exe = Join-Path $dir 'test-tank-collision.exe'
    $common = @($archFlag, '-std=c11', '-O2', '-Wall', '-Wextra', '-no-pie', '-mconsole')
    if ($Architecture -eq 'x86') { $common += '-Wl,--large-address-aware' }
    # The placeholder set grows until the link succeeds; the failing links'
    # errors are the data, so they must not stop the script.
    $stub = Join-Path $dir 'placeholders.c'
    $set = New-Object 'System.Collections.Generic.SortedSet[string]'
    $linked = $false
    $fn = @(); $data = @()
    for ($round = 0; $round -lt 12 -and -not $linked; $round++) {
        $fn = @($set | Where-Object { $called.Contains($_) })
        $data = @($set | Where-Object { -not $called.Contains($_) })
        $text = "/* placeholders for game symbols the objects reference */`n" +
                (($fn | ForEach-Object { "long long $_(long long a) { return a; }" }) -join "`n") + "`n" +
                (($data | ForEach-Object { "char $_[1 << 16] __attribute__((aligned(64)));" }) -join "`n") + "`n"
        [IO.File]::WriteAllText($stub, $text)
        $ErrorActionPreference = 'Continue'
        $log = & $gcc ($common + @('-w')) $test $stub @objs '-lopengl32' '-lm' -o $exe 2>&1 | Out-String
        $rc = $LASTEXITCODE
        $ErrorActionPreference = 'Stop'
        if ($rc -eq 0) { $linked = $true; break }
        $flat = $log -replace '\s+', ' '
        $new = @([regex]::Matches($flat, "undefined reference to ``([^']+)'") | ForEach-Object { $_.Groups[1].Value })
        $before = $set.Count
        foreach ($n in $new) { [void]$set.Add($n) }
        if ($set.Count -eq $before) { Write-Output $log; throw "test-tank-collision ($Architecture) did not link." }
    }
    if (-not $linked) { throw "test-tank-collision ($Architecture) did not link." }
    Write-Output "== $Architecture tank collision: $($fn.Count) function and $($data.Count) data placeholders"

    $bad = 0
    foreach ($s in @('layout', 'inside', 'outside', 'rotated', 'tilted', 'unset')) {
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
        $shown = if ($rc -is [int]) { '0x{0:X8}' -f $rc } else { $rc }
        Write-Output ("  {0}  scenario {1}: exit {2}" -f $(if ($ok) { 'ok  ' } else { 'FAIL' }), $s, $shown)
    }
    $code = if ($bad) { 1 } else { 0 }
} finally {
    $env:PATH = $priorPath
    Set-Location -LiteralPath $priorLocation
}
if ($code -ne 0) { throw "tank collision test failed ($Architecture, kept at $dir)." }
$item = Get-Item -LiteralPath $dir -Force
if (($item.Attributes -band [IO.FileAttributes]::ReparsePoint) -eq 0 -and
    $item.FullName.StartsWith($base + '\', [StringComparison]::OrdinalIgnoreCase)) {
    Remove-Item -LiteralPath $dir -Recurse -Force
}
Write-Output "tank collision ($Architecture): pass"
