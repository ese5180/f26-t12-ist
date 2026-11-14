@echo off
rem Run a command inside the nRF Connect SDK toolchain, from any folder,
rem in PowerShell or cmd:
rem
rem   tools\ncs.cmd west build -p always -b decawave_dwm1001_dev --sysbuild -d overAir\build_hub overAir
rem
rem 1. Sets ZEPHYR_BASE to the SDK's zephyr folder (this repository is not
rem    inside the SDK's west workspace).
rem 2. Runs: nrfutil sdk-manager toolchain launch --ncs-version <v> -- <command>
rem    using nrfutil from PATH, or the sdk-manager bundled with
rem    nRF Connect for VS Code.
rem
rem Environment overrides:
rem   NCS_VERSION   SDK/toolchain version (default v3.4.0)
rem   ZEPHYR_BASE   SDK zephyr folder (default C:\ncs\%NCS_VERSION%\zephyr)
setlocal EnableExtensions

if "%~1"=="" (
  echo usage: tools\ncs.cmd ^<command^> [arguments...]
  echo example: tools\ncs.cmd west build -p always -b decawave_dwm1001_dev --sysbuild -d overAir\build overAir
  exit /b 2
)

if not defined NCS_VERSION set "NCS_VERSION=v3.4.0"
if not defined ZEPHYR_BASE set "ZEPHYR_BASE=C:\ncs\%NCS_VERSION%\zephyr"
if not exist "%ZEPHYR_BASE%\VERSION" (
  echo ncs.cmd: no nRF Connect SDK at %ZEPHYR_BASE%
  echo          Install it with: nrfutil sdk-manager install %NCS_VERSION%
  echo          or set ZEPHYR_BASE to the SDK's zephyr folder.
  exit /b 1
)

rem Prefer "nrfutil sdk-manager" from PATH, then the VS Code bundled copy.
set "SDKM_EXE="
where nrfutil >nul 2>nul
if not errorlevel 1 (
  nrfutil sdk-manager --version >nul 2>nul
  if not errorlevel 1 goto :run_nrfutil
)
for /d %%D in ("%USERPROFILE%\.vscode\extensions\nordic-semiconductor.nrf-connect-*") do (
  if exist "%%~fD\platform\nrfutil\bin\nrfutil-sdk-manager.exe" set "SDKM_EXE=%%~fD\platform\nrfutil\bin\nrfutil-sdk-manager.exe"
)
if defined SDKM_EXE goto :run_bundled

echo ncs.cmd: nrfutil sdk-manager not found.
echo          Install nRF Connect for VS Code, or run: nrfutil install sdk-manager
exit /b 1

:run_nrfutil
nrfutil sdk-manager toolchain launch --ncs-version %NCS_VERSION% -- %*
exit /b %ERRORLEVEL%

:run_bundled
"%SDKM_EXE%" toolchain launch --ncs-version %NCS_VERSION% -- %*
exit /b %ERRORLEVEL%
