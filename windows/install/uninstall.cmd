@echo off
rem Double-click to uninstall more_keyboard. Windows asks once for administrator rights.
fltmc >nul 2>&1 || (
  set "MK_SELF=%~f0"
  powershell -NoProfile -Command "Start-Process -FilePath $env:MK_SELF -Verb RunAs"
  exit /b
)
powershell -NoProfile -ExecutionPolicy Bypass -File "%~dp0uninstall.ps1" -Pause
