<#
.SYNOPSIS
    Check that the two narrowed-destination assignments which carry a HOST
    ADDRESS keep its whole width, on the game's own compiled objects, with the
    structures placed above 4 GB on Win64; and that both compile to 64-bit
    accesses there.

.DESCRIPTION
    Links build\win64's (x64) or build\win32's (x86) src_game_chr_b.o,
    src_game_blood_decrypt.o, src_game_cobjdata.o and src_game_sl_ported_asm.o
    - build them with tools/windows/build.ps1 first - with
    tools/windows/test-narrow-dest.c and test-narrow-dest-fixture.c (built here
    with the game's headers and flags). See test-narrow-dest.c for the
    scenarios; each runs in its own process under a 60 s watchdog.

    The two sites carry addresses of RUNTIME allocations, not of statics, so
    the test does not depend on the image's layout: every scenario reserves its
    own arena at a fixed address with VirtualAlloc. That is what lets the low
    32 bits of the carried value be CHOSEN - zero, 0x80000000, or ordinary -
    rather than merely observed. The link still uses the game's own -no-pie, so
    the executable's layout matches sightline.exe's, and the script prints both
    images' base and DllCharacteristics.

    The objects reference the rest of the game. Every symbol the link reports
    undefined is given a placeholder: a function that returns its first
    argument when the objects CALL it (found from their call relocations), and
    zeroed storage otherwise. None of the placeholders is on the driven path -
    the fixture owns the eight game entries chr_b.o calls, and the functions
    under test, the c_item_entries table and the RNG are real objects.

    On x64 it also reads the code compiled for both sites - the lines are
    found in the source the object's debug information names - and requires
    every frame slot holding a carried address to be written and read at 64
    bits, with no 32-bit access to it anywhere in its function, and the call
    that forwards the node to modelAttachHead to do so without sign-extending
    a 32-bit value.

    -RngSeed sets SL_RNG_SEED for the seeded blood frame. -ExpectDigest
    requires the in-range frame's digest to equal a given one, which is how the
    Win32 run and the Win64 run are held against each other: with the same seed
    the two architectures must transpose to the same bytes.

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
$names = @('src_game_chr_b.o', 'src_game_blood_decrypt.o', 'src_game_cobjdata.o',
           'src_game_sl_ported_asm.o')
$objs = @($names | ForEach-Object { Join-Path $out $_ })
foreach ($o in $objs) {
    if (-not (Test-Path -LiteralPath $o)) { throw "No $o. Build the game with tools/windows/build.ps1 -Architecture $Architecture first." }
}

$base = [IO.Path]::GetFullPath((Join-Path $repo 'build\narrow-dest-test'))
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
    & $gcc $gameFlags -c (Join-Path $PSScriptRoot 'test-narrow-dest-fixture.c') -o $fixture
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
    $test = Join-Path $PSScriptRoot 'test-narrow-dest.c'
    $exe = Join-Path $dir 'test-narrow-dest.exe'
    # the game's own link flags (tools/windows/build.ps1)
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
        if ($set.Count -eq $before) { Write-Output $log; throw "test-narrow-dest ($Architecture) did not link." }
    }
    if (-not $linked) { throw "test-narrow-dest ($Architecture) did not link." }
    Write-Output "== $Architecture narrow dest: $($fn.Count) function and $($data.Count) data placeholders"

    foreach ($pair in @(@{ n = 'test exe'; p = $exe }, @{ n = 'sightline.exe'; p = (Join-Path $out 'sightline.exe') })) {
        if (Test-Path -LiteralPath $pair.p) {
            $hdr = @(& $objdump -p $pair.p) | Where-Object { $_ -match 'ImageBase|DllCharacteristics' }
            Write-Output ("  layout {0}: {1}" -f $pair.n, (($hdr | ForEach-Object { ($_ -replace '\s+', ' ').Trim() }) -join ', '))
        }
    }

    $scen = @('facts', 'head-ordinary', 'head-lowzero', 'head-signbit', 'blood-high', 'blood-wrap')
    $bad = 0
    foreach ($s in $scen) {
        $o = Join-Path $dir "$s.out"
        # $args is an automatic variable in PowerShell; this must not be called that
        $scenArgs = @($s)
        # the cross-architecture oracle rides the in-range frame, the only
        # scenario both architectures run on the same bytes
        if ($ExpectDigest -and ($s -eq 'blood-high')) { $scenArgs += ($ExpectDigest -replace '^0x', '') }
        $run = Start-Process -FilePath $exe -ArgumentList $scenArgs -NoNewWindow -PassThru `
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

    # THE x64 WIDTH of both carries, read from the objects' code per source
    # line (objdump -l). The source is the one the debug information names, so
    # a pre-change object is checked against its own lines.
    if ($Architecture -eq 'x64') {
        $w = 0
        # one entry per site: the object, the function, the source pattern that
        # finds the assignment lines, and how many are expected
        $sites = @(
            @{ obj = 'src_game_chr_b.o'; file = 'chr_b'; fn = 'makeonebody'; n = 1
               pat = 'opcode *= *&bodyHeader->Switches\[4\]->Opcode *;'
               why = 'the head-position node' },
            @{ obj = 'src_game_blood_decrypt.o'; file = 'blood_decrypt'; fn = 'bloodImgTranspose'; n = 3
               pat = '^\s*(t1|var_t2|rowend) *= *(src|var_t2)'
               why = "the transpose walk's bounds" }
        )
        foreach ($site in $sites) {
            $go = Join-Path $out $site.obj
            $lines = @(& $objdump -d -l --no-show-raw-insn $go)
            $rx = '^(.*' + $site.file + '\.c):(\d+)'
            $src = $null
            foreach ($l in $lines) { if ($l -match $rx) { $src = $Matches[1]; break } }
            if (-not $src -or -not (Test-Path -LiteralPath $src)) {
                Write-Output ("  FAIL  x64 width: the object's debug information names no readable {0}.c ({1})" -f $site.file, $src)
                $w++
                continue
            }
            $assign = @{}
            $n = 0
            foreach ($t in [IO.File]::ReadAllLines($src)) {
                $n++
                if ($t -match $site.pat) { $assign[$n] = @() }
            }
            if ($assign.Count -ne $site.n) {
                Write-Output ("  FAIL  x64 width: {0} assignment lines for {1} in {2}, {3} expected" -f $assign.Count, $site.why, $src, $site.n)
                $w++
                continue
            }
            $cur = 0
            foreach ($l in $lines) {
                if ($l -match $rx) { $cur = [int]$Matches[2]; continue }
                if ($l -match '^[0-9a-f]+ <' -or $l -match '^\S+\(\):$') { $cur = 0; continue }
                if ($l -match '^\s+[0-9a-f]+:\s+(.*)$' -and $assign.ContainsKey($cur)) {
                    $assign[$cur] += ($Matches[1].Split('#')[0].Trim())
                }
            }
            $slots = @()
            foreach ($k in ($assign.Keys | Sort-Object)) {
                $ins = @($assign[$k])
                $wide = @($ins | Where-Object { $_ -match '^mov\s+%r[a-z0-9]+,(-?0x[0-9a-f]+)\(%rbp\)$' })
                $narrow = @($ins | Where-Object { $_ -match '^mov[l]?\s+%(e[a-z]{2}|r\d+d),(-?0x[0-9a-f]+)\(%rbp\)$' })
                foreach ($i in $wide) { if ($i -match ',(-?0x[0-9a-f]+)\(%rbp\)$') { $slots += $Matches[1] } }
                $ok = ($wide.Count -eq 1 -and $narrow.Count -eq 0)
                if (-not $ok) { $w++ }
                Write-Output ("  {0}  x64 width: {1}.c:{2} stores the address at {3}: {4}" -f $(if ($ok) { 'ok  ' } else { 'FAIL' }), $site.file, $k,
                              $(if ($narrow.Count) { '32 bits' } elseif ($wide.Count) { '64 bits' } else { 'no store found' }),
                              (@($narrow + $wide) -join ' ; '))
            }
            # every access to those slots anywhere in the function must be 64-bit
            $slots = @($slots | Sort-Object -Unique)
            $body = @()
            $curfn = ''
            foreach ($l in $lines) {
                if ($l -match '^[0-9a-f]+ <([^>]+)>:') { $curfn = $Matches[1]; continue }
                if ($curfn -ne $site.fn) { continue }
                if ($l -match '^\s+[0-9a-f]+:\s+(.*)$') { $body += ($Matches[1].Split('#')[0].Trim()) }
            }
            if ($body.Count -eq 0) { Write-Output ("  FAIL  x64 width: no code found for {0}" -f $site.fn); $w++ }
            foreach ($slot in $slots) {
                $esc = [regex]::Escape($slot + '(%rbp)')
                $touch = @($body | Where-Object { $_ -match $esc })
                $bad32 = @($touch | Where-Object { $_ -match '%(e[a-z]{2}|r\d+d)' })
                $ok = ($touch.Count -ge 2 -and $bad32.Count -eq 0)
                if (-not $ok) { $w++ }
                Write-Output ("  {0}  x64 width: {1} accesses to {2}(%rbp) in {3}, {4} of them 32-bit: {5}" -f
                              $(if ($ok) { 'ok  ' } else { 'FAIL' }), $touch.Count, $slot, $site.fn, $bad32.Count, ($touch -join ' ; '))
            }
            if ($slots.Count -ne $site.n) {
                Write-Output ("  FAIL  x64 width: {0} wide slots for {1}, {2} expected ({3})" -f $slots.Count, $site.why, $site.n, ($slots -join ' '))
                $w++
            }
        }
        # The forward to modelAttachHead, read at ITS OWN source line. A
        # sign-extension there is the truncation's signature: the pre-change
        # object loads the slot into %eax and runs cltq. The check is scoped to
        # the line, because makeonebody legitimately sign-extends elsewhere -
        # c_item_entries[body] widens the s32 index with movslq.
        $lines = @(& $objdump -d -l --no-show-raw-insn (Join-Path $out 'src_game_chr_b.o'))
        $rx = '^(.*chr_b\.c):(\d+)'
        $src = $null
        foreach ($l in $lines) { if ($l -match $rx) { $src = $Matches[1]; break } }
        $callsite = @{}
        $n = 0
        if ($src -and (Test-Path -LiteralPath $src)) {
            foreach ($t in [IO.File]::ReadAllLines($src)) {
                $n++
                if ($t -match 'modelAttachHead *\( *model *, *opcode *,') { $callsite[$n] = @() }
            }
        }
        if ($callsite.Count -ne 1) {
            Write-Output ("  FAIL  x64 width: {0} modelAttachHead call lines in {1}, 1 expected" -f $callsite.Count, $src)
            $w++
        } else {
            $cur = 0
            foreach ($l in $lines) {
                if ($l -match $rx) { $cur = [int]$Matches[2]; continue }
                if ($l -match '^[0-9a-f]+ <' -or $l -match '^\S+\(\):$') { $cur = 0; continue }
                if ($l -match '^\s+[0-9a-f]+:\s+(.*)$' -and $callsite.ContainsKey($cur)) {
                    $callsite[$cur] += ($Matches[1].Split('#')[0].Trim())
                }
            }
            $k = @($callsite.Keys)[0]
            $ins = @($callsite[$k])
            $ext = @($ins | Where-Object { $_ -match '^(cltq$|movslq\s+%e[a-z]{2},)' })
            $load32 = @($ins | Where-Object { $_ -match '^mov\s+-?0x[0-9a-f]+\(%rbp\),%(e[a-z]{2}|r\d+d)$' })
            $load64 = @($ins | Where-Object { $_ -match '^mov\s+-?0x[0-9a-f]+\(%rbp\),%r[a-z0-9]+$' })
            $calls = @($ins | Where-Object { $_ -match '^call\s' })
            $ok = ($ext.Count -eq 0 -and $load32.Count -eq 0 -and $load64.Count -ge 1 -and $calls.Count -eq 1)
            if (-not $ok) { $w++ }
            Write-Output ("  {0}  x64 width: chr_b.c:{1} forwards the node at 64 bits - {2} sign-extension(s), {3} 32-bit load(s), {4} 64-bit load(s), {5} call(s): {6}" -f
                          $(if ($ok) { 'ok  ' } else { 'FAIL' }), $k, $ext.Count, $load32.Count, $load64.Count, $calls.Count, ($ins -join ' ; '))
        }
        if ($w) { $bad++ }
    }
    $code = if ($bad) { 1 } else { 0 }
} finally {
    $env:PATH = $priorPath
    if ($null -eq $priorSeed) { Remove-Item Env:\SL_RNG_SEED -ErrorAction SilentlyContinue } else { $env:SL_RNG_SEED = $priorSeed }
    Set-Location -LiteralPath $priorLocation
}
if ($code -ne 0) { throw "narrow dest test failed ($Architecture, kept at $dir)." }
$item = Get-Item -LiteralPath $dir -Force
if (($item.Attributes -band [IO.FileAttributes]::ReparsePoint) -eq 0 -and
    $item.FullName.StartsWith($base + '\', [StringComparison]::OrdinalIgnoreCase)) {
    Remove-Item -LiteralPath $dir -Recurse -Force
}
Write-Output "narrow dest ($Architecture): pass"
