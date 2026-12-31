#include "stereo.h"
#include "arms.h"
#include "bright_cross.h"
#include "gamepad.h"
#include "placing.h"
#include "camera.h"
#include "dev_command.h"
#include "hands.h"
#include "panels.h"
#include "pad.h"
#include "settings_menu.h"
#include "two_hands.h"
#include "vr_session.h"
#include "window.h"
#include "shaders/blur_ps.h"
#include "shaders/cross_ps.h"
#include "shaders/post_ps.h"
#include "../re/frame_capture.h"
#include "../common/config.h"
#include "../common/log.h"

#include <windows.h>
#include <cstdio>
#include <cstring>

namespace hrvr
{
    namespace
    {
        // hardreset.exe 1.51, image base 0x400000, no ASLR.
        const uintptr_t kCallSite = 0x0097907E;      // call RenderFrame
        const uintptr_t kRenderFrame = 0x00975880;   // stdcall(flags)
        const uintptr_t kBeginFrame = 0x0096AF70;    // BeginScene, back buffer
        const uintptr_t kFinishCamera = 0x0096B6D0;  // stdcall(camera)
        IDirect3DDevice9** const kDevice = (IDirect3DDevice9**)0x00BC1BFC;
        IDirect3DSurface9** const kBackBuffer = (IDirect3DSurface9**)0x00DCBE20;

        // Each set of three is left, right, centre; equal when mono.
        struct RenderCamera
        {
            Mat view;               // 000
            Mat view_proj[3];       // 040
            Mat proj[3];            // 100
            Mat inv_proj[3];        // 1C0
            Mat inv_view_proj[3];   // 280
            Mat inv_view;           // 340
            Mat bias_view_proj[3];  // 380, filled by kFinishCamera
            Mat bias_proj[3];       // 440, filled by kFinishCamera
        };
        static_assert(sizeof(RenderCamera) == 0x500, "render camera layout");
        RenderCamera* const kCamera = (RenderCamera*)0x00DCCA70;

        // Per-frame snapshots written by the game thread.
        const unsigned* const kSnapshot = (const unsigned*)0x00DCCA58;
        const uintptr_t kSnapshots = 0x00DCBE30;
        const size_t kSnapshotSize = 0x560;
        // One render consumes these; the next eye needs them as they were.
        const size_t kFlareCount = 0x34;    // zeroed at 0x9ADF89
        const size_t kConsumed[] = {
            0x04, 0x40, 0x4C, 0x58,         // draw lists it appends flares to
            kFlareCount,
            0x328,                          // flag cleared at 0x9ABE93
        };
        const int kConsumedCount = sizeof(kConsumed) / sizeof(kConsumed[0]);

        // Lens flares fade by an occlusion query kept per flare in this pool.
        struct Query
        {
            unsigned result, unused, state;
            IDirect3DQuery9* query;
        };
        struct FlareSlot
        {
            unsigned id, frame;
            Query* query;
            float visibility;
        };
        const int kFlareSlots = 200;
        FlareSlot* const kFlarePool = (FlareSlot*)0x00F7D5E0;
        FlareSlot g_flares[kFlareSlots];    // the right eye's, while not in use
        Query g_queries[kFlareSlots];
        bool g_flares_ready = false;

        IDirect3DSurface9* g_eye[2] = {};
        UINT g_w = 0, g_h = 0;
        unsigned g_frames = 0;

        // Moves the camera `x` metres along its own right axis.
        void shift_camera(const RenderCamera& mono, float x)
        {
            RenderCamera& c = *kCamera;
            c = mono;
            c.view[3][0] -= x;
            for (int j = 0; j < 3; ++j)
                c.inv_view[3][j] += x * mono.inv_view[0][j];
            for (int i = 0; i < 3; ++i)
            {
                mul(c.view, c.proj[i], c.view_proj[i]);
                mul(c.inv_proj[i], c.inv_view, c.inv_view_proj[i]);
            }
            ((void(__stdcall*)(void*))kFinishCamera)(&c);
        }

        bool targets(IDirect3DDevice9* dev, IDirect3DSurface9* back)
        {
            D3DSURFACE_DESC d{};
            if (FAILED(back->GetDesc(&d)))
                return false;
            if (g_eye[1] && g_w == d.Width && g_h == d.Height)
                return true;
            stereo_release();
            for (auto& e : g_eye)
                if (FAILED(dev->CreateRenderTarget(d.Width, d.Height, d.Format,
                        D3DMULTISAMPLE_NONE, 0, FALSE, &e, nullptr)))
                {
                    log("stereo: eye target %ux%u failed", d.Width, d.Height);
                    stereo_release();
                    return false;
                }
            g_w = d.Width;
            g_h = d.Height;
            log("stereo: eye targets %ux%u", g_w, g_h);
            return true;
        }

        // One headset eye: the head on the game's camera, that eye's lens.
        void headset_camera(const RenderCamera& mono, const Mat base,
                            const VrView& v, int eye)
        {
            RenderCamera& c = *kCamera;
            c = mono;
            Mat head;
            mul(v.head, base, head);
            mul(v.eye[eye], head, c.inv_view);
            rigid_inverse(c.inv_view, c.view);
            const float* t = v.tan[eye];
            for (int i = 0; i < 3; ++i)
            {
                projection(t[0], t[1], t[2], t[3], mono.proj[2], c.proj[i]);
                inverse_projection(c.proj[i], c.inv_proj[i]);
                mul(c.view, c.proj[i], c.view_proj[i]);
                mul(c.inv_proj[i], c.inv_view, c.inv_view_proj[i]);
            }
            ((void(__stdcall*)(void*))kFinishCamera)(&c);
            // Reach of the near plane, left and right (as 0x96C600 has it):
            // decides whether the camera is inside a light.
            const float n = mono.proj[2][3][2] / mono.proj[2][2][2];
            const float w = 2.0f * n * fmaxf(-t[0], t[1]);
            const float h = 2.0f * n * fmaxf(-t[2], t[3]);
            float* const reach = (float*)((BYTE*)kCamera + 0x570);
            reach[0] = reach[1] = sqrtf(w * w + h * h + n * n);
        }

        // The 2D HUD is drawn straight over the picture, edge to edge, which
        // in a headset is out of sight. This puts it on a panel along the
        // game's aim, so the crosshair stays where the shots go.
        bool g_hud_on = false;
        bool g_hand_eye = false;        // see stereo_eye
        // The engine's passes over what is solid start by clearing here.
        const uintptr_t kClearNormals = 0x008A6C93, kClearColours = 0x00976905;
        enum { NoPass, Normals, Colours } g_pass = NoPass;
        const float kMenuFrame = 0.59f; // from the main menu's camera, metres
        // Screen (x, y, 0, 1) to this eye's clip space, for the kinds of
        // drawing: the panel, the crosshair, what fills the whole view and
        // signs on things, each as far away as what it is on.
        enum { Panel, Aim, Full, Marks, PanelKinds = Marks + kMarks };
        Mark g_marks[kMarks];
        int g_mark_count = 0;
        float g_aim_metres = 0.0f;  // head to what the gun points at
        float g_huds[PanelKinds][4][4];
        float (&g_hud)[4][4] = g_huds[Panel];
        bool g_hud_live = false;    // the HUD's matrix is in c0..c3
        bool g_hud_hands = false;
        int g_hud_kind = Panel;     // the one that is set
        float g_hud_flat[4][4];     // the game's own

        // Half the panel's width and height over its distance `d`.
        void hud_panel(const Mat game, float d, float tx, float ty,
                       float (&out)[4][4])
        {
            const float hw = d * tx, hh = d * ty;
            float in[3][4] = {};    // x axis, y axis, centre
            for (int j = 0; j < 3; ++j)
            {
                in[0][j] = game[0][j] * hw;
                in[1][j] = game[1][j] * hh;
                in[2][j] = game[3][j] - game[2][j] * d;
            }
            in[2][3] = 1.0f;
            const Mat& vp = kCamera->view_proj[2];
            memset(out, 0, sizeof(g_hud));
            static const int column[3] = { 0, 1, 3 };
            for (int k = 0; k < 3; ++k)
                for (int i = 0; i < 4; ++i)
                {
                    if (i == 2)
                        continue;   // depth 0: in front of everything
                    float sum = 0.0f;
                    for (int j = 0; j < 4; ++j)
                        sum += in[k][j] * vp[j][i];
                    out[i][column[k]] = sum;
                }
        }

        // What a metre in the room is in the world, seen from outside too.
        float g_scale = 1;
        float metre() { return config().world_scale * g_scale; }

        void hud_panel(const Mat game, float metres, float (&out)[4][4])
        {
            const float ty = config().hud_size;
            hud_panel(game, metres * metre(),
                      ty * float(g_w) / float(g_h), ty, out);
        }

