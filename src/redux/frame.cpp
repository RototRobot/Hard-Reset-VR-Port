// The picture of Hard Reset Redux: each frame is drawn once per eye, at the
// headset's size, with the frame's matrices replaced by the lens's own. In
// menus, films and loading it is drawn once and hung up as a flat screen.

#include "redux.h"
#include "../vr/bright_cross.h"
#include "../vr/gamepad.h"
#include "../vr/placing.h"

#include "../common/config.h"
#include "../common/log.h"

#include <d3d11.h>
#include <windows.h>
#include "shaders/cross_ps.h"
#include "shaders/screen_ps.h"
#include "shaders/screen_vs.h"
#include <cmath>
#include <cstdio>
#include <cstring>
#include <vector>

namespace hrvr
{
    namespace
    {
        const uintptr_t kRenderCall = game(0x14013E631), kRender = game(0x140147A70);
        const uintptr_t kSafeRegionCall = game(0x14013C309), kSafeRegion = game(0x14013C4C0);
        const uintptr_t kAdjustImport = game(0x140850570);    // AdjustWindowRect
        const uintptr_t kPresentInterval = game(0x140348B6D);
        // The window's place and size, on their way to the player's settings.
        const uintptr_t kRemember[] = { game(0x1407E8A31), game(0x1407E8A45), game(0x1407E8B29), game(0x1407E8B39) };
        const uintptr_t kSetNumber = game(0x1400C8DD0);       // CVar::Set
        const uintptr_t kSyncCall = game(0x140348B59), kSync = game(0x14034A730);
        const uintptr_t kDecodeCalls[] = { game(0x1401455EB), game(0x14014AAE1), game(0x14014ADA7) };
        const uintptr_t kDecode = game(0x140145E90);          // UpdateGlobalCBPosDecoding
        const size_t kRayStart = 0x1282618;
        // One piece of the picture, just before it is drawn.
        const uintptr_t kSetCut = game(0x140348F00);      // CGFXDriverW32::SetScissorRect
        const uintptr_t kPieceCall = game(0x14014AC4E), kPiece = game(0x14014A660);
        const uintptr_t kCameraBlock = game(0x140145730);     // UpdateGlobalCBCamera
        const uintptr_t kSetBlock = game(0x1403493B0);        // SetConstantBuffer
        const uintptr_t kSetShader = game(0x140348FC0);       // SetShader
        const size_t kBlock = 0x1282500, kBlockSize = 0x260;
        const size_t kPictures = 0xF6B394;      // the textures, 128 bytes each
        const uintptr_t kDriver = game(0x140C88C90);          // GGFXDriver; +8: the context
        // CRender
        const size_t kViewport = 0, kScreenMode = 0x30, kReadIndex = 0x1280AC4,
                     kFrameState = 0x1280AE0;
        // Lamps and lens flares are worked out once a frame, seen from the
        // camera; both start afresh each time they are called.
        const uintptr_t kLights = game(0x140336E60), kFlares = game(0x14033E640);
        const size_t kLamps = 0x127F2E0, kLamp = 0x180, kLampShadow = 0xF0,
                     kLampPicture = 0x130, kLampSize = 0x178, kLampHasShadow = 0x6C,
                     kSheet = 0x127EA78;
        const size_t kList = 0x127F250, kListSize = 0xA80, kVignette = 0x948,
                     kBlur = 0x838;     // on; strength, opacity
        // Settings that are a picture's, not an eye's: grain that differs
        // between the eyes, blur by distance, colour fringes.
        int* const kOff[] = { (int*)(game(0x140D52780) + 0x70), (int*)(game(0x140D52420) + 0x70),
                              (int*)(game(0x140D52AE0) + 0x70) };

        // CFrameState: six of these, then the sun's shadow matrices.
        struct RenderView
        {
            Mat world_to_screen[3];     // left, right, mono
            Mat camera_to_screen[3];
            Mat screen_to_camera[3];
            Mat screen_to_world[3];
            Mat world_to_camera;
            Mat camera_to_world;
        };
        enum { Camera, CameraDecal, CameraOrtho, Weapon, WeaponDecal, Mirror, kViews };
        struct FrameViews
        {
            RenderView view[kViews];
            Mat view_to_shadow[3];
        };
        static_assert(sizeof(RenderView) == 0x380, "SRenderView");
        static_assert(sizeof(FrameViews) == 0x15C0, "CFrameState");

        // Kinds of pieces, ESortGroup.
        enum { HudBlack = 39, HudGamma = 43 };
        enum { Panel, Whole, Aim, Marks };  // where a piece of the HUD goes
        RenderView g_whole;             // the HUD's view for what covers the screen
        RenderView g_cross;             // for the crosshair, when the hand aims
        RenderView g_mark[kMarks];      // for signs on things in the world
        Mat g_to_eye[Marks + kMarks];   // from the flat screen (-1..1), for each
        Mark g_marks[kMarks];
        int g_mark_count = 0;
        bool g_hands = false;
        Mat g_flat_hud;                 // the game's own
        int g_place_set = Panel;        // the one in use
        bool g_drawing_eye = false;

        typedef void (*RenderFn)(void* render, unsigned flags);
        const RenderFn g_render = (RenderFn)kRender;

        struct Eye
        {
            ID3D11Texture2D* picture;
            ID3D11RenderTargetView* target;
        };
        Eye g_eye[2]{};
        ID3D11Texture2D* g_flat = nullptr;
        ID3D11ShaderResourceView* g_flat_view = nullptr;
        ID3D11DeviceContext* g_draw = nullptr;      // keeps the game's state out of it
        ID3D11VertexShader* g_vs = nullptr;
        ID3D11PixelShader* g_ps = nullptr;
        ID3D11Buffer* g_screen = nullptr;
        ID3D11SamplerState* g_sampler = nullptr;
        ID3D11RasterizerState* g_raster = nullptr;
        D3D11_TEXTURE2D_DESC g_desc{};
        unsigned g_frame = 0;

        double now_ms()
        {
            LARGE_INTEGER f, t;
            QueryPerformanceFrequency(&f);
            QueryPerformanceCounter(&t);
            return double(t.QuadPart) * 1000.0 / double(f.QuadPart);
        }

