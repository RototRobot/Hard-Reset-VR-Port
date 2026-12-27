#include "hands.h"
#include "camera.h"
#include "vr_session.h"

#include "../common/config.h"
#include "../common/log.h"

#include <windows.h>

namespace hrvr
{
    namespace
    {
        // CPlayerMoveBehavior: this +80 pitch, +84 yaw; the player's input for
        // this step at player +E0F8 (turn) and +E104 (move: right, up, back).
        const uintptr_t kMoveSlot = 0x00A925EC;
        const uintptr_t kMove = 0x007A01F0;
        const size_t kPitch = 0x80, kYaw = 0x84, kTurn = 0xE0F8, kStep = 0xE104;
        const float* const kFrameTime = (const float*)0x00BAF918;

        // Every change of a node's local transform ends in this function,
        // thiscall(table, node), which marks it and its children for update.
        const uintptr_t kTouched = 0x007DEEF0;
        const uintptr_t kTouchedRest = 0x007DEEF5;
        BYTE* const* const kNodes = (BYTE* const*)0x00AD6574;
        const size_t kNodeSize = 0xA0, kLocalPos = 0x80, kLocalQuat = 0x90;

        struct Link { int parent, next, child; };

        BYTE* node(int i) { return *(BYTE**)(*kNodes + 4) + i * kNodeSize; }
        const Link& link(int i) { return (*(const Link**)(*kNodes + 0x10))[i]; }
        int node_count() { return *(const int*)(*kNodes + 8); }

        // A node we move: what the game last wanted, and what we wrote.
        struct Slot
        {
            int index = -1;
            bool written = false;
            float pos[3], quat[4];
            float our_pos[3], our_quat[4];

            void read()
            {
                const BYTE* n = node(index);
                if (!written || memcmp(n + kLocalPos, our_pos, 12) != 0)
                    memcpy(pos, n + kLocalPos, 12);
                if (!written || memcmp(n + kLocalQuat, our_quat, 16) != 0)
                    memcpy(quat, n + kLocalQuat, 16);
            }
            void write()
            {
                BYTE* n = node(index);
                memcpy(n + kLocalPos, our_pos, 12);
                memcpy(n + kLocalQuat, our_quat, 16);
                written = true;
            }
            void put_back()
            {
                if (written)
                {
                    read();
                    memcpy(node(index) + kLocalPos, pos, 12);
                    memcpy(node(index) + kLocalQuat, quat, 16);
                }
                written = false;
            }
        };

        Slot g_head, g_gauge, g_model;
        int g_body = -1;
        volatile int g_watch = -1;      // the head node, for the hook
        bool g_on = false;
        bool g_have_pose = false;
        Mat g_hand, g_look;             // tracking space, this frame's
        Mat g_held;                     // the hand as the gun's model has it
        bool g_apart = false;           // which is not g_hand
        Mat g_gun;                      // the head node in the world, as placed
        bool g_placed = false;
        float g_aim = 10.0f;            // metres from the barrel to the target
        float g_heading = 0.0f;         // where tracking space faces, radians
        float g_yaw_written = 0.0f;
        bool g_have_heading = false;

        float wrap(float a)
        {
            while (a > 3.14159265f)
                a -= 6.2831853f;
            while (a < -3.14159265f)
                a += 6.2831853f;
            return a;
        }

        // Node axes are x right, y forward, z up; a matrix row is where that
        // axis goes. The engine's quaternion (w first) is the inverse turn.
        void from_quat(const float* q, Mat m)
        {
            const float w = q[0], x = -q[1], y = -q[2], z = -q[3];
            const Mat r = {
                { 1 - 2 * (y * y + z * z), 2 * (x * y + w * z), 2 * (x * z - w * y), 0 },
                { 2 * (x * y - w * z), 1 - 2 * (x * x + z * z), 2 * (y * z + w * x), 0 },
                { 2 * (x * z + w * y), 2 * (y * z - w * x), 1 - 2 * (x * x + y * y), 0 },
                { 0, 0, 0, 1 } };
            memcpy(m, r, sizeof(r));
        }