        // A panel as far away as the mark, moved so that the mark is on what
        // it belongs to. `head` is upright.
        void hud_mark(const Mat head, const Mark& mark, float (&out)[4][4])
        {
            float d = 0.0f;
            for (int j = 0; j < 3; ++j)
                d += (mark.point[j] - head[3][j]) * (mark.point[j] - head[3][j]);
            d = fmaxf(sqrtf(d), 0.5f);
            const float ty = config().hud_size, tx = ty * float(g_w) / float(g_h);
            Mat at;
            memcpy(at, head, sizeof(at));
            for (int j = 0; j < 3; ++j)
                at[3][j] = mark.point[j] + head[2][j] * d -
                           head[0][j] * d * tx * mark.x -
                           head[1][j] * d * ty * mark.y;
            hud_panel(at, d / metre(), out);
        }

        // Fades and the damage effect: straight ahead of the head, far away,
        // out to the widest lens.
        void hud_full(const VrView& v, int eye)
        {
            float h, u;
            vr_reach(v, &h, &u);
            const float in[3][3] = { { h, 0, 0 }, { 0, u, 0 }, { 0, 0, -1 } };
            static const int column[3] = { 0, 1, 3 };
            float (&out)[4][4] = g_huds[Full];
            memset(out, 0, sizeof(out));
            const Mat& p = kCamera->proj[2];
            for (int k = 0; k < 3; ++k)
            {
                float d[3];     // in this eye's axes; only the direction
                for (int j = 0; j < 3; ++j)
                    d[j] = in[k][0] * v.eye[eye][j][0] +
                           in[k][1] * v.eye[eye][j][1] +
                           in[k][2] * v.eye[eye][j][2];
                for (int i = 0; i < 4; ++i)
                    if (i != 2)
                        out[i][column[k]] = d[0] * p[0][i] + d[1] * p[1][i] +
                                            d[2] * p[2][i];
            }
        }

        void hud_place(const Mat game, const Mat base, bool hands,
                       const float* aim, const float* menu, const VrView& v,
                       int eye)
        {
            if (menu[0] > 0)
            {
                // Inside the metal frame the scene has for it, the size it
                // has there on a monitor.
                hud_panel(game, kMenuFrame, menu[0], menu[1], g_huds[Panel]);
                memcpy(g_huds[Aim], g_huds[Panel], sizeof(g_huds[Aim]));
            }
            else if (hands)
            {
                // Before the head, upright; only the crosshair is the gun's.
                Mat head, upright;
                mul(v.head, base, head);
                camera_level(head, upright);
                hud_panel(upright, config().hud_distance, g_huds[Panel]);
                for (int i = 0; i < g_mark_count; ++i)
                    hud_mark(upright, g_marks[i], g_huds[Marks + i]);
                // It lies on what the gun points at, as large as it was.
                Mat at;
                memcpy(at, game, sizeof(at));
                float d = 0.0f;
                for (int j = 0; j < 3; ++j)
                    d += (aim[j] - head[3][j]) * (aim[j] - head[3][j]);
                d = fmaxf(sqrtf(d), 0.1f);
                g_aim_metres = d;
                for (int j = 0; j < 3; ++j)
                    at[3][j] = aim[j] + game[2][j] * d;
                hud_panel(at, d / metre(), g_huds[Aim]);
            }
            else
            {
                hud_panel(game, config().hud_distance, g_huds[Panel]);
                memcpy(g_huds[Aim], g_huds[Panel], sizeof(g_huds[Aim]));
            }
            hud_full(v, eye);
            g_hud_hands = hands;
            g_hud_live = false;
            g_hud_on = true;
        }

        void hud_matrix(const float* m, const float (&h)[4][4], float* room)
        {
            for (int i = 0; i < 4; ++i)
                for (int j = 0; j < 4; ++j)
                    room[i * 4 + j] = h[i][0] * m[j] + h[i][1] * m[4 + j] +
                                      h[i][3] * m[12 + j];
        }

        // Where on the flat screen a HUD draw lands, -1..1.
        bool hud_box(IDirect3DDevice9* dev, UINT start, UINT verts, float box[4])
        {
            IDirect3DVertexDeclaration9* decl = nullptr;
            IDirect3DVertexBuffer9* vb = nullptr;
            D3DVERTEXELEMENT9 el[MAXD3DDECLLENGTH + 1];
            UINT n = 0, offset = 0, stride = 0;
            int at = -1;
            if (SUCCEEDED(dev->GetVertexDeclaration(&decl)) && decl)
            {
                if (SUCCEEDED(decl->GetDeclaration(el, &n)))
                    for (UINT i = 0; i < n && el[i].Stream != 0xFF; ++i)
                        if (el[i].Usage == D3DDECLUSAGE_POSITION &&
                            el[i].UsageIndex == 0 && el[i].Stream == 0 &&
                            el[i].Type >= D3DDECLTYPE_FLOAT2 &&
                            el[i].Type <= D3DDECLTYPE_FLOAT4)
                            at = el[i].Offset;
                decl->Release();
            }
            if (at < 0 || FAILED(dev->GetStreamSource(0, &vb, &offset, &stride)) ||
                !vb)
                return false;
            // DXVK keeps dynamic buffers mapped, so this does not wait.
            D3DVERTEXBUFFER_DESC d{};
            void* p = nullptr;
            const UINT from = offset + start * stride;
            bool ok = stride && SUCCEEDED(vb->GetDesc(&d)) &&
                      (d.Usage & D3DUSAGE_DYNAMIC) && from + verts * stride <= d.Size &&
                      SUCCEEDED(vb->Lock(from, verts * stride, &p,
                                         D3DLOCK_NOOVERWRITE | D3DLOCK_NOSYSLOCK));
            if (ok)
            {
                float c[12];
                ok = SUCCEEDED(dev->GetVertexShaderConstantF(16, c, 3));
                box[0] = box[1] = 1e9f;
                box[2] = box[3] = -1e9f;
                for (UINT i = 0; ok && i < verts; ++i)
                {
                    float v[2];
                    memcpy(v, (BYTE*)p + i * stride + at, sizeof(v));
                    const float x = v[0] * c[0] + v[1] * c[1] + c[3];
                    const float y = v[0] * c[4] + v[1] * c[5] + c[7];
                    const float sx = x * g_hud_flat[0][0] + y * g_hud_flat[0][1] + g_hud_flat[0][3];
                    const float sy = x * g_hud_flat[1][0] + y * g_hud_flat[1][1] + g_hud_flat[1][3];
                    box[0] = fminf(box[0], sx);
                    box[1] = fminf(box[1], sy);
                    box[2] = fmaxf(box[2], sx);
                    box[3] = fmaxf(box[3], sy);
                }
                vb->Unlock();
            }
            vb->Release();
            return ok;
        }

        // Shadow lookups go from eye space to the shadow map, but the game
        // thread makes them for its own camera. This turns this eye's space
        // into that camera's.
        bool g_shadow_on = false;
        Mat g_eye_to_game;
        const uintptr_t kSpotShadow = 0x008A517F;   // c9..c13, matrix first
        const uintptr_t kSunShadow = 0x008A4A6A;    // c8..c11

        void shadow_space(const Mat game)
        {
            Mat view;
            rigid_inverse(game, view);
            mul(kCamera->inv_view, view, g_eye_to_game);
            g_shadow_on = true;
        }

        IDirect3DTexture9* g_flat = nullptr;    // the picture on the screen
        IDirect3DStateBlock9* g_state = nullptr;

        DWORD g_text_depth = D3DCMP_LESSEQUAL;  // see stereo_near_text
        D3DVIEWPORT9 g_dial_view;               // see stereo_dial

        struct Dot { float x, y, z; DWORD colour; };

        bool room_ready(IDirect3DDevice9* dev)
        {
            return g_state ||
                   SUCCEEDED(dev->CreateStateBlock(D3DSBT_ALL, &g_state));
        }

        // Plain drawing into the finished eyes, in tracking space, without
        // depth; the game's state is put back afterwards.
        struct RoomDraw
        {
            IDirect3DDevice9* dev = nullptr;
            IDirect3DSurface9 *rt[4]{}, *depth = nullptr;

