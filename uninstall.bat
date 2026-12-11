@echo off
setlocal EnableDelayedExpansion

net session >nul 2>&1
if errorlevel 1 (
    echo [ERROR] Please right-click uninstall.bat and select "Run as administrator".
    pause
    exit /b 1
)

set "PIMAX_DIR=C:\Program Files\Pimax\Runtime"
for /f "tokens=2,*" %%A in ('reg query "HKLM\SOFTWARE\Pimax" /v RuntimePath 2^>nul ^| findstr /I "RuntimePath"') do set "PIMAX_DIR=%%B"

set "STEAM_ROOT=C:\Program Files (x86)\Steam"
for /f "tokens=2,*" %%A in ('reg query "HKLM\SOFTWARE\WOW6432Node\Valve\Steam" /v InstallPath 2^>nul ^| findstr /I "InstallPath"') do set "STEAM_ROOT=%%B"
set "STEAMVR_DIR=!STEAM_ROOT!\steamapps\common\SteamVR\bin\win64"

echo Stopping SteamVR, PiServiceLauncher, and pi_server.exe...
taskkill /F /IM vrcompositor.exe >nul 2>&1
taskkill /F /IM vrserver.exe >nul 2>&1
taskkill /F /IM vrmonitor.exe >nul 2>&1
net stop PiServiceLauncher >nul 2>&1
taskkill /F /IM pi_server.exe >nul 2>&1
timeout /t 2 /nobreak >nul

if not exist "!PIMAX_DIR!\amdlvr64.dll" goto skip_del_pimax
del /F /Q "!PIMAX_DIR!\amdlvr64.dll"
echo [OK] Removed !PIMAX_DIR!\amdlvr64.dll
:skip_del_pimax

if not exist "!STEAMVR_DIR!\amdlvr64.dll" goto skip_del_steamvr
del /F /Q "!STEAMVR_DIR!\amdlvr64.dll"
echo [OK] Removed !STEAMVR_DIR!\amdlvr64.dll
:skip_del_steamvr

echo Starting PiServiceLauncher...
net start PiServiceLauncher >nul 2>&1
echo [OK] Pimax and SteamVR restored to stock state.
pause
