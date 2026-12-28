#include "moves.h"

#include "../common/log.h"

#include <windows.h>
#include <cmath>
#include <cstring>
#include <string>

namespace hrvr
{
    namespace
    {
        const int kMost = 73, kParts = 32;
        const float kPi = 3.14159265f;
        const float kDieFaster = 2.2f;      // the game's menu is there after a second

        struct Turn { float x, y, z, w; };
        struct Clip
        {
            int frames = 0;
            bool loops = false;
            float fps = 30, over_ground[2]{};
            std::vector<float> hips;        // three a frame, in hip heights
            std::vector<Turn> turns;        // frames * parts
        };
        enum Name { Walk, Jog, Run, BackLeft, Jump, Die, kClips };
        const char* const kNames[kClips] = { "walk", "jog", "run", "back", "jump", "die" };

        // What the body can be doing; each fades in and out by itself.
        enum Doing { Stand, Ahead, AsideLeft, AsideRight, Back, Air, Dead, kDoings };
        struct State
        {
            float weight[kDoings], turn[kDoings];
            float step;             // of the walk, 0..1 a pair of steps
            float speed;
            float in_air, dead;     // seconds
            Doing way;
        };

        Clip g_clip[kClips];
        int g_parts = 0;
        char g_part_name[kParts][17];
        float g_part_way[kParts][3];        // to the next joint, at rest
        int g_other[kParts];                // the same on the other side
        Turn g_stand[kParts];               // arms that hang down
        float g_yaw[kParts];                // how much it turns with the legs

        int g_bones = 0, g_up[kMost], g_part[kMost];
        int g_hips = -1;
        Turn g_fit[kMost], g_fit_mirrored[kMost];
        State g_s{};
        bool g_fresh = true;

        Turn unit(Turn a)
        {
            const float n = sqrtf(a.x * a.x + a.y * a.y + a.z * a.z + a.w * a.w);
            if (n < 1e-6f)
                return { 0, 0, 0, 1 };
            return { a.x / n, a.y / n, a.z / n, a.w / n };
        }

        // First a, then b.
        Turn then(const Turn& a, const Turn& b)
        {
            return { b.w * a.x + b.x * a.w + b.y * a.z - b.z * a.y,
                     b.w * a.y - b.x * a.z + b.y * a.w + b.z * a.x,
                     b.w * a.z + b.x * a.y - b.y * a.x + b.z * a.w,
                     b.w * a.w - b.x * a.x - b.y * a.y - b.z * a.z };
        }

        void add(Turn& sum, const Turn& a, float weight)
        {
            const float side = sum.x * a.x + sum.y * a.y + sum.z * a.z + sum.w * a.w;
            const float k = side < 0 ? -weight : weight;
            sum.x += a.x * k;
            sum.y += a.y * k;
            sum.z += a.z * k;
            sum.w += a.w * k;
        }

        // Counted from +x over +y; about +x: ahead goes up.
        Turn about_up(float a) { return { 0, 0, sinf(a / 2), cosf(a / 2) }; }
        Turn about_right(float a) { return { sinf(a / 2), 0, 0, cosf(a / 2) }; }

        void to_matrix(const Turn& q, float m[3][3])
        {
            const float x = q.x, y = q.y, z = q.z, w = q.w;
            m[0][0] = 1 - 2 * (y * y + z * z); m[0][1] = 2 * (x * y + z * w); m[0][2] = 2 * (x * z - y * w);
            m[1][0] = 2 * (x * y - z * w); m[1][1] = 1 - 2 * (x * x + z * z); m[1][2] = 2 * (y * z + x * w);
            m[2][0] = 2 * (x * z + y * w); m[2][1] = 2 * (y * z - x * w); m[2][2] = 1 - 2 * (x * x + y * y);
        }

        // The shortest turn from one direction to another.
        Turn between(const float* a, const float* b)
        {
            return unit({ a[1] * b[2] - a[2] * b[1], a[2] * b[0] - a[0] * b[2],
                          a[0] * b[1] - a[1] * b[0], 1 + a[0] * b[0] + a[1] * b[1] + a[2] * b[2] });
        }

