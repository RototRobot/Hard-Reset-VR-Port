# Hard Reset VR Mod

A VR mod for **Hard Reset** (the original game, Extended Edition) and **Hard Reset Redux**: full stereo 3D, head
tracking, and the gun in your hand with motion controllers.

- Play from your character's eyes, **over the shoulder**, or as a **board game** in front of you
- **Motion controllers or a gamepad**, with gyro aiming on PlayStation gamepads
- See your **hands, arms or whole body**. The original game has none, so the mod brings its own character, or takes the one
  from your copy of Redux
- Two-handed weapons, a katana you swing (Redux), real steps in your room, left-handed play
- Everything is set in the headset, in the VR settings menu

Each game has its own download. Both have the same VR settings and nearly the same controls.

| Your game | Download | Made for |
| --- | --- | --- |
| Hard Reset (Extended Edition) | `HardResetExtendedVR` zip | Steam, version 1.51 |
| Hard Reset Redux | `HardResetReduxVR` zip | GOG or Steam, 64-bit |

The same Redux download works with GOG's and Steam's version. If a game update ever changes the program, the mod leaves it alone
and the game starts without VR; `hrvr.log` in the game folder then says so.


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

**Hard Reset Redux** is the 2016 remake of the same game: reworked levels and enemies, a dash, and a katana. In VR you swing the
katana with your arm.

