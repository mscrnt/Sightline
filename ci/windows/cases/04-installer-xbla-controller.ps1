$ErrorActionPreference = 'Stop'
& powershell.exe -NoProfile -ExecutionPolicy Bypass -File 'tools/windows/test-installer-xbla-run.ps1'
if ($LASTEXITCODE -ne 0) { throw "Installer XBLA controller test failed: $LASTEXITCODE" }
