@echo off
powershell -NoProfile -ExecutionPolicy Bypass -File "%~dp0tools-renderer\Summarize-Hitman2VR-Performance.ps1" %*
pause
