@echo off
rem Setup: checks your own game files and lays them out for the PC version, then builds and installs it.
start "" /min powershell.exe -NoProfile -ExecutionPolicy Bypass -WindowStyle Hidden -File "%~dp0player\setup_game.ps1"
