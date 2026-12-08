<#
.SYNOPSIS
    Check that the game heap's root, its memory pools and the game variables
    filled from them keep whole host addresses, on the game's own compiled
    objects, with the heap above 4 GB.

.DESCRIPTION
    Links build\win64's (x64) or build\win32's (x86) src_memp.o,
    src_game_viewport.o and src_game_rsp.o - build them with
    tools/windows/build.ps1 first - with tools/windows/test-heap-pointer-width.c,
    which hands the real pool setup a heap it commits above 4 GB on Win64 and
    then runs the real allocator and the real producers and consumers of
    z_buffer and the RDP output buffer (see that file). On x64 it also reads
    the call ABI of paths it does not run, including bossInitMainthreadData's
    hand-off of the heap to the pools.

    The objects reference the rest of the game. Every symbol the link reports
    undefined is given a placeholder: a function that returns 0 when the
    objects CALL it (found from their call relocations), zeroed storage
    otherwise. The paths checked do not depend on what the placeholders do
    beyond that.

    The scratch folder is removed after a pass and kept after a failure. No
    game data is read or written and the game is not started.
#>
[CmdletBinding()]
param(
    [string]$Msys2Root,
    [ValidateSet('x86', 'x64')][string]$Architecture = 'x64',
    [string]$ObjectDir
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
$objs = @('src_memp.o', 'src_game_viewport.o', 'src_game_rsp.o', 'src_game_glass.o') | ForEach-Object { Join-Path $out $_ }
foreach ($o in $objs) {
    if (-not (Test-Path -LiteralPath $o)) { throw "No $o. Build the game with tools/windows/build.ps1 -Architecture $Architecture first." }
}

$base = [IO.Path]::GetFullPath((Join-Path $repo 'build\heap-pointer-width-test'))
New-Item -ItemType Directory -Force -Path $base | Out-Null
$dir = [IO.Path]::GetFullPath((Join-Path $base ("$Architecture-" + [guid]::NewGuid().ToString('N'))))
if (-not $dir.StartsWith($base + '\', [StringComparison]::OrdinalIgnoreCase)) { throw 'Scratch folder resolved outside the test root.' }
New-Item -ItemType Directory -Path $dir | Out-Null

$priorPath = $env:PATH
$code = 1
try {
    $env:PATH = "$mingwBin;$priorPath"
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
    $test = Join-Path $PSScriptRoot 'test-heap-pointer-width.c'
    $exe = Join-Path $dir 'test-heap-pointer-width.exe'
    $common = @($archFlag, '-std=c11', '-O2', '-Wall', '-Wextra', '-no-pie', '-mconsole')
    # Which of the game's symbols do these objects reference? Each link that
    # fails names the undefined ones (some only once others resolve), so the
    # placeholder set grows until the link succeeds. The failing links'
    # errors are the data, so they must not stop the script.
    $stub = Join-Path $dir 'placeholders.c'
    $names = New-Object 'System.Collections.Generic.SortedSet[string]'
    $linked = $false
    for ($round = 0; $round -lt 6 -and -not $linked; $round++) {
        $fn = @($names | Where-Object { $called.Contains($_) })
        $data = @($names | Where-Object { -not $called.Contains($_) })
        $text = "/* placeholders for game symbols the two objects reference */`n" +
                (($fn | ForEach-Object { "long long $_(void) { return 0; }" }) -join "`n") + "`n" +
                (($data | ForEach-Object { "char $_[1 << 16] __attribute__((aligned(64)));" }) -join "`n") + "`n"
        [IO.File]::WriteAllText($stub, $text)
        $ErrorActionPreference = 'Continue'
        $log = & $gcc ($common + @('-w')) $test $stub @objs -o $exe 2>&1 | Out-String
        $rc = $LASTEXITCODE
        $ErrorActionPreference = 'Stop'
        if ($rc -eq 0) { $linked = $true; break }
        # (Windows PowerShell wraps stderr records, splitting the phrase)
        $flat = $log -replace '\s+', ' '
        $new = @([regex]::Matches($flat, "undefined reference to ``([^']+)'") | ForEach-Object { $_.Groups[1].Value })
        $before = $names.Count
        foreach ($n in $new) { [void]$names.Add($n) }
        if ($names.Count -eq $before) { Write-Output $log; throw "test-heap-pointer-width ($Architecture) did not link." }
    }
    if (-not $linked) { throw "test-heap-pointer-width ($Architecture) did not link." }
    Write-Output "== $Architecture heap pointer width: $($fn.Count) function and $($data.Count) data placeholders"
    # A watchdog: a regression that reaches one of the game's own NULL-pool
    # traps (while (1);) must fail this test, not hang it.
    $run = Start-Process -FilePath $exe -NoNewWindow -PassThru
    $null = $run.Handle
    if (-not $run.WaitForExit(60000)) {
        $run.Kill()
        $run.WaitForExit()
        Write-Output '  FAIL  the test program did not finish within 60 s (killed)'
        $code = 1
    } else {
        $code = $run.ExitCode
    }

    # THE x64 CALL ABI on paths the run above does not drive. A call to a
    # function without a declaration in scope hands back an int: the caller
    # then reads only %eax (cltq / mov %eax,...). A host address passed or
    # stored at full width uses %rax / %rcx. Read from the built objects.
    if ($Architecture -eq 'x64') {
        $checks = @(
            @{ Obj = 'src_game_chr.o'; Fn = 'chrCreateBloodStain'; Callee = 'vtxstore_allocate'; Mode = 'result' },
            @{ Obj = 'src_game_propobj.o'; Fn = 'weaponCreate'; Callee = 'setupFindObjForReuse'; Mode = 'result' },
            @{ Obj = 'src_game_propobj.o'; Fn = 'hatCreate'; Callee = 'setupFindObjForReuse'; Mode = 'result' },
            @{ Obj = 'src_game_initmenus.o'; Fn = 'init_menus_or_reset'; Callee = 'mempAllocBytesInBank'; Mode = 'result' },
            @{ Obj = 'src_game_bondview_r.o'; Fn = 'bondviewLoadSetupIntroSection'; Callee = 'mempAllocBytesInBank'; Mode = 'result' },
            @{ Obj = 'src_game_front.o'; Fn = 'init_menu18_displaycast'; Callee = 'zbufSetBuffer'; Mode = 'arg1' },
            @{ Obj = 'src_boss.o'; Fn = 'bossInitMainthreadData'; Callee = 'sl_native_heap'; Mode = 'result' },
            @{ Obj = 'src_boss.o'; Fn = 'bossInitMainthreadData'; Callee = 'mempCheckMemflagTokens'; Mode = 'arg1' },
            @{ Obj = 'src_game_bg.o'; Fn = 'sub_GAME_7F0B37EC'; Callee = ''; Mode = 'loopcmp' }
        )
        $bad = 0
        foreach ($c in $checks) {
            $lines = @(& $objdump -d -r --no-show-raw-insn (Join-Path $out $c.Obj))
            $in = $false; $seen = 0; $fault = @()
            if ($c.Mode -eq 'loopcmp') {
                # the outer loop's back-edge - the function's LAST conditional
                # branch to a lower address - and the compare that feeds it:
                # two host addresses compare as 64-bit values
                $ins = @()
                foreach ($ln in $lines) {
                    if ($ln -match '^[0-9a-f]+ <([^>]+)>:') { $in = ($Matches[1] -eq $c.Fn); continue }
                    if ($in -and $ln -match '^\s*([0-9a-f]+):\s+(.*)$' -and $ln -notmatch 'IMAGE_REL') { $ins += ,@([Convert]::ToInt64($Matches[1], 16), $Matches[2].Split('#')[0].Trim()) }
                }
                $edge = -1
                for ($k = 0; $k -lt $ins.Count; $k++) {
                    if ($ins[$k][1] -match '^j(?!mp)\w+\s+([0-9a-f]+)\b' -and [Convert]::ToInt64($Matches[1], 16) -lt $ins[$k][0]) { $edge = $k }
                }
                $cmp = if ($edge -gt 0) { $ins[$edge - 1][1] } else { '' }
                $seen = [int]($edge -gt 0)
                if ($cmp -notmatch '^cmp' -or $cmp -match '%e[a-z]{2}\b|%r\d+d\b' -or $cmp -notmatch '%r[a-z0-9]+\b') {
                    $fault += $(if ($cmp) { $cmp } else { 'no loop back-edge found' })
                }
                $ok = ($seen -gt 0 -and $fault.Count -eq 0)
                if (-not $ok) { $bad++ }
                Write-Output ("  {0}  x64 ABI: {1} compares its loop bound as whole addresses ({2}){3}" -f $(if ($ok) { 'ok  ' } else { 'FAIL' }), $c.Fn, $cmp, $(if ($fault.Count -and -not $ok) { '' } else { '' }))
                continue
            }
            for ($i = 0; $i -lt $lines.Count; $i++) {
                if ($lines[$i] -match '^[0-9a-f]+ <([^>]+)>:') { $in = ($Matches[1] -eq $c.Fn); continue }
                if (-not $in -or $lines[$i] -notmatch "REL32\s+$([regex]::Escape($c.Callee))\s*$" -or $lines[$i - 1] -notmatch '\scall\s') { continue }
                $seen++
                if ($c.Mode -eq 'result') {
                    # the first instruction after the call that touches the
                    # result register: it must READ all of %rax (AT&T: the
                    # source is everything before the last comma)
                    $ins = $null
                    for ($j = $i + 1; $j -lt [Math]::Min($lines.Count, $i + 24); $j++) {
                        if ($lines[$j] -match 'IMAGE_REL' -or $lines[$j] -notmatch ':\s') { continue }
                        $t = ($lines[$j] -split ':\s+', 2)[1].Split('#')[0].Trim()
                        if ($t -match '^(cltq|cdqe)\b' -or $t -match '%(r|e)ax\b') { $ins = $t; break }
                    }
                    $src = if ($ins -and $ins.Contains(',')) { $ins.Substring(0, $ins.LastIndexOf(',')) } else { '' }
                    if ($null -eq $ins -or $ins -match '^(cltq|cdqe)\b' -or $src -match '%eax\b' -or $src -notmatch '%rax\b') {
                        $fault += $(if ($ins) { $ins } else { 'result register never read' })
                    }
                } else {
                    $j = $i - 2; while ($j -gt 0 -and $lines[$j] -notmatch ',%(r|e)cx\s*$') { $j-- }
                    $ins = ($lines[$j] -split ':\s+', 2)[1]
                    if ($ins -notmatch ',%rcx\s*$') { $fault += $ins.Trim() }
                }
            }
            $ok = ($seen -gt 0 -and $fault.Count -eq 0)
            if (-not $ok) { $bad++ }
            Write-Output ("  {0}  x64 ABI: {1} {2} {3} ({4} call(s)){5}" -f $(if ($ok) { 'ok  ' } else { 'FAIL' }), $c.Fn, $(if ($c.Mode -eq 'result') { 'keeps the whole result of' } else { 'passes a full-width address to' }), $c.Callee, $seen, $(if ($fault.Count) { ': ' + ($fault -join ' | ') } else { '' }))
        }
        if ($bad) { $code = 1 }
    }
} finally {
    $env:PATH = $priorPath
}
if ($code -ne 0) { throw "Heap pointer width test failed ($Architecture, exit $code, kept at $dir)." }
$item = Get-Item -LiteralPath $dir -Force
if (($item.Attributes -band [IO.FileAttributes]::ReparsePoint) -eq 0 -and
    $item.FullName.StartsWith($base + '\', [StringComparison]::OrdinalIgnoreCase)) {
    Remove-Item -LiteralPath $dir -Recurse -Force
}
Write-Output "heap pointer width ($Architecture): pass"
