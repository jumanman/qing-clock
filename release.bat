@echo off
setlocal enabledelayedexpansion

rem ===========================================================================
rem  LightClock - release script
rem  Pushes a version tag to trigger the GitHub Actions release workflow.
rem  Supports re-pushing the same version: the existing tag is moved to the
rem  current commit, and the workflow overwrites the existing release assets.
rem  Usage: release.bat [version]     e.g. release.bat 1.0.0
rem ===========================================================================

set "ROOT=%~dp0"
pushd "%ROOT%"

set "VER=%~1"
if "%VER%"=="" (
    rem No version given: read it from version.rc
    for /f "tokens=3" %%v in ('findstr /b /c:"#define VER_FILE_VERSION_STR" version.rc') do (
        set "RAW=%%v"
    )
    set "RAW=!RAW:"=!"
    for /f "tokens=1,2,3 delims=." %%a in ("!RAW!") do set "VER=%%a.%%b.%%c"
)

if "%VER%"=="" (
    echo [ERROR] Could not determine version. Pass it explicitly: release.bat 1.0.0
    popd
    pause
    exit /b 1
)

set "TAG=v%VER%"

echo [1/4] Checking repository state...

git rev-parse --git-dir >nul 2>&1
if errorlevel 1 (
    echo [ERROR] Not a git repository.
    popd
    pause
    exit /b 1
)

set "DIRTY="
for /f "delims=" %%s in ('git status --porcelain') do set "DIRTY=1"
if defined DIRTY (
    echo [ERROR] Working tree has uncommitted changes. Commit them first.
    echo.
    git status --short
    popd
    pause
    exit /b 1
)

set "BRANCH="
for /f "delims=" %%b in ('git rev-parse --abbrev-ref HEAD') do set "BRANCH=%%b"
echo         Branch : !BRANCH!
echo         Version: %VER%
echo         Tag    : %TAG%

echo [2/4] Checking branch is pushed...

rem Only verify the branch is already on the remote; do NOT push it here.
rem Pushing main would trigger the Build workflow in addition to Release,
rem starting two compile jobs for a single release.
set "LOCAL_SHA="
for /f "delims=" %%s in ('git rev-parse HEAD') do set "LOCAL_SHA=%%s"
set "REMOTE_SHA="
for /f "delims=" %%s in ('git rev-parse "origin/!BRANCH!" 2^>nul') do set "REMOTE_SHA=%%s"

if not "!LOCAL_SHA!"=="!REMOTE_SHA!" (
    echo [ERROR] Local branch is not pushed to origin.
    echo         Push it first:  git push origin !BRANCH!
    echo         Then run this script again to tag the release.
    popd
    pause
    exit /b 1
)
echo         Branch is up to date with origin.

echo [3/4] Creating or moving tag %TAG%...

rem -f moves an existing tag to the current commit, which is what allows
rem re-releasing the same version. Remote tag is force-updated below.
git tag -f -a "%TAG%" -m "LightClock %VER%"
if errorlevel 1 (
    echo [ERROR] Failed to create tag.
    popd
    pause
    exit /b 1
)

echo [4/4] Pushing tag to origin...

git push origin "%TAG%" --force
if errorlevel 1 (
    echo [ERROR] Failed to push tag.
    popd
    pause
    exit /b 1
)

echo.
echo Release triggered.
echo   Tag    : %TAG%
echo   Commit : 
git log --oneline -1
echo.
echo The GitHub Actions workflow will build x64 and x86 packages and
echo create or update the release for %TAG%.
echo Check progress at: https://github.com/jumanman/qing-clock/actions

popd
exit /b 0
