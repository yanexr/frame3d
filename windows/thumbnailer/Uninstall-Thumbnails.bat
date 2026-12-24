@echo off
setlocal
powershell -NoProfile -ExecutionPolicy Bypass -File "%~dp0install-windows-thumbnails.ps1" -Uninstall -DllPath "%~dp0frame3d_thumb.dll" %*
echo.
pause
