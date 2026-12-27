// The player's own body: only the hands, or all of it but the head. The game
// animates it for others to see, with the gun held where its own aim is. Here
// the back stands upright under the headset, the arms reach for the
// controllers and the fingers keep what the animation does with the gun. The
// picture and the shadows get their own copies of the bones.

#include "redux.h"
#include "../vr/two_hands.h"

#include "../common/config.h"
#include "../common/log.h"

#include <windows.h>
#include <cmath>
#include <cstdio>
#include <cstring>

namespace hrvr
{
    namespace
    {
        // CEntitySkinnedMesh and its CAnimSkinnedMeshRes.
        const size_t kRes = 0x88, kMatrixCount = 0x90, kMatrices = 0x98, kBuffer = 0xA0,
                     kChunks = 0xA8, kChunkCount = 0xB0, kSkeleton = 0xF8, kEntitySize = 0x140;
        const size_t kResChunks = 0x40, kChunkSize = 0x40, kResBind = 0xC8, kResBindCount = 0xD0;
        // CAnimAnimatedSkeleton, CAnimAttachment, hkaPose, hkaSkeleton.
        const size_t kPose = 8, kAttachments = 0x20, kAttachment = 0x70, kAttachmentBone = 0x10,
                     kAttachmentPlace = 0x20, kModelPose = 0x18, kParents = 0x18, kBones = 0x28,
                     kReference = 0x38;
        const uintptr_t kSync = 0x1406FE890;        // hkaPose::getSyncedPoseModelSpace
        const uintptr_t kToMatrix = 0x1400BC590;    // HavokTransformToMatrix
        const uintptr_t kUpload = 0x140226920;      // CEntitySkinnedMesh::UpdateConstantBuffer
        const uintptr_t kMakeBuffer = 0x14013F9F0;  // CRender::CreateConstantBufferObject
        void* const kRender = (void*)0x140D67CD0;

        const int kMost = 128;
        const float kPalm[2] = { 0.085f, 0.02f };   // its middle, along the hand and out
        enum Part : unsigned char { Other, Upright, Arm, Fingers, Thumb, Index, Cuff };
        enum { Shoulder, UpperArm, ForeArm, Hand, Slot, ArmRoll, ElbowRoll, Roll1, Roll2,
               HandRoll, ShoulderRoll, kJoints };

        const char* g_known = nullptr;  // the skeleton these are of
        int g_bones = 0;
        int g_joint[2][kJoints];        // left, right
        int g_head_bone, g_neck_bone, g_weapon_bone;
        int g_twin[kMost];              // the same bone on the other side
        Part g_part[kMost];
        signed char g_side[kMost];
        const char* g_weapon_place = nullptr;

        alignas(16) Mat g_ref[kMost];   // at rest, to the parent
        alignas(16) Mat g_from[kMost];  // as animated, to the model
        Mat g_to[kMost];                // as shown, to the world
        float g_shown[kMost * 12], g_cast[kMost * 12];
        unsigned short g_shown_buffer = 0, g_cast_buffer = 0, g_visible[16];
        int g_visible_count = 0;
        const char* g_entity = nullptr;
        bool g_ready = false, g_turning = false;
        float g_facing = 0, g_last_heading = 0, g_last_at[2];

        float dot(const float* a, const float* b) { return a[0] * b[0] + a[1] * b[1] + a[2] * b[2]; }
        void cross(const float* a, const float* b, float* out)
        {
            const float r[3] = { a[1] * b[2] - a[2] * b[1], a[2] * b[0] - a[0] * b[2],
                                 a[0] * b[1] - a[1] * b[0] };
            memcpy(out, r, sizeof(r));
        }
        float unit(float* v)
        {
            const float n = sqrtf(dot(v, v));
            for (int j = 0; j < 3; ++j)
                v[j] /= fmaxf(n, 1e-6f);
            return n;
        }

        // Right angles again after a mix of two turns.
        void straighten(Mat m)
        {
            unit(m[0]);
            const float d = dot(m[1], m[0]);
            for (int j = 0; j < 3; ++j)
                m[1][j] -= d * m[0][j];
            unit(m[1]);
            cross(m[0], m[1], m[2]);
        }

