#pragma once
// Finding the gun's angle in the hand: a target some metres off, which the
// player aims at. That gives the gun's angle, from how the hand is held; or,
// with the crosshair uncoupled, the crosshair's, from where the barrel points.

#ifdef HRVR_D3D11       // Hard Reset Redux
#include "../redux/redux.h"
#else
#include "vr_session.h"
#endif

namespace hrvr
{
    void target_start();
    // The gun in the hand: it points where the controller does and these angles
    // more, and the palm that holds it is the controller's.
    void gun_in_hand(const Mat point, const float palm[3], int hand, float up, float right,
                     Mat out);

    bool target_on();
    // Ends it; without `keep` the angles are what they were.
    void target_stop(bool keep);
    // Once per frame. The target's middle, its axes and half its width, in
    // tracking space; `back` is the press of the button that closes menus.
    void target_frame(const VrView& v, const VrInput& in, bool back,
                      const float middle[3], const float right[3],
                      const float up[3], float half);
    // Draws it with Dear ImGui, on a square of this size.
    void target_build(float size);
}
