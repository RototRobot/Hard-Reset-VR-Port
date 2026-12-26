@echo off
setlocal enabledelayedexpansion
rem package.bat VERSION   makes release\HardResetVR-VERSION.zip from what is built
if "%~1"=="" (echo Usage: package.bat VERSION & exit /b 1)
set "ROOT=%~dp0"
set "NAME=HardResetVR-%~1"
set "OUT=%ROOT%release\%NAME%"
if exist "%OUT%" (echo ERROR: %OUT% is already there & exit /b 1)
if exist "%OUT%.zip" (echo ERROR: %OUT%.zip is already there & exit /b 1)
mkdir "%OUT%\HardResetVR\licences" || exit /b 1
for %%F in (build\d3d9.dll build\hrvr_launcher.exe dist\d3d9_dxvk.dll third_party\openxr\bin\win32\openxr_loader.dll third_party\openvr\bin\win32\openvr_api.dll hrvr.ini hrvr_uninstall.bat) do copy /y "%ROOT%%%F" "%OUT%\" >nul || (echo ERROR: %%F & exit /b 1)
copy /y "%ROOT%input\actions.json" "%OUT%\hrvr_actions.json" >nul || exit /b 1
copy /y "%ROOT%input\buttons.json" "%OUT%\hrvr_buttons.json" >nul || exit /b 1
copy /y "%ROOT%input\bindings_*.json" "%OUT%\" >nul || exit /b 1
for %%F in (README.md LICENSE NOTICE THIRD_PARTY_NOTICES.md) do copy /y "%ROOT%%%F" "%OUT%\HardResetVR\" >nul || exit /b 1
copy /y "%ROOT%dxvk-hrvr\LICENSE" "%OUT%\HardResetVR\licences\DXVK.txt" >nul || exit /b 1
copy /y "%ROOT%third_party\openvr\LICENSE" "%OUT%\HardResetVR\licences\OpenVR.txt" >nul || exit /b 1
copy /y "%ROOT%third_party\openxr\LICENSE" "%OUT%\HardResetVR\licences\OpenXR.txt" >nul || exit /b 1
copy /y "%ROOT%third_party\openxr\COPYING.adoc" "%OUT%\HardResetVR\licences\OpenXR-COPYING.adoc" >nul || exit /b 1
copy /y "%ROOT%third_party\imgui\LICENSE.txt" "%OUT%\HardResetVR\licences\DearImGui.txt" >nul || exit /b 1
"%SystemRoot%\System32\tar.exe" -a -c -f "%OUT%.zip" -C "%OUT%" * || exit /b 1
echo Made %OUT%.zip
