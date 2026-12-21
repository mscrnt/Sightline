# Exercise the game's setup reuse scan against a decoded Win64 record sequence.
[CmdletBinding()]
param()

$ErrorActionPreference = 'Stop'
$repo = [IO.Path]::GetFullPath((Join-Path $PSScriptRoot '..\..'))
$gcc = (Get-Command 'x86_64-w64-mingw32-gcc.exe' -ErrorAction SilentlyContinue).Source
if (-not $gcc) {
    foreach ($root in @('C:\ProgramData\mingw64', 'C:\msys64', 'C:\msys32')) {
        $candidate = Join-Path $root 'mingw64\bin\x86_64-w64-mingw32-gcc.exe'
        if (Test-Path -LiteralPath $candidate -PathType Leaf) {
            $gcc = $candidate
            break
        }
    }
}
if (-not $gcc) { throw 'x86-64 MinGW compiler is required.' }
$out = Join-Path $repo 'build\win64\test-setup-reuse.exe'
New-Item -ItemType Directory -Force -Path (Split-Path -Parent $out) | Out-Null
Push-Location $repo
try {
    $argsList = @(
        '-w', '-m64', '-O2', '-ffunction-sections', '-fdata-sections',
        '-fno-asynchronous-unwind-tables', '-fno-unwind-tables',
        '-I.', '-Iinclude', '-Iinclude/PR', '-Isrc', '-Isrc/game',
        '-Isrc/native', '-Isrc/inflate', '-Isrc/libultra',
        '-DVERSION_US', '-DLANG_US', '-DREFRESH_NTSC', '-DLEFTOVERDEBUG',
        '-DLEFTOVERSPECTRUM', '-DBUGFIX_R0', '-DBYTEMATCH', '-DTARGET_N64',
        '-D_LANGUAGE_C',
        'tools/windows/test-setup-reuse.c',
        'src/game/loadobjectmodel.c', 'src/native/sl_setup_prop_sequence.c',
        '-Wl,--gc-sections', '-o', $out
    )
    & $gcc @argsList
    if ($LASTEXITCODE -ne 0) { throw "setup reuse test compile failed ($LASTEXITCODE)." }
    & $out
    if ($LASTEXITCODE -ne 0) { throw "setup reuse test failed ($LASTEXITCODE)." }
} finally {
    Pop-Location
}
