// The weapon in the player's hand.
//
// The camera and the weapon both hang on the player's animated body, on its
// attachments `camera_attachment` and `right_weapon`. We move the first to
// where the hand is and the second along with it: the shots, the flashlight
// and what the scripts take from the camera all go with the hand, and what
// the animation does to the weapon (recoil, reloading, drawing it) stays.
// The headset's own view is then taken from the body's place, see camera.cpp.

#include "redux.h"
#include "../vr/gamepad.h"
#include "../vr/placing.h"
#include "../vr/room_walk.h"
#include "../vr/smooth_walk.h"
#include "../vr/third_person.h"

#include "../common/config.h"
#include "../common/log.h"

#include <windows.h>
#include <cmath>
#include <cstring>

namespace hrvr
{
    namespace
    {
        char** const kNodes = (char**)game(0x140CC1FF8);      // GTransformManager
        char** const kWorld = (char**)game(0x140CC2000);      // GWorld
        const size_t kNodeList = 8, kLinks = 0x18, kCount = 0x20, kEntities = 0x38;
        const size_t kNodeSize = 0xA0, kLocalPos = 0x80, kLocalQuat = 0x90;
        const uintptr_t kInvalidate = game(0x1401BEEB0);      // InvalidateRecursiveMT

        // CEntity, CEntitySkinnedMesh, CAnimAnimatedSkeleton, CAnimAttachment.
        const size_t kNode = 0x34, kSkeleton = 0xF8, kAttachments = 0x20, kAttachment = 0x70,
                     kAttachmentNode = 0x60, kUseFov = 0xA9;
        const uintptr_t kSkinnedMesh = game(0x14086BF58);

        // CAnimAnimatedSkeleton::UpdateAttachments and those who call it for
        // what is in play.
        const uintptr_t kUpdate = game(0x14038BA20);
        const uintptr_t kUpdateCalls[3] = { game(0x1401D1B98), game(0x14022324F), game(0x140223718) };

        // The same for a single one, when somebody asks where it is.
        const uintptr_t kUpdateOne = game(0x14038CE80);
        const uintptr_t kUpdateOneCalls[9] = {
            game(0x1402243F5), game(0x140224406), game(0x1402247E7), game(0x1402248C9), game(0x14038A75D),
            game(0x14038A79B), game(0x14038AB15), game(0x14038AC35), game(0x14038DDB6) };

        // CPlayerMoveBehavior::PlayerControl(client): heading and pitch, and
        // what the player's input asks for in this step.
        const uintptr_t kControlSlot = game(0x14087F188), kControl = game(0x1403D9060);
        const size_t kOwner = 8, kOwnerEntity = 0x10, kYaw = 0xC0, kPitch = 0xC4;
        const size_t kTurn = 0x1B0A0, kStep = 0x1B0AC;  // pitch, yaw; right, up, back

        // CPhysicsWorld::Trace, to the first hit and to all, as the scripts use it.
        const uintptr_t kTrace = game(0x140199020), kTraceAll = game(0x140199170);
        // CEntityCamera::GetRay for CEntityAnimatix::RefreshCursorIntersection
        // and for the scripts' two BoundingBoxSelected.
        const uintptr_t kRay = game(0x1401D22E0);
        const uintptr_t kRayCalls[2] = { game(0x14029AA4C), game(0x14023231B) };
        const uintptr_t kConsoleRay = game(0x140437AC7);
        const uintptr_t kCursor = game(0x14029A920), kCursorCall = game(0x14029B736);
        const uintptr_t kMeshCast = game(0x14077738C), kMeshCastCall = game(0x14029AE18);
        const size_t kScreenScale = 0x174;
        const uintptr_t kTraceCall = game(0x1404E72A3);
        const uintptr_t kTraceAllCalls[2] = { game(0x14043FEC5), game(0x1404402B5) };
        const uintptr_t kCastRay = game(0x140616E90);         // hkpWorld::castRay
        // The player's CPhysicsCharacter gives its Havok character a speed
        // before the step of the physics and reads it back after it, which it
        // then goes on from. hkpCharacterRigidBody's functions.
        const uintptr_t kSetSpeed = game(0x1406C6870), kSetSpeedCall = game(0x1403F1E99);
        const uintptr_t kGetSpeed = game(0x1406C6930), kGetSpeedCall = game(0x1403EE9FA);
        const uintptr_t kGetPlace = game(0x1406C69F0);
        const uintptr_t kListShape = game(0x1408B87F8);       // hkpListShape's table
        // CCollisionPhantom::CheckCollisions, for a shape on a mesh's attachment.
        const uintptr_t kTouchCall = game(0x14044167E), kTouch = game(0x140779BE0);

        struct Link { unsigned parent, next, child; };

        char* node(unsigned i) { return *(char**)(*kNodes + kNodeList) + i * kNodeSize; }
        const Link& link(unsigned i) { return (*(const Link**)(*kNodes + kLinks))[i]; }
        unsigned node_count() { return *(const unsigned*)(*kNodes + kCount); }
        char* entity(unsigned i) { return (*(char***)(*kNodes + kEntities))[i]; }

        // A node we move: what the game last wanted, and what we wrote.
        struct Slot
        {
            unsigned index = ~0u;
            bool written = false;
            float pos[3], quat[4];
            float our_pos[3], our_quat[4];

            void read()
            {
                const char* n = node(index);
                if (!written || memcmp(n + kLocalPos, our_pos, 12) != 0)
                    memcpy(pos, n + kLocalPos, 12);
                if (!written || memcmp(n + kLocalQuat, our_quat, 16) != 0)
                    memcpy(quat, n + kLocalQuat, 16);
            }
            void write()
            {
                char* n = node(index);
                memcpy(n + kLocalPos, our_pos, 12);
                memcpy(n + kLocalQuat, our_quat, 16);
                written = true;
            }
            void put_back()
            {
                if (index < node_count() && written)
                {
                    read();
                    memcpy(node(index) + kLocalPos, pos, 12);
                    memcpy(node(index) + kLocalQuat, quat, 16);
                }
                written = false;
            }
        };

        Slot g_head, g_gun, g_gauge;
        unsigned g_body = ~0u;
        unsigned g_back = ~0u;          // where the katana's sheath hangs
        char* g_skeleton = nullptr;     // the body's
        const char* g_player = nullptr; // the player's entity
        const char* g_weapon = nullptr; // the mesh in the hand
        bool g_sword = false;
        bool g_on = false, g_placed = false, g_have_heading = false;
        unsigned g_uncontrolled = 0;    // camera updates since the player moved
        ReduxView g_pose{};
        Mat g_virtual;                  // the camera's attachment, as placed
        Mat g_held;                     // the weapon's
        volatile DWORD g_snapped = 0;
        float g_heading = 0, g_yaw_written = 0, g_eye = 1.67f;
        // From outside: nothing is moved but the dial. The game's own camera
        // stays at the character's eyes, and that is turned to aim at g_target.
        bool g_third = false;
        Mat g_seat;                     // the room's place then
        float g_target[3];
        // It aims from here: over its feet, where its eyes are when it stands.
        // Its head swings half a metre as it bends, and aiming from there it
        // would chase its own movement.
        float g_pivot[3];
        float g_steady = 1.7f;          // how high that is
        float g_reach = 10.0f;          // metres from the barrel to the target

