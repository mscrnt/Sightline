$ErrorActionPreference = 'Stop'
$python = '.venv\Scripts\python.exe'
foreach ($arch in @('x86', 'x64')) {
    $gcc = if ($arch -eq 'x64') { 'C:\msys64\mingw64\bin\gcc.exe' } else { 'C:\msys64\mingw32\bin\gcc.exe' }
    $work = Join-Path 'build\diag' ('cheat-mission-ci-' + $arch + '-' + [guid]::NewGuid().ToString('N'))
    & $python -I -B 'tools\windows\cheatmenutest.py' $work --gcc $gcc
    if ($LASTEXITCODE -ne 0) { throw "Cheat mission select $arch failed: $LASTEXITCODE" }
}
