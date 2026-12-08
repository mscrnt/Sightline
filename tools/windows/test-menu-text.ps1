<#
.SYNOPSIS
    Check the menu text and font pointers - langGet's strings, the two font
    tables and their glyphs - on the game's own compiled objects, with all of
    them above 4 GB on Win64.

.DESCRIPTION
    Links build\win64's (x64) or build\win32's (x86) src_game_options.o,
    src_game_front.o, src_game_mpmenu.o, src_game_textrelated.o,
    src_native_sl_brief_plan.o and segments.o - build them with
    tools/windows/build.ps1 first - with tools/windows/test-menu-text.c and
    test-menu-text-fixture.c (built here with the game's headers and flags).
    See test-menu-text.c for the scenarios; each runs in its own process under
    a 60 s watchdog.

    The objects reference the rest of the game. Every symbol the link reports
    undefined is given a placeholder: a function that returns its first
    argument when the objects CALL it (found from their call relocations) -
    so a display-list builder hands the list back unchanged - and zeroed
    storage otherwise. The test supplies the functions whose results the
    checked paths depend on (langGet, the allocators, romCopy, the view size).

    On x64 it also reads, from the built objects, the width at which
    sl_front_bindings.c and sl_front_options.c pass the font tables to
    frontPrintText and at which draw_watch_controller (options.c) passes its
    button-position table to watchRenderControllerOpaque: paths no scenario
    drives.

    -ObjectDir takes the objects from another directory (a build of other
    sources); -HeaderRoot builds the fixture against that tree's headers
    first, so its struct layouts match those objects. The scratch folder is
    removed after a pass and kept after a failure. No game data is read or
    written and the game is not started.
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
$names = @('src_game_options.o', 'src_game_front.o', 'src_game_mpmenu.o', 'src_game_textrelated.o',
           'src_native_sl_brief_plan.o', 'segments.o')
$objs = @($names | ForEach-Object { Join-Path $out $_ })
foreach ($o in $objs) {
    if (-not (Test-Path -LiteralPath $o)) { throw "No $o. Build the game with tools/windows/build.ps1 -Architecture $Architecture first." }
}

$base = [IO.Path]::GetFullPath((Join-Path $repo 'build\menu-text-test'))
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
    & $gcc $gameFlags -c (Join-Path $PSScriptRoot 'test-menu-text-fixture.c') -o $fixture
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
    $test = Join-Path $PSScriptRoot 'test-menu-text.c'
    $exe = Join-Path $dir 'test-menu-text.exe'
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
        if ($set.Count -eq $before) { Write-Output $log; throw "test-menu-text ($Architecture) did not link." }
    }
    if (-not $linked) { throw "test-menu-text ($Architecture) did not link." }
    Write-Output "== $Architecture menu text: $($fn.Count) function and $($data.Count) data placeholders"

    $scen = @('fonts', 'abort', 'mission', 'qwatch', 'dual', 'gameopts', 'inventory', 'unusedinv', 'front', 'nocont',
              'brief', 'mpkills', 'mplosses', 'mpawards')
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

    # THE x64 WIDTH on paths the scenarios do not drive, read from the objects.
    if ($Architecture -eq 'x64') {
        # frontPrintText's 5th and 6th arguments (the font tables) go in the
        # stack slots at 0x20 and 0x28: each must be stored from a 64-bit register
        foreach ($obj in @('src_native_sl_front_bindings.o', 'src_native_sl_front_options.o')) {
            $lines = @(& $objdump -d -r --no-show-raw-insn (Join-Path $out $obj))
            $calls = 0; $fault = @(); $window = @()
            for ($i = 0; $i -lt $lines.Count; $i++) {
                if ($lines[$i] -match '^[0-9a-f]+ <') { $window = @(); continue }
                if ($lines[$i] -match 'REL32\s+frontPrintText\s*$') {
                    $calls++
                    foreach ($slot in @('0x20', '0x28')) {
                        $st = @($last | Where-Object { $_ -match ",$slot\(%rsp\)$" } | Select-Object -Last 1)
                        if ($st.Count -ne 1 -or $st[0] -notmatch '^mov\s+%(r[a-z]{2}|r[0-9]{1,2}),') { $fault += "call $calls slot ${slot}: $($st -join '')" }
                    }
                    $window = @()
                    continue
                }
                if ($lines[$i] -match 'IMAGE_REL' -or $lines[$i] -notmatch ':\s') { continue }
                $t = ($lines[$i] -split ':\s+', 2)[1].Split('#')[0].Trim()
                if ($t -match '^call') { $last = $window; $window = @() } else { $window += $t }
            }
            $ok = ($calls -gt 0 -and $fault.Count -eq 0)
            if (-not $ok) { $bad++ }
            Write-Output ("  {0}  x64 width: {1} passes both font tables to frontPrintText whole ({2} call(s)){3}" -f $(if ($ok) { 'ok  ' } else { 'FAIL' }), $obj, $calls, $(if ($fault.Count) { ': ' + ($fault[0..([Math]::Min(3, $fault.Count - 1))] -join ' | ') } else { '' }))
        }
        # draw_watch_controller: the 4th argument (%r9) of each
        # watchRenderControllerOpaque call is the table's whole address
        $lines = @(& $objdump -d -r --no-show-raw-insn (Join-Path $out 'src_game_options.o'))
        $in = $false; $calls = 0; $fault = @(); $window = @()
        for ($i = 0; $i -lt $lines.Count; $i++) {
            if ($lines[$i] -match '^[0-9a-f]+ <([^>]+)>:') { $in = ($Matches[1] -eq 'draw_watch_controller'); $window = @(); continue }
            if (-not $in) { continue }
            if ($lines[$i] -match 'REL32\s+watchRenderControllerOpaque\s*$') {
                $calls++
                $r9 = @($last | Where-Object { $_ -match ',%r9d?$' } | Select-Object -Last 1)
                $ext = @($last | Where-Object { $_ -match '^(cltq|cdqe|movslq)' })
                if ($r9.Count -ne 1 -or $r9[0] -notmatch ',%r9$' -or $ext.Count) { $fault += (($r9 + $ext) -join ' ; ') }
                $window = @()
                continue
            }
            if ($lines[$i] -match 'IMAGE_REL' -or $lines[$i] -notmatch ':\s') { continue }
            $t = ($lines[$i] -split ':\s+', 2)[1].Split('#')[0].Trim()
            if ($t -match '^call') { $last = $window; $window = @() } else { $window += $t }
        }
        $ok = ($calls -eq 2 -and $fault.Count -eq 0)
        if (-not $ok) { $bad++ }
        Write-Output ("  {0}  x64 width: draw_watch_controller passes the button table to watchRenderControllerOpaque whole ({1} call(s)){2}" -f $(if ($ok) { 'ok  ' } else { 'FAIL' }), $calls, $(if ($fault.Count) { ': ' + ($fault -join ' | ') } else { '' }))
    }
    $code = if ($bad) { 1 } else { 0 }
} finally {
    $env:PATH = $priorPath
    Set-Location -LiteralPath $priorLocation
}
if ($code -ne 0) { throw "Menu text test failed ($Architecture, kept at $dir)." }
$item = Get-Item -LiteralPath $dir -Force
if (($item.Attributes -band [IO.FileAttributes]::ReparsePoint) -eq 0 -and
    $item.FullName.StartsWith($base + '\', [StringComparison]::OrdinalIgnoreCase)) {
    Remove-Item -LiteralPath $dir -Recurse -Force
}
Write-Output "menu text ($Architecture): pass"