            void begin(IDirect3DDevice9* d)
            {
                dev = d;
                g_state->Capture();
                for (DWORD i = 0; i < 4; ++i)
                    dev->GetRenderTarget(i, &rt[i]);
                dev->GetDepthStencilSurface(&depth);
                for (DWORD i = 1; i < 4; ++i)
                    dev->SetRenderTarget(i, nullptr);
                dev->SetDepthStencilSurface(nullptr);
                dev->SetVertexShader(nullptr);
                dev->SetPixelShader(nullptr);
                static const D3DRENDERSTATETYPE off[] = { D3DRS_ZENABLE,
                    D3DRS_ZWRITEENABLE, D3DRS_ALPHABLENDENABLE,
                    D3DRS_ALPHATESTENABLE, D3DRS_STENCILENABLE, D3DRS_LIGHTING,
                    D3DRS_FOGENABLE, D3DRS_SCISSORTESTENABLE,
                    D3DRS_SRGBWRITEENABLE, D3DRS_CLIPPLANEENABLE };
                for (auto s : off)
                    dev->SetRenderState(s, 0);
                dev->SetRenderState(D3DRS_CULLMODE, D3DCULL_NONE);
                dev->SetRenderState(D3DRS_FILLMODE, D3DFILL_SOLID);
                dev->SetRenderState(D3DRS_COLORWRITEENABLE, 0xF);
                dev->SetTextureStageState(0, D3DTSS_COLOROP, D3DTOP_SELECTARG1);
                dev->SetTextureStageState(0, D3DTSS_COLORARG1, D3DTA_TEXTURE);
                dev->SetTextureStageState(0, D3DTSS_ALPHAOP, D3DTOP_DISABLE);
                dev->SetTextureStageState(0, D3DTSS_TEXCOORDINDEX, 0);
                dev->SetTextureStageState(0, D3DTSS_TEXTURETRANSFORMFLAGS, 0);
                dev->SetTextureStageState(1, D3DTSS_COLOROP, D3DTOP_DISABLE);
                dev->SetTextureStageState(1, D3DTSS_ALPHAOP, D3DTOP_DISABLE);
                dev->SetSamplerState(0, D3DSAMP_MINFILTER, D3DTEXF_LINEAR);
                dev->SetSamplerState(0, D3DSAMP_MAGFILTER, D3DTEXF_LINEAR);
                dev->SetSamplerState(0, D3DSAMP_MIPFILTER, D3DTEXF_NONE);
                dev->SetSamplerState(0, D3DSAMP_SRGBTEXTURE, 0);
                dev->SetSamplerState(0, D3DSAMP_ADDRESSU, D3DTADDRESS_CLAMP);
                dev->SetSamplerState(0, D3DSAMP_ADDRESSV, D3DTADDRESS_CLAMP);
                dev->BeginScene();
            }

            void eye(const VrView& v, int e)
            {
                const Mat identity = { {1,0,0,0}, {0,1,0,0}, {0,0,1,0}, {0,0,0,1} };
                Mat depth_terms{};      // near 0.05, far 100
                depth_terms[2][2] = 100.0f / (0.05f - 100.0f);
                depth_terms[3][2] = 0.05f * depth_terms[2][2];
                Mat world, view, proj;
                mul(v.eye[e], v.head, world);
                rigid_inverse(world, view);
                const float* t = v.tan[e];
                projection(t[0], t[1], t[2], t[3], depth_terms, proj);
                dev->SetRenderTarget(0, g_eye[e]);
                dev->SetTransform(D3DTS_WORLD, (const D3DMATRIX*)identity);
                dev->SetTransform(D3DTS_VIEW, (const D3DMATRIX*)view);
                dev->SetTransform(D3DTS_PROJECTION, (const D3DMATRIX*)proj);
            }

            void end()
            {
                dev->EndScene();
                for (DWORD i = 0; i < 4; ++i)
                {
                    if (rt[i] || i)
                        dev->SetRenderTarget(i, rt[i]);
                    if (rt[i])
                        rt[i]->Release();
                }
                dev->SetDepthStencilSurface(depth);
                if (depth)
                    depth->Release();
                g_state->Apply();
            }
        };

        // What the menus are on, in tracking space: the flat screen, or the
        // panel in the main menu's scene. Centre, half width, half height.
        struct Screen { float c[3], x[3], y[3]; };
        Screen g_screen{};
        bool g_screen_on = false;       // drawn in the frame just finished
        bool g_screen_room = false;     // it is the one in the scene

        // Where the gun hand points on it, 0..1 from the top left.
        bool aim_at_screen(const VrView& v, const Screen& s, float at[2])
        {
            const int hand = config().left_handed ? 0 : 1;
            // A gamepad has the menus' own way of choosing.
            if (!config().controls || !v.valid || !v.hand_valid[hand] || gamepad_on())
                return false;
            const Mat& m = v.hand[hand];
            const float n[3] = { s.x[1] * s.y[2] - s.x[2] * s.y[1],
                                 s.x[2] * s.y[0] - s.x[0] * s.y[2],
                                 s.x[0] * s.y[1] - s.x[1] * s.y[0] };
            float dn = 0, on = 0, nn = 0, xx = 0, yy = 0;
            for (int j = 0; j < 3; ++j)
            {
                dn += m[2][j] * n[j];
                on += (m[3][j] - s.c[j]) * n[j];
                nn += n[j] * n[j];
                xx += s.x[j] * s.x[j];
                yy += s.y[j] * s.y[j];
            }
            // The menu in the scene is within arm's reach: a hand through it
            // still points along its line.
            if (nn <= 0 || dn < 0.05f * sqrtf(nn) ||
                on < -0.5f * config().world_scale * sqrtf(nn))
                return false;
            float px = 0, py = 0;
            for (int j = 0; j < 3; ++j)
            {
                const float d = m[3][j] - m[2][j] * on / dn - s.c[j];
                px += d * s.x[j] / xx;
                py += d * s.y[j] / yy;
            }
            at[0] = (px + 1) * 0.5f;
            at[1] = (1 - py) * 0.5f;
            return at[0] >= 0 && at[0] <= 1 && at[1] >= 0 && at[1] <= 1;
        }

        void point_at_menu()
        {
            const VrInput in = vr_input();
            float at[2];
            const bool test = config().fake_headset && config().fake_point_x > 0;
            if (test)
            {
                at[0] = config().fake_point_x;
                at[1] = config().fake_point_y;
            }
            const bool on = g_screen_on && !camera_in_game() && !menu_open() &&
                in.active && (test || aim_at_screen(vr_view(), g_screen, at));
            // A trigger still held from the game is not a click.
            static bool armed = false;
            const int hand = config().left_handed ? 0 : 1;
            const bool press = in.trigger[hand] > 0.6f || in.primary[hand];
            if (camera_in_game() || menu_open())
                armed = false;
            else if (!press)
                armed = true;
            window_point(on ? at : nullptr, armed && press);
        }

        // The cursor, and a beam to it from the hand that points: two strips
        // of four.
        int pointer(const VrView& v, const Screen& s, Dot (&dot)[8])
        {
            float at[2], hit[2];
            if (!window_cursor(at))
                return 0;
            float xx = 0, yy = 0, p[3], ex[3], ey[3];
            for (int j = 0; j < 3; ++j)
            {
                xx += s.x[j] * s.x[j];
                yy += s.y[j] * s.y[j];
            }
            xx = sqrtf(xx);
            yy = sqrtf(yy);
            for (int j = 0; j < 3; ++j)
            {
                p[j] = s.c[j] + s.x[j] * (at[0] * 2 - 1) + s.y[j] * (1 - at[1] * 2);
                ex[j] = s.x[j] / xx;
                ey[j] = s.y[j] / yy;
            }
            const float size = yy * 0.012f, t = 0.0015f * config().world_scale;
            const DWORD white = 0xFFE8F8FF, dim = 0xFF2A5A66;
            auto put = [&](int i, const float* o, float dx, float dy, DWORD c) {
                dot[i] = { o[0] + ex[0] * dx + ey[0] * dy,
                           o[1] + ex[1] * dx + ey[1] * dy,
                           o[2] + ex[2] * dx + ey[2] * dy, c };
            };
            put(0, p, 0, size, white);
            put(1, p, size, 0, white);
            put(2, p, -size, 0, white);
            put(3, p, 0, -size, white);
            if (!aim_at_screen(v, s, hit))
                return 4;
            const float* o = v.hand[config().left_handed ? 0 : 1][3];
            put(4, o, -t, 0, dim);
            put(5, o, t, 0, dim);
            put(6, p, -t, 0, white);
            put(7, p, t, 0, white);
            return 8;
        }

        void draw_dots(IDirect3DDevice9* dev, const Dot* dot, int dots)
        {
            dev->SetFVF(D3DFVF_XYZ | D3DFVF_DIFFUSE);
            dev->SetTextureStageState(0, D3DTSS_COLORARG1, D3DTA_DIFFUSE);
            for (int i = 0; i < dots; i += 4)
                dev->DrawPrimitiveUP(D3DPT_TRIANGLESTRIP, 2, dot + i,
                                     sizeof(dot[0]));
        }

