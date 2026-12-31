#include "camera.h"
#include "hands.h"
#include "third_person.h"
#include "vr_session.h"

#include "../common/config.h"
#include "../common/log.h"

#include <windows.h>

#include <cstdio>
#include <intrin.h>

namespace hrvr
{
    namespace
    {
        const uintptr_t kUpdateSlot = 0x00A8DF64 + 0x64;    // -> 0x9A9770
        const uintptr_t kSnapshotSlot = 0x00A8DF64 + 0x68;  // -> 0x9A9DD0
        const uintptr_t kPositionSlot = 0x00A8DF64 + 0x18;  // -> 0x4379D0
        const uintptr_t kPosition = 0x004379D0;
        const uintptr_t kUpdate = 0x009A9770;
        const uintptr_t kDrawFrame = 0x0097C2B0;
        const uintptr_t kSnapshotFn = 0x009A9DD0;
        BYTE* const* const kScene = (BYTE* const*)0x00AD6578;
        const unsigned* const kIndex = (const unsigned*)0x00DCCA58;
        const unsigned* const kThreaded = (const unsigned*)0x00DCCA60;
        const BYTE* const kCursorLocked = (const BYTE*)0x00DCD57C;
        const BYTE* const kPaused = (const BYTE*)0x00BAF8F8;
        // 0 none, 1 and 2 loading, 3 loaded and waiting for a key
        const volatile LONG* const kLoading = (const volatile LONG*)0x00DDB6AC;

        // CEntityCamera
        const size_t kFov = 0x2C, kView = 0x40, kInvProj = 0x80,
                     kInvViewProj = 0x140, kProj = 0x200, kViewProj = 0x2C0,
                     kFirst = kFov, kLast = 0x380;

        struct Snapshot
        {
            bool stereo, hands, drawn;
            Mat world, base;
            float aim[3];
            float scale;                // the game's metres for one in the room
            float menu[2];
            Mark marks[kMarks];
            int mark_count;
            HeldGun held;
        };
        Snapshot g_snapshot[2];

        BYTE* g_changed = nullptr;      // camera holding our matrices
        BYTE g_saved[kLast - kFirst];
        bool g_parked = false;          // the game's is in place, see park()
        Mat g_world, g_base;
        bool g_hands = false;
        float g_scale = 1;
        float g_head_at[3];
        Mat g_head;                     // the head in the world
        DWORD g_thread = 0;
        BYTE g_late[kLast - kFirst];    // our camera, for after the snapshot
        BYTE* g_late_camera = nullptr;
        float g_menu[2];                // see camera_for_snapshot
        Mark g_marks[kMarks];
        int g_mark_count = 0;

        // The main menu's scene has one camera, which tells it from a pause, a
        // film or a loading screen. The game moves it a little, differently
        // at each start and for each page. The player stays in one place and
        // only the buttons are put where the game's camera has them. A few
        // frames in a row, so that passing states do not flash it up.
        const Mat kMenuCamera = { { 1, 0, 0, 0 }, { 0, 0, 1, 0 }, { 0, -1, 0, 0 },
                                  { 0.069f, -1.099f, 1.011f, 1 } };
        volatile DWORD g_menu_seen = 0; // when it was last there
        bool main_menu(const BYTE* cam)
        {
            static int seen = 0;
            Mat view, m;
            memcpy(view, cam + kView, sizeof(view));
            rigid_inverse(view, m);
            bool same = !*kCursorLocked && !*kLoading &&
                        !(*kPaused & 1) &&
                        m[2][1] < (seen >= 10 ? -0.5f : -0.9f);
            for (int j = 0; j < 3; ++j)
                same = same && fabsf(m[3][j] - kMenuCamera[3][j]) <
                               (seen >= 10 ? 2.0f : 0.5f);
            seen = same ? seen + 1 : 0;
            if (seen == 10)
                log("camera: main menu");
            if (seen >= 10)
                g_menu_seen = GetTickCount();
            return seen >= 10 && config().main_menu_3d;
        }

