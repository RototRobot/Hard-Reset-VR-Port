#pragma once
#include "vr_math.h"

namespace hrvr
{
    // The player's body follows the head through the room: the step still
    // missing is added to the speed the game gives the body, so walls, stairs
    // and drops are the game's own business, and what the body really did is
    // taken off the head's distance from it. Metres are the game's.

    // Once per frame with the gun in hand, after any turn of the room.
    // `heading`: where tracking space faces, radians.
    void room_frame(const Mat head, float heading, unsigned recentres);
    // No gun in hand: the body is left alone. Once true after it walked: the
    // room's middle then belongs under the head, or the body is left behind.
    bool room_stop();
    bool room_active();
    // What the body has already walked, for a body now at `body`: the room's
    // middle is this far behind it.
    void room_walked(const float body[3], float out[2]);
    // The body's share of all it walked after the head, for smooth_walk.h: what is
    // shown late of the one has to be shown as late of the other.
    void room_steps(float out[2]);

    // Before a step of the physics: `v` is the speed about to be set, `at` the
    // body's place, `dt` the length of the step, 0 for none. `ground` says
    // whether there is any under a place.
    void room_push(float* v, const float* at, float dt, bool (*ground)(const float*));
    // After it: the body's speed without our part.
    void room_result(const float* at, const float* v, float* out);
}