        // Menus, films and loading: the game's flat picture on a screen in
        // front of the player.
        bool flat_screen(IDirect3DDevice9* dev, IDirect3DSurface9* back)
        {
            if (!targets(dev, back))
                return false;
            D3DSURFACE_DESC d{};
            back->GetDesc(&d);
            if (!g_flat && FAILED(dev->CreateTexture(d.Width, d.Height, 1,
                    D3DUSAGE_RENDERTARGET, d.Format, D3DPOOL_DEFAULT, &g_flat,
                    nullptr)))
                return false;
            if (!room_ready(dev))
                return false;
            IDirect3DSurface9* pic = nullptr;
            if (FAILED(g_flat->GetSurfaceLevel(0, &pic)))
                return false;
            dev->StretchRect(back, nullptr, pic, nullptr, D3DTEXF_NONE);
            pic->Release();

            RoomDraw room;
            room.begin(dev);
            dev->SetTexture(0, g_flat);

            const float scale = config().world_scale;
            const float y = config().screen_height * 0.5f * scale;
            const float x = y * float(d.Width) / float(d.Height);
            const float z = -config().screen_distance * scale;
            const float hu = 0.5f / d.Width, hv = 0.5f / d.Height;
            float quad[4][5] = { { -x, y, z, hu, hv },
                                       { x, y, z, 1 + hu, hv },
                                       { -x, -y, z, hu, 1 + hv },
                                       { x, -y, z, 1 + hu, 1 + hv } };
            const VrView v = vr_view();
            Mat s;
            stand_screen(v.head, v.valid, vr_recentres(), s);
            for (auto& q : quad)
            {
                const float p[3] = { q[0], q[1], q[2] };
                for (int j = 0; j < 3; ++j)
                    q[j] = p[0] * s[0][j] + p[1] * s[1][j] + p[2] * s[2][j] + s[3][j];
            }
            for (int j = 0; j < 3; ++j)
            {
                g_screen.c[j] = z * s[2][j] + s[3][j];
                g_screen.x[j] = x * s[0][j];
                g_screen.y[j] = y * s[1][j];
            }
            g_screen_on = true;
            Dot dot[8];
            const int dots = pointer(v, g_screen, dot);
            for (int e = 0; e < 2; ++e)
            {
                room.eye(v, e);
                dev->Clear(0, nullptr, D3DCLEAR_TARGET, 0xFF000000, 1.0f, 0);
                dev->SetFVF(D3DFVF_XYZ | D3DFVF_TEX1);
                dev->SetTextureStageState(0, D3DTSS_COLORARG1, D3DTA_TEXTURE);
                dev->DrawPrimitiveUP(D3DPT_TRIANGLESTRIP, 2, quad,
                                     sizeof(quad[0]));
                draw_dots(dev, dot, dots);
            }
            room.end();
            return true;
        }

        // The panel in the main menu's scene, for pointing at it.
        void room_screen(const Mat game, const Mat base, const float* menu)
        {
            Mat back, m;
            rigid_inverse(base, back);
            mul(game, back, m);
            for (int j = 0; j < 3; ++j)
            {
                g_screen.c[j] = m[3][j] - m[2][j] * kMenuFrame;
                g_screen.x[j] = m[0][j] * kMenuFrame * menu[0];
                g_screen.y[j] = m[1][j] * kMenuFrame * menu[1];
            }
            g_screen_on = g_screen_room = true;
        }

        bool room_pointer(IDirect3DDevice9* dev, const VrView& v)
        {
            Dot dot[8];
            const int dots = pointer(v, g_screen, dot);
            if (!dots || !room_ready(dev))
                return false;
            RoomDraw room;
            room.begin(dev);
            for (int e = 0; e < 2; ++e)
            {
                room.eye(v, e);
                draw_dots(dev, dot, dots);
            }
            room.end();
            return true;
        }

        // How dark the comfort vignette is now, 0..1: quick to come, slower
        // to go.
        float vignette()
        {
            static float amount = 0;
            static DWORD last = 0;
            const DWORD now = GetTickCount();
            const float dt = fminf((now - last) * 0.001f, 0.1f);
            last = now;
            const int on = config().vignette;
            bool wanted = menu_vignette();
            if (on && !menu_open() && camera_in_game())
            {
                const VrInput in = vr_input();
                const float* walk = in.stick[vr_move_hand()];
                if ((on & 2) && in.active &&
                    walk[0] * walk[0] + walk[1] * walk[1] > 0.04f)
                    wanted = true;
                if ((on & 2) && gamepad_on() && gamepad_walk() > 0.25f)
                    wanted = true;
                if ((on & 1) && config().snap_turn > 0)
                {
                    // Over before it could fade in: dark at once.
                    const DWORD at = hands_snapped();
                    if (at && now - at < 150)
                        amount = 1;
                }
                else if ((on & 1) && fabsf(vr_turn_stick()) > 0.15f)
                    wanted = true;
            }
            amount += wanted ? dt / 0.12f : -dt / 0.3f;
            amount = fmaxf(0.0f, fminf(1.0f, amount));
            return amount;
        }

        // The game's radial blur: how strong it is now, 0 when we do not draw
        // it. The engine's own pass is switched at the place where it decides.
        float speed_blur()
        {
            BYTE* const draws = (BYTE*)0x008EC290;  // mov ecx, 1
            static int ready = 0;                   // -1: leave it alone
            DWORD old = 0;
            if (!ready)
            {
                ready = draws[-1] == 0xB9 && VirtualProtect(draws, 1,
                    PAGE_EXECUTE_READWRITE, &old) ? 1 : -1;
                if (ready < 0)
                    log("stereo: the game's blur could not be switched");
            }
            if (ready < 0)
                return 0;
            const BYTE want = config().speed_blur == 2;
            if (*draws != want)
                *draws = want;
            if (config().speed_blur != 1)
                return 0;
            const float strength = *(const float*)0x00F7BC14;
            const float alpha = *(const float*)0x00F7BC18;
            // What they are after a load, until the first sprint or explosion.
            return strength == 0.001f && alpha == 1.0f ? 0 : strength * alpha;
        }

        IDirect3DTexture9* g_post = nullptr;    // copy of the eye being done
        IDirect3DPixelShader9* g_blur_shader = nullptr;
        IDirect3DPixelShader9* g_post_shader = nullptr;
        bool g_post_failed = false;
        const float kBlurReach = 70.0f;

        // Speed blur, sharpening and vignette over both finished eyes.
        bool post_process(IDirect3DDevice9* dev, const VrView& v)
        {
            const float dark = vignette(), sharp = config().sharpening;
            const float blur = speed_blur();
            const bool last = dark > 0 || sharp > 0, first = blur > 1e-4f;
            if ((!first && !last) || g_post_failed || !room_ready(dev))
                return false;
            D3DSURFACE_DESC d{};
            g_eye[0]->GetDesc(&d);
            IDirect3DSurface9* copy = nullptr;
            if ((!g_post && FAILED(dev->CreateTexture(d.Width, d.Height, 1,
                     D3DUSAGE_RENDERTARGET, d.Format, D3DPOOL_DEFAULT, &g_post,
                     nullptr))) ||
                (!g_post_shader && FAILED(dev->CreatePixelShader(
                     (const DWORD*)kPostShader, &g_post_shader))) ||
                (!g_blur_shader && FAILED(dev->CreatePixelShader(
                     (const DWORD*)kBlurShader, &g_blur_shader))) ||
                FAILED(g_post->GetSurfaceLevel(0, &copy)))
            {
                g_post_failed = true;
                log("stereo: no sharpening or vignette, their pass failed");
                return false;
            }
            const float w = float(d.Width), h = float(d.Height);
            struct { float x, y, z, rhw, u, v; } quad[4];
            for (int i = 0; i < 4; ++i)
            {
                const float u = i & 1 ? 1.0f : 0.0f, t = i & 2 ? 1.0f : 0.0f;
                quad[i] = { u * w - 0.5f, t * h - 0.5f, 0, 1, u, t };
            }
            // The clear circle, in tangents from straight ahead.
            const float inner = 1.0f - 0.75f * config().vignette_strength;
            const float ring[4] = { inner, 1 / 0.3f, dark, 0 };
            const float texel[4] = { 1 / w, 1 / h, sharp, 0 };
            RoomDraw room;
            room.begin(dev);
            dev->SetPixelShaderConstantF(0, texel, 1);
            // The blur's own clear circle and how far it smears at the edge.
            const float edge[4] = {
                0.35f, 1 / 0.6f, fminf(blur * kBlurReach *
                    config().speed_blur_strength, 0.3f), 0 };
            for (int i = first ? 0 : 2; i < (last ? 4 : 2); ++i)
            {
                const int e = i & 1;
                dev->SetPixelShader(i < 2 ? g_blur_shader : g_post_shader);
                dev->SetPixelShaderConstantF(2, i < 2 ? edge : ring, 1);
                const float* t = v.tan[e];
                const float lens[4] = { t[1] - t[0], t[2] - t[3], t[0], t[3] };
                dev->StretchRect(g_eye[e], nullptr, copy, nullptr, D3DTEXF_NONE);
                dev->SetRenderTarget(0, g_eye[e]);
                dev->SetTexture(0, g_post);
                dev->SetPixelShaderConstantF(1, lens, 1);
                dev->SetFVF(D3DFVF_XYZRHW | D3DFVF_TEX1);
                dev->DrawPrimitiveUP(D3DPT_TRIANGLESTRIP, 2, quad, sizeof(quad[0]));
            }
            room.end();
            copy->Release();
            return true;
        }

