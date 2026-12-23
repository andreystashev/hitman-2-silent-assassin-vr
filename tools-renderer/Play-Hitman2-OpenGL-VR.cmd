@echo off
powershell.exe -NoProfile -ExecutionPolicy Bypass -File "%~dp0tools-renderer\h2-opengl-launch.ps1" -PackageDirectory "%~dp0."
if errorlevel 1 pause
