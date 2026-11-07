@echo off
setlocal
for /f "usebackq delims=" %%I in (`"C:\Program Files (x86)\Microsoft Visual Studio\Installer\vswhere.exe" -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath`) do set "TASK_GPU_VS=%%I"
if not defined TASK_GPU_VS exit /b 2
call "%TASK_GPU_VS%\Common7\Tools\VsDevCmd.bat" -arch=x64 -host_arch=x64
if errorlevel 1 exit /b 3
cl /nologo /EHsc /std:c++20 /O2 "%~dp0gs_sprite_probe.cpp" /Fo"%~dp0..\..\reports\gs_sprite_probe.obj" /Fe"%~dp0..\..\reports\gs_sprite_probe.exe"
exit /b %errorlevel%
