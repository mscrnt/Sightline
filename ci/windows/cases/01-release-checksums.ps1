$ErrorActionPreference = 'Stop'
& powershell.exe -NoProfile -ExecutionPolicy Bypass -File 'tools/windows/test-release-checksums.ps1'
if ($LASTEXITCODE -ne 0) { throw "Release checksum test failed: $LASTEXITCODE" }
