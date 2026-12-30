@echo off
rem Puts the logs into one zip for a report on GitHub, without this PC's names and folders. It sends nothing. What it does: tools\report.ps1
title inFAMOUS - Report
setlocal DisableDelayedExpansion
if not exist "%~dp0tools\report.ps1" goto :unpack
set "PS=%SystemRoot%\System32\WindowsPowerShell\v1.0\powershell.exe"
if defined PROCESSOR_ARCHITEW6432 set "PS=%SystemRoot%\Sysnative\WindowsPowerShell\v1.0\powershell.exe"
"%PS%" -NoProfile -ExecutionPolicy Bypass -File "%~dp0tools\report.ps1" %*
set RESULT=%errorlevel%
pause
exit /b %RESULT%

:unpack
echo The other files of the port are not beside this one.
echo Unpack the whole zip file first (right-click it, Extract All), then start this file in the unpacked folder.
pause
exit /b 1