        void to_quat(const Mat m, float* q)
        {
            float w, x, y, z;
            const float t = m[0][0] + m[1][1] + m[2][2];
            if (t > 0)
            {
                const float s = 2.0f * sqrtf(t + 1.0f);
                w = 0.25f * s;
                x = (m[1][2] - m[2][1]) / s;
                y = (m[2][0] - m[0][2]) / s;
                z = (m[0][1] - m[1][0]) / s;
            }
            else if (m[0][0] > m[1][1] && m[0][0] > m[2][2])
            {
                const float s = 2.0f * sqrtf(1.0f + m[0][0] - m[1][1] - m[2][2]);
                w = (m[1][2] - m[2][1]) / s;
                x = 0.25f * s;
                y = (m[0][1] + m[1][0]) / s;
                z = (m[2][0] + m[0][2]) / s;
            }
            else if (m[1][1] > m[2][2])
            {
                const float s = 2.0f * sqrtf(1.0f + m[1][1] - m[0][0] - m[2][2]);
                w = (m[2][0] - m[0][2]) / s;
                x = (m[0][1] + m[1][0]) / s;
                y = 0.25f * s;
                z = (m[1][2] + m[2][1]) / s;
            }
            else
            {
                const float s = 2.0f * sqrtf(1.0f + m[2][2] - m[0][0] - m[1][1]);
                w = (m[0][1] - m[1][0]) / s;
                x = (m[2][0] + m[0][2]) / s;
                y = (m[1][2] + m[2][1]) / s;
                z = 0.25f * s;
            }
            q[0] = w;
            q[1] = -x;
            q[2] = -y;
            q[3] = -z;
        }

        void local(const float* pos, const float* quat, Mat m)
        {
            from_quat(quat, m);
            memcpy(m[3], pos, 12);
        }

        // Camera axes (right, up, back) to node axes (right, forward, up).
        void to_node_axes(Mat m)
        {
            for (int j = 0; j < 3; ++j)
            {
                const float up = m[1][j];
                m[1][j] = -m[2][j];
                m[2][j] = up;
            }
        }

        // The headset's frame in the world: level, at the player's eyes.
        void make_base(Mat base)
        {
            const float s = sinf(g_heading), c = cosf(g_heading);
            const float* b = (const float*)(node(g_body) + kLocalPos);
            const Mat m = { { c, s, 0, 0 }, { 0, 0, 1, 0 }, { s, -c, 0, 0 },
                            { b[0], b[1], b[2] + g_head.pos[2], 1 } };
            memcpy(base, m, sizeof(m));
        }

        // Where the head node goes for a hand.
        void at_hand(const Mat hand, const Mat base, Mat gun)
        {
            mul(hand, base, gun);
            to_node_axes(gun);
            const float hold[3] = { config().gun_x, config().gun_y, config().gun_z };
            for (int j = 0; j < 3; ++j)
                for (int i = 0; i < 3; ++i)
                    gun[3][j] -= hold[i] * gun[i][j];
        }

        // Puts the head node at the hand and the gauge back by the head.
        void place()
        {
            g_head.read();
            Mat base, body, gun, inv;
            make_base(base);
            at_hand(g_hand, base, gun);
            memcpy(g_gun, gun, sizeof(gun));
            g_placed = true;
            const BYTE* b = node(g_body);
            local((const float*)(b + kLocalPos), (const float*)(b + kLocalQuat), body);
            rigid_inverse(body, inv);
            Mat m;
            mul(gun, inv, m);
            memcpy(g_head.our_pos, m[3], 12);
            to_quat(m, g_head.our_quat);
            g_head.write();

            // Shots leave along the head node; the model stays in the hand.
            if (g_model.index >= 0 && g_apart)
            {
                Mat held, want;
                g_model.read();
                at_hand(g_held, base, held);
                local(g_model.pos, g_model.quat, m);
                mul(m, held, want);
                rigid_inverse(gun, inv);
                mul(want, inv, m);
                memcpy(g_model.our_pos, m[3], 12);
                to_quat(m, g_model.our_quat);
                g_model.write();
            }
            else if (g_model.index >= 0)
                g_model.put_back();

            if (g_gauge.index < 0)
                return;
            g_gauge.read();
            // By the head: its place and heading, but always upright.
            Mat look, want;
            mul(g_look, base, look);
            float x = -look[2][0], y = -look[2][1];
            const float n = sqrtf(x * x + y * y);
            if (n < 0.05f)
            {
                g_gauge.write();    // straight up or down: stay as it was
                return;
            }
            x /= n;
            y /= n;
            const Mat upright = { { y, -x, 0, 0 }, { x, y, 0, 0 }, { 0, 0, 1, 0 },
                                  { look[3][0], look[3][1], look[3][2], 1 } };
            local(g_gauge.pos, g_gauge.quat, m);
            // A gun in the left hand would cover it: mirrored to the right.
            if (config().left_handed)
                for (int i = 0; i < 4; ++i)
                    for (int j = 0; j < 3; ++j)
                        if ((i == 0) != (j == 0))
                            m[i][j] = -m[i][j];
            mul(m, upright, want);
            rigid_inverse(gun, inv);
            mul(want, inv, m);
            memcpy(g_gauge.our_pos, m[3], 12);
            to_quat(m, g_gauge.our_quat);
            g_gauge.write();
        }