        bool ends(const char* name, const char* with)
        {
            const size_t n = strlen(name), k = strlen(with);
            return n >= k && !strcmp(name + n - k, with);
        }

        float wrap(float a) { return atan2f(sinf(a), cosf(a)); }
        float soft(float x, float from, float to)
        {
            const float t = fmaxf(0, fminf(1, (x - from) / (to - from)));
            return t * t * (3 - 2 * t);
        }

        // A clip's bone and hips at a time between two frames.
        void look(const Clip& c, float frame, int part, Turn* turn, float* hips)
        {
            const float top = float(c.frames - 1);
            float f = c.loops ? fmodf(frame, float(c.frames)) : fmaxf(0, fminf(frame, top));
            if (f < 0)
                f += c.frames;
            const int a = min(int(f), c.frames - 1);
            const int b = a + 1 < c.frames ? a + 1 : c.loops ? 0 : a;
            const float t = f - a;
            if (turn)
            {
                Turn sum{};
                add(sum, c.turns[a * g_parts + part], 1 - t);
                add(sum, c.turns[b * g_parts + part], t);
                *turn = unit(sum);
            }
            if (hips)
                for (int j = 0; j < 3; ++j)
                    hips[j] = c.hips[a * 3 + j] * (1 - t) + c.hips[b * 3 + j] * t;
        }

        // How much of walk, jog and run at this speed.
        void gait(float speed, float out[3])
        {
            const float a = g_clip[Walk].over_ground[1], b = g_clip[Jog].over_ground[1],
                        c = g_clip[Run].over_ground[1];
            const float first = soft(speed, a, b), second = soft(speed, b, c);
            out[0] = 1 - first;
            out[1] = first * (1 - second);
            out[2] = first * second;
        }

        // Metres for one round of a clip.
        float stride(const Clip& c)
        {
            return sqrtf(c.over_ground[0] * c.over_ground[0] +
                         c.over_ground[1] * c.over_ground[1]) * c.frames / c.fps;
        }
    }

    bool moves_load(const std::vector<char>& file)
    {
        for (Clip& c : g_clip)
            c = Clip();
        g_parts = 0;
        size_t at = 0;
        const auto take = [&](void* to, size_t n) {
            if (n > file.size() - at)
                return false;
            memcpy(to, file.data() + at, n);
            at += n;
            return true;
        };
        struct { char magic[4]; unsigned version, parts, clips; } h{};
        if (!take(&h, sizeof(h)) || memcmp(h.magic, "HRVM", 4) || h.version != 1 ||
            h.parts < 1 || h.parts > unsigned(kParts) || h.clips > 64)
            return false;
        for (unsigned i = 0; i < h.parts; ++i)
        {
            memset(g_part_name[i], 0, sizeof(g_part_name[i]));
            if (!take(g_part_name[i], 16) || !take(g_part_way[i], 12))
                return false;
        }
        std::vector<short> packed(h.parts * 4);
        for (unsigned i = 0; i < h.clips; ++i)
        {
            struct { char name[16]; unsigned frames, loops; float fps, over_ground[2]; } head{};
            if (!take(&head, sizeof(head)) || head.frames < 1 || head.frames > 10000 ||
                !(head.fps > 0))
                return false;
            head.name[15] = 0;
            Clip c;
            c.frames = int(head.frames);
            c.loops = head.loops != 0;
            c.fps = head.fps;
            memcpy(c.over_ground, head.over_ground, sizeof(c.over_ground));
            for (int f = 0; f < c.frames; ++f)
            {
                float hips[3];
                if (!take(hips, sizeof(hips)) || !take(packed.data(), packed.size() * 2))
                    return false;
                c.hips.insert(c.hips.end(), hips, hips + 3);
                for (unsigned p = 0; p < h.parts; ++p)
                    c.turns.push_back(unit({ packed[p * 4] / 32767.0f, packed[p * 4 + 1] / 32767.0f,
                                             packed[p * 4 + 2] / 32767.0f, packed[p * 4 + 3] / 32767.0f }));
            }
            for (int n = 0; n < kClips; ++n)
                if (!strcmp(kNames[n], head.name))
                    g_clip[n] = c;
        }
        for (const Clip& c : g_clip)
            if (!c.frames || (&c <= &g_clip[BackLeft] && stride(c) < 0.1f))
                return false;
        g_parts = int(h.parts);
        for (int i = 0; i < g_parts; ++i)
        {
            const char* const n = g_part_name[i];
            const bool left = !strncmp(n, "Left", 4), right = !strncmp(n, "Right", 5);
            g_other[i] = i;
            const std::string other = left ? std::string("Right") + (n + 4)
                                    : right ? std::string("Left") + (n + 5) : n;
            for (int k = 0; k < g_parts; ++k)
                if (other == g_part_name[k])
                    g_other[i] = k;
            const bool arm = ends(n, "Arm") || ends(n, "Hand") || ends(n, "Shoulder");
            const bool leg = ends(n, "Leg") || ends(n, "Foot") || ends(n, "ToeBase");
            g_yaw[i] = leg || !strcmp(n, "Hips") ? 1.0f : !strcmp(n, "Spine") ? 0.5f : 0.0f;
            g_stand[i] = { 0, 0, 0, 1 };
            if (arm)
            {
                Turn sum{};
                for (int f = 0; f < g_clip[Walk].frames; ++f)
                    add(sum, g_clip[Walk].turns[f * g_parts + i], 1);
                g_stand[i] = unit(sum);
            }
        }
        return true;
    }

