<#
.SYNOPSIS
    Check the model wire reader on both Windows architectures and all USA ROM models.
.DESCRIPTION
    The ROM census decompresses each model in memory and writes no game data.
    It checks the node graph, switches and vertex spans; it does not run the
    display-list writer. The writer's per-packet bound is checked separately,
    on both architectures, by test-texgdl-bound.c: the real texLoadFromGdl
    (src/game/tex.c) driven with a maximal synthetic texture packet must stay
    within the 47 records that sub_GAME_7F0762E0 (objecthandler_2.c) relies
    on when it reserves 64 native Gfx records per source packet.
#>
[CmdletBinding()]
param(
    [string]$RomPath = 'baserom.u.z64',
    [string]$Msys2Root = 'C:\msys64'
)

$ErrorActionPreference = 'Stop'
$repo = (Resolve-Path (Join-Path $PSScriptRoot '..\..')).Path
$originalPath = $env:PATH

function Invoke-Checked([string]$Executable, [string[]]$Arguments) {
    & $Executable @Arguments
    if ($LASTEXITCODE -ne 0) {
        throw "$Executable failed with exit $LASTEXITCODE"
    }
}

try {
    Push-Location $repo
    foreach ($arch in @('x86', 'x64')) {
        $bin = Join-Path $Msys2Root $(if ($arch -eq 'x86') {
            'mingw32\bin'
        } else {
            'mingw64\bin'
        })
        $compiler = Join-Path $bin $(if ($arch -eq 'x86') {
            'i686-w64-mingw32-gcc.exe'
        } else {
            'x86_64-w64-mingw32-gcc.exe'
        })
        if (-not (Test-Path -LiteralPath $compiler -PathType Leaf)) {
            throw "Missing compiler: $compiler"
        }
        $env:PATH = "$bin;$originalPath"
        $output = Join-Path $repo $(if ($arch -eq 'x86') {
            'build\win32'
        } else {
            'build\win64'
        })
        New-Item -ItemType Directory -Force -Path $output | Out-Null
        $exe = Join-Path $output 'test-model-wire.exe'
        Invoke-Checked $compiler @('-O2', '-std=gnu89', '-Wall', '-Wextra',
            '-Werror', 'tools/windows/test-model-wire.c',
            'src/native/sl_model_wire.c', '-o', $exe)
        Invoke-Checked $exe @()

        $graphExe = Join-Path $output 'test-model-native-graph.exe'
        Invoke-Checked $compiler @('-O2', '-std=gnu89', '-fno-builtin', '-w',
            '-DVERSION_US', '-DLANG_US', '-DREFRESH_NTSC',
            '-DLEFTOVERDEBUG', '-D_LANGUAGE_C', '-I.', '-Iinclude',
            '-Iinclude/PR', '-Isrc', '-Isrc/game', '-Isrc/native',
            'tools/windows/test-model-native-graph.c',
            'src/native/sl_model_decode_graph.c',
            'src/native/sl_model_wire.c', '-o', $graphExe)
        Invoke-Checked $graphExe @()

        $fileExe = Join-Path $output 'test-model-native-file.exe'
        Invoke-Checked $compiler @('-O2', '-std=gnu89', '-fno-builtin', '-w',
            '-DVERSION_US', '-DLANG_US', '-DREFRESH_NTSC',
            '-DLEFTOVERDEBUG', '-D_LANGUAGE_C', '-I.', '-Iinclude',
            '-Iinclude/PR', '-Isrc', '-Isrc/game', '-Isrc/native',
            'tools/windows/test-model-native-file.c',
            'src/native/sl_model_decode_file.c',
            'src/native/sl_model_runtime.c',
            'src/native/sl_model_decode_graph.c',
            'src/native/sl_model_wire.c', '-o', $fileExe)
        Invoke-Checked $fileExe @()

        $boundExe = Join-Path $output 'test-texgdl-bound.exe'
        Invoke-Checked $compiler @('-O1', '-std=gnu89', '-mno-ms-bitfields',
            '-fms-extensions', '-fno-builtin', '-fno-common',
            '-fno-strict-aliasing', '-w', '-DVERSION_US', '-DLANG_US',
            '-DREFRESH_NTSC', '-DLEFTOVERDEBUG', '-DLEFTOVERSPECTRUM',
            '-DBUGFIX_R0', '-DBYTEMATCH', '-DTARGET_N64', '-D_LANGUAGE_C',
            '-I.', '-Iinclude', '-Iinclude/PR', '-Isrc', '-Isrc/game',
            '-Isrc/inflate', '-Isrc/libultra',
            'tools/windows/test-texgdl-bound.c', '-o', $boundExe)
        Invoke-Checked $boundExe @('check')

        if ($arch -eq 'x64') {
            $dll = Join-Path $output 'sl_model_wire_test.dll'
            Invoke-Checked $compiler @('-shared', '-O2', '-std=gnu89', '-Wall',
                '-Wextra', '-Werror', 'src/native/sl_model_wire.c', '-o', $dll)
            $graphDll = Join-Path $output 'sl_model_native_graph_test.dll'
            Invoke-Checked $compiler @('-shared', '-O2', '-std=gnu89',
                '-fno-builtin', '-w', '-DVERSION_US', '-DLANG_US',
                '-DREFRESH_NTSC', '-DLEFTOVERDEBUG', '-D_LANGUAGE_C',
                '-I.', '-Iinclude', '-Iinclude/PR', '-Isrc', '-Isrc/game',
                '-Isrc/native', 'src/native/sl_model_decode_graph.c',
                'src/native/sl_model_wire.c', '-o', $graphDll)
            $fileDll = Join-Path $output 'sl_model_native_file_test.dll'
            Invoke-Checked $compiler @('-shared', '-O2', '-std=gnu89',
                '-fno-builtin', '-w', '-DVERSION_US', '-DLANG_US',
                '-DREFRESH_NTSC', '-DLEFTOVERDEBUG', '-D_LANGUAGE_C',
                '-I.', '-Iinclude', '-Iinclude/PR', '-Isrc', '-Isrc/game',
                '-Isrc/native', 'src/native/sl_model_decode_file.c',
                'src/native/sl_model_decode_graph.c',
                'src/native/sl_model_wire.c', '-o', $fileDll)
            $python = (Get-Command python -ErrorAction Stop).Source
            Invoke-Checked $python @('tools/windows/test-model-wire-rom.py',
                $RomPath, $dll, $graphDll, $fileDll)
        }
    }
} finally {
    $env:PATH = $originalPath
    Pop-Location
}