        void restore()
        {
            if (g_changed && !g_parked)
                memcpy(g_changed + kFirst, g_saved, sizeof(g_saved));
            g_changed = nullptr;
            g_parked = false;
        }

        // Scripts run between the visibility test and the snapshot. The main
        // menu's fit its metal frame and its buttons to each other through
        // the camera, so there they get the game's own.
        const uintptr_t kVisibility = 0x008BDF90;
        const uintptr_t kVisibilityCalls[] = { 0x008EB4D5, 0x008EB76D, 0x0099CC02 };
        BYTE g_ours[kLast - kFirst];
        bool g_menu_camera = false;     // the changed camera is the main menu's
        uintptr_t g_return = 0;

        void __cdecl park()
        {
            if (!g_changed || !g_menu_camera || g_parked)
                return;
            // Not memcpy: the caller may keep something in the SSE registers.
            __movsb(g_ours, g_changed + kFirst, sizeof(g_ours));
            __movsb(g_changed + kFirst, g_saved, sizeof(g_saved));
            g_parked = true;
        }

        void unpark()
        {
            if (g_parked && g_changed)
                memcpy(g_changed + kFirst, g_ours, sizeof(g_ours));
            g_parked = false;
        }

        __declspec(naked) void visibility()
        {
            __asm
            {
                pop g_return
                call kVisibility
                pushad
                call park
                popad
                jmp g_return
            }
        }

        bool hook_visibility()
        {
            for (uintptr_t at : kVisibilityCalls)
            {
                INT32 rel = 0;
                memcpy(&rel, (void*)(at + 1), 4);
                if (*(BYTE*)at != 0xE8 || at + 5 + rel != kVisibility)
                    return false;
            }
            for (uintptr_t at : kVisibilityCalls)
            {
                const INT32 rel = (INT32)((uintptr_t)&visibility - (at + 5));
                DWORD old = 0;
                if (!VirtualProtect((void*)at, 5, PAGE_EXECUTE_READWRITE, &old))
                    return false;
                memcpy((void*)(at + 1), &rel, 4);
                VirtualProtect((void*)at, 5, old, &old);
            }
            FlushInstructionCache(GetCurrentProcess(), nullptr, 0);
            return true;
        }

        // The game's own graphics settings: whoever reports a stutter or a
        // fault in the picture has them set some way or other.
        void log_settings()
        {
            const struct { const char* name; uintptr_t at; } vars[] = {
                { "r_vsync", 0x00DD1058 }, { "r_tripple_buffering", 0x00DD10B0 },
                { "r_fxaa", 0x00DD2D38 }, { "r_aa_quality", 0x00DD2DE8 },
                { "r_fsaa", 0x00DD2D90 }, { "r_quality_lighting", 0x00DD2FA0 },
                { "r_shadows", 0x00DD3B10 }, { "r_shadows_quality", 0x00DD3B68 },
                { "r_shadows_res", 0x00DD3BC0 }, { "r_shadows_filtering", 0x00DD3C18 },
                { "r_particle_quality", 0x00DD14D0 }, { "g_physics_quality", 0x00DD70B0 },
                { "p_fps", 0x00DD41F0 } };
            char line[600] = "";
            for (const auto& v : vars)
                sprintf_s(line + strlen(line), sizeof(line) - strlen(line), " %s %g", v.name,
                          *(const float*)(v.at + 0x44));
            log("game settings:%s", line);
        }

