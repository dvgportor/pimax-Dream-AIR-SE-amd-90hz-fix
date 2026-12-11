@echo off
setlocal EnableDelayedExpansion

where cl >nul 2>&1
if not errorlevel 1 goto compile

set "VSWHERE=%ProgramFiles(x86)%\Microsoft Visual Studio\Installer\vswhere.exe"
if not exist "!VSWHERE!" (
    echo [ERROR] Could not find Visual Studio Installer / vswhere.exe.
    echo Please run from an x64 Native Tools Command Prompt for Visual Studio, or install Visual Studio Build Tools.
    exit /b 1
)

set "VSINSTALL="
for /f "usebackq delims=" %%i in (`"!VSWHERE!" -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath`) do set "VSINSTALL=%%i"
if not defined VSINSTALL (
    echo [ERROR] No Visual Studio installation with C++ x64 build tools found.
    exit /b 1
)

call "!VSINSTALL!\VC\Auxiliary\Build\vcvars64.bat" >nul
if errorlevel 1 exit /b 1

:compile
echo === [1/2] Building amdlvr64.dll ===
rc /nologo /fo "%~dp0amdlvr64.res" "%~dp0amdlvr64.rc"
if errorlevel 1 exit /b 1
cl /nologo /O2 /MT /W4 /EHsc /LD "%~dp0amdlvr64_proxy.cpp" "%~dp0amdlvr64.res" /Fe:"%~dp0amdlvr64.dll" /link /DEF:"%~dp0amdlvr64.def" /OPT:REF /OPT:ICF
if errorlevel 1 exit /b 1

echo === [2/2] Building PimaxAMD90HzFix-Setup-v0.1.exe ===
rc /nologo /I "%~dp0." /fo "%~dp0installer.res" "%~dp0installer.rc"
if errorlevel 1 exit /b 1
cl /nologo /O2 /MT /W4 /EHsc /DUNICODE /D_UNICODE "%~dp0installer.cpp" "%~dp0installer.res" /Fe:"%~dp0PimaxAMD90HzFix-Setup-v0.1.exe" /link /SUBSYSTEM:WINDOWS /OPT:REF /OPT:ICF /MANIFEST:EMBED /MANIFESTUAC:NO /MANIFESTINPUT:"%~dp0installer.manifest"
if errorlevel 1 exit /b 1

del /q "%~dp0amdlvr64_proxy.obj" "%~dp0amdlvr64.exp" "%~dp0amdlvr64.lib" "%~dp0amdlvr64.res" "%~dp0installer.obj" "%~dp0installer.res" 2>nul

echo.
echo Build succeeded:
echo   %~dp0amdlvr64.dll
echo   %~dp0PimaxAMD90HzFix-Setup-v0.1.exe
certutil -hashfile "%~dp0amdlvr64.dll" SHA256 | findstr /V "CertUtil"
certutil -hashfile "%~dp0PimaxAMD90HzFix-Setup-v0.1.exe" SHA256 | findstr /V "CertUtil"
