@echo off
rem Inno Setup calls this for its temporary setup and uninstaller images.
rem sign-release-local.ps1 refuses files outside this checkout's build folder.
if "%SL_SIGN_TENANT_ID%"=="" exit /b 1
if "%SL_SIGN_PUBLISHER%"=="" exit /b 1
if "%SL_SIGN_EKU%"=="" exit /b 1
powershell.exe -NoProfile -ExecutionPolicy Bypass -File "%~dp0sign-release-local.ps1" -Path "%~1" -TenantId "%SL_SIGN_TENANT_ID%" -ExpectedPublisherSubject "%SL_SIGN_PUBLISHER%" -ExpectedProfileEkuOid "%SL_SIGN_EKU%"
exit /b %ERRORLEVEL%
