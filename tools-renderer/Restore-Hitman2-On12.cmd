@echo off
powershell.exe -NoProfile -ExecutionPolicy Bypass -File "%~dp0tools-renderer\h2-on12-launch.ps1" -Action Recover -PackageDirectory "%~dp0."
if errorlevel 1 pause
