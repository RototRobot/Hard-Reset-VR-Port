#pragma once
// Settings from hrvr.ini beside the exe. A missing file or key means the
// default, so the mod runs without an ini.

namespace hrvr
{
    struct Config
    {
        bool logging = true;
        // "system", "dxvk", "auto" (dxvk if d3d9_dxvk.dll is there), or a path.
        wchar_t backend[260] = L"auto";
        // Render each frame once per eye, side by side on the monitor.
        bool stereo_test = false;
        bool stereo_flares = true;  // keep lens flares in the right eye
        float ipd = 0.064f;         // metres
        int stereo_shot = 0;        // save both eyes every so many frames
        // Record this frame by itself; 0 = off.
        int capture_frame = 0;
        // F4 records the next frame.
        int capture_key = 1;

        // --- headset ---
        bool vr_enabled = true;
        int vr_runtime = 0;             // 0 auto, 1 OpenXR, 2 OpenVR
        wchar_t xr_runtime_json[260] = L"";
        float render_scale = 1.0f;      // of the runtime's recommended size
        float world_scale = 1.0f;       // game units per real metre
        float player_height = 0.0f;     // metres taller than the game has you
        float weapon_scale = 1.0f;      // about the hand that holds it
        // In the player's own hand: as large to them whatever the world's scale.
        float weapon_size() const { return weapon_scale * world_scale; }
        // 0 = first person, 1 = over the shoulder, 2 = a board on a table.
        int view = 0;
        float shoulder_distance = 1.6f, shoulder_height = 0.15f, shoulder_side = 0.45f;
        float board_size = 15.0f;       // how tall the character is there, cm
        float board_distance = 0.5f, board_height = 0.35f;  // metres from you
        float aim_help = 0.5f;          // third person: how far off still hits, 0..1
        bool view_collision = true;     // the seat stays out of walls
        bool level_horizon = true;      // the game's pitch moves only the gun
        float cull_margin = 1.15f;      // visibility test wider than the lenses
        // Panel the 2D HUD is drawn on, along the game's aim.
        float hud_distance = 2.0f;      // metres
        float hud_size = 0.55f;         // half height over distance
        // Flat screen for menus, films and loading.
        float screen_distance = 2.5f;
        float screen_height = 3.0f;
        bool main_menu_3d = true;       // the main menu's scene around you
        float sharpening = 0.0f;        // 0..1
        // Comfort vignette: 1 while turning, 2 while moving, 3 both.
        int vignette = 0;
        float vignette_strength = 0.5f; // how far in the dark comes, 0..1
        // Developer: no headset, both eyes on the monitor.
        bool fake_headset = false;
        float fake_yaw = 0.0f;          // degrees
        float fake_down = 0.0f, fake_lift = 0.0f;   // degrees, metres
        bool menu_3d = false;           // menus in 3D too
        // --- controllers ---
        bool controls = true;           // the hand holds the gun
        bool gamepad = true;            // a gamepad that is used takes the gun over
        bool gamepad_gyro_aim = true;   // its gyro aims, if it has one; else the head
        float gyro_speed = 1.5f;        // degrees of the gun for one of the pad
        bool fake_pad = false;          // developer: a gamepad out of hrvr_gamepad.txt
        bool left_handed = false;
        // Walk with the right stick and turn with the left; A, B, X and Y change
        // sides with them. Whichever hand has the gun. In the ini: swap_sides.
        bool swap_sticks = false;
        bool move_from_head = true;     // else from the body's heading
        bool room_walk = true;          // real steps move the player
        bool smooth_walk = true;        // see smooth_walk.h
        // Only the gun hand's grip has a weapon wheel. Else both have.
        bool wheel_gun_hand = false;
        float snap_turn = 0.0f;         // degrees a flick; 0 = smooth
        float turn_speed = 120.0f;      // degrees a second
        float aim_pitch = 0.0f;         // degrees, added to the pointing pose
        float aim_yaw = 0.0f;
        // Crosshair and shots with an angle of their own, from the gun's.
        bool crosshair_free = false;
        float crosshair_pitch = 0.0f, crosshair_yaw = 0.0f;
        // Where the hand holds the gun, from the game's eye: right, forward, up.
        float gun_x = 0.20f, gun_y = 0.25f, gun_z = -0.25f;
        // Redux: how steeply the hand holds the katana, above where it points,
        // and how fast its tip must go to cut (metres a second).
        float sword_pitch = 50.0f, swing_speed = 7.0f;
        bool katana_always = false;     // before the game hands it over
        // The player's own body: 0 = none, 1 = hands, 2 = all of it (Redux) or
        // the arms (Extended, where 3 is all of it).
#ifdef HRVR_D3D11
        int body = 0;
#else
        int body = 2;
#endif
        float hand_lean = 45.0f;        // the free hand on its controller, degrees
        bool body_free = false;         // the mod's model although Redux's is there
        // The off hand takes the barrel too: 1 = while its grip is held,
        // 2 = one press takes it, the next lets go.
        int two_handed = 1;
        float rumble = 1.0f;
        // The health and ammo dial: 0 = in the view, moved by so many metres,
        // 1 = on the other hand's wrist, 2 = on the gun hand's.
        int dial_place = 0;
        // Over hands, arms and gun even where those are nearer.
        bool dial_on_top = false;
        int bright_cross = 0;           // high visibility crosshair, see bright_cross.h
        float dial_size = 1.0f;
        float dial_right = 0.0f, dial_up = 0.0f, dial_ahead = 0.0f;
        // On a wrist: from the palm along the arm, out from the back of the
        // hand (metres), and how far round it goes towards the thumb (degrees).
        float wrist_along = 0.10f, wrist_out = 0.04f, wrist_turn = 30.0f;
        float wrist_size = 0.6f;
        bool wrist_faces = true;        // turned to the eyes, not lying flat
        // Developer: simulated controllers for the simulated headset.
        bool log_traces = false;        // the scripts' ray casts
        bool fake_hands = false;
        float fake_hand_yaw = 0.0f, fake_hand_pitch = 0.0f;
        int fake_repeat = 0;            // every so many frames, see camera.cpp
        float speed_blur_strength = 0.5f; // of the edges only, 0..1
        int speed_blur = 1;             // 0 = none, 1 = edges, 2 = the game's own
        int test_menu = 0;              // the settings menu's Testing page
        // What was owned before "All weapons"; empty when that is off.
        char weapons_before[1024]{};
        bool command_file = false;   // run hrvr_command.txt
        float fake_hz = 90;             // simulated headset's refresh rate
        bool fake_shape = false;        // simulated headset with the G2's picture shape
        int hud_log = 0;                // each new kind of HUD draw into the log, 2 = every crosshair
        bool smoke_to_head = true;      // 0: smoke turns with the gun, to compare
        int fake_lens = 0;              // see publish_fake
        float fake_point_x = 0.0f, fake_point_y = 0.0f; // in menus, 0..1
        float fake_sway = 0.0f;         // degrees the hand swings
        float fake_walk = 0.0f;         // left stick, forward
        float fake_turn = 0.0f;         // right stick
        float fake_head[2] = {};        // where the head goes, x and z
        // From the command file, see dev_command.cpp.
        bool fake_off_on = false, fake_off_primary = false, fake_gun_secondary = false;
        float fake_off[3]{}, fake_grip = 0.0f, fake_trigger = 0.0f,
              fake_off_trigger = 0.0f;
        int fake_buttons = 0;           // XInput bits, pulsed

        // Used by the copied runtime layer; not offered in the ini.
        bool xr_async_end = false;
        bool xr_grip_match_openvr = true;
        bool mirror_controls = false;
    };

    void load_config();
    const Config& config();
    // The settings menu changes the live values and writes them back one key
    // at a time, which leaves the rest of the file and its comments alone.
    Config& config_edit();
    void config_save(const wchar_t* section, const wchar_t* key,
                     const wchar_t* value);
}
