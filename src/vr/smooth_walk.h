#pragma once

namespace hrvr
{
    // The physics moves the player 60 times a second, whatever the headset
    // does, so walking came in jerks. This gives a place between the last two
    // of its steps, by the time that has really passed: half a step behind on
    // average, and only for what the body does. The head is never touched.

    struct StepClock
    {
        float left;     // seconds since the last step; before it, when negative
        float length;   // of a step
        int steps;      // in this frame, which can be none
        unsigned long long frame;   // another number each frame
    };

    // As often a frame as one likes. `now`: where the physics has the body.
    // `carried`: it stands on something that moves, which comes in the same
    // steps, so it had better stay with that.
    // Two more numbers come along, for room_steps().
    void smooth_walk(const float now[5], const StepClock& clock, bool carried, float out[5]);
    // The body is another one, or not moved by the physics.
    void smooth_walk_stop();
}