        // The weapon in front of the camera, as the animation has it when
        // nothing happens: this is what the hand holds still.
        float g_hold[3] = { 0.286f, 0.315f, -0.38f };
        Mat g_rest = { { 1, 0, 0, 0 }, { 0, 1, 0, 0 }, { 0, 0, 1, 0 }, { 0, 0, 0, 1 } };

        // Where the sword has been, for its hits.
        const unsigned kPath = 128;
        Mat g_path[kPath];
        unsigned g_path_end = 0, g_path_next = 0;
        volatile ULONGLONG g_swing = 0, g_played = 0;   // until when, ms

        double seconds()
        {
            static LARGE_INTEGER f{};
            LARGE_INTEGER t;
            if (!f.QuadPart)
                QueryPerformanceFrequency(&f);
            QueryPerformanceCounter(&t);
            return double(t.QuadPart) / double(f.QuadPart);
        }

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

        // Back to right angles after a mix of two turns.
        void straighten(Mat m)
        {
            for (int i = 0; i < 2; ++i)
            {
                if (i)
                {
                    const float d = m[1][0] * m[0][0] + m[1][1] * m[0][1] + m[1][2] * m[0][2];
                    for (int j = 0; j < 3; ++j)
                        m[1][j] -= d * m[0][j];
                }
                const float n = sqrtf(m[i][0] * m[i][0] + m[i][1] * m[i][1] + m[i][2] * m[i][2]);
                for (int j = 0; j < 3; ++j)
                    m[i][j] /= fmaxf(n, 1e-6f);
            }
            for (int j = 0; j < 3; ++j)
            {
                const int a = (j + 1) % 3, b = (j + 2) % 3;
                m[2][j] = m[0][a] * m[1][b] - m[0][b] * m[1][a];
            }
        }

        int gun_hand() { return config().left_handed ? 0 : 1; }

        // The player's eyes above the body's place. The game bends the body
        // along with the aim, up to half a metre down: with the aim in the
        // hand that must not move the head. As measured, by the bend that the
        // animation has at the moment; jumps and landings stay. The last part
        // of a bend comes late: g_late is what is still missing, in degrees.
        float g_bend = 0, g_late = 0;
        float g_stand = 1.67f;          // the height when nothing happens

        float eye_height(float dt, bool first)
        {
            static const float kBend[][2] = {   // degrees up, metres down
                { -90, 0.600f }, { -80, 0.507f }, { -60, 0.327f }, { -45, 0.218f }, { -30, 0.113f },
                { -20, 0.069f }, { -10, 0.021f }, { 0, 0.0f }, { 10, -0.011f }, { 20, -0.003f },
                { 30, 0.012f }, { 45, 0.073f }, { 60, 0.157f }, { 80, 0.303f }, { 90, 0.385f } };
            Mat m;
            from_quat(g_head.quat, m);
            const float now = asinf(fmaxf(-1.0f, fminf(1.0f, m[1][2]))) * 57.29578f;
            g_late = first ? 0 : g_late * expf(-dt / 0.14f) + 0.12f * (now - g_bend);
            g_bend = now;
            const float up = now - g_late;
            unsigned i = 1;
            while (i < sizeof(kBend) / sizeof(kBend[0]) - 1 && up > kBend[i][0])
                ++i;
            const float* const a = kBend[i - 1];
            const float* const b = kBend[i];
            const float t = fmaxf(0.0f, fminf(1.0f, (up - a[0]) / (b[0] - a[0])));
            return g_head.pos[2] + a[1] + (b[1] - a[1]) * t;
        }

        Slot g_walk;                    // the body, see smooth_walk.h
        float g_behind[2] = {};         // room_steps() as shown, less as it is

        const float* own_place();       // the physics', null: not walking
        bool on_moving_ground(const float* at);
        void touch(unsigned i);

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
            const char* const w = *kWorld;
            // Its count of steps goes up in the middle of a frame; what is left
            // and what the frame took are never both the same twice.
            const StepClock clock = { *(const float*)(w + 0x90), *(const float*)(w + 0x94),
                                      *(const int*)(w + 0x98),
                                      (unsigned long long)*(const unsigned*)(w + 0xA4) << 32 |
                                          *(const unsigned*)(w + 0x90) };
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
            const float eyes = (g_eye + config().player_height) * config().world_scale;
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

        // The weapon in front of the camera, as the animation has it now.
        void animated(Mat rel)
        {
            Mat head, gun, inv;
            local(g_head.pos, g_head.quat, head);
            local(g_gun.pos, g_gun.quat, gun);
            rigid_inverse(head, inv);
            mul(gun, inv, rel);
        }

        void set_node(Slot& s, const Mat world, const Mat parent)
        {
            Mat inv, m;
            rigid_inverse(parent, inv);
            mul(world, inv, m);
            memcpy(s.our_pos, m[3], 12);
            to_quat(m, s.our_quat);
            s.write();
        }

        // Ahead of the hand, on the barrel.
        const float kBarrel[3] = { 0.0f, 0.25f, 0.06f };

        // How far the settings move the gun in the hand: right, forward, up.
        // The first game's numbers, of which the defaults change nothing.
        void moved(float* by)
        {
            static const Config rest;
            const Config& c = config();
            by[0] = rest.gun_x - c.gun_x;
            by[1] = rest.gun_y - c.gun_y;
            by[2] = rest.gun_z - c.gun_z;
        }

        // What shots and the crosshair go by. The katana has neither.
        void aim_pose(Mat out)
        {
            if (g_sword)
                memcpy(out, g_pose.hand[gun_hand()], sizeof(Mat));
            else
                shot_pose(g_pose.hand[gun_hand()], out);
        }

        // Where the game's camera is when this hand holds the weapon that the
        // game puts in front of it.
        void camera_at(const Mat hand, const Mat base, Mat out)
        {
            float by[3];
            moved(by);
            mul(hand, base, out);
            to_node_axes(out);
            float at[3];
            memcpy(at, out[3], sizeof(at));
            for (int j = 0; j < 3; ++j)
                for (int i = 0; i < 3; ++i)
                    at[j] += (by[i] - g_hold[i]) * out[i][j];
            memcpy(out[3], at, sizeof(at));
        }

        float g_grip[3] = {};           // where the hand holds the weapon

        void place_gauge(const Mat base);

