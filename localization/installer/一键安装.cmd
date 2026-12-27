@echo off
setlocal
cd /d "%~dp0"
if not exist "%~dp0install.ps1" (
  echo install.ps1 is missing. Please extract the whole zip into a folder, then run this script again.
  pause
  exit /b 1
)
powershell.exe -NoProfile -ExecutionPolicy Bypass -File "%~dp0install.ps1"
echo.
pause
