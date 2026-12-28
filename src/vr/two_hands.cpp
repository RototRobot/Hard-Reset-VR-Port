#include "two_hands.h"
#include "third_person.h"
#ifdef HRVR_D3D11
#include "xr_runtime.h"
#else
#include "camera.h"
#include "hands.h"
#include "settings_menu.h"
#endif

#include "../common/config.h"
#include "../common/log.h"

#include <windows.h>

namespace hrvr
{
    namespace
    {
        // Where the barrel can be taken: ahead of the game's eye point, and
        // how far from its middle. Metres.
        const float kFrom = 0.45f, kTo = 0.95f, kBelow = 0.05f, kReach = 0.14f;
        const float kSlip = 0.25f;      // slid along it this far: let go
        const DWORD kEase = 120;        // ms back to the wrist's own aim

        volatile OffHand g_state = OffHand::Hidden;
        volatile bool g_grip = false;
        bool g_held = false;
        float g_line[3];                // to the off hand, in the gun hand's axes
        float g_length = 0;
        float g_axis[3], g_angle = 0;   // the turn last given
        DWORD g_let_go = 0;

        float length(const float* a)
        {
            return sqrtf(a[0] * a[0] + a[1] * a[1] + a[2] * a[2]);
        }

        // Turns a vector about g_axis.
        void turn(float* p, float angle)
        {
            const float* const k = g_axis;
            const float c = cosf(angle), s = sinf(angle);
            const float d = (k[0] * p[0] + k[1] * p[1] + k[2] * p[2]) * (1 - c);
            const float r[3] = {
                p[0] * c + (k[1] * p[2] - k[2] * p[1]) * s + k[0] * d,
                p[1] * c + (k[2] * p[0] - k[0] * p[2]) * s + k[1] * d,
                p[2] * c + (k[0] * p[1] - k[1] * p[0]) * s + k[2] * d };
            memcpy(p, r, sizeof(r));
        }

        // The gun hand with all it holds, about its palm.
        void turn_hand(Mat hand, const float* palm, float angle)
        {
            for (int i = 0; i < 3; ++i)
                turn(hand[i], angle);
            float arm[3];
            for (int j = 0; j < 3; ++j)
                arm[j] = hand[3][j] - palm[j];
            turn(arm, angle);
            for (int j = 0; j < 3; ++j)
                hand[3][j] = palm[j] + arm[j];
        }

        bool at_barrel(const Mat hand, const float* palm)
        {
            float a[3], b[3], along = 0, all = 0, off = 0;
            barrel_point(hand, kFrom, -kBelow, a);
            barrel_point(hand, kTo, -kBelow, b);
            for (int j = 0; j < 3; ++j)
            {
                b[j] -= a[j];
                along += (palm[j] - a[j]) * b[j];
                all += b[j] * b[j];
            }
            const float t = fmaxf(0.0f, fminf(1.0f, along / all));
            for (int j = 0; j < 3; ++j)
            {
                const float d = palm[j] - a[j] - b[j] * t;
                off += d * d;
            }
            const float reach = kReach * config().world_scale;
            return off < reach * reach;
        }

        void buzz(int hand, float strength)
        {
            strength *= config().rumble;
            if (strength > 0.02f && !config().fake_headset)
                xr_input_haptic(hand, 0.04f, 0.0f, strength);
        }

        // The hand holds a gun, and nothing is in front of the world.
        bool gun_in_play()
        {
#ifdef HRVR_D3D11
            return camera_playing() && hands_on() && !hands_sword() && !settings_open() &&
                   third_person() == FirstPerson;
#else
            return camera_in_game() && !camera_loading() && !menu_open() &&
                   third_person() == FirstPerson;
#endif
        }

        void let_go(const char* why)
        {
            if (g_held)
            {
                g_let_go = GetTickCount();
                log("two hands: let go, %s", why);
            }
            g_held = false;
        }
    }

    bool two_hands_grip() { return g_grip; }
    OffHand two_hands_state() { return g_state; }

    void two_hands_frame(VrView& v, const VrInput& in)
    {
        static bool down = false, near_before = false;
        const int gun = config().left_handed ? 0 : 1, off = 1 - gun;
        // Lower to let go than to take hold, or a loose grip chatters.
        const bool was_down = down;
        down = in.active && in.squeeze[off] > (down ? 0.4f : 0.6f);
        if (!down)
            g_grip = false;
        const bool play = v.valid && in.active && config().controls &&
            config().two_handed && gun_in_play();
        if (!play)
        {
            let_go("not in play");
            g_angle = 0;
            near_before = false;
            g_state = OffHand::Hidden;
            return;
        }
        // Lost for a moment: the wrist aims, the hold stays.
        if (!v.hand_valid[gun] || !v.hand_valid[off])
        {
            g_state = OffHand::Hidden;
            if (g_held && !down && config().two_handed == 1)
                let_go("grip opened");
            return;
        }
        Mat& hand = v.hand[gun];
        const float* const palm = v.palm[gun][3];
        float line[3];
        for (int j = 0; j < 3; ++j)
            line[j] = v.palm[off][3][j] - palm[j];
        const float apart = length(line), scale = config().world_scale;
        const bool close = at_barrel(hand, v.palm[off][3]);

        if (g_held && (config().two_handed == 1 ? !down : down && !was_down))
        {
            let_go(config().two_handed == 1 ? "grip opened" : "grip pressed again");
            g_grip = down;
        }
        else if (g_held && (apart < 0.08f * scale ||
                            fabsf(apart - g_length) > kSlip * scale))
            let_go("the hand slipped off");
        else if (!g_held && close && down && !was_down)
        {
            g_held = g_grip = true;
            g_length = apart;
            for (int i = 0; i < 3; ++i)
                g_line[i] = (line[0] * hand[i][0] + line[1] * hand[i][1] +
                             line[2] * hand[i][2]) / apart;
            log("two hands: took hold, the hands %.2f m apart", apart / scale);
            buzz(off, 0.6f);
        }

        if (g_held)
        {
            // The least turn that brings the held spot to the off hand.
            float now[3], cross[3], dot = 0;
            for (int j = 0; j < 3; ++j)
            {
                now[j] = g_line[0] * hand[0][j] + g_line[1] * hand[1][j] +
                         g_line[2] * hand[2][j];
                dot += now[j] * line[j];
            }
            for (int j = 0; j < 3; ++j)
            {
                const int a = (j + 1) % 3, b = (j + 2) % 3;
                cross[j] = now[a] * line[b] - now[b] * line[a];
            }
            const float n = length(cross);
            g_angle = atan2f(n, dot);
            if (n > 1e-6f)
                for (int j = 0; j < 3; ++j)
                    g_axis[j] = cross[j] / n;
            else
                g_angle = 0;
            turn_hand(hand, palm, g_angle);
        }
        else if (g_angle != 0)
        {
            const DWORD since = GetTickCount() - g_let_go;
            if (since < kEase)
                turn_hand(hand, palm, g_angle * (1.0f - float(since) / kEase));
            else
                g_angle = 0;
        }
        if (close && !near_before && !g_held && !down)
            buzz(off, 0.25f);
        near_before = close;
        g_state = g_held ? OffHand::Hidden
                         : close ? OffHand::Near : OffHand::Away;
    }
}
