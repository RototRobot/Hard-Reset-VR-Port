#pragma once
// The body's animations: standing, walking, running, jumping and dying, from
// HardResetVR\moves.bin. They are turns away from rest by the bones' names, so
// that either body can play them. The body faces +y, its left is -x.

#include "vr_math.h"

#include <vector>

namespace hrvr
{
    // False without the file: the body then stands as it is at rest.
    bool moves_load(const std::vector<char>& file);
    // The skeleton that is to play them. `from`: its bones at rest, in the
    // model, parents first.
    void moves_fit(const char (*names)[33], const int* up, const Mat* from, int bones);

    struct Moving
    {
        float velocity[2];      // metres a second: to the right, ahead
        bool in_air, dead;
    };
    void moves_step(const Moving& m, float dt);
    void moves_restart();       // the body was away: no fading from before

    struct Bearing
    {
        float back;             // how much of the clip the back takes on, 0..1
        float twist;            // the chest's turn to the left of the hips, radians
        float lean;             // the chest forward, radians
        float nod;              // the head upwards, radians
    };
    // Where the bones are now, in the model.
    void moves_pose(const Mat* from, const Bearing& b, Mat* out);
}
