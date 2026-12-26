#pragma once
// Shared between the game and the button helper, under kButtonShare + the
// game's process id.

namespace hrvr
{
    struct ButtonShare
    {
        volatile long down;     // bit 0 left, bit 1 right
        volatile long beat;     // GetTickCount of the last reading
    };
    const wchar_t* const kButtonShare = L"Local\\hrvr_buttons_";
}
