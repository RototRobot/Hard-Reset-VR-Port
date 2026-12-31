#include "hands.h"
#include "gamepad.h"
#include "placing.h"
#include "room_walk.h"
#include "smooth_walk.h"
#include "camera.h"
#include "third_person.h"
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
        // Ahead of the grip, on the barrel; from the game's eye.
        const float kBarrel[3] = { 0.23f, kBarrelStart, -0.14f };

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
        const BYTE* const* const kPhysics = (const BYTE* const*)0x00AD6578;
        volatile int g_watch = -1;      // the head node, for the hook
        bool g_on = false;
        bool g_have_pose = false;
        Mat g_hand, g_look;             // tracking space, this frame's
        Mat g_palm[2];                  // both hands, left and right
        bool g_palm_ok[2] = {};
        Mat g_held;                     // the hand as the gun's model has it
        bool g_apart = false;           // which is not g_hand
        Mat g_shown;                    // the gun's model's, the same unless apart
        Mat g_gun;                      // the head node in the world, as placed
        float g_grip[3] = {};           // where the hand holds the gun
        bool g_placed = false;
        float g_aim = 10.0f;            // metres from the barrel to the target
        float g_heading = 0.0f;         // where tracking space faces, radians
        float g_yaw_written = 0.0f;
        bool g_have_heading = false;

        // Seen from outside: the gun is where the game has it, before the
        // character's eyes, and those are turned to aim at g_target.
        bool g_third = false;
        Mat g_seat;                     // the room's place then
        float g_eyes[3], g_target[3];
        float g_stand = 0;              // the eyes' height when not ducking
        float g_velocity[2] = {};       // the body's, metres a second
        bool g_in_air = false;
        float g_feet[3];
        // The game takes its camera off a player who dies.
        bool g_dying = false, g_dead = false;
        DWORD g_dying_at = 0;

        float gun_scale() { return g_third ? 1.0f : config().weapon_size(); }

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

        Slot g_walk;                    // the body, see smooth_walk.h
        float g_behind[2] = {};         // room_steps() as shown, less as it is

        const float* own_place();       // the physics', null: not walking
        bool on_moving_ground(const float* at);
        void touch(int i);

        // Puts the body where it is between two steps of the physics. All that
        // goes by its node comes along; the physics keeps its own.
        void walk_body()
        {
            const float* const own = config().smooth_walk ? own_place() : nullptr;
            g_walk.index = g_body;
            g_walk.read();
            bool same = own != nullptr;
            for (int i = 0; i < 3 && same; ++i)
                same = fabsf(own[i] - g_walk.pos[i]) < 0.002f;
            if (!same)
            {
                smooth_walk_stop();
                if (g_walk.written)
                {
                    g_walk.put_back();
                    touch(g_body);
                }
                return;
            }
            const BYTE* const w = *kPhysics;
            // Its frame counter goes on only after the step; what is left and
            // what the frame took are never both the same twice.
            // The count at +68 is 1 for two steps as well; their time is right.
            const float length = *(const float*)(w + 0x6C);
            int steps = length > 0 ? int(*(const float*)(w + 0x74) / length + 0.5f) : 0;
            if (*(const int*)(w + 0x68) > steps)
                steps = 1;      // slow motion shortens that time
            const StepClock clock = { *(const float*)(w + 0x64), length, steps,
                                      (unsigned long long)*(const unsigned*)(w + 0x7C) << 32 |
                                          *(const unsigned*)(w + 0x64) };
            static bool carried = false;
            if (clock.steps > 0)
                carried = on_moving_ground(own);
            float is[5], at[5];
            memcpy(is, g_walk.pos, 12);
            room_steps(is + 3);
            smooth_walk(is, clock, carried, at);
            for (int j = 0; j < 2; ++j)
                g_behind[j] = at[3 + j] - is[3 + j];
            if (memcmp(at, node(g_body) + kLocalPos, 12) == 0)
                return;
            memcpy(g_walk.our_pos, at, 12);
            memcpy(g_walk.our_quat, g_walk.quat, sizeof(g_walk.quat));
            g_walk.write();
            touch(g_body);
        }

        // The headset's frame in the world: level, at the player's eyes.
        void make_base(Mat base)
        {
            const float s = sinf(g_heading), c = cosf(g_heading);
            const float* b = (const float*)(node(g_body) + kLocalPos);
            // So many real metres above the ground whatever the world's scale.
            const float eyes = (g_head.pos[2] + config().player_height) *
                               config().world_scale;
            const Mat m = { { c, s, 0, 0 }, { 0, 0, 1, 0 }, { s, -c, 0, 0 },
                            { b[0], b[1], b[2] + eyes, 1 } };
            memcpy(base, m, sizeof(m));
            // The room is where it was when the body walks after the head.
            if (room_active())
            {
                float walked[2];
                const bool ours = g_walk.written && memcmp(b, g_walk.our_pos, 12) == 0;
                room_walked(ours ? g_walk.pos : b, walked);
                for (int j = 0; ours && j < 2; ++j)
                    walked[j] += g_behind[j];
                base[3][0] -= walked[0];
                base[3][1] -= walked[1];
            }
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

        // The character's gun, from its eyes to the target. Its barrel is
        // beside them: what is near is aimed at from there.
        void at_eyes(Mat gun)
        {
            const float mirror = config().left_handed ? -2 * kBarrel[0] : 0.0f;
            float d[3];
            for (int j = 0; j < 3; ++j)
                d[j] = g_target[j] - g_eyes[j];
            for (int turn = 0; turn < 3; ++turn)
            {
                const float n = sqrtf(d[0] * d[0] + d[1] * d[1] + d[2] * d[2]);
                const float flat = sqrtf(d[0] * d[0] + d[1] * d[1]);
                Mat m = { { 1, 0, 0, 0 }, { 0, 1, 0, 0 }, { 0, 0, 1, 0 }, { 0, 0, 0, 1 } };
                if (n > 0.01f && flat > 0.02f * n)
                {
                    const float x = d[0] / flat, y = d[1] / flat, c = flat / n, s = d[2] / n;
                    const Mat r = { { y, -x, 0, 0 }, { x * c, y * c, s, 0 },
                                    { -x * s, -y * s, c, 0 }, { 0, 0, 0, 1 } };
                    memcpy(m, r, sizeof(m));
                }
                else if (turn)
                    return;
                float start[3];
                for (int j = 0; j < 3; ++j)
                {
                    m[3][j] = g_eyes[j] + mirror * m[0][j];
                    start[j] = m[3][j] + kBarrel[0] * m[0][j] + kBarrel[2] * m[2][j];
                    d[j] = g_target[j] - start[j];
                }
                memcpy(gun, m, sizeof(m));
                if (d[0] * d[0] + d[1] * d[1] + d[2] * d[2] < 1.5f * 1.5f)
                    return;
            }
        }

        // Puts the head node at the hand and the gauge back by the head.
        void place()
        {
            walk_body();
            g_head.read();
            Mat base, body, gun, inv;
            if (g_third)
            {
                memcpy(base, g_seat, sizeof(base));
                at_eyes(gun);
                memcpy(g_shown, gun, sizeof(gun));
                const float hold[3] = { config().gun_x, config().gun_y, config().gun_z };
                for (int j = 0; j < 3; ++j)
                {
                    g_grip[j] = gun[3][j];
                    for (int i = 0; i < 3; ++i)
                        g_grip[j] += hold[i] * gun[i][j];
                }
            }
            else
            {
                make_base(base);
                at_hand(g_hand, base, gun);
                at_hand(g_held, base, g_shown);
                for (int j = 0; j < 3; ++j)
                    g_grip[j] = base[3][j] + g_held[3][0] * base[0][j] +
                                g_held[3][1] * base[1][j] + g_held[3][2] * base[2][j];
            }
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
            Mat want;
            from_quat(g_gauge.quat, m);
            if (config().dial_place && !g_third && dial_on_wrist(g_palm, g_palm_ok, g_look, g_gauge.pos,
                                                     m, base, want))
            {
                rigid_inverse(gun, inv);
                mul(want, inv, m);
                memcpy(g_gauge.our_pos, m[3], 12);
                to_quat(m, g_gauge.our_quat);
                g_gauge.write();
                return;
            }
            // By the head: its place and heading, but always upright.
            Mat look;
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
            m[3][0] += config().dial_right;
            m[3][1] += config().dial_ahead;
            m[3][2] += config().dial_up;
            if (g_third)
            {
                // Beside the character, not on its back.
                const bool right = config().shoulder_side > 0 != config().left_handed;
                const float side = third_person() == Shoulder && right ? 1.0f : -1.0f;
                m[3][0] = side * (fabsf(m[3][0]) + 0.1f);
                for (int j = 0; j < 3; ++j)
                    m[3][j] *= third_scale();
            }
            else
                for (int j = 0; j < 3; ++j)
                    m[3][j] *= config().world_scale;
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

        // Works out where a node is in the world, thiscall(table, node), when
        // it is marked; those below it go by the result. The dial and the gun
        // get their sizes there: node +0 is node to world, +40 the way back.
        const uintptr_t kWorked = 0x007DF7F0, kWorkedRest = 0x007DF7F6;
        volatile int g_sized = -1, g_scaled = -1;   // the dial, the gun

        __declspec(naked) void worked_original()
        {
            __asm
            {
                push ebp
                mov ebp, esp
                and esp, 0xFFFFFFF0
                push kWorkedRest
                ret
            }
        }

        void __fastcall sized(BYTE* table, void*, int i)
        {
            const DWORD marks = (*(const DWORD**)(table + 0x1C))[i >> 5];
            ((void(__fastcall*)(BYTE*, void*, int))&worked_original)(table, nullptr, i);
            if (!(marks >> (i & 31) & 1))
                return;
            const bool gun = i == g_scaled;
            const float s = gun ? gun_scale()
                : g_third ? config().dial_size * third_scale()
                : (config().dial_place ? config().wrist_size : config().dial_size) *
                  config().world_scale;
            float* const to = (float*)node(i);
            float* const back = to + 16;
            for (int r = 0; r < 3; ++r)
                for (int j = 0; j < 3; ++j)
                    to[r * 4 + j] *= s;
            // The gun about the hand, the dial about its own middle.
            for (int j = 0; gun && j < 3; ++j)
            {
                const float by = (1 - s) * (g_grip[j] - to[12 + j]);
                to[12 + j] += by;
                for (int k = 0; k < 3; ++k)
                    back[12 + k] -= by * back[j * 4 + k];
            }
            for (int r = 0; r < 4; ++r)
                for (int j = 0; j < 3; ++j)
                    back[r * 4 + j] /= s;
        }

        __declspec(naked) void worked_hook()
        {
            __asm
            {
                mov eax, [esp + 4]
                cmp eax, g_sized
                je ours
                cmp eax, g_scaled
                jne plain
            ours:
                jmp sized
            plain:
                jmp worked_original
            }
        }

        void touch(int i)
        {
            ((void(__fastcall*)(void*, void*, int))kTouched)(*kNodes, nullptr, i);
        }

        // The engine works out where all the marked nodes are just before the
        // camera comes, and draws from that. What is moved later would be
        // drawn where it was a frame ago: this does the same once more.
        // Table: +1C marks, +2C what hangs on each node, +44 and +48 the list
        // of those that have moved, which the engine may be going through now.
        void work_out_now(const BYTE* camera)
        {
            BYTE* const table = *kNodes;
            const DWORD* const marks = *(const DWORD**)(table + 0x1C);
            DWORD& moved = *(DWORD*)(table + 0x48);
            const DWORD before = moved;
            for (int i = 0, count = node_count(); i < count; ++i)
            {
                if (!(i & 31) && !marks[i >> 5])
                {
                    i += 31;
                    continue;
                }
                if (marks[i >> 5] >> (i & 31) & 1)
                    ((void(__fastcall*)(BYTE*, void*, int))kWorked)(table, nullptr, i);
            }
            for (DWORD k = before; k < moved; ++k)
            {
                BYTE* const thing = (*(BYTE***)(table + 0x2C))[(*(int**)(table + 0x44))[k]];
                if (thing && thing != camera)
                    ((void(__fastcall*)(BYTE*, void*))(*(void***)thing)[0x64 / 4])(thing, nullptr);
            }
            moved = before;
        }

        void take_pose()
        {
            if (g_have_pose)
                return;
            const VrView v = vr_view();
            const int hand = config().left_handed ? 0 : 1;
            // From outside the head can point as well.
            if (!v.valid || (!v.hand_valid[hand] && !g_third))
                return;
            memcpy(g_held, v.hand_valid[hand] ? v.hand[hand] : v.head, sizeof(Mat));
            shot_pose(g_held, g_hand);
            g_apart = shots_apart() && !g_third;
            memcpy(g_look, v.head, sizeof(Mat));
            if (g_third)
                for (int j = 0; j < 3; ++j)
                {
                    g_held[3][j] *= third_scale();
                    g_look[3][j] *= third_scale();
                }
            memcpy(g_palm, v.palm, sizeof(g_palm));
            memcpy(g_palm_ok, v.hand_valid, sizeof(g_palm_ok));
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
            if (config().room_walk && !g_third)
                room_frame(g_look, g_heading, vr_recentres());
            else if (room_stop())
                vr_step_in();

            Mat base, gun;
            make_base(base);
            mul(g_hand, base, gun);
            const float fx = -gun[2][0], fy = -gun[2][1], fz = -gun[2][2];
            if (g_third)
            {
                // As the gun points, which is where the shots go.
                const float x = g_target[0] - g_eyes[0], y = g_target[1] - g_eyes[1];
                const float n = sqrtf(x * x + y * y);
                const float* const way = g_gun[1];
                // The nearer to its feet, the less it turns: what is right
                // below is in no direction.
                const float near_ = fmaxf(0.0f, fminf(1.0f, (n - 0.25f) / 0.75f));
                if (near_ > 0 && g_placed && way[0] * way[0] + way[1] * way[1] > 0.0004f)
                    yaw = wrap(yaw + wrap(atan2f(-way[0], way[1]) - yaw) *
                                     (1 - expf(-*kFrameTime * near_ / 0.04f)));
                if (g_placed)
                    pitch = asinf(fmaxf(-0.99f, fminf(0.99f, way[2])));
            }
            else
            {
                if (fx * fx + fy * fy > 0.0004f)
                    yaw = atan2f(-fx, fy);
                pitch = asinf(fmaxf(-1.0f, fminf(1.0f, fz)));
            }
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
                if (same && g_walk.written && g_body == link(head).parent)
                {
                    g_walk.put_back();
                    touch(g_body);
                }
                touch(head);
            }
            g_watch = g_sized = g_scaled = -1;
            if (room_stop())
                vr_step_in();
            g_head = Slot();
            g_gauge = Slot();
            g_model = Slot();
            g_walk = Slot();
            smooth_walk_stop();
            g_body = -1;
        }
    }

    namespace
    {
        // Seen from outside: the camera is no longer the character's. For the
        // moment the player stays where they are. If it hangs on nothing now
        // and is where the eyes were, the character has died, and falls.
        bool dying(const BYTE* camera, Mat base)
        {
            const DWORD now = GetTickCount();
            if (!g_dying)
            {
                if (!g_third || !g_on || !g_placed)
                    return false;
                g_dying = true;
                g_dead = false;
                g_dying_at = now;
            }
            const float* const at = (const float*)node(*(const int*)(camera + 0x1C)) + 12;
            const float x = at[0] - g_eyes[0], y = at[1] - g_eyes[1], z = at[2] - g_eyes[2];
            const bool here = link(*(const int*)(camera + 0x1C)).parent < 0 &&
                              x * x + y * y < 0.5f * 0.5f && z < 0.5f && z > -1.8f;
            if (!g_dead && here && now - g_dying_at > 40)
            {
                g_dead = true;
                log("hands: the character died");
            }
            if (now - g_dying_at > 4000 || !here)
                g_dying = false;
            if (g_dying)
                memcpy(base, g_seat, sizeof(Mat));
            return g_dying;
        }
    }

    bool hands_frame(const unsigned char* camera, Mat base)
    {
        if (!config().controls)
            return false;
        const VrView v = vr_view();
        const int hand = config().left_handed ? 0 : 1;
        if (!v.valid || (!v.hand_valid[hand] && !g_third))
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
            const bool seen = dying(camera, base);
            let_go("not the player's own view");
            return seen;
        }
        g_dying = false;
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
            g_stand = p[2];
            g_target[0] = g_target[1] = g_target[2] = 0;
            g_watch = head;
            // From the next step on: there is no heading yet.
            return false;
        }
        if (g_gauge.index >= 0 && up(g_gauge.index) != head)
        {
            g_gauge = Slot();
            g_sized = -1;
        }
        if (g_gauge.index < 0)
            for (int i = link(head).child, n = 0; i >= 0 && i < count && n < 64;
                 i = link(i).next, ++n)
                if (is_gauge(i))
                {
                    g_gauge.index = g_sized = i;
                    const float* const g = (const float*)(node(i) + kLocalPos);
                    log("hands: gauge node %d at %.3f %.3f %.3f", i, g[0], g[1], g[2]);
                    break;
                }
        if (g_model.index >= 0 && up(g_model.index) != head)
        {
            g_model = Slot();
            g_scaled = -1;
        }
        if (g_model.index < 0)
            for (int i = link(head).child, n = 0; i >= 0 && i < count && n < 64;
                 i = link(i).next, ++n)
                if (is_model(i))
                {
                    g_model.index = g_scaled = i;
                    log("hands: gun node %d", i);
                    break;
                }
        if (!g_have_heading)
            return false;
        if (g_third)
            memcpy(base, g_seat, sizeof(Mat));
        else
            make_base(base);
        return true;
    }

    bool hands_third() { return (g_on || g_dying) && g_third; }

    void hands_next() { g_have_pose = false; }

    bool hands_dial(float at[3], float* size)
    {
        if (g_gauge.index < 0 || g_gauge.index >= node_count())
            return false;
        const float* const m = (const float*)node(g_gauge.index);
        memcpy(at, m + 12, 12);
        *size = sqrtf(m[0] * m[0] + m[1] * m[1] + m[2] * m[2]);
        return true;
    }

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

        void barrel(float* out)
        {
            const Config& c = config();
            const float hold[3] = { c.gun_x, c.gun_y, c.gun_z };
            for (int j = 0; j < 3; ++j)
            {
                out[j] = g_gun[3][j];
                for (int i = 0; i < 3; ++i)
                    out[j] += (hold[i] + (kBarrel[i] - hold[i]) * gun_scale()) * g_gun[i][j];
            }
        }

        // v: from, to, flags.
        void __cdecl shot(float* v)
        {
            const unsigned flags = *(const unsigned*)&v[6];
            const bool ours = [&] {
                if (!g_on || !g_placed || (flags & 0xFFFF) != kShotKind)
                    return false;
                // The body as it is shown, or as the physics has it.
                const float* const at[2] = { (const float*)(node(g_body) + kLocalPos),
                                             g_walk.written ? g_walk.pos : nullptr };
                for (const float* b : at)
                    if (b && fabsf(v[0] - b[0]) < 0.1f && fabsf(v[1] - b[1]) < 0.1f &&
                        v[2] - b[2] > 0.2f && v[2] - b[2] < 2.2f)
                        return true;
                return false;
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
            int key[15];        // the last four: how many keys, and nothing
            void* body;         // at +50, the hkpCollidable
            int pad[11];
        };
        BYTE* const* const kScene = (BYTE* const*)0x00AD6578;

        // Layers: loose and led rag dolls, player, attached rag doll,
        // character, what is attached to it, its rag doll, a dead one's.
        const unsigned kCharacters = 1u << 1 | 1u << 2 | 1u << 8 | 1u << 9 | 1u << 10 |
                                     1u << 13 | 1u << 14 | 1u << 18 | 1u << 30;
        const size_t kFilterInfo = 0x1C;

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

    namespace
    {
        // The player's CPhysicsCharacter gives its Havok character a speed
        // before the step of the physics and reads it back after it, which
        // it then goes on from. hkpCharacterRigidBody's functions, thiscall.
        const uintptr_t kSetSpeed = 0x006593D0, kSetSpeedCall = 0x00798506;
        const uintptr_t kGetSpeed = 0x006594A0, kGetSpeedCall = 0x007960FC;
        const uintptr_t kGetPlace = 0x006594E0;
        void* g_character = nullptr;

        const float* place_of(void* character)
        {
            return ((const float*(__fastcall*)(void*, void*))kGetPlace)(character, nullptr);
        }

        // Something to stand on, no further down than one would jump.
        bool ground(const float* at)
        {
            void* const world = *kScene ? *(void**)(*kScene + 0x10) : nullptr;
            if (!world)
                return false;
            RayIn in{};
            RayOut out{};
            for (int i = 0; i < 3; ++i)
                in.from[i] = in.to[i] = at[i];
            in.from[2] += 0.5f;
            in.to[2] -= 1.2f;
            in.use_filter = 1;
            in.filter = g_shot_flags | 0x10000;
            out.fraction = 1.0f;
            out.key[0] = out.key[3] = -1;
            ((void(__fastcall*)(void*, void*, RayIn*, RayOut*))0x005CDFB0)(
                world, nullptr, &in, &out);
            return out.fraction < 1.0f;
        }

        // Under the feet: a lift, or anything else with a speed.
        bool on_moving_ground(const float* at)
        {
            void* const world = *kScene ? *(void**)(*kScene + 0x10) : nullptr;
            if (!world)
                return false;
            const float from = at[2] + 0.5f, to = at[2] - 0.4f;
            float z = from;
            // Goes on through the player's own feet and whoever else is there.
            for (int tries = 0; tries < 8 && z > to; ++tries)
            {
                RayIn in{};
                RayOut out{};
                for (int i = 0; i < 2; ++i)
                    in.from[i] = in.to[i] = at[i];
                in.from[2] = z;
                in.to[2] = to;
                in.use_filter = 1;
                in.filter = g_shot_flags | 0x10000;
                out.fraction = 1.0f;
                out.key[0] = out.key[3] = -1;
                ((void(__fastcall*)(void*, void*, RayIn*, RayOut*))0x005CDFB0)(
                    world, nullptr, &in, &out);
                if (out.fraction >= 1.0f || !out.body)
                    return false;
                const BYTE* const hit = (const BYTE*)out.body;
                if (kCharacters >> (*(const unsigned*)(hit + kFilterInfo) & 31) & 1)
                {
                    z += (to - z) * out.fraction - 0.02f;
                    continue;
                }
                // It is a part of its hkpRigidBody and says where that begins.
                const int start = *(const signed char*)(hit + 0x10);
                if (start != -0x10)
                    return false;
                const float* const v = (const float*)(hit + start + 0x1B0);
                return v[0] * v[0] + v[1] * v[1] + v[2] * v[2] > 0.02f * 0.02f;
            }
            return false;
        }

        ULONGLONG g_walked_at = 0;

        const float* own_place()
        {
            return g_character && GetTickCount64() - g_walked_at < 200 ? place_of(g_character)
                                                                      : nullptr;
        }

        void __fastcall set_speed(void* character, void*, const float* speed, float dt)
        {
            alignas(16) float v[4];
            memcpy(v, speed, sizeof(v));
            // The time that passes in this frame's steps, which can be none.
            const float* const world = (const float*)*kScene;
            const float stretch = world[0x80 / 4];
            g_character = character;
            g_walked_at = GetTickCount64();
            room_push(v, place_of(character), stretch > 0.01f ? world[0x74 / 4] / stretch : 0,
                      ground);
            ((void(__fastcall*)(void*, void*, const float*, float))kSetSpeed)(
                character, nullptr, v, dt);
        }

        // Its place is that of its feet; the middle and the size are its
        // shape's.
        const uintptr_t kListShape = 0x00A5159C;
        void foe(void* character)
        {
            const float* const p = place_of(character);
            float at[3] = { p[0], p[1], p[2] + 0.9f }, half[2] = { 0.4f, 0.9f };
            const BYTE* const body = *(const BYTE* const*)((const BYTE*)character + 0x10);
            const BYTE* const shape = body ? *(const BYTE* const*)(body + 0x10) : nullptr;
            if (shape && *(const uintptr_t*)shape == kListShape)
            {
                const float* const extent = (const float*)(shape + 0x30);
                const float* const middle = (const float*)(shape + 0x40);
                if (extent[2] > 0.05f && extent[2] < 20)
                {
                    at[2] = p[2] + middle[2];
                    half[0] = fmaxf(extent[0], extent[1]);
                    half[1] = extent[2];
                }
            }
            third_foe(character, at, half);
        }

        const float* __fastcall get_speed(void* character, void*)
        {
            const float* const v =
                ((const float*(__fastcall*)(void*, void*))kGetSpeed)(character, nullptr);
            if (character != g_character)
            {
                // Everybody else that walks or flies comes by here too.
                if (g_third)
                    foe(character);
                return v;
            }
            alignas(16) static float ours[4];
            room_result(place_of(character), v, ours);
            return ours;
        }

        bool hook_call(uintptr_t at, uintptr_t was, void* now)
        {
            DWORD old = 0;
            if (*(BYTE*)at != 0xE8 || at + 5 + *(INT32*)(at + 1) != was ||
                !VirtualProtect((void*)at, 5, PAGE_EXECUTE_READWRITE, &old))
                return false;
            *(INT32*)(at + 1) = (INT32)((uintptr_t)now - (at + 5));
            VirtualProtect((void*)at, 5, old, &old);
            FlushInstructionCache(GetCurrentProcess(), (void*)at, 5);
            return true;
        }
    }

    namespace
    {
        // For third_person.h. Goes on through what does not count: everybody
        // if only walls do, else just the player's own character.
        float third_cast(const float from[3], const float to[3], bool who, float* up)
        {
            if (up)
                *up = 0;
            void* const world = *kScene ? *(void**)(*kScene + 0x10) : nullptr;
            float n = 0;
            for (int i = 0; i < 3; ++i)
                n += (to[i] - from[i]) * (to[i] - from[i]);
            n = sqrtf(n);
            if (!world || n < 0.001f)
                return 1.0f;
            float done = 0;
            for (int tries = 0; tries < 12 && done < 1; ++tries)
            {
                RayIn in{};
                RayOut out{};
                for (int i = 0; i < 3; ++i)
                {
                    in.from[i] = from[i] + (to[i] - from[i]) * done;
                    in.to[i] = to[i];
                }
                in.use_filter = 1;
                in.filter = g_shot_flags | 0x10000;
                out.fraction = 1.0f;
                out.key[0] = out.key[3] = -1;
                ((void(__fastcall*)(void*, void*, RayIn*, RayOut*))0x005CDFB0)(
                    world, nullptr, &in, &out);
                if (out.fraction >= 1)
                    return 1.0f;
                const float at = done + (1 - done) * out.fraction;
                // hkpCollidable's filter; its lowest bits are the layer.
                const unsigned layer = out.body
                    ? *(const unsigned*)((const BYTE*)out.body + kFilterInfo) & 31 : 0;
                bool through = (kCharacters >> layer & 1) != 0;
                if (through && who)
                {
                    const float x = from[0] + (to[0] - from[0]) * at - g_eyes[0],
                                y = from[1] + (to[1] - from[1]) * at - g_eyes[1],
                                z = from[2] + (to[2] - from[2]) * at - g_eyes[2];
                    through = x * x + y * y < 0.8f * 0.8f && z > -2.0f && z < 0.5f;
                }
                if (!through)
                {
                    if (up)
                        *up = out.normal[2];
                    return at;
                }
                done = at + 0.1f / n;
            }
            return 1.0f;
        }

        // How the body moves, for its animation, and where the seat is.
        void watch_body()
        {
            static LARGE_INTEGER freq{}, last{};
            LARGE_INTEGER now{};
            QueryPerformanceFrequency(&freq);
            QueryPerformanceCounter(&now);
            const float dt = float(double(now.QuadPart - last.QuadPart) / double(freq.QuadPart));
            // Who has just died has no nodes any more.
            if (dt < 0.002f || link(g_head.index).parent != g_body)
                return;
            last = now;
            walk_body();
            const float* const b = (const float*)(node(g_body) + kLocalPos);
            static float was[3];
            const float x = (b[0] - was[0]) / dt, y = (b[1] - was[1]) / dt;
            const bool jump = dt > 0.25f || x * x + y * y > 30.0f * 30.0f;
            memcpy(was, b, sizeof(was));
            const float soon = 1 - expf(-dt / 0.07f);
            g_velocity[0] += ((jump ? 0 : x) - g_velocity[0]) * soon;
            g_velocity[1] += ((jump ? 0 : y) - g_velocity[1]) * soon;
            const float over[3] = { b[0], b[1], b[2] + 0.5f }, below[3] = { b[0], b[1], b[2] - 0.35f };
            memcpy(g_feet, b, sizeof(g_feet));
            g_in_air = third_cast(over, below, false, nullptr) >= 1;

            g_head.read();
            const float eyes = g_head.pos[2];
            g_stand += (fmaxf(eyes, g_stand - 0.02f * dt) - g_stand) * (1 - expf(-dt / 0.3f));
            if (!g_third || !g_have_heading)
                return;
            const float at[3] = { b[0], b[1], b[2] + eyes };
            memcpy(g_eyes, at, sizeof(g_eyes));
            third_seat(at, g_heading, fminf(dt, 0.1f), vr_recentres(), third_cast, g_seat);
            Mat point;
            mul(g_held, g_seat, point);
            third_target(point, at, third_cast, g_target);
        }
    }

    void hands_before_camera(const unsigned char* camera)
    {
        const bool third = third_person() != FirstPerson;
        if (third != g_third)
        {
            let_go(third ? "to be seen from outside" : "back behind its eyes");
            g_third = third;
            g_have_pose = false;
        }
        if (!g_on || g_watch < 0 || g_watch >= node_count())
            return;
        take_pose();
        if (!g_have_pose)
            return;
        watch_body();
        touch(g_watch);
        // The engine has worked out what moved before the seat changed, or
        // before the body went between two steps. It does so again only for
        // what it happens to need, like a dial in view: the gun shook without.
        if (g_third || g_walk.written)
            work_out_now(camera);
    }

    void palm_on_gun(int hand, float out[3])
    {
        // The handle, and the palm on the outer side of it; see arms.cpp.
        static const Config rest;
        const float hold[3] = { rest.gun_x, rest.gun_y, rest.gun_z };
        for (int i = 0; i < 3; ++i)
            out[i] = kHandle[i] - hold[i];
        out[0] += hand ? kHandleHalf : -kHandleHalf;
    }

    void barrel_point(const Mat hand, float ahead, float above, float out[3])
    {
        const Config& c = config();
        for (int j = 0; j < 3; ++j)
            out[j] = hand[3][j] + c.weapon_size() * (
                     (kBarrel[0] - c.gun_x) * hand[0][j] +
                     (kBarrel[2] + above - c.gun_z) * hand[1][j] -
                     (ahead - c.gun_y) * hand[2][j]);
    }

    void shot_pose(const Mat hand, Mat out)
    {
        const Config& c = config();
        memcpy(out, hand, sizeof(Mat));
        if (!shots_apart())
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
        if (g_dying)
        {
            memcpy(point, g_target, 12);
            return true;
        }
        if (!g_on || !g_placed)
            return false;
        // The crosshair is where the player points, also when the character
        // cannot see or hit that from where it stands.
        if (g_third)
        {
            memcpy(point, g_target, 12);
            return true;
        }
        float start[3];
        barrel(start);
        g_aim = fmaxf(reach(start), 0.3f);
        for (int i = 0; i < 3; ++i)
            point[i] = start[i] + g_gun[1][i] * g_aim;
        return true;
    }

    void hands_held(HeldGun& out)
    {
        out.there = g_on && g_placed && g_model.index >= 0;
        memcpy(out.gun, g_shown, sizeof(out.gun));
        memcpy(out.grip, g_grip, sizeof(out.grip));
        memcpy(out.palm, g_palm, sizeof(out.palm));
        memcpy(out.palm_ok, g_palm_ok, sizeof(out.palm_ok));
        out.scale = gun_scale();
        out.third = g_third;
        memcpy(out.feet, g_dying ? g_feet : (const float*)(node(g_body) + kLocalPos),
               sizeof(out.feet));
        memcpy(out.velocity, g_velocity, sizeof(out.velocity));
        out.in_air = g_in_air;
        out.dead = g_dying && g_dead;
        out.facing = g_yaw_written;
        out.nod = asinf(fmaxf(-1.0f, fminf(1.0f, g_shown[1][2])));
        out.ducked = g_dying ? 0 : fmaxf(g_stand - g_head.pos[2], 0);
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
        static const BYTE worked[] = { 0x55, 0x8B, 0xEC, 0x83, 0xE4, 0xF0 };
        if (memcmp((void*)kWorked, worked, sizeof(worked)) == 0 &&
            VirtualProtect((void*)kWorked, 6, PAGE_EXECUTE_READWRITE, &old))
        {
            const INT32 to = (INT32)((uintptr_t)&worked_hook - (kWorked + 5));
            BYTE over[6] = { 0xE9, 0, 0, 0, 0, 0x90 };
            memcpy(over + 1, &to, 4);
            memcpy((void*)kWorked, over, 6);
            VirtualProtect((void*)kWorked, 6, old, &old);
            FlushInstructionCache(GetCurrentProcess(), (void*)kWorked, 6);
        }
        else
            log("hands: the dial keeps its size");
        if (!hook_call(kGetSpeedCall, kGetSpeed, (void*)&get_speed) ||
            !hook_call(kSetSpeedCall, kSetSpeed, (void*)&set_speed))
            log("hands: only the stick walks");
        log("hands: hooked");
        return true;
    }
}
