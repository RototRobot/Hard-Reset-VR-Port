// The weapon in the player's hand.
//
// The camera and the weapon both hang on the player's animated body, on its
// attachments `camera_attachment` and `right_weapon`. We move the first to
// where the hand is and the second along with it: the shots, the flashlight
// and what the scripts take from the camera all go with the hand, and what
// the animation does to the weapon (recoil, reloading, drawing it) stays.
// The headset's own view is then taken from the body's place, see camera.cpp.

#include "redux.h"

#include "../common/config.h"
#include "../common/log.h"

#include <windows.h>
#include <cmath>
#include <cstring>

namespace hrvr
{
    namespace
    {
        char** const kNodes = (char**)0x140CC1FF8;      // GTransformManager
        char** const kWorld = (char**)0x140CC2000;      // GWorld
        const size_t kNodeList = 8, kLinks = 0x18, kCount = 0x20, kEntities = 0x38;
        const size_t kNodeSize = 0xA0, kLocalPos = 0x80, kLocalQuat = 0x90;
        const uintptr_t kInvalidate = 0x1401BEEB0;      // InvalidateRecursiveMT

        // CEntity, CEntitySkinnedMesh, CAnimAnimatedSkeleton, CAnimAttachment.
        const size_t kNode = 0x34, kSkeleton = 0xF8, kAttachments = 0x20, kAttachment = 0x70,
                     kAttachmentNode = 0x60, kUseFov = 0xA9;
        const uintptr_t kSkinnedMesh = 0x14086BF58;

        // CAnimAnimatedSkeleton::UpdateAttachments and those who call it for
        // what is in play.
        const uintptr_t kUpdate = 0x14038BA20;
        const uintptr_t kUpdateCalls[3] = { 0x1401D1B98, 0x14022324F, 0x140223718 };

        // The same for a single one, when somebody asks where it is.
        const uintptr_t kUpdateOne = 0x14038CE80;
        const uintptr_t kUpdateOneCalls[9] = {
            0x1402243F5, 0x140224406, 0x1402247E7, 0x1402248C9, 0x14038A75D,
            0x14038A79B, 0x14038AB15, 0x14038AC35, 0x14038DDB6 };

        // CPlayerMoveBehavior::PlayerControl(client): heading and pitch, and
        // what the player's input asks for in this step.
        const uintptr_t kControlSlot = 0x14087F188, kControl = 0x1403D9060;
        const size_t kOwner = 8, kOwnerEntity = 0x10, kYaw = 0xC0, kPitch = 0xC4;
        const size_t kTurn = 0x1B0A0, kStep = 0x1B0AC;  // pitch, yaw; right, up, back

        // CPhysicsWorld::Trace, to the first hit and to all, as the scripts use it.
        const uintptr_t kTrace = 0x140199020, kTraceAll = 0x140199170;
        const uintptr_t kTraceCall = 0x1404E72A3;
        const uintptr_t kTraceAllCalls[2] = { 0x14043FEC5, 0x1404402B5 };
        const uintptr_t kCastRay = 0x140616E90;         // hkpWorld::castRay
        // CCollisionPhantom::CheckCollisions, for a shape on a mesh's attachment.
        const uintptr_t kTouchCall = 0x14044167E, kTouch = 0x140779BE0;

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
        char* g_skeleton = nullptr;     // the body's
        const char* g_player = nullptr; // the player's entity
        const char* g_weapon = nullptr; // the mesh in the hand
        bool g_sword = false;
        bool g_on = false, g_placed = false, g_have_heading = false;
        unsigned g_uncontrolled = 0;    // camera updates since the player moved
        ReduxView g_pose{};
        Mat g_virtual;                  // the camera's attachment, as placed
        Mat g_held;                     // the weapon's
        float g_heading = 0, g_yaw_written = 0, g_eye = 1.67f;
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

