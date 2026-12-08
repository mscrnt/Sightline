<#
.SYNOPSIS
    Check the game's background-file loader, its room and portal tables and
    its room streaming on the game's own compiled objects, with the stage bank
    and room blocks above 4 GB on Win64 and the Win32 build as the low-address
    oracle.

.DESCRIPTION
    Extracts every background file (assets/obseg/bg/, stored uncompressed)
    and clipping file (assets/obseg/stan/, the 1172 header then raw deflate)
    named in scripts/filelist.u.csv from the USA ROM. The files go to a
    scratch folder under build\ and are removed with it after a pass; they are
    ROM-derived and never leave the machine.

    For each architecture it links build\win64's (x64) or build\win32's (x86)
    objects for bg.c, sl_bg_wire.c, tex.c, decompress.c, inflate.c, zlib.c,
    sl_gfx_wire.c, stan.c, sl_stan_wire.c, matrixmath.c and sl_ported_asm.c (the
    game's RNG and its single-precision sinf/cosf) - build them with
    tools/windows/build.ps1 first - with tools/windows/test-bg-native.c
    (built here with the game's headers and flags). Every symbol the link
    reports undefined gets a placeholder: a function that returns 0 when the
    objects CALL it, zeroed storage otherwise. See test-bg-native.c for what
    each level is put through.

    With -Architecture both (the default) it runs x86 and x64 and requires
    their transcripts to be byte-identical. -BgObject64 replaces the x64 bg.c
    object, for a control build. -KeepTranscript copies the last
    architecture's transcript to the given path (ROM-derived: keep it local).

    No game data is written and the game is not started.
#>
[CmdletBinding()]
param(
    [string]$Msys2Root,
    [ValidateSet('x86', 'x64', 'both')][string]$Architecture = 'both',
    [string]$Rom,
    [string]$BgObject64,
    [string]$KeepTranscript
)

$ErrorActionPreference = 'Stop'
$repo = Split-Path -Parent (Split-Path -Parent $PSScriptRoot)
if (-not $Rom) { $Rom = Join-Path $repo 'baserom.u.z64' }
$roots = if ($Msys2Root) { @($Msys2Root) }
         elseif ($env:SL_MSYS2_ROOT) { @($env:SL_MSYS2_ROOT) }
         else { @("$env:SystemDrive\msys64", 'C:\msys64', 'C:\msys32', "$env:ProgramFiles\msys64") }

$base = [IO.Path]::GetFullPath((Join-Path $repo 'build\bg-native-test'))
New-Item -ItemType Directory -Force -Path $base | Out-Null
$dir = [IO.Path]::GetFullPath((Join-Path $base ([guid]::NewGuid().ToString('N'))))
if (-not $dir.StartsWith($base + '\', [StringComparison]::OrdinalIgnoreCase)) { throw 'Scratch folder resolved outside the test root.' }
New-Item -ItemType Directory -Path $dir | Out-Null

# ---- the background and clipping files, from the ROM -------------------------
$romBytes = [IO.File]::ReadAllBytes($Rom)
$sha1 = [BitConverter]::ToString([Security.Cryptography.SHA1]::Create().ComputeHash($romBytes)).Replace('-', '').ToLower()
if ($sha1 -ne 'abe01e4aeb033b6c0836819f549c791b26cfde83') { throw 'Expected the compatible USA ROM.' }
$fileDir = Join-Path $dir 'files'
New-Item -ItemType Directory -Path $fileDir | Out-Null
$nbg = 0; $nstan = 0
foreach ($row in (Get-Content -LiteralPath (Join-Path $repo 'scripts\filelist.u.csv'))) {
    $f = $row.Split(',')
    if ($f.Count -lt 5) { continue }
    $isBg = $f[2].StartsWith('assets/obseg/bg/'); $isStan = $f[2].StartsWith('assets/obseg/stan/')
    if (-not ($isBg -or $isStan)) { continue }
    $start = [int64]$f[0]; $length = [int64]$f[1]
    if ($length -eq 0) { continue }
    $path = Join-Path $fileDir ([IO.Path]::GetFileName($f[2]))
    if ($isBg) {
        $bytes = New-Object byte[] $length
        [Array]::Copy($romBytes, $start, $bytes, 0, $length)
        [IO.File]::WriteAllBytes($path, $bytes)
        $nbg++
    } else {
        if ($romBytes[$start] -ne 0x11 -or $romBytes[$start + 1] -ne 0x72) { throw "$($f[2]): not 1172 compressed" }
        $in = New-Object IO.MemoryStream($romBytes, [int]($start + 2), [int]($length - 2))
        $z = New-Object IO.Compression.DeflateStream($in, [IO.Compression.CompressionMode]::Decompress)
        $out = New-Object IO.MemoryStream
        $z.CopyTo($out); $z.Dispose()
        [IO.File]::WriteAllBytes($path, $out.ToArray())
        $nstan++
    }
}
if ($nbg -eq 0 -or $nstan -eq 0) { throw 'No background or clipping files found.' }
Write-Output "== $nbg background and $nstan clipping files extracted"

$archs = if ($Architecture -eq 'both') { @('x86', 'x64') } else { @($Architecture) }
$bad = 0
$priorPath = $env:PATH
$priorLocation = Get-Location
$transcripts = @{}
try {
    Set-Location -LiteralPath $repo
    foreach ($arch in $archs) {
        $mingwArch = if ($arch -eq 'x64') { 'mingw64' } else { 'mingw32' }
        $prefix = if ($arch -eq 'x64') { 'x86_64-w64-mingw32' } else { 'i686-w64-mingw32' }
        $mingwBin = $null
        foreach ($root in $roots) {
            $candidate = Join-Path $root "$mingwArch\bin"
            if (Test-Path -LiteralPath (Join-Path $candidate "$prefix-gcc.exe")) { $mingwBin = $candidate; break }
        }
        if (-not $mingwBin) { throw "No MSYS2 $arch compiler found." }
        $env:PATH = "$mingwBin;$priorPath"
        $gcc = Join-Path $mingwBin "$prefix-gcc.exe"
        $objdump = Join-Path $mingwBin 'objdump.exe'
        $archFlag = if ($arch -eq 'x64') { '-m64' } else { '-m32' }
        $out = Join-Path $repo ('build\' + $(if ($arch -eq 'x64') { 'win64' } else { 'win32' }))
        $names = @('src_game_bg.o', 'src_native_sl_bg_wire.o', 'src_game_tex.o', 'src_game_decompress.o',
                   'src_inflate_inflate.o', 'src_game_zlib.o', 'src_native_sl_gfx_wire.o', 'src_game_stan.o', 'src_native_sl_stan_wire.o',
                   'src_game_matrixmath.o', 'src_game_sl_ported_asm.o')
        $objs = @($names | ForEach-Object { Join-Path $out $_ })
        if ($arch -eq 'x64' -and $BgObject64) { $objs[0] = $BgObject64 }
        foreach ($o in $objs) { if (-not (Test-Path -LiteralPath $o)) { throw "No $o. Build with tools/windows/build.ps1 -Architecture $arch first." } }

        $adir = Join-Path $dir $arch
        New-Item -ItemType Directory -Path $adir | Out-Null
        # the test: the game's headers and decomp flags (tools/windows/build.ps1)
        $testObj = Join-Path $adir 'test.o'
        $gameFlags = @($archFlag, '-g', '-O1', '-mno-ms-bitfields', '-std=gnu89', '-fno-toplevel-reorder',
                       '-fms-extensions', '-fno-builtin', '-fno-common', '-w', '-msse2', '-mfpmath=sse',
                       '-DVERSION_US', '-DLANG_US', '-DREFRESH_NTSC', '-DLEFTOVERDEBUG', '-DLEFTOVERSPECTRUM',
                       '-DBUGFIX_R0', '-DBYTEMATCH', '-DTARGET_N64', '-D_LANGUAGE_C',
                       '-I.', '-Iinclude', '-Iinclude/PR', '-Isrc', '-Isrc/game', '-Isrc/inflate', '-Isrc/libultra')
        & $gcc $gameFlags -c (Join-Path $PSScriptRoot 'test-bg-native.c') -o $testObj
        if ($LASTEXITCODE -ne 0) { throw "test-bg-native.c did not compile ($arch)." }

        $called = New-Object 'System.Collections.Generic.HashSet[string]'
        foreach ($o in $objs) {
            $lines = @(& $objdump -d -r $o)
            for ($i = 0; $i -lt $lines.Count - 1; $i++) {
                if ($lines[$i] -match '\scall\s' -and $lines[$i + 1] -match '(?:IMAGE_REL_AMD64_REL32|IMAGE_REL_I386_REL32|DISP32)\s+(\S+)') {
                    [void]$called.Add(($Matches[1] -replace '^_', ''))
                }
            }
        }
        $exe = Join-Path $adir 'test-bg-native.exe'
        $common = @($archFlag, '-no-pie', '-mconsole', '-w')
        if ($arch -eq 'x86') { $common += '-Wl,--large-address-aware' }
        $stub = Join-Path $adir 'placeholders.c'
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
            $log = & $gcc $common $testObj $stub @objs -o $exe 2>&1 | Out-String
            $rc = $LASTEXITCODE
            $ErrorActionPreference = 'Stop'
            if ($rc -eq 0) { $linked = $true; break }
            $flat = $log -replace '\s+', ' '
            $new = @([regex]::Matches($flat, "undefined reference to ``([^']+)'") | ForEach-Object { $_.Groups[1].Value })
            $before = $set.Count
            foreach ($n in $new) { [void]$set.Add($n) }
            if ($set.Count -eq $before) { Write-Output $log; throw "test-bg-native ($arch) did not link." }
        }
        if (-not $linked) { throw "test-bg-native ($arch) did not link." }
        Write-Output "== $arch bg: $($fn.Count) function and $($data.Count) data placeholders"

        $tr = Join-Path $adir 'transcript.txt'
        $o = Join-Path $adir 'run.out'
        $run = Start-Process -FilePath $exe -ArgumentList @("`"$tr`"", "`"$fileDir`"") `
                             -NoNewWindow -PassThru -RedirectStandardOutput $o -RedirectStandardError "$o.err"
        $null = $run.Handle
        if (-not $run.WaitForExit(600000)) { $run.Kill(); $run.WaitForExit(); $rc = 'killed after 600 s' } else { $rc = $run.ExitCode }
        Get-Content -LiteralPath $o | ForEach-Object { Write-Output $_ }
        $err = (Get-Content -LiteralPath "$o.err" -Raw)
        if ($err) { Write-Output ("  stderr: " + $err.Trim()) }
        $ok = ($rc -eq 0) -and (Test-Path -LiteralPath $tr)
        if (-not $ok) { $bad++ }
        if (Test-Path -LiteralPath $tr) {
            $transcripts[$arch] = $tr
            if ($KeepTranscript) { Copy-Item -LiteralPath $tr -Destination $KeepTranscript -Force }
            $h = (Get-FileHash -LiteralPath $tr -Algorithm SHA256).Hash.ToLower()
            $lines = (Get-Content -LiteralPath $tr | Measure-Object -Line).Lines
            Write-Output ("  {0}  {1}: exit {2}, transcript {3} lines sha256 {4}" -f $(if ($ok) { 'ok  ' } else { 'FAIL' }), $arch, $rc, $lines, $h)
        } else {
            Write-Output ("  FAIL  {0}: exit {1}, no transcript" -f $arch, $rc)
        }
    }
    if ($transcripts.Count -eq 2) {
        $a = [IO.File]::ReadAllBytes($transcripts['x86']); $b = [IO.File]::ReadAllBytes($transcripts['x64'])
        $same = ($a.Length -eq $b.Length) -and ([Convert]::ToBase64String($a) -eq [Convert]::ToBase64String($b))
        if (-not $same) {
            $bad++
            $la = Get-Content -LiteralPath $transcripts['x86']; $lb = Get-Content -LiteralPath $transcripts['x64']
            for ($i = 0; $i -lt [Math]::Max($la.Count, $lb.Count); $i++) {
                if ($la[$i] -ne $lb[$i]) { Write-Output "  first difference at line $($i + 1):"; Write-Output "    x86: $($la[$i])"; Write-Output "    x64: $($lb[$i])"; break }
            }
        }
        Write-Output ("  {0}  the x64 (stage bank and room blocks above 4 GB) and x86 (low-address oracle) transcripts are identical" -f $(if ($same) { 'ok  ' } else { 'FAIL' }))
    }
} finally {
    $env:PATH = $priorPath
    Set-Location -LiteralPath $priorLocation
}
if ($bad) { throw "Background native test failed (kept at $dir)." }
$item = Get-Item -LiteralPath $dir -Force
if (($item.Attributes -band [IO.FileAttributes]::ReparsePoint) -eq 0 -and
    $item.FullName.StartsWith($base + '\', [StringComparison]::OrdinalIgnoreCase)) {
    Remove-Item -LiteralPath $dir -Recurse -Force
}
Write-Output "bg native: pass"
