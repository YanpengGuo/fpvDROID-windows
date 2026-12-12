@echo off
title fpvDROID - fix WinUSB driver binding
echo ================================================================
echo  fpvDROID - rebind the RTL8812BU to WinUSB  [needs admin]
echo ================================================================
echo.
echo Symptom 1: opening the adapter says: no WinUSB interface.
echo Symptom 2: a USB 3 port shows USB 2 / 480 Mbit-s.
echo            The USB2 to USB3 switch makes the device re-enumerate,
echo            and Windows may hand it back to the Realtek net driver.
echo.
echo A UAC prompt will pop up - click Yes.
echo.
powershell.exe -NoProfile -ExecutionPolicy Bypass -File "%~dp0tools\fix-driver.ps1"
echo.
echo Log file: %~dp0tools\driver-fix.log
echo.
pause