        // The hand without the gun: a see-through cube.
        bool hand_draw(IDirect3DDevice9* dev, const VrView& v)
        {
            if (arms_shown())
                return false;
            const OffHand state = two_hands_state();
            const int off = config().left_handed ? 1 : 0;
            if (state == OffHand::Hidden || !v.hand_valid[off] || !room_ready(dev))
                return false;
            const Mat& m = v.palm[off];
            const float half = 0.035f * config().world_scale;
            const DWORD alpha = state == OffHand::Away ? 0x60000000 : 0x98000000;
            // Grey; lighter where it can take the gun.
            const float grey = state == OffHand::Away ? 150.0f : 225.0f;
            RoomDraw room;
            room.begin(dev);
            dev->SetRenderState(D3DRS_ALPHABLENDENABLE, TRUE);
            dev->SetRenderState(D3DRS_SEPARATEALPHABLENDENABLE, FALSE);
            dev->SetRenderState(D3DRS_BLENDOP, D3DBLENDOP_ADD);
            dev->SetRenderState(D3DRS_SRCBLEND, D3DBLEND_SRCALPHA);
            dev->SetRenderState(D3DRS_DESTBLEND, D3DBLEND_INVSRCALPHA);
            dev->SetTextureStageState(0, D3DTSS_COLORARG1, D3DTA_DIFFUSE);
            dev->SetTextureStageState(0, D3DTSS_ALPHAOP, D3DTOP_SELECTARG1);
            dev->SetTextureStageState(0, D3DTSS_ALPHAARG1, D3DTA_DIFFUSE);
            dev->SetFVF(D3DFVF_XYZ | D3DFVF_DIFFUSE);
            for (int e = 0; e < 2; ++e)
            {
                room.eye(v, e);
                Mat eye;
                mul(v.eye[e], v.head, eye);
                for (int f = 0; f < 6; ++f)
                {
                    // Only the sides that face the eye: they never overlap.
                    const int a = f / 2, b = (a + 1) % 3, d = (a + 2) % 3;
                    const float s = f & 1 ? half : -half;
                    float facing = 0;
                    for (int j = 0; j < 3; ++j)
                        facing += (eye[3][j] - m[3][j] - m[a][j] * s) * m[a][j] * s;
                    if (facing <= 0)
                        continue;
                    // Lit from above.
                    const float light = 0.75f + 0.25f * m[a][1] * (f & 1 ? 1.0f : -1.0f);
                    const DWORD colour = alpha | DWORD(grey * light) * 0x010101;
                    Dot q[4];
                    for (int i = 0; i < 4; ++i)
                    {
                        float at[3];
                        for (int j = 0; j < 3; ++j)
                            at[j] = m[3][j] + m[a][j] * s +
                                    m[b][j] * (i & 1 ? half : -half) +
                                    m[d][j] * (i & 2 ? half : -half);
                        q[i] = { at[0], at[1], at[2], colour };
                    }
                    dev->DrawPrimitiveUP(D3DPT_TRIANGLESTRIP, 2, q, sizeof(q[0]));
                }
            }
            room.end();
            return true;
        }

        // The settings menu, over everything in both eyes.
        void menu_draw(IDirect3DDevice9* dev, const VrView& v)
        {
            const MenuPanel& m = menu_panel();
            if (!room_ready(dev))
                return;
            float quad[4][5];
            for (int i = 0; i < 4; ++i)
            {
                memcpy(quad[i], m.corner[i], 3 * sizeof(float));
                quad[i][3] = i & 1 ? 1.0f : 0.0f;
                quad[i][4] = i & 2 ? 1.0f : 0.0f;
            }
            const DWORD c = m.hit ? 0xFF40E0FF : 0xFF2A5A66;
            const float t = 0.0015f * config().world_scale;
            const float (&l)[2][3] = m.laser;
            const Dot beam[4] = { { l[0][0] - t, l[0][1], l[0][2], c },
                                  { l[0][0] + t, l[0][1], l[0][2], c },
                                  { l[1][0] - t, l[1][1], l[1][2], c },
                                  { l[1][0] + t, l[1][1], l[1][2], c } };
            RoomDraw room;
            room.begin(dev);
            dev->SetTexture(0, m.picture);
            dev->SetRenderState(D3DRS_ALPHABLENDENABLE, TRUE);
            dev->SetRenderState(D3DRS_SEPARATEALPHABLENDENABLE, FALSE);
            dev->SetRenderState(D3DRS_BLENDOP, D3DBLENDOP_ADD);
            dev->SetRenderState(D3DRS_SRCBLEND, D3DBLEND_ONE);
            dev->SetRenderState(D3DRS_DESTBLEND, D3DBLEND_INVSRCALPHA);
            dev->SetTextureStageState(0, D3DTSS_ALPHAOP, D3DTOP_SELECTARG1);
            for (int e = 0; e < 2; ++e)
            {
                room.eye(v, e);
                if (m.alone)
                    dev->Clear(0, nullptr, D3DCLEAR_TARGET, 0xFF06090B, 1.0f, 0);
                dev->SetFVF(D3DFVF_XYZ | D3DFVF_TEX1);
                dev->SetTextureStageState(0, D3DTSS_COLORARG1, D3DTA_TEXTURE);
                dev->SetTextureStageState(0, D3DTSS_ALPHAARG1, D3DTA_TEXTURE);
                dev->DrawPrimitiveUP(D3DPT_TRIANGLESTRIP, 2, quad,
                                     sizeof(quad[0]));
                if (!m.has_laser)
                    continue;
                dev->SetFVF(D3DFVF_XYZ | D3DFVF_DIFFUSE);
                dev->SetTextureStageState(0, D3DTSS_COLORARG1, D3DTA_DIFFUSE);
                dev->SetTextureStageState(0, D3DTSS_ALPHAARG1, D3DTA_DIFFUSE);
                dev->DrawPrimitiveUP(D3DPT_TRIANGLESTRIP, 2, beam,
                                     sizeof(beam[0]));
            }
            room.end();
        }

        // The monitor shows the left eye, or both for a test.
        void mirror(IDirect3DDevice9* dev, IDirect3DSurface9* back)
        {
            const LONG w = (LONG)g_w, h = (LONG)g_h;
            const RECT half[2] = { { 0, 0, w / 2, h }, { w / 2, 0, w, h } };
            if (vr_active() && !config().fake_headset)
                dev->StretchRect(g_eye[0], nullptr, back, nullptr, D3DTEXF_NONE);
            else
                for (int eye = 0; eye < 2; ++eye)
                    dev->StretchRect(g_eye[eye], nullptr, back, &half[eye],
                                     D3DTEXF_LINEAR);
        }

        bool g_eyes_drawn = false;      // since the last Present
        bool g_eyes_world = false;      // and with the world, not the screen
        bool g_eyes_hold = false;       // the last frame's picture stays
        DWORD g_eyes_at = 0;            // when the last 3D one was drawn

        // For telling HUD drawings apart: texture, size and place.
        // The first texture's size, 0 x 0 when there is none.
        D3DSURFACE_DESC texture_size(IDirect3DDevice9* dev, void** which = nullptr)
        {
            IDirect3DBaseTexture9* t = nullptr;
            D3DSURFACE_DESC d{};
            dev->GetTexture(0, &t);
            if (t && t->GetType() == D3DRTYPE_TEXTURE)
                ((IDirect3DTexture9*)t)->GetLevelDesc(0, &d);
            if (t)
                t->Release();
            if (which)
                *which = t;
            return d;
        }

        // Crosshairs are drawn about the middle, though not all as far down as
        // up: the grenade launcher's has a range scale below. All are in the
        // game's one large picture of symbols, which text and boxes are not.
        bool is_crosshair(IDirect3DDevice9* dev, const float* b)
        {
            // Both in half heights of the picture, whatever its shape. The
            // Smartgun's is a square that spins: 0.30 wide, 0.43 at 45 degrees.
            const float w = (b[2] - b[0]) * float(g_w) / float(g_h);
            const float h = b[3] - b[1];
            const float x = fabsf(b[0] + b[2]), y = fabsf(b[1] + b[3]);
            // Messages open from a thin line and end up taller; text is flat.
            if (w > 0.5f || h > 0.55f || w < h * 0.5f || w > h * 2)
                return false;
            if (x < 0.02f && y < 0.02f)
                return true;
            // Scales below it; the Mortar's grows to the right as it reloads.
            return x < 0.05f && b[1] < -0.02f && b[3] > 0.02f &&
                   texture_size(dev).Width >= 1024;
        }

