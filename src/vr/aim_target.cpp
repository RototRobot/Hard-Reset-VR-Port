#include "aim_target.h"
#ifndef HRVR_D3D11
#include "hands.h"
#endif

#include "../common/config.h"
#include "../common/log.h"

#include "imgui.h"

#include <cfloat>
#include <cstdio>

namespace hrvr
{
    namespace
    {
        const int kPast = 4;            // frames: before the pull moved the hand
        const float kMost = 60.0f;      // degrees, as the sliders have it
        const float kDegrees = 57.29578f;

        enum { Off, Aiming, Checking } g_step = Off;
        float g_old[2];                 // the angles from before
        bool g_free = false;            // it is the crosshair's that are sought
        struct Past { Mat hand; float palm[3]; } g_past[kPast], g_pull;
        unsigned g_seen = 0;
        bool g_ready = false, g_pulling = false, g_too_far = false;
        float g_dot[2];                 // where the gun points, 0..1
        bool g_dot_on = false;

        // The angles with which a shot from this hand hits the target. The
        // crosshair's turn about the barrel's start, the gun's about the palm.
        bool solve(const Past& past, int side, const float* target, float* pitch, float* yaw)
        {
            const Mat& hand = past.hand;
            float from[3] = { hand[3][0], hand[3][1], hand[3][2] };
            if (g_free)
                barrel_point(hand, kBarrelStart, 0, from);
            for (int n = 0; n < 8; ++n)
            {
                float d[3], w[3];
                for (int j = 0; j < 3; ++j)
                    w[j] = target[j] - from[j];
                for (int i = 0; i < 3; ++i)
                    d[i] = w[0] * hand[i][0] + w[1] * hand[i][1] + w[2] * hand[i][2];
                *pitch = atan2f(d[1], sqrtf(d[0] * d[0] + d[2] * d[2])) * kDegrees;
                *yaw = atan2f(d[0], -d[2]) * kDegrees;
                if (g_free)
                    break;
                Mat gun;
                gun_in_hand(hand, past.palm, side, *pitch, *yaw, gun);
                // The barrel is not in the middle of the hand.
                barrel_point(gun, kBarrelStart, 0, from);
            }
            return fabsf(*pitch) <= kMost && fabsf(*yaw) <= kMost;
        }

        float& pitch_of(Config& c) { return g_free ? c.crosshair_pitch : c.aim_pitch; }
        float& yaw_of(Config& c) { return g_free ? c.crosshair_yaw : c.aim_yaw; }

        void save(const wchar_t* key, float v)
        {
            wchar_t text[32];
            swprintf_s(text, L"%.4g", v);
            config_save(L"controllers", key, text);
        }
    }

    void gun_in_hand(const Mat point, const float palm[3], int hand, float up, float right,
                     Mat out)
    {
        float at[3];
        palm_on_gun(hand, at);
        Mat m;
        vr_aim_turn(point, up, right, m);
        for (int j = 0; j < 3; ++j)
            m[3][j] = palm[j] - config().weapon_size() *
                      (at[0] * m[0][j] - at[1] * m[2][j] + at[2] * m[1][j]);
        memcpy(out, m, sizeof(m));
    }

    bool target_on() { return g_step != Off; }

    void target_start()
    {
        g_free = config().crosshair_free;
        g_old[0] = pitch_of(config_edit());
        g_old[1] = yaw_of(config_edit());
        g_step = Aiming;
        g_seen = 0;
        g_ready = g_pulling = g_too_far = g_dot_on = false;
        log("target: up for the %s, the angles are %.1f up, %.1f right",
            g_free ? "crosshair" : "gun", g_old[0], g_old[1]);
    }

    void target_stop(bool keep)
    {
        if (g_step == Off)
            return;
        g_step = Off;
        Config& c = config_edit();
        if (keep)
        {
            save(g_free ? L"crosshair_pitch" : L"aim_pitch", pitch_of(c));
            save(g_free ? L"crosshair_yaw" : L"aim_yaw", yaw_of(c));
        }
        else
        {
            pitch_of(c) = g_old[0];
            yaw_of(c) = g_old[1];
        }
        log("target: %s, %.1f up, %.1f right", keep ? "kept" : "as before",
            pitch_of(c), yaw_of(c));
    }