        // The headset's frame in the world: level, at the player's eyes.
        void make_base(Mat base)
        {
            const float s = sinf(g_heading), c = cosf(g_heading);
            const float* b = (const float*)(node(g_body) + kLocalPos);
            const Mat m = { { c, s, 0, 0 }, { 0, 0, 1, 0 }, { s, -c, 0, 0 },
                            { b[0], b[1], b[2] + g_eye, 1 } };
            memcpy(base, m, sizeof(m));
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

        // Puts the camera and the weapon at the hand, the gauge by the head.
        void place()
        {
            g_head.read();
            g_gun.read();
            Mat base, body, hand, m, inv;
            make_base(base);
            mul(g_pose.hand[gun_hand()], base, hand);
            to_node_axes(hand);
            memcpy(g_virtual, hand, sizeof(hand));
            for (int j = 0; j < 3; ++j)
                for (int i = 0; i < 3; ++i)
                    g_virtual[3][j] -= g_hold[i] * hand[i][j];

            const char* const b = node(g_body);
            local((const float*)(b + kLocalPos), (const float*)(b + kLocalQuat), body);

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
                mul(m, g_virtual, g_held);
            }
            set_node(g_gun, g_held, body);
            set_node(g_head, g_virtual, body);
            g_placed = true;

            if (g_gauge.index >= node_count() || link(g_gauge.index).parent != g_head.index)
                return;
            g_gauge.read();
            // By the head: its place and heading, but always upright.
            Mat look, want;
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
            local(g_gauge.pos, g_gauge.quat, m);
            if (config().left_handed)
                m[3][0] = -m[3][0];     // not behind the weapon
            mul(m, upright, want);
            set_node(g_gauge, want, g_virtual);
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
                }
            }
            g_on = g_placed = g_have_heading = false;
            g_head = g_gun = g_gauge = Slot();
            g_skeleton = nullptr;
            g_weapon = nullptr;
            g_sword = false;
            g_body = ~0u;
        }

        // The dial with health and ammunition, at the lower left.
        void find_gauge()
        {
            const unsigned count = node_count();
            if (g_gauge.index < count && link(g_gauge.index).parent == g_head.index)
                return;
            g_gauge = Slot();
            for (unsigned i = link(g_head.index).child, n = 0; i < count && n < 64; i = link(i).next, ++n)
            {
                const float* p = (const float*)(node(i) + kLocalPos);
                if (skinned(i) && p[0] > -0.6f && p[0] < -0.1f && p[1] > 0.15f && p[1] < 0.9f &&
                    p[2] > -0.6f && p[2] < 0.0f)
                {
                    g_gauge.index = i;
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
                tip[j] = h[3][j] + 0.9f * (sinf(a) * h[1][j] - cosf(a) * h[2][j]);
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
                    g_heading -= (x > 0 ? 1.0f : -1.0f) * config().snap_turn * 0.0174533f;
                }
            }
            else if (fabsf(x) > 0.15f)
            {
                const float t = (fabsf(x) - 0.15f) / 0.85f * (x > 0 ? 1.0f : -1.0f);
                g_heading -= t * config().turn_speed * 0.0174533f * dt;
            }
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

            Mat base, gun;
            make_base(base);
            mul(g_pose.hand[gun_hand()], base, gun);
            const float fx = -gun[2][0], fy = -gun[2][1], fz = -gun[2][2];
            if (fx * fx + fy * fy > 0.0004f)
                yaw = atan2f(fx, fy);
            pitch = asinf(fmaxf(-1.0f, fminf(1.0f, fz)));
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

        // Ahead of the grip, on the barrel.
        const float kBarrel[3] = { 0.0f, 0.25f, 0.06f };

        void barrel(float* out)
        {
            // By the hand, not by the recoil.
            for (int j = 0; j < 3; ++j)
            {
                out[j] = g_virtual[3][j];
                for (int i = 0; i < 3; ++i)
                    out[j] += (g_hold[i] + kBarrel[i]) * g_virtual[i][j];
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
            for (int i = 0; i < 3; ++i)
            {
                in.from[i] = start[i];
                in.to[i] = start[i] + g_virtual[1][i] * far_away;
            }
            in.use_filter = 1;
            in.filter = g_shot_flags | 0x10000;
            out.fraction = 1.0f;
            out.key[0] = out.key[3] = -1;
            ((void (*)(void*, const RayIn*, RayOut*))kCastRay)(world, &in, &out);
            return fmaxf(out.fraction * far_away, 0.3f);
        }

        const float kFurther = 0.6f;    // metres along the blade

        // The game looks whether the blade touches anything once a frame, in
        // the part of its animation where it cuts. The arm was there a quarter
        // of a second before: the blade goes along the way it took.
        unsigned cut(void* shape, float* quat, float* pos, unsigned flags)
        {
            const auto original = (unsigned (*)(void*, float*, float*, unsigned))kTouch;
            if (!g_on || !g_placed || !g_sword || GetTickCount64() < g_played)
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
        if (!pose.valid || !pose.hand_valid[gun_hand()])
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
            g_gun.index = gun;
            g_body = body;
            g_skeleton = skeleton;
            g_head.read();
            g_gun.read();
            g_eye = g_head.pos[2];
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
        // Crouching, landing: the game's own height, a little evened out.
        if (fresh)
            g_eye += (g_head.pos[2] - g_eye) * fminf(dt / 0.05f, 1.0f);
        place();
        touch(g_head.index);
        touch(g_gun.index);
        if (fresh)
        {
            watch_sword(dt);
            g_reach = reach();
        }
    }

    bool hands_base(Mat base)
    {
        if (!g_on || !g_placed)
            return false;
        make_base(base);
        return true;
    }

    bool hands_aim(float point[3])
    {
        if (!g_on || !g_placed)
            return false;
        barrel(point);
        for (int i = 0; i < 3; ++i)
            point[i] += g_virtual[1][i] * g_reach;
        return true;
    }

    bool hands_on() { return g_on && g_have_heading; }

    bool hands_sword() { return g_on && g_sword; }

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
        return patch_call(kTraceCall, kTrace, (void*)trace) &&
               patch_call(kTouchCall, kTouch, (void*)cut) &&
               patch_pointer(kControlSlot, (void*)control);
    }
}