        // Puts the camera and the weapon at the hand, the gauge by the head.
        void place()
        {
            walk_body();
            g_head.read();
            g_gun.read();
            Mat base, body, hand, camera, m, inv;
            make_base(base);
            // The game's camera goes with the shots, the weapon with the hand.
            aim_pose(m);
            camera_at(m, base, g_virtual);
            camera_at(g_pose.hand[gun_hand()], base, camera);
            mul(g_pose.hand[gun_hand()], base, hand);
            to_node_axes(hand);
            memcpy(g_grip, hand[3], sizeof(g_grip));

            const char* const b = node(g_body);
            local((const float*)(b + kLocalPos), (const float*)(b + kLocalQuat), body);

            if (g_third)
            {
                local(g_head.pos, g_head.quat, m);
                mul(m, body, g_virtual);
                local(g_gun.pos, g_gun.quat, m);
                mul(m, body, g_held);
                if (!g_sword)
                {
                    body_grip(entity(g_body), body, g_held);
                    set_node(g_gun, g_held, body);
                }
                g_placed = true;
                place_gauge(g_seat);
                return;
            }
            if (g_sword && GetTickCount64() >= g_played)
            {
                // The arm swings it, not the animation. A sword is held
                // steeper than a gun is.
                const float a = config().sword_pitch * 0.0174533f;
                const Mat up = { { 1, 0, 0, 0 }, { 0, cosf(a), sinf(a), 0 },
                                 { 0, -sinf(a), cosf(a), 0 }, { 0, 0, 0, 1 } };
                mul(up, hand, g_held);
            }
            else
            {
                Mat rel, still;
                animated(rel);
                memcpy(still, g_rest, sizeof(still));
                if (g_sword)
                    memcpy(m, rel, sizeof(m));
                else
                {
                    rigid_inverse(still, inv);
                    mul(inv, rel, m);
                    memcpy(m[3], rel[3], 12);
                }
                mul(m, camera, g_held);
            }
            set_node(g_gun, g_held, body);
            set_node(g_head, g_virtual, body);
            g_placed = true;
            place_gauge(base);
        }

        // The dial, a child of the camera's node.
        void place_gauge(const Mat base)
        {
            Mat m;
            if (g_gauge.index >= node_count() || link(g_gauge.index).parent != g_head.index)
                return;
            g_gauge.read();
            Mat look, want;
            local(g_gauge.pos, g_gauge.quat, m);
            if (config().dial_place && !g_third && dial_on_wrist(g_pose.palm, g_pose.hand_valid, g_pose.head,
                                                     g_gauge.pos, m, base, want))
            {
                set_node(g_gauge, want, g_virtual);
                return;
            }
            // By the head: its place and heading, but always upright.
            mul(g_pose.head, base, look);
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
            if (config().left_handed)
                m[3][0] = -m[3][0];     // not behind the weapon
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
            set_node(g_gauge, want, g_virtual);
        }

        // Works out where a node is in the world; those below it go by the
        // result. The dial and the weapon get their sizes there: node +0 is node
        // to world, +40 the way back. The game does it in jobs or one at a time.
        const uintptr_t kChild = game(0x140370D60), kParent = game(0x1403708E0), kSingle = game(0x1401BEF30);
        const uintptr_t kChildCalls[2] = { game(0x140370D18), game(0x1403710F8) };
        const uintptr_t kParentCall = game(0x1403708C1);
        const uintptr_t kSingleCalls[3] = { game(0x1401BEE01), game(0x1401BEFBD), game(0x1401BEE67) };
        volatile unsigned g_sized = ~0u, g_scaled = ~0u;    // the dial, the weapon

        float size_of(unsigned i)
        {
            const Config& c = config();
            if (g_third)
                return i == g_scaled ? 1.0f : c.dial_size * third_scale();
            return i == g_scaled ? c.weapon_size()
                                 : (c.dial_place ? c.wrist_size : c.dial_size) * c.world_scale;
        }

        bool ours(unsigned i) { return i != ~0u && (i == g_sized || i == g_scaled); }

        // The weapon about the hand, the dial about its own middle.
        void size_offset(unsigned i, const float* at, float* by)
        {
            for (int j = 0; j < 3; ++j)
                by[j] = i == g_scaled ? (1 - size_of(i)) * (g_grip[j] - at[j]) : 0;
        }

        void resize(unsigned i)
        {
            const float s = size_of(i);
            float* const to = (float*)node(i);
            float* const back = to + 16;
            for (int r = 0; r < 3; ++r)
                for (int j = 0; j < 3; ++j)
                    to[r * 4 + j] *= s;
            float by[3];
            size_offset(i, to + 12, by);
            for (int j = 0; j < 3; ++j)
            {
                to[12 + j] += by[j];
                for (int k = 0; k < 3; ++k)
                    back[12 + k] -= by[j] * back[j * 4 + k];
            }
            for (int r = 0; r < 4; ++r)
                for (int j = 0; j < 3; ++j)
                    back[r * 4 + j] /= s;
        }

        void child_worked(void* job, unsigned i, const float* parent)
        {
            const unsigned up = link(i).parent;
            alignas(16) Mat m;
            if (ours(up))
            {
                // Comes while the one above is still being worked out.
                memcpy(m, parent, sizeof(m));
                for (int r = 0; r < 3; ++r)
                    for (int j = 0; j < 3; ++j)
                        m[r][j] *= size_of(up);
                float by[3];
                size_offset(up, m[3], by);
                for (int j = 0; j < 3; ++j)
                    m[3][j] += by[j];
                parent = m[0];
            }
            ((void (*)(void*, unsigned, const float*))kChild)(job, i, parent);
            if (ours(i))
                resize(i);
        }

        void parent_worked(void* job, unsigned i)
        {
            ((void (*)(void*, unsigned))kParent)(job, i);
            if (ours(i))
                resize(i);
        }

        void single_worked(void* table, unsigned i)
        {
            ((void (*)(void*, unsigned))kSingle)(table, i);
            if (ours(i))
                resize(i);
        }

        void touch(unsigned i)
        {
            ((void (*)(void*, unsigned))kInvalidate)(*kNodes, i);
        }

        const char* skinned(unsigned i)
        {
            const char* const e = i < node_count() ? entity(i) : nullptr;
            return e && *(const uintptr_t*)e == kSkinnedMesh ? e : nullptr;
        }

        // The nodes are still the ones that were found: a level that is left
        // takes them away, and others get their numbers.
        bool still_there(const char* skeleton)
        {
            const unsigned count = node_count();
            return g_body < count && g_head.index < count && g_gun.index < count &&
                   entity(g_body) == g_player && skinned(g_body) &&
                   *(const char* const*)(g_player + kSkeleton) == skeleton &&
                   link(g_head.index).parent == g_body && link(g_gun.index).parent == g_body;
        }

        // After the animation has put the attachments where it wants them.
        void attachments(char* skeleton)
        {
            // Weapons were drawn with a narrower lens than the world, and this
            // moved their muzzles to match. Ours have the headset's lens. Only
            // for the call: the camera keeps a list of those that have it, and
            // one without it would stay there after it is gone.
            const char fov = skeleton[kUseFov];
            if (session_active())
                skeleton[kUseFov] = 0;
            ((void (*)(char*))kUpdate)(skeleton);
            skeleton[kUseFov] = fov;
            if (g_on && g_have_heading && skeleton == g_skeleton && camera_playing() &&
                still_there(skeleton))
            {
                place();
                touch(g_head.index);
                touch(g_gun.index);
            }
        }

        unsigned attachment(char* skeleton, const void* which)
        {
            const char fov = skeleton[kUseFov];
            if (session_active())
                skeleton[kUseFov] = 0;
            const unsigned n = ((unsigned (*)(char*, const void*))kUpdateOne)(skeleton, which);
            skeleton[kUseFov] = fov;
            return n;
        }

