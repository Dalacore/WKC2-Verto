@echo off
rem White Knight Chronicles II (PC) Save Manager: bring your saves from RPCS3 into the PC game, or copy them back.
if exist "%~dp0system\save_manager.ps1" (
  start "" powershell.exe -NoProfile -ExecutionPolicy Bypass -WindowStyle Hidden -File "%~dp0system\save_manager.ps1"
) else (
  start "" powershell.exe -NoProfile -ExecutionPolicy Bypass -WindowStyle Hidden -File "%~dp0save_manager.ps1"
)
