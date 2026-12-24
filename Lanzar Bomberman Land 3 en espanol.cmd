@echo off
setlocal
powershell.exe -NoProfile -ExecutionPolicy Bypass -File "%~dp0tools\launch_game.ps1" -Idioma es %*
set "BL3_RESULT=%ERRORLEVEL%"
if not "%BL3_RESULT%"=="0" pause
exit /b %BL3_RESULT%