        // Where the weapon rests while the animation is still, so that the
        // hand holds it by the same place whatever weapon it is.
        void learn(float dt)
        {
            static Mat last{};
            static float still = 0;
            Mat rel;
            animated(rel);
            float moved = 0, turned = 0;
            for (int j = 0; j < 3; ++j)
            {
                moved = fmaxf(moved, fabsf(rel[3][j] - last[3][j]));
                for (int i = 0; i < 3; ++i)
                    turned = fmaxf(turned, fabsf(rel[i][j] - last[i][j]));
            }
            memcpy(last, rel, sizeof(last));
            still = moved < 0.15f * dt && turned < 0.4f * dt ? still + dt : 0;
            if (still < 0.15f || dt <= 0)
                return;
            const float k = fminf(dt / 0.15f, 1.0f);
            for (int j = 0; j < 3; ++j)
            {
                g_hold[j] += (rel[3][j] - g_hold[j]) * k;
                for (int i = 0; i < 3; ++i)
                    g_rest[i][j] += (rel[i][j] - g_rest[i][j]) * k;
            }
            straighten(g_rest);
        }

        const char* attachment_name(const char* a)
        {
            const char* const text = *(const char* const*)(a + 8);
            return text ? *(const char* const*)(text + 0x10) : nullptr;
        }

        unsigned find_attachment(const char* skeleton, const char* name)
        {
            const char* a = *(const char* const*)(skeleton + kAttachments);
            const unsigned n = *(const unsigned*)(skeleton + kAttachments + 8);
            for (unsigned i = 0; i < n; ++i, a += kAttachment)
            {
                const char* const s = attachment_name(a);
                if (s && !strcmp(s, name))
                    return *(const unsigned*)(a + kAttachmentNode);
            }
            return ~0u;
        }

        void look_at_weapon()
        {
            const char* mesh = nullptr;
            const unsigned count = node_count();
            for (unsigned i = link(g_gun.index).child, n = 0; i < count && n < 32; i = link(i).next, ++n)
                if ((mesh = skinned(i)) != nullptr)
                    break;
            if (mesh == g_weapon)
                return;
            g_weapon = mesh;
            const char* const s = mesh ? *(const char* const*)(mesh + kSkeleton) : nullptr;
            g_sword = s && find_attachment(s, "blade_start_attachment") != ~0u;
            g_swing = g_played = 0;
            log("hands: %s in the hand", !mesh ? "nothing" : g_sword ? "the katana" : "a gun");
        }

        void let_go(const char* why)
        {
            if (g_on)
            {
                log("hands: off, %s", why);
                // Only while they are still the nodes we wrote to.
                if (g_head.index < node_count() && g_head.written &&
                    memcmp(node(g_head.index) + kLocalPos, g_head.our_pos, 12) == 0)
                {
                    if (g_gauge.index < node_count() &&
                        link(g_gauge.index).parent == g_head.index)
                        g_gauge.put_back();
                    g_gun.put_back();
                    g_head.put_back();
                    touch(g_head.index);
                    touch(g_gun.index);
                    if (link(g_head.index).parent == g_body && g_walk.written)
                    {
                        g_walk.put_back();
                        touch(g_body);
                    }
                }
                else if (g_third && g_skeleton && still_there(g_skeleton))
                {
                    if (g_gauge.index < node_count() &&
                        link(g_gauge.index).parent == g_head.index)
                    {
                        g_gauge.put_back();
                        touch(g_gauge.index);
                    }
                    g_gun.put_back();
                    touch(g_gun.index);
                    if (g_walk.written)
                    {
                        g_walk.put_back();
                        touch(g_body);
                    }
                }
            }
            body_off();
            g_walk = Slot();
            smooth_walk_stop();
            g_on = g_placed = g_have_heading = false;
            g_head = g_gun = g_gauge = Slot();
            g_sized = g_scaled = ~0u;
            if (room_stop())
                session_step_in();
            g_skeleton = nullptr;
            g_weapon = nullptr;
            g_sword = false;
            g_body = ~0u;
        }

        void show_body(float dt)
        {
            if (!config().body || g_third)
            {
                body_off();
                return;
            }
            static BodyPose p;
            Mat base;
            make_base(base);
            p.entity = entity(g_body);
            memcpy(p.node, node(g_body), sizeof(Mat));
            mul(g_pose.head, base, p.head);
            for (int h = 0; h < 2; ++h)
            {
                mul(g_pose.palm[h], base, p.palm[h]);
                p.palm_ok[h] = g_pose.hand_valid[h];
            }
            p.armed = g_weapon != nullptr;
            p.sword = g_sword;
            memcpy(p.weapon, g_held, sizeof(Mat));
            memcpy(p.grip, g_grip, sizeof(p.grip));
            // The hand stays on the controller when the settings move the gun,
            // so that one can be put into the other.
            Mat hand;
            float by[3];
            mul(g_pose.hand[gun_hand()], base, hand);
            to_node_axes(hand);
            moved(by);
            for (int j = 0; j < 3; ++j)
            {
                p.moved[j] = 0;
                for (int i = 0; !g_sword && i < 3; ++i)
                    p.moved[j] += by[i] * config().weapon_size() * hand[i][j];
            }
            p.heading = g_heading;
            p.dt = dt;
            body_frame(p);
        }

        // The dial with health and ammunition, at the lower left.
        void find_gauge()
        {
            const unsigned count = node_count();
            if (g_gauge.index < count && link(g_gauge.index).parent == g_head.index)
                return;
            g_gauge = Slot();
            g_sized = ~0u;
            for (unsigned i = link(g_head.index).child, n = 0; i < count && n < 64; i = link(i).next, ++n)
            {
                const float* p = (const float*)(node(i) + kLocalPos);
                if (skinned(i) && p[0] > -0.6f && p[0] < -0.1f && p[1] > 0.15f && p[1] < 0.9f &&
                    p[2] > -0.6f && p[2] < 0.0f)
                {
                    g_gauge.index = g_sized = i;
                    return;
                }
            }
        }

        // A real cut: the edge of the sword is fast enough, whatever the
        // player walks. The game's own attack then runs, unseen, for its
        // sounds and its damage.
        void watch_sword(float dt)
        {
            static float last[3], speed = 0;
            static bool armed = true, known = false;
            static ULONGLONG since = 0;
            memcpy(g_path[g_path_end % kPath], g_held, sizeof(Mat));
            ++g_path_end;
            if (!g_sword)
            {
                known = false;
                return;
            }
            const Mat& h = g_pose.hand[gun_hand()];
            const float a = config().sword_pitch * 0.0174533f;
            float tip[3], d = 0;
            for (int j = 0; j < 3; ++j)
            {
                tip[j] = h[3][j] + 0.9f * config().weapon_size() * (sinf(a) * h[1][j] - cosf(a) * h[2][j]);
                d += (tip[j] - last[j]) * (tip[j] - last[j]);
            }
            memcpy(last, tip, sizeof(last));
            const float now_speed = known && dt > 0.002f ? sqrtf(d) / dt : 0;
            known = true;
            speed += (now_speed - speed) * 0.5f;
            const ULONGLONG now = GetTickCount64();
            if (speed < config().swing_speed * 0.5f || now - since > 450)
                armed = true;
            if (!armed || speed < config().swing_speed || now < g_played)
                return;
            armed = false;
            since = now;
            // It began a little before it was fast.
            g_path_next = g_path_end > 10 ? g_path_end - 10 : 0;
            g_swing = now + 120;
            static unsigned said = 0;
            if (said++ < 20)
                log("hands: a cut, %.1f m/s", speed);
        }

