<#
.SYNOPSIS
    Check the character seam through the game's fade (THE GAME'S FADE).
.DESCRIPTION
    Compiles src\native\sl_chr_asset.c (or -Source) with the flags
    tools\windows\build.ps1 gives src\native, the decomp class, and links it
    with tools\windows\test-chr-fade.c, which builds one synthetic guard (a
    body, a separate head, a carried gun and a worn hat) and walks it the way
    chrRenderProp does: opaque (PropType 7, the solid walk) and fading
    (PropType 8, flags 3, the alpha in the env colour's low byte) at 254, 128
    and 1. Under a world-asset set the fading walk must emit the same items as
    the opaque one - body, head, gun and hat - each record carrying the game's
    alpha, and withhold the game's lists for them; with no head item, with a
    head item alone and with a body item carrying its own head, the choice is
    the opaque one's; with no world-asset set (ORIGINAL, COMMUNITY HD) nothing
    is emitted or withheld at any alpha; the player's body keeps its fade.
    The composition rule (sl_chr_compose) is cut from
    src\gfx\sl_gfx_charskin.c rather than copied. Game symbols the seam
    references and the walks never reach get placeholders, found by a first
    link and resolved by a second (as test-asset-bridge.ps1 does).
    -Source names another copy of the seam - for example the previous
    revision's, written to a file - to show the test fails on it.

    -Test capacity runs tools\windows\test-chr-capacity.c instead (THE
    TABLES ARE THE SESSION'S, src\native\sl_chr_asset.c): the character seam
    and the view-model seam (src\native\sl_vm_asset.c, or -VmSource) linked
    together and walked through one session's campaign-sized population -
    every body wearing every head, a late own-head item, a carried prop per
    prop model file and a view model per weapon item - each of which must
    still be replaced, and nothing with no world-asset set.
    -Test lift runs tools\windows\test-chr-lift.c (THE STUCK ITEM'S LIFT,
    src\sl_chr_asset.h): a thrown mine stuck to a prop whose model an item
    stands in for, walked through the prop seam as the object render walks a
    parent and its child. The ray cast and the turn (sl_prop_lift,
    sl_prop_lift_turn, with the joint matrices and the helpers they call) are
    cut from src\gfx\sl_gfx_charskin.c, and the renderer's lift words, vertex
    transform and lit-normal matrix (lift_reset, lift_word, lift_normal_mtx,
    vtx_transform) from src\gfx\sl_gfx_dl.c, so the drawn contact point and
    the drawn rim of the mine's base are measured against the item's face
    through the code the game runs.
    Writes only build\chr-<test>-test\<arch>-<guid>, which it leaves in place.
    No game data is read and the game is not started.
#>
[CmdletBinding()]
param(
    [ValidateSet('x86', 'x64')][string]$Architecture = 'x64',
    [ValidateSet('fade', 'capacity', 'lift')][string]$Test = 'fade',
    [string]$Source,
    [string]$VmSource,
    [string]$Msys2Root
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
$archFlag = if ($Architecture -eq 'x64') { '-m64' } else { '-m32' }
$seam = if ($Source) { (Resolve-Path -LiteralPath $Source).ProviderPath } else { Join-Path $repo 'src\native\sl_chr_asset.c' }
$vmSeam = if ($VmSource) { (Resolve-Path -LiteralPath $VmSource).ProviderPath } else { Join-Path $repo 'src\native\sl_vm_asset.c' }

$base = [IO.Path]::GetFullPath((Join-Path $repo "build\chr-$Test-test"))
$dir = [IO.Path]::GetFullPath((Join-Path $base ("$Architecture-" + [guid]::NewGuid().ToString('N'))))
if (-not $dir.StartsWith($base + '\', [StringComparison]::OrdinalIgnoreCase)) { throw 'Scratch folder resolved outside the test root.' }
New-Item -ItemType Directory -Force -Path $dir | Out-Null

# The composition rule, cut from the renderer's source as it stands.
$skin = [IO.File]::ReadAllText((Join-Path $repo 'src\gfx\sl_gfx_charskin.c'))
$m = [regex]::Match($skin, '(?ms)^unsigned sl_chr_compose\(int wears_head, int body, int head\)\r?\n\{.*?^\}')
if (-not $m.Success) { throw 'sl_chr_compose not found in src\gfx\sl_gfx_charskin.c.' }
$compose = Join-Path $dir 'sl_chr_compose.c'
[IO.File]::WriteAllText($compose, "#include `"sl_chr_asset.h`"`n" + $m.Value + "`n", (New-Object Text.UTF8Encoding($false)))

# The seam writes its log through `extern void *stderr`; as in
# src\platform\sl_win32_rt.c, that must be a real FILE* holding the CRT's own.
$rt = Join-Path $dir 'stderr-rt.c'
[IO.File]::WriteAllText($rt, "#include <stdio.h>`nstatic FILE *crt_stderr(void) { return stderr; }`n#undef stderr`n" +
    "FILE *stderr;`nvoid sl_test_bind_stderr(void) { stderr = crt_stderr(); }`n", (New-Object Text.UTF8Encoding($false)))

# src\native's flags (build.ps1: $CFLAGS + $DEFS + $INC), from the repository root
$cflags = @($archFlag, '-g', '-mno-ms-bitfields', '-std=gnu89', '-fno-toplevel-reorder', '-fms-extensions',
            '-fno-builtin', '-fno-common', '-w', '-msse2', '-mfpmath=sse')
$defs = @('-DVERSION_US', '-DLANG_US', '-DREFRESH_NTSC', '-DLEFTOVERDEBUG', '-DLEFTOVERSPECTRUM',
          '-DBUGFIX_R0', '-DBYTEMATCH', '-DTARGET_N64', '-D_LANGUAGE_C')
$inc = @('-I.', '-Iinclude', '-Iinclude/PR', '-Isrc', '-Isrc/game', '-Isrc/inflate', '-Isrc/libultra')
$priorPath = $env:PATH
$code = 1
Push-Location $repo
try {
    $env:PATH = "$mingwBin;$priorPath"
    $seamO = Join-Path $dir 'sl_chr_asset.o'
    $testO = Join-Path $dir "test-chr-$Test.o"
    $compO = Join-Path $dir 'sl_chr_compose.o'
    & $gcc ($cflags + $defs + $inc + @('-c', $seam, '-o', $seamO))
    if ($LASTEXITCODE -ne 0) { throw "The seam did not compile ($Architecture)." }
    & $gcc ($cflags + $defs + $inc + @('-c', (Join-Path $PSScriptRoot "test-chr-$Test.c"), '-o', $testO))
    if ($LASTEXITCODE -ne 0) { throw "test-chr-$Test.c did not compile ($Architecture)." }
    $extra = @()
    if ($Test -eq 'lift') {
        # THE STUCK ITEM'S LIFT: the ray cast and the renderer's lift, cut from
        # the sources as they stand
        $cut = {
            param([string]$text, [string]$pattern, [string]$what)
            $mm = [regex]::Match($text, $pattern)
            if (-not $mm.Success) { throw "$what not found." }
            $mm.Value
        }
        $liftC = Join-Path $dir 'lift_cut.c'
        $body = @(
            '#include <math.h>', '#include <string.h>', '#include "sl_chr_asset.h"',
            '#include "gfx/sl_gfx_worldasset.h"',
            (& $cut $skin '(?m)^#define SL_CHR_TINY[^\r\n]*' 'SL_CHR_TINY'),
            (& $cut $skin '(?ms)^static float len3\(const float v\[3\]\)\r?\n\{.*?^\}' 'len3'),
            (& $cut $skin '(?ms)^static void mat_mul\(const float a\[16\], const float b\[16\], float o\[16\]\)\r?\n\{.*?^\}' 'mat_mul'),
            (& $cut $skin '(?ms)^static int aff_inverse\(const float m\[16\], float o\[16\]\)\r?\n\{.*?^\}' 'aff_inverse'),
            (& $cut $skin '(?ms)^void sl_chr_joint_matrices\(.*?^\}' 'sl_chr_joint_matrices'),
            (& $cut $skin '(?ms)^static int lift_face\(.*?^\}' 'lift_face'),
            (& $cut $skin '(?ms)^static int lift_face_normal\(.*?^\}' 'lift_face_normal'),
            (& $cut $skin '(?ms)^int sl_prop_lift\(.*?^\}' 'sl_prop_lift'),
            (& $cut $skin '(?ms)^int sl_prop_lift_turn\(.*?^\}' 'sl_prop_lift_turn')) -join "`n"
        [IO.File]::WriteAllText($liftC, $body + "`n", (New-Object Text.UTF8Encoding($false)))
        $dl = [IO.File]::ReadAllText((Join-Path $repo 'src\gfx\sl_gfx_dl.c'))
        $dlC = Join-Path $dir 'dl_cut.c'
        $body = @(
            '#include <math.h>', '#include <string.h>', '#include "sl_chr_asset.h"',
            (& $cut $dl '(?m)^struct vtx \{[^\r\n]*\};' 'struct vtx'),
            '#define MTX_STACK_MAX 4',
            'static struct vtx g_vbuf[32]; static float g_veye[32][3]; static float g_vdepth[32];',
            'static float g_mv[MTX_STACK_MAX][16]; static int g_mv_sp; static float g_proj[16];',
            (& $cut $dl ('(?ms)^/\* THE STUCK ITEM' + "'" + 'S LIFT \(src/sl_chr_asset\.h\): an eye-space.*?^static void vtx_transform\(unsigned slot\)\r?\n\{.*?^\}') 'the lift and vtx_transform'),
            '/* the test''s handles on the renderer''s statics */',
            'void dl_lift_reset(void) { lift_reset(); }',
            'void dl_lift_word(unsigned k, unsigned bits) { lift_word(k, bits); }',
            'int dl_lift_on(void) { return g_lift_on; }',
            'int dl_lift_turned(void) { return g_lift_on && g_lift_rot_on; }',
            'const float *dl_lift_normal_mtx(const float *m, float out[16]) { return lift_normal_mtx(m, out); }',
            'void dl_vertex(const float mv[16], const float proj[16], short x, short y, short z, float eye[3])',
            '{ int j; memcpy(g_mv[0], mv, sizeof g_mv[0]); g_mv_sp = 0; memcpy(g_proj, proj, sizeof g_proj);',
            '  g_vbuf[0].x = x; g_vbuf[0].y = y; g_vbuf[0].z = z; vtx_transform(0);',
            '  for (j = 0; j < 3; j++) eye[j] = g_veye[0][j]; }') -join "`n"
        [IO.File]::WriteAllText($dlC, $body + "`n", (New-Object Text.UTF8Encoding($false)))
        $liftO = Join-Path $dir 'lift_cut.o'
        $dlO = Join-Path $dir 'dl_cut.o'
        & $gcc @($archFlag, '-O2', '-msse2', '-mfpmath=sse', '-Isrc', '-c', $liftC, '-o', $liftO)
        if ($LASTEXITCODE -ne 0) { throw "lift_cut.c did not compile ($Architecture)." }
        & $gcc @($archFlag, '-O2', '-msse2', '-mfpmath=sse', '-Isrc', '-c', $dlC, '-o', $dlO)
        if ($LASTEXITCODE -ne 0) { throw "dl_cut.c did not compile ($Architecture)." }
        $extra = @($liftO, $dlO)
    }
    if ($Test -eq 'capacity') {
        $vmO = Join-Path $dir 'sl_vm_asset.o'
        & $gcc ($cflags + $defs + $inc + @('-c', $vmSeam, '-o', $vmO))
        if ($LASTEXITCODE -ne 0) { throw "The view-model seam did not compile ($Architecture)." }
        $extra = @($vmO)
    }
    & $gcc ($cflags + @('-Isrc', '-c', $compose, '-o', $compO))
    if ($LASTEXITCODE -ne 0) { throw "sl_chr_compose did not compile ($Architecture)." }
    $rtO = Join-Path $dir 'stderr-rt.o'
    & $gcc @($archFlag, '-c', $rt, '-o', $rtO)
    if ($LASTEXITCODE -ne 0) { throw "stderr-rt.c did not compile ($Architecture)." }
    $exe = Join-Path $dir "test-chr-$Test.exe"
    $link = @($archFlag, '-no-pie', '-mconsole', $testO, $seamO) + $extra + @($compO, $rtO)
    $ErrorActionPreference = 'Continue'          # the first link is expected to fail
    $first = (& $gcc @link -o $exe 2>&1 | ForEach-Object { "$_" }) -join "`n"   # no console wrapping
    $ErrorActionPreference = 'Stop'
    $names = @([regex]::Matches($first, "undefined reference to ``([^']+)'") | ForEach-Object { $_.Groups[1].Value } |
               Where-Object { $_ -notmatch '^__' } | Sort-Object -Unique)
    $stub = Join-Path $dir 'placeholders.c'
    [IO.File]::WriteAllText($stub, "/* game symbols the seam references; the walks reach none of them */`n" +
        (($names | ForEach-Object { "char $_[64];" }) -join "`n") + "`n")
    $what = if ($Test -eq 'capacity') { "seam $seam; view-model seam $vmSeam" } else { "seam $seam" }
    Write-Output "== $Architecture chr ${Test}: $($names.Count) referenced game symbol(s) given placeholders; $what"
    & $gcc ($link + @('-x', 'c', $stub, '-o', $exe))
    if ($LASTEXITCODE -ne 0) { throw "test-chr-$Test ($Architecture) did not link." }
    & $exe
    $code = $LASTEXITCODE
} finally {
    Pop-Location
    $env:PATH = $priorPath
}
if ($code -ne 0) { Write-Output "chr $Test ($Architecture): FAIL (exit $code, kept at $dir)"; exit 1 }
Write-Output "chr $Test ($Architecture): pass ($dir)"
exit 0