        // The sign it is part of, or -1. The Smartgun's is a whole scope with
        // its readings, 0.7 wide. Text and hints come from smaller textures.
        int mark_of(IDirect3DDevice9* dev, const float* b)
        {
            int best = -1;
            float least = 0.2f;
            if (!g_mark_count || b[2] - b[0] > 0.9f || b[3] - b[1] > 0.8f ||
                texture_size(dev).Width < 1024)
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

        IDirect3DPixelShader9* g_cross_shader = nullptr;

        // The crosshair in its high visibility look, instead of the game's.
        bool bright_cross(IDirect3DDevice9* dev, D3DPRIMITIVETYPE type, UINT start,
                          UINT prims, int kind)
        {
            static bool failed = false;
            if (!g_cross_shader && !failed && FAILED(dev->CreatePixelShader(
                    (const DWORD*)kCrossShader, &g_cross_shader)))
            {
                failed = true;
                log("stereo: no high visibility crosshair, its shader failed");
            }
            if (!g_cross_shader)
                return false;
            IDirect3DPixelShader9* was = nullptr;
            float colour[4];
            if (FAILED(dev->GetPixelShader(&was)) ||
                FAILED(dev->GetPixelShaderConstantF(0, colour, 1)))
            {
                if (was)
                    was->Release();
                return false;
            }
            float room[16];
            hud_matrix(&g_hud_flat[0][0], g_huds[kind], room);
            dev->SetPixelShader(g_cross_shader);
            for (const CrossCopy& c : kCrossCopies)
            {
                float m[16];
                memcpy(m, room, sizeof(m));
                for (int i = 0; i < 4; ++i)
                {
                    m[i] += c.x * room[12 + i];
                    m[4 + i] += c.y * room[12 + i];
                }
                dev->SetVertexShaderConstantF(0, m, 4);
                dev->SetPixelShaderConstantF(0, cross_colour(c.dark), 1);
                dev->DrawPrimitive(type, start, prims);
            }
            // The last was in its own place.
            g_hud_kind = kind;
            dev->SetPixelShaderConstantF(0, colour, 1);
            dev->SetPixelShader(was);
            if (was)
                was->Release();
            return true;
        }

        void log_hud(IDirect3DDevice9* dev, UINT prims, const float* b, int kind)
        {
            static unsigned seen[400];
            static int count = 0;
            void* t = nullptr;
            const D3DSURFACE_DESC d = texture_size(dev, &t);
            if (config().hud_log == 2 && camera_in_game() && d.Width >= 1024 &&
                b[0] < 0 && b[1] < 0 && b[2] > 0 && b[3] > 0)
                log("cross: %u prims %u %.3f %.3f .. %.3f %.3f kind %d at %.2f m",
                    *kSnapshot, prims, b[0], b[1], b[2], b[3], kind, g_aim_metres);
            unsigned h = prims * 31 + d.Width * 7 + d.Height + kind;
            for (int i = 0; i < 4; ++i)
                h = h * 1000003 + (unsigned)(int)floorf(b[i] * 25 + 0.5f);
            for (int i = 0; i < count; ++i)
                if (seen[i] == h)
                    return;
            if (count >= 400)
                return;
            seen[count++] = h;
            log("hud: tex %ux%u %p prims %u box %.3f %.3f .. %.3f %.3f kind %d",
                d.Width, d.Height, t, prims, b[0], b[1], b[2], b[3], kind);
        }

        // The eye as a 32-bit BMP beside the exe.
        void save(IDirect3DDevice9* dev, IDirect3DSurface9* s, const wchar_t* name)
        {
            D3DSURFACE_DESC d{};
            s->GetDesc(&d);
            IDirect3DSurface9* sys = nullptr;
            D3DLOCKED_RECT r{};
            if (FAILED(dev->CreateOffscreenPlainSurface(d.Width, d.Height,
                    d.Format, D3DPOOL_SYSTEMMEM, &sys, nullptr)))
                return;
            wchar_t path[MAX_PATH]{};
            swprintf_s(path, L"%s%s", exe_dir(), name);
            FILE* f = nullptr;
            if (SUCCEEDED(dev->GetRenderTargetData(s, sys)) &&
                SUCCEEDED(sys->LockRect(&r, nullptr, D3DLOCK_READONLY)))
            {
                if (_wfopen_s(&f, path, L"wb") == 0 && f)
                {
                    BITMAPFILEHEADER h{};
                    BITMAPINFOHEADER b{};
                    h.bfType = 0x4D42;
                    h.bfOffBits = sizeof(h) + sizeof(b);
                    h.bfSize = h.bfOffBits + d.Width * d.Height * 4;
                    b.biSize = sizeof(b);
                    b.biWidth = d.Width;
                    b.biHeight = -(LONG)d.Height;
                    b.biPlanes = 1;
                    b.biBitCount = 32;
                    fwrite(&h, sizeof(h), 1, f);
                    fwrite(&b, sizeof(b), 1, f);
                    for (UINT y = 0; y < d.Height; ++y)
                        fwrite((char*)r.pBits + y * r.Pitch, 4, d.Width, f);
                    fclose(f);
                }
                sys->UnlockRect();
            }
            sys->Release();
        }

        // The right eye's own pool. Sharing one would let each eye overwrite
        // the other's visibility.
        bool flare_pool(IDirect3DDevice9* dev)
        {
            if (g_flares_ready)
                return true;
            for (int i = 0; i < kFlareSlots; ++i)
            {
                g_queries[i] = {};
                g_flares[i] = { 0xFFFFFFFF, 0, &g_queries[i], 0.0f };
                if (FAILED(dev->CreateQuery(D3DQUERYTYPE_OCCLUSION,
                                            &g_queries[i].query)))
                {
                    for (int j = 0; j < i; ++j)
                        g_queries[j].query->Release();
                    memset(g_queries, 0, sizeof(g_queries));
                    return false;
                }
            }
            g_flares_ready = true;
            return true;
        }

        void swap_flares()
        {
            for (int i = 0; i < kFlareSlots; ++i)
            {
                const FlareSlot t = kFlarePool[i];
                kFlarePool[i] = g_flares[i];
                g_flares[i] = t;
            }
        }

        // What one eye's render changed in the frame's snapshot.
        void log_consumed(const BYTE* before, const BYTE* now, int eye)
        {
            for (size_t o = 0; o < kSnapshotSize; o += 4)
                if (memcmp(before + o, now + o, 4) != 0)
                    log("stereo: eye %d changed snapshot +%03X: %08X -> %08X",
                        eye, (unsigned)o, *(const unsigned*)(before + o),
                        *(const unsigned*)(now + o));
        }

        void __stdcall render_frame(unsigned flags)
        {
            auto render = (void(__stdcall*)(unsigned))kRenderFrame;
            IDirect3DDevice9* dev = *kDevice;
            const bool headset = vr_active();
            VrView v = vr_view();
            Mat game{}, base{};
            bool hands = false;
            float aim[3] = {}, menu[2] = {};
            // The snapshot knows whether it was made for the headset.
            const bool wanted = headset
                ? v.valid && camera_for_snapshot(*kSnapshot, game, base, &hands,
                                                 aim, menu)
                : config().stereo_test;
            if (!wanted || !dev || !*kBackBuffer || !targets(dev, *kBackBuffer))
            {
                // Saving at a checkpoint draws an old frame again. Not long:
                // if the game really stops, the flat screen shows what it has.
                if (headset && v.valid && camera_snapshot_old(*kSnapshot) &&
                    GetTickCount() - g_eyes_at < 1000)
                    g_eyes_hold = g_eyes_drawn = g_eyes_world = true;
                render(flags);
                return;
            }
            const unsigned drawn = *kSnapshot;
            g_scale = headset ? camera_scale(drawn) : 1.0f;
            vr_view_scale(v, g_scale);
            g_mark_count = headset && hands ? camera_marks(drawn, g_marks) : 0;
            const RenderCamera mono = *kCamera;
            const float* const reach = (const float*)((BYTE*)kCamera + 0x570);
            const float mono_reach[2] = { reach[0], reach[1] };
            const float half = config().ipd * 0.5f;
            BYTE* const snap = (BYTE*)(kSnapshots + *kSnapshot * kSnapshotSize);
            unsigned start[kConsumedCount];
            for (int i = 0; i < kConsumedCount; ++i)
                start[i] = *(unsigned*)(snap + kConsumed[i]);
            if (headset && hands)
                arms_frame(dev, camera_held(drawn), base, v);
            else
                arms_off();
            const bool own_pool = config().stereo_flares && flare_pool(dev);
            for (int eye = 0; eye < 2; ++eye)
            {
                if (headset)
                {
                    headset_camera(mono, base, v, eye);
                    hud_place(game, base, hands, aim, menu, v, eye);
                    shadow_space(game);
                    g_hand_eye = hands;
                }
                else
                    shift_camera(mono, eye ? half : -half);
                BYTE before[kSnapshotSize];
                if (capture_on())
                    memcpy(before, snap, kSnapshotSize);
                // Only counts and a flag: the entries themselves stay in place.
                if (eye && own_pool)
                {
                    for (int i = 0; i < kConsumedCount; ++i)
                        *(unsigned*)(snap + kConsumed[i]) = start[i];
                    swap_flares();
                }
                if (capture_on())
                    log("stereo: eye %d starts with %u flares", eye,
                        *(unsigned*)(snap + kFlareCount));
                render(flags);
                g_hud_on = g_shadow_on = g_hud_live = g_hand_eye = false;
                g_pass = NoPass;
                if (eye && own_pool)
                    swap_flares();
                if (capture_on())
                    log_consumed(before, snap, eye);
                dev->EndScene();
                dev->StretchRect(*kBackBuffer, nullptr, g_eye[eye], nullptr,
                                 D3DTEXF_NONE);
                // The engine's next BeginFrame fetches the back buffer again.
                (*kBackBuffer)->Release();
                *kBackBuffer = nullptr;
                ((void(__cdecl*)())kBeginFrame)();
            }
            camera_snapshot_drawn(drawn);
            *kCamera = mono;
            memcpy((BYTE*)kCamera + 0x570, mono_reach, sizeof(mono_reach));
            g_eyes_drawn = g_eyes_world = true;
            g_eyes_hold = false;
            g_eyes_at = GetTickCount();
            if (headset && menu[0] > 0)
                room_screen(game, base, menu);
            mirror(dev, *kBackBuffer);
            // F4: the recorded frame's two eyes, beside its call list.
            if (capture_on())
            {
                wchar_t name[2][64];
                for (int eye = 0; eye < 2; ++eye)
                {
                    swprintf_s(name[eye], L"hrvr_capture\\frame_%u_%s.bmp",
                               capture_frame_number(), eye ? L"right" : L"left");
                    save(dev, g_eye[eye], name[eye]);
                }
                log("stereo: saved both eyes of frame %u", capture_frame_number());
            }
        }
    }

