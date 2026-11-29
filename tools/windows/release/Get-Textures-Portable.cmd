@echo off
rem Download and prepare Community HD for this portable Sightline folder.
rem No artwork is included in Sightline. The script verifies the pinned pack
rem from its maintainers and writes the prepared files beside this launcher.
setlocal
cd /d "%~dp0"
if not exist "%~dp0tools\get-textures.ps1" (
    echo Get-Textures: tools\get-textures.ps1 is missing. Extract the whole ZIP.
    echo.
    pause
    exit /b 1
)
"%SystemRoot%\System32\WindowsPowerShell\v1.0\powershell.exe" -NoProfile -ExecutionPolicy Bypass -File "%~dp0tools\get-textures.ps1" -Out "%~dp0player-data\assets\texpacks" -Cache "%~dp0player-data\cache"
set "RC=%ERRORLEVEL%"
echo.
pause
exit /b %RC%
