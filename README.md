# Hard Reset VR Mod

A VR mod for the original **Hard Reset** on Steam (app 98400): full stereo 3D, head tracking, and the gun
in your hand with motion controllers. It does **not** work with Hard Reset Redux.


[![License: Apache 2.0](https://img.shields.io/badge/License-Apache_2.0-blue.svg)](LICENSE)

> [!NOTE]
> **This mod was made with heavy AI (Claude) assistance.** I want to be upfront
> about that.

> [!IMPORTANT]
> **Windows may block this mod from running.**
>
> **Smart App Control** (Windows 11) refuses unsigned code outright. This mod is unsigned, so on a
> machine where SAC is enforced the game will start and the VR renderer will not load. SAC has no
> exclusion list; the only option is to turn it off:
> `Windows Security → App & browser control → Smart App Control → Off`.
>
> Ordinary antivirus may also object: a renderer DLL that patches the running game looks a lot like
> what malware does. An exclusion for the game folder fixes that.


## About the game
Hard Reset is a 2011 cyberpunk first-person shooter by the Polish studio Flying Wild Hog. You are Major Fletcher, a
soldier in Bezoar, the last human city, and the machines have got in. It is a fast, old-school shooter: big rooms, a lot
of robots, and scenery that explodes or electrocutes whatever stands near it. You carry two weapons, the CLN and the
NRG, and each one unfolds into several different guns as you upgrade it. The Extended Edition on Steam includes the
Exile expansion.

You need your own copy of the game: [Hard Reset on Steam](https://store.steampowered.com/app/98400).

## You need
- Hard Reset, original Steam version 1.51 (Extended Edition), installed and started once without the mod
- A PC VR headset with motion controllers that have sticks, through OpenXR or SteamVR
- A graphics card with Vulkan 1.3 and a current driver

## Install
**[Download the latest version here](https://github.com/RototRobot/Hard-Reset-VR-Port/releases)**: get the `HardResetVR` zip, not "Source code".
1. In Steam: right-click Hard Reset, Manage, Browse local files.
2. Extract everything in the zip into that folder, beside `hardreset.exe`. No original file is replaced.
3. Start through the launcher

**Steam:** right-click the game → Properties → Launch Options:

```
"C:\Program Files (x86)\Steam\steamapps\common\HardReset\hardreset_vr.exe" %command% 
```

Adjust the path if your library is elsewhere, then launch from Steam as usual.

**GOG:** start your VR runtime, then run `hardreset_vr.exe` from
the game folder.

The launcher makes `hardreset_vr.exe`, a copy of your own game program that may use more memory.
To remove the mod, run `hrvr_uninstall.bat` in the game folder. Saves are the game's own and stay.

### Optional: skip the intro videos
1. Quit the game and open its `data` folder.
2. Copy `data_10_misc.bin` to somewhere outside the game folder, as a backup.
3. Open `data_10_misc.bin` with [7-Zip](https://www.7-zip.org/) (right-click, 7-Zip, Open archive).
4. Inside it, go to `data\cs\` and delete `intro.lst`. Close 7-Zip.

To get the videos back, put your backup in place again, or let Steam verify the game's files.

### Optional: stop the administrator prompt at every start
> [!NOTE]
> **This prompt does not come from the mod.** The unmodded game does it too, and the mod never asks for administrator
> rights. You can leave it alone: the mod plays the same with the prompt as without it.

**Why it happens:** the first time a game starts, Steam runs its setup steps, then marks each one as done. Hard Reset's
DirectX step has a mistake in it: it points at the folder `redist\directx` instead of the installer inside. Windows cannot
run a folder, so the step fails, is never marked as done, and Steam asks for permission to try again at every start.

**To stop it:** start the game once, so that Steam has done its other setup step. Then right-click the Start button, open
**Terminal (Admin)** or **PowerShell (Admin)**, and run this line. It marks the DirectX step as done and changes nothing
else:

```powershell
reg add "HKLM\SOFTWARE\WOW6432Node\Valve\Steam\Apps\98400" /v directx /t REG_DWORD /d 1 /f
```

To undo it:

```powershell
reg delete "HKLM\SOFTWARE\WOW6432Node\Valve\Steam\Apps\98400" /v directx /f
```

## Controls (right-handed; left-handed mirrors the hands)
| Button | Does |
| --- | --- |
| Right trigger / left trigger | Fire / second fire |
| Left stick / right stick | Walk / turn |
| Left stick click, hold | Sprint; recentre the view |
| Right stick up, down | Next, previous weapon mode |
| Left grip / right grip | CLN / NRG weapon: tap takes it, hold for its modes, point with the turning stick |
| Left grip at the front of the gun | Hold the gun with both hands |
| A | Jump |
| B | Take the CLN weapon |
| X, hold | Way to the goal; quick save |
| Y, hold | PDA; objectives |
| Left menu button, hold | Pause; **VR settings** |
| Right menu button | Objectives |

The see-through cube is your other hand. It brightens where it can take hold of the gun.
VR settings, Gun page: hold the grip, press once to take and again to let go, or off.

**Does the gun not point where you aim?** Controllers sit differently in the hand. In VR settings, Gun page, choose
**Set it with a target**, aim at the target the way that feels right, and pull the trigger: the gun turns in your hand to
point there. The sliders below it are for fine tuning, and the three under "Where the hand holds it" only move the gun.

**Do the shots not leave along the barrel?** Tick **Uncouple crosshair** on the same page. Crosshair and shots then have
their own sliders, and the target moves only them: point the barrel at it and pull the trigger. The game goes on while the
target is up, so do it somewhere quiet.

In menus, point with the gun hand and pull the trigger. In VR settings either hand can point: pull its trigger to take
the pointer over, so that you can aim the gun while you adjust it. On controllers without a free menu button, X pauses.
Keyboard: Home recentres, End swaps the eyes.

VR settings has left-handed play, snap turning, the gun's angle and place, two-handed hold, HUD, render scale, vignette and the sprint blur.
Everything is saved in `hrvr.ini`, which has more.

## Tested with
HP Reverb G2 at 90 Hz through SteamVR. The frame rate follows the headset; 72, 120 and 144 Hz were only simulated.
Quest, Index and Steam Frame controllers have bindings nobody has tried yet: reports are very welcome.
Vive wands are not supported.

## Something wrong?
- Too slow: lower Render scale in VR settings, then the game's own shadow and post-processing options.
- No picture in the headset: start the headset software first. `hrvr.log` in the game folder says what it found.
- A report needs `hrvr.log`, your headset and controllers, and what you were doing.

## Thanks
- **Flying Wild Hog**, for making Hard Reset
- **Valve**, for SteamVR and OpenVR
- **The Khronos Group**, for OpenXR and Vulkan
- **Philip Rebohle, Joshua Ashton and everyone behind [DXVK](https://github.com/doitsujin/dxvk)**, which this mod's
  renderer is built on
- **Omar Cornut** and contributors, for [Dear ImGui](https://github.com/ocornut/imgui), which draws the VR settings menu
- **chreden**, for [TRAWindowed](https://github.com/chreden/trawindowed), whose Direct3D wrapper this one follows

Any mistakes in this mod are my own, not theirs.

## Licence
Apache 2.0, see `LICENSE` and `NOTICE`. Other people's work: `THIRD_PARTY_NOTICES.md`. No game data is included.
Hard Reset is a trademark of its owners, who have nothing to do with this mod.
