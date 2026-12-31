// Head tracking. The game works out what is visible, the shadows and the
// mirrors from its camera, so for that part of a frame the camera is the
// head's, wide enough for both lenses. The scripts and the weapons get the
// game's own back: the hand (hands.cpp), the mouse or the stick aims, the
// head only looks.

#include "redux.h"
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
        // CEntityCamera's table of functions.
        const uintptr_t kPositionSlot = game(0x140869300), kPosition = game(0x1401CBCA0);
        const uintptr_t kUpdateSlot = game(0x140869398), kUpdate = game(0x1401D1670);
        const uintptr_t kGatherSlot = game(0x1408693C8), kGather = game(0x1401D1CB0);
        // CEntitySkinnedMesh's own.
        const uintptr_t kMeshSlot = game(0x14086C060), kMesh = game(0x140225E20);
        // The wait for the visibility test, the last user of the camera
        // before the scripts and the player move.
        const uintptr_t kWaitCall = game(0x140089F9E), kWait = game(0x14016B3A0);
        // CSystem::RenderScene collects what the render thread will draw, and
        // waits for the jobs that do it: particles, lamps and their shadows.
        const uintptr_t kSceneCall = game(0x14008A152), kScene = game(0x14008B1B0);
        char** const kNodes = (char**)game(0x140CC1FF8);          // GTransformManager
        const size_t kNodeList = 8, kNodeSize = 0xA0, kNode = 0x34; // an entity's
        const size_t kParents = 0x18, kParentSize = 12;

        char** const kWorld = (char**)game(0x140CC2000);          // GWorld
        const size_t kCamera = 0xF90;                       // its m_camera
        const char* const kMenus = (const char*)game(0x140D67230);    // GGameMenuManager
        const size_t kLoading = 0x3B4, kMenuLevel = 0x45C, kInMainMenu = 0x858;
        const char* const kCursorLocked = (const char*)game(0x140D45938); // GInput.m_mouse
        const int* const kFilm = (const int*)game(0x140C72320);   // GVideoPlayer, full screen
        const unsigned* const kWriteIndex = (const unsigned*)game(0x141FE8790);

        // CEntityCamera's matrices; then the same again for the weapon.
        const size_t kView = 0x70, kSets = 0xE0, kSet = 0x3C0;
        const size_t kScreenToCamera = 0, kScreenToCamera2 = 0xC0, kScreenToWorld = 0x180,
                     kCameraToScreen = 0x240, kWorldToScreen = 0x300;
        const size_t kFirst = 0x70, kLast = 0x860;

        char* g_changed = nullptr;      // the camera while it is the head's
        char g_own[kLast - kFirst], g_ours[kLast - kFirst];
        bool g_stereo = false, g_lent = false, g_have_pose = false;
        volatile LONG g_loaded = 1;
        ReduxView g_pose{};             // one for all of a frame's updates
        DWORD g_pose_at = 0;
        Mat g_head[2];                  // the head's node: to the world, and back
        float g_head_at[3];
        Mat g_base, g_aim;
        bool g_hands = false, g_third = false;
        float g_scale = 1;
        float g_point[3];
        float g_menu_size = 0.55f, g_menu_depth = 0;
        DWORD g_thread = 0;

        SRWLOCK g_lock = SRWLOCK_INIT;
        Shot g_shot[2]{};
        Mark g_marks[kMarks];
        int g_mark_count = 0;

        // Debug.ProjectPointToScreen, with which the scripts put signs on
        // things, by the game's own camera, which is in the hand. The answer
        // is left as it is, and frame.cpp draws what turns up there on the
        // thing itself.
        const uintptr_t kToScreen = game(0x1401D2540), kToScreenCall = game(0x140444C44);
        const uintptr_t kStackInfos = game(0x140016D60);      // sq_stackinfos
        void* const* const kScripts = (void* const*)game(0x140C99C50);    // SquirrelVM::_VM
        const unsigned* const kScreen = (const unsigned*)game(0x140D67CD8);   // width, height

        void level(const Mat game, Mat out);
        bool main_menu();

        // How far before the game's own camera, in the direction it looks.
        float depth_of(const float* point)
        {
            float d = 0;
            for (int j = 0; j < 3; ++j)
                d -= (point[j] - g_aim[3][j]) * g_aim[2][j];
            return d;
        }

        // Whether the script that asks is the one for hints and messages that
        // belong to a thing in the world. Those are boxes full of text.
        bool for_message()
        {
            struct { const char *function, *source; long long line; } who{};
            const auto infos = (long long (*)(void*, long long, void*))kStackInfos;
            if (!*kScripts || infos(*kScripts, 1, &who) < 0 || !who.source)
                return false;
            return strstr(who.source, "lookat_message") != nullptr;
        }

        // Where the panel before the head has that point behind it.
        bool to_panel(float* out, const float* point)
        {
            Mat up;
            level(g_head[0], up);
            float v[3]{};
            for (int i = 0; i < 3; ++i)
                for (int j = 0; j < 3; ++j)
                    v[i] += (point[j] - up[3][j]) * up[i][j];
            if (v[2] > -0.05f)
                return false;
            const float w = float(kScreen[0]), h = float(kScreen[1]);
            const float reach = -v[2] * config().hud_size;
            out[0] = (v[0] / (reach * w / h) + 1) * 0.5f * w;
            out[1] = (v[1] / reach + 1) * 0.5f * h;
            out[2] = 0.5f;
            return true;
        }

        bool to_screen(const char* cam, float* out, const float* point)
        {
            if (g_stereo && !g_hands && main_menu())
                g_menu_depth = depth_of(point);
            if (g_hands && for_message())
                return to_panel(out, point);
            Mark m = { 0, 0, { point[0], point[1], point[2] } };
            const bool ahead = ((bool (*)(const char*, float*, const float*))kToScreen)(cam, out, point);
            if (!ahead || !hands_on() || g_mark_count >= kMarks)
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

        bool playing()
        {
            return config().menu_3d ||
                   (*kCursorLocked && !*(const int*)(kMenus + kLoading) &&
                    !*(const int*)(kMenus + kMenuLevel) && !kMenus[kInMainMenu] &&
                    *kFilm <= 0);
        }

        // The main menu, whose scene can be all around the player.
        bool main_menu() { return config().main_menu_3d && camera_main_menu(); }

        // The heading alone, upright. Forward is -row 2; z is up. Straight
        // up or down, the top of the view tells it instead.
        void level(const Mat game, Mat out)
        {
            memcpy(out, game, sizeof(Mat));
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
                memcpy(out[i], rows[i], sizeof(rows[i]));
        }

        void restore()
        {
            if (g_changed)
                memcpy(g_changed + kFirst, g_own, sizeof(g_own));
            g_changed = nullptr;
        }

        void update(char* cam)
        {
            if (!*kWorld || cam != *(char**)(*kWorld + kCamera))
            {
                ((void (*)(char*))kUpdate)(cam);
                return;
            }
            restore();
            // The game updates it twice a frame. With a newer pose the second
            // time, the shadows would be another head's than the picture.
            const DWORD now = GetTickCount();
            if (!g_have_pose || now - g_pose_at > 100)
            {
                g_pose = session_view();
                g_pose_at = now;
                g_have_pose = true;
            }
            ReduxView v = g_pose;
            const bool play = playing();
            if (play)
                hands_before_camera(cam, v);
            ((void (*)(char*))kUpdate)(cam);
            g_stereo = v.valid && (play || main_menu());
            if (!g_stereo)
                return;
            g_thread = GetCurrentThreadId();
            memcpy(g_own, cam + kFirst, sizeof(g_own));
            const float tall = ((const float*)(cam + kSets + kCameraToScreen + 2 * sizeof(Mat)))[5];
            if (tall > 0.1f)
                g_menu_size = 1 / tall;
            Mat view, world, m;
            memcpy(view, cam + kView, sizeof(view));
            rigid_inverse(view, g_aim);
            g_hands = play && hands_base(g_base);
            g_third = g_hands && hands_third();
            g_scale = g_third ? third_scale() : 1.0f;
            view_scale(v, g_scale);
            if (g_hands)
                hands_aim(g_point);
            else if (config().level_horizon)
                level(g_aim, g_base);
            else
                memcpy(g_base, g_aim, sizeof(g_base));
            mul(v.head, g_base, world);
            memcpy(g_head_at, world[3], sizeof(g_head_at));
            rigid_inverse(world, view);
            memcpy(cam + kView, view, sizeof(view));
            memcpy(g_head[0], world, sizeof(world));
            memcpy(g_head[1], view, sizeof(view));
            float h, u;
            session_reach(v, &h, &u);
            h *= config().cull_margin;
            u *= config().cull_margin;
            for (int s = 0; s < 2; ++s)
            {
                char* const set = cam + kSets + s * kSet;
                Mat depth, proj, inverse;
                memcpy(depth, set + kCameraToScreen + 2 * sizeof(Mat), sizeof(depth));
                projection(-h, h, -u, u, depth, proj);
                inverse_projection(proj, inverse);
                for (size_t i = 0; i < 3; ++i)
                {
                    const size_t at = i * sizeof(Mat);
                    memcpy(set + kCameraToScreen + at, proj, sizeof(proj));
                    memcpy(set + kScreenToCamera + at, inverse, sizeof(inverse));
                    memcpy(set + kScreenToCamera2 + at, inverse, sizeof(inverse));
                    mul(view, proj, m);
                    memcpy(set + kWorldToScreen + at, m, sizeof(m));
                    mul(inverse, world, m);
                    memcpy(set + kScreenToWorld + at, m, sizeof(m));
                }
            }
            memcpy(g_ours, cam + kFirst, sizeof(g_ours));
            g_changed = cam;
        }

        void wait(void* scene)
        {
            ((void (*)(void*))kWait)(scene);
            restore();
        }

        // Read from the camera's node, not from the matrices.
        float* position(char* cam, float* out)
        {
            // What is visible is worked out from here: the head's place, also
            // when that is not the character's.
            if (cam != g_changed || (!g_lent && GetCurrentThreadId() != g_thread))
                return ((float* (*)(char*, float*))kPosition)(cam, out);
            memcpy(out, g_head_at, sizeof(g_head_at));
            return out;
        }

        void scene(void* system, int what)
        {
            const auto original = (void (*)(void*, int))kScene;
            g_have_pose = false;
            char* const cam = *kWorld ? *(char**)(*kWorld + kCamera) : nullptr;
            if (!g_stereo || !cam)
            {
                original(system, what);
                return;
            }
            // Updated again since the scripts, it is the head's already.
            if (g_changed != cam)
            {
                memcpy(g_own, cam + kFirst, sizeof(g_own));
                memcpy(cam + kFirst, g_ours, sizeof(g_ours));
            }
            char* const node = *(char**)(*kNodes + kNodeList) +
                               *(const unsigned*)(cam + kNode) * kNodeSize;
            Mat keep[2];
            memcpy(keep, node, sizeof(keep));
            memcpy(node, g_head, sizeof(g_head));
            g_changed = cam;
            g_lent = true;
            original(system, what);
            g_lent = false;
            memcpy(node, keep, sizeof(keep));
            restore();
        }

        // The top of what an entity hangs on; ~0 when that is not clear.
        unsigned root(const char* entity)
        {
            const char* const list = *(char**)(*kNodes + kParents);
            const unsigned count = *(const unsigned*)(*kNodes + kParents + 8);
            unsigned i = *(const unsigned*)(entity + kNode);
            for (int n = 0; n < 32 && i < count; ++n)
            {
                const unsigned up = *(const unsigned*)(list + i * kParentSize);
                if (up >= count)
                    return i;
                i = up;
            }
            return ~0u;
        }

        // The player's own body, head and all. The game never looks at it from
        // anywhere but between its eyes; a real head leans back into it.
        bool own_body(const char* mesh)
        {
            // By its place a large gun held low would be taken for it.
            if (g_hands)
                return hands_body(mesh);
            const char* const cam = *kWorld ? *(char**)(*kWorld + kCamera) : nullptr;
            if (!cam || !*kNodes)
                return false;
            const float* const at = (const float*)(*(char**)(*kNodes + kNodeList) +
                *(const unsigned*)(mesh + kNode) * kNodeSize) + 12;
            const float x = at[0] - g_head_at[0], y = at[1] - g_head_at[1],
                        z = at[2] - g_base[3][2];
            // It stands on its node; the weapons hang higher up.
            return x * x + y * y < 0.36f && z < -0.7f && z > -2.5f && root(mesh) == root(cam);
        }

        // Gathers a mesh for the picture (1), the shadows (2) and the rest.
        void mesh(char* self, void* list, unsigned short chunk, unsigned short flags,
                  const void* box)
        {
            if ((flags & 1) && g_stereo && g_hands && !g_third && hands_sheath(self))
                flags &= ~1;
            alignas(16) char copy[kBodyCopy];
            if (g_stereo && g_hands && body_gather(self, false, copy))
            {
                const auto original = (void (*)(char*, void*, unsigned short, unsigned short,
                                                const void*))kMesh;
                if (flags & ~1)
                    original(copy, list, chunk, flags & ~1, box);
                if ((flags & 1) && body_gather(self, true, copy))
                    original(copy, list, chunk, 1, box);
                return;
            }
            if ((flags & 1) && g_stereo && !g_third && own_body(self))
            {
                flags &= ~1;
                static bool said = false;
                if (!said)
                    log("camera: the player's body is not drawn, its shadow is");
                said = true;
            }
            ((void (*)(char*, void*, unsigned short, unsigned short, const void*))kMesh)(
                self, list, chunk, flags, box);
        }

        // Copies the camera for the render thread.
        void gather(char* cam, unsigned short chunk, unsigned short flags, const void* box)
        {
            const bool main = (flags & 1) && *kWorld && cam == *(char**)(*kWorld + kCamera);
            const auto original = (void (*)(char*, unsigned short, unsigned short,
                                            const void*))kGather;
            if (!main)
            {
                original(cam, chunk, flags, box);
                return;
            }
            const bool stereo = g_stereo;
            if (stereo && !g_lent)
            {
                char keep[kLast - kFirst];
                memcpy(keep, cam + kFirst, sizeof(keep));
                memcpy(cam + kFirst, g_ours, sizeof(g_ours));
                original(cam, chunk, flags, box);
                memcpy(cam + kFirst, keep, sizeof(keep));
            }
            else
                original(cam, chunk, flags, box);
            AcquireSRWLockExclusive(&g_lock);
            Shot& s = g_shot[*kWriteIndex & 1];
            s.stereo = stereo;
            memcpy(s.base, g_base, sizeof(s.base));
            memcpy(s.aim, g_aim, sizeof(s.aim));
            s.menu = stereo && !g_hands && main_menu();
            s.menu_size = g_menu_size;
            s.menu_depth = g_menu_depth;
            s.hands = g_hands;
            s.third = g_third;
            s.scale = g_scale;
            memcpy(s.point, g_point, sizeof(s.point));
            // The scripts may skip a frame; what they drew is still there.
            static Mark last[kMarks];
            static int last_count = 0;
            static ULONGLONG at = 0;
            if (g_mark_count)
            {
                memcpy(last, g_marks, sizeof(last));
                last_count = g_mark_count;
                at = GetTickCount64();
            }
            else if (GetTickCount64() - at > 150)
                last_count = 0;
            g_mark_count = 0;
            memcpy(s.marks, last, sizeof(s.marks));
            s.mark_count = g_hands ? last_count : 0;
            ReleaseSRWLockExclusive(&g_lock);
            static int said = -1;
            if (said != int(stereo))
                log("camera: %s", stereo ? "in play, following the head" : "flat screen");
            said = stereo;
            static bool listed = false;
            if (stereo && !listed)
                game_settings_log();
            listed |= stereo;
        }
    }

    Shot camera_shot(unsigned index)
    {
        AcquireSRWLockShared(&g_lock);
        Shot s = g_shot[index & 1];
        ReleaseSRWLockShared(&g_lock);
        if (*(const volatile int*)(kMenus + kLoading))
            g_loaded = 1;
        s.stereo = s.stereo && !*(const volatile int*)(kMenus + kLoading) &&
                   *(const volatile int*)kFilm <= 0;
        return s;
    }

    void camera_level(const Mat from, Mat out) { level(from, out); }

    bool camera_main_menu()
    {
        return kMenus[kInMainMenu] && !*(const int*)(kMenus + kLoading) && *kFilm <= 0;
    }

    bool camera_playing() { return g_stereo && playing(); }

    bool camera_fresh_level() { return InterlockedExchange(&g_loaded, 0) != 0; }

    bool camera_install()
    {
        if (*(uintptr_t*)kPositionSlot != kPosition || *(uintptr_t*)kUpdateSlot != kUpdate ||
            *(uintptr_t*)kGatherSlot != kGather || *(uintptr_t*)kMeshSlot != kMesh)
        {
            log("camera: not the expected table, left alone");
            return false;
        }
        return patch_call(kToScreenCall, kToScreen, (void*)to_screen) &&
               patch_call(kWaitCall, kWait, (void*)wait) &&
               patch_call(kSceneCall, kScene, (void*)scene) &&
               patch_pointer(kPositionSlot, (void*)position) &&
               patch_pointer(kUpdateSlot, (void*)update) &&
               patch_pointer(kGatherSlot, (void*)gather) &&
               patch_pointer(kMeshSlot, (void*)mesh);
    }
}
