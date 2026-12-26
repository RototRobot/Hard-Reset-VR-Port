#pragma once
// Row vectors (v * M), right handed, -Z forward: the engine's view space and
// OpenXR's are the same, so nothing is flipped.

#include "xr_runtime.h"

#include <cmath>
#include <cstring>

namespace hrvr
{
    typedef float Mat[4][4];

    inline void mul(const Mat a, const Mat b, Mat out)
    {
        Mat r;
        for (int i = 0; i < 4; ++i)
            for (int j = 0; j < 4; ++j)
                r[i][j] = a[i][0] * b[0][j] + a[i][1] * b[1][j] +
                          a[i][2] * b[2][j] + a[i][3] * b[3][j];
        memcpy(out, r, sizeof(r));
    }

    // Inverse of a rotation and translation.
    inline void rigid_inverse(const Mat m, Mat out)
    {
        Mat r{};
        for (int i = 0; i < 3; ++i)
            for (int j = 0; j < 3; ++j)
                r[i][j] = m[j][i];
        for (int j = 0; j < 3; ++j)
            r[3][j] = -(m[3][0] * m[j][0] + m[3][1] * m[j][1] +
                        m[3][2] * m[j][2]);
        r[3][3] = 1.0f;
        memcpy(out, r, sizeof(r));
    }

    // The runtime's column-vector 3x4 as a row-vector 4x4.
    inline void from_pose(const Mat34& p, float scale, Mat out)
    {
        for (int i = 0; i < 3; ++i)
        {
            for (int j = 0; j < 3; ++j)
                out[i][j] = p.m[j][i];
            out[i][3] = 0.0f;
            out[3][i] = p.m[i][3] * scale;
        }
        out[3][3] = 1.0f;
    }

    // Off-centre projection from tangents (left and down negative).
    // `depth` supplies the z terms, so near and far stay the game's.
    inline void projection(float l, float r, float down, float up,
                           const Mat depth, Mat out)
    {
        Mat p{};
        p[0][0] = 2.0f / (r - l);
        p[1][1] = 2.0f / (up - down);
        p[2][0] = (r + l) / (r - l);
        p[2][1] = (up + down) / (up - down);
        p[2][2] = depth[2][2];
        p[2][3] = -1.0f;
        p[3][2] = depth[3][2];
        memcpy(out, p, sizeof(p));
    }

    inline void inverse_projection(const Mat p, Mat out)
    {
        Mat r{};
        r[0][0] = 1.0f / p[0][0];
        r[1][1] = 1.0f / p[1][1];
        r[2][3] = 1.0f / p[3][2];
        r[3][0] = p[2][0] / p[0][0];
        r[3][1] = p[2][1] / p[1][1];
        r[3][2] = -1.0f;
        r[3][3] = p[2][2] / p[3][2];
        memcpy(out, r, sizeof(r));
    }
}
