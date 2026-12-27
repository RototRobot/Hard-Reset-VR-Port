#pragma once
// Weapons by grip. The off hand's grip is the first weapon (CLN), the gun
// hand's the second (NRG). A tap takes that weapon; held, a wheel shows its
// five modes, the turning stick points at one and letting go takes it. With
// `wheel_gun_hand` only the gun hand's grip has one, of the gun that is drawn.

#include "vr_session.h"

namespace hrvr
{
    // Render thread, once per frame. True while a wheel is to be seen;
    // `opened` for its first frame.
    bool wheel_frame(const VrInput& in, bool* opened);
    // The wheel into the current Dear ImGui frame, `size` pixels square.
    void wheel_build(float size);
    // The turning stick belongs to the wheel, until it is back in the middle.
    bool wheel_has_stick();
    // Which modes the player has, a bit each: CLN 0 to 4, NRG 5 to 9. Asked for
    // on the game's thread each time a grip is taken; until then all of them.
    bool wheel_asks();
    void wheel_owned(int modes);
    void wheel_drawn(int weapon);       // the gun in the hand, 1 or 2; then too
    // What was chosen, once: weapon 1 or 2, mode 1 to 5 or 0 for as it was.
    bool wheel_take(int* weapon, int* mode);
}
