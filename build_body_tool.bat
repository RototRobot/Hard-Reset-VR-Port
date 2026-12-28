@echo off
setlocal
rem Builds hrvr_get_body.exe and its helper (64-bit, static CRT).
set "ROOT=%~dp0"
set "OUT=%ROOT%build\body_tool"
if not exist "%OUT%" mkdir "%OUT%"
call "%ROOT%msvc.bat" x64
if errorlevel 1 exit /b 1
cl /nologo /LD /EHsc /MT /O2 /W4 /Fm"%OUT%\\helper.map" /std:c++17 /DNDEBUG /D_CRT_SECURE_NO_WARNINGS /Fo"%OUT%\\" /Fe"%OUT%\hrvr_body_helper.dll" "%ROOT%src\body_tool\helper.cpp" /link user32.lib
if errorlevel 1 (echo BUILD FAILED: helper & exit /b 1)
cl /nologo /EHsc /MT /O2 /W4 /std:c++17 /DUNICODE /D_UNICODE /DNDEBUG /D_CRT_SECURE_NO_WARNINGS /Fo"%OUT%\\" /Fe"%OUT%\hrvr_get_body.exe" "%ROOT%src\body_tool\main.cpp" /link /SUBSYSTEM:WINDOWS /MANIFEST:EMBED user32.lib shell32.lib ole32.lib advapi32.lib comctl32.lib
if errorlevel 1 (echo BUILD FAILED: tool & exit /b 1)
echo Built: %OUT%\hrvr_get_body.exe and hrvr_body_helper.dll
exit /b 0
