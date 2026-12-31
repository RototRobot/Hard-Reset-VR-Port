#pragma once
// The high visibility crosshair, for both games: the game's own shape, but in
// one bright colour, a little thicker and with a dark edge around it. The shape
// is drawn several times, each a little to the side: first dark, then bright.

#include "../common/config.h"

namespace hrvr
{
    // To the side, on the eye's picture from -1 to 1. The last is the shape in
    // its own place.
    struct CrossCopy { float x, y; bool dark; };
    const CrossCopy kCrossCopies[] = {
        { -0.0036f, 0, true }, { 0.0036f, 0, true }, { 0, -0.0036f, true }, { 0, 0.0036f, true },
        { -0.0026f, -0.0026f, true }, { 0.0026f, -0.0026f, true },
        { -0.0026f, 0.0026f, true }, { 0.0026f, 0.0026f, true },
        { -0.0009f, -0.0009f, false }, { 0.0009f, -0.0009f, false },
        { -0.0009f, 0.0009f, false }, { 0.0009f, 0.0009f, false },
        { 0, 0, false } };
    const int kCrossCount = sizeof(kCrossCopies) / sizeof(kCrossCopies[0]);

    const char* const kCrossNames[] = { "Off", "Green", "Yellow", "Cyan", "White" };
    const int kCrossLooks = sizeof(kCrossNames) / sizeof(kCrossNames[0]);

    // For the shader: the colour, and how much more solid than the game's.
    inline const float* cross_colour(bool dark)
    {
        static const float colours[kCrossLooks][4] = {
            { 0, 0, 0, 2 }, { 0.1f, 1, 0.1f, 3 }, { 1, 0.95f, 0, 3 }, { 0, 1, 1, 3 }, { 1, 1, 1, 3 } };
        const int look = config().bright_cross;
        return colours[dark || look < 0 || look >= kCrossLooks ? 0 : look];
    }
}
