#pragma once
// Hard Reset Redux: hr.x64.exe 1.1.3.0, which has no ASLR.

#include "../vr/vr_math.h"

#include <cstdint>

struct ID3D11Device;
struct ID3D11DeviceContext;
struct ID3D11Texture2D;

namespace hrvr
{
    // --- patch.cpp
    // The program is the version all addresses are for.
    bool patch_possible();
    // Sends one `call` of the game's to ours; false, and unchanged, when it
    // does not go to `was`.
    bool patch_call(uintptr_t at, uintptr_t was, void* to);
    // Changes a pointer in a table (a class's functions, an import).
    bool patch_pointer(uintptr_t at, void* to);
    bool patch_bytes(uintptr_t at, const void* was, const void* now, size_t size);

    // --- session.cpp: the headset
    struct ReduxView
    {
        bool valid;
        Mat head;           // head to recentred tracking space
        Mat eye[2];         // eye to head
        float tan[2][4];    // left, right, down, up
        bool hand_valid[2]; // left, right
        Mat hand[2];        // where it points (-Z), at the grip
    };
    void session_start();               // once, before the game has a picture
    bool session_active();
    bool session_failed();              // no headset: the game is left flat
    void session_eye_size(unsigned* w, unsigned* h);
    // Render thread: waits for the headset; the poses to draw this frame with.
    // `play`: in the world, not in front of the flat screen; `fresh`: a level
    // has just been loaded.
    ReduxView session_begin(ID3D11Device* dev, bool play, bool fresh);
    void session_end(ID3D11DeviceContext* ctx, ID3D11Texture2D* const eye[2]);
    ReduxView session_view();           // the newest poses, any thread
    void session_recentre();            // at the next frame
    // How far the two lenses together see from straight ahead, as tangents.
    void session_reach(const ReduxView& v, float* across, float* up);

    // --- camera.cpp: the game's camera
    // A sign the scripts put on something in the world (the Smartgun's
    // targets): where it is drawn on the flat screen, -1..1, and what on.
    struct Mark
    {
        float x, y, point[3];
    };
    const int kMarks = 8;
    struct Shot
    {
        bool stereo;        // in play: the world around the player
        Mat base;           // the player's place and heading, level
        Mat aim;            // the game's own camera
        bool hands;         // that is in the hand, and points at `point`
        float point[3];
        int mark_count;
        Mark marks[kMarks];
    };
    bool camera_install();
    // What the frame with this render list was gathered for.
    Shot camera_shot(unsigned index);

    // The heading of `from` alone, upright.
    void camera_level(const Mat from, Mat out);

    // True once after each load.
    bool camera_fresh_level();

    // The world is on, with no menu, film or loading in front of it.
    bool camera_playing();

    // --- hands.cpp: the weapon in the hand
    bool hands_install();
    // Main thread, in play, before the game works out its camera.
    void hands_before_camera(const char* camera, const ReduxView& pose);
    // Where the headset is then seen from, level; false: from the game's camera.
    bool hands_base(Mat base);
    bool hands_aim(float point[3]);     // what the weapon points at
    bool hands_on();
    bool hands_sword();                 // it is the katana
    bool hands_swing();                 // it has just been swung: attack
    void hands_attack();                // the trigger attacks with it

    // --- pad.cpp: the VR controllers as an Xbox pad and, in play, key bindings
    float pad_turn();                   // the turning stick, -1 to 1
    void pad_frame();                   // headset thread, after the wait
    unsigned long pad_state(void* state, unsigned long real);
    void pad_rumble(const void* vibration);

    // --- frame.cpp: the picture
    bool frame_install();
}
