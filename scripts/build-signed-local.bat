@echo off
setlocal
title Moonlight OBS - Signed Local Build (No Publish)
cd /d "%~dp0.."

echo ============================================================
echo   Moonlight OBS - Signed Local Build (No Publish)
echo ============================================================
echo   Reminder: Plug in your Sectigo USB code-signing token first.
echo.

powershell.exe -NoProfile -ExecutionPolicy Bypass -File "%~dp0build-release.ps1" -NoPublish -AllowDirty %*
set "EXIT_CODE=%ERRORLEVEL%"

echo.
if "%EXIT_CODE%"=="0" (
    echo DONE - Signed installer and portable zip built in dist\.
) else (
    echo FAILED ^(exit code %EXIT_CODE%^)
)
echo.
pause
exit /b %EXIT_CODE%
