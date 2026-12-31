#include "settings_menu.h"
#include "aim_target.h"
#include "arms.h"
#include "bright_cross.h"
#include "camera.h"
#include "dev_command.h"
#include "gamepad.h"
#include "menu_buttons.h"
#include "pad.h"
#include "vr_backend.h"
#include "weapon_wheel.h"

#include "../common/config.h"
#include "../common/log.h"
#include "../common/version.h"

#include "imgui.h"
#include "imgui_impl_dx9.h"

#include <windows.h>
#include <cfloat>
#include <cstdio>

namespace hrvr
{
    namespace
    {
        const int kSize = 1024;             // pixels, square
        const float kNear = 1.0f, kTarget = 5.0f;   // metres
        const float kLeft = 15.0f, kDown = 10.0f, kWidth = 38.0f;   // degrees
        const float kTargetWidth = 30.0f;
        const float kLabelLow = 0.74f;      // of the menu's half height
        const float kWheelDown = 8.0f, kWheelWidth = 28.0f;
        const DWORD kHold = 600, kHoldSticks = 1000, kPulse = 150;  // ms

        volatile bool g_open = false;
        volatile DWORD g_pulse_end = 0;
        bool g_context = false, g_backend = false;
        MenuPanel g_panel{};
        float g_centre[3], g_right[3], g_up[3];     // metres
        float g_distance = kNear;
        unsigned g_placed = 0;              // the recentring it was placed after
        bool g_click_ready = false;         // the trigger was let go since opening
        bool g_just_opened = false;
        int g_pointer = 1;                  // the hand that points: 0 left, 1 right
        const char* g_tip = nullptr;
        bool g_preview = false;             // the vignette slider is held

        void set_open(bool open)
        {
            if (open == g_open)
                return;
            g_open = open;
            target_stop(false);
            pad_hold();
            g_just_opened = open;
            g_pointer = config().left_handed ? 0 : 1;
            g_click_ready = false;
            log("menu: %s", open ? "opened" : "closed");
        }

        // One button for two things: a tap pauses, holding opens this menu.
        // X, which the game has no use for, does the same: not
        // every controller has a menu button that reaches us.
        void buttons(const VrInput& in)
        {
            static DWORD since = 0, sticks_since = 0;
            static bool down = false, used = false, sticks_used = false;
            const int off = config().left_handed ? 1 : 0;
            const DWORD now = GetTickCount();
            static bool said[2];
            for (int h = 0; h < 2; ++h)
                if (in.menu[h] && !said[h])
                {
                    said[h] = true;
                    log("menu: the %s menu button reaches us", h ? "right" : "left");
                }

            // The left one; the right one is the pad's Back. X only closes
            // the settings, unless the menu buttons do not reach us.
            const bool press = in.active && (in.menu[0] || in.trackpad[off] ||
                (g_open ? in.primary[off] :
                 in.primary[vr_move_hand()] && menu_buttons_missing()));
            if (press && !down)
            {
                since = now;
                used = false;
            }
            if (press && !used && now - since >= kHold)
            {
                used = true;
                set_open(!g_open);
            }
            if (!press && down && !used)
            {
                if (target_on())
                    target_stop(false);
                else if (g_open)
                    set_open(false);
                else
                    g_pulse_end = (now + kPulse) | 1;
            }
            down = press;

            const bool sticks = in.active && in.click[0] && in.click[1];
            if (!sticks)
            {
                sticks_since = now;
                sticks_used = false;
            }
            else if (!sticks_used && now - sticks_since >= kHoldSticks)
            {
                sticks_used = true;
                set_open(!g_open);
            }

            // The left stick alone, held in while standing still: recentre.
            // Pushed as well, it is the game's sprint.
            static DWORD left_since = 0;
            static bool left_used = false;
            const float* const s = in.stick[0];
            if (!in.active || !in.click[0])
            {
                left_since = now;
                left_used = false;
            }
            else if (in.click[1] || s[0] * s[0] + s[1] * s[1] > 0.09f)
                left_since = now;
            else if (!left_used && now - left_since >= kHoldSticks)
            {
                left_used = true;
                vr_recentre();
            }

            static bool key = false;
            DWORD process = 0;
            GetWindowThreadProcessId(GetForegroundWindow(), &process);
            const bool insert = (GetAsyncKeyState(VK_INSERT) & 0x8000) != 0 &&
                                process == GetCurrentProcessId();
            if (insert && !key)
                set_open(!g_open);
            key = insert;
        }

        // Before the head and a little to the left, facing it. It then stays.
        void place(const VrView& v, float left, float down, float distance = kNear)
        {
            g_distance = distance;
            const float scale = config().world_scale;
            float fx = -v.head[2][0], fz = -v.head[2][2];
            const float n = sqrtf(fx * fx + fz * fz);
            if (n < 0.01f)
                return;
            fx /= n;
            fz /= n;
            const float a = left * 0.0174533f, p = -down * 0.0174533f;
            const float gx = fx * cosf(a) + fz * sinf(a);
            const float gz = fz * cosf(a) - fx * sinf(a);
            const float d[3] = { gx * cosf(p), sinf(p), gz * cosf(p) };
            for (int j = 0; j < 3; ++j)
                g_centre[j] = v.head[3][j] / scale + d[j] * g_distance;
            g_right[0] = -gz;
            g_right[1] = 0;
            g_right[2] = gx;
            g_up[0] = -gx * sinf(p);
            g_up[1] = cosf(p);
            g_up[2] = -gz * sinf(p);
            g_placed = vr_recentres();
        }