        void turn_by_stick(float dt)
        {
            const float x = pad_turn();
            static bool armed = true;
            if (config().snap_turn > 0)
            {
                if (fabsf(x) < 0.4f)
                    armed = true;
                else if (armed && fabsf(x) > 0.7f)
                {
                    armed = false;
                    g_snapped = GetTickCount() | 1;
                    g_heading -= (x > 0 ? 1.0f : -1.0f) * config().snap_turn * 0.0174533f;
                }
            }
            else if (fabsf(x) > 0.15f)
            {
                const float t = (fabsf(x) - 0.15f) / 0.85f * (x > 0 ? 1.0f : -1.0f);
                g_heading -= t * config().turn_speed * 0.0174533f * dt;
            }
        }

        // Which way the shots go, one metre long.
        void aim_way(float* d)
        {
            float n = 0;
            for (int j = 0; j < 3; ++j)
            {
                d[j] = g_target[j] - g_pivot[j];
                n += d[j] * d[j];
            }
            n = sqrtf(n);
            if (!g_third || n < 0.05f)
            {
                memcpy(d, g_virtual[1], 12);
                return;
            }
            for (int j = 0; j < 3; ++j)
                d[j] /= n;
        }

        bool control(char* self, char* client)
        {
            const auto original = (bool (*)(char*, char*))kControl;
            const char* const owner = *(const char* const*)(self + kOwner);
            g_player = owner ? *(const char* const*)(owner + kOwnerEntity) : nullptr;
            g_uncontrolled = 0;
            static double last = 0;
            const double now = seconds();
            const float dt = fminf(float(now - last), 0.1f);
            last = now;
            if (!g_on)
                return original(self, client);
            float& yaw = *(float*)(self + kYaw);
            float& pitch = *(float*)(self + kPitch);
            float* const turn = (float*)(client + kTurn);
            float* const step = (float*)(client + kStep);
            // Turns the game makes itself turn the room. Its yaw counts to the
            // right, ours to the left.
            if (!g_have_heading)
                g_heading = -yaw;
            else
                g_heading -= wrap(yaw - g_yaw_written);
            g_have_heading = true;
            turn_by_stick(dt);
            g_heading = wrap(g_heading);
            if (config().room_walk && !g_third)
                room_frame(g_pose.head, g_heading, session_recentres());
            else if (room_stop())
                session_step_in();

            Mat base, gun, aim;
            make_base(base);
            aim_pose(aim);
            mul(aim, base, gun);
            const float fx = -gun[2][0], fy = -gun[2][1], fz = -gun[2][2];
            if (g_third)
            {
                float d[3];
                aim_way(d);
                const float x = g_target[0] - g_pivot[0], y = g_target[1] - g_pivot[1];
                // The nearer to its feet, the less it turns: what is right
                // below is in no direction.
                const float near_ = fmaxf(0.0f, fminf(1.0f, (sqrtf(x * x + y * y) - 0.25f) / 0.75f));
                const float soon = 1 - expf(-dt / 0.04f);
                if (near_ > 0)
                    yaw = wrap(yaw + wrap(atan2f(x, y) - yaw) * (1 - expf(-dt * near_ / 0.04f)));
                // The game's pitch counts downwards. In first person it only
                // bends the body; here the character aims by it. The shots go
                // where they should without it bending double.
                const float down = fminf(-asinf(fmaxf(-1.0f, fminf(1.0f, d[2]))), 1.05f);
                pitch += (down - pitch) * soon;
            }
            else
            {
                if (fx * fx + fy * fy > 0.0004f)
                    yaw = atan2f(fx, fy);
                pitch = asinf(fmaxf(-1.0f, fminf(1.0f, fz)));
            }
            // The game's own turn input is left out: the hand aims.
            const float keep_turn[2] = { turn[0], turn[1] };
            const float keep_step[2] = { step[0], step[2] };
            turn[0] = turn[1] = 0.0f;

            // The stick is meant from the head, the engine takes it from the
            // gun's yaw.
            float ahead = g_heading;
            if (config().move_from_head)
            {
                Mat look;
                mul(g_pose.head, base, look);
                const float lx = -look[2][0], ly = -look[2][1];
                if (lx * lx + ly * ly > 0.0025f)
                    ahead = atan2f(-lx, ly);
            }
            const float d = ahead + yaw, c = cosf(d), s = sinf(d);
            const float right = step[0], front = -step[2];
            step[0] = right * c - front * s;
            step[2] = -(right * s + front * c);
            const bool r = original(self, client);
            turn[0] = keep_turn[0];
            turn[1] = keep_turn[1];
            step[0] = keep_step[0];
            step[2] = keep_step[1];
            g_yaw_written = yaw;
            return r;
        }

        void barrel(float* out)
        {
            if (g_third)
            {
                memcpy(out, g_pivot, 12);
                return;
            }
            // By the hand, not by the recoil.
            float by[3];
            moved(by);
            for (int j = 0; j < 3; ++j)
            {
                out[j] = g_virtual[3][j];
                for (int i = 0; i < 3; ++i)
                    out[j] += (g_hold[i] - by[i] + (kBarrel[i] + by[i]) * config().weapon_size()) *
                              g_virtual[i][j];
            }
        }

        // The upper half of a shot's flags is the player's own group.
        unsigned g_shot_flags = 0x44052A5E;

        // The scripts start the player's shots in front of the camera, which
        // is behind and beside the weapon.
        bool from_barrel(const float* from, const float* to, float (&a)[4], float (&b)[4],
                         unsigned flags)
        {
            const unsigned kind = flags & 0xFFBF;
            if (!g_on || !g_placed || g_sword || (kind != 0x2A1E && kind != 0x0400))
                return false;
            float along = 0, off = 0, n = 0, ahead = 0;
            for (int j = 0; j < 3; ++j)
            {
                const float o = from[j] - g_virtual[3][j], d = to[j] - from[j];
                along += o * g_virtual[1][j];
                ahead += d * g_virtual[1][j];
                off += o * o;
                n += d * d;
            }
            off = sqrtf(fmaxf(off - along * along, 0.0f));
            if (off > 0.2f || along < -0.3f || along > 0.9f || ahead < 0.7f * sqrtf(n))
                return false;
            if (kind == 0x2A1E)
                g_shot_flags = flags;
            float start[3];
            barrel(start);
            if (g_third)
            {
                // To what is pointed at, as far off as the weapon scatters.
                // What stands between the two gets it.
                float d[3];
                aim_way(d);
                n = sqrtf(n);
                for (int j = 0; j < 3; ++j)
                {
                    a[j] = start[j] + d[j] * fmaxf(along, 0.0f);
                    b[j] = a[j] + (to[j] - from[j]) + (d[j] - g_virtual[1][j]) * n;
                }
                a[3] = from[3];
                b[3] = to[3];
                return true;
            }
            for (int j = 0; j < 3; ++j)
            {
                const float by = start[j] - g_virtual[3][j] - along * g_virtual[1][j];
                a[j] = from[j] + by;
                b[j] = to[j] + by;
            }
            a[3] = from[3];
            b[3] = to[3];
            static int left = config().log_traces ? 60 : 0;
            if (left > 0 && kind == 0x2A1E)
            {
                --left;
                log("shot: flags %08X from %.2f %.2f %.2f moved to %.2f %.2f %.2f, off the barrel "
                    "%.1f deg, length %.0f, crosshair at %.2f m", flags, from[0], from[1], from[2],
                    a[0], a[1], a[2], acosf(fminf(1.0f, ahead / sqrtf(n))) * 57.29578f, sqrtf(n),
                    g_reach);
            }
            return true;
        }