        void blend(const Mat a, const Mat b, float t, Mat out)
        {
            for (int i = 0; i < 4; ++i)
                for (int j = 0; j < 4; ++j)
                    out[i][j] = a[i][j] + (b[i][j] - a[i][j]) * t;
            straighten(out);
        }

        // What `m` is from `parent`, moved along to where that is now.
        void carry(const Mat m, const Mat parent, const Mat now, Mat out)
        {
            Mat inv, rel;
            rigid_inverse(parent, inv);
            mul(m, inv, rel);
            mul(rel, now, out);
        }

        const char* bone_name(const char* skeleton, int i)
        {
            const uintptr_t s = *(const uintptr_t*)(*(const char* const*)(skeleton + kBones) + i * 16);
            return (const char*)(s & ~uintptr_t(1));
        }

        int find(const char* skeleton, const char* name)
        {
            for (int i = 0; i < g_bones; ++i)
                if (!strcmp(bone_name(skeleton, i), name))
                    return i;
            return -1;
        }

        // The names and what each bone is for. False: not the body we know.
        bool learn(const char* skeleton, const char* animated)
        {
            if (g_known == skeleton)
                return g_bones > 0;
            g_known = skeleton;
            g_bones = *(const int*)(skeleton + kBones + 8);
            if (g_bones <= 0 || g_bones > kMost)
            {
                g_bones = 0;
                return false;
            }
            static const char* const kNames[kJoints] = {
                "Shoulder", "Arm", "ForeArm", "Hand", "HandSlot", "ArmAuxRoll", "ElbowRoll",
                "ForeArmAuxRoll1", "ForeArmAuxRoll2", "HandRoll", "ShoulderRoll" };
            bool ok = true;
            char name[64];
            for (int s = 0; s < 2; ++s)
                for (int j = 0; j < kJoints; ++j)
                {
                    sprintf_s(name, "%s%s", s ? "Right" : "Left", kNames[j]);
                    g_joint[s][j] = find(skeleton, name);
                    ok = ok && g_joint[s][j] >= 0;
                }
            g_head_bone = find(skeleton, "Head");
            g_neck_bone = find(skeleton, "Neck");
            const short* const up = *(const short* const*)(skeleton + kParents);
            for (int i = 0; i < g_bones; ++i)
            {
                const char* const n = bone_name(skeleton, i);
                const bool left = !strncmp(n, "Left", 4), right = !strncmp(n, "Right", 5);
                g_side[i] = left ? 0 : right ? 1 : -1;
                g_twin[i] = i;
                g_part[i] = !strncmp(n, "Spine", 5) || !strcmp(n, "Neck") || !strcmp(n, "Head")
                                ? Upright : Other;
                ok = ok && up[i] < i;
                if (!left && !right)
                    continue;
                sprintf_s(name, "%s%s", left ? "Right" : "Left", n + (left ? 4 : 5));
                const int twin = find(skeleton, name);
                if (twin >= 0)
                    g_twin[i] = twin;
                ok = ok && twin >= 0;
                for (int j = 0; j < kJoints; ++j)
                    if (g_joint[right][j] == i)
                        g_part[i] = j == Shoulder ? Upright : j == HandRoll ? Cuff : Arm;
                if (up[i] >= 0 && g_part[i] == Other &&
                    (up[i] == g_joint[right][Hand] || g_part[up[i]] >= Fingers))
                    g_part[i] = strstr(n, "Thumb") ? Thumb : strstr(n, "Index") ? Index : Fingers;
            }
            g_weapon_place = nullptr;
            const char* a = *(const char* const*)(animated + kAttachments);
            const unsigned count = *(const unsigned*)(animated + kAttachments + 8);
            for (unsigned i = 0; i < count; ++i, a += kAttachment)
            {
                const char* const text = *(const char* const*)(a + 8);
                const char* const s = text ? *(const char* const*)(text + 0x10) : nullptr;
                if (s && !strcmp(s, "right_weapon"))
                {
                    g_weapon_place = a + kAttachmentPlace;
                    g_weapon_bone = *(const int*)(a + kAttachmentBone);
                }
            }
            ok = ok && g_head_bone >= 0 && g_neck_bone >= 0 && g_weapon_place && g_weapon_bone == g_joint[1][Slot];
            const char* const rest = *(const char* const*)(skeleton + kReference);
            ok = ok && *(const int*)(skeleton + kReference + 8) >= g_bones;
            for (int i = 0; ok && i < g_bones; ++i)
                ((void (*)(void*, const void*))kToMatrix)(g_ref[i], rest + i * 48);
            log("body: %d bones, %s", g_bones, ok ? "all known" : "not the ones we know");
            if (!ok)
                g_bones = 0;
            return ok;
        }