    void target_frame(const VrView& v, const VrInput& in, bool back,
                      const float middle[3], const float right[3],
                      const float up[3], float half)
    {
        const int gun = config().left_handed ? 0 : 1;
        if (back)
        {
            if (g_step == Aiming)
            {
                target_stop(false);
                return;
            }
            g_step = Aiming;
            g_too_far = false;
        }
        g_dot_on = false;
        if (!v.hand_valid[gun])
        {
            g_seen = 0;
            return;
        }
        for (unsigned i = g_seen ? kPast - 1 : 0; i < kPast; ++i, ++g_seen)
        {
            Past& p = g_past[g_seen % kPast];
            memcpy(p.hand, g_free ? v.hand[gun] : v.point[gun], sizeof(Mat));
            memcpy(p.palm, v.palm[gun][3], sizeof(p.palm));
        }

        const float pull = in.trigger[gun];
        if (pull < 0.1f)
        {
            g_ready = true;
            g_pulling = false;
        }
        else if (!g_pulling)
        {
            g_pulling = true;
            g_pull = g_past[g_seen % kPast];    // the oldest
        }
        if (g_ready && pull > 0.6f)
        {
            g_ready = false;
            if (g_step == Checking)
            {
                target_stop(true);
                return;
            }
            float pitch, yaw;
            g_too_far = !solve(g_pull, gun, middle, &pitch, &yaw);
            log("target: aimed, %.1f up, %.1f right%s", pitch, yaw,
                g_too_far ? ", too far" : "");
            if (!g_too_far)
            {
                pitch_of(config_edit()) = pitch;
                yaw_of(config_edit()) = yaw;
                g_step = Checking;
            }
        }
        if (g_step != Checking)
            return;
        // Where a shot would go through the target.
        Mat held, hand;
        gun_in_hand(v.point[gun], v.palm[gun][3], gun, config().aim_pitch, config().aim_yaw,
                    held);
        shot_pose(held, hand);
        float from[3], normal[3], on = 0, dn = 0;
        barrel_point(hand, kBarrelStart, 0, from);
        for (int j = 0; j < 3; ++j)
        {
            const int a = (j + 1) % 3, b = (j + 2) % 3;
            normal[j] = right[a] * up[b] - right[b] * up[a];
            on += (middle[j] - from[j]) * normal[j];
            dn -= hand[2][j] * normal[j];
        }
        if (fabsf(dn) < 1e-4f || on / dn <= 0)
            return;
        g_dot[0] = g_dot[1] = 0.5f;
        for (int j = 0; j < 3; ++j)
        {
            const float d = from[j] - hand[2][j] * (on / dn) - middle[j];
            g_dot[0] += d * right[j] / (2 * half);
            g_dot[1] -= d * up[j] / (2 * half);
        }
        g_dot_on = true;
    }

    void target_build(float size)
    {
        ImDrawList* const d = ImGui::GetBackgroundDrawList();
        ImFont* const font = ImGui::GetFont();
        const ImVec2 mid(size * 0.5f, size * 0.5f);
        const ImU32 white = IM_COL32(235, 248, 255, 255),
                    red = IM_COL32(235, 70, 50, 255);
        const auto text = [&](float y, float height, ImU32 c, const char* t)
        {
            const ImVec2 w = font->CalcTextSizeA(height, FLT_MAX, 0, t);
            // Readable before anything.
            d->AddText(font, height, ImVec2(mid.x - w.x / 2 + 2, y * size + 2),
                       IM_COL32(0, 0, 0, 255), t);
            d->AddText(font, height, ImVec2(mid.x - w.x / 2, y * size), c, t);
        };
        for (int i = 4; i > 0; --i)
            d->AddCircleFilled(mid, size * 0.05f * i, i & 1 ? red : white, 64);
        d->AddCircleFilled(mid, size * 0.012f, IM_COL32(0, 0, 0, 255), 24);
        const char* const b = config().left_handed ? "Y" : "B";
        const char* const x = config().left_handed ? "A" : "X";
        char line[96];
        if (g_step == Aiming)
        {
            text(0.10f, size * 0.050f, g_too_far ? red : white, g_too_far
                 ? "That was too far off. Once more:"
                 : g_free ? "Point the gun's barrel at the middle, pull the trigger."
                          : "Hold the controller like a gun, aim at the middle,");
            text(0.16f, size * 0.050f, white, g_free
                 ? "The crosshair goes there, the gun stays as it is."
                 : "pull the trigger. The gun turns to point there.");
            sprintf_s(line, "%s: back", b);
            text(0.80f, size * 0.042f, white, line);
            return;
        }
        text(0.13f, size * 0.050f, white, "The blue dot is where your shots go now.");
        text(0.78f, size * 0.042f, white, "Trigger: keep it");
        sprintf_s(line, "%s: try again     %s: as it was", b, x);
        text(0.84f, size * 0.042f, white, line);
        if (g_dot_on)
        {
            const ImVec2 at(g_dot[0] * size, g_dot[1] * size);
            d->AddCircleFilled(at, size * 0.018f, IM_COL32(0, 0, 0, 255), 32);
            d->AddCircleFilled(at, size * 0.014f, IM_COL32(40, 170, 255, 255), 32);
        }
    }
}
