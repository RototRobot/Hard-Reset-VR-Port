@echo off
setlocal
rem Only needed after a change to src\redux\shaders.
call "%~dp0msvc.bat" x64
if errorlevel 1 exit /b 1
fxc /nologo /T vs_5_0 /E vs /O3 /Vn kScreenVs /Fh "%~dp0src\redux\shaders\screen_vs.h" "%~dp0src\redux\shaders\screen.hlsl"
if errorlevel 1 exit /b 1
fxc /nologo /T ps_5_0 /E ps /O3 /Vn kScreenPs /Fh "%~dp0src\redux\shaders\screen_ps.h" "%~dp0src\redux\shaders\screen.hlsl"