    bool stereo_eye(float pos[3], float* pixels)
    {
        if (!g_hand_eye)
            return false;
        memcpy(pos, kCamera->inv_view[3], 12);
        *pixels = float(g_h) * kCamera->proj[2][1][1] * 0.5f;
        return true;
    }

    void stereo_clear(const void* caller)
    {
        if (g_hand_eye)
            g_pass = uintptr_t(caller) == kClearNormals ? Normals
                   : uintptr_t(caller) == kClearColours ? Colours : NoPass;
    }

    void stereo_mesh(IDirect3DDevice9* dev)
    {
        if (g_pass == NoPass)
            return;
        arms_draw(dev, g_pass == Colours, kCamera->view, kCamera->view_proj[2]);
        g_pass = NoPass;
    }

    void stereo_vs_constants(const float** v, unsigned first, unsigned count,
                             float* room)
    {
        if (!g_hud_on || first != 0)
            return;
        g_hud_live = false;
        if (count < 4)
            return;
        // The HUD's own matrix: pixels to the whole screen. Only there, not
        // in pictures drawn for later use.
        const float* m = *v;
        if (m[0] <= 0 || m[1] != 0 || m[2] != 0 || fabsf(m[3] + 1) > 0.02f ||
            m[4] != 0 || m[5] == 0 || m[6] != 0 || fabsf(fabsf(m[7]) - 1) > 0.02f ||
            m[12] != 0 || m[13] != 0 || m[14] != 0 || m[15] != 1)
            return;
        IDirect3DSurface9* rt = nullptr;
        if (FAILED((*kDevice)->GetRenderTarget(0, &rt)) || !rt)
            return;
        rt->Release();
        if (rt != *kBackBuffer)
            return;
        memcpy(room, m, count * 16);
        hud_matrix(m, g_hud, room);
        memcpy(g_hud_flat, m, sizeof(g_hud_flat));
        g_hud_live = true;
        g_hud_kind = Panel;
        *v = room;
    }

    bool stereo_draw(IDirect3DDevice9* dev, D3DPRIMITIVETYPE type, UINT start,
                     UINT prims)
    {
        if (!g_hud_live)
            return false;
        // Anything not recognised belongs on the panel. A long hint drawn after
        // the crosshair must not stay on the crosshair's matrix.
        float b[4] = {};
        int kind = Panel;
        bool cross = false;
        const bool known = type == D3DPT_TRIANGLELIST &&
                           prims <= (g_mark_count ? 256u : 64u) &&
                           hud_box(dev, start, prims * 3, b);
        if (!known)
            ;
        else if (b[0] < -0.97f && b[1] < -0.97f && b[2] > 0.97f && b[3] > 0.97f)
            kind = Full;
        else if (prims <= 64 && is_crosshair(dev, b) &&
                 (g_hud_hands || (config().bright_cross && camera_in_game())))
        {
            cross = true;
            kind = Aim;             // without hands that is the panel's place
        }
        else
        {
            const int mark = mark_of(dev, b);
            if (mark >= 0)
                kind = Marks + mark;
        }
        if (capture_on())
            capture_line("HUD %.3f %.3f .. %.3f %.3f kind %d", b[0], b[1], b[2],
                         b[3], kind);
        if (config().hud_log)
            log_hud(dev, prims, b, kind);
        if (cross && config().bright_cross && bright_cross(dev, type, start, prims, kind))
            return true;
        if (kind == g_hud_kind)
            return false;
        float room[16];
        hud_matrix(&g_hud_flat[0][0], g_huds[kind], room);
        dev->SetVertexShaderConstantF(0, room, 4);
        g_hud_kind = kind;
        return false;
    }

    // The game writes on things without regard to depth, but never over what
    // it marks as the gun in the hand. The arms have that mark too, so they
    // took the dial's writing away even from behind it. Near the eye it goes
    // by depth instead, as the dial itself does.
    bool stereo_near_text(IDirect3DDevice9* dev, UINT prims)
    {
        if (!g_hand_eye || prims != 2)
            return false;
        static const DWORD as[][2] = { { D3DRS_ZENABLE, D3DZB_FALSE },
            { D3DRS_STENCILENABLE, TRUE }, { D3DRS_STENCILFUNC, D3DCMP_EQUAL },
            { D3DRS_STENCILREF, 0 }, { D3DRS_STENCILMASK, 2 } };
        for (const auto& s : as)
        {
            DWORD is = 0;
            dev->GetRenderState(D3DRENDERSTATETYPE(s[0]), &is);
            if (is != s[1])
                return false;
        }
        float world[3][4];
        if (FAILED(dev->GetVertexShaderConstantF(16, world[0], 3)))
            return false;
        float away = 0;
        for (int j = 0; j < 3; ++j)
        {
            const float d = world[j][3] - kCamera->inv_view[3][j];
            away += d * d;
        }
        const float most = 1.2f * config().world_scale * g_scale;
        if (!(away < most * most))
            return false;
        dev->GetRenderState(D3DRS_ZFUNC, &g_text_depth);
        float dial[3], size;
        if (config().dial_on_top && hands_dial(dial, &size))
        {
            float apart = 0;
            for (int j = 0; j < 3; ++j)
                apart += (world[j][3] - dial[j]) * (world[j][3] - dial[j]);
            if (apart < 0.16f * size * size)
            {
                dev->SetRenderState(D3DRS_STENCILENABLE, FALSE);
                return true;
            }
        }
        dev->SetRenderState(D3DRS_ZENABLE, D3DZB_TRUE);
        dev->SetRenderState(D3DRS_ZFUNC, D3DCMP_LESSEQUAL);
        dev->SetRenderState(D3DRS_STENCILENABLE, FALSE);
        return true;
    }

    void stereo_near_text_done(IDirect3DDevice9* dev)
    {
        dev->SetRenderState(D3DRS_ZENABLE, D3DZB_FALSE);
        dev->SetRenderState(D3DRS_ZFUNC, g_text_depth);
        dev->SetRenderState(D3DRS_STENCILENABLE, TRUE);
    }

