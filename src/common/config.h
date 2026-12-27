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
        bool menu_3d = false;           // menus in 3D too
        // --- controllers ---
        bool controls = true;           // the hand holds the gun
        bool left_handed = false;
        bool swap_sticks = false;       // turn with the off hand, walk with the gun's
        bool move_from_head = true;     // else from the body's heading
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
        float sword_pitch = 50.0f, swing_speed = 4.5f;
        bool katana_always = false;     // before the game hands it over
        // The off hand takes the barrel too: 1 = while its grip is held,
        // 2 = one press takes it, the next lets go.
        int two_handed = 1;
        float rumble = 1.0f;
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
