@echo off
rem Build istcal and its tests with MSVC, from any folder:
rem
rem   host\build.cmd            configure (once) and build host\build\istcal.exe
rem   host\build.cmd test       build, then run the tests
rem
rem Needs Visual Studio 2022 (or its Build Tools) with the C++ workload, CMake
rem and Ninja. The Visual Studio environment is set up here, so a plain
rem PowerShell or cmd prompt is fine.
setlocal EnableExtensions
set "HERE=%~dp0"
set "BUILD=%HERE%build"

where cl >nul 2>nul
if not errorlevel 1 goto have_cl

rem (Paths with "(x86)" must stay out of parenthesised blocks.)
set "VSWHERE=%ProgramFiles(x86)%\Microsoft Visual Studio\Installer\vswhere.exe"
if exist "%VSWHERE%" goto find_vs
echo build.cmd: Visual Studio not found. Install the Build Tools:
echo   winget install Microsoft.VisualStudio.2022.BuildTools --override "--passive --add Microsoft.VisualStudio.Workload.VCTools --includeRecommended"
exit /b 1

:find_vs
set "VSDIR="
for /f "usebackq delims=" %%i in (`call "%VSWHERE%" -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath`) do set "VSDIR=%%i"
if defined VSDIR goto set_env
echo build.cmd: no Visual Studio with the C++ tools found
exit /b 1

:set_env
call "%VSDIR%\VC\Auxiliary\Build\vcvars64.bat" >nul
if errorlevel 1 exit /b 1

:have_cl
if exist "%BUILD%\build.ninja" goto build
cmake -S "%HERE%." -B "%BUILD%" -G Ninja -DCMAKE_BUILD_TYPE=Release
if errorlevel 1 exit /b 1

:build
cmake --build "%BUILD%"
if errorlevel 1 exit /b 1
if /i not "%~1"=="test" exit /b 0
"%BUILD%\ist_tests.exe" %2 %3 %4 %5 %6 %7 %8 %9