        void __cdecl touched()
        {
            if (g_on && g_have_pose)
                place();
        }

        // Runs before the original's first five bytes, which it repeats. The
        // engine's callers may count on the SSE registers surviving.
        __declspec(naked) void touched_hook()
        {
            __asm
            {
                mov eax, [esp + 4]
                cmp eax, g_watch
                jne skip
                pushad
                sub esp, 128
                movups [esp], xmm0
                movups [esp + 16], xmm1
                movups [esp + 32], xmm2
                movups [esp + 48], xmm3
                movups [esp + 64], xmm4
                movups [esp + 80], xmm5
                movups [esp + 96], xmm6
                movups [esp + 112], xmm7
                call touched
                movups xmm0, [esp]
                movups xmm1, [esp + 16]
                movups xmm2, [esp + 32]
                movups xmm3, [esp + 48]
                movups xmm4, [esp + 64]
                movups xmm5, [esp + 80]
                movups xmm6, [esp + 96]
                movups xmm7, [esp + 112]
                add esp, 128
                popad
                mov eax, [esp + 4]
            skip:
                push ebp
                push kTouchedRest
                ret
            }
        }

        void touch(int i)
        {
            ((void(__fastcall*)(void*, void*, int))kTouched)(*kNodes, nullptr, i);
        }

        void take_pose()
        {
            if (g_have_pose)
                return;
            const VrView v = vr_view();
            const int hand = config().left_handed ? 0 : 1;
            if (!v.valid || !v.hand_valid[hand])
                return;
            memcpy(g_held, v.hand[hand], sizeof(Mat));
            shot_pose(g_held, g_hand);
            g_apart = config().crosshair_free;
            memcpy(g_look, v.head, sizeof(Mat));
            g_have_pose = true;
        }

        volatile DWORD g_snapped = 0;

        void turn_by_stick()
        {
            const float x = vr_turn_stick();
            static bool armed = true;
            if (config().snap_turn > 0)
            {
                if (fabsf(x) < 0.4f)
                    armed = true;
                else if (armed && fabsf(x) > 0.7f)
                {
                    armed = false;
                    g_snapped = GetTickCount() | 1;
                    g_heading -= (x > 0 ? 1.0f : -1.0f) * config().snap_turn *
                                 0.0174533f;
                }
            }
            else if (fabsf(x) > 0.15f)
            {
                const float t = (fabsf(x) - 0.15f) / 0.85f * (x > 0 ? 1.0f : -1.0f);
                g_heading -= t * config().turn_speed * 0.0174533f * *kFrameTime;
            }
        }

        int __fastcall move(BYTE* self, void*, BYTE* player)
        {
            auto original = (int(__fastcall*)(BYTE*, void*, BYTE*))kMove;
            float& yaw = *(float*)(self + kYaw);
            float& pitch = *(float*)(self + kPitch);
            take_pose();
            if (!g_on || !g_have_pose || !camera_in_game())
            {
                g_have_heading = false;
                return original(self, nullptr, player);
            }
            float* turn = (float*)(player + kTurn);
            float* step = (float*)(player + kStep);
            // Turns the game makes itself turn the room.
            if (!g_have_heading)
                g_heading = yaw;
            else
                g_heading += wrap(yaw - g_yaw_written);
            g_have_heading = true;
            // The game's own turn input (mouse, pad aim help) is left out: the
            // hand aims.
            turn_by_stick();
            g_heading = wrap(g_heading);

            Mat base, gun;
            make_base(base);
            mul(g_hand, base, gun);
            const float fx = -gun[2][0], fy = -gun[2][1], fz = -gun[2][2];
            if (fx * fx + fy * fy > 0.0004f)
                yaw = atan2f(-fx, fy);
            pitch = asinf(fmaxf(-1.0f, fminf(1.0f, fz)));
            const float keep_turn[2] = { turn[0], turn[1] };
            const float keep_step[2] = { step[0], step[2] };
            turn[0] = turn[1] = 0.0f;

            // The stick is meant from the head, the engine takes it from the
            // gun's yaw.
            float ahead = g_heading;
            if (config().move_from_head)
            {
                Mat look;
                mul(g_look, base, look);
                const float lx = -look[2][0], ly = -look[2][1];
                if (lx * lx + ly * ly > 0.0025f)
                    ahead = atan2f(-lx, ly);
            }
            const float d = ahead - yaw, c = cosf(d), s = sinf(d);
            const float right = step[0], front = -step[2];
            step[0] = right * c - front * s;
            step[2] = -(right * s + front * c);
            const int r = original(self, nullptr, player);
            turn[0] = keep_turn[0];
            turn[1] = keep_turn[1];
            step[0] = keep_step[0];
            step[2] = keep_step[1];
            g_yaw_written = yaw;
            touch(g_head.index);
            return r;
        }

