@echo off
setlocal
rem Only needed after a change to src\vr\shaders: writes post_ps.h.
call "%~dp0msvc.bat"
if errorlevel 1 exit /b 1
fxc /nologo /T ps_2_b /E main /O3 /Vn kPostShader /Fh "%~dp0src\vr\shaders\post_ps.h" "%~dp0src\vr\shaders\post.hlsl"
if errorlevel 1 exit /b 1
fxc /nologo /T ps_2_b /E main /O3 /Vn kBlurShader /Fh "%~dp0src\vr\shaders\blur_ps.h" "%~dp0src\vr\shaders\blur.hlsl"