    void moves_fit(const char (*names)[33], const int* up, const Mat* from, int bones)
    {
        g_bones = bones;
        g_hips = -1;
        const auto find = [&](const std::string& name) {
            for (int i = 0; i < bones; ++i)
                if (name == names[i])
                    return i;
            return -1;
        };
        for (int i = 0; i < bones; ++i)
        {
            const std::string n = names[i];
            g_up[i] = up[i];
            g_part[i] = -1;
            for (int p = 0; p < g_parts; ++p)
                if (n == g_part_name[p])
                    g_part[i] = p;
            if (n == "Hips")
                g_hips = i;
            // A limb that rests in another direction than the clips' own.
            g_fit[i] = g_fit_mirrored[i] = { 0, 0, 0, 1 };
            const std::string side = !n.compare(0, 4, "Left") ? "Left"
                                   : !n.compare(0, 5, "Right") ? "Right" : "";
            const std::string part = n.substr(side.size());
            const char* const next = part == "UpLeg" ? "Leg" : part == "Leg" ? "Foot"
                                   : part == "Arm" ? "ForeArm" : part == "ForeArm" ? "Hand" : nullptr;
            const int to = next ? find(side + next) : -1;
            if (g_part[i] >= 0 && to >= 0)
            {
                float d[3], len = 0;
                for (int j = 0; j < 3; ++j)
                {
                    d[j] = from[to][3][j] - from[i][3][j];
                    len += d[j] * d[j];
                }
                for (float& v : d)
                    v /= fmaxf(sqrtf(len), 1e-6f);
                g_fit[i] = between(d, g_part_way[g_part[i]]);
                const float* const o = g_part_way[g_other[g_part[i]]];
                const float mirrored[3] = { -o[0], o[1], o[2] };
                g_fit_mirrored[i] = between(d, mirrored);
            }
            else if (part == "Hand" && up[i] >= 0)
            {
                g_fit[i] = g_fit[up[i]];
                g_fit_mirrored[i] = g_fit_mirrored[up[i]];
            }
        }
        moves_restart();
    }

    void moves_restart()
    {
        g_fresh = true;
        g_s = State();
        g_s.weight[Stand] = 1;
    }

