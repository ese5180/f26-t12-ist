@echo off
rem Build the dwm1001_twr role images and collect them in dwm1001_twr\dist.
rem
rem   tools\build_twr.cmd              build hub, anchor and tag, then collect
rem   tools\build_twr.cmd tag          build one role (or several), then collect
rem   set TWR_COLLECT_ONLY=1           (PowerShell: $env:TWR_COLLECT_ONLY=1)
rem   tools\build_twr.cmd              collect the existing builds, no rebuild
rem                                    (newest of build_<role> and b_<role>)
rem
rem The work is done by build_twr.ps1 next to this file.
powershell -NoProfile -ExecutionPolicy Bypass -File "%~dp0build_twr.ps1" %*
exit /b %ERRORLEVEL%
