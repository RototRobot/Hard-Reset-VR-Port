#pragma once
// A body for the player, whom the original game never shows: hands, arms or
// all of it. The model is Redux's own, taken out of the player's copy by
// hrvr_get_body.exe (src/body_tool) into HardResetVR\body, or the one that
// comes with the mod, in HardResetVR\body_free.

#include "vr_math.h"
#include "vr_session.h"

#include <d3d9.h>

namespace hrvr
{
    // What the gun is doing in a frame the game thread has made.
    struct HeldGun
    {
        bool there;         // a gun is in the hand
        Mat gun;            // the gun's model in the world: right, forward, up
        float grip[3];      // where the hand holds it: weapon_scale goes about this
        bool palm_ok[2];
        Mat palm[2];        // tracking space
        float scale;        // the gun's size

        // The one who holds it, in the world.
        bool third;         // seen from outside, see third_person.h
        float feet[3];
        float velocity[2];  // metres a second
        bool in_air, dead;
        float facing;       // which way it aims, radians to the left of +y
        float nod;          // and how far up
        float ducked;       // how much lower than standing its eyes are
    };

    // The files are there: any model's, and those from Redux.
    bool arms_found();
    bool arms_own();
    // Render thread, once a frame before the eyes: where all bones go.
    // `base` is where tracking space is in the world.
    void arms_frame(IDirect3DDevice9* dev, const HeldGun& held, const Mat base,
                    const VrView& v);
    void arms_off();
    bool arms_shown();
    // Into the engine's pass of normals or of colours, before its first draw.
    void arms_draw(IDirect3DDevice9* dev, bool colours, const Mat view, const Mat view_proj);
    void arms_release();
}
