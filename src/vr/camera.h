#pragma once
// The game thread's side of head tracking.
//
// Each frame CEntityCamera (vtable 0xA8DF64) updates its matrices (+64), the
// engine decides what is visible with them, and then copies them to the
// frame's snapshot for the render thread (+68). Between the two we turn the
// camera with the head and widen it to the lenses, so what the player looks
// at is not left out. Afterwards the game gets its own camera back: aiming
// and scripts never see the head.

#include "arms.h"
#include "vr_math.h"

namespace hrvr
{
    bool camera_install();
    // Is snapshot `index` to be drawn in 3D, and from which game camera
    // (camera to world, as the game had it)? `base` is the frame the headset
    // is placed in, `hands` whether that camera is the gun in the hand,
    // pointing at `aim`.
    // `menu`: half the width and height of the main menu's own view, as
    // tangents; 0 when it is not the main menu.
    bool camera_for_snapshot(unsigned index, Mat out, Mat base, bool* hands,
                             float* aim, float* menu);
    // Snapshot `index` has been drawn. While a level loads, and for a frame
    // when it saves, the engine draws old ones again without filling them.
    void camera_snapshot_drawn(unsigned index);
    // It is such an old one from play: the last picture should stay.
    bool camera_snapshot_old(unsigned index);
    // A loading screen is up, "press any key" included. The level already
    // runs behind that one.
    bool camera_loading();
    // The camera the head is applied to: level, unless level_horizon = 0.
    void camera_base(const Mat game, Mat out);
    // The same, whatever level_horizon says.
    void camera_level(const Mat game, Mat out);
    // Signs the scripts put on things in the world this frame (the Smartgun's
    // targets): where they are drawn on the flat screen, -1..1, and what on.
    struct Mark
    {
        float x, y, point[3];
    };
    const int kMarks = 8;
    int camera_marks(unsigned index, Mark out[kMarks]);
    // How many of the game's metres one in the room is: in third person.
    float camera_scale(unsigned index);
    // The gun in the hand in snapshot `index`; only when that has `hands`.
    const HeldGun& camera_held(unsigned index);
    // Playing, as opposed to a menu, a pause or a loading screen.
    bool camera_in_game();
    // The main menu is on, on the flat screen too.
    bool camera_main_menu();
}
