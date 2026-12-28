// Where the player sits in third person, and what the character aims at.

#include "third_person.h"

#include "../common/config.h"
#ifndef HRVR_D3D11
#include "arms.h"
#endif

#include <windows.h>
#include <cmath>
#include <cstring>

namespace hrvr
{
    namespace
    {
        const float kTall = 1.8f;       // the character, metres
        const float kClear = 0.3f;      // kept from walls

        struct Foe
        {
            const void* who;
            float at[3], half[2];
            unsigned long long seen;
        };
        Foe g_foes[64];
        const void* g_locked = nullptr;

        const float kMost = 20.0f;      // how much larger it may get
        float g_zoom = 1;               // of the table's scale, near walls

        float length(const float* v) { return sqrtf(v[0] * v[0] + v[1] * v[1] + v[2] * v[2]); }
    }

    static float full_scale()
    {
        return third_person() == Board ? kTall * 100.0f / config().board_size : 1.0f;
    }

    int third_person()
    {
#ifndef HRVR_D3D11
        // The game has no body for the player: without one there is nobody.
        if (!arms_found())
            return FirstPerson;
#endif
        return config().controls ? config().view : FirstPerson;
    }

    float third_scale()
    {
        return third_person() == Board ? fmaxf(full_scale() * g_zoom, 1.0f) : 1.0f;
    }

    void third_seat(const float eyes[3], float heading, float dt, unsigned recentres,
                    ThirdCast cast, Mat base)
    {
        static float middle[3], room = 1, beside = 1, faced = 0;
        static int mode = FirstPerson;
        static unsigned seen = ~0u;
        const Config& c = config();
        const float metre = full_scale() * c.world_scale;
        const bool board = third_person() == Board;
        const float s = sinf(heading), n = cosf(heading);
        const float right[2] = { n, s }, ahead[2] = { -s, n };

        // The table follows the figure, but not with each step: it may walk
        // about on it a little. Over the shoulder there is no such play.
        float off[3], slack = board ? 0.10f * metre : 0.0f;
        for (int j = 0; j < 3; ++j)
            off[j] = middle[j] - eyes[j];
        const bool jump = mode != third_person() || seen != recentres ||
                          length(off) > 3.0f * fmaxf(metre, 1.0f);
        mode = third_person();
        seen = recentres;
        if (jump)
        {
            memset(off, 0, sizeof(off));
        }
        else
        {
            // Turning goes about the figure.
            const float t = heading - faced, a = off[0], b = off[1];
            off[0] = a * cosf(t) - b * sinf(t);
            off[1] = a * sinf(t) + b * cosf(t);
            const float far_ = sqrtf(off[0] * off[0] + off[1] * off[1]);
            const float k = far_ > slack ? slack / far_ : 1.0f;
            off[0] *= k;
            off[1] *= k;
            // Steps and stairs come through softly.
            off[2] *= expf(-dt / (board ? 0.35f : 0.12f));
        }
        faced = heading;
        for (int j = 0; j < 3; ++j)
            middle[j] = eyes[j] + off[j];

        const float back = (board ? c.board_distance : c.shoulder_distance) * metre;
        const float up = (board ? c.board_height : c.shoulder_height) * metre;
        const float side = (board ? 0.0f : c.shoulder_side * (c.left_handed ? -1.0f : 1.0f)) * metre;
        // First to the side, or a wall behind would push the player back
        // behind the character's head.
        float from[3] = { middle[0], middle[1], middle[2] };
        if (side != 0)
        {
            const float by[3] = { right[0] * side, right[1] * side, 0 };
            float to[3];
            for (int j = 0; j < 3; ++j)
                to[j] = eyes[j] + by[j] * (1 + kClear / fabsf(side));
            const float t = c.view_collision ? cast(eyes, to, false, nullptr) : 1;
            const float k = t < 1 ? fmaxf(t * (1 + kClear / fabsf(side)) - kClear / fabsf(side), 0) : 1;
            beside = k < beside && !jump ? k : jump ? k : beside + (k - beside) * (1 - expf(-dt / 0.5f));
            for (int j = 0; j < 3; ++j)
                from[j] += by[j] * beside;
        }
        const float way[3] = { -ahead[0] * back, -ahead[1] * back, up };
        // Not into a wall: nearer then, at once, and back again slowly. A pole
        // or a railing is none: it does not stop the rays beside it.
        const float n_way = length(way);
        float free_ = 1;
        if (c.view_collision && n_way > 0.1f)
        {
            static const float kBeside[5][2] = { { 0, 0 }, { 0.3f, 0 }, { -0.3f, 0 }, { 0, 0.25f },
                                                 { 0, -0.25f } };
            float hit[5];
            int hits = 0;
            for (int i = 0; i < 5; ++i)
            {
                const float by = kBeside[i][0];
                const float a[3] = { from[0] + right[0] * by, from[1] + right[1] * by,
                                     from[2] + kBeside[i][1] };
                const float b[3] = { a[0] + way[0], a[1] + way[1], a[2] + way[2] };
                hit[i] = cast(a, b, false, nullptr);
                hits += hit[i] < 1;
                free_ = fminf(free_, hit[i]);
            }
            free_ = hit[0] >= 1 || hits < 4 ? 1.0f : fmaxf(free_ - kClear / n_way, 0.05f);
        }
        room = jump || free_ < room ? free_ : room + (free_ - room) * (1 - expf(-dt / 0.5f));
        // On the table all of it gets larger instead, where it stands: the
        // same view, without a figure right before the eyes.
        g_zoom = board ? fmaxf(room, 1.0f / kMost) : 1.0f;
        const Mat m = { { n, s, 0, 0 }, { 0, 0, 1, 0 }, { s, -n, 0, 0 },
                        { from[0] + way[0] * room, from[1] + way[1] * room,
                          from[2] + way[2] * room, 1 } };
        memcpy(base, m, sizeof(m));
    }