        // Mirrored: what one side does, the other does.
        void swap_sides()
        {
            static Mat was[kMost];
            memcpy(was, g_from, sizeof(Mat) * g_bones);
            for (int i = 0; i < g_bones; ++i)
            {
                const int s = g_side[i];
                if (s < 0 || (g_part[i] == Other) || g_twin[i] == i)
                    continue;
                // The bones lie the same way but for their own z; the body is
                // the same left and right of x = 0.
                memcpy(g_from[i], was[g_twin[i]], sizeof(Mat));
                for (int j = 0; j < 3; ++j)
                    g_from[i][2][j] = -g_from[i][2][j];
                for (int r = 0; r < 4; ++r)
                    g_from[i][r][0] = -g_from[i][r][0];
            }
        }

        // From the shoulder to a hand that is where it is.
        void reach(int s, const float* outwards, const float* ahead)
        {
            const int* const b = g_joint[s];
            const Mat& hand = g_to[b[Hand]];
            const float* const from = g_to[b[UpperArm]][3];
            float u0[3], f0[3], n0[3], to[3], pole[3];
            for (int j = 0; j < 3; ++j)
            {
                u0[j] = g_from[b[ForeArm]][3][j] - g_from[b[UpperArm]][3][j];
                f0[j] = g_from[b[Hand]][3][j] - g_from[b[ForeArm]][3][j];
                to[j] = hand[3][j] - from[j];
                // Elbows hang down, a little out and back.
                pole[j] = outwards[j] * 0.5f - ahead[j] * 0.35f - (j == 2 ? 1.0f : 0.0f);
            }
            float upper = unit(u0), fore = unit(f0);
            cross(u0, f0, n0);
            unit(n0);
            const float far_off = unit(to);
            // An arm that is too short is made longer.
            const float longer = fmaxf(1.0f, far_off / ((upper + fore) * 0.998f));
            upper *= longer;
            fore *= longer;
            const float d = fmaxf(far_off, fabsf(upper - fore) + 0.01f);
            const float along = (upper * upper - fore * fore + d * d) / (2 * d);
            const float aside = sqrtf(fmaxf(upper * upper - along * along, 0));
            const float k = dot(pole, to);
            for (int j = 0; j < 3; ++j)
                pole[j] -= k * to[j];
            unit(pole);
            float elbow[3], u1[3], f1[3], n1[3];
            for (int j = 0; j < 3; ++j)
            {
                elbow[j] = from[j] + to[j] * along + pole[j] * aside;
                u1[j] = elbow[j] - from[j];
                f1[j] = hand[3][j] - elbow[j];
            }
            unit(u1);
            unit(f1);
            cross(to, pole, n1);        // the side the elbow bends to
            for (int j = 0; j < 3; ++j)
                n1[j] = -n1[j];
            unit(n1);
            const auto turn = [](const Mat bone, const float* d0, const float* m0, const float* d1,
                                 const float* m1, const float* at, Mat out)
            {
                Mat a{}, c{}, r;
                memcpy(a[0], d0, 12);
                memcpy(a[1], m0, 12);
                memcpy(c[0], d1, 12);
                memcpy(c[1], m1, 12);
                a[3][3] = c[3][3] = 1;
                straighten(a);
                straighten(c);
                Mat inv;
                rigid_inverse(a, inv);
                mul(bone, inv, r);
                mul(r, c, out);
                memcpy(out[3], at, 12);
            };
            float shoulder[3];
            memcpy(shoulder, from, 12);
            turn(g_from[b[UpperArm]], u0, n0, u1, n1, shoulder, g_to[b[UpperArm]]);
            turn(g_from[b[ForeArm]], f0, n0, f1, n1, elbow, g_to[b[ForeArm]]);

            // The wrist's turn about the arm spreads over it.
            Mat inv, was, now, q;
            rigid_inverse(g_from[b[ForeArm]], inv);
            mul(g_from[b[Hand]], inv, was);
            rigid_inverse(g_to[b[ForeArm]], inv);
            mul(hand, inv, now);
            rigid_inverse(was, inv);
            mul(inv, now, q);
            const float twist = atan2f(q[1][2] - q[2][1], q[1][1] + q[2][2]);
            const struct { int joint; float part; } rolls[] = {
                { ElbowRoll, 0 }, { Roll1, 0.33f }, { Roll2, 0.67f }, { HandRoll, 0.95f } };
            for (const auto& r : rolls)
            {
                const float c = cosf(twist * r.part), n = sinf(twist * r.part);
                const Mat x = { { 1, 0, 0, 0 }, { 0, c, n, 0 }, { 0, -n, c, 0 }, { 0, 0, 0, 1 } };
                rigid_inverse(g_from[b[ForeArm]], inv);
                mul(g_from[b[r.joint]], inv, q);
                mul(q, x, q);
                for (int j = 0; j < 3; ++j)
                    q[3][j] *= longer;
                mul(q, g_to[b[ForeArm]], g_to[b[r.joint]]);
            }
            carry(g_from[b[ArmRoll]], g_from[b[UpperArm]], g_to[b[UpperArm]], g_to[b[ArmRoll]]);
            carry(g_from[b[ShoulderRoll]], g_from[b[UpperArm]], g_to[b[UpperArm]], now);
            carry(g_from[b[ShoulderRoll]], g_from[b[Shoulder]], g_to[b[Shoulder]], was);
            blend(was, now, 0.5f, g_to[b[ShoulderRoll]]);
        }