        // Corners of a panel so many degrees wide; half its width in metres.
        float corners(float degrees)
        {
            const float scale = config().world_scale;
            const float half = g_distance * tanf(degrees * 0.5f * 0.0174533f);
            for (int i = 0; i < 4; ++i)
                for (int j = 0; j < 3; ++j)
                    g_panel.corner[i][j] = scale * (g_centre[j] +
                        g_right[j] * (i & 1 ? half : -half) +
                        g_up[j] * (i & 2 ? -half : half));
            return half;
        }

        // The other hand's trigger makes that one point: the gun hand is then
        // free to aim. That pull does nothing else.
        void choose_pointer(const VrInput& in)
        {
            static bool was[2];
            for (int h = 0; h < 2; ++h)
            {
                const bool down = in.trigger[h] > 0.6f;
                if (down && !was[h] && h != g_pointer && in.trigger[1 - h] < 0.3f)
                {
                    g_pointer = h;
                    g_click_ready = false;
                }
                was[h] = down;
            }
        }

        // Where the hand points: u, v from the top left.
        bool aim(const VrView& v, float at[2])
        {
            const float scale = config().world_scale;
            const float half = corners(kWidth);
            const int hand = g_pointer;
            g_panel.has_laser = v.valid && v.hand_valid[hand];
            g_panel.hit = false;
            if (!g_panel.has_laser)
                return false;
            // Not v.hand: that turns with the very sliders being dragged.
            const Mat& m = v.point[hand];
            const float normal[3] = {
                g_right[1] * g_up[2] - g_right[2] * g_up[1],
                g_right[2] * g_up[0] - g_right[0] * g_up[2],
                g_right[0] * g_up[1] - g_right[1] * g_up[0] };
            float from[3], dn = 0, on = 0;
            for (int j = 0; j < 3; ++j)
            {
                from[j] = m[3][j] / scale;
                dn += -m[2][j] * normal[j];
                on += (g_centre[j] - from[j]) * normal[j];
            }
            float t = fabsf(dn) > 1e-4f ? on / dn : -1.0f;
            if (t > 0)
            {
                at[0] = at[1] = 0.5f;
                for (int j = 0; j < 3; ++j)
                {
                    const float d = from[j] - m[2][j] * t - g_centre[j];
                    at[0] += d * g_right[j] / (2 * half);
                    at[1] -= d * g_up[j] / (2 * half);
                }
                g_panel.hit = at[0] >= 0 && at[0] <= 1 && at[1] >= 0 && at[1] <= 1;
            }
            if (!g_panel.hit)
                t = 0.6f;
            for (int j = 0; j < 3; ++j)
            {
                g_panel.laser[0][j] = m[3][j];
                g_panel.laser[1][j] = (from[j] - m[2][j] * t) * scale;
            }
            return g_panel.hit;
        }

        bool ready(IDirect3DDevice9* dev)
        {
            if (!g_context)
            {
                IMGUI_CHECKVERSION();
                ImGui::CreateContext();
                ImGuiIO& io = ImGui::GetIO();
                io.IniFilename = io.LogFilename = nullptr;
                io.MouseDrawCursor = true;
                io.ConfigFlags |= ImGuiConfigFlags_NoMouseCursorChange;
                char font[MAX_PATH]{};
                const UINT n = GetWindowsDirectoryA(font, MAX_PATH - 32);
                bool loaded = false;
                if (n && n < MAX_PATH - 32)
                {
                    strcat_s(font, "\\Fonts\\segoeui.ttf");
                    loaded = GetFileAttributesA(font) != INVALID_FILE_ATTRIBUTES &&
                             io.Fonts->AddFontFromFileTTF(font, 28.0f);
                }
                if (!loaded)
                {
                    io.Fonts->AddFontDefault();
                    io.FontGlobalScale = 2.0f;
                }
                ImGui::StyleColorsDark();
                ImGuiStyle& s = ImGui::GetStyle();
                s.WindowRounding = 10.0f;
                s.FrameRounding = s.GrabRounding = 6.0f;
                s.GrabMinSize = s.ScrollbarSize = 28.0f;    // easy for a laser
                s.FramePadding = ImVec2(12, 9);
                s.ItemSpacing = ImVec2(12, 12);
                s.WindowPadding = ImVec2(22, 18);
                s.Colors[ImGuiCol_WindowBg] = ImVec4(0.04f, 0.09f, 0.10f, 0.96f);
                g_context = true;
            }
            if (!g_panel.picture && FAILED(dev->CreateTexture(kSize, kSize,
                    1, D3DUSAGE_RENDERTARGET, D3DFMT_A8R8G8B8, D3DPOOL_DEFAULT,
                    &g_panel.picture, nullptr)))
                return false;
            if (!g_backend)
            {
                // The device behind our proxy: a reference on the proxy would
                // keep the game's device from closing.
                IDirect3DDevice9* real = nullptr;
                if (FAILED(g_panel.picture->GetDevice(&real)))
                    return false;
                g_backend = ImGui_ImplDX9_Init(real);
                real->Release();
            }
            return g_backend;
        }

        bool paint(IDirect3DDevice9* dev);

