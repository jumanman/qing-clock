@echo off
setlocal enabledelayedexpansion

rem ===========================================================================
rem  LightClock - release packaging script
rem  Builds x64 and x86 binaries, verifies them, and produces clean zip archives
rem  Usage: run package.bat
rem  Output: dist\LightClock-<version>-win-<arch>.zip
rem ===========================================================================

set "ROOT=%~dp0"
set "OUT=%ROOT%build"
set "DIST=%ROOT%dist"

echo [1/6] Locating Visual Studio C++ build tools...

set "VSWHERE=%ProgramFiles(x86)%\Microsoft Visual Studio\Installer\vswhere.exe"
set "VSPATH="

if exist "%VSWHERE%" (
    for /f "usebackq delims=" %%i in (`"%VSWHERE%" -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath`) do (
        set "VSPATH=%%i"
    )
)

if not defined VSPATH (
    echo [ERROR] Visual Studio C++ build tools not found.
    pause
    exit /b 1
)

echo         Found: !VSPATH!

rem Read the version string from version.rc so archives and metadata stay in sync.
rem Match only the "#define" line; the same macro name also appears later in the
rem VERSIONINFO block, so anchoring on "#define" avoids picking up the wrong line.
set "VER=0.0.0"
set "RAWVER="
for /f "tokens=3" %%v in ('findstr /b /c:"#define VER_FILE_VERSION_STR" "%ROOT%version.rc"') do (
    set "RAWVER=%%v"
)
if defined RAWVER (
    set "RAWVER=!RAWVER:"=!"
    for /f "tokens=1,2,3 delims=." %%a in ("!RAWVER!") do set "VER=%%a.%%b.%%c"
)
echo         Version: !VER!

if not exist "%DIST%" mkdir "%DIST%"

echo [2/6] Building x64 ...

call "%VSPATH%\VC\Auxiliary\Build\vcvars64.bat" >nul
if errorlevel 1 (
    echo [ERROR] Failed to initialize x64 build environment.
    pause
    exit /b 1
)

pushd "%ROOT%"
cl /nologo /std:c++17 /utf-8 /EHsc /W4 /WX /O2 /DUNICODE /D_UNICODE main.cpp /Fo"%OUT%\x64-main.obj" /Fe"%OUT%\x64-LightClock.exe" /link /SUBSYSTEM:WINDOWS /PDBALTPATH:%%_PDB%% /RELEASE
set "X64_RESULT=!errorlevel!"
popd

if not "!X64_RESULT!"=="0" (
    echo [ERROR] x64 build failed.
    pause
    exit /b 1
)

echo [3/6] Building x86 ...

call "%VSPATH%\VC\Auxiliary\Build\vcvars32.bat" >nul
if errorlevel 1 (
    echo [ERROR] Failed to initialize x86 build environment.
    pause
    exit /b 1
)

pushd "%ROOT%"
cl /nologo /std:c++17 /utf-8 /EHsc /W4 /WX /O2 /DUNICODE /D_UNICODE main.cpp /Fo"%OUT%\x86-main.obj" /Fe"%OUT%\x86-LightClock.exe" /link /SUBSYSTEM:WINDOWS /PDBALTPATH:%%_PDB%% /RELEASE
set "X86_RESULT=!errorlevel!"
popd

if not "!X86_RESULT!"=="0" (
    echo [ERROR] x86 build failed.
    pause
    exit /b 1
)

echo [4/6] Compiling version resource ...

call "%VSPATH%\VC\Auxiliary\Build\vcvars64.bat" >nul

pushd "%ROOT%"
rc /nologo /fo"%OUT%\version.res" version.rc
set "RC_RESULT=!errorlevel!"
popd

if not "!RC_RESULT!"=="0" (
    echo [ERROR] Version resource compilation failed.
    pause
    exit /b 1
)

echo [5/6] Linking release binaries with version info ...

pushd "%ROOT%"
link /nologo /SUBSYSTEM:WINDOWS /OUT:"%OUT%\x64-LightClock.exe" /PDBALTPATH:%%_PDB%% /RELEASE ^
     "%OUT%\x64-main.obj" "%OUT%\version.res" gdiplus.lib winmm.lib user32.lib gdi32.lib advapi32.lib
set "L64=!errorlevel!"
popd

if not "!L64!"=="0" (
    echo [ERROR] x64 linking failed.
    pause
    exit /b 1
)

call "%VSPATH%\VC\Auxiliary\Build\vcvars32.bat" >nul

pushd "%ROOT%"
link /nologo /SUBSYSTEM:WINDOWS /OUT:"%OUT%\x86-LightClock.exe" /PDBALTPATH:%%_PDB%% /RELEASE ^
     "%OUT%\x86-main.obj" "%OUT%\version.res" gdiplus.lib winmm.lib user32.lib gdi32.lib advapi32.lib
set "L86=!errorlevel!"
popd

if not "!L86!"=="0" (
    echo [ERROR] x86 linking failed.
    pause
    exit /b 1
)

echo [6/6] Packaging archives ...

rem Assemble a clean staging directory: only the exe and LICENSE go in.
rem No README, no PDB, no obj, no settings.ini, no local paths.
set "STAGE64=%OUT%\stage-x64"
set "STAGE86=%OUT%\stage-x86"

if exist "%STAGE64%" rmdir /s /q "%STAGE64%"
if exist "%STAGE86%" rmdir /s /q "%STAGE86%"
mkdir "%STAGE64%"
mkdir "%STAGE86%"

copy /y "%OUT%\x64-LightClock.exe" "%STAGE64%\LightClock.exe" >nul
copy /y "%OUT%\x86-LightClock.exe" "%STAGE86%\LightClock.exe" >nul
copy /y "%ROOT%LICENSE" "%STAGE64%\LICENSE" >nul
copy /y "%ROOT%LICENSE" "%STAGE86%\LICENSE" >nul

powershell -NoProfile -Command "Compress-Archive -Path '%STAGE64%\*' -DestinationPath '%DIST%\LightClock-!VER!-win-x64.zip' -Force"
powershell -NoProfile -Command "Compress-Archive -Path '%STAGE86%\*' -DestinationPath '%DIST%\LightClock-!VER!-win-x86.zip' -Force"

rem Remove staging directories so build\ holds only compiler outputs
rmdir /s /q "%STAGE64%"
rmdir /s /q "%STAGE86%"

echo.
echo Packaging finished.
echo   Version: !VER!
for %%F in ("%DIST%\LightClock-!VER!-win-x64.zip") do echo   x64: %%~nxF  %%~zF bytes
for %%F in ("%DIST%\LightClock-!VER!-win-x86.zip") do echo   x86: %%~nxF  %%~zF bytes
echo.
echo Archives contain only the executable and LICENSE.
exit /b 0
