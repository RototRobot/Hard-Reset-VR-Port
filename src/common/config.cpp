#include "config.h"
#include "log.h"

#include <windows.h>
#include <cstdio>
#include <cstdlib>

namespace hrvr
{
    namespace { Config g_config; }

    namespace
    {
        float number(const wchar_t* section, const wchar_t* key, float value,
                     float low, float high, const wchar_t* path)
        {
            wchar_t text[32]{};
            GetPrivateProfileStringW(section, key, L"", text, 32, path);
            wchar_t* end = text;
            const float v = wcstof(text, &end);
            if (end == text)
                return value;
            return v < low ? low : v > high ? high : v;
        }
    }

    const Config& config() { return g_config; }

    Config& config_edit() { return g_config; }

    void config_save(const wchar_t* section, const wchar_t* key,
                     const wchar_t* value)
    {
        wchar_t path[MAX_PATH]{};
        swprintf_s(path, L"%shrvr.ini", exe_dir());
        if (WritePrivateProfileStringW(section, key, value, path))
            log("config: saved %ls = %ls", key, value);
        else
            log("config: could not save %ls (error %lu)", key, GetLastError());
    }

    void load_config()
    {
        wchar_t path[MAX_PATH]{};
        swprintf_s(path, L"%shrvr.ini", exe_dir());
        Config& c = g_config;
        c.logging = GetPrivateProfileIntW(L"developer", L"logging", 1, path) != 0;
        c.capture_frame = GetPrivateProfileIntW(L"developer", L"capture_frame", 0, path);
        c.capture_key = GetPrivateProfileIntW(L"developer", L"capture_key", 1, path);
        c.stereo_test = GetPrivateProfileIntW(L"vr", L"stereo_test", 0, path) != 0;
        c.stereo_flares = GetPrivateProfileIntW(L"developer", L"stereo_flares", 1, path) != 0;
        c.stereo_shot = GetPrivateProfileIntW(L"developer", L"stereo_shot", 0, path);
        c.ipd = number(L"vr", L"ipd", c.ipd, 0.0f, 0.2f, path);
        c.vr_enabled = GetPrivateProfileIntW(L"vr", L"enabled", 1, path) != 0;
        wchar_t runtime[16]{};
        GetPrivateProfileStringW(L"vr", L"runtime", L"auto", runtime, 16, path);
        c.vr_runtime = _wcsicmp(runtime, L"openxr") == 0 ? 1 :
                       _wcsicmp(runtime, L"openvr") == 0 ? 2 : 0;
        GetPrivateProfileStringW(L"vr", L"xr_runtime_json", L"",
            c.xr_runtime_json, _countof(c.xr_runtime_json), path);
        c.render_scale = number(L"vr", L"render_scale", c.render_scale, 0.3f, 2.0f, path);
        c.world_scale = number(L"vr", L"world_scale", c.world_scale, 0.2f, 5.0f, path);
        c.player_height = number(L"vr", L"player_height", c.player_height, -1.0f, 1.0f, path);
        c.weapon_scale = number(L"vr", L"weapon_scale", c.weapon_scale, 0.3f, 2.0f, path);
        c.dial_place = (int)number(L"vr", L"dial_place", 0.0f, 0.0f, 2.0f, path);
        c.bright_cross = (int)number(L"vr", L"bright_crosshair", 0.0f, 0.0f, 4.0f, path);
        c.dial_on_top = GetPrivateProfileIntW(L"vr", L"dial_on_top", 0, path) != 0;
        c.dial_right = number(L"vr", L"dial_right", c.dial_right, -1.0f, 1.0f, path);
        c.dial_up = number(L"vr", L"dial_up", c.dial_up, -1.0f, 1.0f, path);
        c.dial_ahead = number(L"vr", L"dial_ahead", c.dial_ahead, -1.0f, 1.0f, path);
        c.dial_size = number(L"vr", L"dial_size", c.dial_size, 0.2f, 3.0f, path);
        c.wrist_size = number(L"vr", L"wrist_size", c.wrist_size, 0.2f, 3.0f, path);
        c.wrist_faces = GetPrivateProfileIntW(L"vr", L"wrist_faces", 1, path) != 0;
        c.wrist_along = number(L"vr", L"wrist_along", c.wrist_along, -0.3f, 0.5f, path);
        c.wrist_out = number(L"vr", L"wrist_out", c.wrist_out, -0.3f, 0.3f, path);
        c.wrist_turn = number(L"vr", L"wrist_turn", c.wrist_turn, -180.0f, 180.0f, path);
        c.view = (int)number(L"vr", L"view", 0.0f, 0.0f, 2.0f, path);
        c.shoulder_distance = number(L"vr", L"shoulder_distance", c.shoulder_distance, 0.5f, 6.0f, path);
        c.shoulder_height = number(L"vr", L"shoulder_height", c.shoulder_height, -1.0f, 3.0f, path);
        c.shoulder_side = number(L"vr", L"shoulder_side", c.shoulder_side, -2.0f, 2.0f, path);
        c.hand_lean = number(L"vr", L"hand_lean", c.hand_lean, -30.0f, 90.0f, path);
        c.board_size = number(L"vr", L"board_size", c.board_size, 5.0f, 180.0f, path);
        c.board_distance = number(L"vr", L"board_distance", c.board_distance, 0.1f, 3.0f, path);
        c.board_height = number(L"vr", L"board_height", c.board_height, 0.0f, 3.0f, path);
        c.aim_help = number(L"vr", L"aim_help", c.aim_help, 0.0f, 1.0f, path);
        c.view_collision = GetPrivateProfileIntW(L"vr", L"view_collision", 1, path) != 0;
        c.level_horizon = GetPrivateProfileIntW(L"vr", L"level_horizon", 1, path) != 0;
        c.hud_distance = number(L"vr", L"hud_distance", c.hud_distance, 0.3f, 50.0f, path);
        c.hud_size = number(L"vr", L"hud_size", c.hud_size, 0.1f, 2.0f, path);
        c.screen_distance = number(L"vr", L"screen_distance", c.screen_distance, 0.5f, 20.0f, path);
        c.screen_height = number(L"vr", L"screen_height", c.screen_height, 0.3f, 20.0f, path);
        c.main_menu_3d = GetPrivateProfileIntW(L"vr", L"main_menu_3d", 1, path) != 0;
        c.sharpening = number(L"vr", L"sharpening", c.sharpening, 0.0f, 1.0f, path);
        c.vignette = GetPrivateProfileIntW(L"vr", L"vignette", 0, path) & 3;
        c.speed_blur = (int)number(L"vr", L"speed_blur", 1.0f, 0.0f, 2.0f, path);
        c.speed_blur_strength = number(L"vr", L"speed_blur_strength", c.speed_blur_strength, 0.0f, 1.0f, path);
        c.vignette_strength = number(L"vr", L"vignette_strength", c.vignette_strength, 0.0f, 1.0f, path);
        c.cull_margin = number(L"developer", L"cull_margin", c.cull_margin, 1.0f, 3.0f, path);
        c.fake_headset = GetPrivateProfileIntW(L"developer", L"fake_headset", 0, path) != 0;
        c.menu_3d = GetPrivateProfileIntW(L"developer", L"menu_3d", 0, path) != 0;
        c.fake_yaw = number(L"developer", L"fake_yaw", 0.0f, -180.0f, 180.0f, path);
        auto flag = [&](const wchar_t* section, const wchar_t* key, bool value) {
            return GetPrivateProfileIntW(section, key, value, path) != 0;
        };
        const wchar_t* k = L"controllers";
        c.controls = flag(k, L"enabled", c.controls);
        c.gamepad = flag(k, L"gamepad", c.gamepad);
        c.gamepad_gyro_aim = flag(k, L"gamepad_gyro", c.gamepad_gyro_aim);
        c.gyro_speed = number(k, L"gyro_speed", c.gyro_speed, 0.2f, 10.0f, path);
        c.left_handed = flag(k, L"left_handed", c.left_handed);
        // Up to Beta 2 this was swap_sticks, meant from the gun hand, and the
        // buttons always followed that hand. The sticks stay where they were.
        wchar_t sides[8]{};
        GetPrivateProfileStringW(k, L"swap_sides", L"", sides, _countof(sides), path);
        if (sides[0])
            c.swap_sticks = _wtoi(sides) != 0;
        else
        {
            c.swap_sticks = c.left_handed != flag(k, L"swap_sticks", false);
            if (GetFileAttributesW(path) != INVALID_FILE_ATTRIBUTES)
                config_save(k, L"swap_sides", c.swap_sticks ? L"1" : L"0");
        }
        c.move_from_head = flag(k, L"move_from_head", c.move_from_head);
        c.room_walk = flag(k, L"room_walk", c.room_walk);
        c.smooth_walk = flag(k, L"smooth_walk", c.smooth_walk);
        c.wheel_gun_hand = flag(k, L"wheel_gun_hand", c.wheel_gun_hand);
        c.snap_turn = number(k, L"snap_turn", c.snap_turn, 0.0f, 180.0f, path);
        c.turn_speed = number(k, L"turn_speed", c.turn_speed, 10.0f, 720.0f, path);
        c.aim_pitch = number(k, L"aim_pitch", c.aim_pitch, -90.0f, 90.0f, path);
        c.aim_yaw = number(k, L"aim_yaw", c.aim_yaw, -90.0f, 90.0f, path);
        c.crosshair_free = flag(k, L"crosshair_free", c.crosshair_free);
        c.crosshair_pitch = number(k, L"crosshair_pitch", 0.0f, -90.0f, 90.0f, path);
        c.crosshair_yaw = number(k, L"crosshair_yaw", 0.0f, -90.0f, 90.0f, path);
        c.gun_x = number(k, L"gun_right", c.gun_x, -2.0f, 2.0f, path);
        c.gun_y = number(k, L"gun_forward", c.gun_y, -2.0f, 2.0f, path);
        c.gun_z = number(k, L"gun_up", c.gun_z, -2.0f, 2.0f, path);
        c.sword_pitch = number(k, L"sword_pitch", c.sword_pitch, -90.0f, 90.0f, path);
#ifdef HRVR_D3D11
        const float kMostBody = 2;
#else
        const float kMostBody = 3;
#endif
        c.body = (int)number(L"vr", L"body", float(Config().body), 0.0f, kMostBody, path);
        c.body_free = flag(L"vr", L"body_free", false);
        c.katana_always = flag(k, L"katana_always", c.katana_always);
        c.swing_speed = number(k, L"swing_speed", c.swing_speed, 1.0f, 30.0f, path);
        c.two_handed = (int)number(k, L"two_handed", 1.0f, 0.0f, 2.0f, path);
        c.rumble = number(k, L"rumble", c.rumble, 0.0f, 1.0f, path);
        k = L"developer";
        c.log_traces = flag(k, L"log_traces", false);
        c.fake_hands = flag(k, L"fake_hands", false);
        c.fake_pad = flag(k, L"fake_pad", false);
        c.fake_hand_yaw = number(k, L"fake_hand_yaw", 0.0f, -180.0f, 180.0f, path);
        c.fake_hand_pitch = number(k, L"fake_hand_pitch", 0.0f, -89.0f, 89.0f, path);
        c.fake_repeat = (int)number(k, L"fake_repeat", 0.0f, 0.0f, 100000.0f, path);
        c.test_menu = GetPrivateProfileIntW(k, L"test_menu", 0, path);
        wchar_t owned[_countof(c.weapons_before)]{};
        GetPrivateProfileStringW(k, L"weapons_before", L"", owned, _countof(owned), path);
        WideCharToMultiByte(CP_ACP, 0, owned, -1, c.weapons_before,
                            sizeof(c.weapons_before), nullptr, nullptr);
        c.command_file = flag(k, L"command_file", false);
        c.fake_hz = number(k, L"fake_hz", 90.0f, 30.0f, 240.0f, path);
        c.fake_shape = number(k, L"fake_shape", 0.0f, 0.0f, 1.0f, path) != 0;
        c.hud_log = (int)number(k, L"hud_log", 0.0f, 0.0f, 2.0f, path);
        c.smoke_to_head = number(k, L"smoke_to_head", 1.0f, 0.0f, 1.0f, path) != 0;
        c.fake_lens = (int)number(k, L"fake_lens", 0.0f, 0.0f, 2.0f, path);
        c.fake_point_x = number(k, L"fake_point_x", 0.0f, 0.0f, 1.0f, path);
        c.fake_point_y = number(k, L"fake_point_y", 0.0f, 0.0f, 1.0f, path);
        c.fake_sway = number(k, L"fake_sway", 0.0f, 0.0f, 90.0f, path);
        c.fake_walk = number(k, L"fake_walk", 0.0f, -1.0f, 1.0f, path);
        c.fake_turn = number(k, L"fake_turn", 0.0f, -1.0f, 1.0f, path);
        c.fake_buttons = GetPrivateProfileIntW(k, L"fake_buttons", 0, path);
        GetPrivateProfileStringW(L"general", L"backend", L"auto", c.backend,
                                 _countof(c.backend), path);
    }
}
