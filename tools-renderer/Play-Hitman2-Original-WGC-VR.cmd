@echo off
powershell.exe -NoProfile -ExecutionPolicy Bypass -File "%~dp0tools-renderer\h2-dxvk-launch.ps1" -Action OriginalWgc -PackageDirectory "%~dp0."
set "result=%errorlevel%"
if not "%result%"=="0" pause
exit /b %result%
