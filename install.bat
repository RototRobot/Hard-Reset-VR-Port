@echo off
setlocal enabledelayedexpansion
rem install.bat            put the proxy in the game folder
rem install.bat uninstall  take it out again
rem No original game file is changed.
set "ROOT=%~dp0"
set "GAME=C:\Program Files (x86)\Steam\steamapps\common\HardReset"
if not exist "!GAME!\hardreset.exe" (echo ERROR: hardreset.exe not found & exit /b 1)
if /i "%~1"=="uninstall" (
    if not exist "!GAME!\hrvr.installed" (echo Nothing of ours is installed. & exit /b 0)
    for %%F in (d3d9.dll d3d9_dxvk.dll openxr_loader.dll openvr_api.dll hrvr_launcher.exe hardreset_vr.exe hrvr_actions.json hrvr_buttons.json hrvr.installed) do if exist "!GAME!\%%F" del /q "!GAME!\%%F"
    del /q "!GAME!\bindings_holographic_controller.json" "!GAME!\bindings_hpmotioncontroller.json" "!GAME!\bindings_knuckles.json" "!GAME!\bindings_oculus_touch.json" "!GAME!\bindings_frame_controller.json" "!GAME!\bindings_buttons_hp.json" 2>nul
    echo Removed. hrvr.ini, logs and captures are left in place.
    exit /b 0
)
if not exist "!ROOT!build\d3d9.dll" (echo ERROR: run build.bat first & exit /b 1)
if exist "!GAME!\d3d9.dll" if not exist "!GAME!\hrvr.installed" (echo ERROR: a d3d9.dll that is not ours is already there & exit /b 1)
copy /y "!ROOT!build\d3d9.dll" "!GAME!\d3d9.dll" >nul || (echo ERROR: copy failed & exit /b 1)
copy /y "!ROOT!dist\d3d9_dxvk.dll" "!GAME!\" >nul || (echo ERROR: run build_dxvk.bat first & exit /b 1)
copy /y "!ROOT!third_party\openxr\bin\win32\openxr_loader.dll" "!GAME!\" >nul || exit /b 1
copy /y "!ROOT!third_party\openvr\bin\win32\openvr_api.dll" "!GAME!\" >nul || exit /b 1
copy /y "!ROOT!build\hrvr_launcher.exe" "!GAME!\" >nul || exit /b 1
copy /y "!ROOT!input\actions.json" "!GAME!\hrvr_actions.json" >nul || exit /b 1
copy /y "!ROOT!input\buttons.json" "!GAME!\hrvr_buttons.json" >nul || exit /b 1
copy /y "!ROOT!input\bindings_*.json" "!GAME!\" >nul || exit /b 1
echo installed by install.bat> "!GAME!\hrvr.installed"
if not exist "!GAME!\hrvr.ini" copy "!ROOT!hrvr.ini" "!GAME!\hrvr.ini" >nul
echo Installed into !GAME!
exit /b 0
