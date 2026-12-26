#pragma once
// The controllers as the Xbox pad the game already supports: its own button
// layout, prompts and menus then work. The game's imports of XInputGetState
// and XInputSetState are replaced; a real pad still works beside it.

namespace hrvr
{
    bool pad_install();
    // Once per frame. The game looks for a pad only when it starts and when
    // Windows reports a device, so controllers that wake later are announced.
    void pad_frame();
    // Nothing held now reaches the game until all of it has been let go.
    void pad_hold();
}
