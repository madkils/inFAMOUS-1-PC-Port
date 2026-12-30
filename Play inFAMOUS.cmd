@echo off
rem Double-click to play. What it does and its options: tools\start_game.ps1
title inFAMOUS
setlocal DisableDelayedExpansion
if not exist "%~dp0tools\start_game.ps1" goto :unpack
set "PS=%SystemRoot%\System32\WindowsPowerShell\v1.0\powershell.exe"
if defined PROCESSOR_ARCHITEW6432 set "PS=%SystemRoot%\Sysnative\WindowsPowerShell\v1.0\powershell.exe"
"%PS%" -NoProfile -ExecutionPolicy Bypass -File "%~dp0tools\start_game.ps1" %*
set RESULT=%errorlevel%
if "%RESULT%"=="0" exit /b 0
call :policy
pause
exit /b %RESULT%

:unpack
echo The other files of the port are not beside this one.
echo Unpack the whole zip file first (right-click it, Extract All), then start Setup.cmd in the unpacked folder.
pause
exit /b 1

rem The administrator of a PC can forbid scripts; that rule goes before "-ExecutionPolicy Bypass"
:policy
"%PS%" -NoProfile -ExecutionPolicy Bypass -Command "$p = Get-ExecutionPolicy; if ($p -ne 'Bypass') { Write-Host ''; Write-Host ('If nothing but an error of PowerShell stands above: a rule of this PC''s administrator (execution policy ' + $p + ') keeps scripts from running. Ask them to allow the port.') }"
exit /b
