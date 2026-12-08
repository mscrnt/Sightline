<#
.SYNOPSIS
    Check the native texture-address words - the 32-bit word texLoad turns
    from a texture ID into "the texture's address" - on the game's own
    compiled objects, with every pool, the global image bank and the image
    declarations above 4 GB on Win64.

.DESCRIPTION
    Links build\win64's (x64) or build\win32's (x86) src_game_image.o,
    src_game_image_bank.o, src_game_othermodemicrocode.o,
    src_native_sl_texword.o, src_native_sl_swap_model.o and segments.o - build
    them with tools/windows/build.ps1 first - plus a copy of
    src_gfx_sl_gfx_dl.o whose static tex_operand (the renderer's G_SETTIMG
    operand resolution) is made global, with tools/windows/test-texture-words.c
    and test-texture-words-fixture.c (built here with the game's headers and
    flags). See test-texture-words.c for the scenarios; each runs in its own
    process under a 60 s watchdog.

    The objects reference the rest of the game. Every symbol the link reports
    undefined is given a placeholder: a function that returns 0 when the
    objects CALL it (found from their call relocations), zeroed storage
    otherwise. The paths checked do not depend on what the placeholders do
    beyond that.

    On x64 it also reads, from the built objects, the width at which the ammo
    HUD adds the global bank's segment-2 offset (gunfire.c), at which
    explosion.c sets segment 2's base from the bank's address, at which
    texReset hands each list and its pool to the undeclared
    texLoadFromDisplayList (image_bank.c), and at which the SL_CHR_PRES
    diagnostic hands a resolved TextureID on (sl_chr_watch.c). The renderer
    copy also makes the segment table g_seg global for the records scenario.

    -ObjectDir takes the objects from another directory (a build of other
    sources); -RendererObject takes the renderer object from another path.
    The scratch folder is removed after a pass and kept after a failure. No
    game data is read or written and the game is not started.
