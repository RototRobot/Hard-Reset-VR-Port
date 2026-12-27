#pragma once
// Questions to the game's scripts (Squirrel 2.2).

namespace hrvr
{
    // Game thread, in play. Which modes of the two weapons the player has, a
    // bit each: CLN 0 to 4, NRG 5 to 9. -1 = could not be told.
    // `weapon`: the slot of the gun that is drawn, from 1; 0 = none, or not told.
    int script_owned(int* weapon);
}
