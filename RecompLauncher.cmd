@echo off
rem For RecompLauncher (recomplauncher.json says how it is used); by hand it is easier with Setup.cmd and "Play inFAMOUS.cmd".
rem   RecompLauncher.cmd --prepare --game=<your copy> [...]   builds the game, without a window: tools\recomplauncher.ps1
rem   RecompLauncher.cmd --play                               starts it: tools\start_game.ps1
rem "-ExecutionPolicy Bypass" counts for this one start only. Nothing is changed in Windows, and no administrator is needed.
title inFAMOUS
setlocal DisableDelayedExpansion
if "%~1"=="" goto :setup
if not exist "%~dp0tools\recomplauncher.ps1" goto :missing
if not exist "%~dp0tools\start_game.ps1" goto :missing
set "PS=%SystemRoot%\System32\WindowsPowerShell\v1.0\powershell.exe"
if defined PROCESSOR_ARCHITEW6432 set "PS=%SystemRoot%\Sysnative\WindowsPowerShell\v1.0\powershell.exe"
if /i "%~1"=="--play" goto :play
"%PS%" -NoProfile -NonInteractive -ExecutionPolicy Bypass -File "%~dp0tools\recomplauncher.ps1" %*
goto :end

:play
"%PS%" -NoProfile -ExecutionPolicy Bypass -WindowStyle Hidden -File "%~dp0tools\start_game.ps1" -Answer yes

rem 1 is what PowerShell says when it was not allowed to run the script: neither of the two ends with it for the launcher
:end
if %ERRORLEVEL% equ 1 exit /b 83
exit /b %ERRORLEVEL%

:setup
call "%~dp0Setup.cmd"
exit /b %ERRORLEVEL%

:missing
echo The port's files are missing from this folder. Install it again.
exit /b 70
