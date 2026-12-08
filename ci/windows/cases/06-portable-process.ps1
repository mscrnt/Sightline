$ErrorActionPreference = 'Stop'
& powershell.exe -NoProfile -ExecutionPolicy Bypass -File 'tools/windows/test-portable-process.ps1' -Rom 'baserom.u.z64' -Architecture x64
if ($LASTEXITCODE -ne 0) { throw "Portable process test failed: $LASTEXITCODE" }
