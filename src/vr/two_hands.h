#pragma once
// Holding the gun with both hands: the off hand's grip takes hold of it
// anywhere along the barrel, and from then on the line between the two hands
// aims it. The wrist only rolls it.

#ifdef HRVR_D3D11       // Hard Reset Redux
#include "../redux/redux.h"
#else
#include "vr_session.h"
#endif

namespace hrvr
{
    // Render thread, once per headset frame, before the poses are given out:
    // turns the gun hand's.
    void two_hands_frame(VrView& v, const VrInput& in);
    // The off hand's grip is on the gun: it means nothing else until let go.
    bool two_hands_grip();

    enum class OffHand { Hidden, Away, Near };
    // How the off hand is to be drawn.
    OffHand two_hands_state();
}
