@echo off
cd /d "%~dp0"
if exist "LaunchVR.exe" goto launch
if exist "%~dp0dist-vr-hitman2-main\LaunchVR.exe" (
    call "%~dp0dist-vr-hitman2-main\Launch-Hitman2-VR.cmd" %*
    exit /b
)
echo Build the package first: powershell -NoProfile -ExecutionPolicy Bypass -File .\build-vr.ps1
pause
exit /b 2
:launch
if "%~1"=="" (
    start "" "%~dp0Hitman2VR.exe"
    exit /b 0
) else (
    LaunchVR.exe %*
)
set "LAUNCH_RESULT=%errorlevel%"
pause
exit /b %LAUNCH_RESULT%
