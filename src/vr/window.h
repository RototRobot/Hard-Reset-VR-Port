#pragma once
// The game believes its window is one eye in size; the real window is made
// to fit the monitor, and the menu mouse is scaled between the two.

#include <windows.h>

namespace hrvr
{
    bool window_install();
    // Render thread, each frame: sizes the window once per device.
    void window_fit(HWND wnd);
    void window_refit();
    // Menus: a controller points at (x, y) of the picture, 0..1, or away from
    // it (null). `click` is a mouse button: a pad button there would switch the
    // menu to picking with the pad. A moving mouse takes over.
    void window_point(const float* at, bool click);
    // Where the menu's cursor is, 0..1; false when there is none to show.
    bool window_cursor(float at[2]);
}