        void __fastcall update(BYTE* cam, void*)
        {
            // An update without a snapshot since: put the camera back first.
            if (g_changed == cam)
                restore();
            const bool main = *kScene && cam == *(BYTE**)(*kScene + 0x868);
            // For tests: the extra frame the game draws when it saves.
            static unsigned n = 0;
            const unsigned every = (unsigned)config().fake_repeat;
            if (main && every && ++n % every == 0)
                ((void(__cdecl*)())kDrawFrame)();
            const bool playing = main && camera_in_game() && !*kLoading;
            static bool listed = false;
            if (playing && !listed)
                log_settings();
            listed |= playing;
            if (playing)
                hands_before_camera(cam);
            ((void(__fastcall*)(BYTE*, void*))kUpdate)(cam, nullptr);
            const bool menu = main && main_menu(cam);
            if (!playing && !menu)
                return;
            VrView v = vr_view();
            if (!v.valid)
                return;
            Mat world, view, proj, inv_proj, m;
            memcpy(g_saved, cam + kFirst, sizeof(g_saved));
            memcpy(view, cam + kView, sizeof(view));
            rigid_inverse(view, g_world);
            g_changed = cam;
            g_menu_camera = menu;
            for (int i = 0; i < 2; ++i)
            {
                const float p = *(float*)(cam + kProj + i * 0x14);
                g_menu[i] = menu && p > 0.01f ? 1.0f / p : 0.0f;
            }

            // Level can differ from the game's own view by its pitch, which
            // is fine: this is where the eyes will be.
            g_hands = playing && !menu && hands_frame(cam, g_base);
            if (menu)
                memcpy(g_base, kMenuCamera, sizeof(g_base));
            else if (!g_hands)
                camera_base(g_world, g_base);
            g_scale = g_hands && hands_third() ? third_scale() : 1.0f;
            vr_view_scale(v, g_scale);
            mul(v.head, g_base, world);
            memcpy(g_head_at, world[3], sizeof(g_head_at));
            memcpy(g_head, world, sizeof(g_head));
            g_thread = GetCurrentThreadId();
            float h, u;
            vr_reach(v, &h, &u);
            h *= config().cull_margin;
            u *= config().cull_margin;
            Mat depth;
            memcpy(depth, cam + kProj + 0x80, sizeof(depth));
            projection(-h, h, -u, u, depth, proj);
            inverse_projection(proj, inv_proj);
            rigid_inverse(world, view);
            *(float*)(cam + kFov) = 2.0f * atanf(u);
            memcpy(cam + kView, view, sizeof(view));
            for (int i = 0; i < 3; ++i)
            {
                memcpy(cam + kProj + i * 0x40, proj, sizeof(proj));
                memcpy(cam + kInvProj + i * 0x40, inv_proj, sizeof(proj));
                mul(view, proj, m);
                memcpy(cam + kViewProj + i * 0x40, m, sizeof(m));
                mul(inv_proj, world, m);
                memcpy(cam + kInvViewProj + i * 0x40, m, sizeof(m));
            }
        }

        // The engine reads the camera's position from its node, not from the
        // matrices, and puts the tip of the view there when it looks for what
        // is visible. While ours are in, that is the head.
        float* __fastcall position(BYTE* cam, void*, float* out)
        {
            if (g_changed != cam || g_parked)
                return ((float*(__fastcall*)(BYTE*, void*, float*))kPosition)(
                    cam, nullptr, out);
            memcpy(out, g_head_at, 3 * sizeof(float));
            return out;
        }

        // Smoke, sparks and flames are flat pictures the game turns to its
        // camera, by the camera's node. That is in the hand here, so they
        // swung with the gun. They get one at the head instead, facing them
        // from there and upright: turning or tilting the head moves nothing.
        // They are built just after the snapshot, when the game has its own
        // camera back, so ours is lent to them once more.
        const uintptr_t kPuffs = 0x00968C00, kPuffsCall = 0x0073CE97;
        BYTE* const* const kNodes = (BYTE* const*)0x00AD6574;

