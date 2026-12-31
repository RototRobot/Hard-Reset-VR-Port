// Walking as smooth as the headset's rate, see smooth_walk.h.

#include "smooth_walk.h"

#include <algorithm>
#include <cmath>
#include <cstring>

namespace hrvr
{
    namespace
    {
        const float kJump = 0.6f;       // metres a step: that was no walking
        const float kBlend = 0.1f;      // a frame
        const double kSpare = 0.0015;   // seconds more behind, for the clock's jitter
        const double kAstray = 0.006;   // no further from the game's clock

        const int kSize = 5;            // the place, and two that come along
        struct Step { double at; float body[kSize]; };
        const int kSteps = 8;
        Step g_step[kSteps];            // the last ones, the newest first
        int g_steps = 0;                // 0: nothing known yet
        unsigned long long g_frame = 0;
        double g_time = 0;              // the game's clock
        double g_even = 0;              // the same without its jitter
        const int kTurns = 45;
        double g_took[kTurns];          // seconds of the last frames
        int g_frames = 0;
        float g_part = 0;               // how much of this is in use

        double slack(double turn) { return fmax(0.3 * turn, fmin(0.55 * turn, 0.0025)); }

        // Those around the one in the middle: a few hitches change nothing.
        double usual()
        {
            const int n = g_frames < kTurns ? g_frames : kTurns;
            double t[kTurns];
            memcpy(t, g_took, n * sizeof(double));
            std::nth_element(t, t + n / 2, t + n);
            const double middle = t[n / 2];
            double sum = 0;
            int count = 0;
            for (int i = 0; i < n; ++i)
                if (fabs(t[i] - middle) <= slack(middle))
                {
                    sum += t[i];
                    ++count;
                }
            return count ? sum / count : middle;
        }

        void next_frame(const StepClock& clock)
        {
            const double was = g_time, newest = g_step[0].at + clock.steps * (double)clock.length;
            g_time = newest + clock.left;
            const double took = g_time - was;
            if (clock.steps > 0)
            {
                memmove(g_step + 1, g_step, (kSteps - 1) * sizeof(Step));
                g_step[0].at = newest;
                if (g_steps < kSteps)
                    ++g_steps;
            }
            // The headset shows its pictures evenly, the game's clock is read
            // now a little sooner, now a little later. Frames left out count.
            g_took[g_frames++ % kTurns] = took;
            const double turn = usual();
            const double turns = turn > 0 ? floor(took / turn + 0.5) : 0;
            if (turns >= 1 && turns <= 3 && fabs(took - turns * turn) < slack(turn))
            {
                g_even += turns * turn;
                g_even += (g_time - g_even) * 0.1;
            }
            else
                g_even += took;
            if (fabs(g_even - g_time) > kAstray)
                g_even = g_time;
        }
    }

    void smooth_walk_stop() { g_steps = 0; }

    void smooth_walk(const float now[5], const StepClock& clock, bool carried, float out[5])
    {
        memcpy(out, now, kSize * sizeof(float));
        if (!(clock.length > 0.001f && clock.length < 0.1f))
        {
            g_steps = 0;
            return;
        }
        if (!g_steps)
        {
            g_steps = 1;
            g_step[0].at = 0;
            memcpy(g_step[0].body, now, sizeof(g_step[0].body));
            g_time = g_even = clock.left;
            g_frames = 0;
            g_part = 0;
            g_frame = clock.frame;
            return;
        }
        if (clock.frame != g_frame)
        {
            g_frame = clock.frame;
            next_frame(clock);
            g_part += carried ? -kBlend : kBlend;
            g_part = g_part < 0 ? 0 : g_part > 1 ? 1 : g_part;
        }
        float d[kSize], n = 0;
        for (int i = 0; i < kSize; ++i)
        {
            d[i] = now[i] - g_step[0].body[i];
            n += i < 3 ? d[i] * d[i] : 0;
        }
        const float most = kJump * (clock.steps > 0 ? clock.steps : 1);
        if (n > most * most)
            for (int s = 0; s < g_steps; ++s)
                memcpy(g_step[s].body, now, sizeof(g_step[s].body));
        else
            // Moved without a step: something else did, and all of it.
            for (int s = 0; s < (clock.steps > 0 ? 1 : g_steps); ++s)
                for (int i = 0; i < kSize; ++i)
                    g_step[s].body[i] += d[i];

        // The clock runs from half a step before the newest to half a step after.
        const double at = g_even - 0.5 * clock.length - kSpare;
        int s = 0;
        while (s + 1 < g_steps && g_step[s + 1].at >= at)
            ++s;
        if (s + 1 >= g_steps && g_step[s].at > at)
        {
            for (int i = 0; i < kSize; ++i)
                out[i] += (g_step[s].body[i] - now[i]) * g_part;
            return;
        }
        if (g_step[s].at <= at)
            return;
        const Step &a = g_step[s + 1], &b = g_step[s];
        const float k = float((at - a.at) / (b.at - a.at));
        for (int i = 0; i < kSize; ++i)
            out[i] += (a.body[i] + (b.body[i] - a.body[i]) * k - now[i]) * g_part;
    }
}
