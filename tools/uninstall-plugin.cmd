@echo off
rem Double-click this file to uninstall the RainDoll plugin from After Effects.
chcp 65001 >nul
setlocal
powershell -NoProfile -ExecutionPolicy Bypass -File "%~dp0install-plugin.ps1" -Uninstall
endlocal