        bool trace(void* world, const float* from, const float* to, unsigned flags, void* hit, bool all)
        {
            float a[4], b[4];
            if (from_barrel(from, to, a, b, flags))
                from = a, to = b;
            return ((bool (*)(void*, const float*, const float*, unsigned, void*, bool))kTrace)(
                world, from, to, flags, hit, all);
        }

        unsigned trace_all(void* world, const float* from, const float* to, unsigned flags,
                           void* hits, bool all)
        {
            float a[4], b[4];
            if (from_barrel(from, to, a, b, flags))
                from = a, to = b;
            return ((unsigned (*)(void*, const float*, const float*, unsigned, void*, bool))kTraceAll)(
                world, from, to, flags, hits, all);
        }

        bool g_rayed = false;
        float g_cast = 0;           // to the screen's mesh, in its own units
        float g_glass = 0;          // metres from the barrel to the screen
        DWORD g_glass_at = 0;

        // The hand on a screen in the world is where the middle of the view
        // meets it. The camera is the head's by then: the weapon points.
        void cursor_ray(const char* cam, const float* pixel, float* from, float* to)
        {
            ((void (*)(const char*, const float*, float*, float*))kRay)(cam, pixel, from, to);
            g_rayed = true;
            if (!g_on || !g_placed)
                return;
            barrel(from);
            float d[3];
            aim_way(d);
            for (int j = 0; j < 3; ++j)
                to[j] = from[j] + d[j] * 100.0f;
        }

        // RayCaster::RayCast on the screen's own mesh. It knows how far off the
        // glass is; shots meet something in front of it or behind.
        bool screen_cast(void* mesh, const float* ray, float* hit, float* uv)
        {
            const bool on = ((bool (*)(void*, const float*, float*, float*))kMeshCast)(
                mesh, ray, hit, uv);
            g_cast = on ? hit[3] : 0;
            return on;
        }

        // The screens within reach this frame, and whether the hand is on them.
        struct Screen { const char* it; bool on; DWORD at; };
        Screen g_screens[16];

        bool screen_cursor(char* screen, const float* pixel)
        {
            g_rayed = false;
            g_cast = 0;
            const bool on = ((bool (*)(char*, const float*))kCursor)(screen, pixel);
            if (!g_rayed)
                return on;      // out of reach, no ray was asked for
            Screen* to = g_screens;
            for (Screen& s : g_screens)
                if (s.it == screen)
                {
                    to = &s;
                    break;
                }
                else if (s.at < to->at)
                    to = &s;
            *to = { screen, on, GetTickCount() };
            if (on && g_cast > 0)
            {
                g_glass = g_cast * *(const float*)(screen + kScreenScale);
                g_glass_at = to->at;
            }
            return on;
        }

        unsigned top_of(const char* entity)
        {
            unsigned i = *(const unsigned*)(entity + kNode);
            while (i < node_count() && link(i).parent < node_count())
                i = link(i).parent;
            return i;
        }

        // A console counts as pointed at anywhere in a wide box around it, and
        // the hand shows. In the game that is hardly seen, here it leaves the
        // screen: one with a live screen has to be pointed at there.
        void console_ray(const char* cam, const float* pixel, float* from, float* to,
                         const char* entity)
        {
            cursor_ray(cam, pixel, from, to);
            if (!g_on || !g_placed)
                return;
            bool any = false;
            const DWORD now = GetTickCount();
            for (const Screen& s : g_screens)
                if (s.it && now - s.at <= 200 && top_of(s.it) == top_of(entity))
                {
                    if (s.on)
                        return;
                    any = true;
                }
            if (any)
                for (int j = 0; j < 3; ++j)
                    to[j] = (from[j] += 1e5f) + 1.0f;
        }

        // The entity is in rbx there: passed on as a fifth argument.
        bool hook_console()
        {
            unsigned char code[] = { 0x48, 0x89, 0x5C, 0x24, 0x28,      // mov [rsp+28h], rbx
                                     0xFF, 0x25, 0, 0, 0, 0,            // jmp [rip]
                                     0, 0, 0, 0, 0, 0, 0, 0 };
            void* const to = (void*)console_ray;
            memcpy(code + 11, &to, 8);
            void* const at = VirtualAlloc(nullptr, sizeof(code), MEM_RESERVE | MEM_COMMIT,
                                          PAGE_EXECUTE_READWRITE);
            if (!at)
                return false;
            memcpy(at, code, sizeof(code));
            return patch_call(kConsoleRay, kRay, at);
        }

        // hkpWorld::castRay, as CPhysicsWorld::Trace calls it.
        struct alignas(16) RayIn
        {
            float from[4], to[4];
            BYTE use_filter, pad[3];
            unsigned filter;
            void* user;
        };
        struct alignas(16) RayOut
        {
            float normal[4];
            float fraction;
            int key[11];
            void* a;
            void* pad;
            void* body;
            int more[18];
        };

        // Metres along the barrel to what a shot would hit.
        float reach()
        {
            const float far_away = 150.0f;
            // The game's world is a CPhysicsWorld first of all.
            void* const world = *kWorld ? *(void**)(*kWorld + 0x10) : nullptr;
            if (!world)
                return 10.0f;
            RayIn in{};
            RayOut out{};
            float start[3];
            barrel(start);
            // His eyes are inside him.
            const float skip = g_third ? 0.35f : 0.0f;
            float d[3];
            aim_way(d);
            for (int i = 0; i < 3; ++i)
            {
                start[i] += skip * d[i];
                in.from[i] = start[i];
                in.to[i] = start[i] + d[i] * far_away;
            }
            in.use_filter = 1;
            in.filter = g_shot_flags | 0x10000;
            out.fraction = 1.0f;
            out.key[0] = out.key[3] = -1;
            ((void (*)(void*, const RayIn*, RayOut*))kCastRay)(world, &in, &out);
            return fmaxf(out.fraction * far_away + skip, 0.3f);
        }

        // Layers: loose and led rag dolls, player, attached rag doll,
        // character, what is attached to it, its rag doll, a dead one's.
        const unsigned kCharacters = 1u << 1 | 1u << 2 | 1u << 8 | 1u << 9 | 1u << 10 | 1u << 13 | 1u << 14 |
                                     1u << 18 | 1u << 30;
        const size_t kFilterInfo = 0x2C;

