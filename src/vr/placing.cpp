// Where the dial and the flat screen are put, the same in both games.

#include "placing.h"

#include "../common/config.h"
#include "arm_reach.h"

#include <windows.h>
#include <cmath>
#include <cstring>

namespace hrvr
{
    // Worn like a watch: on the arm behind the palm, and seen straight on
    // it looks as the game has it seen from the eye. It turns in its own
    // plane, so that it is always the right way up for the head.
    bool dial_on_wrist(const Mat palm[2], const bool ok[2], const Mat look, const float* at,
                   const Mat turned, const Mat base, Mat want)
    {
        const int gun = config().left_handed ? 0 : 1;
        const int hand = config().dial_place == 2 ? gun : 1 - gun;
        if (!ok[hand])
            return false;
        // The palm's x comes out of the back of the right hand and out of
        // the palm of the left; y goes up the arm; -z is the thumb's side.
        // With an arm to be seen, up that one.
        Mat p;
        lean_palm(palm[hand], config().body ? config().hand_lean : 0, p);
        const float a = config().wrist_turn * 0.0174533f;
        const float side = cosf(a) * (hand ? 1.0f : -1.0f), thumb = -sinf(a);
        const float scale = config().world_scale;
        // Clear of the gun, on its hand.
        const float out = config().wrist_out + (hand == gun ? 0.13f : 0.0f);
        Mat face = { { 0, 0, 0, 0 }, { 0, 0, 0, 0 }, { 0, 0, 0, 0 }, { 0, 0, 0, 1 } };
        float dot = 0, n = 0;
        for (int j = 0; j < 3; ++j)
        {
            face[2][j] = side * p[0][j] + thumb * p[2][j];
            face[3][j] = p[3][j] + scale * (config().wrist_along * p[1][j] +
                                            out * face[2][j]);
            const float d = look[3][j] - face[3][j];
            n += d * d;
        }
        n = sqrtf(n);
        for (int j = 0; j < 3; ++j)
        {
            if (config().wrist_faces && n > 0.05f)
                face[2][j] = (look[3][j] - face[3][j]) / n;
            dot += face[2][j] * look[1][j];
        }
        n = 0;
        for (int j = 0; j < 3; ++j)
        {
            face[1][j] = look[1][j] - dot * face[2][j];
            n += face[1][j] * face[1][j];
        }
        n = sqrtf(n);
        for (int j = 0; j < 3; ++j)     // seen edge on: any way will do
            face[1][j] = n > 0.05f ? face[1][j] / n : p[1][j];
        for (int j = 0; j < 3; ++j)
        {
            const int k = (j + 1) % 3, l = (j + 2) % 3;
            face[0][j] = face[1][k] * face[2][l] - face[1][l] * face[2][k];
        }
        // The same three directions where the game has it.
        const float dist = sqrtf(at[0] * at[0] + at[1] * at[1] + at[2] * at[2]);
        const float flat = sqrtf(at[0] * at[0] + at[1] * at[1]);
        if (dist < 0.01f || flat < 0.01f)
            return false;
        const float z[3] = { -at[0] / dist, -at[1] / dist, -at[2] / dist };
        const float x[3] = { at[1] / flat, -at[0] / flat, 0 };
        Mat seen = { { x[0], x[1], x[2], 0 }, { 0, 0, 0, 0 },
                     { z[0], z[1], z[2], 0 }, { 0, 0, 0, 1 } };
        for (int j = 0; j < 3; ++j)
        {
            const int k = (j + 1) % 3, l = (j + 2) % 3;
            seen[1][j] = z[k] * x[l] - z[l] * x[k];
        }
        Mat m, back, turn;
        rigid_inverse(seen, back);
        mul(turned, back, turn);
        turn[3][0] = turn[3][1] = turn[3][2] = 0;   // only how it is turned
        mul(turn, face, m);
        mul(m, base, want);
        return true;
    }

    void stand_screen(const Mat head, bool valid, unsigned recentres, Mat out)
    {
        static Mat stand = { { 1, 0, 0, 0 }, { 0, 1, 0, 0 }, { 0, 0, 1, 0 }, { 0, 0, 0, 1 } };
        static DWORD last = 0;
        static bool stood = false;
        static unsigned recentred = 0;
        memcpy(out, stand, sizeof(stand));
        const DWORD now = GetTickCount();
        const bool stays = stood && now - last < 500 && recentred == recentres;
        if (!valid)
            return;
        last = now;
        stood = true;
        if (stays)
            return;
        recentred = recentres;
        // Straight up or down, the top of the head says where ahead is.
        const float s = head[2][1] > 0 ? 1.0f : -1.0f;
        float x = -head[2][0], z = -head[2][2];
        if (x * x + z * z < 0.05f)
        {
            x = head[1][0] * s;
            z = head[1][2] * s;
        }
        const float n = sqrtf(x * x + z * z);
        if (n < 1e-3f)
            return;
        x /= n;
        z /= n;
        const Mat m = { { -z, 0, x, 0 }, { 0, 1, 0, 0 }, { -x, 0, -z, 0 },
                        { head[3][0], head[3][1], head[3][2], 1 } };
        memcpy(stand, m, sizeof(m));
        memcpy(out, m, sizeof(m));
    }
}
