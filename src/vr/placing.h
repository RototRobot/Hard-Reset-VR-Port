#pragma once
#include "vr_math.h"

namespace hrvr
{
    // The health and ammo dial on the wrist the settings name. `palm`, `ok`
    // and `look` (the head) are in tracking space, `at` and `turned` say where
    // the game has the dial from the eye (right, forward, up), and `base`
    // takes tracking space into the world. False: no such hand now.
    bool dial_on_wrist(const Mat palm[2], const bool ok[2], const Mat look, const float* at,
                       const Mat turned, const Mat base, Mat want);

    // The flat screen's place in tracking space: before the player as they
    // look when it comes up, and not moved while it stays. Once per picture.
    void stand_screen(const Mat head, bool valid, unsigned recentres, Mat out);
}