    void moves_step(const Moving& m, float dt)
    {
        if (!g_parts)
            return;
        State& s = g_s;
        const float speed = sqrtf(m.velocity[0] * m.velocity[0] + m.velocity[1] * m.velocity[1]);
        s.speed = speed;
        s.in_air = m.in_air ? s.in_air + dt : 0;
        s.dead = m.dead ? s.dead + dt : 0;
        // To the left counts up. Which clip fits, and how far the legs then
        // have to turn; the one in use keeps a little longer.
        if (speed > 0.15f)
        {
            const float way = atan2f(-m.velocity[0], m.velocity[1]), off = fabsf(way);
            const float keep = 0.14f;
            const float near_ = 1.31f + (s.way == Ahead ? keep : -keep);
            const float far_ = 2.71f + (s.way == Back ? -keep : keep);
            s.way = off < near_ ? Ahead : off > far_ ? Back : way > 0 ? AsideLeft : AsideRight;
            const float* const v = g_clip[BackLeft].over_ground;
            const float aside = atan2f(-v[0], v[1]);
            const float own = s.way == Ahead ? 0 : s.way == Back ? kPi
                            : s.way == AsideLeft ? aside : -aside;
            const float turn = wrap(way - own);
            float& t = s.turn[s.way];
            t = s.weight[s.way] < 0.05f ? turn : t + (turn - t) * (1 - expf(-dt / 0.10f));
        }
        const float moves = soft(speed, 0.15f, 0.9f);
        float want[kDoings]{};
        if (m.dead)
            want[Dead] = 1;
        else if (s.in_air > 0.08f)
            want[Air] = 1;
        else
        {
            want[Stand] = 1 - moves;
            want[s.way == Stand ? Ahead : s.way] += moves;
        }
        const float soon = g_fresh ? 1 : 1 - expf(-dt / 0.09f);
        g_fresh = false;
        float all = 0;
        for (int i = 0; i < kDoings; ++i)
            all += s.weight[i] += (want[i] - s.weight[i]) * soon;
        for (float& w : s.weight)
            w /= fmaxf(all, 1e-6f);

        float g[3];
        gait(speed, g);
        float round = g[0] * stride(g_clip[Walk]) + g[1] * stride(g_clip[Jog]) + g[2] * stride(g_clip[Run]);
        const bool aside = s.way == AsideLeft || s.way == AsideRight;
        if (aside)
            round = stride(g_clip[BackLeft]);
        // Slower than any clip: shorter steps, not slow motion.
        const float rate = fmaxf(0.6f, fminf(2.4f, speed / round));
        s.step += rate * dt * (s.way == Back ? -1 : 1) * (moves > 0 ? 1 : 0);
        s.step -= floorf(s.step);
    }