        // Where the time of a frame goes on the drawing thread.
        void timing(double begin, double drawn, double handed, double end)
        {
            static double last = 0, sum[4]{}, since = 0;
            static unsigned n = 0;
            if (last > 0)
            {
                sum[0] += drawn - begin;
                sum[1] += handed - drawn;
                sum[2] += end - handed;
                sum[3] += begin - last;
                ++n;
            }
            last = end;
            if (end - since < 10000)
                return;
            if (n)
                log("perf: drawing thread: %.1f ms waiting for the headset, %.1f drawing, "
                    "%.1f handing over, %.1f outside", sum[0] / n, sum[1] / n, sum[2] / n,
                    sum[3] / n);
            memset(sum, 0, sizeof(sum));
            n = 0;
            since = end;
        }

        template<class T> void drop(T*& p)
        {
            if (p)
                p->Release();
            p = nullptr;
        }

        void set_view(RenderView& r, const Mat world, const Mat view, const float* tan)
        {
            for (int m = 0; m < 3; ++m)
            {
                Mat p;
                projection(tan[0], tan[1], tan[2], tan[3], r.camera_to_screen[m], p);
                memcpy(r.camera_to_screen[m], p, sizeof(p));
                inverse_projection(p, r.screen_to_camera[m]);
                mul(view, p, r.world_to_screen[m]);
                mul(r.screen_to_camera[m], world, r.screen_to_world[m]);
            }
            memcpy(r.world_to_camera, view, sizeof(Mat));
            memcpy(r.camera_to_world, world, sizeof(Mat));
        }

        // The flat HUD, `d` metres straight ahead of `from`; `size`: half its
        // height over that.
        void set_panel(int place, const RenderView& kept, RenderView& o, const Mat from,
                       float d, const RenderView& eye, float size = config().hud_size)
        {
            const float h = size * d;
            const float w = h * float(g_desc.Width) / float(g_desc.Height);
            const Mat panel = { { w, 0, 0, 0 }, { 0, h, 0, 0 }, { 0, 0, 0, 0 }, { 0, 0, -d, 1 } };
            Mat m, p;
            mul(panel, from, m);
            mul(m, eye.world_to_screen[2], p);
            for (int i = 0; i < 4; ++i)
                p[i][2] = p[i][3] * 0.5f;       // no depth of its own
            memcpy(g_to_eye[place], p, sizeof(Mat));
            for (int i = 0; i < 3; ++i)
            {
                mul(kept.world_to_screen[i], p, o.world_to_screen[i]);
                mul(kept.camera_to_screen[i], p, o.camera_to_screen[i]);
            }
        }

        float menu_depth(const Shot& s) { return s.menu_depth > 0.2f ? s.menu_depth : 2.0f; }

        // Turned from `eye` to `point`, as upright as `level` is.
        void facing(const float* eye, const float* point, const Mat level, Mat out)
        {
            float back[3], right[3], n = 0, m = 0;
            for (int j = 0; j < 3; ++j)
            {
                back[j] = eye[j] - point[j];
                n += back[j] * back[j];
            }
            for (int j = 0; j < 3; ++j)
                back[j] /= fmaxf(sqrtf(n), 1e-4f);
            for (int j = 0; j < 3; ++j)
            {
                const int a = (j + 1) % 3, b = (j + 2) % 3;
                right[j] = level[1][a] * back[b] - level[1][b] * back[a];
                m += right[j] * right[j];
            }
            memcpy(out, level, sizeof(Mat));
            if (m < 1e-4f)
                return;
            for (int j = 0; j < 3; ++j)
                right[j] /= sqrtf(m);
            for (int j = 0; j < 3; ++j)
            {
                const int a = (j + 1) % 3, b = (j + 2) % 3;
                out[0][j] = right[j];
                out[1][j] = back[a] * right[b] - back[b] * right[a];
                out[2][j] = back[j];
            }
        }

        // This eye's view of the frame that was gathered with `kept`.
        void set_eye(FrameViews& f, const FrameViews& kept, const ReduxView& v, int e,
                     const Shot& s)
        {
            Mat world, view, m;
            mul(v.eye[e], v.head, m);
            mul(m, s.base, world);
            rigid_inverse(world, view);
            const int own[] = { Camera, CameraDecal, Weapon, WeaponDecal };
            for (int i : own)
                set_view(f.view[i], world, view, v.tan[e]);
            // From this eye to where the gathered camera saw it, then on.
            mul(world, kept.view[Camera].world_to_camera, m);
            for (int c = 0; c < 3; ++c)
                mul(m, kept.view_to_shadow[c], f.view_to_shadow[c]);

            // The HUD is drawn on a panel along the game's aim, so that the
            // crosshair is where the shots go.
            g_hands = s.hands;
            RenderView& o = f.view[CameraOrtho];
            const RenderView& ko = kept.view[CameraOrtho];
            const float hud = config().hud_distance * s.scale;
            if (s.menu)
            {
                // Its text lies on a screen in the scene.
                set_panel(Panel, ko, o, s.aim, menu_depth(s), f.view[Camera], s.menu_size);
                return;
            }
            if (!s.hands)
            {
                set_panel(Panel, ko, o, s.aim, hud, f.view[Camera]);
                return;
            }
            // Before the head, upright; only the crosshair is the weapon's. It
            // lies on what that points at, as large as it was.
            Mat head, upright;
            mul(v.head, s.base, head);
            camera_level(head, upright);
            set_panel(Panel, ko, o, upright, hud, f.view[Camera]);
            float d = 0;
            for (int j = 0; j < 3; ++j)
                d += (s.point[j] - head[3][j]) * (s.point[j] - head[3][j]);
            d = fmaxf(sqrtf(d), 0.1f);
            Mat at;
            memcpy(at, s.aim, sizeof(at));
            if (s.third)
                facing(head[3], s.point, upright, at);
            for (int j = 0; j < 3; ++j)
                at[3][j] = s.point[j] + at[2][j] * d;
            g_cross = ko;
            set_panel(Aim, ko, g_cross, at, d, f.view[Camera]);
            // A panel as far away as what the sign is on, moved so that the
            // sign is there.
            g_mark_count = s.mark_count;
            memcpy(g_marks, s.marks, sizeof(g_marks));
            for (int i = 0; i < g_mark_count; ++i)
            {
                const Mark& k = g_marks[i];
                d = 0;
                for (int j = 0; j < 3; ++j)
                    d += (k.point[j] - head[3][j]) * (k.point[j] - head[3][j]);
                d = fmaxf(sqrtf(d), 0.5f);
                const float ty = config().hud_size;
                const float tx = ty * float(g_desc.Width) / float(g_desc.Height);
                memcpy(at, upright, sizeof(at));
                for (int j = 0; j < 3; ++j)
                    at[3][j] = k.point[j] + upright[2][j] * d - upright[0][j] * d * tx * k.x -
                               upright[1][j] * d * ty * k.y;
                g_mark[i] = ko;
                set_panel(Marks + i, ko, g_mark[i], at, d, f.view[Camera]);
            }
        }