        void face(const float* box, Mat m)
        {
            float d[3], out = 0, len = 0;
            for (int j = 0; j < 3; ++j)
            {
                const float p = g_head_at[j];
                const float o = fmaxf(fmaxf(box[j] - p, p - box[j + 3]), 0);
                out += o * o;
                d[j] = (box[j] + box[j + 3]) * 0.5f - p;
                len += d[j] * d[j];
            }
            // In or close to it there is no one direction: the head's then.
            const float w = fminf(sqrtf(out) * 0.5f, 1.0f);
            len = sqrtf(len) + 1e-4f;
            for (int j = 0; j < 3; ++j)
                d[j] = d[j] / len * w - g_head[2][j] * (1 - w);
            const float n = sqrtf(d[0] * d[0] + d[1] * d[1] + d[2] * d[2]);
            if (!(n > 0.05f))
                return;
            for (float& v : d)
                v /= n;
            // Right is level; seen steeply from above or below, the head's.
            float r[3] = { d[1], -d[0], 0 };
            const float level = sqrtf(r[0] * r[0] + r[1] * r[1]);
            const float k = fmaxf(0.3f - level, 0);
            for (int j = 0; j < 3; ++j)
                r[j] += g_head[0][j] * k;
            const float along = r[0] * d[0] + r[1] * d[1] + r[2] * d[2];
            for (int j = 0; j < 3; ++j)
                r[j] -= d[j] * along;
            const float s = sqrtf(r[0] * r[0] + r[1] * r[1] + r[2] * r[2]);
            if (!(s > 0.01f))
                return;
            for (float& v : r)
                v /= s;
            for (int j = 0; j < 3; ++j)
            {
                m[0][j] = r[j];
                m[2][j] = -d[j];
            }
            m[1][0] = m[2][1] * m[0][2] - m[2][2] * m[0][1];
            m[1][1] = m[2][2] * m[0][0] - m[2][0] * m[0][2];
            m[1][2] = m[2][0] * m[0][1] - m[2][1] * m[0][0];
        }

        void __stdcall puffs(BYTE* emitter)
        {
            const auto original = (void(__stdcall*)(BYTE*))kPuffs;
            BYTE* const cam = *kScene ? *(BYTE**)(*kScene + 0x868) : nullptr;
            static bool said = false;
            if (!said && g_late_camera)
            {
                said = true;
                log("camera: smoke is turned to the head (thread %lu, camera's "
                    "%lu)", GetCurrentThreadId(), g_thread);
            }
            if (!config().smoke_to_head || !cam || g_late_camera != cam ||
                g_changed ||
                GetCurrentThreadId() != g_thread)
            {
                original(emitter);
                return;
            }
            float* const node = (float*)(*(BYTE**)(*kNodes + 4) +
                                         *(const int*)(cam + 0x1C) * 0xA0);
            float box[6] = {};
            ((float*(__fastcall*)(BYTE*, void*, float*))(*(void***)emitter)[0xA4 / 4])(
                emitter, nullptr, box);
            Mat keep, m;
            BYTE own[kLast - kFirst];
            memcpy(keep, node, sizeof(keep));
            memcpy(own, cam + kFirst, sizeof(own));
            memcpy(cam + kFirst, g_late, sizeof(g_late));
            g_changed = cam;        // for position()
            memcpy(m, g_head, sizeof(m));
            face(box, m);
            memcpy(node, m, sizeof(m));
            original(emitter);
            g_changed = nullptr;
            memcpy(cam + kFirst, own, sizeof(own));
            memcpy(node, keep, sizeof(keep));
        }

        bool hook_puffs()
        {
            INT32 rel = 0;
            memcpy(&rel, (void*)(kPuffsCall + 1), 4);
            if (*(BYTE*)kPuffsCall != 0xE8 || kPuffsCall + 5 + rel != kPuffs)
                return false;
            rel = (INT32)((uintptr_t)&puffs - (kPuffsCall + 5));
            DWORD old = 0;
            if (!VirtualProtect((void*)kPuffsCall, 5, PAGE_EXECUTE_READWRITE, &old))
                return false;
            memcpy((void*)(kPuffsCall + 1), &rel, 4);
            VirtualProtect((void*)kPuffsCall, 5, old, &old);
            FlushInstructionCache(GetCurrentProcess(), (void*)kPuffsCall, 5);
            return true;
        }