    void moves_pose(const Mat* from, const Bearing& b, Mat* out)
    {
        if (!g_parts || g_hips < 0)
        {
            memcpy(out, from, sizeof(Mat) * g_bones);
            return;
        }
        const State& s = g_s;
        float g[3];
        gait(s.speed, g);
        // Slow steps are small ones.
        const float size = soft(s.speed, 0, 1.2f);
        float hips[3]{};
        Turn turn[kMost];
        Turn sum[kMost]{};
        for (int k = 0; k < kDoings; ++k)
        {
            const float weight = s.weight[k];
            if (weight < 0.002f)
                continue;
            const bool mirrored = k == AsideRight;
            const float yaw = k >= Ahead && k <= Back ? s.turn[k] : 0;
            const auto part = [&](int p, Turn* t, float* h) {
                if (k == Stand)
                {
                    if (t)
                        *t = g_stand[p];
                    if (h)
                        h[0] = h[1] = h[2] = 0;
                }
                else if (k == Ahead || k == Back)
                {
                    Turn all{};
                    float place[3]{};
                    for (int i = 0; i < 3; ++i)
                    {
                        if (g[i] < 0.002f)
                            continue;
                        const Clip& c = g_clip[Walk + i];
                        Turn one;
                        float at[3];
                        look(c, s.step * c.frames, p, t ? &one : nullptr, h ? at : nullptr);
                        if (t)
                            add(all, one, g[i]);
                        for (int j = 0; h && j < 3; ++j)
                            place[j] += at[j] * g[i];
                    }
                    if (t)
                        *t = unit(all);
                    if (h)
                        memcpy(h, place, sizeof(place));
                }
                else if (k == Air)
                {
                    // From the moment it leaves the ground, and then held.
                    look(g_clip[Jump], fminf(6 + s.in_air * 20, 13), p, t, h);
                    if (h)
                        h[0] = h[1] = h[2] = 0;
                }
                else if (k == Dead)
                    look(g_clip[Die], s.dead * g_clip[Die].fps * kDieFaster, p, t, h);
                else
                    look(g_clip[BackLeft], s.step * g_clip[BackLeft].frames, p, t, h);
            };
            const Turn legs = about_up(yaw);
            float h[3];
            part(0, nullptr, h);
            if (mirrored)
                h[0] = -h[0];
            hips[0] += weight * (h[0] * cosf(yaw) - h[1] * sinf(yaw));
            hips[1] += weight * (h[0] * sinf(yaw) + h[1] * cosf(yaw));
            hips[2] += weight * h[2];
            for (int i = 0; i < g_bones; ++i)
            {
                const int p = g_part[i];
                if (p < 0)
                    continue;
                Turn t;
                part(mirrored ? g_other[p] : p, &t, nullptr);
                if (mirrored)
                    t = { t.x, -t.y, -t.z, t.w };
                if (k >= Ahead && k <= Back && size < 1)
                {
                    Turn less{};
                    add(less, g_stand[p], 1 - size);
                    add(less, t, size);
                    t = unit(less);
                }
                const bool upper = !strncmp(g_part_name[p], "Spine", 5) ||
                                   !strcmp(g_part_name[p], "Neck") || !strcmp(g_part_name[p], "Head");
                if (upper && b.back < 1 && k != Dead)
                {
                    Turn less{ 0, 0, 0, 1 - b.back };
                    add(less, t, b.back);
                    t = unit(less);
                }
                t = then(mirrored ? g_fit_mirrored[i] : g_fit[i], t);
                if (yaw != 0 && g_yaw[p] > 0)
                    t = then(t, g_yaw[p] == 1 ? legs : about_up(yaw * g_yaw[p]));
                add(sum[i], t, weight);
            }
        }
        const float alive = 1 - s.weight[Dead];
        for (int i = 0; i < g_bones; ++i)
        {
            const int u = g_up[i], p = g_part[i];
            turn[i] = p >= 0 ? unit(sum[i]) : u >= 0 ? turn[u] : Turn{ 0, 0, 0, 1 };
            if (p >= 0)
            {
                const char* const n = g_part_name[p];
                const bool low = !strcmp(n, "Spine"), leg = g_yaw[p] == 1;
                const bool head = !strcmp(n, "Head"), neck = !strcmp(n, "Neck");
                if (!leg)
                {
                    const float share = low ? 0.5f : 1.0f;
                    // The head stays level when the chest leans.
                    const float lean = (head ? 0.0f : neck ? 0.4f : share) * -b.lean +
                                       (head ? 1.0f : neck ? 0.5f : 0.0f) * b.nod;
                    turn[i] = then(turn[i], about_right(lean * alive));
                    turn[i] = then(turn[i], about_up(b.twist * share * alive));
                }
            }
            float m[3][3];
            to_matrix(turn[i], m);
            for (int r = 0; r < 3; ++r)
                for (int j = 0; j < 3; ++j)
                    out[i][r][j] = from[i][r][0] * m[0][j] + from[i][r][1] * m[1][j] +
                                   from[i][r][2] * m[2][j];
            for (int r = 0; r < 4; ++r)
                out[i][r][3] = r == 3 ? 1.0f : 0.0f;
            if (u < 0 || i == g_hips)
            {
                for (int j = 0; j < 3; ++j)
                    out[i][3][j] = from[i][3][j] + (i == g_hips ? hips[j] * from[i][3][2] : 0);
                continue;
            }
            float d[3];
            for (int j = 0; j < 3; ++j)
                d[j] = from[i][3][j] - from[u][3][j];
            to_matrix(turn[u], m);
            for (int j = 0; j < 3; ++j)
                out[i][3][j] = out[u][3][j] + d[0] * m[0][j] + d[1] * m[1][j] + d[2] * m[2][j];
        }
    }
}