        // Fades, blood and other effects made to cover the screen cover
        // everything the lenses see instead: far away, straight ahead.
        void set_whole(const RenderView& kept, const ReduxView& v, int e, const Mat lens)
        {
            const float d = 100.0f;
            float h, u;
            session_reach(v, &h, &u);
            const Mat all = { { h * d, 0, 0, 0 }, { 0, u * d, 0, 0 }, { 0, 0, 0, 0 },
                              { 0, 0, -d, 1 } };
            Mat eye, m, p;
            rigid_inverse(v.eye[e], eye);
            mul(all, eye, m);
            mul(m, lens, p);
            for (int i = 0; i < 4; ++i)
                p[i][2] = p[i][3] * 0.5f;
            memcpy(g_to_eye[Whole], p, sizeof(Mat));
            g_whole = kept;
            for (int i = 0; i < 3; ++i)
            {
                mul(kept.world_to_screen[i], p, g_whole.world_to_screen[i]);
                mul(kept.camera_to_screen[i], p, g_whole.camera_to_screen[i]);
            }
            memcpy(g_flat_hud, kept.world_to_screen[2], sizeof(Mat));
            g_place_set = Panel;
        }

        // Crosshairs are drawn about the middle, though not all as far down as
        // up. Both measures in half heights of the picture.
        bool is_crosshair(const float* b, bool symbol)
        {
            const float w = (b[2] - b[0]) * float(g_desc.Width) / float(g_desc.Height);
            const float h = b[3] - b[1];
            const float x = fabsf(b[0] + b[2]), y = fabsf(b[1] + b[3]);
            // Messages open from a thin line and end up taller; text is flat.
            if (w > 0.5f || h > 0.55f || w < h * 0.5f || w > h * 2)
                return false;
            if (symbol && x < 0.02f && y < 0.02f)
                return true;
            // Scales below it; the Mortar's grows to the right as it reloads.
            return symbol && x < 0.05f && b[1] < -0.02f && b[3] > 0.02f;
        }

        // The sign it is part of, or -1.
        int mark_of(const float* b)
        {
            int best = -1;
            float least = 0.2f;
            if (b[2] - b[0] > 0.9f || b[3] - b[1] > 0.8f)
                return -1;
            for (int i = 0; i < g_mark_count; ++i)
            {
                const float d = fmaxf(fabsf((b[0] + b[2]) * 0.5f - g_marks[i].x),
                                      fabsf((b[1] + b[3]) * 0.5f - g_marks[i].y));
                if (d < least)
                {
                    least = d;
                    best = i;
                }
            }
            return best;
        }

        // The box a piece of the HUD takes on the flat screen, -1 to 1.
        bool flat_box(const char* self, const char* shader, const char* list,
                      const char* piece, float (&box)[4])
        {
            const char* const shape = self + 0x8C + 0xA0 * *(const WORD*)(piece + 0x40);
            const char* const* const bytes = *(const char* const* const*)(shape + 0x48);
            const unsigned stride = *(const unsigned*)(shape + 0x60);
            const unsigned first = *(const unsigned*)(piece + 0x24);
            const unsigned count = *(const unsigned*)(piece + 0x30);
            if (!bytes || !bytes[0] || stride < 12 || count < 3 || count > 6 * 24 ||
                (size_t(first) + count) * stride > *(const unsigned*)(bytes + 1))
                return false;
            // Its own place, where the shader takes one.
            const float* own = nullptr;
            const BYTE* const consts = *(const BYTE* const*)(shader + 0x18);
            for (unsigned i = 0; i < *(const unsigned*)(shader + 0x20); ++i)
                if (consts[i * 4] == 0)
                    own = (const float*)(*(const char* const*)(list + 0x18) +
                          *(const unsigned*)(piece + 0x74) + *(const WORD*)(consts + i * 4 + 2));
            box[0] = box[1] = 1e9f;
            box[2] = box[3] = -1e9f;
            for (unsigned i = 0; i < count; ++i)
            {
                float a[4], c[4];
                memcpy(a, bytes[0] + size_t(first + i) * stride, 12);
                a[3] = 1;
                if (own)
                {
                    float b[3];
                    for (int j = 0; j < 3; ++j)
                        b[j] = own[j * 4] * a[0] + own[j * 4 + 1] * a[1] +
                               own[j * 4 + 2] * a[2] + own[j * 4 + 3];
                    memcpy(a, b, 12);
                }
                for (int j = 0; j < 4; ++j)
                    c[j] = a[0] * g_flat_hud[0][j] + a[1] * g_flat_hud[1][j] +
                           a[2] * g_flat_hud[2][j] + a[3] * g_flat_hud[3][j];
                if (!(fabsf(c[3]) > 1e-6f))
                    return false;
                for (int j = 0; j < 2; ++j)
                {
                    box[j] = fminf(box[j], c[j] / c[3]);
                    box[j + 2] = fmaxf(box[j + 2], c[j] / c[3]);
                }
            }
            return true;
        }

