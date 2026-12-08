<#
.SYNOPSIS
    Check the Win64 setup-file readers without launching the game.
.DESCRIPTION
    Builds each synthetic check as PE32 and PE32+, then checks the Win64
    readers against the compatible USA game file entirely in memory. No
    extracted game data is written to disk.
#>
[CmdletBinding()]
param(
    [string]$RomPath = 'baserom.u.z64',
    [string]$Msys2Root = 'C:\msys64'
)

$ErrorActionPreference = 'Stop'
$repo = (Resolve-Path (Join-Path $PSScriptRoot '..\..')).Path
$originalPath = $env:PATH
$sources = @(
    'src/native/sl_setup_wire.c',
    'src/native/sl_setup_decode_paths.c',
    'src/native/sl_setup_decode_refs.c',
    'src/native/sl_setup_decode_pads.c',
    'src/native/sl_setup_decode_intro.c',
    'src/native/sl_setup_decode_objects.c'
    'src/native/sl_setup_prop_sequence.c'
    'src/native/sl_setup_decode_stage.c'
)
$checks = @(
    'test-setup-wire',
    'test-setup-decode-paths',
    'test-setup-decode-refs',
    'test-setup-decode-pads',
    'test-setup-decode-intro',
    'test-setup-decode-objects'
    'test-setup-prop-sequence'
)

function Invoke-Checked([string]$Executable, [string[]]$Arguments) {
    & $Executable @Arguments
    if ($LASTEXITCODE -ne 0) {
        throw "$Executable failed with exit $LASTEXITCODE"
    }
}

try {
    Push-Location $repo
    foreach ($arch in @('x86', 'x64')) {
        $bin = Join-Path $Msys2Root $(if ($arch -eq 'x86') { 'mingw32\bin' } else { 'mingw64\bin' })
        $compiler = Join-Path $bin $(if ($arch -eq 'x86') { 'i686-w64-mingw32-gcc.exe' } else { 'x86_64-w64-mingw32-gcc.exe' })
        if (-not (Test-Path -LiteralPath $compiler -PathType Leaf)) {
            throw "Missing compiler: $compiler"
        }
        $env:PATH = "$bin;$originalPath"
        $output = Join-Path $repo $(if ($arch -eq 'x86') { 'build\win32' } else { 'build\win64' })
        New-Item -ItemType Directory -Force -Path $output | Out-Null
        foreach ($name in $checks) {
            $exe = Join-Path $output "$name.exe"
            Invoke-Checked $compiler (@('-O2', '-std=gnu89', '-Wall', '-Wextra', '-Werror',
                "tools/windows/$name.c") + $sources + @('-o', $exe))
            Invoke-Checked $exe @()
        }
        if ($arch -eq 'x64') {
            $dll = Join-Path $output 'sl_setup_wire_test.dll'
            Invoke-Checked $compiler (@('-shared', '-O2', '-std=gnu89', '-Wall',
                '-Wextra', '-Werror') + $sources + @('-o', $dll))
            $python = (Get-Command python -ErrorAction Stop).Source
            Invoke-Checked $python @('tools/windows/test-setup-wire-rom.py',
                '--rom', $RomPath, '--dll', $dll)
        }
    }
} finally {
    $env:PATH = $originalPath
    Pop-Location
}