        // For third_person.h. Goes on through what does not count: everybody
        // if only walls do, else just the player's own character.
        float third_cast(const float from[3], const float to[3], bool who, float* up)
        {
            if (up)
                *up = 0;
            void* const world = *kWorld ? *(void**)(*kWorld + 0x10) : nullptr;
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
                ((void (*)(void*, const RayIn*, RayOut*))kCastRay)(world, &in, &out);
                if (out.fraction >= 1)
                    return 1.0f;
                const float at = done + (1 - done) * out.fraction;
                // hkpCollidable's filter; its lowest bits are the layer.
                const unsigned layer = out.body
                    ? *(const unsigned*)((const char*)out.body + kFilterInfo) & 31 : 0;
                bool through = (kCharacters >> layer & 1) != 0;
                if (through && who)
                {
                    const float x = from[0] + (to[0] - from[0]) * at - g_pivot[0],
                                y = from[1] + (to[1] - from[1]) * at - g_pivot[1],
                                z = from[2] + (to[2] - from[2]) * at - g_pivot[2];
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

        // Something to stand on, no further down than one would jump.
        bool ground(const float* at)
        {
            void* const world = *kWorld ? *(void**)(*kWorld + 0x10) : nullptr;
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
            out.key[0] = out.key[3] = ~0u;
            ((void (*)(void*, const RayIn*, RayOut*))kCastRay)(world, &in, &out);
            return out.fraction < 1.0f;
        }

        void* g_character = nullptr;

        const float* place_of(void* character)
        {
            return ((const float* (*)(void*))kGetPlace)(character);
        }

        // Under the feet: a lift, or anything else with a speed.
        bool on_moving_ground(const float* at)
        {
            void* const world = *kWorld ? *(void**)(*kWorld + 0x10) : nullptr;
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
                ((void (*)(void*, const RayIn*, RayOut*))kCastRay)(world, &in, &out);
                if (out.fraction >= 1.0f || !out.body)
                    return false;
                const char* const hit = (const char*)out.body;
                if (kCharacters >> (*(const unsigned*)(hit + kFilterInfo) & 31) & 1)
                {
                    z += (to - z) * out.fraction - 0.02f;
                    continue;
                }
                // It is a part of its hkpRigidBody and says where that begins.
                const int start = *(const signed char*)(hit + 0x20);
                if (start != -0x20)
                    return false;
                const float* const v = (const float*)(hit + start + 0x230);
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

        void set_speed(void* character, const float* speed, float dt)
        {
            alignas(16) float v[4];
            memcpy(v, speed, sizeof(v));
            // The time that passes in this frame's steps.
            const float* const world = (const float*)*kWorld;
            const float stretch = world[0xAC / 4];
            g_character = character;
            g_walked_at = GetTickCount64();
            room_push(v, place_of(character), stretch > 0.01f ? world[0x9C / 4] / stretch : 0,
                      ground);
            ((void (*)(void*, const float*, float))kSetSpeed)(character, v, dt);
        }

        // Its place is that of its feet; the middle and the size are its shape's.
        void foe(void* character)
        {
            const float* const p = place_of(character);
            float at[3] = { p[0], p[1], p[2] + 0.9f }, half[2] = { 0.4f, 0.9f };
            const char* const body = *(const char* const*)((const char*)character + 0x20);
            const char* const shape = body ? *(const char* const*)(body + 0x20) : nullptr;
            if (shape && *(const uintptr_t*)shape == kListShape)
            {
                const float* const extent = (const float*)(shape + 0x50);
                const float* const middle = (const float*)(shape + 0x60);
                if (extent[2] > 0.05f && extent[2] < 20)
                {
                    at[2] = p[2] + middle[2];
                    half[0] = fmaxf(extent[0], extent[1]);
                    half[1] = extent[2];
                }
            }
            third_foe(character, at, half);
        }

        const float* get_speed(void* character)
        {
            const float* const v = ((const float* (*)(void*))kGetSpeed)(character);
            if (character != g_character)
            {
                // Everybody else that walks or flies comes by here too.
                if (g_third)
                    foe(character);
                return v;
            }
            alignas(16) static float own[4];
            room_result(place_of(character), v, own);
            return own;
        }

        const float kFurther = 0.6f;    // metres along the blade

        // The game looks whether the blade touches anything once a frame, in
        // the part of its animation where it cuts. The arm was there a quarter
        // of a second before: the blade goes along the way it took.
        unsigned cut(void* shape, float* quat, float* pos, unsigned flags)
        {
            const auto original = (unsigned (*)(void*, float*, float*, unsigned))kTouch;
            if (!g_on || !g_placed || g_third || !g_sword || GetTickCount64() < g_played)
                return original(shape, quat, pos, flags);
            float d = 0;
            for (int j = 0; j < 3; ++j)
                d += (pos[j] - g_held[3][j]) * (pos[j] - g_held[3][j]);
            if (d > 4.0f)
                return original(shape, quat, pos, flags);   // another's
            Mat blade, inv, rel, at;
            local(pos, quat, blade);
            rigid_inverse(g_held, inv);
            mul(blade, inv, rel);
            if (g_path_end - g_path_next > kPath)
                g_path_next = g_path_end - kPath;
            // Twice each: where it was, and further out. The game's own swings
            // reach further than an arm does.
            for (int n = 0; n < 4; ++n)
            {
                if (g_path_next >= g_path_end)
                    return n ? 0 : original(shape, quat, pos, flags);
                const Mat& was = g_path[g_path_next % kPath];
                mul(rel, was, at);
                if (n & 1)
                {
                    ++g_path_next;
                    for (int j = 0; j < 3; ++j)
                        at[3][j] += kFurther * was[1][j];
                }
                float q[4], p[4] = { at[3][0], at[3][1], at[3][2], 0 };
                to_quat(at, q);
                const unsigned hits = original(shape, q, p, flags);
                if (hits)
                    return hits;
            }
            return 0;
        }
    }

    void hands_before_camera(const char* camera, const ReduxView& pose)
    {
        static double last = 0;
        const double now = seconds();
        const float dt = fminf(float(now - last), 0.1f);
        const bool fresh = dt > 0.002f;     // the game updates it twice a frame
        if (fresh)
            last = now;
        if (!config().controls)
            return;
        const bool third = third_person() != FirstPerson;
        if (third != g_third)
        {
            let_go(third ? "to be seen from outside" : "back behind its eyes");
            g_third = third;
            g_steady = g_eye;
        }
        // From outside the head can point as well.
        if (!pose.valid || (!pose.hand_valid[gun_hand()] && !third))
        {
            let_go("controller not tracked");
            return;
        }
        if (g_uncontrolled < 1000)
            ++g_uncontrolled;
        if (g_uncontrolled > 8 || !g_player)
        {
            let_go("the player is not in control");
            return;
        }
        g_pose = pose;
        if (third)
        {
            if (!pose.hand_valid[gun_hand()])
                memcpy(g_pose.hand[gun_hand()], pose.head, sizeof(Mat));
            view_scale(g_pose, third_scale());
        }
        // The camera hangs on a mesh for shaking, that on the attachment.
        const unsigned count = node_count();
        unsigned head = *(const unsigned*)(camera + kNode), body = ~0u;
        for (int n = 0; n < 16 && head < count; ++n)
        {
            const unsigned up = link(head).parent;
            if (up >= count)
                break;
            if (link(up).parent >= count)
            {
                body = up;
                break;
            }
            head = up;
        }
        if (body == ~0u || entity(body) != g_player || !skinned(body))
        {
            let_go("not the player's own view");
            return;
        }
        char* const skeleton = *(char* const*)(entity(body) + kSkeleton);
        if (!g_on || head != g_head.index || body != g_body || skeleton != g_skeleton)
        {
            let_go("another player");
            const unsigned gun = skeleton ? find_attachment(skeleton, "right_weapon") : ~0u;
            if (gun >= count || link(gun).parent != body)
            {
                static bool said = false;
                if (!said)
                    log("hands: no place for a weapon on this player");
                said = true;
                return;
            }
            g_head.index = head;
            g_gun.index = g_scaled = gun;
            g_body = body;
            g_skeleton = skeleton;
            g_back = find_attachment(skeleton, "Spine1_att");
            g_head.read();
            g_gun.read();
            g_steady = g_eye = g_stand = eye_height(0, true);
            log("hands: on, body node %u, camera's %u at %.2f, weapon's %u", body, head, g_eye, gun);
            // From the next step on: there is no heading yet.
            g_on = true;
            return;
        }
        if (!g_have_heading)
            return;
        find_gauge();
        look_at_weapon();
        g_head.read();
        g_gun.read();
        if (fresh)
            learn(dt);
        // Jumping, landing: the game's own height, a little evened out.
        if (fresh)
        {
            float want = eye_height(dt, false);
            // The animation of an attack with the sword throws the head about.
            const ULONGLONG ms = GetTickCount64();
            if (g_sword && (ms < g_swing + 900 || ms < g_played))
                want = g_stand;
            else
                g_stand += (want - g_stand) * fminf(dt, 1.0f);
            g_eye += (want - g_eye) * fminf(dt / 0.05f, 1.0f);
        }
        walk_body();
        if (g_third && fresh)
        {
            const float* const b = (const float*)(node(g_body) + kLocalPos);
            // Ducking takes it along, bending to aim hardly.
            g_steady += (g_eye - g_steady) * fminf(dt / 0.4f, 1.0f);
            const float eyes[3] = { b[0], b[1], b[2] + g_steady };
            memcpy(g_pivot, eyes, sizeof(g_pivot));
            third_seat(eyes, g_heading, dt, session_recentres(), third_cast, g_seat);
            Mat point;
            mul(g_pose.hand[gun_hand()], g_seat, point);
            third_target(point, eyes, third_cast, g_target);
        }
        place();
        touch(g_head.index);
        touch(g_gun.index);
        show_body(fresh ? dt : 0);
        if (fresh)
        {
            if (!g_third)
                watch_sword(dt);
            g_reach = GetTickCount() - g_glass_at <= 100 ? g_glass : reach();
        }
    }

    bool hands_base(Mat base)
    {
        if (!g_on || !g_placed)
            return false;
        if (g_third)
            memcpy(base, g_seat, sizeof(Mat));
        else
            make_base(base);
        return true;
    }

    bool hands_third() { return g_on && g_third; }

    void view_scale(ReduxView& v, float scale)
    {
        for (int j = 0; j < 3; ++j)
        {
            v.head[3][j] *= scale;
            for (int h = 0; h < 2; ++h)
            {
                v.eye[h][3][j] *= scale;
                v.hand[h][3][j] *= scale;
                v.point[h][3][j] *= scale;
                v.palm[h][3][j] *= scale;
            }
        }
    }

    bool hands_aim(float point[3])
    {
        if (!g_on || !g_placed)
            return false;
        // The crosshair is where the player points, also when the character
        // cannot see or hit that from where it stands. On a screen in the
        // world it lies on the glass.
        if (g_third && GetTickCount() - g_glass_at > 100)
        {
            memcpy(point, g_target, 12);
            return true;
        }
        float d[3];
        aim_way(d);
        barrel(point);
        for (int i = 0; i < 3; ++i)
            point[i] += d[i] * g_reach;
        return true;
    }

    void palm_on_gun(int hand, float out[3])
    {
        // Measured on the game's own hand, see body_frame. The sword stands
        // steeper than the hand points.
        const float a = g_sword ? config().sword_pitch * 0.0174533f : 0;
        const float along = 0.005f, up = g_sword ? -0.004f : 0.056f;
        out[0] = hand ? 0.028f : -0.028f;
        out[1] = cosf(a) * along - sinf(a) * up;
        out[2] = sinf(a) * along + cosf(a) * up;
    }

    void barrel_point(const Mat hand, float ahead, float above, float out[3])
    {
        // `ahead` counts from a gun_y's length behind the hand, as in the
        // first game, where that is the game's eye point.
        float by[3];
        moved(by);
        for (int j = 0; j < 3; ++j)
            out[j] = hand[3][j] + config().weapon_size() * (
                     (kBarrel[0] + by[0]) * hand[0][j] +
                     (kBarrel[2] + by[2] + above) * hand[1][j] -
                     (ahead - kBarrelStart + kBarrel[1] + by[1]) * hand[2][j]);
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

    unsigned long hands_snapped() { return g_snapped; }

    bool hands_on() { return g_on && g_have_heading; }

    bool hands_sword() { return g_on && g_sword; }

    bool hands_body(const char* mesh)
    {
        return g_on && *(const unsigned*)(mesh + kNode) == g_body;
    }

    // Drawing the sword waves its sheath about before the player's face, and
    // the body it hangs on turns with the hand.
    bool hands_sheath(const char* mesh)
    {
        const unsigned i = *(const unsigned*)(mesh + kNode);
        return g_on && g_back < node_count() && i < node_count() && link(i).parent == g_back;
    }

    bool hands_swing() { return GetTickCount64() < g_swing; }

    // An attack by the trigger is shown as the game animates it.
    void hands_attack()
    {
        if (g_sword && GetTickCount64() >= g_swing)
            g_played = GetTickCount64() + 900;
    }

    bool hands_install()
    {
        if (*(uintptr_t*)kControlSlot != kControl)
        {
            log("hands: not the expected table, left alone");
            return false;
        }
        for (const uintptr_t at : kUpdateCalls)
            if (!patch_call(at, kUpdate, (void*)attachments))
                return false;
        for (const uintptr_t at : kUpdateOneCalls)
            if (!patch_call(at, kUpdateOne, (void*)attachment))
                return false;
        for (const uintptr_t at : kTraceAllCalls)
            if (!patch_call(at, kTraceAll, (void*)trace_all))
                return false;
        for (const uintptr_t at : kChildCalls)
            if (!patch_call(at, kChild, (void*)child_worked))
                return false;
        for (const uintptr_t at : kSingleCalls)
            if (!patch_call(at, kSingle, (void*)single_worked))
                return false;
        if (!patch_call(kParentCall, kParent, (void*)parent_worked))
            return false;
        if (!patch_call(kSetSpeedCall, kSetSpeed, (void*)set_speed) ||
            !patch_call(kGetSpeedCall, kGetSpeed, (void*)get_speed))
            return false;
        for (const uintptr_t at : kRayCalls)
            if (!patch_call(at, kRay, (void*)cursor_ray))
                return false;
        return hook_console() && patch_call(kMeshCastCall, kMeshCast, (void*)screen_cast) &&
               patch_call(kCursorCall, kCursor, (void*)screen_cursor) &&
               patch_call(kTraceCall, kTrace, (void*)trace) &&
               patch_call(kTouchCall, kTouch, (void*)cut) &&
               patch_pointer(kControlSlot, (void*)control);
    }
}
