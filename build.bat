@echo off
setlocal
rem Builds the Hard Reset VR d3d9 proxy (32-bit, static CRT).
set "ROOT=%~dp0"
set "OUT=%ROOT%build"
if not exist "%OUT%" mkdir "%OUT%"
call "%ROOT%msvc.bat"
if errorlevel 1 exit /b 1
set SRC="%ROOT%src\proxy\*.cpp" "%ROOT%src\common\*.cpp" "%ROOT%src\re\*.cpp" "%ROOT%src\vr\*.cpp"
set INC=/I"%ROOT%third_party\imgui" /I"%ROOT%third_party\openxr\include" /I"%ROOT%third_party\openvr\headers" /I"%ROOT%dxvk-hrvr\include\vulkan\include" /I"%ROOT%dxvk-hrvr\src\d3d9"
del /q "%OUT%\*.obj" 2>nul
cl /nologo /MP /c %INC% /EHsc /MT /O2 /W4 /std:c++17 /DWIN32 /DNDEBUG /D_CRT_SECURE_NO_WARNINGS /Fo"%OUT%\\" %SRC%
if errorlevel 1 (echo BUILD FAILED: compile & exit /b 1)
cl /nologo /MP /c /I"%ROOT%third_party\imgui" /EHsc /MT /O2 /W0 /std:c++17 /DWIN32 /DNDEBUG /Fo"%OUT%\\" "%ROOT%third_party\imgui\*.cpp"
if errorlevel 1 (echo BUILD FAILED: imgui & exit /b 1)
rem Not linking d3d9.lib: this DLL is d3d9.dll.
link /nologo /DLL /MACHINE:X86 /DEF:"%ROOT%src\proxy\d3d9.def" /OUT:"%OUT%\d3d9.dll" "%OUT%\*.obj" dxguid.lib user32.lib gdi32.lib kernel32.lib advapi32.lib setupapi.lib hid.lib "%ROOT%third_party\openxr\lib\win32\openxr_loader.lib" delayimp.lib /DELAYLOAD:openxr_loader.dll
if errorlevel 1 (echo BUILD FAILED: link & exit /b 1)
if not exist "%OUT%\launcher" mkdir "%OUT%\launcher"
cl /nologo /EHsc /MT /O2 /W4 /std:c++17 /D_CRT_SECURE_NO_WARNINGS /I"%ROOT%third_party\openvr\headers" /Fo"%OUT%\launcher\\" /Fe"%OUT%\hrvr_launcher.exe" "%ROOT%src\launcher\*.cpp" /link /MACHINE:X86 /SUBSYSTEM:WINDOWS user32.lib shell32.lib kernel32.lib
if errorlevel 1 (echo BUILD FAILED: launcher & exit /b 1)
echo Built: %OUT%\d3d9.dll and hrvr_launcher.exe
exit /b 0