        void log_piece(const char* self, const char* piece, bool known, const float* b)
        {
            static unsigned seen[600];
            static int count = 0;
            const int group = *(const int*)(piece + 0x1C);
            unsigned h = group * 31 + *(const WORD*)(piece + 0x44) * 7 + *(const WORD*)(piece + 0x48);
            for (int i = 0; known && i < 4; ++i)
                h = h * 1000003 + (unsigned)(int)floorf(b[i] * 12 + 0.5f);
            for (int i = 0; i < count; ++i)
                if (seen[i] == h)
                    return;
            if (count >= 600)
                return;
            seen[count++] = h;
            const int* const cut = (const int*)(piece + 0x64);
            const char* const shape = self + 0x8C + 0xA0 * *(const WORD*)(piece + 0x40);
            log("hud: raster %d group %d shader %u picture %u, %u corners of %u, cut %d %d %d %d, %s "
                "%.3f %.3f .. %.3f %.3f", *(const BYTE*)(piece + 0x62), group, *(const WORD*)(piece + 0x44),
                *(const WORD*)(piece + 0x48), *(const unsigned*)(piece + 0x30),
                *(const unsigned*)(shape + 0x60), cut[0], cut[1], cut[2], cut[3],
                known ? "box" : "no box", known ? b[0] : 0.0f, known ? b[1] : 0.0f,
                known ? b[2] : 0.0f, known ? b[3] : 0.0f);
        }

        // Pieces are cut to a box in the flat screen's pixels (left, top,
        // right, bottom). That box where the piece now is.
        void move_cut(int* cut, const Mat to_eye)
        {
            const float w = float(g_desc.Width), h = float(g_desc.Height);
            float box[4] = { 1e9f, 1e9f, -1e9f, -1e9f };
            for (int i = 0; i < 4; ++i)
            {
                const float x = float(cut[i & 1 ? 2 : 0]) / w * 2 - 1;
                const float y = 1 - float(cut[i & 2 ? 3 : 1]) / h * 2;
                float c[4];
                for (int j = 0; j < 4; ++j)
                    c[j] = x * to_eye[0][j] + y * to_eye[1][j] + to_eye[3][j];
                if (c[3] < 0.01f)
                {
                    // Partly behind the eye: not cut at all.
                    box[0] = box[1] = -1e9f;
                    box[2] = box[3] = 1e9f;
                    break;
                }
                const float at[2] = { (c[0] / c[3] + 1) * 0.5f * w,
                                      (1 - c[1] / c[3]) * 0.5f * h };
                for (int j = 0; j < 2; ++j)
                {
                    box[j] = fminf(box[j], at[j]);
                    box[j + 2] = fmaxf(box[j + 2], at[j]);
                }
            }
            for (int j = 0; j < 4; ++j)
            {
                const float most = j & 1 ? h : w;
                const float v = j < 2 ? floorf(box[j]) : ceilf(box[j]);
                cut[j] = int(fminf(fmaxf(v, 0), most));
            }
        }

        void set_camera(char* self)
        {
            ((void (*)(char*, int, int))kCameraBlock)(self, CameraOrtho, 0);
            ((void (*)(void*, int, const void*, unsigned))kSetBlock)(
                (void*)kDriver, 0, self + kBlock, kBlockSize);
        }

        // The crosshair in its high visibility look: all but the last copy.
        // That one is the game's own drawing, right after this, by when all is
        // as the game set it but for the shader; it sets that for each piece.
        void bright_cross(char* self, const char* shader, const char* what, const RenderView& own)
        {
            static ID3D11PixelShader* ps = nullptr;
            static ID3D11Buffer* look = nullptr;
            static bool failed = false;
            ID3D11DeviceContext* const c = *(ID3D11DeviceContext**)(kDriver + 8);
            if (!look && !failed)
            {
                ID3D11Device* dev = nullptr;
                c->GetDevice(&dev);
                D3D11_BUFFER_DESC b{};
                b.ByteWidth = 16;
                b.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
                failed = FAILED(dev->CreatePixelShader(kCrossPs, sizeof(kCrossPs), nullptr, &ps)) ||
                         FAILED(dev->CreateBuffer(&b, nullptr, &look));
                dev->Release();
                if (failed)
                    log("frame: no high visibility crosshair, its shader failed");
            }
            if (failed || *(const unsigned*)(what + 0x34))
                return;
            struct { const void* vs; ID3D11PixelShader* ps; } ours = { *(const void* const*)shader, ps };
            ((void (*)(void*, const void*))kSetShader)((void*)kDriver, &ours);
            c->PSSetConstantBuffers(13, 1, &look);
            ID3D11ShaderResourceView* const symbols = *(ID3D11ShaderResourceView**)(
                self + kPictures + size_t(*(const WORD*)(what + 0x48)) * 128);
            c->PSSetShaderResources(0, 1, &symbols);
            c->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
            const bool indexed = *(void* const*)(self + 0x8C + 0xA0 * *(const WORD*)(what + 0x40) + 0x40) != nullptr;
            const unsigned first = *(const unsigned*)(what + 0x24), count = *(const unsigned*)(what + 0x30);
            RenderView& o = ((FrameViews*)(self + kFrameState))->view[CameraOrtho];
            static RenderView kept;
            kept = o;
            for (int n = 0; n < kCrossCount; ++n)
            {
                const CrossCopy& k = kCrossCopies[n];
                o = own;
                for (int m = 0; m < 3; ++m)
                    for (int i = 0; i < 4; ++i)
                    {
                        float* const row[2] = { o.world_to_screen[m][i], o.camera_to_screen[m][i] };
                        for (float* const r : row)
                        {
                            r[0] += k.x * r[3];
                            r[1] += k.y * r[3];
                        }
                    }
                set_camera(self);
                c->UpdateSubresource(look, 0, nullptr, cross_colour(k.dark), 0, 0);
                if (n == kCrossCount - 1)
                    break;
                if (indexed)
                    c->DrawIndexed(count, *(const unsigned*)(what + 0x2C), first);
                else
                    c->Draw(count, first);
            }
            o = kept;
        }

