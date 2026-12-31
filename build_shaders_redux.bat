@echo off
setlocal
rem Only needed after a change to src\redux\shaders.
call "%~dp0msvc.bat" x64
if errorlevel 1 exit /b 1
fxc /nologo /T vs_5_0 /E vs /O3 /Vn kScreenVs /Fh "%~dp0src\redux\shaders\screen_vs.h" "%~dp0src\redux\shaders\screen.hlsl"
if errorlevel 1 exit /b 1
fxc /nologo /T ps_5_0 /E ps /O3 /Vn kScreenPs /Fh "%~dp0src\redux\shaders\screen_ps.h" "%~dp0src\redux\shaders\screen.hlsl"
if errorlevel 1 exit /b 1
fxc /nologo /T vs_5_0 /E vs /O3 /Vn kPostVs /Fh "%~dp0src\redux\shaders\post_vs.h" "%~dp0src\redux\shaders\post.hlsl"
if errorlevel 1 exit /b 1
fxc /nologo /T ps_5_0 /E blur_ps /O3 /Vn kPostBlurPs /Fh "%~dp0src\redux\shaders\post_blur_ps.h" "%~dp0src\redux\shaders\post.hlsl"
if errorlevel 1 exit /b 1
fxc /nologo /T ps_5_0 /E last_ps /O3 /Vn kPostLastPs /Fh "%~dp0src\redux\shaders\post_last_ps.h" "%~dp0src\redux\shaders\post.hlsl"
if errorlevel 1 exit /b 1
fxc /nologo /T ps_4_0 /E ps /O3 /Vn kCrossPs /Fh "%~dp0src\redux\shaders\cross_ps.h" "%~dp0src\redux\shaders\cross.hlsl"
if errorlevel 1 exit /b 1
for %%e in (ui panel) do (
    fxc /nologo /T vs_5_0 /E %%e_vs /O3 /Vn kMenu_%%e_vs /Fh "%~dp0src\redux\shaders\menu_%%e_vs.h" "%~dp0src\redux\shaders\menu.hlsl" || exit /b 1
    fxc /nologo /T ps_5_0 /E %%e_ps /O3 /Vn kMenu_%%e_ps /Fh "%~dp0src\redux\shaders\menu_%%e_ps.h" "%~dp0src\redux\shaders\menu.hlsl" || exit /b 1
)
