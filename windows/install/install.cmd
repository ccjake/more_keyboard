@echo off
rem Double-click to install more_keyboard. Windows asks once for administrator rights.
fltmc >nul 2>&1 || (
  set "MK_SELF=%~f0"
  powershell -NoProfile -Command "Start-Process -FilePath $env:MK_SELF -Verb RunAs"
  exit /b
)
powershell -NoProfile -ExecutionPolicy Bypass -File "%~dp0install.ps1" -Pause
