#pragma once
// The settings menu: a Dear ImGui window on a panel in the room, worked with
// either hand. Changes apply at once and go straight into hrvr.ini.

#include "vr_session.h"

namespace hrvr
{
    // Open: the game gets nothing from the controllers.
    bool menu_open();
    void menu_toggle();
    // The vignette's slider is being dragged: show it.
    bool menu_vignette();
    // The pause button was tapped, for as long as the game needs to see it.
    bool menu_pause_pressed();
    // Render thread, once per frame, with the poses the eyes were drawn with.
    // Reads the buttons that open and close it; true when there is a panel.
    bool menu_frame(IDirect3DDevice9* dev, const VrView& v);

    struct MenuPanel
    {
        IDirect3DTexture9* picture;     // premultiplied alpha
        float corner[4][3];             // TL, TR, BL, BR in tracking space
        float laser[2][3];              // from the hand to where it points
        bool has_laser, hit;
        bool alone;                     // nothing else is to be seen
    };
    const MenuPanel& menu_panel();
    // The mod's name and number for the game's main menu, into the panel. The
    // menu's middle, half width and half height, and how far off it is.
    bool menu_label(IDirect3DDevice9* dev, const float* c, const float* x, const float* y,
                    float far_off);
    void menu_release();
}