        // Debug.ProjectPointToScreen, with which the scripts put signs on
        // things: the Smartgun's targets. The weapons ask while the game's own
        // camera is in, which is in the hand. The answer is left as it is,
        // and stereo.cpp draws what turns up there on the thing itself.
        const uintptr_t kToScreen = 0x009A93A0, kToScreenCall = 0x0047D600;
        const int* const kScreen = (const int*)0x00BC1BBC;  // width, height

        bool __fastcall to_screen(float* out, const float* point, BYTE* cam)
        {
            Mark m = { 0, 0, { point[0], point[1], point[2] } };
            const bool ahead = ((bool(__fastcall*)(float*, const float*, BYTE*))
                                kToScreen)(out, point, cam);
            if (!ahead || !g_hands || g_menu_camera || g_mark_count >= kMarks)
                return ahead;
            const float w = float(kScreen[0]), h = float(kScreen[1]);
            m.x = out[0] / w * 2 - 1;
            m.y = out[1] / h * 2 - 1;
            // Never in the very middle: there it would pass for a crosshair.
            if (fabsf(m.x) < 0.03f && fabsf(m.y) < 0.03f)
            {
                m.x = m.x < 0 ? -0.03f : 0.03f;
                out[0] = (m.x + 1) * 0.5f * w;
            }
            g_marks[g_mark_count++] = m;
            return true;
        }

        bool hook_to_screen()
        {
            INT32 rel = 0;
            memcpy(&rel, (void*)(kToScreenCall + 1), 4);
            if (*(BYTE*)kToScreenCall != 0xE8 || kToScreenCall + 5 + rel != kToScreen)
                return false;
            rel = (INT32)((uintptr_t)&to_screen - (kToScreenCall + 5));
            DWORD old = 0;
            if (!VirtualProtect((void*)kToScreenCall, 5, PAGE_EXECUTE_READWRITE, &old))
                return false;
            memcpy((void*)(kToScreenCall + 1), &rel, 4);
            VirtualProtect((void*)kToScreenCall, 5, old, &old);
            FlushInstructionCache(GetCurrentProcess(), (void*)kToScreenCall, 5);
            return true;
        }

        void __fastcall snapshot(BYTE* cam, void*)
        {
            if (g_changed == cam)
                unpark();
            ((void(__fastcall*)(BYTE*, void*))kSnapshotFn)(cam, nullptr);
            Snapshot& s = g_snapshot[(*kIndex ^ *kThreaded) & 1];
            s.stereo = g_changed == cam;
            if (*kScene && cam == *(BYTE**)(*kScene + 0x868))
                g_late_camera = s.stereo ? cam : nullptr;
            if (s.stereo)
                memcpy(g_late, cam + kFirst, sizeof(g_late));
            s.drawn = false;
            if (s.stereo)
            {
                memcpy(s.world, g_world, sizeof(g_world));
                memcpy(s.base, g_base, sizeof(g_base));
                memcpy(s.menu, g_menu, sizeof(g_menu));
                // The scripts may skip a frame; what they drew is still there.
                static Snapshot last;
                static DWORD at = 0;
                if (g_mark_count)
                {
                    memcpy(last.marks, g_marks, sizeof(g_marks));
                    last.mark_count = g_mark_count;
                    at = GetTickCount();
                }
                else if (GetTickCount() - at > 150)
                    last.mark_count = 0;
                g_mark_count = 0;
                memcpy(s.marks, last.marks, sizeof(s.marks));
                s.mark_count = last.mark_count;
                s.hands = g_hands && hands_aim(s.aim);
                s.scale = g_scale;
                if (s.hands)
                    hands_held(s.held);
                hands_next();
            }
            restore();
        }
    }

