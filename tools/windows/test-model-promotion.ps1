<#
.SYNOPSIS
    Check the model-file load boundary on the game's own compiled objects,
    with the model file and every loader allocation above 4 GB on Win64.

.DESCRIPTION
    Links build\win64's (x64) or build\win32's (x86) src_game_model.o,
    src_game_objecthandler_2.o, src_native_sl_swap_model.o,
    src_native_sl_texref.o and src_gfx_sl_gfx_tex.o - plus, on x64, the
    native model decoder (sl_model_runtime, sl_model_decode_file,
    sl_model_decode_graph, sl_model_wire, sl_gfx_wire) - with
    tools/windows/test-model-promotion.c and test-model-promotion-fixture.c
    (built here with the game's headers and flags). Build the game with
    tools/windows/build.ps1 first.

    The game's load_object_fill_header loads a synthetic model file (layout
    in the fixture) from a buffer at 0x800000000 on x64 (0x90000000 on x86).
    calloc/malloc/realloc/free are wrapped onto an arena at 0x900000000
    (0xA0000000), so on x64 every decoded record and rewritten display list
    is above 4 GB. The checks cover the loaded graph (nodes, links, switch,
    group child, vertices, BaseAddr, texture record), the game's
    modelIterateDisplayLists over the loaded graph, and sl_texref_resolve of
    the file's texture. Scenarios run in their own process under a 60 s
    watchdog: 'load' (the bound header) and 'copy' (a copied header; Win64
    must refuse it, x86 serves it from the in-place file).

    Object checks: on x64 the in-place promotion (sub_GAME_7F075A90,
    modelPromoteNodeOffsetsToPointers) and its swap hooks must be absent
    from the objects, sub_GAME_7F074790 must pass its ModelRenderData
    pointer to subdraw at 64 bits, and subdraw's not-initialised message
    must format the object pointer with %p. On x86 the promotion symbols
    must be present.

    Every symbol the link reports undefined is given a placeholder: a
    function that returns its first argument when the objects CALL it, and
    zeroed storage otherwise. The fixture supplies the file layer and the
    texture loader calls the checked path depends on.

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
$nm = Join-Path $mingwBin 'nm.exe'
$archFlag = if ($Architecture -eq 'x64') { '-m64' } else { '-m32' }

