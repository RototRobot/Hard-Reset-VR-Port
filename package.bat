@echo off
setlocal enabledelayedexpansion
rem package.bat VERSION   makes both release zips from what is built:
rem   release\HardResetExtendedVR-VERSION.zip   the original game
rem   release\HardResetReduxVR-VERSION.zip      Hard Reset Redux
if "%~1"=="" (echo Usage: package.bat VERSION & exit /b 1)
set "ROOT=%~dp0"
findstr /c:"HRVR_VERSION \"%~1\"" "%ROOT%src\common\version.h" >nul || (echo ERROR: src\common\version.h has another number, change it and build & exit /b 1)
for %%N in (HardResetExtendedVR HardResetReduxVR) do (
    if exist "%ROOT%release\%%N-%~1" (echo ERROR: release\%%N-%~1 is already there & exit /b 1)
    if exist "%ROOT%release\%%N-%~1.zip" (echo ERROR: release\%%N-%~1.zip is already there & exit /b 1)
)

set "OUT=%ROOT%release\HardResetExtendedVR-%~1"
call :common || exit /b 1
for %%F in (build\d3d9.dll build\hrvr_launcher.exe dist\d3d9_dxvk.dll third_party\openxr\bin\win32\openxr_loader.dll third_party\openvr\bin\win32\openvr_api.dll hrvr.ini hrvr_uninstall.bat) do copy /y "%ROOT%%%F" "%OUT%\" >nul || (echo ERROR: %%F & exit /b 1)
copy /y "%ROOT%dxvk-hrvr\LICENSE" "%OUT%\HardResetVR\licences\DXVK.txt" >nul || exit /b 1
copy /y "%ROOT%build\body_tool\hrvr_get_body.exe" "%OUT%\" >nul || (echo ERROR: hrvr_get_body.exe & exit /b 1)
copy /y "%ROOT%build\body_tool\hrvr_body_helper.dll" "%OUT%\HardResetVR\" >nul || (echo ERROR: hrvr_body_helper.dll & exit /b 1)
mkdir "%OUT%\HardResetVR\body_free" || exit /b 1
for %%F in (body.bin skin_d.dds skin_n.dds skin_s.dds skin_e.dds LICENCE.txt) do copy /y "%ROOT%assets\body_free\%%F" "%OUT%\HardResetVR\body_free\" >nul || (echo ERROR: body_free\%%F & exit /b 1)
copy /y "%ROOT%assets\moves.bin" "%OUT%\HardResetVR\" >nul || (echo ERROR: moves.bin & exit /b 1)
call :zip || exit /b 1

set "OUT=%ROOT%release\HardResetReduxVR-%~1"
call :common || exit /b 1
for %%F in (build\redux\XINPUT9_1_0.dll build\redux\hrvr_buttons.exe third_party\openxr\bin\x64\openxr_loader.dll third_party\openvr\bin\x64\openvr_api.dll) do copy /y "%ROOT%%%F" "%OUT%\" >nul || (echo ERROR: %%F & exit /b 1)
copy /y "%ROOT%hrvr_redux.ini" "%OUT%\hrvr.ini" >nul || exit /b 1
copy /y "%ROOT%hrvr_uninstall_redux.bat" "%OUT%\hrvr_uninstall.bat" >nul || exit /b 1
call :zip || exit /b 1
exit /b 0

:common
mkdir "%OUT%\HardResetVR\licences" || exit /b 1
copy /y "%ROOT%input\actions.json" "%OUT%\hrvr_actions.json" >nul || exit /b 1
copy /y "%ROOT%input\buttons.json" "%OUT%\hrvr_buttons.json" >nul || exit /b 1
copy /y "%ROOT%input\bindings_*.json" "%OUT%\" >nul || exit /b 1
for %%F in (README.md LICENSE NOTICE THIRD_PARTY_NOTICES.md) do copy /y "%ROOT%%%F" "%OUT%\HardResetVR\" >nul || exit /b 1
copy /y "%ROOT%third_party\openvr\LICENSE" "%OUT%\HardResetVR\licences\OpenVR.txt" >nul || exit /b 1
copy /y "%ROOT%third_party\openxr\LICENSE" "%OUT%\HardResetVR\licences\OpenXR.txt" >nul || exit /b 1
copy /y "%ROOT%third_party\openxr\COPYING.adoc" "%OUT%\HardResetVR\licences\OpenXR-COPYING.adoc" >nul || exit /b 1
copy /y "%ROOT%third_party\imgui\LICENSE.txt" "%OUT%\HardResetVR\licences\DearImGui.txt" >nul || exit /b 1
exit /b 0

:zip
"%SystemRoot%\System32\tar.exe" -a -c -f "%OUT%.zip" -C "%OUT%" * || exit /b 1
echo Made %OUT%.zip
exit /b 0