    bool camera_in_game()
    {
        return config().menu_3d ||
               (*kCursorLocked && !(*kPaused & 1));
    }

    void camera_base(const Mat game, Mat out)
    {
        if (config().level_horizon)
            camera_level(game, out);
        else
            memcpy(out, game, sizeof(Mat));
    }

    void camera_level(const Mat game, Mat out)
    {
        memcpy(out, game, sizeof(Mat));
        // Forward is -row 2; z is up. Straight up or down, use the top of
        // the view instead.
        float x = -game[2][0], y = -game[2][1];
        if (x * x + y * y < 0.01f)
        {
            const float s = game[2][2] > 0 ? 1.0f : -1.0f;
            x = game[1][0] * s;
            y = game[1][1] * s;
        }
        const float n = sqrtf(x * x + y * y);
        if (n < 1e-4f)
            return;
        x /= n;
        y /= n;
        const float rows[3][3] = { { y, -x, 0 }, { 0, 0, 1 }, { -x, -y, 0 } };
        for (int i = 0; i < 3; ++i)
            for (int j = 0; j < 3; ++j)
                out[i][j] = rows[i][j];
    }

    bool camera_for_snapshot(unsigned index, Mat out, Mat base, bool* hands,
                             float* aim, float* menu)
    {
        const Snapshot& s = g_snapshot[index & 1];
        const bool good = s.stereo && !s.drawn && !*kLoading;
        if (good)
        {
            memcpy(out, s.world, sizeof(Mat));
            memcpy(base, s.base, sizeof(Mat));
            *hands = s.hands;
            memcpy(aim, s.aim, sizeof(s.aim));
            memcpy(menu, s.menu, sizeof(s.menu));
        }
        return good;
    }

    int camera_marks(unsigned index, Mark out[kMarks])
    {
        const Snapshot& s = g_snapshot[index & 1];
        memcpy(out, s.marks, sizeof(s.marks));
        return s.mark_count;
    }

    float camera_scale(unsigned index) { return g_snapshot[index & 1].scale; }
    const HeldGun& camera_held(unsigned index) { return g_snapshot[index & 1].held; }

    void camera_snapshot_drawn(unsigned index)
    {
        g_snapshot[index & 1].drawn = true;
    }

    bool camera_snapshot_old(unsigned index)
    {
        const Snapshot& s = g_snapshot[index & 1];
        return s.stereo && s.drawn && !*kLoading;
    }

    bool camera_loading()
    {
        return *kLoading != 0;
    }

    bool camera_main_menu()
    {
        const DWORD at = g_menu_seen;
        return at && GetTickCount() - at < 500 && !camera_loading();
    }

    bool camera_install()
    {
        if (*(uintptr_t*)kUpdateSlot != kUpdate ||
            *(uintptr_t*)kPositionSlot != kPosition ||
            *(uintptr_t*)kSnapshotSlot != kSnapshotFn)
        {
            log("camera: not the expected vtable, hook refused");
            return false;
        }
        DWORD old = 0;
        if (!VirtualProtect((void*)kUpdateSlot, 8, PAGE_READWRITE, &old))
            return false;
        *(uintptr_t*)kUpdateSlot = (uintptr_t)&update;
        *(uintptr_t*)kSnapshotSlot = (uintptr_t)&snapshot;
        VirtualProtect((void*)kUpdateSlot, 8, old, &old);
        if (!VirtualProtect((void*)kPositionSlot, 4, PAGE_READWRITE, &old))
            return false;
        *(uintptr_t*)kPositionSlot = (uintptr_t)&position;
        VirtualProtect((void*)kPositionSlot, 4, old, &old);
        if (!hook_visibility())
            log("camera: the main menu's buttons may miss their frame");
        if (!hook_puffs())
            log("camera: smoke keeps turning with the gun");
        if (!hook_to_screen())
            log("camera: signs on targets may be beside them");
        log("camera: hooked");
        return true;
    }
}
