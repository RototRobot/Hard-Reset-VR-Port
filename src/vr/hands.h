#pragma once
// The gun in the player's hand.
//
// The player is a chain of transform nodes: body (yaw) > head (eye height,
// pitch) > camera, gun and the 3D gauge. We put the head node where the hand
// holds the gun. The gun, its shots and flashes and the game's own camera all
// follow, and the headset's view is anchored to the body instead.

#include "arms.h"
#include "vr_math.h"

namespace hrvr
{
    bool hands_install();

    // Game thread, before the camera reads its node: the body may have moved
    // since the hand was placed.
    void hands_before_camera(const unsigned char* camera);
    // Game thread, once the frame's camera is known: finds the player's nodes.
    // Returns whether the hand holds the gun, and then the frame the headset
    // is placed in (level, at the player's eyes).
    bool hands_frame(const unsigned char* camera, Mat base);
    // Where the gun is pointing: the crosshair goes there.
    bool hands_aim(float point[3]);
    // The player is seen from outside, see third_person.h.
    bool hands_third();
    // The health and ammo dial: its middle in the world, and its size.
    bool hands_dial(float at[3], float* size);
    // The gun and the hands in this frame, for the player's body.
    void hands_held(HeldGun& out);
    // On the barrel's line for a hand that points like this: so far ahead of
    // the game's eye point, and above the barrel's middle. A shot starts at
    // kBarrelStart.
    const float kBarrelStart = 0.35f;
    // The middle of the gun's handle, in the gun's axes from the game's eye, and
    // how far the palm is from that.
    const float kHandle[3] = { 0.18f, 0.30f, -0.33f };
    const float kHandleHalf = 0.018f;
    // The middle of the palm that holds the gun, from where v.hand is: right,
    // forward, up in the gun's axes, for `gun_x` and the others at rest.
    void palm_on_gun(int hand, float out[3]);
    void barrel_point(const Mat hand, float ahead, float above, float out[3]);
    // From the hand that holds the gun to the pose shots and crosshair go by:
    // the same, unless they have an angle of their own. The barrel's start
    // stays where it is.
    void shot_pose(const Mat hand, Mat out);
    // After the frame's snapshot: the next frame takes a new hand pose.
    void hands_next();
    // GetTickCount of the last snap turn; 0 = none yet.
    unsigned long hands_snapped();
}