        void piece(char* self, char* list, const char* shader, const char* what, void* params)
        {
            const int group = *(const int*)(what + 0x1C);
            if (g_drawing_eye && group >= HudBlack && group <= HudGamma)
            {
                float b[4];
                const bool known = flat_box(self, shader, list, what, b);
                const bool whole = known && b[0] < -0.97f && b[1] < -0.97f &&
                                   b[2] > 0.97f && b[3] > 0.97f;
                if (config().hud_log)
                    log_piece(self, what, known, b);
                int place = whole ? Whole : Panel;
                bool cross = false;
                if ((g_hands || camera_playing()) && known && !whole)
                {
                    // Text has corners of its own, half as large.
                    const bool symbol = *(const unsigned*)(self + 0x8C + 0x60 +
                        0xA0 * *(const WORD*)(what + 0x40)) == 48;
                    const int mark = symbol && g_hands ? mark_of(b) : -1;
                    cross = is_crosshair(b, symbol);
                    place = cross && g_hands ? Aim : mark >= 0 ? Marks + mark : Panel;
                }
                if (place != g_place_set)
                {
                    RenderView& o = ((FrameViews*)(self + kFrameState))->view[CameraOrtho];
                    static RenderView panel;
                    panel = o;
                    if (place != Panel)
                        o = place == Whole ? g_whole : place == Aim ? g_cross
                                                                    : g_mark[place - Marks];
                    set_camera(self);
                    o = panel;
                    g_place_set = place;
                }
                // The game has just set it, and does so again for the next.
                int cut[4];
                memcpy(cut, what + 0x64, sizeof(cut));
                move_cut(cut, g_to_eye[place]);
                ((void (*)(void*, const int*))kSetCut)((void*)kDriver, cut);
                if (cross && config().bright_cross)
                {
                    ((void (*)(char*, char*, const char*, const char*, void*))kPiece)(
                        self, list, shader, what, params);
                    bright_cross(self, shader, what, place == Aim ? g_cross :
                                 ((FrameViews*)(self + kFrameState))->view[CameraOrtho]);
                    return;
                }
            }
            dial_piece(shader, what);
            ((void (*)(char*, char*, const char*, const char*, void*))kPiece)(
                self, list, shader, what, params);
        }

        // The lamps' shadow maps are looked up from the camera's space: the
        // camera to the world, on to the lamp's picture, and to its part of
        // the sheet all lamps share.
        void set_shadows(const char* render, char* lamps, unsigned count, const FrameViews& f)
        {
            const float w = float(*(const unsigned*)(render + kSheet));
            const float h = float(*(const unsigned*)(render + kSheet + 4));
            if (w < 1 || h < 1)
                return;
            for (unsigned i = 0; i < count; ++i)
            {
                char* const lamp = lamps + i * kLamp;
                if (!lamp[kLampHasShadow] && !lamp[kLampHasShadow + 1])
                    continue;
                const float x = 0.5f * float(*(const unsigned*)(lamp + kLampSize)) / w;
                const float y = 0.5f * float(*(const unsigned*)(lamp + kLampSize + 4)) / h;
                const Mat sheet = { { x, 0, 0, 0 }, { 0, -y, 0, 0 }, { 0, 0, 1, 0 },
                                    { x, y, 0, 1 } };
                Mat to_lamp, a, out;
                memcpy(to_lamp, lamp + kLampPicture, sizeof(to_lamp));
                mul(f.view[Camera].camera_to_world, to_lamp, a);
                mul(a, sheet, out);
                memcpy(lamp + kLampShadow, out, sizeof(out));
            }
        }

        // The lighting finds where in the world a pixel is by its place on the
        // screen, times one number, plus another: as if the middle of the
        // picture were straight ahead. In a lens it is not, and each eye would
        // see the shadows and the highlights moved to its own side.
        void decode(char* self, int view, int eye, unsigned divide)
        {
            ((void (*)(char*, int, int, unsigned))kDecode)(self, view, eye, divide);
            if (view < 0 || view >= kViews || eye < 0 || eye > 2)
                return;
            const Mat& m = ((const FrameViews*)(self + kFrameState))->view[view]
                               .screen_to_camera[eye];
            float* const start = (float*)(self + kRayStart);
            start[0] -= m[3][0];
            start[1] -= m[3][1];
        }

        // What the game itself puts into those matrices, for the log.
        void check(const FrameViews& f)
        {
            static const char* const kNames[] = { "camera", "decals", "ortho",
                                                  "weapon", "weapon decals", "mirror" };
            for (int v = 0; v < kViews; ++v)
            {
                const RenderView& r = f.view[v];
                const Mat& p = r.camera_to_screen[2];
                log("frame: %-13s scale %.4f x %.4f, offset %.3f %.3f, depth %.5f %.5f, at "
                    "%.2f %.2f %.2f", kNames[v], p[0][0], p[1][1], p[3][0], p[3][1], p[2][2],
                    p[3][2], r.camera_to_world[3][0], r.camera_to_world[3][1],
                    r.camera_to_world[3][2]);
            }
        }

        bool make_shared(ID3D11Device* dev)
        {
            if (g_sampler)
                return true;
            D3D11_BUFFER_DESC b{};
            b.ByteWidth = sizeof(Mat);
            b.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
            D3D11_RASTERIZER_DESC r{};
            r.FillMode = D3D11_FILL_SOLID;
            r.CullMode = D3D11_CULL_NONE;
            r.DepthClipEnable = TRUE;
            D3D11_SAMPLER_DESC s{};
            s.Filter = D3D11_FILTER_ANISOTROPIC;
            s.MaxAnisotropy = 4;
            s.AddressU = s.AddressV = s.AddressW = D3D11_TEXTURE_ADDRESS_CLAMP;
            s.MaxLOD = D3D11_FLOAT32_MAX;
            return SUCCEEDED(dev->CreateDeferredContext(0, &g_draw)) &&
                   SUCCEEDED(dev->CreateVertexShader(kScreenVs, sizeof(kScreenVs), nullptr, &g_vs)) &&
                   SUCCEEDED(dev->CreatePixelShader(kScreenPs, sizeof(kScreenPs), nullptr, &g_ps)) &&
                   SUCCEEDED(dev->CreateBuffer(&b, nullptr, &g_screen)) &&
                   SUCCEEDED(dev->CreateRasterizerState(&r, &g_raster)) &&
                   SUCCEEDED(dev->CreateSamplerState(&s, &g_sampler));
        }

