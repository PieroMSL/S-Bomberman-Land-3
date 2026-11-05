@echo off
setlocal
call "D:\Visual Studio\Producto\Common7\Tools\VsDevCmd.bat" -arch=x64 -host_arch=x64
if errorlevel 1 exit /b 1
cl /nologo /std:c++20 /EHsc /O1 /MD /utf-8 /I"native\vendor\PS2Recomp\ps2xIOP\include" native\test_reverse_rpc.cpp native\build\tools\ps2xIOP\ps2_iop.lib /Fe:"reports\test_reverse_rpc.exe" /Fo:"reports\test_reverse_rpc.obj"
if errorlevel 1 exit /b 2
reports\test_reverse_rpc.exe
exit /b %errorlevel%
