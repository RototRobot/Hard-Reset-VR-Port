#pragma once
// Hard Reset Redux: hr.x64.exe 1.1.3.0, which has no ASLR. GOG and Steam each
// have a build of their own; addresses here are GOG's, and game() has those of
// the one that runs.

#include "../vr/vr_math.h"

#include <cstdint>

struct ID3D11Device;
struct ID3D11DeviceContext;
struct ID3D11Texture2D;
struct ID3D11RenderTargetView;

namespace hrvr
{
    // --- patch.cpp
    // Where something at this address in GOG's program is in the one running.
    uintptr_t game(uintptr_t gog);
    void game_settings_log();       // the game's own graphics settings
    // The program is one the addresses are known for.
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
        Mat point[2];       // the same without the aim settings
        Mat palm[2];        // the middle of the palm
    };
    // Turns a pointing pose by these degrees: up, right.
    void vr_aim_turn(const Mat point, float up, float right, Mat out);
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
    void session_step_in();             // the middle under the head, facing as before
    unsigned session_recentres();       // how often so far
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
        bool menu;          // the main menu: its text belongs on a thing there,
        float menu_size, menu_depth;    // half height over distance, metres
        bool hands;         // that is in the hand, and points at `point`
        bool third;         // the character is before the player
        float scale;        // the game's metres for one of the room's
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

    // --- dial_depth.cpp: the dial behind what is in front of it
    bool dial_install();
    // One piece of the picture, its shader already set, just before it is drawn.
    void dial_piece(const void* shader, const void* what);

    // --- hands.cpp: the weapon in the hand
    bool hands_install();
    // Main thread, in play, before the game works out its camera.
    // The same poses where a metre of the room is `scale` of the game's.
    void view_scale(ReduxView& v, float scale);
    bool hands_third();                 // seen from outside, see third_person.h
    void hands_before_camera(const char* camera, const ReduxView& pose);
    // Where the headset is then seen from, level; false: from the game's camera.
    bool hands_base(Mat base);
    bool hands_aim(float point[3]);     // what the weapon points at
    bool hands_on();
    bool hands_sword();                 // it is the katana
    bool hands_swing();                 // it has just been swung: attack
    void hands_attack();                // the trigger attacks with it
    unsigned long hands_snapped();      // GetTickCount of the last snap turn, or 0
    // On the barrel's line for a hand that points like this: so far ahead of
    // 25 cm behind the hand, and above the barrel's middle. A shot starts at
    // kBarrelStart.
    const float kBarrelStart = 0.5f;
    // The middle of the palm that holds the gun, from where v.hand is: right,
    // forward, up in the gun's axes, for `gun_x` and the others at rest.
    void palm_on_gun(int hand, float out[3]);
    void barrel_point(const Mat hand, float ahead, float above, float out[3]);
    // From the hand that holds the gun to the pose shots and crosshair go by:
    // the same, unless they have an angle of their own. The barrel's start
    // stays where it is.
    void shot_pose(const Mat hand, Mat out);
    bool hands_body(const char* mesh);  // the player's own, with the hands on
    bool hands_sheath(const char* mesh);    // the katana's, on the player's back

    // --- body.cpp: the player's own body, by the `body` setting
    struct BodyPose
    {
        const char* entity;             // the player's mesh
        Mat node, head, palm[2];        // to the world; left, right
        bool palm_ok[2], armed, sword;
        Mat weapon;                     // the one in the hand, if armed
        float grip[3];                  // about which it has its size
        float moved[3];                 // how far the settings move it in the hand, in the world
        float heading, dt;
    };
    void body_frame(const BodyPose& p); // main thread, once the hands are placed
    void body_off();
    // From outside, a weapon where the animation has it hangs in the air: into
    // the body's hand with it, turned as it was. Both in the world.
    void body_grip(const char* entity, const Mat node, Mat weapon);
    bool body_shown();
    // A copy of the player's mesh for its picture or its shadow; false: it is
    // another mesh, or there is no body to show.
    const size_t kBodyCopy = 0x140;
    bool body_gather(const char* mesh, bool picture, char* copy);

    // --- pad.cpp: the VR controllers as an Xbox pad and, in play, key bindings
    struct Buttons                      // left, right
    {
        bool active;
        bool primary[2], secondary[2], click[2], menu[2];
        float trigger[2], squeeze[2], stick[2][2];
    };
    Buttons pad_buttons();              // as they are, any thread
    float pad_turn();                   // the turning stick, -1 to 1
    void pad_read();                    // headset thread, after the wait
    void pad_frame();                   // then, once the hands are known
    unsigned long pad_state(void* state, unsigned long real);
    void pad_rumble(const void* vibration);

    // --- settings_menu.cpp: the mod's own menu
    bool settings_open();
    void settings_open(bool open);
    bool settings_vignette();           // the vignette is being set: show it
    // Works and paints it; false: there is none to draw.
    bool settings_frame(ID3D11Device* dev, ID3D11DeviceContext* ctx, const ReduxView& v);
    // Into an eye's picture; `from`: where that eye is.
    void settings_draw(ID3D11DeviceContext* ctx, ID3D11RenderTargetView* eye, unsigned w,
                       unsigned h, const Mat to_eye, const float from[3]);
    // The hand without the gun, a see-through cube, while it could take hold.
    bool settings_hand(ID3D11Device* dev, const ReduxView& v);  // there is one
    void settings_hand_draw(ID3D11DeviceContext* ctx, ID3D11RenderTargetView* eye, unsigned w,
                            unsigned h, const Mat to_eye, const float from[3], const ReduxView& v);

    // The mod's name and number on that menu; painted and drawn like the above.
    struct MenuScreen { float c[3], x[3], y[3]; };  // middle, half width, half height
    bool settings_label(ID3D11Device* dev, ID3D11DeviceContext* ctx, const MenuScreen& s,
                        float far_off);

    // A beam to the game's menus, and a dot where it ends: 1 = dim, without it.
    bool settings_ready(ID3D11Device* dev);
    void settings_beam(ID3D11DeviceContext* ctx, ID3D11RenderTargetView* eye, unsigned w,
                       unsigned h, const Mat to_eye, const float eye_at[3], const float from[3],
                       const float to[3], int state);

    // --- pointer.cpp: the game's menus, pointed at. All in tracking space.
    // Render thread, each frame; no screen in play. 0 = nothing to show, 2 =
    // the beam from `from` to `to` has the choice, 1 = the pad or the mouse.
    int pointer_frame(const ReduxView& v, const MenuScreen* s, float from[3], float to[3]);
    bool pointer_active();              // the gun hand's trigger is the mouse's
    void pointer_focus(bool pad);
    bool pointer_install();

    // --- post.cpp: over both finished eyes; `blur`: the game's radial one
    bool post_draw(ID3D11Device* dev, ID3D11DeviceContext* ctx, const ReduxView& v,
                   ID3D11Texture2D* const eye[2], ID3D11RenderTargetView* const target[2],
                   float blur);

    bool camera_main_menu();            // the main menu is on, flat or not

    // --- frame.cpp: the picture
    bool frame_install();

    // --- names the files shared with the first game's mod go by (src/vr)
    typedef ReduxView VrView;
    typedef Buttons VrInput;
}