        bool make_eyes(ID3D11Device* dev, ID3D11Texture2D* back)
        {
            D3D11_TEXTURE2D_DESC d{};
            back->GetDesc(&d);
            if (g_flat_view && d.Width == g_desc.Width && d.Height == g_desc.Height &&
                d.Format == g_desc.Format)
                return true;
            for (Eye& e : g_eye)
            {
                drop(e.target);
                drop(e.picture);
            }
            drop(g_flat_view);
            drop(g_flat);
            g_desc = d;
            log("frame: picture %u x %u, format %d, %u samples", d.Width, d.Height,
                d.Format, d.SampleDesc.Count);
            d.BindFlags = D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_RENDER_TARGET;
            d.MiscFlags = 0;
            d.MipLevels = 1;
            d.SampleDesc = { 1, 0 };
            bool ok = make_shared(dev);
            for (Eye& e : g_eye)
                ok = ok && SUCCEEDED(dev->CreateTexture2D(&d, nullptr, &e.picture)) &&
                     SUCCEEDED(dev->CreateRenderTargetView(e.picture, nullptr, &e.target));
            ok = ok && SUCCEEDED(dev->CreateTexture2D(&d, nullptr, &g_flat)) &&
                 SUCCEEDED(dev->CreateShaderResourceView(g_flat, nullptr, &g_flat_view));
            if (!ok)
                log("frame: could not make the eye pictures");
            return ok;
        }

        // The flat screen, where the player looked when it came up.
        void hang_up(ID3D11DeviceContext* ctx, const ReduxView& v)
        {
            const D3D11_VIEWPORT port = { 0, 0, float(g_desc.Width), float(g_desc.Height), 0, 1 };
            const float black[4] = { 0, 0, 0, 1 };
            const float scale = config().world_scale, h = config().screen_height * 0.5f * scale;
            Mat stand;
            stand_screen(v.head, v.valid, session_recentres(), stand);
            const float w = h * float(g_desc.Width) / float(g_desc.Height);
            for (int e = 0; e < 2; ++e)
            {
                Mat m, view, p;
                const Mat depth = { {}, {}, { 0, 0, -1.0f, 0 }, { 0, 0, -0.01f, 0 } };
                const Mat screen = { { w, 0, 0, 0 }, { 0, h, 0, 0 }, { 0, 0, 1, 0 },
                                     { 0, 0, -config().screen_distance * scale, 1 } };
                mul(v.eye[e], v.head, m);
                rigid_inverse(m, view);
                projection(v.tan[e][0], v.tan[e][1], v.tan[e][2], v.tan[e][3], depth, p);
                mul(screen, stand, m);
                mul(m, view, m);
                mul(m, p, m);
                g_draw->ClearRenderTargetView(g_eye[e].target, black);
                g_draw->UpdateSubresource(g_screen, 0, nullptr, m, 0, 0);
                g_draw->OMSetRenderTargets(1, &g_eye[e].target, nullptr);
                g_draw->RSSetViewports(1, &port);
                g_draw->RSSetState(g_raster);
                g_draw->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLESTRIP);
                g_draw->VSSetShader(g_vs, nullptr, 0);
                g_draw->VSSetConstantBuffers(0, 1, &g_screen);
                g_draw->PSSetShader(g_ps, nullptr, 0);
                g_draw->PSSetShaderResources(0, 1, &g_flat_view);
                g_draw->PSSetSamplers(0, 1, &g_sampler);
                g_draw->Draw(4, 0);
            }
            ID3D11CommandList* list = nullptr;
            if (SUCCEEDED(g_draw->FinishCommandList(FALSE, &list)) && list)
            {
                ctx->ExecuteCommandList(list, TRUE);
                list->Release();
            }
        }

        // What the game's menus are on, in tracking space: the flat screen, or
        // the panel in the main menu's scene. False: there is none.
        bool menu_screen(const ReduxView& v, const Shot& s, MenuScreen& out)
        {
            const float wide = float(g_desc.Width) / float(g_desc.Height);
            if (!s.stereo)
            {
                const float scale = config().world_scale, h = config().screen_height * 0.5f * scale;
                Mat stand;
                stand_screen(v.head, v.valid, session_recentres(), stand);
                for (int j = 0; j < 3; ++j)
                {
                    out.c[j] = stand[3][j] - stand[2][j] * config().screen_distance * scale;
                    out.x[j] = stand[0][j] * h * wide;
                    out.y[j] = stand[1][j] * h;
                }
                return true;
            }
            if (!s.menu)
                return false;
            const float d = menu_depth(s), h = s.menu_size * d;
            for (int j = 0; j < 3; ++j)
            {
                out.c[j] = out.x[j] = out.y[j] = 0;
                for (int i = 0; i < 3; ++i)
                {
                    const float by = s.base[j][i];
                    out.c[j] += (s.aim[3][i] - s.aim[2][i] * d - s.base[3][i]) * by;
                    out.x[j] += s.aim[0][i] * h * wide * by;
                    out.y[j] += s.aim[1][i] * h * by;
                }
            }
            return true;
        }

