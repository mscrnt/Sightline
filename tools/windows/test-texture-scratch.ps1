<#
.SYNOPSIS
    Check that texInflateNonZlib decodes texture 0x9C0 without writing outside
    its stack scratch, on the game's own compiled objects, on x86 and x64.

.DESCRIPTION
    Texture 0x9C0's first image needs 16 KiB of the inflater's scratch; the
    cartridge's array is 8 KiB (see test-texture-scratch.c). This links
    build\win64's (x64) or build\win32's (x86) src_game_image.o,
    src_game_initimages.o, src_game_decompress.o, src_inflate_inflate.o,
    src_game_zlib.o, src_game_image_bank.o (the bit reader) and
    src_native_sl_texword.o, and segments.o - build them
    with tools/windows/build.ps1 first - with tools/windows/test-texture-scratch.c
    (built here with the game's headers and decomp flags). Every other symbol
    the link reports undefined is given a placeholder: a function that ends
    the test if the objects CALL it, zeroed storage otherwise.

    Needs the compatible USA ROM (-Rom, default baserom.u.z64 in the
    repository root). The test reads texture data from it in memory and
    prints only sizes and FNV-1a digests; nothing ROM-derived is written
    except the scratch transcript, which stays under build\ and is removed
    after a pass.

    With -Architecture both (the default) it runs x86 and x64 and requires the
    same digest from both. -ImageObject replaces src_game_image.o (one
    architecture only), for a build of other sources such as the pre-change
    image.c; a decoder that overruns its scratch fails the guard check or
    faults. -Corpus instead loads every other texture and prints a corpus
    digest, so two image objects can be compared on the rest of the table;
    -KeepTranscript copies that transcript (digests only) to a path.

    The x86/x64 frame size of texInflateNonZlib, read from the object, is
    printed for reference. Each run has a 120 s watchdog. No game data is
    written and the game is not started.
#>
[CmdletBinding()]
param(
    [string]$Msys2Root,
    [ValidateSet('x86', 'x64', 'both')][string]$Architecture = 'both',
    [string]$Rom,
    [string]$ImageObject,
    [switch]$Corpus,
    [string]$KeepTranscript
)

$ErrorActionPreference = 'Stop'
$repo = Split-Path -Parent (Split-Path -Parent $PSScriptRoot)
if (-not $Rom) { $Rom = Join-Path $repo 'baserom.u.z64' }
if ($ImageObject -and $Architecture -eq 'both') { throw '-ImageObject needs -Architecture x86 or x64.' }
if (-not (Test-Path -LiteralPath $Rom)) { throw "No ROM at $Rom." }
$sha1 = (Get-FileHash -Algorithm SHA1 -LiteralPath $Rom).Hash.ToLowerInvariant()
if ($sha1 -ne 'abe01e4aeb033b6c0836819f549c791b26cfde83') { throw 'Expected the compatible USA ROM.' }
$romFull = (Resolve-Path -LiteralPath $Rom).Path
$roots = if ($Msys2Root) { @($Msys2Root) }
         elseif ($env:SL_MSYS2_ROOT) { @($env:SL_MSYS2_ROOT) }
         else { @("$env:SystemDrive\msys64", 'C:\msys64', 'C:\msys32', "$env:ProgramFiles\msys64") }

$base = [IO.Path]::GetFullPath((Join-Path $repo 'build\texture-scratch-test'))
New-Item -ItemType Directory -Force -Path $base | Out-Null
$dir = [IO.Path]::GetFullPath((Join-Path $base ([guid]::NewGuid().ToString('N'))))
if (-not $dir.StartsWith($base + '\', [StringComparison]::OrdinalIgnoreCase)) { throw 'Scratch folder resolved outside the test root.' }
New-Item -ItemType Directory -Path $dir | Out-Null

$archs = if ($Architecture -eq 'both') { @('x86', 'x64') } else { @($Architecture) }
$bad = 0
$digests = @{}
$priorPath = $env:PATH
$priorLocation = Get-Location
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
        if (-not $mingwBin) { throw "No MSYS2 $arch compiler found. Run tools/windows/setup.ps1." }
        $env:PATH = "$mingwBin;$priorPath"
        $gcc = Join-Path $mingwBin "$prefix-gcc.exe"
        $objdump = Join-Path $mingwBin 'objdump.exe'
        $archFlag = if ($arch -eq 'x64') { '-m64' } else { '-m32' }
        $out = Join-Path $repo ('build\' + $(if ($arch -eq 'x64') { 'win64' } else { 'win32' }))
        $names = @('src_game_image.o', 'src_game_initimages.o', 'src_game_decompress.o', 'src_inflate_inflate.o',
                   'src_game_zlib.o', 'src_game_image_bank.o', 'src_native_sl_texword.o', 'segments.o')
        $objs = @($names | ForEach-Object { Join-Path $out $_ })
        if ($ImageObject) { $objs[0] = (Resolve-Path -LiteralPath $ImageObject).Path }
        foreach ($o in $objs) { if (-not (Test-Path -LiteralPath $o)) { throw "No $o. Build with tools/windows/build.ps1 -Architecture $arch first." } }

        # texInflateNonZlib's frame, from the object: an immediate sub from the
        # stack pointer, or the size moved to eax for ___chkstk_ms
        $sym = if ($arch -eq 'x86') { '_texInflateNonZlib' } else { 'texInflateNonZlib' }
        $dis = @(& $objdump -d "--disassemble=$sym" $objs[0])
        $frame = $dis | Select-Object -First 16 |
                 Where-Object { $_ -match '\s(sub\s+\$0x[0-9a-f]+,%[re]sp|mov\s+\$0x[0-9a-f]+,%eax)' } | Select-Object -First 1
        $frameText = if ($frame -match '\$0x([0-9a-f]+)') { '0x' + $Matches[1] } else { 'not found' }

        $adir = Join-Path $dir $arch
        New-Item -ItemType Directory -Path $adir | Out-Null
        # the test: the game's headers and decomp flags (tools/windows/build.ps1)
        $testObj = Join-Path $adir 'test.o'
        $gameFlags = @($archFlag, '-g', '-mno-ms-bitfields', '-std=gnu89', '-fno-toplevel-reorder',
                       '-fms-extensions', '-fno-builtin', '-fno-common', '-w', '-msse2', '-mfpmath=sse',
                       '-DVERSION_US', '-DLANG_US', '-DREFRESH_NTSC', '-DLEFTOVERDEBUG', '-DLEFTOVERSPECTRUM',
                       '-DBUGFIX_R0', '-DBYTEMATCH', '-DTARGET_N64', '-D_LANGUAGE_C',
                       '-I.', '-Iinclude', '-Iinclude/PR', '-Isrc', '-Isrc/game', '-Isrc/inflate', '-Isrc/libultra')
        & $gcc $gameFlags -c (Join-Path $PSScriptRoot 'test-texture-scratch.c') -o $testObj
        if ($LASTEXITCODE -ne 0) { throw "test-texture-scratch.c did not compile ($arch)." }

        # functions = what the objects call
        $called = New-Object 'System.Collections.Generic.HashSet[string]'
        foreach ($o in ($objs + @($testObj))) {
            $lines = @(& $objdump -d -r $o)
            for ($i = 0; $i -lt $lines.Count - 1; $i++) {
                if ($lines[$i] -match '\s(call|jmp)\s' -and $lines[$i + 1] -match '(?:IMAGE_REL_AMD64_REL32|IMAGE_REL_I386_REL32|DISP32)\s+(\S+)') {
                    [void]$called.Add(($Matches[1] -replace '^_', ''))
                }
            }
        }
        $exe = Join-Path $adir 'test-texture-scratch.exe'
        $common = @($archFlag, '-no-pie', '-mconsole')
        if ($arch -eq 'x86') { $common += '-Wl,--large-address-aware' }
        # The placeholder set grows until the link succeeds; the failing links'
        # errors are the data, so they must not stop the script.
        $stub = Join-Path $adir 'placeholders.c'
        $set = New-Object 'System.Collections.Generic.SortedSet[string]'
        $linked = $false
        $fn = @(); $data = @()
        for ($round = 0; $round -lt 16 -and -not $linked; $round++) {
            $fn = @($set | Where-Object { $called.Contains($_) })
            $data = @($set | Where-Object { -not $called.Contains($_) })
            $text = "/* placeholders for game symbols the objects reference */`n" +
                    "int printf(const char *, ...); int fflush(void *); void exit(int);`n" +
                    "static void ph_end(const char *n) { printf(`"FAIL placeholder %s called\n`", n); fflush(0); exit(9); }`n" +
                    (($fn | ForEach-Object { "void $_(void) { ph_end(`"$_`"); }" }) -join "`n") + "`n" +
                    (($data | ForEach-Object { "char $_[1 << 16] __attribute__((aligned(64)));" }) -join "`n") + "`n"
            [IO.File]::WriteAllText($stub, $text)
            $ErrorActionPreference = 'Continue'
            $log = & $gcc ($common + @('-w')) $testObj $stub @objs '-lkernel32' -o $exe 2>&1 | Out-String
            $rc = $LASTEXITCODE
            $ErrorActionPreference = 'Stop'
            if ($rc -eq 0) { $linked = $true; break }
            $flat = $log -replace '\s+', ' '
            $new = @([regex]::Matches($flat, "undefined reference to ``([^']+)'") | ForEach-Object { $_.Groups[1].Value })
            $before = $set.Count
            foreach ($n in $new) { [void]$set.Add($n) }
            if ($set.Count -eq $before) { Write-Output $log; throw "test-texture-scratch ($arch) did not link." }
        }
        if (-not $linked) { throw "test-texture-scratch ($arch) did not link." }
        Write-Output ("== {0} texture scratch: {1} function and {2} data placeholders; texInflateNonZlib frame {3} bytes" -f $arch, $fn.Count, $data.Count, $frameText)

        $o = Join-Path $adir 'run.out'
        $argList = @("`"$romFull`"")
        if ($Corpus) { $argList += 'corpus' }
        $run = Start-Process -FilePath $exe -ArgumentList $argList -NoNewWindow -PassThru `
                             -RedirectStandardOutput $o -RedirectStandardError "$o.err"
        $null = $run.Handle
        if (-not $run.WaitForExit(120000)) { $run.Kill(); $run.WaitForExit(); $rc = 'killed after 120 s' } else { $rc = $run.ExitCode }
        $txt = @(Get-Content -LiteralPath $o)
        $err = (Get-Content -LiteralPath "$o.err" -Raw)
        if ($err) { Write-Output ("  stderr: " + $err.Trim()) }
        if ($Corpus) {
            $txt | Where-Object { $_ -notmatch '^T ' } | ForEach-Object { Write-Output $_ }
            $line = @($txt | Where-Object { $_ -match '^corpus digest ' })
            $digests[$arch] = if ($line.Count -eq 1) { $line[0] } else { '' }
            if ($KeepTranscript) { Copy-Item -LiteralPath $o -Destination $KeepTranscript -Force }
        } else {
            $txt | Where-Object { $_ -notmatch '^digest ' } | ForEach-Object { Write-Output $_ }
            $line = @($txt | Where-Object { $_ -match '^digest ' })
            $digests[$arch] = if ($line.Count -eq 1) { $line[0] } else { '' }
        }
        $ok = ($rc -is [int] -and $rc -eq 0 -and $digests[$arch] -ne '')
        if (-not $ok) { $bad++ }
        $shown = if ($rc -is [int]) { "$rc" } else { $rc }
        Write-Output ("  {0}  {1}: exit {2}" -f $(if ($ok) { 'ok  ' } else { 'FAIL' }), $arch, $shown)
    }
    if ($archs.Count -eq 2) {
        $same = ($digests['x86'] -ne '' -and $digests['x86'] -eq $digests['x64'])
        if (-not $same) { $bad++ }
        Write-Output ("  {0}  x86 and x64 decode identical bytes and records ({1})" -f $(if ($same) { 'ok  ' } else { 'FAIL' }), $digests['x64'])
    }
} finally {
    $env:PATH = $priorPath
    Set-Location -LiteralPath $priorLocation
}
if ($bad) { throw "texture scratch test failed (kept at $dir)." }
$item = Get-Item -LiteralPath $dir -Force
if (($item.Attributes -band [IO.FileAttributes]::ReparsePoint) -eq 0 -and
    $item.FullName.StartsWith($base + '\', [StringComparison]::OrdinalIgnoreCase)) {
    Remove-Item -LiteralPath $dir -Recurse -Force
}
Write-Output ("texture scratch ({0}{1}): pass" -f $Architecture, $(if ($Corpus) { ', corpus' } else { '' }))
