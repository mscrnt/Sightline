$ErrorActionPreference = 'Stop'
& powershell.exe -NoProfile -ExecutionPolicy Bypass -File 'tools/windows/test-asset-override-isolation.ps1' -Rom 'baserom.u.z64' -Architecture x64
if ($LASTEXITCODE -ne 0) { throw "Asset override isolation test failed: $LASTEXITCODE" }
