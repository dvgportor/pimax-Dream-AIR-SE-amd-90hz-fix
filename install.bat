@echo off
setlocal EnableDelayedExpansion

net session >nul 2>&1
if errorlevel 1 (
    echo [ERROR] Please right-click install.bat and select "Run as administrator".
    pause
    exit /b 1
)

set "SRC=%~dp0amdlvr64.dll"
if not exist "!SRC!" (
    echo [ERROR] amdlvr64.dll not found next to install.bat. Download a release or run build.bat first.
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

set "INSTALLED=0"
if not exist "!PIMAX_DIR!\pi_server.exe" goto skip_pimax
echo Installing amdlvr64.dll into !PIMAX_DIR!...
copy /Y "!SRC!" "!PIMAX_DIR!\amdlvr64.dll" >nul
if not errorlevel 1 set "INSTALLED=1"
:skip_pimax

if not exist "!STEAMVR_DIR!\vrcompositor.exe" goto skip_steamvr
echo Installing amdlvr64.dll into !STEAMVR_DIR!...
copy /Y "!SRC!" "!STEAMVR_DIR!\amdlvr64.dll" >nul
if not errorlevel 1 set "INSTALLED=1"
:skip_steamvr

echo Starting PiServiceLauncher...
net start PiServiceLauncher >nul 2>&1

if "!INSTALLED!"=="0" (
    echo [WARN] Neither Pimax Runtime nor SteamVR was found at default/registry paths.
    echo        Copy amdlvr64.dll manually next to pi_server.exe and/or vrcompositor.exe.
) else (
    echo.
    echo [OK] pimax-amd-90hz-fix v0.1 installed successfully.
    echo Diagnostic log: %LOCALAPPDATA%\Pimax\runtime\amdlvr64_90hz_fix.log
    echo To revert completely, run uninstall.bat as administrator.
)
pause
