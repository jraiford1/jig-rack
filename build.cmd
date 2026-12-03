@echo off
rem Build Jig Rack with the Visual Studio C++ tools: build\JigRack.exe
setlocal
set "VSWHERE=%ProgramFiles(x86)%\Microsoft Visual Studio\Installer\vswhere.exe"
set "VS="
if exist "%VSWHERE%" (
    for /f "usebackq delims=" %%i in (`"%VSWHERE%" -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath`) do set "VS=%%i"
)
if not defined VS (
    echo Visual Studio with the C++ tools was not found.
    exit /b 1
)
call "%VS%\VC\Auxiliary\Build\vcvars64.bat" >nul 2>nul || exit /b 1
cd /d "%~dp0"
if not exist build mkdir build
rem The build number: commits on this branch, and the commit's ID ("with changes" if files differ from it).
rem Outside a git checkout it's 0 with no ID. Only a release changes the version in src\version.h.
set "JR_BUILD=0"
set "JR_COMMIT="
set "JR_CHANGED="
for /f %%c in ('git rev-list --count HEAD 2^>nul') do set "JR_BUILD=%%c"
for /f %%h in ('git rev-parse --short HEAD 2^>nul') do set "JR_COMMIT=%%h"
for /f %%s in ('git status --porcelain -uno 2^>nul') do set "JR_CHANGED=1"
if defined JR_CHANGED if defined JR_COMMIT set "JR_COMMIT=%JR_COMMIT% with changes"
> build\buildinfo.h (
    echo /* Written by build.cmd for each build; not in git. */
    echo #pragma once
    echo #define JR_BUILD %JR_BUILD%
    echo #define JR_BUILD_STR "%JR_BUILD%"
    echo #define JR_COMMIT "%JR_COMMIT%"
)
echo Version build %JR_BUILD% %JR_COMMIT%
rem The app draws its own icon: with no src\jigrack.ico yet, build once without it, have the exe write it, rebuild.
if not exist src\jigrack.ico (
    call :compile /DNO_ICON || exit /b 1
    build\JigRack.exe --write-ico src\jigrack.ico || exit /b 1
    echo Wrote src\jigrack.ico
)
call :compile || exit /b 1
echo Built build\JigRack.exe
exit /b 0

:compile
rc /nologo %1 /i src /i build /fo build\jigrack.res src\jigrack.rc || exit /b 1
cl /nologo /O2 /W3 /Ibuild /DUNICODE /D_UNICODE /Fo:build\ src\*.c build\jigrack.res /Fe:build\JigRack.exe /link /SUBSYSTEM:WINDOWS /MANIFEST:NO || exit /b 1
exit /b 0