#>
[CmdletBinding()]
param(
    [string]$Msys2Root,
    [ValidateSet('x86', 'x64')][string]$Architecture = 'x64',
    [string]$ObjectDir,
    [string]$RendererObject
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
$objcopy = Join-Path $mingwBin 'objcopy.exe'
$archFlag = if ($Architecture -eq 'x64') { '-m64' } else { '-m32' }
$us = if ($Architecture -eq 'x86') { '_' } else { '' }
$out = if ($ObjectDir) { $ObjectDir } else { Join-Path $repo ('build\' + $(if ($Architecture -eq 'x64') { 'win64' } else { 'win32' })) }
$renderer = if ($RendererObject) { $RendererObject } else { Join-Path $out 'src_gfx_sl_gfx_dl.o' }
$names = @('src_game_image.o', 'src_game_image_bank.o', 'src_game_othermodemicrocode.o',
           'src_native_sl_texword.o', 'src_native_sl_swap_model.o', 'segments.o')
$objs = @($names | ForEach-Object { Join-Path $out $_ })
foreach ($o in ($objs + @($renderer))) {
    if (-not (Test-Path -LiteralPath $o)) { throw "No $o. Build the game with tools/windows/build.ps1 -Architecture $Architecture first." }
}

$base = [IO.Path]::GetFullPath((Join-Path $repo 'build\texture-words-test'))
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
    & $gcc $gameFlags -c (Join-Path $PSScriptRoot 'test-texture-words-fixture.c') -o $fixture
    if ($LASTEXITCODE -ne 0) { throw 'The fixture did not compile.' }

    # the renderer's operand resolution and segment table, made reachable
    $dl = Join-Path $dir 'renderer.o'
    & $objcopy "--globalize-symbol=${us}tex_operand" "--globalize-symbol=${us}g_seg" $renderer $dl
    if ($LASTEXITCODE -ne 0) { throw 'objcopy could not globalize tex_operand and g_seg.' }
    if ($Architecture -eq 'x86') {
        # static on i386: the compiler passes the operand in %eax, and the
        # test's regparm declaration relies on that; a stack-argument entry
        # would mean the declaration no longer matches the object
        $lines = @(& $objdump -d --no-show-raw-insn $dl)
        $at = -1
        for ($i = 0; $i -lt $lines.Count; $i++) { if ($lines[$i] -match '<_tex_operand>:') { $at = $i; break } }
        if ($at -lt 0 -or $lines[$at + 1] -notmatch '\s(test|mov|cmp)\s+%eax,') {
            throw 'x86 tex_operand does not take its operand in %eax; the regparm declaration in the test is stale.'
        }
    }
    $objs += @($dl, $fixture)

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
    $test = Join-Path $PSScriptRoot 'test-texture-words.c'
    $exe = Join-Path $dir 'test-texture-words.exe'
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
        $text = "/* placeholders for game symbols the objects reference */`n" +
                (($fn | ForEach-Object { "long long $_(void) { return 0; }" }) -join "`n") + "`n" +
                (($data | ForEach-Object { "char $_[1 << 16] __attribute__((aligned(64)));" }) -join "`n") + "`n"
        [IO.File]::WriteAllText($stub, $text)
        $ErrorActionPreference = 'Continue'
        # the renderer's OpenGL imports resolve against the system import
        # library: on x86 their stdcall names (glBegin@4) are not C names
        $log = & $gcc ($common + @('-w')) $test $stub @objs '-lopengl32' -o $exe 2>&1 | Out-String
        $rc = $LASTEXITCODE
        $ErrorActionPreference = 'Stop'
        if ($rc -eq 0) { $linked = $true; break }
        $flat = $log -replace '\s+', ' '
        $new = @([regex]::Matches($flat, "undefined reference to ``([^']+)'") | ForEach-Object { $_.Groups[1].Value })
        $before = $set.Count
        foreach ($n in $new) { [void]$set.Add($n) }
        if ($set.Count -eq $before) { Write-Output $log; throw "test-texture-words ($Architecture) did not link." }
    }
    if (-not $linked) { throw "test-texture-words ($Architecture) did not link." }
    Write-Output "== $Architecture texture words: $($fn.Count) function and $($data.Count) data placeholders"

    # one scenario per process; exhaust must END the process with code 8
    $scen = @('load', 'oom', 'model', 'bank', 'records')
    if ($Architecture -eq 'x64') { $scen += @('window', 'exhaust') }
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
        $want = if ($s -eq 'exhaust') { 8 } else { 0 }
        $ok = ($rc -is [int] -and $rc -eq $want)
        if ($s -eq 'exhaust') { $ok = $ok -and $err -match 'the table is full' }
        if (-not $ok) { $bad++ }
        Write-Output ("  {0}  scenario {1}: exit {2} (expected {3})" -f $(if ($ok) { 'ok  ' } else { 'FAIL' }), $s, $rc, $want)
    }

    # THE x64 WIDTH on paths the scenarios do not drive, read from the objects.
    if ($Architecture -eq 'x64') {
        # gunfire.c: the ammo icon's segment-2 offset plus globalbank_rdram_offset
        $lines = @(& $objdump -d -r --no-show-raw-insn (Join-Path $out 'src_game_gunfire.o'))
        foreach ($fname in @('generate_ammo_total_microcode', 'gunDrawWatchAmmoDisplay')) {
            $in = $false; $seen = 0; $fault = @()
            for ($i = 0; $i -lt $lines.Count; $i++) {
                if ($lines[$i] -match '^[0-9a-f]+ <([^>]+)>:') { $in = ($Matches[1] -eq $fname); continue }
                if (-not $in -or $lines[$i] -notmatch 'REL32\s+\.refptr\.globalbank_rdram_offset\s*$') { continue }
                $seen++
                $ins = @()
                for ($j = $i + 1; $j -lt $lines.Count -and $ins.Count -lt 2; $j++) {
                    if ($lines[$j] -match 'IMAGE_REL' -or $lines[$j] -notmatch ':\s') { continue }
                    $ins += ($lines[$j] -split ':\s+', 2)[1].Split('#')[0].Trim()
                }
                if ($ins.Count -lt 2 -or $ins[0] -notmatch '^mov\s+\(%rax\),%r[a-z0-9]+$' -or $ins[1] -notmatch '^add\s+%r[a-z0-9]+,') {
                    $fault += ($ins -join ' ; ')
                }
            }
            $ok = ($seen -gt 0 -and $fault.Count -eq 0)
            if (-not $ok) { $bad++ }
            Write-Output ("  {0}  x64 width: {1} adds the bank's whole segment-2 offset ({2} site(s)){3}" -f $(if ($ok) { 'ok  ' } else { 'FAIL' }), $fname, $seen, $(if ($fault.Count) { ': ' + ($fault -join ' | ') } else { '' }))
        }
        # explosion.c: gSPSegment(SPSEGMENT_GETITLE, osVirtualToPhysical(pGlobalimagetable))
        # stores the whole bank address in the native command's w1
        $lines = @(& $objdump -d -r --no-show-raw-insn (Join-Path $out 'src_game_explosion.o'))
        $seen = 0; $fault = @()
        for ($i = 0; $i -lt $lines.Count; $i++) {
            if ($lines[$i] -notmatch 'REL32\s+\.refptr\.pGlobalimagetable\s*$') { continue }
            $seen++
            $ins = @()
            for ($j = $i + 1; $j -lt $lines.Count -and $ins.Count -lt 5; $j++) {
                if ($lines[$j] -match 'IMAGE_REL' -or $lines[$j] -notmatch ':\s') { continue }
                $ins += ($lines[$j] -split ':\s+', 2)[1].Split('#')[0].Trim()
            }
            # ins: mov (%rax),%rax ; mov %rax,%rcx ; call osVirtualToPhysical ; mov <cmd>,%rdx ; mov %rax,0x8(%rdx)
            if (($ins.Count -lt 5) -or ($ins[0] -notmatch '^mov\s+\(%rax\),%rax$') -or ($ins[1] -notmatch '^mov\s+%rax,%rcx$') -or
                ($ins[2] -notmatch '^call\s') -or ($ins[4] -notmatch '^mov\s+%rax,0x8\(%r[a-z0-9]+\)$')) {
                $fault += ($ins -join ' ; ')
            }
        }
        $ok = ($seen -eq 3 -and $fault.Count -eq 0)
        if (-not $ok) { $bad++ }
        Write-Output ("  {0}  x64 width: explosion.c stores the whole bank address as segment 2's base ({1} of 3 site(s)){2}" -f $(if ($ok) { 'ok  ' } else { 'FAIL' }), $seen, $(if ($fault.Count) { ': ' + ($fault -join ' | ') } else { '' }))

        # image_bank.c: texLoadFromDisplayList has no prototype in scope; each
        # call adds the whole bank offset (64-bit add) and passes the NULL pool
        # through a 32-bit register write, which zeroes all of rdx
        $lines = @(& $objdump -d -r --no-show-raw-insn (Join-Path $out 'src_game_image_bank.o'))
        $seen = 0; $fault = @()
        for ($i = 0; $i -lt $lines.Count; $i++) {
            if ($lines[$i] -notmatch 'REL32\s+texLoadFromDisplayList\s*$') { continue }
            $seen++
            $ins = @()
            for ($j = $i - 1; $j -ge 0 -and $ins.Count -lt 4; $j--) {
                if ($lines[$j] -match 'IMAGE_REL' -or $lines[$j] -notmatch ':\s') { continue }
                $ins = @(($lines[$j] -split ':\s+', 2)[1].Split('#')[0].Trim()) + $ins
            }
            # ins: add %rdx,%rax ; mov $0x0,%edx ; mov %rax,%rcx ; call
            if (($ins.Count -lt 4) -or ($ins[0] -notmatch '^add\s+%rdx,%rax$') -or ($ins[1] -notmatch '^(mov\s+\$0x0,%edx|xor\s+%edx,%edx)$') -or
                ($ins[2] -notmatch '^mov\s+%rax,%rcx$') -or ($ins[3] -notmatch '^call\s')) {
                $fault += ($ins -join ' ; ')
            }
        }
        $ok = ($seen -eq 17 -and $fault.Count -eq 0)
        if (-not $ok) { $bad++ }
        Write-Output ("  {0}  x64 width: texReset passes each list's whole address and a zero pool ({1} of 17 call(s)){2}" -f $(if ($ok) { 'ok  ' } else { 'FAIL' }), $seen, $(if ($fault.Count) { ': ' + ($fault -join ' | ') } else { '' }))

        # sl_chr_watch.c: the resolved TextureID goes on at full width
        $lines = @(& $objdump -d -r --no-show-raw-insn (Join-Path $out 'src_native_sl_chr_watch.o'))
        $in = $false; $seen = 0; $fault = @()
        for ($i = 0; $i -lt $lines.Count; $i++) {
            if ($lines[$i] -match '^[0-9a-f]+ <([^>]+)>:') { $in = ($Matches[1] -eq 'sl_cw_pres_model'); continue }
            if (-not $in -or $lines[$i] -notmatch 'REL32\s+sl_texword_addr\s*$') { continue }
            $seen++
            for ($j = $i + 1; $j -lt $lines.Count; $j++) {
                if ($lines[$j] -match 'IMAGE_REL' -or $lines[$j] -notmatch ':\s') { continue }
                $t = ($lines[$j] -split ':\s+', 2)[1].Split('#')[0].Trim()
                if ($t -notmatch '^mov\s+%rax,%rcx$') { $fault += $t }
                break
            }
        }
        $ok = ($seen -gt 0 -and $fault.Count -eq 0)
        if (-not $ok) { $bad++ }
        Write-Output ("  {0}  x64 width: sl_cw_pres_model passes the resolved TextureID whole ({1} call(s)){2}" -f $(if ($ok) { 'ok  ' } else { 'FAIL' }), $seen, $(if ($fault.Count) { ': ' + ($fault -join ' | ') } else { '' }))
    }
    $code = if ($bad) { 1 } else { 0 }
} finally {
    $env:PATH = $priorPath
    Set-Location -LiteralPath $priorLocation
}
if ($code -ne 0) { throw "Texture word test failed ($Architecture, kept at $dir)." }
$item = Get-Item -LiteralPath $dir -Force
if (($item.Attributes -band [IO.FileAttributes]::ReparsePoint) -eq 0 -and
    $item.FullName.StartsWith($base + '\', [StringComparison]::OrdinalIgnoreCase)) {
    Remove-Item -LiteralPath $dir -Recurse -Force
}
Write-Output "texture words ($Architecture): pass"
