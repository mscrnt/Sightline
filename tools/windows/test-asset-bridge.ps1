<#
.SYNOPSIS
    Check the character / rigid-prop / view-model asset bridge on the game's
    own compiled objects.

.DESCRIPTION
    Takes build\win64 (x64) or build\win32 (x86)'s src_native_sl_chr_asset.o
    and src_native_sl_vm_asset.o - build them with tools/windows/build.ps1
    first - and copies them to a scratch folder, where objcopy renames and
    makes global ONLY their static rings (g_ring -> sl_test_chr_ring /
    sl_test_vm_ring) so the test can name them. Nothing else in the objects
    changes: the bridge writer and both validators run as the game compiled
    them.

    The objects reference the rest of the game; the test calls none of it, so
    every symbol the link reports undefined is given a placeholder, found by a
    first link and resolved by a second. tools/windows/test-asset-bridge.c then
    emits a record through sl_asset_bridge_emit, reads the display-list slot as
    the Win64 renderer reads a native command, and checks the operand against
    the ring address and the seam's own validator. It is linked -no-pie like
    the game, so on x64 the rings sit above 4 GB, as they do in the game.

    The scratch folder is removed after a pass and kept after a failure. No
    game data is read or written and the game is not started.
#>
[CmdletBinding()]
param(
    [string]$Msys2Root,
    [ValidateSet('x86', 'x64')][string]$Architecture = 'x64',
    # where the two objects are; build\win64 or build\win32 by default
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
$objcopy = Join-Path $mingwBin 'objcopy.exe'
$archFlag = if ($Architecture -eq 'x64') { '-m64' } else { '-m32' }
# i686 C symbols carry a leading underscore in the object files
$us = if ($Architecture -eq 'x64') { '' } else { '_' }
$out = if ($ObjectDir) { $ObjectDir } else { Join-Path $repo ('build\' + $(if ($Architecture -eq 'x64') { 'win64' } else { 'win32' })) }
$objs = @('src_native_sl_chr_asset.o', 'src_native_sl_vm_asset.o') | ForEach-Object { Join-Path $out $_ }
foreach ($o in $objs) {
    if (-not (Test-Path -LiteralPath $o)) { throw "No $o. Build the game with tools/windows/build.ps1 -Architecture $Architecture first." }
}

$base = [IO.Path]::GetFullPath((Join-Path $repo 'build\asset-bridge-test'))
New-Item -ItemType Directory -Force -Path $base | Out-Null
$dir = [IO.Path]::GetFullPath((Join-Path $base ("$Architecture-" + [guid]::NewGuid().ToString('N'))))
if (-not $dir.StartsWith($base + '\', [StringComparison]::OrdinalIgnoreCase)) { throw 'Scratch folder resolved outside the test root.' }
New-Item -ItemType Directory -Path $dir | Out-Null

$priorPath = $env:PATH
$code = 1
try {
    $env:PATH = "$mingwBin;$priorPath"
    $chr = Join-Path $dir 'chr.o'
    $vm = Join-Path $dir 'vm.o'
    & $objcopy "--redefine-sym=${us}g_ring=${us}sl_test_chr_ring" "--globalize-symbol=${us}sl_test_chr_ring" $objs[0] $chr
    if ($LASTEXITCODE -ne 0) { throw 'objcopy (chr) failed.' }
    & $objcopy "--redefine-sym=${us}g_ring=${us}sl_test_vm_ring" "--globalize-symbol=${us}sl_test_vm_ring" $objs[1] $vm
    if ($LASTEXITCODE -ne 0) { throw 'objcopy (vm) failed.' }

    $test = Join-Path $PSScriptRoot 'test-asset-bridge.c'
    $exe = Join-Path $dir 'test-asset-bridge.exe'
    $common = @($archFlag, '-std=c11', '-O2', '-Wall', '-Wextra', '-Werror', '-no-pie', '-mconsole')
    # first link: which of the game's symbols do these objects reference?
    # (this link is expected to fail; its errors are the data, so they must
    # not stop the script under Windows PowerShell 5.1's stderr handling)
    $ErrorActionPreference = 'Continue'
    # each record as its own text: Out-String on the error records wraps them
    # at the console width, which splits a long reference across two lines
    $first = (& $gcc @common $test $chr $vm -o $exe 2>&1 | ForEach-Object { "$_" }) -join "`n"
    $ErrorActionPreference = 'Stop'
    $names = @([regex]::Matches($first, "undefined reference to ``([^']+)'") | ForEach-Object { $_.Groups[1].Value } | Sort-Object -Unique)
    $stub = Join-Path $dir 'placeholders.c'
    $text = "/* placeholders for game symbols the two objects reference; the test calls none of them */`n" +
            (($names | ForEach-Object { "char $_[64];" }) -join "`n") + "`n"
    [IO.File]::WriteAllText($stub, $text)
    Write-Output "== $Architecture asset bridge: $($names.Count) referenced game symbols given placeholders"
    & $gcc ($common + @('-w')) $test $stub $chr $vm -o $exe
    if ($LASTEXITCODE -ne 0) { throw "test-asset-bridge ($Architecture) did not link." }
    & $exe
    $code = $LASTEXITCODE
} finally {
    $env:PATH = $priorPath
}
if ($code -ne 0) { throw "Asset bridge test failed ($Architecture, exit $code, kept at $dir)." }
$item = Get-Item -LiteralPath $dir -Force
if (($item.Attributes -band [IO.FileAttributes]::ReparsePoint) -eq 0 -and
    $item.FullName.StartsWith($base + '\', [StringComparison]::OrdinalIgnoreCase)) {
    Remove-Item -LiteralPath $dir -Recurse -Force
}
Write-Output "asset bridge ($Architecture): pass"
