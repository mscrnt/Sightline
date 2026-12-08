$ErrorActionPreference = 'Stop'
foreach ($arch in @('x86', 'x64')) {
    & powershell.exe -NoProfile -ExecutionPolicy Bypass -File 'tools/windows/test-launcher-options.ps1' -Architecture $arch
    if ($LASTEXITCODE -ne 0) { throw "Launcher options $arch failed: $LASTEXITCODE" }
}
