@echo off
setlocal
set "VSLANG=1033"
set "TASK_VS="
for /f "usebackq delims=" %%I in (`"C:\Program Files (x86)\Microsoft Visual Studio\Installer\vswhere.exe" -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath`) do set "TASK_VS=%%I"
if not defined TASK_VS exit /b 2
call "%TASK_VS%\Common7\Tools\VsDevCmd.bat" -arch=x64 -host_arch=x64
if errorlevel 1 exit /b 3
set "PATH=%TASK_VS%\Common7\IDE\CommonExtensions\Microsoft\CMake\CMake\bin;%TASK_VS%\Common7\IDE\CommonExtensions\Microsoft\CMake\Ninja;%PATH%"
set "TASK_GAME_ARGS="
set "TASK_PGS_ARGS="
if exist "%~dp0..\..\vendor_research\parallel-gs\CMakeLists.txt" set "TASK_PGS_ARGS=-DPS2X_ENABLE_PARALLEL_GS=ON"
set "TASK_BUILD_TARGET=ps2_runtime"
if "%~1"=="game" (
    set TASK_GAME_ARGS=-DPS2X_GAME_GENERATED_DIR="%~dp0generated\main_native" -DPS2X_GAME_MAIN="%~dp0game_main.cpp" -DPS2X_GAME_BANKS_DIR="%~dp0generated\banks"
    set "TASK_BUILD_TARGET=ps2EntryRunner"
)
if "%~2"=="rebuild" goto build
cmake -S "%~dp0vendor\PS2Recomp" -B "%~dp0build\tools" -G Ninja -DCMAKE_BUILD_TYPE=Release -DPS2X_BUILD_RUNTIME=ON -DPS2X_BUILD_STUDIO=OFF -DPS2X_BUILD_TEST=OFF -DPS2X_ENABLE_DEBUG_UI=OFF -DPS2X_ENABLE_AGRESSIVE_LOGS=OFF -DPS2X_ENABLE_FFMPEG=ON %TASK_GAME_ARGS% %TASK_PGS_ARGS% "-DFETCHCONTENT_SOURCE_DIR_PARALLEL_GS=%~dp0..\..\vendor_research\parallel-gs"
if errorlevel 1 exit /b 4
:build
cmake --build "%~dp0build\tools" --target %TASK_BUILD_TARGET% --parallel 4
exit /b %errorlevel%
