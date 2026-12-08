$ErrorActionPreference = 'Stop'
foreach ($arch in @('x86', 'x64')) {
    foreach ($test in @('fade', 'capacity', 'lift')) {
        & powershell.exe -NoProfile -ExecutionPolicy Bypass -File 'tools/windows/test-chr-fade.ps1' -Architecture $arch -Test $test
        if ($LASTEXITCODE -ne 0) { throw "Character asset $test $arch failed: $LASTEXITCODE" }
    }
}
