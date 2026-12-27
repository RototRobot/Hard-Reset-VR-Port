#include "weapon_wheel.h"
#include "camera.h"
#include "settings_menu.h"
#include "two_hands.h"

#include "../common/config.h"
#include "../common/log.h"

#include "imgui.h"

#include <windows.h>
#include <cfloat>
#include <cmath>

namespace hrvr
{
    namespace
    {
        const DWORD kHold = 200, kKeep = 400;   // ms
        const int kModes = 5;
        const float kSlot = 6.2831853f / kModes;

        int g_weapon = 0;               // whose grip is held, 0 = none
        int g_mode = 0;                 // pointed at, 0 = none
        bool g_shown = false;
        volatile bool g_stick = false;
        volatile LONG g_ask = 0, g_owned = 0x3FF;
        // One wheel, on the gun hand's grip, for the gun that is drawn.
        bool g_one = false;
        volatile LONG g_drawn = 0;      // which that is, 0 until answered
        volatile LONG g_chosen = 0;     // weapon * 16 + mode, for the game thread
    }

    bool wheel_frame(const VrInput& in, bool* opened)
    {
        static bool armed = false;      // both grips were let go in play
        static DWORD since = 0, pointed = 0;
        *opened = false;
        const int off = config().left_handed ? 1 : 0;
        // Not while that hand holds the barrel.
        const float a = two_hands_grip() || (g_weapon ? g_one : config().wheel_gun_hand)
                            ? 0.0f : in.squeeze[off],
                    b = in.squeeze[1 - off];
        const float* const s = in.stick[1 - vr_move_hand()];
        const float tilt = sqrtf(s[0] * s[0] + s[1] * s[1]);
        const DWORD now = GetTickCount();

        if (!in.active || !config().controls || !camera_in_game() ||
            camera_loading() || menu_open())
        {
            armed = g_shown = false;
            g_weapon = g_mode = 0;
            g_stick = in.active && g_stick && tilt > 0.3f;
            return false;
        }
        // Lower to let go than to take hold, or a loose grip chatters.
        const bool held = g_weapon && (g_weapon == 1 && !g_one ? a : b) > 0.4f;
        if (g_weapon && g_one && g_drawn)
            g_weapon = g_drawn;
        if (g_weapon && !held)
        {
            // The one wheel's gun is in the hand already: no mode, no change.
            if (!g_one || (g_mode && g_drawn))
                g_chosen = g_weapon * 16 + g_mode;
            g_weapon = g_mode = 0;
            g_shown = false;
        }
        if (!g_weapon)
        {
            if (a < 0.4f && b < 0.4f)
                armed = true;
            else if (armed && (a > 0.6f || b > 0.6f))
            {
                armed = false;
                g_weapon = a > 0.6f ? 1 : 2;
                g_one = config().wheel_gun_hand;
                since = now;
                g_drawn = 0;
                g_ask = 1;
            }
        }
        if (g_weapon)
        {
            // A turn already under way goes on until the wheel is there.
            if (tilt < 0.3f || now - since >= kHold)
                g_stick = true;
            if (g_stick && tilt > 0.5f)
            {
                float angle = atan2f(s[0], s[1]);   // clockwise from the top
                if (angle < 0)
                    angle += kModes * kSlot;
                g_mode = int(angle / kSlot + 0.5f) % kModes + 1;
                pointed = now;
            }
            else if (g_mode && now - pointed > kKeep)
                g_mode = 0;
            if (!g_shown && (!g_one || g_drawn) && (g_mode || now - since >= kHold))
                g_shown = *opened = true;
        }
        else if (tilt < 0.3f)
            g_stick = false;
        return g_shown;
    }

    bool wheel_has_stick() { return g_stick; }

    bool wheel_take(int* weapon, int* mode)
    {
        const LONG c = InterlockedExchange(&g_chosen, 0);
        *weapon = c / 16;
        *mode = c % 16;
        return c != 0;
    }

    bool wheel_asks() { return InterlockedExchange(&g_ask, 0) != 0; }

    void wheel_owned(int modes) { g_owned = modes; }
    void wheel_drawn(int weapon) { g_drawn = weapon; }

    void wheel_build(float size)
    {
        ImDrawList* const d = ImGui::GetBackgroundDrawList();
        ImFont* const font = ImGui::GetFont();
        const ImVec2 mid(size * 0.5f, size * 0.5f);
        const float in = size * 0.19f, out = size * 0.47f;
        const ImU32 mine = g_weapon == 1 ? IM_COL32(255, 150, 50, 255)
                                         : IM_COL32(70, 190, 255, 255);
        const auto text = [&](ImVec2 at, float height, ImU32 c, const char* t)
        {
            const ImVec2 w = font->CalcTextSizeA(height, FLT_MAX, 0, t);
            d->AddText(font, height, ImVec2(at.x - w.x / 2, at.y - w.y / 2), c, t);
        };
        for (int i = 0; i < kModes; ++i)
        {
            const bool have = g_owned >> (i + (g_weapon == 1 ? 0 : kModes)) & 1;
            const bool on = g_mode == i + 1 && have;
            const float at = i * kSlot - 1.5707963f, half = kSlot / 2 - 0.025f;
            // A slice is not convex: one thick line along its middle.
            d->PathArcTo(mid, (in + out) / 2, at - half, at + half, 32);
            d->PathStroke(on ? mine : IM_COL32(8, 24, 28, 215), 0, out - in);
            d->PathArcTo(mid, out, at - half, at + half, 32);
            d->PathStroke(have ? mine : IM_COL32(60, 74, 78, 255), 0, size * 0.008f);
            // As the game's dial has them.
            static const char* const kNames[2][kModes] = {
                { "RIFLE", "SHOTGUN", "GRENADE", "RPG", "MINES" },
                { "PLASMA", "BLASTER", "MORTAR", "RAILGUN", "SMARTGUN" } };
            const float r = (in + out) / 2;
            text(ImVec2(mid.x + cosf(at) * r, mid.y + sinf(at) * r), size * 0.062f,
                 on ? IM_COL32(0, 0, 0, 255) : have ? IM_COL32(235, 248, 255, 255)
                                                 : IM_COL32(96, 110, 114, 255),
                 kNames[g_weapon == 1 ? 0 : 1][i]);
        }
        d->AddCircleFilled(mid, in * 0.9f, g_mode ? IM_COL32(8, 24, 28, 215)
                                                  : IM_COL32(24, 60, 68, 235), 48);
        text(mid, size * 0.12f, mine, g_weapon == 1 ? "CLN" : "NRG");
    }
}
