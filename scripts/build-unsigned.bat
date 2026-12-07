@echo off
setlocal
title Moonlight OBS - Unsigned Local Build ^& Installer
cd /d "%~dp0.."

echo ============================================================
echo   Moonlight OBS - Unsigned Local Build ^& Installer
echo ============================================================
echo.

powershell.exe -NoProfile -ExecutionPolicy Bypass -File "%~dp0build-release.ps1" -Unsigned -NoPublish -AllowDirty %*
set "EXIT_CODE=%ERRORLEVEL%"

echo.
if "%EXIT_CODE%"=="0" (
    echo DONE - Unsigned installer and portable zip built in dist\.
) else (
    echo FAILED ^(exit code %EXIT_CODE%^)
)
echo.
pause
exit /b %EXIT_CODE%
