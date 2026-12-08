<#
.SYNOPSIS
    Check that gunTickHandState's knife-slash arm carries one of gun.c's two
    keyframe tables to gunSample1PTransform at host width, on the game's own
    compiled objects, with the tables linked above 4 GB on Win64; and that the
    local compiles to 64-bit accesses there.

.DESCRIPTION
    Links build\win64's (x64) or build\win32's (x86) src_game_gunfire.o,
    src_game_gun.o, src_game_matrixmath.o, src_game_matrixmath_misc.o,
    src_game_quaternion.o and src_game_sl_ported_asm.o - build them with
    tools/windows/build.ps1 first - with tools/windows/test-gun-keyframe.c and
    test-gun-keyframe-fixture.c (built here with the game's headers and flags).
    See test-gun-keyframe.c for the scenarios; each runs in its own process
    under a 60 s watchdog.

    The link uses the game's own -no-pie, so the test executable gets the same
    0x140000000 image base and the same DllCharacteristics as sightline.exe and
    gun.c's tables land above 4 GB for the same reason they do there. The
    script prints both images' base and DllCharacteristics so that is visible
    rather than assumed, and the test itself refuses to pass unless the
    addresses it reads are above 4 GB.

    The objects reference the rest of the game. Every symbol the link reports
    undefined is given a placeholder: a function that returns its first
    argument when the objects CALL it (found from their call relocations), and
    zeroed storage otherwise. None of the placeholders is on the driven path -
    the fixture owns g_CurrentPlayer and g_ClockTimer, and the tables, the
    sampler, the matrix and quaternion maths and the RNG are all real objects.

    On x64 it also reads the code compiled for the two assignments and the call
    - the lines are found in the source the object's debug information names -
    and requires the local's frame slot to be written and read at 64 bits, with
    no 32-bit access to that slot anywhere in the function.

    -RngSeed sets SL_RNG_SEED for the seeded sweep. -ExpectDigest requires the
    sweep's matrix digest to equal a given one, which is how the Win32 run and
    the Win64 run are held against each other: with the same seed the two
    architectures must produce the same matrices.

    -ObjectDir takes the objects from another directory (a build of other
    sources); -HeaderRoot builds the fixture against that tree's headers first,
    so its prototypes and struct layouts match those objects. The scratch
    folder is removed after a pass and kept after a failure. No game data is
    read or written and the game is not started.
#>
[CmdletBinding()]
param(
    [string]$Msys2Root,
    [ValidateSet('x86', 'x64')][string]$Architecture = 'x64',
    [string]$ObjectDir,
    [string]$HeaderRoot,
    [string]$RngSeed,
    [string]$ExpectDigest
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
$names = @('src_game_gunfire.o', 'src_game_gun.o', 'src_game_matrixmath.o',
           'src_game_matrixmath_misc.o', 'src_game_quaternion.o', 'src_game_sl_ported_asm.o')
$objs = @($names | ForEach-Object { Join-Path $out $_ })
foreach ($o in $objs) {
    if (-not (Test-Path -LiteralPath $o)) { throw "No $o. Build the game with tools/windows/build.ps1 -Architecture $Architecture first." }
}

$base = [IO.Path]::GetFullPath((Join-Path $repo 'build\gun-keyframe-test'))
New-Item -ItemType Directory -Force -Path $base | Out-Null
$dir = [IO.Path]::GetFullPath((Join-Path $base ("$Architecture-" + [guid]::NewGuid().ToString('N'))))
if (-not $dir.StartsWith($base + '\', [StringComparison]::OrdinalIgnoreCase)) { throw 'Scratch folder resolved outside the test root.' }
New-Item -ItemType Directory -Path $dir | Out-Null

$priorPath = $env:PATH
$priorSeed = $env:SL_RNG_SEED
$code = 1
$priorLocation = Get-Location
try {
    $env:PATH = "$mingwBin;$priorPath"
    Set-Location -LiteralPath $repo
    if ($RngSeed) { $env:SL_RNG_SEED = $RngSeed }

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
    & $gcc $gameFlags -c (Join-Path $PSScriptRoot 'test-gun-keyframe-fixture.c') -o $fixture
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
    $test = Join-Path $PSScriptRoot 'test-gun-keyframe.c'
    $exe = Join-Path $dir 'test-gun-keyframe.exe'
    # the game's own link flags (tools/windows/build.ps1): -no-pie is what
    # leaves DYNAMIC_BASE clear, so the statics sit where sightline.exe has them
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
        $log = & $gcc ($common + @('-w')) $test $stub @objs '-lm' -o $exe 2>&1 | Out-String
        $rc = $LASTEXITCODE
        $ErrorActionPreference = 'Stop'
        if ($rc -eq 0) { $linked = $true; break }
        $flat = $log -replace '\s+', ' '
        $new = @([regex]::Matches($flat, "undefined reference to ``([^']+)'") | ForEach-Object { $_.Groups[1].Value })
        $before = $set.Count
        foreach ($n in $new) { [void]$set.Add($n) }
        if ($set.Count -eq $before) { Write-Output $log; throw "test-gun-keyframe ($Architecture) did not link." }
    }
    if (-not $linked) { throw "test-gun-keyframe ($Architecture) did not link." }
    Write-Output "== $Architecture gun keyframe: $($fn.Count) function and $($data.Count) data placeholders"

    # the image layout, side by side with the game's, so "above 4 GB" is read
    # from the same two properties that put the tables there
    foreach ($pair in @(@{ n = 'test exe'; p = $exe }, @{ n = 'sightline.exe'; p = (Join-Path $out 'sightline.exe') })) {
        if (Test-Path -LiteralPath $pair.p) {
            $hdr = @(& $objdump -p $pair.p) | Where-Object { $_ -match 'ImageBase|DllCharacteristics' }
            Write-Output ("  layout {0}: {1}" -f $pair.n, (($hdr | ForEach-Object { ($_ -replace '\s+', ' ').Trim() }) -join ', '))
        }
    }

    $scen = @('tables', 'slash1', 'slash2', 'sweep', 'controls')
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
        # the cross-architecture oracle, when the caller names the digest it
        # measured on the other architecture
        if ($s -eq 'sweep' -and $ExpectDigest) {
            $got = $null
            foreach ($l in (Get-Content -LiteralPath $o)) {
                if ($l -match 'matrix digest 0x([0-9a-f]+)') { $got = $Matches[1] }
            }
            $want = ($ExpectDigest -replace '^0x', '').ToLower()
            $hit = ($got -eq $want)
            if (-not $hit) { $bad++ }
            Write-Output ("  {0}  sweep digest {1}, expected {2}" -f $(if ($hit) { 'ok  ' } else { 'FAIL' }), $got, $want)
        }
    }

    # THE x64 WIDTH of the carry, read from gunfire.o's code per source line
    # (objdump -l). The source is the one the debug information names, so a
    # pre-change object is checked against its own lines.
    if ($Architecture -eq 'x64') {
        $go = Join-Path $out 'src_game_gunfire.o'
        $lines = @(& $objdump -d -l --no-show-raw-insn $go)
        $src = $null
        foreach ($l in $lines) { if ($l -match '^(.*gunfire\.c):\d+') { $src = $Matches[1]; break } }
        if (-not $src -or -not (Test-Path -LiteralPath $src)) { throw "The object's debug information names no readable gunfire.c ($src)." }
        $assign = @{}     # source line -> instructions
        $callsite = @{}
        $n = 0
        foreach ($t in [IO.File]::ReadAllLines($src)) {
            $n++
            if ($t -match 'var_a0_2 *= *D_80034(CA4|E0C) *;') { $assign[$n] = @() }
            if ($t -match 'gunSample1PTransform *\( *var_a0_2') { $callsite[$n] = @() }
        }
        $cur = 0
        foreach ($l in $lines) {
            if ($l -match '^(.*gunfire\.c):(\d+)') { $cur = [int]$Matches[2]; continue }
            if ($l -match '^[0-9a-f]+ <' -or $l -match '^\S+\(\):$') { $cur = 0; continue }
            if ($l -match '^\s+[0-9a-f]+:\s+(.*)$') {
                $ins = $Matches[1].Split('#')[0].Trim()
                if ($assign.ContainsKey($cur)) { $assign[$cur] += $ins }
                if ($callsite.ContainsKey($cur)) { $callsite[$cur] += $ins }
            }
        }
        $w = 0
        if ($assign.Count -ne 2) { Write-Output ("  FAIL  x64 width: {0} assignment lines in {1}, 2 expected" -f $assign.Count, $src); $w++ }
        if ($callsite.Count -ne 1) { Write-Output ("  FAIL  x64 width: {0} call lines in {1}, 1 expected" -f $callsite.Count, $src); $w++ }
        $slots = @()
        foreach ($k in ($assign.Keys | Sort-Object)) {
            $ins = @($assign[$k])
            $wide = @($ins | Where-Object { $_ -match '^mov\s+%r[a-z0-9]+,(-?0x[0-9a-f]+)\(%rbp\)$' })
            $narrow = @($ins | Where-Object { $_ -match '^mov[l]?\s+%(e[a-z]{2}|r\d+d),(-?0x[0-9a-f]+)\(%rbp\)$' })
            foreach ($i in $wide) { if ($i -match ',(-?0x[0-9a-f]+)\(%rbp\)$') { $slots += $Matches[1] } }
            $ok = ($wide.Count -eq 1 -and $narrow.Count -eq 0)
            if (-not $ok) { $w++ }
            Write-Output ("  {0}  x64 width: gunfire.c:{1} stores the table at {2}: {3}" -f $(if ($ok) { 'ok  ' } else { 'FAIL' }), $k,
                          $(if ($narrow.Count) { '32 bits' } elseif ($wide.Count) { '64 bits' } else { 'no store found' }),
                          (@($narrow + $wide) -join ' ; '))
        }
        $slots = @($slots | Sort-Object -Unique)
        if ($slots.Count -ne 1) { Write-Output ("  FAIL  x64 width: the two assignments store to {0} different slots ({1})" -f $slots.Count, ($slots -join ' ')); $w++ }
        else {
            Write-Output ("  ok    x64 width: both assignments store to one slot, {0}(%rbp)" -f $slots[0])
            # every access to that slot anywhere in the function must be 64-bit
            $slot = [regex]::Escape($slots[0] + '(%rbp)')
            $touch = @()
            $cur2 = ''
            foreach ($l in $lines) {
                if ($l -match '^[0-9a-f]+ <([^>]+)>:') { $cur2 = $Matches[1]; continue }
                if ($cur2 -ne 'gunTickHandState') { continue }
                if ($l -match '^\s+[0-9a-f]+:\s+(.*)$') {
                    $ins = $Matches[1].Split('#')[0].Trim()
                    if ($ins -match $slot) { $touch += $ins }
                }
            }
            $bad32 = @($touch | Where-Object { $_ -match '%(e[a-z]{2}|r\d+d)' })
            $ok = ($touch.Count -ge 3 -and $bad32.Count -eq 0)
            if (-not $ok) { $w++ }
            Write-Output ("  {0}  x64 width: {1} accesses to that slot in gunTickHandState, {2} of them 32-bit: {3}" -f
                          $(if ($ok) { 'ok  ' } else { 'FAIL' }), $touch.Count, $bad32.Count, ($touch -join ' ; '))
        }
        foreach ($k in ($callsite.Keys | Sort-Object)) {
            $ins = @($callsite[$k])
            $ok = @($ins | Where-Object { $_ -match '^call\s' }).Count -eq 1
            if (-not $ok) { $w++ }
            Write-Output ("  {0}  x64 width: gunfire.c:{1} is one call to the sampler" -f $(if ($ok) { 'ok  ' } else { 'FAIL' }), $k)
        }
        if ($w) { $bad++ }
    }
    $code = if ($bad) { 1 } else { 0 }
} finally {
    $env:PATH = $priorPath
    if ($null -eq $priorSeed) { Remove-Item Env:\SL_RNG_SEED -ErrorAction SilentlyContinue } else { $env:SL_RNG_SEED = $priorSeed }
    Set-Location -LiteralPath $priorLocation
}
if ($code -ne 0) { throw "gun keyframe test failed ($Architecture, kept at $dir)." }
$item = Get-Item -LiteralPath $dir -Force
if (($item.Attributes -band [IO.FileAttributes]::ReparsePoint) -eq 0 -and
    $item.FullName.StartsWith($base + '\', [StringComparison]::OrdinalIgnoreCase)) {
    Remove-Item -LiteralPath $dir -Recurse -Force
}
Write-Output "gun keyframe ($Architecture): pass"