        // The gauge hangs at the lower left of the view.
        bool is_gauge(int i)
        {
            const float* p = (const float*)(node(i) + kLocalPos);
            return p[0] > -0.6f && p[0] < -0.1f && p[1] > 0.15f && p[1] < 0.7f &&
                   p[2] > -0.6f && p[2] < -0.1f;
        }

        // The gun hangs at the right, below the eye; the rest has no offset.
        bool is_model(int i)
        {
            const float* p = (const float*)(node(i) + kLocalPos);
            return p[0] > 0.1f && p[0] < 0.5f && p[1] > -0.4f && p[1] < 0.6f &&
                   p[2] > -0.9f && p[2] < -0.15f;
        }

        void let_go(const char* why)
        {
            if (g_on)
                log("hands: off, %s", why);
            g_on = g_placed = false;
            if (g_watch >= 0 && g_watch < node_count())
            {
                // Only while they are still the nodes we wrote to.
                const int head = g_watch;
                g_watch = -1;
                const bool same = memcmp(node(head) + kLocalPos, g_head.our_pos, 12) == 0;
                if (g_gauge.index >= 0 && g_gauge.index < node_count() &&
                    link(g_gauge.index).parent == head)
                    g_gauge.put_back();
                if (g_model.index >= 0 && g_model.index < node_count() &&
                    link(g_model.index).parent == head)
                    g_model.put_back();
                if (same)
                    g_head.put_back();
                touch(head);
            }
            g_watch = -1;
            g_head = Slot();
            g_gauge = Slot();
            g_model = Slot();
            g_body = -1;
        }
    }

    bool hands_frame(const unsigned char* camera, Mat base)
    {
        if (!config().controls)
            return false;
        const VrView v = vr_view();
        const int hand = config().left_handed ? 0 : 1;
        if (!v.valid || !v.hand_valid[hand])
        {
            let_go("controller not tracked");
            return false;
        }
        const int count = node_count();
        auto up = [count](int i) {
            const int p = i >= 0 && i < count ? link(i).parent : -1;
            return p < count ? p : -1;
        };
        const int shake = up(*(const int*)(camera + 0x1C));
        const int head = up(shake), body = up(head);
        if (body < 0 || up(body) >= 0)
        {
            let_go("not the player's own view");
            return false;
        }
        if (head != g_head.index || body != g_body)
        {
            let_go("another player");
            const float* p = (const float*)(node(head) + kLocalPos);
            if (fabsf(p[0]) > 0.1f || fabsf(p[1]) > 0.1f || p[2] < 0.2f || p[2] > 2.5f)
                return false;
            g_head.index = head;
            g_body = body;
            g_head.read();
            const float* q = (const float*)(node(body) + kLocalQuat);
            log("hands: on, head node %d at %.2f, body node %d, body turn %.3f %.3f, "
                "head turn %.3f %.3f", head, p[2], body, q[0], q[3],
                g_head.quat[0], g_head.quat[1]);
            g_have_heading = false;
            g_on = true;
            g_watch = head;
            // From the next step on: there is no heading yet.
            return false;
        }
        if (g_gauge.index >= 0 && up(g_gauge.index) != head)
            g_gauge = Slot();
        if (g_gauge.index < 0)
            for (int i = link(head).child, n = 0; i >= 0 && i < count && n < 64;
                 i = link(i).next, ++n)
                if (is_gauge(i))
                {
                    g_gauge.index = i;
                    log("hands: gauge node %d", i);
                    break;
                }
        if (g_model.index >= 0 && up(g_model.index) != head)
            g_model = Slot();
        if (g_model.index < 0)
            for (int i = link(head).child, n = 0; i >= 0 && i < count && n < 64;
                 i = link(i).next, ++n)
                if (is_model(i))
                {
                    g_model.index = i;
                    log("hands: gun node %d", i);
                    break;
                }
        if (!g_have_heading)
            return false;
        make_base(base);
        return true;
    }

