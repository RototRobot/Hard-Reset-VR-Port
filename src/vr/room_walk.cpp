// Real steps move the player.

#include "room_walk.h"

#include "../common/config.h"

#include <cmath>
#include <cstring>

namespace hrvr
{
    namespace
    {
        const float kLeash = 0.35f;     // the head gets no further from the body
        const float kStill = 0.004f;    // less than this is not a step
        const float kFastest = 4.0f;    // m/s
        const float kBlocked = 0.8f;    // against a wall, not to climb it

        volatile bool g_active = false;
        unsigned g_recentred = 0;
        float g_head[2];                // from the room's middle, in the world
        float g_done[2];                // of that walked, before the last step
        float g_step[2];                // and in it
        float g_all[2];                 // all such steps, whichever way it faced
        float g_start[2], g_moved[2];   // the last step: from where, how far
        float g_asked[2], g_own[2];     // by us, by the game
        float g_dt = 0;                 // while our part is in the speed
        bool g_blocked = false;
        bool g_pushed = false;          // else something else moves the body

        void settle()
        {
            for (int j = 0; j < 2; ++j)
            {
                g_done[j] += g_step[j];
                g_all[j] += g_step[j];
            }
            memset(g_step, 0, sizeof(g_step));
            memset(g_moved, 0, sizeof(g_moved));
        }

        float clamp(float v, float a, float b) { return v < a ? a : v > b ? b : v; }
    }

    bool room_active() { return g_active; }

    bool room_stop()
    {
        const bool was = g_active;
        g_active = false;
        return was;
    }

    void room_frame(const Mat head, float heading, unsigned recentres)
    {
        const float s = sinf(heading), c = cosf(heading);
        const float x = head[3][0], z = head[3][2];
        const float now[2] = { x * c + z * s, x * s - z * c };
        static float faced = 0;
        if (!g_active || recentres != g_recentred)
        {
            memcpy(g_done, now, sizeof(now));
            memset(g_step, 0, sizeof(g_step));
            memset(g_moved, 0, sizeof(g_moved));
            g_dt = 0;
            g_recentred = recentres;
        }
        else if (heading != faced)
        {
            // The room turns about the player, not about its middle.
            const float s0 = sinf(faced), c0 = cosf(faced);
            g_done[0] += now[0] - (x * c0 + z * s0);
            g_done[1] += now[1] - (x * s0 - z * c0);
        }
        faced = heading;
        memcpy(g_head, now, sizeof(now));
        // Against a wall the world comes along instead.
        const float d[2] = { now[0] - g_done[0] - g_step[0], now[1] - g_done[1] - g_step[1] };
        const float n = sqrtf(d[0] * d[0] + d[1] * d[1]);
        const float far_ = kLeash * config().world_scale;
        if (n > far_)
            for (int j = 0; j < 2; ++j)
                g_done[j] += d[j] * (1 - far_ / n);
        g_active = true;
    }

    void room_walked(const float body[3], float out[2])
    {
        // The game may show the body part of the way through its last step.
        float k = 1.0f;
        const float n = g_moved[0] * g_moved[0] + g_moved[1] * g_moved[1];
        if (n > 1e-7f)
        {
            k = clamp(((body[0] - g_start[0]) * g_moved[0] +
                       (body[1] - g_start[1]) * g_moved[1]) / n, -1.0f, 2.0f);
        }
        for (int j = 0; j < 2; ++j)
            out[j] = g_done[j] + k * g_step[j];
    }

    void room_steps(float out[2])
    {
        for (int j = 0; j < 2; ++j)
            out[j] = g_all[j] + g_step[j];
    }

    void room_push(float* v, const float* at, float dt, bool (*ground)(const float*))
    {
        g_dt = 0;
        g_pushed = true;
        if (dt <= 0)
            return;
        settle();
        memcpy(g_start, at, sizeof(g_start));
        if (!g_active || !config().room_walk)
            return;
        float d[2] = { g_head[0] - g_done[0], g_head[1] - g_done[1] };
        const float n = sqrtf(d[0] * d[0] + d[1] * d[1]);
        if (n < kStill)
        {
            g_blocked = false;
            return;
        }
        // Not over an edge by leaning.
        const float ahead[3] = { at[0] + d[0] / n * 0.2f, at[1] + d[1] / n * 0.2f, at[2] };
        if (ground(at) && !ground(ahead))
            return;
        const float most = (g_blocked ? kBlocked : kFastest) * config().world_scale * dt;
        const float k = n > most ? most / n : 1.0f;
        for (int j = 0; j < 2; ++j)
        {
            g_asked[j] = d[j] * k;
            g_own[j] = v[j] * dt;
            v[j] += g_asked[j] / dt;
        }
        g_dt = dt;
    }

    void room_result(const float* at, const float* v, float* out)
    {
        memcpy(out, v, 4 * sizeof(float));
        if (!g_pushed)
            settle();
        g_pushed = false;
        if (g_dt <= 0)
            return;
        for (int j = 0; j < 2; ++j)
            g_moved[j] = at[j] - g_start[j];
        // What is left of our part after what stood in the way.
        const float n = g_asked[0] * g_asked[0] + g_asked[1] * g_asked[1];
        const float got = (g_moved[0] - g_own[0]) * g_asked[0] + (g_moved[1] - g_own[1]) * g_asked[1];
        const float k = clamp(got / n, 0.0f, 1.0f);
        g_blocked = k < 0.5f;
        for (int j = 0; j < 2; ++j)
        {
            g_step[j] = g_asked[j] * k;
            out[j] -= g_step[j] / g_dt;
        }
        g_dt = 0;
    }
}