        // A hand that holds nothing: open, more closed the more is pressed.
        void empty_hand(int s, const Mat palm)
        {
            Mat& hand = g_to[g_joint[s][Hand]];
            const float side = s ? -1.0f : 1.0f, scale = config().world_scale;
            for (int j = 0; j < 3; ++j)
            {
                hand[0][j] = -palm[1][j];           // along the fingers
                hand[1][j] = side * palm[0][j];     // out of the palm
                hand[2][j] = side * palm[2][j];
                hand[3][j] = palm[3][j] - (kPalm[0] * hand[0][j] + kPalm[1] * hand[1][j]) * scale;
            }
            hand[0][3] = hand[1][3] = hand[2][3] = 0;
            hand[3][3] = 1;
        }

        // Where the picture's bones go for the skin, as the shader has them.
        void to_skin(const char* entity, int i, float* out)
        {
            const char* const res = *(const char* const*)(entity + kRes);
            const char* const bind = *(const char* const*)(res + kResBind);
            Mat m;
            if (bind && i < *(const int*)(res + kResBindCount))
                mul(*(const Mat*)(bind + i * sizeof(Mat)), g_to[i], m);
            else
                memcpy(m, g_to[i], sizeof(m));
            for (int j = 0; j < 3; ++j)
                for (int r = 0; r < 4; ++r)
                    out[j * 4 + r] = m[r][j];
        }

        void upload(unsigned short& buffer, const float* bones)
        {
            if (!buffer)
                buffer = ((unsigned short (*)(void*, unsigned))kMakeBuffer)(kRender, kMost * 64);
            alignas(16) char e[kEntitySize]{};
            *(int*)(e + kMatrixCount) = g_bones;
            *(const float**)(e + kMatrices) = bones;
            *(unsigned short*)(e + kBuffer) = buffer;
            ((void (*)(void*))kUpload)(e);
        }

        // Eyes, mouth and head are pieces of their own.
        void look_at_pieces(const char* entity)
        {
            const char* const res = *(const char* const*)(entity + kRes);
            const char* const all = *(const char* const*)(res + kResChunks);
            const unsigned count = *(const unsigned*)(res + kResChunks + 8);
            const unsigned short* const v = *(const unsigned short* const*)(entity + kChunks);
            g_visible_count = 0;
            for (int i = 0; i < *(const int*)(entity + kChunkCount) && g_visible_count < 16; ++i)
            {
                const char* const text = v[i] < count ? *(const char* const*)(all + v[i] * kChunkSize + 8)
                                                      : nullptr;
                const char* const s = text ? *(const char* const*)(text + 0x10) : nullptr;
                // The head's has the chest in the open jacket too.
                if (s && (!strncmp(s, "mesh_body", 9) || !strcmp(s, "mesh_head")))
                    g_visible[g_visible_count++] = v[i];
            }
        }
    }

