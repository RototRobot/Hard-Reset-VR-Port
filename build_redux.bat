@echo off
setlocal
rem Builds the Hard Reset Redux VR DLL (64-bit, static CRT).
set "ROOT=%~dp0"
set "OUT=%ROOT%build\redux"
if not exist "%OUT%" mkdir "%OUT%"
call "%ROOT%msvc.bat" x64
if errorlevel 1 exit /b 1
del /q "%OUT%\*.obj" 2>nul
set SRC="%ROOT%src\redux\*.cpp" "%ROOT%src\common\*.cpp" "%ROOT%src\vr\xr_runtime.cpp" "%ROOT%src\vr\ovr_runtime.cpp" "%ROOT%src\vr\vr_runtime.cpp" "%ROOT%src\vr\menu_buttons.cpp"
set INC=/I"%ROOT%third_party\openxr\include" /I"%ROOT%third_party\openvr\headers"
cl /nologo /MP /c %INC% /EHsc /MT /O2 /W4 /std:c++17 /DNDEBUG /DHRVR_D3D11 /D_CRT_SECURE_NO_WARNINGS /Fo"%OUT%\\" %SRC%
if errorlevel 1 (echo BUILD FAILED: compile & exit /b 1)
link /nologo /DLL /MACHINE:X64 /DEF:"%ROOT%src\redux\redux.def" /OUT:"%OUT%\XINPUT9_1_0.dll" "%OUT%\*.obj" dxguid.lib user32.lib kernel32.lib advapi32.lib "%ROOT%third_party\openxr\lib\x64\openxr_loader.lib" delayimp.lib /DELAYLOAD:openxr_loader.dll
if errorlevel 1 (echo BUILD FAILED: link & exit /b 1)
if not exist "%OUT%\buttons" mkdir "%OUT%\buttons"
cl /nologo /EHsc /MT /O2 /W4 /std:c++17 /DNDEBUG /D_CRT_SECURE_NO_WARNINGS /I"%ROOT%third_party\openvr\headers" /Fo"%OUT%\buttons\\" /Fe"%OUT%\hrvr_buttons.exe" "%ROOT%src\redux\buttons\main.cpp" "%ROOT%src\launcher\buttons.cpp" /link /MACHINE:X64 /SUBSYSTEM:WINDOWS user32.lib kernel32.lib
if errorlevel 1 (echo BUILD FAILED: buttons & exit /b 1)
echo Built: %OUT%\XINPUT9_1_0.dll and hrvr_buttons.exe
exit /b 0
