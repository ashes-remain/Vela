@echo off
setlocal EnableExtensions
title Vela - uninstall

net session >nul 2>&1
if errorlevel 1 (
    echo Asking for administrator rights...
    powershell -NoProfile -Command "Start-Process -FilePath '%~f0' -Verb RunAs"
    exit /b
)

set "DEST=%ProgramFiles%\Vela"

:: This script deletes its own folder, so run from a temporary copy.
if /i "%~dp0"=="%DEST%\" (
    copy /y "%~f0" "%TEMP%\vela-uninstall.cmd" >nul
    "%TEMP%\vela-uninstall.cmd"
    exit /b
)

echo Removing Vela ...
if exist "%DEST%\Vela.dll" regsvr32 /u /s "%DEST%\Vela.dll"

echo Restarting Explorer ...
call :restart_explorer

reg delete "HKCU\Software\Vela" /f >nul 2>&1
rmdir /s /q "%DEST%" >nul 2>&1
if exist "%DEST%" (
    echo Some files are still in use. Delete "%DEST%" after you sign out and back in.
) else (
    echo Vela has been removed.
)
timeout /t 6 >nul
exit /b 0

:restart_explorer
taskkill /f /im explorer.exe >nul 2>&1
set /a tries=0
:wait_explorer
timeout /t 1 /nobreak >nul
tasklist /fi "imagename eq explorer.exe" 2>nul | find /i "explorer.exe" >nul && exit /b 0
set /a tries+=1
if %tries% lss 6 goto :wait_explorer
start "" "%WINDIR%\explorer.exe"
exit /b 0