    void third_foe(const void* who, const float at[3], const float half[2])
    {
        const unsigned long long now = GetTickCount64();
        Foe* to = g_foes;
        for (Foe& f : g_foes)
            if (f.who == who)
            {
                to = &f;
                break;
            }
            else if (f.seen < to->seen)
                to = &f;
        to->who = who;
        memcpy(to->at, at, sizeof(to->at));
        memcpy(to->half, half, sizeof(to->half));
        to->seen = now;
    }

    // The one nearest to the line that is pointed along, if it is near enough
    // and in the character's sight. Once chosen it is kept a little longer.
    static bool foe_near(const float from[3], const float d[3], const float eyes[3],
                         ThirdCast cast, float target[3])
    {
        const void* const before = g_locked;
        g_locked = nullptr;
        const float most = config().aim_help * (third_person() == Board ? 0.20f : 0.14f);
        if (most <= 0)
            return false;
        const unsigned long long now = GetTickCount64();
        float best = 1;
        for (const Foe& f : g_foes)
        {
            if (!f.who || now - f.seen > 200)
                continue;
            // Where between its legs and its head the line comes nearest.
            const int kSteps = 6;
            const float reach = 0.6f * f.half[1];
            float at[3] = { f.at[0], f.at[1], f.at[2] }, off = 1e9f;
            for (int i = 0; i <= kSteps; ++i)
            {
                float v[3] = { f.at[0] - from[0], f.at[1] - from[1],
                               f.at[2] - from[2] + reach * (2.0f * i / kSteps - 1) };
                const float along = v[0] * d[0] + v[1] * d[1] + v[2] * d[2], n = length(v);
                if (along <= 0)
                    continue;
                const float o = fmaxf(sqrtf(fmaxf(n * n - along * along, 0)) -
                                      0.5f * f.half[0], 0) / along;
                if (o < off)
                {
                    off = o;
                    at[2] = from[2] + v[2];
                }
            }
            const float to[3] = { at[0] - eyes[0], at[1] - eyes[1], at[2] - eyes[2] };
            const float away = length(to);
            const float score = off / (most * (f.who == before ? 1.5f : 1.0f));
            if (score >= best || away < 0.5f || away > 60)
                continue;
            if (cast(eyes, at, false, nullptr) < 1)
            {
                // Behind cover it still has a head.
                at[2] = f.at[2] + reach;
                if (cast(eyes, at, false, nullptr) < 1)
                    continue;
            }
            best = score;
            g_locked = f.who;
            memcpy(target, at, sizeof(at));
        }
        return g_locked != nullptr;
    }

    void third_target(const Mat point, const float eyes[3], ThirdCast cast, float target[3])
    {
        const float far_away = 150.0f;
        // From beside the character on: what is behind it is not meant.
        float d[3], along = 0;
        for (int j = 0; j < 3; ++j)
        {
            d[j] = -point[2][j];
            along += (eyes[j] - point[3][j]) * d[j];
        }
        const bool board = third_person() == Board;
        const float start = board ? 0.0f : fmaxf(along, 0.0f);
        float from[3], to[3];
        for (int j = 0; j < 3; ++j)
        {
            from[j] = point[3][j] + d[j] * start;
            to[j] = from[j] + d[j] * far_away;
        }
        if (foe_near(point[3], d, eyes, cast, target))
            return;
        const float t = cast(from, to, true, nullptr);
        for (int j = 0; j < 3; ++j)
            target[j] = from[j] + d[j] * far_away * t;
    }
}