    void hands_before_camera()
    {
        if (!g_on || g_watch < 0 || g_watch >= node_count())
            return;
        take_pose();
        touch(g_watch);
    }

    void hands_next() { g_have_pose = false; }

    unsigned long hands_snapped() { return g_snapped; }

    namespace
    {
        // The scripts' ray casts, cdecl: Trace(result, from, to, flags, who),
        // TraceMulti and TraceMultiSorted(from, to, flags, who). The weapons
        // start theirs at the body's eye point; ours start at the barrel.
        const uintptr_t kTraces[3] = { 0x00477580, 0x00477840, 0x00477B10 };
        const uintptr_t kRest0 = 0x00477586, kRest1 = 0x00477846,
                        kRest2 = 0x00477B16;
        const unsigned kShotKind = 0x205E;  // low half of the flags of a shot
        // The upper half is the player's own collision group.
        unsigned g_shot_flags = 0x5405205E;
        // Ahead of the grip, on the barrel; from the game's eye.
        const float kBarrel[3] = { 0.23f, kBarrelStart, -0.14f };

        void barrel(float* out)
        {
            for (int j = 0; j < 3; ++j)
                out[j] = g_gun[3][j] + kBarrel[0] * g_gun[0][j] +
                         kBarrel[1] * g_gun[1][j] + kBarrel[2] * g_gun[2][j];
        }

        // v: from, to, flags.
        void __cdecl shot(float* v)
        {
            const unsigned flags = *(const unsigned*)&v[6];
            const bool ours = [&] {
                if (!g_on || !g_placed || (flags & 0xFFFF) != kShotKind)
                    return false;
                const float* b = (const float*)(node(g_body) + kLocalPos);
                const float up = v[2] - b[2];
                return fabsf(v[0] - b[0]) < 0.1f && fabsf(v[1] - b[1]) < 0.1f &&
                       up > 0.2f && up < 2.2f;
            }();
            const float before[3] = { v[0], v[1], v[2] };
            if (ours)
            {
                g_shot_flags = flags;
                float start[3];
                barrel(start);
                for (int i = 0; i < 3; ++i)
                {
                    v[i + 3] += start[i] - v[i];
                    v[i] = start[i];
                }
            }
            static int left = config().log_traces ? 100 : 0;
            if (left > 0 && ours)
            {
                --left;
                const float d[3] = { v[3] - v[0], v[4] - v[1], v[5] - v[2] };
                const float n = sqrtf(d[0] * d[0] + d[1] * d[1] + d[2] * d[2]);
                log("shot: from %.2f %.2f %.2f moved to %.2f %.2f %.2f, off the "
                    "barrel %.2f deg, length %.0f, flags %08X, crosshair at %.2f m",
                    before[0], before[1], before[2], v[0], v[1], v[2],
                    acosf(fminf(1.0f, (d[0] * g_gun[1][0] + d[1] * g_gun[1][1] +
                        d[2] * g_gun[1][2]) / n)) * 57.29578f, n, flags, g_aim);
            }
        }

#define TRACE_HOOK(name, first, rest)       \
        __declspec(naked) void name()       \
        {                                   \
            __asm pushad                    \
            __asm lea eax, [esp + first]    \
            __asm push eax                  \
            __asm call shot                 \
            __asm add esp, 4                \
            __asm popad                     \
            __asm push ebp                  \
            __asm mov ebp, esp              \
            __asm and esp, 0xFFFFFFF8       \
            __asm push rest                 \
            __asm ret                       \
        }
        TRACE_HOOK(trace_hook, 40, kRest0)
        TRACE_HOOK(multi_hook, 36, kRest1)
        TRACE_HOOK(sorted_hook, 36, kRest2)
#undef TRACE_HOOK

