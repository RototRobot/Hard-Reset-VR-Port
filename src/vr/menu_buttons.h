#pragma once
// The menu buttons of a Reverb G2 under SteamVR.
//
// SteamVR's OpenXR looks for them under a name the headset's driver does not
// have and drops them. OpenVR has them, but one process cannot be both, so
// hrvr_launcher.exe is started once more to read them there. Redux has no
// launcher of ours: there it is hrvr_buttons.exe.

namespace hrvr
{
    // Every frame. `needed`: this controller, on this runtime, lacks them.
    void menu_buttons_frame(bool needed, bool down[2]);
    // They are needed and do not come: something else has to pause.
    bool menu_buttons_missing();
}
