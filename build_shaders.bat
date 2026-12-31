@echo off
setlocal
rem Only needed after a change to src\vr\shaders: writes post_ps.h.
call "%~dp0msvc.bat"
if errorlevel 1 exit /b 1
fxc /nologo /T ps_2_b /E main /O3 /Vn kPostShader /Fh "%~dp0src\vr\shaders\post_ps.h" "%~dp0src\vr\shaders\post.hlsl"
if errorlevel 1 exit /b 1
fxc /nologo /T ps_2_b /E main /O3 /Vn kBlurShader /Fh "%~dp0src\vr\shaders\blur_ps.h" "%~dp0src\vr\shaders\blur.hlsl"
if errorlevel 1 exit /b 1
fxc /nologo /T ps_3_0 /E main /O3 /Vn kCrossShader /Fh "%~dp0src\vr\shaders\cross_ps.h" "%~dp0src\vr\shaders\cross.hlsl"
if errorlevel 1 exit /b 1
fxc /nologo /T vs_3_0 /E place /O3 /Vn kArmsPlace /Fh "%~dp0src\vr\shaders\arms_vs.h" "%~dp0src\vr\shaders\arms.hlsl"
if errorlevel 1 exit /b 1
fxc /nologo /T ps_3_0 /E normals /O3 /Vn kArmsNormals /Fh "%~dp0src\vr\shaders\arms_normals_ps.h" "%~dp0src\vr\shaders\arms.hlsl"
if errorlevel 1 exit /b 1
fxc /nologo /T ps_3_0 /E colours /O3 /Vn kArmsColours /Fh "%~dp0src\vr\shaders\arms_colours_ps.h" "%~dp0src\vr\shaders\arms.hlsl"
