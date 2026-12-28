#pragma once
// Playing from behind the player's character: over its shoulder at life size,
// or as a small figure on a table. The room then has a seat in the world, and
// a metre in it is so many of the game's. The character aims at what the hand
// (or the head, with a gamepad) points at.

#include "vr_math.h"

namespace hrvr
{
    enum { FirstPerson, Shoulder, Board };
    int third_person();                 // which of them the settings ask for
    float third_scale();                // the game's metres for one in the room

    // How far along the way from `from` to `to` something is, 0..1; `up`: how
    // level it is there, 1 = a floor. `who`: also characters, else only walls.
    typedef float (*ThirdCast)(const float from[3], const float to[3], bool who, float* up);

    // Once a frame: where the room's middle is, level and facing `heading`.
    // `eyes`: the character's.
    void third_seat(const float eyes[3], float heading, float dt, unsigned recentres,
                    ThirdCast cast, Mat base);
    // Somebody else is there now: found again by `who`, seen until it is not
    // told any more. `at`: the middle; `half`: half its width and its height.
    void third_foe(const void* who, const float at[3], const float half[2]);
    // What the character should aim at for this pointing pose in the world.
    void third_target(const Mat point, const float eyes[3], ThirdCast cast, float target[3]);
}
