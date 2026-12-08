<#
.SYNOPSIS
    Check that the monitor-image discriminator decides on the WHOLE host
    address of MonitorRecord's 0x88 slot, on the game's own compiled object,
    with image declarations placed above 4 GB at addresses the test chooses -
    including one whose low 32 bits fall inside the numeric domain; and that
    struct object_animation_controller, the twin declaration gunfire.c passes
    to the same function, has MonitorRecord's layout.

.DESCRIPTION
    Links build\win64's (x64) or build\win32's (x86) src_game_propobj.o and
    segments.o - build them with tools/windows/build.ps1 first - with
    tools/windows/test-monitor-image.c and test-monitor-image-fixture.c
    (built here with the game's headers and flags). See test-monitor-image.c
    for the scenarios; each runs in its own process under a 60 s watchdog.

    The object references the rest of the game. Every symbol the link reports
    undefined is given a placeholder: a function that returns its first
    argument when the objects CALL it (found from their call relocations), and
    zeroed storage otherwise. monitorimages, texSelect, dynAllocate,
    modelGetNodeRwData and osVirtualToPhysical are NOT placeholders - the
    fixture defines them, because the table's contents and the pointer that
    crosses the texSelect call are what the test reads.

    On x64 it also reads the code compiled for the discriminator and for the
    table index - the lines are found in the source the object's debug
    information names - and requires a 64-bit compare and no 32-bit compare
    or sign-extension of the slot there.

    -ObjectDir takes the objects from another directory (a build of other
    sources); -HeaderRoot builds the fixture against that tree's headers
    first, so its prototypes and struct layouts match those objects. The
    scratch folder is removed after a pass and kept after a failure. No game
    data is read or written and the game is not started.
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
$names = @('src_game_propobj.o', 'segments.o')
$objs = @($names | ForEach-Object { Join-Path $out $_ })
foreach ($o in $objs) {
    if (-not (Test-Path -LiteralPath $o)) { throw "No $o. Build the game with tools/windows/build.ps1 -Architecture $Architecture first." }
}

$base = [IO.Path]::GetFullPath((Join-Path $repo 'build\monitor-image-test'))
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
    & $gcc $gameFlags -c (Join-Path $PSScriptRoot 'test-monitor-image-fixture.c') -o $fixture
    if ($LASTEXITCODE -ne 0) { throw 'The fixture did not compile.' }
    $objs += @($fixture)

    # functions = what the objects call
    $called = New-Object 'System.Collections.Generic.HashSet[string]'
    foreach ($o in $objs) {
        $lines = @(& $objdump -d -r $o)
        for ($i = 0; $i -lt $lines.Count - 1; $i++) {
            if ($lines[$i] -match '\scall\s' -and $lines[$i + 1] -match '(?:IMAGE_REL_AMD64_REL32|IMAGE_REL_I386_REL32|DISP32)\s+(\S+)') {
                [void]$called.Add(($Matches[1] -replace '^_', ''))
            }
        }
    }
    $test = Join-Path $PSScriptRoot 'test-monitor-image.c'
    $exe = Join-Path $dir 'test-monitor-image.exe'
    $common = @($archFlag, '-std=c11', '-O2', '-Wall', '-Wextra', '-no-pie', '-mconsole')
    if ($Architecture -eq 'x86') { $common += '-Wl,--large-address-aware' }
    # The placeholder set grows until the link succeeds; the failing links'
    # errors are the data, so they must not stop the script.
    $stub = Join-Path $dir 'placeholders.c'
    $set = New-Object 'System.Collections.Generic.SortedSet[string]'
    $linked = $false
    $fn = @(); $data = @()
    for ($round = 0; $round -lt 16 -and -not $linked; $round++) {
        $fn = @($set | Where-Object { $called.Contains($_) })
        $data = @($set | Where-Object { -not $called.Contains($_) })
        $text = "/* placeholders for game symbols the objects reference */`n" +
                (($fn | ForEach-Object { "long long $_(long long a) { return a; }" }) -join "`n") + "`n" +
                (($data | ForEach-Object { "char $_[1 << 16] __attribute__((aligned(64)));" }) -join "`n") + "`n"
        [IO.File]::WriteAllText($stub, $text)
        $ErrorActionPreference = 'Continue'
        $log = & $gcc ($common + @('-w')) $test $stub @objs '-lopengl32' -o $exe 2>&1 | Out-String
        $rc = $LASTEXITCODE
        $ErrorActionPreference = 'Stop'
        if ($rc -eq 0) { $linked = $true; break }
        $flat = $log -replace '\s+', ' '
        $new = @([regex]::Matches($flat, "undefined reference to ``([^']+)'") | ForEach-Object { $_.Groups[1].Value })
        $before = $set.Count
        foreach ($n in $new) { [void]$set.Add($n) }
        if ($set.Count -eq $before) { Write-Output $log; throw "test-monitor-image ($Architecture) did not link." }
    }
    if (-not $linked) { throw "test-monitor-image ($Architecture) did not link." }
    Write-Output "== $Architecture monitor image: $($fn.Count) function and $($data.Count) data placeholders"

    $scen = @('layout', 'number', 'ptr-low', 'ptr-high', 'ptr-lowtag', 'ptr-zerotag', 'twin', 'controls')
    $bad = 0
    foreach ($s in $scen) {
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

    # THE x64 WIDTH of the discriminator and of the table index, read from the
    # object's code per source line (objdump -l). The source is the one the
    # debug information names, so a pre-change object is checked against its
    # own lines.
    if ($Architecture -eq 'x64') {
        $po = Join-Path $out 'src_game_propobj.o'
        if (-not (Test-Path -LiteralPath $po)) { throw "No $po." }
        $lines = @(& $objdump -d -l --no-show-raw-insn $po)
        $src = $null
        foreach ($l in $lines) { if ($l -match '^(.*propobj\.c):\d+') { $src = $Matches[1]; break } }
        if (-not $src -or -not (Test-Path -LiteralPath $src)) { throw "The object's debug information names no readable propobj.c ($src)." }
        $sites = @{}
        $n = 0
        foreach ($t in [IO.File]::ReadAllLines($src)) {
            $n++
            if ($t -match '\((?:u32|SL_HOST_UADDR)\) *screen->tconfig *< *100') { $sites[$n] = 'test' }
            elseif ($t -match 'monitorimages\[\((?:s32|SL_HOST_ADDR)\) *screen->tconfig\]') { $sites[$n] = 'index' }
        }
        $ins = @{}
        foreach ($k in $sites.Keys) { $ins[$k] = @() }
        $cur = 0
        foreach ($l in $lines) {
            if ($l -match '^(.*propobj\.c):(\d+)') { $cur = [int]$Matches[2]; continue }
            if ($l -match '^[0-9a-f]+ <' -or $l -match '^\S+\(\):$') { $cur = 0; continue }
            if ($ins.ContainsKey($cur) -and $l -match '^\s+[0-9a-f]+:\s+(.*)$') { $ins[$cur] += $Matches[1].Split('#')[0].Trim() }
        }
        $w = 0
        foreach ($k in ($sites.Keys | Sort-Object)) {
            $code2 = @($ins[$k])
            # 32-bit register operands: %eXX, %rNNd. 64-bit: %rXX without the d.
            $narrow = @($code2 | Where-Object { $_ -match '%e[a-z]{2}\b' -or $_ -match '%r\d+d\b' -or $_ -match '^movslq\b' })
            $wide = @($code2 | Where-Object { $_ -match '%r[a-z]{2}\b' -or $_ -match '%r\d+\b(?!d)' })
            if ($sites[$k] -eq 'test') {
                $hasCmp = @($code2 | Where-Object { $_ -match '^cmpq?\b' -and ($_ -match '%r[a-z]{2}\b' -or $_ -match '%r\d+\b(?!d)') })
                $ok = ($code2.Count -gt 0 -and $hasCmp.Count -gt 0 -and $narrow.Count -eq 0)
                Write-Output ("  {0}  x64 width: propobj.c:{1} tests the slot at {2}: {3}" -f
                              $(if ($ok) { 'ok  ' } else { 'FAIL' }), $k,
                              $(if ($narrow.Count) { '32 bits' } elseif ($hasCmp.Count) { '64 bits' } else { 'no compare found' }),
                              (@($hasCmp + $narrow) -join ' ; '))
            } else {
                $ok = ($code2.Count -gt 0 -and $wide.Count -gt 0 -and $narrow.Count -eq 0)
                Write-Output ("  {0}  x64 width: propobj.c:{1} indexes the table at {2}: {3}" -f
                              $(if ($ok) { 'ok  ' } else { 'FAIL' }), $k,
                              $(if ($narrow.Count) { '32 bits' } elseif ($wide.Count) { '64 bits' } else { 'no code found' }),
                              (@($narrow) -join ' ; '))
            }
            if (-not $ok) { $w++ }
        }
        if ($sites.Count -ne 2) { Write-Output ("  FAIL  x64 width: {0} checked lines in {1}, 2 expected" -f $sites.Count, $src); $w++ }
        else { Write-Output "  ok    x64 width: 2 checked lines found in $src" }
        if ($w) { $bad++ }
    }
    $code = if ($bad) { 1 } else { 0 }
} finally {
    $env:PATH = $priorPath
    Set-Location -LiteralPath $priorLocation
}
if ($code -ne 0) { throw "monitor image test failed ($Architecture, kept at $dir)." }
$item = Get-Item -LiteralPath $dir -Force
if (($item.Attributes -band [IO.FileAttributes]::ReparsePoint) -eq 0 -and
    $item.FullName.StartsWith($base + '\', [StringComparison]::OrdinalIgnoreCase)) {
    Remove-Item -LiteralPath $dir -Recurse -Force
}
Write-Output "monitor image ($Architecture): pass"
