@echo off
rem Double-click this file to install RainDoll.aex into After Effects.
rem See docs\BUILD.md section 3 for details.
chcp 65001 >nul
setlocal
powershell -NoProfile -ExecutionPolicy Bypass -File "%~dp0install-plugin.ps1"
endlocal
