#pragma once
// Playing with a gamepad instead of the VR controllers, in both games. The
// gun hand then has a pose made up here: it holds the gun where the head
// looks, or where the gamepad's gyro turns it. All that goes by the hand
// (shots, crosshair, real steps, height) works as with a controller.
//
// Xbox pads come from XInput. PlayStation pads (DualShock 4, DualSense) are
// read here as they are, for XInput knows neither them nor any gyro.

#include "vr_math.h"

#include "../common/config.h"

namespace hrvr
{
    struct Gamepad                      // as XINPUT_GAMEPAD
    {
        unsigned short buttons;
        unsigned char left_trigger, right_trigger;
        short lx, ly, rx, ry;
    };
    struct GamepadPacket { unsigned long packet; Gamepad pad; };    // XINPUT_STATE
    typedef unsigned long(__stdcall* GamepadGet)(unsigned long, GamepadPacket*);

    // Once. `get` is the system's XInputGetState.
    void gamepad_start(GamepadGet get);
    // A PlayStation pad as an Xbox one, while there is no real one of those.
    bool gamepad_direct(Gamepad* out);
    void gamepad_rumble(unsigned short strong, unsigned short weak);

    // The gamepad was the last thing used, and has the gun.
    bool gamepad_on();
    bool gamepad_connected();
    bool gamepad_gyro();                // one that can tell how it is turned
    Gamepad gamepad_state();
    float gamepad_turn();               // the right stick sideways, -1 to 1
    float gamepad_walk();               // how far the left one is pushed, 0 to 1

    // Headset thread, once a frame. `vr_used`: a VR controller is being used.
    // What the pad asks of the mod:
    enum { GamepadMenu = 1, GamepadRecentre = 2 };
    int gamepad_frame(bool vr_used);
    // The hand that holds the gun, for a head in recentred tracking space;
    // and the same one pointing at the mod's own menu.
    void gamepad_hand(const Mat head, unsigned recentres, Mat hand, Mat point);

    // Shots at an angle of their own are for how a controller lies in the hand.
    inline bool shots_apart() { return config().crosshair_free && !gamepad_on(); }

    // Any use of these VR controllers.
    template <class Input> bool vr_input_used(const Input& in)
    {
        bool used = false;
        for (int h = 0; in.active && h < 2; ++h)
            used = used || in.primary[h] || in.secondary[h] || in.click[h] || in.menu[h] ||
                   in.trigger[h] > 0.4f || in.squeeze[h] > 0.6f ||
                   in.stick[h][0] * in.stick[h][0] + in.stick[h][1] * in.stick[h][1] > 0.16f;
        return used;
    }

    // The pad as the gun hand's controller, for the mod's own menu.
    template <class Input> Input gamepad_menu_input()
    {
        const Gamepad p = gamepad_state();
        const int hand = config().left_handed ? 0 : 1;
        Input in{};
        in.active = true;
        in.trigger[hand] = p.right_trigger / 255.0f;
        in.primary[hand] = (p.buttons & 0x1000) != 0;       // A
        in.secondary[hand] = (p.buttons & 0x2000) != 0;     // B
        in.stick[hand][1] = p.ry / 32767.0f;
        return in;
    }
}
