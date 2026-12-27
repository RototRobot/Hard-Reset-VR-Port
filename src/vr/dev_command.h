#pragma once
// For tests. With `[developer] command_file = 1`, a line in hrvr_command.txt
// beside the game is run like one of the game's key bindings and the file is
// removed (`point X Y` moves fake_point,
// `gun YAW PITCH TRIGGER [B]` and `off X Y Z GRIP [X [TRIGGER]]` the simulated hands). What the game's scripts print then goes into the log.

namespace hrvr
{
    // Every frame, menus and loading screens included.
    void dev_watch();
    // On the game's thread, as often as it likes.
    void dev_command_frame(void (*run)(const char* line));
    // The same for one line from any thread.
    void dev_queue(const char* line);
    // Every gun and gun upgrade, without the game's buying (no achievements).
    // Off gives back what was owned, which is kept in hrvr.ini meanwhile.
    void dev_all_weapons(bool on);
}