        bool hook_traces()
        {
            static const BYTE start[] = { 0x55, 0x8B, 0xEC, 0x83, 0xE4, 0xF8 };
            void (*const hooks[3])() = { trace_hook, multi_hook, sorted_hook };
            for (uintptr_t f : kTraces)
                if (memcmp((void*)f, start, sizeof(start)) != 0)
                    return false;
            for (int i = 0; i < 3; ++i)
            {
                DWORD old = 0;
                if (!VirtualProtect((void*)kTraces[i], 6, PAGE_EXECUTE_READWRITE, &old))
                    return false;
                BYTE jump[6] = { 0xE9, 0, 0, 0, 0, 0x90 };
                const INT32 rel = (INT32)((uintptr_t)hooks[i] - (kTraces[i] + 5));
                memcpy(jump + 1, &rel, 4);
                memcpy((void*)kTraces[i], jump, 6);
                VirtualProtect((void*)kTraces[i], 6, old, &old);
                FlushInstructionCache(GetCurrentProcess(), (void*)kTraces[i], 6);
            }
            return true;
        }

        // hkpWorld::castRay, as 0x89C360 calls it.
        struct alignas(16) RayIn
        {
            float from[4], to[4];
            BYTE use_filter, pad[3];
            unsigned filter;
            void* user;
            int pad2;
        };
        struct alignas(16) RayOut
        {
            float normal[4];
            float fraction;
            int key[11];
            void* body;
            int pad[15];
        };
        BYTE* const* const kScene = (BYTE* const*)0x00AD6578;

        // Metres along the barrel to what a shot would hit.
        float reach(const float* start)
        {
            const float far_away = 150.0f;
            void* world = *kScene ? *(void**)(*kScene + 0x10) : nullptr;
            if (!world)
                return 10.0f;
            RayIn in{};
            RayOut out{};
            for (int i = 0; i < 3; ++i)
            {
                in.from[i] = start[i];
                in.to[i] = start[i] + g_gun[1][i] * far_away;
            }
            in.use_filter = 1;
            in.filter = g_shot_flags | 0x10000;
            out.fraction = 1.0f;
            out.key[0] = out.key[3] = -1;
            ((void(__fastcall*)(void*, void*, RayIn*, RayOut*))0x005CDFB0)(
                world, nullptr, &in, &out);
            return out.fraction * far_away;
        }
    }

    void barrel_point(const Mat hand, float ahead, float above, float out[3])
    {
        const Config& c = config();
        for (int j = 0; j < 3; ++j)
            out[j] = hand[3][j] + (kBarrel[0] - c.gun_x) * hand[0][j] +
                     (kBarrel[2] + above - c.gun_z) * hand[1][j] -
                     (ahead - c.gun_y) * hand[2][j];
    }

    void shot_pose(const Mat hand, Mat out)
    {
        const Config& c = config();
        memcpy(out, hand, sizeof(Mat));
        if (!c.crosshair_free)
            return;
        float was[3], is[3];
        barrel_point(hand, kBarrelStart, 0, was);
        vr_aim_turn(hand, c.crosshair_pitch, c.crosshair_yaw, out);
        barrel_point(out, kBarrelStart, 0, is);
        for (int j = 0; j < 3; ++j)
            out[3][j] += was[j] - is[j];
    }

    bool hands_aim(float point[3])
    {
        if (!g_on || !g_placed)
            return false;
        float start[3];
        barrel(start);
        g_aim = fmaxf(reach(start), 0.3f);
        for (int i = 0; i < 3; ++i)
            point[i] = start[i] + g_gun[1][i] * g_aim;
        return true;
    }

    bool hands_install()
    {
        if (!hook_traces())
            log("hands: shots keep starting at the eye");
        static const BYTE start[] = { 0x8B, 0x44, 0x24, 0x04, 0x55, 0x56, 0x57 };
        if (*(uintptr_t*)kMoveSlot != kMove ||
            memcmp((void*)kTouched, start, sizeof(start)) != 0)
        {
            log("hands: not the expected code, hook refused");
            return false;
        }
        DWORD old = 0;
        if (!VirtualProtect((void*)kMoveSlot, 4, PAGE_READWRITE, &old))
            return false;
        *(uintptr_t*)kMoveSlot = (uintptr_t)&move;
        VirtualProtect((void*)kMoveSlot, 4, old, &old);
        BYTE jump[5] = { 0xE9 };
        const INT32 rel = (INT32)((uintptr_t)&touched_hook - (kTouched + 5));
        memcpy(jump + 1, &rel, 4);
        if (!VirtualProtect((void*)kTouched, 5, PAGE_EXECUTE_READWRITE, &old))
            return false;
        memcpy((void*)kTouched, jump, 5);
        VirtualProtect((void*)kTouched, 5, old, &old);
        FlushInstructionCache(GetCurrentProcess(), (void*)kTouched, 5);
        log("hands: hooked");
        return true;
    }
}
