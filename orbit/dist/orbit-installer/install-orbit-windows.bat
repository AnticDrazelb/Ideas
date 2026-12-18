@echo off
rem Install ORBIT on an iPod nano 2G running Rockbox: double-click this.
powershell -NoProfile -ExecutionPolicy Bypass -File "%~dp0install-orbit.ps1" %*
echo.
pause