        void tip(const char* text)
        {
            if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenBlockedByActiveItem))
                g_tip = text;
        }

        const wchar_t* const kVr = L"vr";
        const wchar_t* const kHands = L"controllers";

        void save(const wchar_t* section, const wchar_t* key, float v)
        {
            wchar_t text[32];
            swprintf_s(text, L"%.4g", v);
            config_save(section, key, text);
        }

        // Applies while it is dragged, saved when let go.
        void slider(const char* label, float* v, float low, float high,
                    const char* format, const wchar_t* section,
                    const wchar_t* key, const char* help)
        {
            float edit = *v;
            if (ImGui::SliderFloat(label, &edit, low, high, format,
                                   ImGuiSliderFlags_AlwaysClamp))
                *v = edit;
            tip(help);
            if (ImGui::IsItemDeactivatedAfterEdit())
                save(section, key, *v);
        }

        void toggle(const char* label, bool* v, const wchar_t* section,
                    const wchar_t* key, const char* help)
        {
            if (ImGui::Checkbox(label, v))
                save(section, key, *v ? 1.0f : 0.0f);
            tip(help);
        }

        // One of a few, side by side; true when `on` or pressed.
        bool choice(const char* label, bool on, bool first)
        {
            if (!first)
                ImGui::SameLine();
            if (on)
                ImGui::PushStyleColor(ImGuiCol_Button,
                                      ImGui::GetStyleColorVec4(ImGuiCol_ButtonActive));
            const bool hit = ImGui::Button(label);
            if (on)
                ImGui::PopStyleColor();
            return hit;
        }

        void controls_page(Config& c)
        {
            ImGui::SeparatorText("Turning");
            static const struct { const char* label; float angle; } turns[] = {
                { "Smooth", 0 }, { "30", 30 }, { "45", 45 }, { "60", 60 }, { "90", 90 } };
            for (const auto& t : turns)
            {
                if (choice(t.label, fabsf(c.snap_turn - t.angle) < 0.5f, &t == turns))
                {
                    c.snap_turn = t.angle;
                    save(kHands, L"snap_turn", t.angle);
                }
                tip("Smooth turning, or that many degrees for each flick of the stick.");
            }
            ImGui::BeginDisabled(c.snap_turn > 0);
            slider("Turn speed", &c.turn_speed, 30, 360, "%.0f deg/s", kHands,
                   L"turn_speed", "How fast smooth turning goes.");
            ImGui::EndDisabled();
            ImGui::SeparatorText("Movement");
            toggle("Swap sticks and buttons", &c.swap_sticks, kHands, L"swap_sides",
                   "Walking and turning change sides, and A, B, X and Y change "
                   "sides with them.");
            ImGui::TextDisabled("Now: %s stick walks, %s stick turns.",
                                vr_move_hand() ? "right" : "left",
                                vr_move_hand() ? "left" : "right");
            toggle("Walk where I look", &c.move_from_head, kHands, L"move_from_head",
                   "Off: the stick walks where the body faces, wherever you look.");
            toggle("Real steps walk", &c.room_walk, kHands, L"room_walk",
                   "Walk in your room and the player walks along. Walls still stop you. "
                   "Off: only the stick walks.");
            toggle("Smooth walking", &c.smooth_walk, kHands, L"smooth_walk",
                   "Moves you as smoothly as your headset's refresh rate allows. "
                   "Off: in the game's own 60 steps a second.");
            ImGui::SeparatorText("Hands");
            toggle("Left-handed", &c.left_handed, kHands, L"left_handed",
                   "The gun, the triggers and the grips change hands. Sticks and "
                   "buttons stay, unless you swap them above.");
            toggle("Weapon wheel on the gun hand only", &c.wheel_gun_hand, kHands,
                   L"wheel_gun_hand", "That grip shows the modes of the gun you hold. "
                   "The other grip only holds the gun with both hands.");
            if (c.wheel_gun_hand)
                ImGui::TextDisabled("%s grip, hold: modes of the gun you hold.",
                                    c.left_handed ? "Left" : "Right");
            else
                ImGui::TextDisabled("Grips: %s CLN, %s NRG. Tap to take it, hold for its modes.",
                                    c.left_handed ? "right" : "left",
                                    c.left_handed ? "left" : "right");
            ImGui::SeparatorText("Buttons");
            const bool swap = c.swap_sticks;
            const char* const o = swap ? "A" : "X";
            const char* const p = swap ? "B" : "Y";
            ImGui::TextDisabled("%s stick click: sprint",
                                vr_move_hand() ? "Right" : "Left");
            ImGui::TextDisabled("%s stick up / down: next / previous mode",
                                vr_move_hand() ? "Left" : "Right");
            ImGui::TextDisabled("%s: jump, %s: change weapon", swap ? "X" : "A",
                                swap ? "Y" : "B");
            ImGui::TextDisabled("%s: way to the goal, hold: quick save", o);
            ImGui::TextDisabled("%s: PDA, hold: objectives", p);
            ImGui::TextDisabled("Left menu button: pause, hold: this menu");
            ImGui::TextDisabled("Right menu button: objectives");
            slider("Rumble", &c.rumble, 0, 1, "%.2f", kHands, L"rumble",
                   "Strength of the controllers' vibration. 0 = off.");
        }

        void gamepad_page(Config& c)
        {
            ImGui::TextDisabled(!gamepad_connected() ? "No gamepad is connected."
                : gamepad_gyro() ? "A gamepad with a gyro is connected."
                                 : "A gamepad without a gyro is connected.");
            toggle("Use a gamepad", &c.gamepad, kHands, L"gamepad",
                   "Pick it up and it has the gun; use a VR controller and that has it "
                   "again. Off: a gamepad works as in the game without VR.");
            ImGui::SeparatorText("The gun follows");
            if (choice("Your head", !c.gamepad_gyro_aim, true))
            {
                c.gamepad_gyro_aim = false;
                save(kHands, L"gamepad_gyro", 0);
            }
            tip("The gun points where you look.");
            if (choice("The gamepad's gyro", c.gamepad_gyro_aim, false))
            {
                c.gamepad_gyro_aim = true;
                save(kHands, L"gamepad_gyro", 1);
            }
            tip("Turn the gamepad to aim. Works with PlayStation 4 and 5 gamepads. "
                "With any other the gun follows your head.");
            ImGui::BeginDisabled(!c.gamepad_gyro_aim);
            slider("Gyro speed", &c.gyro_speed, 0.5f, 5, "%.1f", kHands, L"gyro_speed",
                   "How far the gun turns when you turn the gamepad. 1 = just as far.");
            ImGui::EndDisabled();
            ImGui::SeparatorText("Buttons");
            ImGui::TextDisabled("As in the game without VR, and:");
            ImGui::TextDisabled("Right stick click: gun back to where you look");
            ImGui::TextDisabled("Right stick click, hold: recentre");
            ImGui::TextDisabled("Both stick clicks, hold: this menu");
            ImGui::TextDisabled("Touchpad click (PlayStation): this menu");
        }

        void gun_page(Config& c)
        {
            const Config defaults;
            ImGui::SeparatorText("Aim: where the crosshair goes");
            // In menus there is no barrel to go by.
            ImGui::BeginDisabled((c.crosshair_free && !camera_in_game()) || gamepad_on());
            if (ImGui::Button("Set it with a target"))
                target_start();
            tip("Aim at a target and pull the trigger. It turns the gun in your "
                "hand, or only the crosshair when that is uncoupled. The game "
                "goes on meanwhile.");
            ImGui::EndDisabled();
            slider("Gun up / down", &c.aim_pitch, -60, 60, "%.1f deg", kHands,
                   L"aim_pitch", "Tilts the gun in your hand. The crosshair goes "
                   "with it.");
            slider("Gun left / right", &c.aim_yaw, -60, 60, "%.1f deg", kHands,
                   L"aim_yaw", "Turns the gun in your hand. The crosshair goes "
                   "with it.");
            toggle("Uncouple crosshair", &c.crosshair_free, kHands, L"crosshair_free",
                   "Gives crosshair and shots an angle of their own, for when "
                   "they do not leave along the barrel.");
            if (c.crosshair_free)
            {
                slider("Crosshair up / down", &c.crosshair_pitch, -60, 60, "%.1f deg",
                       kHands, L"crosshair_pitch", "Moves crosshair and shots; "
                       "the gun stays as it is.");
                slider("Crosshair left / right", &c.crosshair_yaw, -60, 60, "%.1f deg",
                       kHands, L"crosshair_yaw", "Moves crosshair and shots; "
                       "the gun stays as it is.");
            }
            ImGui::SeparatorText("Where the hand holds it");
            slider("Sideways", &c.gun_x, -0.5f, 0.5f, "%.2f m", kHands,
                   L"gun_right", "Slides the gun sideways in your hand.");
            slider("Along the barrel", &c.gun_y, -0.5f, 1.0f, "%.2f m", kHands,
                   L"gun_forward", "Slides the gun forward or back in your hand.");
            slider("Height", &c.gun_z, -0.8f, 0.3f, "%.2f m", kHands,
                   L"gun_up", "Slides the gun up or down in your hand.");
            if (ImGui::Button("Back to defaults"))
            {
                save(kHands, L"aim_pitch", c.aim_pitch = defaults.aim_pitch);
                save(kHands, L"aim_yaw", c.aim_yaw = defaults.aim_yaw);
                save(kHands, L"crosshair_free", 0);
                save(kHands, L"crosshair_pitch", c.crosshair_pitch = 0);
                save(kHands, L"crosshair_yaw", c.crosshair_yaw = 0);
                c.crosshair_free = false;
                save(kHands, L"gun_right", c.gun_x = defaults.gun_x);
                save(kHands, L"gun_forward", c.gun_y = defaults.gun_y);
                save(kHands, L"gun_up", c.gun_z = defaults.gun_z);
            }
            tip("Puts the aim and the place in the hand back.");
            ImGui::SeparatorText("Two-handed hold");
            static const char* const hold[] = { "Off", "Hold the grip", "Press the grip" };
            for (int i = 0; i < 3; ++i)
            {
                if (choice(hold[i], c.two_handed == i, i == 0))
                {
                    c.two_handed = i;
                    save(kHands, L"two_handed", float(i));
                }
                tip("Put the other hand to the front of the gun and grip. Hold: "
                    "until you let go. Press: until you press again.");
            }
        }

        void display_page(Config& c)
        {
            ImGui::SeparatorText("Health and ammo dial");
            static const char* const where[] = { "In view", "Other wrist", "Gun wrist" };
            for (int i = 0; i < 3; ++i)
            {
                if (choice(where[i], c.dial_place == i, i == 0))
                {
                    c.dial_place = i;
                    save(kVr, L"dial_place", float(i));
                }
                tip("Hangs at the edge of your view, or is worn like a watch.");
            }
            toggle("Always on top", &c.dial_on_top, kVr, L"dial_on_top",
                   "On: the dial shows through your hands, arms and gun. Off: "
                   "they cover it when they are in front of it.");
            if (c.dial_place == 0)
            {
                slider("Left / right", &c.dial_right, -0.5f, 0.5f, "%.2f m", kVr,
                       L"dial_right", "Moves the dial sideways.");
                slider("Down / up", &c.dial_up, -0.5f, 0.5f, "%.2f m", kVr,
                       L"dial_up", "Moves the dial down or up.");
                slider("Nearer / further", &c.dial_ahead, -0.3f, 0.7f, "%.2f m", kVr,
                       L"dial_ahead", "Further away it also looks smaller.");
                slider("Dial size", &c.dial_size, 0.4f, 1.6f, "%.2f", kVr,
                       L"dial_size", "1 = as the game has it.");
            }
            else
            {
                toggle("Always faces you", &c.wrist_faces, kVr, L"wrist_faces",
                       "Off: it lies flat on the wrist like a watch, so you turn "
                       "your hand to read it.");
                slider("Along the arm", &c.wrist_along, -0.1f, 0.3f, "%.2f m", kVr,
                       L"wrist_along", "From the palm towards the elbow.");
                slider("Off the wrist", &c.wrist_out, -0.05f, 0.15f, "%.2f m", kVr,
                       L"wrist_out", "How far it sits above the back of the hand.");
                slider("Around the wrist", &c.wrist_turn, -180, 180, "%.0f deg", kVr,
                       L"wrist_turn", "0 = on the back of the hand, more goes "
                       "towards the thumb.");
                slider("Dial size", &c.wrist_size, 0.3f, 1.2f, "%.2f", kVr,
                       L"wrist_size", "1 = as large as in the view.");
            }
            ImGui::SeparatorText("High visibility crosshair");
            for (int i = 0; i < kCrossLooks; ++i)
            {
                if (choice(kCrossNames[i], c.bright_cross == i, i == 0))
                {
                    c.bright_cross = i;
                    save(kVr, L"bright_crosshair", float(i));
                }
                tip("Draws the crosshair in a bright colour, thicker and with a "
                    "dark edge. Off: as the game has it.");
            }
            ImGui::SeparatorText("Messages and hints");
            slider("HUD distance", &c.hud_distance, 0.5f, 8, "%.1f m", kVr,
                   L"hud_distance", "How far away the messages and markers float.");
            slider("HUD size", &c.hud_size, 0.2f, 1.2f, "%.2f", kVr, L"hud_size",
                   "Smaller brings the edges of the HUD closer together.");
            ImGui::SeparatorText("Menus and films");
            toggle("Main menu in 3D", &c.main_menu_3d, kVr, L"main_menu_3d",
                   "Off: the main menu is on the flat screen, like films.");
            slider("Screen distance", &c.screen_distance, 1, 8, "%.1f m", kVr,
                   L"screen_distance", "How far away the screen stands.");
            slider("Screen height", &c.screen_height, 1, 8, "%.1f m", kVr,
                   L"screen_height", "How tall the screen is.");
        }

        void comfort_page(Config& c)
        {
            ImGui::SeparatorText("Vignette");
            static const char* const when[] = { "Off", "Turning", "Moving", "Both" };
            for (int i = 0; i < 4; ++i)
            {
                if (choice(when[i], c.vignette == i, i == 0))
                {
                    c.vignette = i;
                    save(kVr, L"vignette", float(i));
                }
                tip("Darkens the edges of the view while the stick turns or "
                    "moves you, which helps against motion sickness.");
            }
            ImGui::BeginDisabled(c.vignette == 0);
            slider("Intensity", &c.vignette_strength, 0, 1, "%.2f", kVr,
                   L"vignette_strength", "Higher leaves a smaller clear circle. "
                   "It is shown while you drag this.");
            g_preview = ImGui::IsItemActive();
            ImGui::EndDisabled();
            ImGui::SeparatorText("Blur when sprinting and in explosions");
            static const char* const blur[] = { "None", "Edges only", "Whole view" };
            for (int i = 0; i < 3; ++i)
            {
                if (choice(blur[i], c.speed_blur == i, i == 0))
                {
                    c.speed_blur = i;
                    save(kVr, L"speed_blur", float(i));
                }
                tip("Edges only keeps what you look at sharp. Whole view is "
                    "how the game has it on a monitor.");
            }
            ImGui::BeginDisabled(c.speed_blur != 1);
            slider("Edge blur", &c.speed_blur_strength, 0, 1, "%.2f", kVr,
                   L"speed_blur_strength", "How strongly the edges smear.");
            ImGui::EndDisabled();
        }

        void world_page(Config& c)
        {
            slider("Sharpening", &c.sharpening, 0, 1, "%.2f", kVr, L"sharpening",
                   "Brings out fine detail. 0 = off. Too much makes edges shimmer.");
            slider("World scale", &c.world_scale, 0.5f, 2, "%.2f", kVr, L"world_scale",
                   "Higher makes the world look smaller. You, your body and your gun stay as large as they are.");
            slider("Player height", &c.player_height, -0.6f, 0.6f, "%+.2f m", kVr,
                   L"player_height", "Lifts or lowers your eyes, whatever the world scale.");
            slider("Weapon scale", &c.weapon_scale, 0.5f, 1.5f, "%.2f", kVr, L"weapon_scale",
                   "The size of the weapon in your hand.");
            ImGui::SeparatorText("Resolution");
            slider("Render scale", &c.render_scale, 0.5f, 1.5f, "%.2f", kVr,
                   L"render_scale", "Sharpness, compared with the size SteamVR asks "
                   "for. Lower is faster. Takes effect when the game is restarted.");
            unsigned w, h;
            vr_eye_size(&w, &h);
            ImGui::TextDisabled("Now %u x %u per eye. Restart the game to change it.",
                                w, h);
            ImGui::SeparatorText("VR runtime");
            static const char* const runtimes[] = { "Automatic", "OpenXR", "OpenVR" };
            static const wchar_t* const names[] = { L"auto", L"openxr", L"openvr" };
            for (int i = 0; i < 3; ++i)
            {
                if (choice(runtimes[i], c.vr_runtime == i, i == 0))
                {
                    c.vr_runtime = i;
                    config_save(kVr, L"runtime", names[i]);
                }
                tip("How the game reaches the headset. Automatic takes OpenXR first. OpenVR "
                    "is SteamVR's own. Takes effect when the game is restarted.");
            }
            ImGui::TextDisabled("Now %s. Restart the game to change it.",
                                vr_backend() == VrBackendOpenVr ? "OpenVR"
                                : vr_backend() == VrBackendOpenXr ? "OpenXR" : "no headset");
        }

        void body_page(Config& c)
        {
            const bool found = arms_found(), own = arms_own();
            ImGui::BeginDisabled(!found);
            static const char* const views[] = { "First person", "Over the shoulder",
                                                 "Board game" };
            for (int i = 0; i < 3; ++i)
            {
                if (choice(views[i], c.view == i, i == 0))
                {
                    c.view = i;
                    save(kVr, L"view", float(i));
                }
                tip("Behind your own eyes, close behind your character, or with the world "
                    "as a small model before you. The character aims where you point.");
            }
            ImGui::Spacing();
            if (c.view == 1)
            {
                slider("Distance", &c.shoulder_distance, 0.8f, 4, "%.2f m", kVr,
                       L"shoulder_distance", "How far behind the character you are.");
                slider("Height", &c.shoulder_height, -0.5f, 1.5f, "%+.2f m", kVr,
                       L"shoulder_height", "Your eyes above the character's.");
                slider("Side", &c.shoulder_side, -1, 1, "%+.2f m", kVr, L"shoulder_side",
                       "How far you are to the side, so that you see past it.");
            }
            else if (c.view == 2)
            {
                slider("Character's size", &c.board_size, 6, 60, "%.0f cm", kVr, L"board_size",
                       "How tall the character is on your table. The world goes with it.");
                slider("Distance", &c.board_distance, 0.2f, 1.5f, "%.2f m", kVr,
                       L"board_distance", "How far before you the character stands.");
                slider("Height", &c.board_height, 0.1f, 1.5f, "%.2f m", kVr, L"board_height",
                       "How far below your eyes the character is.");
            }
            if (c.view)
            {
                slider("Aim assist", &c.aim_help, 0, 1, "%.2f", kVr, L"aim_help",
                       "Pointing near an enemy aims at it. Higher helps from further "
                       "off, 0 = off.");
                toggle("Stay out of walls", &c.view_collision, kVr, L"view_collision",
                       "You come nearer when a wall would be in the way.");
            }
            ImGui::SeparatorText("What you see of yourself");
            ImGui::BeginDisabled(c.view != 0);
            static const char* const bodies[] = { "None", "Hands", "Arms", "Whole body" };
            for (int i = 0; i < 4; ++i)
            {
                if (choice(bodies[i], c.view ? i == 3 : c.body == i, i == 0))
                {
                    c.body = i;
                    save(kVr, L"body", float(i));
                }
                tip("In first person. From outside it is always the whole body.");
            }
            ImGui::EndDisabled();
            ImGui::BeginDisabled(c.view != 0 || !c.body);
            slider("Wrist angle", &c.hand_lean, -30, 90, "%.0f deg", kVr, L"hand_lean",
                   "The free hand, seen from the wrist. Higher turns it up "
                   "towards the thumb. Set it so that hand and arm are in line.");
            ImGui::EndDisabled();
            ImGui::SeparatorText("Whose body");
            ImGui::BeginDisabled(!own);
            for (int i = 0; i < 2; ++i)
            {
                if (choice(i ? "The mod's" : "Hard Reset Redux's", (own && !c.body_free) != (i == 1),
                           i == 0))
                {
                    c.body_free = i == 1;
                    save(kVr, L"body_free", float(i));
                }
                tip("Redux's is there once hrvr_get_body.exe has taken it out of your own copy.");
            }
            ImGui::EndDisabled();
            ImGui::EndDisabled();
            if (!found)
                ImGui::TextDisabled("The body's files are missing: HardResetVR\\body_free.");
            else if (!own)
                ImGui::TextDisabled("For Redux's, run hrvr_get_body.exe once.");
        }

        void test_page(Config& c)
        {
            bool on = c.weapons_before[0] != 0;
            if (ImGui::Checkbox("All weapons", &on))
                dev_all_weapons(on);
            tip("Every gun and gun upgrade. Off puts back what you had. A "
                "checkpoint or save reached meanwhile keeps them until then.");
            static bool god = false;
            if (ImGui::Checkbox("Cannot be hurt", &god))
                dev_queue(god ? "imbad 1" : "imbad 0");
            tip("Until it is switched off or a level is loaded.");
        }

        void build()
        {
            Config& c = config_edit();
            g_tip = nullptr;
            g_preview = false;
            bool keep = true;
            ImGui::SetNextWindowPos(ImVec2(0, 0));
            ImGui::SetNextWindowSize(ImVec2(float(kSize), float(kSize)));
            if (ImGui::Begin("Hard Reset VR settings", &keep,
                             ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoResize |
                             ImGuiWindowFlags_NoCollapse |
                             ImGuiWindowFlags_NoSavedSettings))
            {
                if (ImGui::Button("Recentre"))
                    vr_recentre();
                tip("Makes where you look now the middle. So does "
                    "holding the left stick in for a second, or the Home key.");
                ImGui::SameLine();
                ImGui::TextDisabled("Changes are saved at once.");
                const float help = ImGui::GetTextLineHeightWithSpacing() * 3.0f;
                static const struct { const char* name; void (*draw)(Config&); } pages[] = {
                    { "Controls", controls_page }, { "Gamepad", gamepad_page },
                    { "Gun", gun_page },
                    { "HUD and screen", display_page }, { "Comfort", comfort_page },
                    { "View and body", body_page }, { "Picture", world_page } };
                if (ImGui::BeginTabBar("##pages"))
                {
                    for (const auto& p : pages)
                        if (ImGui::BeginTabItem(p.name))
                        {
                            ImGui::BeginChild("##page", ImVec2(0, -help));
                            ImGui::PushItemWidth(ImGui::GetContentRegionAvail().x * 0.62f);
                            p.draw(c);
                            ImGui::PopItemWidth();
                            ImGui::EndChild();
                            ImGui::EndTabItem();
                        }
                    static bool first = false;
                    if (c.test_menu && ImGui::BeginTabItem("Testing", nullptr,
                            c.test_menu == 2 && !first ? ImGuiTabItemFlags_SetSelected : 0))
                    {
                        first = true;
                        ImGui::BeginChild("##page", ImVec2(0, -help));
                        test_page(c);
                        ImGui::EndChild();
                        ImGui::EndTabItem();
                    }
                    ImGui::EndTabBar();
                }
                ImGui::Separator();
                ImGui::PushTextWrapPos(0);
                ImGui::TextUnformatted(g_tip ? g_tip : gamepad_on()
                    ? "Point by looking, or with the gyro. A presses, held it drags. "
                      "The right stick scrolls. B closes this menu."
                    : c.left_handed
                    ? "Pull the trigger to press, hold it to drag. The other hand's "
                      "trigger gives that hand the pointer. Y or A closes this menu."
                    : "Pull the trigger to press, hold it to drag. The other hand's "
                      "trigger gives that hand the pointer. B or X closes this menu.");
                ImGui::PopTextWrapPos();
            }
            ImGui::End();
            if (!keep)
                set_open(false);
        }

        // The mod's name and number, in the middle at the picture's bottom.
        void label_build(float size)
        {
            const char* const by = vr_backend() == VrBackendOpenVr ? "OpenVR"
                                 : vr_backend() == VrBackendOpenXr ? "OpenXR" : "no headset";
            char text[64];
            sprintf_s(text, "Hard Reset VR %s (%s)", HRVR_VERSION, by);
            ImDrawList* const d = ImGui::GetForegroundDrawList();
            ImFont* const font = ImGui::GetFont();
            const float tall = ImGui::GetFontSize() * 1.9f;
            const ImVec2 wide = font->CalcTextSizeA(tall, FLT_MAX, 0, text);
            const ImVec2 at((size - wide.x) * 0.5f, size - wide.y * 1.5f);
            for (int i = 0; i < 9; ++i)     // dark around it, to be read on anything
                if (i != 4)
                    d->AddText(font, tall, ImVec2(at.x + (i % 3 - 1) * 3.0f, at.y + (i / 3 - 1) * 3.0f),
                               IM_COL32(0, 0, 0, 110), text);
            d->AddText(font, tall, at, IM_COL32_WHITE, text);
        }

        // Upright on the menu's bottom edge, as large from wherever that is.
        void place_label(const float* c, const float* x, const float* y, float far_off)
        {
            const float scale = config().world_scale;
            float nx = 0, ny = 0;
            for (int j = 0; j < 3; ++j)
            {
                nx += x[j] * x[j];
                ny += y[j] * y[j];
            }
            nx = fmaxf(sqrtf(nx), 1e-6f);
            ny = fmaxf(sqrtf(ny), 1e-6f);
            const float half = far_off * tanf(kWidth * 0.5f * 0.0174533f);
            const float low = kLabelLow;
            for (int j = 0; j < 3; ++j)
            {
                g_right[j] = x[j] / nx;
                g_up[j] = y[j] / ny;
                g_centre[j] = (c[j] - y[j] * low) / scale + g_up[j] * half;
            }
            g_distance = far_off;
        }

        bool draw(IDirect3DDevice9* dev, const VrInput& in, const float* at)
        {
            if (!ready(dev))
                return false;
            const int hand = g_pointer;
            ImGui_ImplDX9_NewFrame();
            ImGuiIO& io = ImGui::GetIO();
            static LARGE_INTEGER freq{}, last{};
            LARGE_INTEGER now{};
            QueryPerformanceFrequency(&freq);
            QueryPerformanceCounter(&now);
            const float dt = float(double(now.QuadPart - last.QuadPart) /
                                   double(freq.QuadPart));
            last = now;
            io.DeltaTime = dt > 0.0001f && dt < 0.1f ? dt : 1.0f / 90;
            io.DisplaySize = ImVec2(float(kSize), float(kSize));

            // The off hand's lower button closes the menu.
            const bool press = in.trigger[hand] > 0.6f ||
                (hand == (config().left_handed ? 0 : 1) && in.primary[hand]);
            if (!press)
                g_click_ready = true;
            // A drag goes on when the hand strays off the panel.
            static float last_at[2] = { 0.5f, 0.5f };
            const bool drag = io.MouseDown[0] && press && g_click_ready;
            if (at)
                memcpy(last_at, at, sizeof(last_at));
            if (at || drag)
                io.AddMousePosEvent(last_at[0] * kSize, last_at[1] * kSize);
            else
                io.AddMousePosEvent(-FLT_MAX, -FLT_MAX);
            io.AddMouseButtonEvent(0, press && g_click_ready && (at || drag));
            if (at && fabsf(in.stick[hand][1]) > 0.3f)
                io.AddMouseWheelEvent(0, in.stick[hand][1] * io.DeltaTime * 12);

            ImGui::NewFrame();
            build();
            return paint(dev);
        }

        // A picture without a pointer, made by one function.
        bool draw_plain(IDirect3DDevice9* dev, void (*make)(float size))
        {
            if (!ready(dev))
                return false;
            ImGui_ImplDX9_NewFrame();
            ImGuiIO& io = ImGui::GetIO();
            io.DeltaTime = 1.0f / 90;
            io.DisplaySize = ImVec2(float(kSize), float(kSize));
            io.AddMousePosEvent(-FLT_MAX, -FLT_MAX);
            io.AddMouseButtonEvent(0, false);
            ImGui::NewFrame();
            make(float(kSize));
            return paint(dev);
        }

        // Ends the Dear ImGui frame, into the panel's picture.
        bool paint(IDirect3DDevice9* dev)
        {
            ImGui::Render();
            IDirect3DSurface9 *to = nullptr, *old = nullptr, *depth = nullptr;
            if (FAILED(g_panel.picture->GetSurfaceLevel(0, &to)))
                return false;
            D3DVIEWPORT9 port{};
            dev->GetRenderTarget(0, &old);
            dev->GetDepthStencilSurface(&depth);
            dev->GetViewport(&port);
            dev->SetDepthStencilSurface(nullptr);
            dev->SetRenderTarget(0, to);
            dev->BeginScene();
            dev->Clear(0, nullptr, D3DCLEAR_TARGET, 0, 1.0f, 0);
            ImGui_ImplDX9_RenderDrawData(ImGui::GetDrawData());
            dev->EndScene();
            dev->SetRenderTarget(0, old);
            dev->SetDepthStencilSurface(depth);
            dev->SetViewport(&port);
            to->Release();
            if (old)
                old->Release();
            if (depth)
                depth->Release();
            return true;
        }
    }

    bool menu_open() { return g_open; }
    void menu_toggle() { set_open(!g_open); }

    bool menu_vignette() { return g_open && g_preview; }

    bool menu_pause_pressed()
    {
        const DWORD end = g_pulse_end;
        return end && (LONG)(end - GetTickCount()) > 0;
    }

    const MenuPanel& menu_panel() { return g_panel; }

    bool menu_label(IDirect3DDevice9* dev, const float* c, const float* x, const float* y,
                    float far_off)
    {
        place_label(c, x, y, far_off);
        corners(kWidth);
        g_panel.has_laser = g_panel.hit = g_panel.alone = false;
        return draw_plain(dev, label_build);
    }

    bool menu_frame(IDirect3DDevice9* dev, const VrView& v)
    {
        VrInput in = vr_input();
        buttons(in);
        if (gamepad_on())
            in = gamepad_menu_input<VrInput>();
        const int gun = config().left_handed ? 0 : 1;
        static bool was_back = false;
        const bool back_down = in.active && in.secondary[gun];
        const bool back = back_down && !was_back;
        was_back = back_down;
        g_panel.alone = false;
        if (g_open && back && !target_on())
            set_open(false);
        bool opened;
        if (wheel_frame(in, &opened) && v.valid)
        {
            if (opened || g_placed != vr_recentres())
                place(v, 0, kWheelDown);
            corners(kWheelWidth);
            g_panel.has_laser = g_panel.hit = false;
            return draw_plain(dev, wheel_build);
        }
        if (!g_open || !v.valid)
            return false;
        static bool target = false;
        if (target != target_on())
        {
            target = !target;
            g_just_opened = true;
            g_click_ready = false;      // the same pull is not for the other
        }
        if (target)
        {
            if (g_just_opened || g_placed != vr_recentres())
                place(v, 0, 0, kTarget);
            g_just_opened = false;
            const float scale = config().world_scale;
            const float half = corners(kTargetWidth) * scale;
            const float middle[3] = { g_centre[0] * scale, g_centre[1] * scale,
                                      g_centre[2] * scale };
            target_frame(v, in, back, middle, g_right, g_up, half);
            g_panel.has_laser = g_panel.hit = false;
            g_panel.alone = !camera_in_game();   // no gun to see there
            return draw_plain(dev, target_build);
        }
        if (g_just_opened || g_placed != vr_recentres())
            place(v, kLeft, kDown);
        g_just_opened = false;
        if (gamepad_on())
            g_pointer = gun;
        else
            choose_pointer(in);
        float at[2];
        const bool hit = aim(v, at);
        return draw(dev, in, hit ? at : nullptr) && g_open;
    }

    void menu_release()
    {
        if (g_panel.picture)
            g_panel.picture->Release();
        g_panel.picture = nullptr;
        if (g_backend)
            ImGui_ImplDX9_Shutdown();
        g_backend = false;
    }
}