        // The last passes over the world, the empty hand in it, and the mod's
        // own menu over whatever the eyes see.
        void draw_over(ID3D11Device* dev, ID3D11DeviceContext* ctx, const ReduxView& v,
                       const Shot& s, float blur)
        {
            const bool world = s.stereo;
            MenuScreen screen;
            float from[3], to[3];
            const bool on_screen = menu_screen(v, s, screen);
            int beam = pointer_frame(v, on_screen ? &screen : nullptr, from, to);
            if (beam && !settings_ready(dev))
                beam = 0;
            ID3D11Texture2D* const eyes[2] = { g_eye[0].picture, g_eye[1].picture };
            ID3D11RenderTargetView* const targets[2] = { g_eye[0].target, g_eye[1].target };
            if (!beam && s.third && s.hands && !gamepad_on() && settings_ready(dev))
            {
                // Nobody sees the hand itself: a beam to what it points at.
                const int gun = config().left_handed ? 0 : 1;
                if (v.hand_valid[gun])
                {
                    memcpy(from, v.hand[gun][3], sizeof(from));
                    for (int i = 0; i < 3; ++i)
                    {
                        to[i] = 0;
                        for (int j = 0; j < 3; ++j)
                            to[i] += (s.point[j] - s.base[3][j]) * s.base[i][j] / s.scale;
                    }
                    beam = 1;
                }
            }
            const bool post = world && post_draw(dev, g_draw, v, eyes, targets, blur);
            const bool hand = world && settings_hand(dev, v);
            bool menu = settings_frame(dev, g_draw, v);
            if (!menu && !settings_open() && v.valid && on_screen && camera_main_menu())
                menu = settings_label(dev, g_draw, screen, s.stereo
                    ? menu_depth(s) / config().world_scale : config().screen_distance);
            if (!post && !hand && !menu && !beam)
                return;
            for (int e = 0; e < 2; ++e)
            {
                Mat m, view, p;
                const Mat depth = { {}, {}, { 0, 0, -1.0f, 0 }, { 0, 0, -0.01f, 0 } };
                mul(v.eye[e], v.head, m);
                rigid_inverse(m, view);
                projection(v.tan[e][0], v.tan[e][1], v.tan[e][2], v.tan[e][3], depth, p);
                mul(view, p, p);
                if (hand)
                    settings_hand_draw(g_draw, g_eye[e].target, g_desc.Width, g_desc.Height, p,
                                       m[3], v);
                if (beam)
                    settings_beam(g_draw, g_eye[e].target, g_desc.Width, g_desc.Height, p, m[3],
                                  from, to, beam);
                if (menu)
                    settings_draw(g_draw, g_eye[e].target, g_desc.Width, g_desc.Height, p, m[3]);
            }
            ID3D11CommandList* list = nullptr;
            if (SUCCEEDED(g_draw->FinishCommandList(FALSE, &list)) && list)
            {
                ctx->ExecuteCommandList(list, TRUE);
                list->Release();
            }
        }

        void save(ID3D11Device* dev, ID3D11DeviceContext* ctx, ID3D11Texture2D* from,
                  const wchar_t* name)
        {
            D3D11_TEXTURE2D_DESC d{};
            from->GetDesc(&d);
            const bool rgba = d.Format == DXGI_FORMAT_R8G8B8A8_UNORM ||
                              d.Format == DXGI_FORMAT_R8G8B8A8_UNORM_SRGB;
            const bool bgra = d.Format == DXGI_FORMAT_B8G8R8A8_UNORM ||
                              d.Format == DXGI_FORMAT_B8G8R8A8_UNORM_SRGB;
            if ((!rgba && !bgra) || d.SampleDesc.Count != 1)
                return;
            d.Usage = D3D11_USAGE_STAGING;
            d.BindFlags = 0;
            d.MiscFlags = 0;
            d.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
            ID3D11Texture2D* t = nullptr;
            if (FAILED(dev->CreateTexture2D(&d, nullptr, &t)))
                return;
            ctx->CopyResource(t, from);
            D3D11_MAPPED_SUBRESOURCE m{};
            if (SUCCEEDED(ctx->Map(t, 0, D3D11_MAP_READ, 0, &m)))
            {
                wchar_t path[MAX_PATH]{};
                swprintf_s(path, L"%s%s", exe_dir(), name);
                FILE* f = nullptr;
                BITMAPFILEHEADER h{};
                BITMAPINFOHEADER i{};
                h.bfType = 0x4D42;
                h.bfOffBits = sizeof(h) + sizeof(i);
                h.bfSize = h.bfOffBits + d.Width * d.Height * 4;
                i.biSize = sizeof(i);
                i.biWidth = LONG(d.Width);
                i.biHeight = -LONG(d.Height);
                i.biPlanes = 1;
                i.biBitCount = 32;
                uint32_t* row = new uint32_t[d.Width];
                if (!_wfopen_s(&f, path, L"wb") && f)
                {
                    fwrite(&h, sizeof(h), 1, f);
                    fwrite(&i, sizeof(i), 1, f);
                    for (UINT y = 0; y < d.Height; ++y)
                    {
                        memcpy(row, (char*)m.pData + size_t(y) * m.RowPitch, d.Width * 4);
                        if (rgba)
                            for (UINT x = 0; x < d.Width; ++x)
                                row[x] = (row[x] & 0xFF00FF00) | (row[x] >> 16 & 0xFF) |
                                         (row[x] & 0xFF) << 16;
                        fwrite(row, 4, d.Width, f);
                    }
                    fclose(f);
                }
                delete[] row;
                ctx->Unmap(t, 0);
            }
            t->Release();
        }