$out = if ($ObjectDir) { $ObjectDir } else { Join-Path $repo ('build\' + $(if ($Architecture -eq 'x64') { 'win64' } else { 'win32' })) }
$names = @('src_game_model.o', 'src_game_objecthandler_2.o', 'src_native_sl_swap_model.o',
           'src_native_sl_texref.o', 'src_gfx_sl_gfx_tex.o')
if ($Architecture -eq 'x64') {
    $names += @('src_native_sl_model_runtime.o', 'src_native_sl_model_decode_file.o',
                'src_native_sl_model_decode_graph.o', 'src_native_sl_model_wire.o',
                'src_native_sl_gfx_wire.o')
}
$objs = @($names | ForEach-Object { Join-Path $out $_ })
foreach ($o in $objs) {
    if (-not (Test-Path -LiteralPath $o)) { throw "No $o. Build the game with tools/windows/build.ps1 -Architecture $Architecture first." }
}

$base = [IO.Path]::GetFullPath((Join-Path $repo 'build\model-promotion-test'))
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
    & $gcc $gameFlags -c (Join-Path $PSScriptRoot 'test-model-promotion-fixture.c') -o $fixture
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
    $test = Join-Path $PSScriptRoot 'test-model-promotion.c'
    $exe = Join-Path $dir 'test-model-promotion.exe'
    $common = @($archFlag, '-std=c11', '-O2', '-Wall', '-Wextra', '-no-pie', '-mconsole',
                '-Wl,--wrap=malloc,--wrap=calloc,--wrap=realloc,--wrap=free')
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
        $log = & $gcc ($common + @('-w')) $test $stub @objs '-lopengl32' -o $exe 2>&1 | Out-String
        $rc = $LASTEXITCODE
        $ErrorActionPreference = 'Stop'
        if ($rc -eq 0) { $linked = $true; break }
        $flat = $log -replace '\s+', ' '
        $new = @([regex]::Matches($flat, "undefined reference to ``([^']+)'") | ForEach-Object { $_.Groups[1].Value })
        $before = $set.Count
        foreach ($n in $new) { [void]$set.Add($n) }
        if ($set.Count -eq $before) { Write-Output $log; throw "test-model-promotion ($Architecture) did not link." }
    }
    if (-not $linked) { throw "test-model-promotion ($Architecture) did not link." }
    Write-Output "== $Architecture model promotion: $($fn.Count) function and $($data.Count) data placeholders"

    $bad = 0
    foreach ($s in @('load', 'copy')) {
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

    # the in-place promotion and its swap hooks: absent on x64, present on x86
    $legacy = @{
        'src_game_model.o' = @('sub_GAME_7F075A90', 'modelPromoteNodeOffsetsToPointers');
        'src_native_sl_swap_model.o' = @('sl_model_head_swap', 'sl_model_node_swap', 'sl_model_rodata_swap',
                                         'sl_model_collision_vertices_swap', 'sl_model_children_swap',
                                         'sl_model_pointusage_swap')
    }
    foreach ($obj in $legacy.Keys) {
        $defined = @(& $nm --defined-only (Join-Path $out $obj) | ForEach-Object { ($_ -split '\s+')[-1] -replace '^_', '' })
        foreach ($sym in $legacy[$obj]) {
            $has = $defined -contains $sym
            $ok = if ($Architecture -eq 'x64') { -not $has } else { $has }
            if (-not $ok) { $bad++ }
            Write-Output ("  {0}  {1} {2} {3}" -f $(if ($ok) { 'ok  ' } else { 'FAIL' }), $obj,
                          $(if ($has) { 'defines' } else { 'does not define' }), $sym)
        }
    }

    if ($Architecture -eq 'x64') {
        # subdraw's not-initialised message formats the whole pointer
        $text = [Text.Encoding]::ASCII.GetString([IO.File]::ReadAllBytes((Join-Path $out 'src_game_model.o')))
        $ok = $text.Contains('subdraw: object not initialised! (%p)') -and -not $text.Contains('subdraw: object not initialised! (0x%X)')
        if (-not $ok) { $bad++ }
        Write-Output ("  {0}  subdraw's not-initialised message uses %p" -f $(if ($ok) { 'ok  ' } else { 'FAIL' }))

        # sub_GAME_7F074790 passes its ModelRenderData pointer (%rcx) to
        # subdraw at 64 bits: the last write of %rcx/%ecx before the call
        # is to %rcx and nothing sign-extends from 32 bits in between
        $lines = @(& $objdump -d -r --no-show-raw-insn (Join-Path $out 'src_game_model.o'))
        $in = $false; $calls = 0; $fault = @(); $window = @()
        for ($i = 0; $i -lt $lines.Count; $i++) {
            if ($lines[$i] -match '^[0-9a-f]+ <([^>]+)>:') { $in = ($Matches[1] -eq 'sub_GAME_7F074790'); $window = @(); continue }
            if (-not $in) { continue }
            $hit = $false
            if ($lines[$i] -match 'REL32\s+subdraw\s*$') { $hit = $true; $last = $prev }
            elseif ($lines[$i] -match 'IMAGE_REL' -or $lines[$i] -notmatch ':\s') { continue }
            else {
                $t = ($lines[$i] -split ':\s+', 2)[1].Split('#')[0].Trim()
                if ($t -match '^call') {
                    $prev = $window; $window = @()
                    if ($t -match '<subdraw>$') { $hit = $true; $last = $prev }
                } else { $window += $t }
            }
            if ($hit) {
                $calls++
                $sets = @($last | Where-Object { $_ -match ',(%rcx|%ecx)$' } | Select-Object -Last 1)
                $ext = @($last | Where-Object { $_ -match '^(cltq|cdqe|movslq)' })
                if ($sets.Count -ne 1 -or $sets[0] -notmatch '%rcx$' -or $ext.Count) { $fault += (($sets + $ext) -join ' ; ') }
            }
        }
        $ok = ($calls -ge 1 -and $fault.Count -eq 0)
        if (-not $ok) { $bad++ }
        Write-Output ("  {0}  x64 width: sub_GAME_7F074790 passes the ModelRenderData pointer to subdraw whole ({1} call(s)){2}" -f $(if ($ok) { 'ok  ' } else { 'FAIL' }), $calls, $(if ($fault.Count) { ': ' + ($fault -join ' | ') } else { '' }))
    }
    $code = if ($bad) { 1 } else { 0 }
} finally {
    $env:PATH = $priorPath
    Set-Location -LiteralPath $priorLocation
}
if ($code -ne 0) { throw "model promotion test failed ($Architecture, kept at $dir)." }
$item = Get-Item -LiteralPath $dir -Force
if (($item.Attributes -band [IO.FileAttributes]::ReparsePoint) -eq 0 -and
    $item.FullName.StartsWith($base + '\', [StringComparison]::OrdinalIgnoreCase)) {
    Remove-Item -LiteralPath $dir -Recurse -Force
}
Write-Output "model promotion ($Architecture): pass"