    void body_off() { g_ready = false; }
    bool body_shown() { return g_ready; }

    void body_frame(const BodyPose& p)
    {
        g_ready = false;
        const int mode = config().body;
        if (mode < 1 || !p.entity || !*(char* const*)(p.entity + kSkeleton) ||
            !*(char* const*)(p.entity + kRes))
            return;
        const char* const animated = *(const char* const*)(p.entity + kSkeleton);
        char* const pose = *(char* const*)(animated + kPose);
        const char* const skeleton = pose ? *(const char* const*)pose : nullptr;
        if (!skeleton || !learn(skeleton, animated) ||
            *(const int*)(p.entity + kMatrixCount) != g_bones)
            return;
        ((void* (*)(void*))kSync)(pose);
        const char* const model = *(const char* const*)(pose + kModelPose);
        for (int i = 0; i < g_bones; ++i)
            ((void (*)(void*, const void*))kToMatrix)(g_from[i], model + i * 48);
        const float scale = config().world_scale;
        const int gun = config().left_handed ? 0 : 1;

        // The hand from the weapon it holds. The animation keeps the weapon
        // off the hand, where it looks good on a monitor: it only turns ours,
        // about the place in the palm that has the weapon at rest.
        Mat place, rest, grip, inv;
        memcpy(place, g_weapon_place, sizeof(place));
        straighten(place);
        mul(place, g_ref[g_weapon_bone], rest);
        rigid_inverse(rest, inv);
        memcpy(rest, inv, sizeof(rest));
        mul(place, g_from[g_weapon_bone], grip);
        rigid_inverse(grip, inv);
        mul(g_from[g_joint[1][Hand]], inv, grip);
        for (int j = 0; j < 3; ++j)
            grip[3][j] = rest[3][j] + kPalm[0] * (rest[0][j] - grip[0][j]) +
                         kPalm[1] * (rest[1][j] - grip[1][j]);
        if (!p.sword)
            grip[3][2] += 0.06f;    // up against it
        if (!gun)
        {
            swap_sides();
            for (int j = 0; j < 3; ++j)
                grip[2][j] = -grip[2][j];
            for (int r = 0; r < 4; ++r)
                grip[r][0] = -grip[r][0];
        }

        // The body faces where the head does, but not with each glance.
        Mat flat;
        camera_level(p.head, flat);
        const float look = atan2f(flat[2][0], -flat[2][1]);
        const auto wrap = [](float a) { return atan2f(sinf(a), cosf(a)); };
        if (g_entity != p.entity)
            g_facing = look;
        else
            g_facing += wrap(p.heading - g_last_heading);
        g_last_heading = p.heading;
        g_entity = p.entity;
        const float* const at = p.node[3];
        if (p.dt > 0)
        {
            const float x = at[0] - g_last_at[0], y = at[1] - g_last_at[1];
            const bool walks = x * x + y * y > 0.25f * p.dt * p.dt;
            memcpy(g_last_at, at, sizeof(g_last_at));
            const float off = wrap(look - g_facing);
            g_turning = fabsf(off) > (g_turning || walks ? 0.05f : 0.6f);
            if (g_turning)
                g_facing += off * (1 - expf(-p.dt / 0.25f));
        }
        const float c = cosf(g_facing), n = sinf(g_facing);
        Mat world = { { c, n, 0, 0 }, { -n, c, 0, 0 }, { 0, 0, 1, 0 }, { 0, 0, at[2], 1 } };

        // The back at rest on the hips, and what hangs on it.
        static Mat still[kMost];
        const short* const up = *(const short* const*)(skeleton + kParents);
        for (int i = 0; i < g_bones; ++i)
        {
            if (up[i] < 0)
                memcpy(still[i], g_from[i], sizeof(Mat));
            else if (g_part[i] == Upright)
                mul(g_ref[i], still[up[i]], still[i]);
            else
                carry(g_from[i], g_from[up[i]], still[up[i]], still[i]);
        }
        // Its neck is below and behind the eyes. With the feet on the ground,
        // or under it when the player ducks.
        const float* const neck = still[g_head_bone][3];
        float under[3];
        for (int j = 0; j < 3; ++j)
            under[j] = p.head[3][j] + (0.10f * p.head[2][j] - 0.09f * p.head[1][j]) * scale;
        world[3][0] = under[0] - (neck[0] * c - neck[1] * n);
        world[3][1] = under[1] - (neck[0] * n + neck[1] * c);
        world[3][2] += fminf(0.0f, under[2] - neck[2] - at[2]);
        for (int i = 0; i < g_bones; ++i)
            mul(still[i], world, g_to[i]);

        // The hands, then the arms to them.
        bool held[2];
        for (int s = 0; s < 2; ++s)
        {
            const int hand = g_joint[s][Hand];
            held[s] = p.armed && s == gun;
            if (held[s])
            {
                mul(grip, p.weapon, g_to[hand]);
                for (int j = 0; j < 3; ++j)
                    g_to[hand][3][j] = p.grip[j] + (g_to[hand][3][j] - p.grip[j]) *
                                                       config().weapon_scale;
            }
            else if (p.palm_ok[s])
                empty_hand(s, p.palm[s]);
            const float sign = s ? 1.0f : -1.0f;
            const float outwards[3] = { world[0][0] * sign, world[0][1] * sign, 0 };
            if (held[s] || p.palm_ok[s])
                reach(s, outwards, world[1]);
        }
        const Buttons in = pad_buttons();
        for (int i = 0; i < g_bones; ++i)
        {
            const int s = g_side[i];
            if (g_part[i] < Fingers || g_part[i] == Cuff)
                continue;
            Mat rel;
            rigid_inverse(g_from[up[i]], inv);
            mul(g_from[i], inv, rel);
            if (!held[s])
            {
                const float press = two_hands_grip() ? 0.8f : g_part[i] == Index
                                        ? in.trigger[s] : in.squeeze[s];
                blend(g_ref[i], rel, g_part[i] == Thumb ? 0.4f : 0.2f + 0.8f * press, rel);
            }
            mul(rel, g_to[up[i]], g_to[i]);
        }

        for (int i = 0; i < g_bones; ++i)
            to_skin(p.entity, i, g_cast + i * 12);
        memcpy(g_shown, g_cast, sizeof(float) * 12 * g_bones);
        if (mode == 1)
        {
            // All but the hands shrinks to a point in the arm behind them.
            for (int i = 0; i < g_bones; ++i)
            {
                const int s = g_side[i] < 0 ? gun : g_side[i];
                const bool there = held[s] || p.palm_ok[s];
                const int hand = g_joint[s][Hand];
                if (there && g_side[i] >= 0 && (g_part[i] >= Fingers || i == hand))
                    continue;
                const float* const to = g_to[there ? g_joint[s][Roll2] : g_joint[gun][Roll2]][3];
                memset(g_shown + i * 12, 0, 48);
                for (int j = 0; j < 3; ++j)
                    g_shown[i * 12 + j * 4 + 3] = to[j];
            }
        }
        else
        {
            // The head's skin, drawn together at the bottom of the neck.
            for (int i = 0; i < g_bones; ++i)
                if (i == g_head_bone || i == g_neck_bone)
                {
                    memset(g_shown + i * 12, 0, 48);
                    for (int j = 0; j < 3; ++j)
                        g_shown[i * 12 + j * 4 + 3] = g_to[g_neck_bone][3][j];
                }
        }
        upload(g_shown_buffer, g_shown);
        upload(g_cast_buffer, g_cast);
        look_at_pieces(p.entity);
        g_ready = g_visible_count > 0;
    }

    bool body_gather(const char* mesh, bool picture, char* copy)
    {
        if (!g_ready || mesh != g_entity)
            return false;
        memcpy(copy, mesh, kBodyCopy);
        *(unsigned short*)(copy + kBuffer) = picture ? g_shown_buffer : g_cast_buffer;
        if (picture)
        {
            *(const unsigned short**)(copy + kChunks) = g_visible;
            *(int*)(copy + kChunkCount) = g_visible_count;
        }
        return true;
    }
}
