@echo off
setlocal
title LibreStory - 4K trial
echo LibreStory    /    Three-layer 4K trial
echo.
echo [N] NVIDIA    D3D11, full frame
echo [I] Intel     D3D11, full frame
echo [P] Proxy     CPU, 720p media
echo.
choice /C NIP /N /M "Preview device [N/I/P]? "
if errorlevel 4 exit /b 1
if errorlevel 3 (set "mode=three-proxy") else if errorlevel 2 (set "mode=intel") else if errorlevel 1 (set "mode=nvidia") else (exit /b)
powershell.exe -NoProfile -ExecutionPolicy Bypass -File "%~dp0run.ps1" -Options %mode%
if errorlevel 1 pause
