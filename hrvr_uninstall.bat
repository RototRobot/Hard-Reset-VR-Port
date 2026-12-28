@echo off
rem Takes the VR mod out of the game folder this file is in.
cd /d "%~dp0"
if not exist "hrvr_launcher.exe" (echo The VR mod is not in this folder. & pause & exit /b 1)
"%SystemRoot%\System32\tasklist.exe" /fi "imagename eq hardreset_vr.exe" 2>nul | "%SystemRoot%\System32\find.exe" /i "hardreset_vr.exe" >nul && (echo Please quit the game first. & pause & exit /b 1)
for %%F in (d3d9.dll d3d9_dxvk.dll openxr_loader.dll openvr_api.dll hrvr_launcher.exe hrvr_get_body.exe hardreset_vr.exe hrvr_actions.json hrvr_buttons.json hrvr.installed bindings_holographic_controller.json bindings_hpmotioncontroller.json bindings_knuckles.json bindings_oculus_touch.json bindings_frame_controller.json bindings_buttons_hp.json) do if exist "%%F" del /q "%%F"
echo The VR mod is removed. hrvr.ini, the logs and the HardResetVR folder can be deleted by hand.
pause
