@echo off
powershell.exe -NoProfile -ExecutionPolicy Bypass -File "%~dp0tools-renderer\h2-dxvk-launch.ps1" -Action Original -PackageDirectory "%~dp0."
if errorlevel 1 pause
