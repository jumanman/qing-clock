@echo off
setlocal enabledelayedexpansion

rem ===========================================================================
rem  LightClock - build script
rem  Requires: Visual Studio 2022 with "Desktop development with C++" workload
rem  Usage:    run build.bat, or double-click it
rem  Output:   build\LightClock.exe
rem ===========================================================================

set "ROOT=%~dp0"
set "OUT=%ROOT%build"
set "EXE=%OUT%\LightClock.exe"

echo [1/4] Locating Visual Studio C++ build tools...

set "VCVARS="
set "VSWHERE=%ProgramFiles(x86)%\Microsoft Visual Studio\Installer\vswhere.exe"

if exist "%VSWHERE%" (
    for /f "usebackq delims=" %%i in (`"%VSWHERE%" -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath`) do (
        set "VSPATH=%%i"
    )
)

if defined VSPATH (
    if exist "!VSPATH!\VC\Auxiliary\Build\vcvars64.bat" (
        set "VCVARS=!VSPATH!\VC\Auxiliary\Build\vcvars64.bat"
    )
)

if not defined VCVARS (
    echo [ERROR] Visual Studio C++ build tools not found.
    echo         Install Visual Studio 2022 with the "Desktop development with C++" workload.
    pause
    exit /b 1
)

echo         Found: !VCVARS!

call "!VCVARS!" >nul
if errorlevel 1 (
    echo [ERROR] Failed to initialize the build environment.
    pause
    exit /b 1
)

if not exist "%OUT%" mkdir "%OUT%"

echo [2/4] Compiling main.cpp ...

rem Compile only. Linking happens below with the version resource,
rem so the resource is always part of the final binary.
rem /WX turns warnings into errors, matching package.bat and CI.
pushd "%ROOT%"
cl /nologo /std:c++17 /utf-8 /EHsc /W4 /WX /O2 /DUNICODE /D_UNICODE /c main.cpp /Fo"%OUT%\main.obj"
set "CL_RESULT=!errorlevel!"
popd

if not "!CL_RESULT!"=="0" (
    echo [ERROR] Compilation failed. See the compiler output above.
    pause
    exit /b 1
)

echo [3/4] Compiling version resource ...

pushd "%ROOT%"
rc /nologo /fo"%OUT%\version.res" version.rc
set "RC_RESULT=!errorlevel!"
popd

if not "!RC_RESULT!"=="0" (
    echo [ERROR] Version resource compilation failed.
    pause
    exit /b 1
)

echo [4/4] Linking final executable ...

rem Use /PDBALTPATH to strip local absolute paths from debug info,
rem so the released binary does not leak the build machine's directory layout
pushd "%ROOT%"
link /nologo /SUBSYSTEM:WINDOWS /OUT:"%EXE%" /PDBALTPATH:%%_PDB%% /RELEASE ^
     "%OUT%\main.obj" "%OUT%\version.res" ^
     gdiplus.lib winmm.lib user32.lib gdi32.lib advapi32.lib
set "LINK_RESULT=!errorlevel!"
popd

if not "!LINK_RESULT!"=="0" (
    echo [ERROR] Linking failed.
    pause
    exit /b 1
)

if not exist "%EXE%" (
    echo [ERROR] Linking reported success but no executable was produced.
    pause
    exit /b 1
)

for %%F in ("%EXE%") do set "SIZE=%%~zF"
echo.
echo Build finished.
echo   Output: %EXE%
echo   Size  : !SIZE! bytes
echo.
echo Run it by double-clicking the exe. Right-click the clock to open settings.
exit /b 0
