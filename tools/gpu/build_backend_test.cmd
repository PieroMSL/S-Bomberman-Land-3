@echo off
setlocal
for /f "usebackq delims=" %%I in (`"C:\Program Files (x86)\Microsoft Visual Studio\Installer\vswhere.exe" -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath`) do set "TASK_GPU_VS=%%I"
if not defined TASK_GPU_VS exit /b 2
call "%TASK_GPU_VS%\Common7\Tools\VsDevCmd.bat" -arch=x64 -host_arch=x64
if errorlevel 1 exit /b 3
"%TASK_GPU_VS%\Common7\IDE\CommonExtensions\Microsoft\CMake\CMake\bin\cmake.exe" --build "%~dp0..\..\native\build\tools" --target gs_backend_test --parallel 4
exit /b %errorlevel%
