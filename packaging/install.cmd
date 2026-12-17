@echo off
setlocal EnableExtensions
title Vela - install

:: Administrator rights are needed to register Vela with Explorer.
net session >nul 2>&1
if errorlevel 1 (
    echo Asking for administrator rights...
    powershell -NoProfile -Command "Start-Process -FilePath '%~f0' -Verb RunAs"
    exit /b
)

set "SRC=%~dp0"
set "DEST=%ProgramFiles%\Vela"

if not exist "%SRC%Vela.dll" (
    echo Vela.dll was not found next to this script.
    goto :fail
)

echo Installing Vela to "%DEST%" ...
if not exist "%DEST%" mkdir "%DEST%"

if /i not "%SRC%"=="%DEST%\" (
    rem A loaded DLL can't be overwritten but it can be renamed.
    if exist "%DEST%\Vela.old.dll" del /f /q "%DEST%\Vela.old.dll" >nul 2>&1
    if exist "%DEST%\Vela.dll" ren "%DEST%\Vela.dll" Vela.old.dll
    copy /y "%SRC%Vela.dll" "%DEST%\Vela.dll" >nul || goto :fail
    rem Keep the user's existing settings.
    if not exist "%DEST%\config.ini" copy /y "%SRC%config.ini" "%DEST%\config.ini" >nul
    copy /y "%SRC%uninstall.cmd" "%DEST%\uninstall.cmd" >nul
)

regsvr32 /s "%DEST%\Vela.dll"
if errorlevel 1 (
    echo Registering Vela.dll failed.
    goto :fail
)

:: Clear Vela's crash guard so a fresh install always starts enabled.
reg delete "HKCU\Software\Vela\Guard" /f >nul 2>&1

echo Restarting Explorer ...
call :restart_explorer
if exist "%DEST%\Vela.old.dll" del /f /q "%DEST%\Vela.old.dll" >nul 2>&1

echo.
echo Vela is installed. Open any Properties dialog to see it.
echo (Windows must be in dark mode: Settings ^> Personalization ^> Colors.)
timeout /t 6 >nul
exit /b 0

:fail
echo.
echo Installation did not finish.
pause
exit /b 1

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