        // On whichever thread draws this frame, in place of the game's call.
        void render(void* self, unsigned flags)
        {
            if (!g_frame++)
            {
                log_install_crash_handler();
                log("frame: the first, flags %x", flags);
            }
            ID3D11Device* dev = *(ID3D11Device**)kDriver;
            ID3D11DeviceContext* ctx = *(ID3D11DeviceContext**)(kDriver + 8);
            ID3D11Texture2D* back = *(ID3D11Texture2D**)(kDriver + 0x5C0);
            if (!session_active() || !dev || !ctx || !back || !make_eyes(dev, back))
            {
                g_render(self, flags);
                return;
            }
            const double t0 = now_ms();
            const Shot s = camera_shot(*(unsigned*)((char*)self + kReadIndex));
            const ReduxView v = session_begin(dev, s.stereo, s.stereo && camera_fresh_level());
            const double t1 = now_ms();
            const bool shot = config().stereo_shot > 0 &&
                              g_frame % unsigned(config().stereo_shot) == 0;
            float blur = 0;
            if (v.valid && s.stereo)
            {
                FrameViews& f = *(FrameViews*)((char*)self + kFrameState);
                static FrameViews kept;
                ReduxView seen = v;
                view_scale(seen, s.scale);
                kept = f;
                static ULONGLONG said = 0;
                if (!said || GetTickCount64() - said > 60000)
                {
                    said = GetTickCount64();
                    check(kept);
                }
                int was[_countof(kOff)];
                for (int i = 0; i < _countof(kOff); ++i)
                {
                    was[i] = *kOff[i];
                    *kOff[i] = 0;
                }
                // Dark corners are the picture's too: each eye would see one
                // side of the world darker than the other does.
                char* const vignette = (char*)self + kList + kVignette + kListSize *
                                       (*(unsigned*)((char*)self + kReadIndex) & 1);
                const char vignette_was = *vignette;
                *vignette = 0;
                // Sprinting and explosions: ours at the edges, the game's over
                // the whole view, or none.
                char* const smear = vignette - kVignette + kBlur;
                const char smear_was = *smear;
                const float strength = *(const float*)(smear + 4);
                const float opacity = *(const float*)(smear + 8);
                // The second is what they are until something first sets them.
                if (smear_was && config().speed_blur == 1 &&
                    !(strength == 0.001f && opacity == 1.0f))
                    blur = strength * opacity;
                if (config().speed_blur != 2)
                    *smear = 0;
                char* const list = (char*)self + kListSize *
                                   (*(unsigned*)((char*)self + kReadIndex) & 1);
                char* const lamps = *(char**)(list + kLamps);
                const unsigned count = *(unsigned*)(list + kLamps + 8);
                static std::vector<float> shadows;
                shadows.resize(count * 16);
                for (unsigned i = 0; i < count; ++i)
                    memcpy(&shadows[i * 16], lamps + i * kLamp + kLampShadow, sizeof(Mat));
                for (int e = 0; e < 2; ++e)
                {
                    f = kept;
                    set_eye(f, kept, seen, e, s);
                    set_whole(kept.view[CameraOrtho], v, e, f.view[Camera].camera_to_screen[2]);
                    set_shadows((const char*)self, lamps, count, f);
                    ((void (*)(void*))kLights)(self);
                    ((void (*)(void*))kFlares)(self);
                    log_set_activity(e ? "right eye" : "left eye");
                    g_drawing_eye = true;
                    g_render(self, flags);
                    g_drawing_eye = false;
                    log_set_activity(nullptr);
                    ctx->CopyResource(g_eye[e].picture, back);
                }
                f = kept;
                for (unsigned i = 0; i < count; ++i)
                    memcpy(lamps + i * kLamp + kLampShadow, &shadows[i * 16], sizeof(Mat));
                *vignette = vignette_was;
                *smear = smear_was;
                for (int i = 0; i < _countof(kOff); ++i)
                    *kOff[i] = was[i];
            }
            else
            {
                g_render(self, flags);
                ctx->CopyResource(g_flat, back);
                if (v.valid)
                    hang_up(ctx, v);
            }
            if (v.valid)
                draw_over(dev, ctx, v, s, blur);
            const double t2 = now_ms();
            if (v.valid)
            {
                ID3D11Texture2D* const eyes[2] = { g_eye[0].picture, g_eye[1].picture };
                session_end(ctx, eyes);
                if (s.stereo)
                    ctx->CopyResource(back, g_eye[0].picture);
            }
            else
                session_end(ctx, nullptr);
            timing(t0, t1, t2, now_ms());
            if (shot && v.valid)
            {
                save(dev, ctx, g_eye[0].picture, L"hrvr_left.bmp");
                save(dev, ctx, g_eye[1].picture, L"hrvr_right.bmp");
                log("frame: saved both eyes at frame %u", g_frame);
            }
        }

        // The end of the game's own sizing: its picture is one eye.
        void safe_region(void* self)
        {
            session_start();
            if (session_active())
            {
                unsigned* const port = (unsigned*)((char*)self + kViewport);
                unsigned w = 0, h = 0;
                session_eye_size(&w, &h);
                const float part = port[2] ? float(port[0]) / float(port[2]) : 1.0f;
                port[2] = w;
                port[3] = h;
                port[0] = unsigned(float(w) * part);    // the game's resolution scale
                port[1] = unsigned(float(h) * part);
                *((char*)self + kScreenMode) = 0;       // in a window
            }
            ((void (*)(void*))kSafeRegion)(self);
        }

        // The game's limit on frames in flight reads a pixel back after each
        // one, so that processor and card take turns. The headset's own wait
        // does that job.
        void sync(void* driver)
        {
            if (!session_active())
                ((void (*)(void*))kSync)(driver);
        }

        // Our small window is not the one the player chose for the screen.
        bool remember(void* setting, int value)
        {
            return !session_active() && ((bool (*)(void*, int))kSetNumber)(setting, value);
        }

        // Only for the game's window, which would be as large as the eye.
        BOOL WINAPI adjust(RECT* r, DWORD style, BOOL menu)
        {
            if (session_active())
            {
                RECT work{};
                SystemParametersInfoW(SPI_GETWORKAREA, 0, &work, 0);
                unsigned w = 0, h = 0;
                session_eye_size(&w, &h);
                r->bottom = r->top + (work.bottom - work.top) * 7 / 10;
                r->right = r->left + LONG((r->bottom - r->top) * float(w) / float(h));
            }
            return AdjustWindowRect(r, style, menu);
        }
    }

    bool frame_install()
    {
        // The headset paces the game: setne dl becomes xor edx, edx; nop.
        for (const uintptr_t at : kRemember)
            if (!patch_call(at, kSetNumber, (void*)remember))
                return false;
        for (const uintptr_t at : kDecodeCalls)
            if (!patch_call(at, kDecode, (void*)decode))
                return false;
        if (!patch_call(kPieceCall, kPiece, (void*)piece))
            return false;
        const unsigned char was[3] = { 0x0F, 0x95, 0xC2 }, now[3] = { 0x31, 0xD2, 0x90 };
        return patch_call(kRenderCall, kRender, (void*)render) &&
               patch_call(kSafeRegionCall, kSafeRegion, (void*)safe_region) &&
               patch_call(kSyncCall, kSync, (void*)sync) &&
               patch_pointer(kAdjustImport, (void*)adjust) &&
               patch_bytes(kPresentInterval, was, now, 3);
    }
}
