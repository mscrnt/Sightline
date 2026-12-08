@echo off
rem Prepare player-supplied XBLA artwork beside this portable launcher.
setlocal
cd /d "%~dp0"
if not exist "%~dp0tools\xbla\tools\windows\prepare-xbla.ps1" (
    echo Prepare-XBLA: the converter is missing. Extract the whole ZIP.
    pause
    exit /b 1
)
"%SystemRoot%\System32\WindowsPowerShell\v1.0\powershell.exe" -NoProfile -STA -ExecutionPolicy Bypass -File "%~dp0tools\Prepare-XBLA.ps1" %*
set "RC=%ERRORLEVEL%"
echo.
pause
exit /b %RC%
