<#
.SYNOPSIS
    Check that frontRenderCharacterPortrait writes its 16 vertices inside the
    256 bytes dynAllocateVertices reserves, at the 16-byte gbi Vtx stride the
    G_VTX command and the native display-list walker use, on the game's own
    compiled objects, with the arena above and below 4 GB.

.DESCRIPTION
    Links build\win64's (x64) or build\win32's (x86) src_game_front.o and
    src_game_dyn.o - build them with tools/windows/build.ps1 first - with
    tools/windows/test-portrait-vertex.c (built here with the game's headers
    and decomp flags). See test-portrait-vertex.c for the checks.

    The objects reference the rest of the game. Every symbol the link reports
    undefined is given a placeholder: a function that returns its first
    argument when the objects CALL it (found from their call relocations), and
    zeroed storage otherwise. microcode_constructor, guOrtho, guRotate and
    texSelect are NOT placeholders - the test defines them.

    x64 runs the same executable with the arena at 0x240000000 (above 4 GB)
    and at 0x30000000, and requires the 256 bytes the walker would copy to be
    identical in both. x86 runs at 0x30000000. Each run has a 60 s watchdog.

    -ObjectDir takes src_game_front.o and src_game_dyn.o from another
    directory (a build of other sources, such as a pre-change front.c). The
    scratch folder is removed after a pass and kept after a failure. No game
    data is read or written and the game is not started.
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
$names = @('src_game_front.o', 'src_game_dyn.o')
$objs = @($names | ForEach-Object { Join-Path $out $_ })
foreach ($o in $objs) {
    if (-not (Test-Path -LiteralPath $o)) { throw "No $o. Build the game with tools/windows/build.ps1 -Architecture $Architecture first." }
}

$base = [IO.Path]::GetFullPath((Join-Path $repo 'build\portrait-vertex-test'))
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

    # the test: the game's headers and decomp flags (tools/windows/build.ps1)
    $testObj = Join-Path $dir 'test.o'
    $gameFlags = @($archFlag, '-g', '-mno-ms-bitfields', '-std=gnu89', '-fno-toplevel-reorder',
                   '-fms-extensions', '-fno-builtin', '-fno-common', '-w', '-msse2', '-mfpmath=sse',
                   '-DVERSION_US', '-DLANG_US', '-DREFRESH_NTSC', '-DLEFTOVERDEBUG', '-DLEFTOVERSPECTRUM',
                   '-DBUGFIX_R0', '-DBYTEMATCH', '-DTARGET_N64', '-D_LANGUAGE_C',
                   '-I.', '-Iinclude', '-Iinclude/PR', '-Isrc', '-Isrc/game', '-Isrc/inflate', '-Isrc/libultra')
    & $gcc $gameFlags -c (Join-Path $PSScriptRoot 'test-portrait-vertex.c') -o $testObj
    if ($LASTEXITCODE -ne 0) { throw 'test-portrait-vertex.c did not compile.' }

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
    $exe = Join-Path $dir 'test-portrait-vertex.exe'
    $common = @($archFlag, '-no-pie', '-mconsole')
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
        $log = & $gcc ($common + @('-w')) $testObj $stub @objs '-lkernel32' -o $exe 2>&1 | Out-String
        $rc = $LASTEXITCODE
        $ErrorActionPreference = 'Stop'
        if ($rc -eq 0) { $linked = $true; break }
        $flat = $log -replace '\s+', ' '
        $new = @([regex]::Matches($flat, "undefined reference to ``([^']+)'") | ForEach-Object { $_.Groups[1].Value })
        $before = $set.Count
        foreach ($n in $new) { [void]$set.Add($n) }
        if ($set.Count -eq $before) { Write-Output $log; throw "test-portrait-vertex ($Architecture) did not link." }
    }
    if (-not $linked) { throw "test-portrait-vertex ($Architecture) did not link." }
    Write-Output "== $Architecture portrait vertex: $($fn.Count) function and $($data.Count) data placeholders"

    $arms = if ($Architecture -eq 'x64') { @('240000000', '30000000') } else { @('30000000') }
    $bad = 0
    $bytes = @{}
    foreach ($a in $arms) {
        $o = Join-Path $dir "arena-$a.out"
        $run = Start-Process -FilePath $exe -ArgumentList $a -NoNewWindow -PassThru `
                             -RedirectStandardOutput $o -RedirectStandardError "$o.err"
        $null = $run.Handle
        if (-not $run.WaitForExit(60000)) {
            $run.Kill(); $run.WaitForExit()
            $rc = 'killed after 60 s'
        } else { $rc = $run.ExitCode }
        Write-Output "-- arena 0x$a"
        $txt = @(Get-Content -LiteralPath $o)
        $txt | Where-Object { $_ -notmatch '^vtxbytes ' } | ForEach-Object { Write-Output $_ }
        $vb = @($txt | Where-Object { $_ -match '^vtxbytes ' })
        $bytes[$a] = if ($vb.Count -eq 1) { $vb[0] } else { '' }
        $err = (Get-Content -LiteralPath "$o.err" -Raw)
        if ($err) { Write-Output ("  stderr: " + $err.Trim()) }
        $ok = ($rc -is [int] -and $rc -eq 0)
        if (-not $ok) { $bad++ }
        $shown = if ($rc -is [int]) { '0x{0:X8}' -f $rc } else { $rc }
        Write-Output ("  {0}  arena 0x{1}: exit {2}" -f $(if ($ok) { 'ok  ' } else { 'FAIL' }), $a, $shown)
    }
    if ($Architecture -eq 'x64') {
        $same = ($bytes['240000000'] -ne '' -and $bytes['240000000'] -eq $bytes['30000000'])
        if (-not $same) { $bad++ }
        Write-Output ("  {0}  walker bytes identical above and below 4 GB" -f $(if ($same) { 'ok  ' } else { 'FAIL' }))
    }
    $code = if ($bad) { 1 } else { 0 }
} finally {
    $env:PATH = $priorPath
    Set-Location -LiteralPath $priorLocation
}
if ($code -ne 0) { throw "portrait vertex test failed ($Architecture, kept at $dir)." }
$item = Get-Item -LiteralPath $dir -Force
if (($item.Attributes -band [IO.FileAttributes]::ReparsePoint) -eq 0 -and
    $item.FullName.StartsWith($base + '\', [StringComparison]::OrdinalIgnoreCase)) {
    Remove-Item -LiteralPath $dir -Recurse -Force
}
Write-Output "portrait vertex ($Architecture): pass"
