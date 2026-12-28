#pragma once
// An arm of the player's body, from the shoulder to a hand that is where the
// controller is. Bones: x runs along them, y out of the palm, and the left
// side is the right one mirrored in their z.

#include "vr_math.h"

namespace hrvr
{
    enum { Shoulder, UpperArm, ForeArm, Hand, Slot, ArmRoll, ElbowRoll, Roll1, Roll2,
           HandRoll, ShoulderRoll, kJoints };
    // With "Left" or "Right" before them.
    const char* const kJointNames[kJoints] = {
        "Shoulder", "Arm", "ForeArm", "Hand", "HandSlot", "ArmAuxRoll", "ElbowRoll",
        "ForeArmAuxRoll1", "ForeArmAuxRoll2", "HandRoll", "ShoulderRoll" };
    const float kPalm[2] = { 0.085f, 0.02f };   // its middle, along the hand and out

    inline float dot(const float* a, const float* b) { return a[0] * b[0] + a[1] * b[1] + a[2] * b[2]; }
    inline void cross(const float* a, const float* b, float* out)
    {
        const float r[3] = { a[1] * b[2] - a[2] * b[1], a[2] * b[0] - a[0] * b[2],
                             a[0] * b[1] - a[1] * b[0] };
        memcpy(out, r, sizeof(r));
    }
    inline float unit(float* v)
    {
        const float n = sqrtf(dot(v, v));
        for (int j = 0; j < 3; ++j)
            v[j] /= fmaxf(n, 1e-6f);
        return n;
    }

    // Right angles again after a mix of two turns.
    inline void straighten(Mat m)
    {
        unit(m[0]);
        const float d = dot(m[1], m[0]);
        for (int j = 0; j < 3; ++j)
            m[1][j] -= d * m[0][j];
        unit(m[1]);
        cross(m[0], m[1], m[2]);
    }

    inline void blend(const Mat a, const Mat b, float t, Mat out)
    {
        for (int i = 0; i < 4; ++i)
            for (int j = 0; j < 4; ++j)
                out[i][j] = a[i][j] + (b[i][j] - a[i][j]) * t;
        straighten(out);
    }

    // What `m` is from `parent`, moved along to where that is now.
    inline void carry(const Mat m, const Mat parent, const Mat now, Mat out)
    {
        Mat inv, rel;
        rigid_inverse(parent, inv);
        mul(m, inv, rel);
        mul(rel, now, out);
    }

    // From the shoulder to a hand that is where it is. `b`: this arm's bones;
    // `from_all`: the pose to start from, in the model; `to_all`: the same in
    // the world, where the shoulder, the upper arm's place and the hand are
    // given.
    inline void arm_reach(const int* b, const Mat* from_all, Mat* to_all,
                          const float* outwards, const float* ahead)
    {
        const Mat& hand = to_all[b[Hand]];
        const float* const from = to_all[b[UpperArm]][3];
        float u0[3], f0[3], n0[3], to[3], pole[3];
        for (int j = 0; j < 3; ++j)
        {
            u0[j] = from_all[b[ForeArm]][3][j] - from_all[b[UpperArm]][3][j];
            f0[j] = from_all[b[Hand]][3][j] - from_all[b[ForeArm]][3][j];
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
        turn(from_all[b[UpperArm]], u0, n0, u1, n1, shoulder, to_all[b[UpperArm]]);
        turn(from_all[b[ForeArm]], f0, n0, f1, n1, elbow, to_all[b[ForeArm]]);

        // The wrist's turn about the arm spreads over it.
        Mat inv, was, now, q;
        rigid_inverse(from_all[b[ForeArm]], inv);
        mul(from_all[b[Hand]], inv, was);
        rigid_inverse(to_all[b[ForeArm]], inv);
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
            rigid_inverse(from_all[b[ForeArm]], inv);
            mul(from_all[b[r.joint]], inv, q);
            mul(q, x, q);
            for (int j = 0; j < 3; ++j)
                q[3][j] *= longer;
            mul(q, to_all[b[ForeArm]], to_all[b[r.joint]]);
        }
        carry(from_all[b[ArmRoll]], from_all[b[UpperArm]], to_all[b[UpperArm]], to_all[b[ArmRoll]]);
        carry(from_all[b[ShoulderRoll]], from_all[b[UpperArm]], to_all[b[UpperArm]], now);
        carry(from_all[b[ShoulderRoll]], from_all[b[Shoulder]], to_all[b[Shoulder]], was);
        blend(was, now, 0.5f, to_all[b[ShoulderRoll]]);
    }

    // Controllers give the palm along their handle. A hand does not hold that
    // squarely: its thumb's end leans to where the fingers point. So the hand
    // is turned that much towards the thumb, about the palm's own middle.
    inline void lean_palm(const Mat held, float degrees, Mat palm)
    {
        const float a = degrees * 0.0174533f, c = cosf(a), s = sinf(a);
        for (int j = 0; j < 4; ++j)
        {
            const float y = held[1][j], z = held[2][j];
            palm[0][j] = held[0][j];
            palm[1][j] = c * y + s * z;
            palm[2][j] = c * z - s * y;
            palm[3][j] = held[3][j];
        }
    }

    // The hand bone for a palm that holds nothing.
    inline void empty_hand(int s, const Mat held, float lean, float scale, Mat hand)
    {
        Mat palm;
        lean_palm(held, lean, palm);
        const float side = s ? -1.0f : 1.0f;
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
}