    // The dial's own frame, known by its size: nearer than anything, and still
    // right in itself.
    bool stereo_dial(IDirect3DDevice9* dev, UINT verts, UINT prims)
    {
        if (verts != 5917 || prims != 6026 || !g_hand_eye || !config().dial_on_top ||
            FAILED(dev->GetViewport(&g_dial_view)))
            return false;
        D3DVIEWPORT9 front = g_dial_view;
        front.MinZ = 0;
        front.MaxZ = 0.01f;
        return SUCCEEDED(dev->SetViewport(&front));
    }

    void stereo_dial_done(IDirect3DDevice9* dev) { dev->SetViewport(&g_dial_view); }

    void stereo_ps_constants(const float** v, unsigned first, unsigned count,
                             float* room, const void* caller)
    {
        if (!g_shadow_on ||
            !((uintptr_t(caller) == kSpotShadow && first == 9 && count == 5) ||
              (uintptr_t(caller) == kSunShadow && first == 8 && count == 4)))
            return;
        memcpy(room, *v, count * 16);
        Mat m;
        memcpy(m, *v, sizeof(m));
        mul(g_eye_to_game, m, m);
        memcpy(room, m, sizeof(m));
        *v = room;
    }

    // The HUD clips its text to boxes on the flat screen; on the panel those
    // boxes are elsewhere. The panel can lean, so this takes the box around.
    void stereo_scissor(RECT* r)
    {
        if (!g_hud_on || !g_w || !g_h || r->right <= r->left ||
            r->bottom <= r->top)
            return;
        IDirect3DSurface9* rt = nullptr;
        if (FAILED((*kDevice)->GetRenderTarget(0, &rt)) || !rt)
            return;
        rt->Release();
        if (rt != *kBackBuffer)
            return;
        const float w = float(g_w), h = float(g_h);
        float x0 = w, y0 = h, x1 = 0.0f, y1 = 0.0f;
        for (int i = 0; i < 4; ++i)
        {
            const float x = (i & 1 ? r->right : r->left) / w * 2.0f - 1.0f;
            const float y = 1.0f - (i & 2 ? r->bottom : r->top) / h * 2.0f;
            float c[4];
            for (int j = 0; j < 4; ++j)
                c[j] = g_hud[j][0] * x + g_hud[j][1] * y + g_hud[j][3];
            if (c[3] < 0.01f)   // partly behind the eye: do not clip
            {
                *r = { 0, 0, (LONG)g_w, (LONG)g_h };
                return;
            }
            const float px = (c[0] / c[3] + 1.0f) * 0.5f * w;
            const float py = (1.0f - c[1] / c[3]) * 0.5f * h;
            x0 = fminf(x0, px);
            x1 = fmaxf(x1, px);
            y0 = fminf(y0, py);
            y1 = fmaxf(y1, py);
        }
        r->left = (LONG)fmaxf(floorf(x0), 0.0f);
        r->top = (LONG)fmaxf(floorf(y0), 0.0f);
        r->right = (LONG)fmaxf(fminf(ceilf(x1), w), (float)r->left);
        r->bottom = (LONG)fmaxf(fminf(ceilf(y1), h), (float)r->top);
    }

    void stereo_present(IDirect3DDevice9* dev, HWND wnd)
    {
        window_fit(wnd ? wnd : GetActiveWindow());
        if (!g_eyes_drawn)
        {
            IDirect3DSurface9* back = nullptr;
            if (vr_view().valid && SUCCEEDED(dev->GetBackBuffer(0, 0,
                    D3DBACKBUFFER_TYPE_MONO, &back)) && back)
            {
                g_eyes_drawn = flat_screen(dev, back);
                g_eyes_at = 0;
                if (g_eyes_drawn && capture_on())
                    save(dev, g_eye[0], L"hrvr_capture\\flat_left.bmp");
                back->Release();
            }
        }
        // Which view the player gets. Many changes in a row are a flicker.
        static int shown = -1, changes = 0;
        const int view = g_eyes_hold ? (shown < 0 ? 3 : shown)
            : !g_eyes_drawn ? 0 : !g_eyes_world ? 1 : g_screen_room ? 2 : 3;
        if (g_eyes_hold)
        {
            static unsigned n = 0;
            if (n++ < 50)
                log("view: kept for a repeated frame");
        }
        if (view != shown && ++changes <= 200)
        {
            static const char* const name[] = { "nothing", "flat screen",
                                                "3D menu", "3D" };
            log("view: %s", name[view]);
        }
        shown = view;
        const VrView v = vr_view();
        // A kept picture has all of this already.
        const bool fresh = !g_eyes_hold;
        bool over = fresh && g_eyes_world && v.valid && post_process(dev, v);
        if (fresh && g_eyes_world && v.valid)
            over = hand_draw(dev, v) || over;
        if (g_eyes_drawn && g_screen_room && !menu_open())
            over = room_pointer(dev, v) || over;
        const bool named = g_eyes_drawn && fresh && v.valid && g_screen_on && !menu_open() &&
                           camera_main_menu() &&
                           menu_label(dev, g_screen.c, g_screen.x, g_screen.y,
                                      g_screen_room ? kMenuFrame : config().screen_distance);
        if (named)
        {
            menu_draw(dev, v);
            over = true;
        }
        if (menu_frame(dev, v) && g_eyes_drawn && fresh)
        {
            menu_draw(dev, v);
            over = true;
        }
        if (over)
        {
            IDirect3DSurface9* back = nullptr;
            if (SUCCEEDED(dev->GetBackBuffer(0, 0, D3DBACKBUFFER_TYPE_MONO, &back)))
            {
                mirror(dev, back);
                back->Release();
            }
        }
        // What the headset gets, for tests.
        const unsigned every = (unsigned)config().stereo_shot;
        if (g_eyes_drawn && every && ++g_frames % every == 0)
        {
            save(dev, g_eye[0], L"hrvr_left.bmp");
            save(dev, g_eye[1], L"hrvr_right.bmp");
            log("stereo: saved both eyes at frame %u", g_frames);
        }
        // Hand over, wait for the next frame, and only then Present: the
        // other order has hung the GPU in another game.
        if (g_eyes_drawn)
            vr_submit(g_eye[0], g_eye[1], g_eyes_hold);
        g_eyes_drawn = g_eyes_world = g_eyes_hold = false;
        vr_wait();
        dev_watch();
        pad_frame();
        point_at_menu();
        g_screen_on = g_screen_room = false;
    }

    void stereo_release()
    {
        window_refit();
        menu_release();
        arms_release();
        if (g_flat)
            g_flat->Release();
        g_flat = nullptr;
        if (g_post)
            g_post->Release();
        g_post = nullptr;
        if (g_blur_shader)
            g_blur_shader->Release();
        g_blur_shader = nullptr;
        if (g_cross_shader)
            g_cross_shader->Release();
        g_cross_shader = nullptr;
        if (g_post_shader)
            g_post_shader->Release();
        g_post_shader = nullptr;
        g_post_failed = false;
        if (g_state)
            g_state->Release();
        g_state = nullptr;
        for (auto& e : g_eye)
        {
            if (e)
                e->Release();
            e = nullptr;
        }
        g_w = g_h = 0;
        if (g_flares_ready)
            for (auto& q : g_queries)
                q.query->Release();
        g_flares_ready = false;
    }

    void stereo_install()
    {
        static bool done = false;
        if (done || !(config().stereo_test || vr_active()))
            return;
        done = true;
        // Both the call and the start of its target must be what we expect.
        static const BYTE start[] = { 0x55, 0x8B, 0xEC, 0x83, 0xE4, 0xF0 };
        BYTE* site = (BYTE*)kCallSite;
        INT32 rel = 0;
        if (GetModuleHandleW(nullptr) != (HMODULE)0x00400000 ||
            site[0] != 0xE8 || (memcpy(&rel, site + 1, 4),
            kCallSite + 5 + rel != kRenderFrame) ||
            memcmp((void*)kRenderFrame, start, sizeof(start)) != 0)
        {
            log("stereo: not this build of hardreset.exe, hook refused");
            return;
        }
        if (vr_active() && (!camera_install() || !window_install()))
        {
            log("stereo: the headset gets the flat screen only");
            return;
        }
        rel = (INT32)((uintptr_t)&render_frame - (kCallSite + 5));
        DWORD old = 0;
        if (!VirtualProtect(site, 5, PAGE_EXECUTE_READWRITE, &old))
            return;
        memcpy(site + 1, &rel, 4);
        VirtualProtect(site, 5, old, &old);
        FlushInstructionCache(GetCurrentProcess(), site, 5);
        if (vr_active() && config().controls)
        {
            hands_install();
            panels_install();
            pad_install();
        }
        log("stereo: RenderFrame hooked, ipd %.3f", config().ipd);
    }
}