You need your own copy of the game: [Hard Reset on Steam](https://store.steampowered.com/app/98400), or
Hard Reset Redux on [GOG](https://www.gog.com/game/hard_reset_redux) or
[Steam](https://store.steampowered.com/app/407810).

## You need
- One of the two games from the table above, installed and started once without the mod
- A PC VR headset, through OpenXR or SteamVR, with motion controllers that have sticks, or a gamepad
- Redux as well, only if you want its character in the original game. It is optional
- For the original game: a graphics card with Vulkan 1.3 and a current driver. Redux does not need Vulkan

## Install
**[Download the latest version here](https://github.com/RototRobot/Hard-Reset-VR-Port/releases)**: get the zip for your game,
not "Source code". The two zips do not work in each other's game.

### Hard Reset (Extended Edition)
1. In Steam: right-click Hard Reset, Manage, Browse local files.
2. Extract everything in the zip into that folder, beside `hardreset.exe`. No original file is replaced.
3. Start your headset software, then run `hrvr_launcher.exe` in that folder once. It makes `hardreset_vr.exe` and starts the game.
   From then on, start it like this:

**Steam:** right-click the game → Properties → Launch Options:

```
"C:\Program Files (x86)\Steam\steamapps\common\HardReset\hardreset_vr.exe" %command% 
```

Adjust the path if your library is elsewhere, then launch from Steam as usual.

**GOG:** start your VR runtime, then run `hardreset_vr.exe` from
the game folder.

`hardreset_vr.exe` is a copy of your own game program that may use more memory. If the game is ever updated, run
`hrvr_launcher.exe` once more.

### Hard Reset Redux
1. In GOG Galaxy: select Hard Reset Redux, the settings button beside Play, Manage installation, Show folder.
   In Steam: right-click Hard Reset Redux, Manage, Browse local files.
2. Extract everything in the zip into that folder, beside `hr.x64.exe`. No original file is replaced.
3. Start your headset software, then start the game as usual. There is no extra launcher.

To play without VR for a while, set `enabled = 0` under `[vr]` in `hrvr.ini`.

### Updating
Extract the new zip over the old files. To keep your settings, skip `hrvr.ini`: new settings start at their defaults. Saves
and a character taken from Redux are not touched.

### Optional, original game: play as the character from Redux
The mod comes with its own character, so you can skip this. If you own **Hard Reset Redux**, from **GOG or Steam**, the tool
`hrvr_get_body.exe` can copy its character from your own files. The download contains nothing from Redux.

1. Install Redux. It does not need a VR mod. With the Steam version, start Steam and sign in.
2. Quit both games, then run `hrvr_get_body.exe` in the **original** game's folder.
3. It shows where it found Redux. If that is wrong or it found nothing, choose **Choose the Redux folder** and pick the folder
   with `hr.x64.exe` in it.
4. Choose **Fetch the body**. Redux opens, goes to its main menu and closes by itself after a few seconds. Leave it alone meanwhile.
5. Start the original game. The character from Redux is now used. To change back: VR settings, **View and body** page, **Whose body**.

You only do this once. Nothing in Redux is changed. The files are in `HardResetVR\body`; delete that folder to be rid of them.
They come from the game, so please do not share them.

If it does not work:
- **"Another version":** the tool knows the current GOG and Steam versions of Redux. Update Redux and try again.
- **Redux does not open:** start it once yourself, quit it, and try again.
- **"The helper could not be started":** an antivirus program probably stopped it, because the tool reads the character out of
  the running game. An exclusion for both game folders fixes that.

### Removing the mod
Run `hrvr_uninstall.bat` in the game folder. Saves are the game's own and stay.

### Optional, original game: skip the intro videos
1. Quit the game and open its `data` folder.
2. Copy `data_10_misc.bin` to somewhere outside the game folder, as a backup.
3. Open `data_10_misc.bin` with [7-Zip](https://www.7-zip.org/) (right-click, 7-Zip, Open archive).
4. Inside it, go to `data\cs\` and delete `intro.lst`. Close 7-Zip.

To get the videos back, put your backup in place again, or let Steam verify the game's files.

### Optional, original game: stop the administrator prompt at every start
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

## Controls
| Button | Hard Reset | Redux, where it differs |
| --- | --- | --- |
| Right trigger / left trigger | Fire / second fire | |
| Left stick / right stick | Walk / turn | |
| Left stick click | Sprint | Dash, the way the stick is pushed |
| Left stick click, hold | Recentre the view | Either stick, held in without pushing it |
| Right stick click | | Flashlight |
| Right stick up, down | Next, previous weapon mode | |
| Left grip / right grip, tap | Take the CLN / NRG weapon | |
| Left grip / right grip, hold | That weapon's modes; point with the turning stick | One wheel with every weapon, katana in the middle |
| Other hand's grip at the front of the gun | Hold the gun with both hands | |
| A | Jump | Jump; use terminals |
| B | Change over to the other weapon | Hold: katana |
| X, hold | Way to the goal; quick save | |
| Y, hold | PDA; objectives | |
| Left menu button, hold | Pause; **VR settings** | |
| Both sticks clicked in, hold | **VR settings** | A short click pauses |
| Right menu button | Objectives | |

**Katana (Redux):** swing your arm, or pull a trigger. How hard you must swing and the angle of the blade are on the Katana page
of VR settings, which can also give you the katana from the start.

**Left-handed:** the gun, both triggers and both grips change hands. Sticks and buttons stay as in the table. Tick
**Swap sticks and buttons** to change those over too: right stick walks, left stick turns, and A, B trade places with X, Y.

The see-through cube is your other hand. It brightens where it can take hold of the gun.
Two-handed hold is on the Gun page: hold the grip, press once to take and again to let go, or off.

**Gamepad:** pick one up and it has the gun; use a VR controller and that has it again. The gun points where you look, or with
the gyro of a PlayStation 4 or 5 gamepad, where you turn the gamepad. Buttons are the game's own, plus: right stick click brings
the gun back to where you look (hold: recentre), and both sticks held in, or the PlayStation touchpad's click, opens VR settings.
It has its own page there.

**Your body:** choose what you see of yourself: nothing, hands, arms (original game only) or the whole body. In the original game
that is on the **View and body** page of VR settings, and starts with arms; in Redux it is on the Picture page, and starts with nothing.
If your free hand looks bent at the wrist, set **Wrist angle** on the same page.

**Third person:** VR settings, **View and body** page in the original game, **View** page in Redux.
- **Over the shoulder** puts you behind your character at full size.
- **Board game** makes the world a miniature in front of you, with the character 15 cm tall or whatever size you set.

In both, point with the gun hand (or look, with a gamepad) and the character aims there. Aim assist locks on to an enemy you
point near; its strength is on the same page.

**One weapon wheel instead of two:** tick **Weapon wheel on the gun hand only** under Controls in VR settings. The gun hand's
grip then shows the wheel (in the original game, of the weapon you hold), B changes weapons, and the other grip only takes hold of the gun.

**Does the gun not point where you aim?** Controllers sit differently in the hand. In VR settings, Gun page, choose
**Set it with a target**, aim at the target the way that feels right, and pull the trigger: the gun turns in your hand to
point there. The sliders below it are for fine tuning, and the three under
"Where the hand holds it" only move the gun: your hand stays where your controller has it.

**Do the shots not leave along the barrel?** Tick **Uncouple crosshair** on the same page. Crosshair and shots then have
their own sliders, and the target moves only them: point the barrel at it and pull the trigger. The game goes on while the
target is up, so do it somewhere quiet.

**Is the crosshair hard to see?** In VR settings, HUD and screen page, pick a colour under **High visibility crosshair**. It is then
drawn in that colour, thicker and with a dark edge around it.

In menus, point with the gun hand and pull the trigger. In VR settings either hand can point: pull its trigger to take
the pointer over, so that you can aim the gun while you adjust it. On controllers without a free menu button, X pauses.
Keyboard: Home recentres, Insert opens VR settings. In the original game End swaps the eyes.

**Health and ammo dial:** VR settings, HUD and screen page. Move it and size it in your view, or wear it on either wrist, turned to
your eyes or lying flat like a watch. Hands, arms and gun cover it when they are in front of it; tick
**Always on top** to have it show through them.

**Walking in your room** walks in the game too, on top of the stick. Walls still stop you, and you do not step off a high
edge by leaning over it. Off under Controls in VR settings: Real steps walk.

Walking is smoothed to your headset's refresh rate; the game itself moves you only 60 times a second.
Off under Controls in VR settings: Smooth walking.

**World scale and height** are separate: World scale changes how big the world looks, while your body, gun and dial
stay the same size. Player height lifts or lowers your eyes. Weapon scale is for the gun in your hand alone. Menus and
the PDA open where you are looking. In the original game, guns you do not have yet are grey in the weapon wheel.

VR settings also has left-handed play, snap turning, the gun's angle and place, two-handed hold, HUD, render scale, vignette and the sprint blur.
Everything is saved in `hrvr.ini`, which has more.

## Tested with
Both games with an HP Reverb G2 at 90 Hz through SteamVR. The frame rate follows the headset; 72, 120 and 144 Hz were only simulated.
Quest, Index and Steam Frame controllers have bindings nobody has tried yet: reports are very welcome.
Vive wands are not supported.

## Something wrong?
- The main menu shows the version and how the game reaches your headset (OpenXR or OpenVR). If something looks or behaves wrong, try the other one:
  VR settings, Picture page, **VR runtime**, then restart the game. If the one you chose does not start, the other is used.
- Too slow: lower Render scale in VR settings, then the game's own shadow and post-processing options.
- No picture in the headset: start the headset software first. `hrvr.log` in the game folder says what it found.
- Redux starts without VR and there is no `hrvr.log`: the zip's files are not beside `hr.x64.exe`, or Windows blocked the mod.
- Steam Frame, or controllers that act up: in Steam, open the game's controller settings and make sure it does not use a
  gamepad layout, and keep SteamVR up to date.
- A report needs which game you have, `hrvr.log`, your headset and controllers, and what you were doing.

## Thanks
- **Flying Wild Hog**, for making Hard Reset and Hard Reset Redux
- **Valve**, for SteamVR and OpenVR
- **The Khronos Group**, for OpenXR and Vulkan
- **Philip Rebohle, Joshua Ashton and everyone behind [DXVK](https://github.com/doitsujin/dxvk)**, which the
  original game's VR renderer is built on
- **Omar Cornut** and contributors, for [Dear ImGui](https://github.com/ocornut/imgui), which draws the VR settings menu
- **[Meshy](https://www.meshy.ai)**, with which the mod's own character and its animations were made
- **chreden**, for [TRAWindowed](https://github.com/chreden/trawindowed), whose Direct3D wrapper this one follows

Any mistakes in this mod are my own, not theirs.

## Licence
Apache 2.0, see `LICENSE` and `NOTICE`. The character model and its animations (`assets`) are not under that licence:
see `assets/body_free/LICENCE.txt`, in the download `HardResetVR\body_free\LICENCE.txt`. Other people's work: `THIRD_PARTY_NOTICES.md`. No game data is included.
Hard Reset is a trademark of its owners, who have nothing to do with this mod.
