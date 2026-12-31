// The headset for Hard Reset Redux: the game's own Direct3D 11 device goes
// straight to OpenXR or OpenVR. All of it happens on the render thread.

#include "redux.h"
#include "../vr/aim_target.h"
#include "../vr/gamepad.h"
#include "../vr/room_walk.h"
#include "../vr/third_person.h"
#include "../vr/two_hands.h"
#include "../vr/vr_backend.h"

#include "../common/config.h"
#include "../common/log.h"

#include <d3d11.h>
#include <windows.h>
#include <cmath>
#include <cstring>

namespace hrvr
{
    namespace
    {
        bool g_asked = false, g_started = false, g_fake = false, g_ready = false, g_failed = false;
        unsigned g_w = 0, g_h = 0;

        SRWLOCK g_lock = SRWLOCK_INIT;
        ReduxView g_view{};
        Mat g_origin_inv = { {1,0,0,0}, {0,1,0,0}, {0,0,1,0}, {0,0,0,1} };
        bool g_have_origin = false, g_recentre = false, g_play = false;
        volatile bool g_middle = false;
        double g_hz = 90.0;
        volatile unsigned g_recentres = 0;

        bool pressed(int key)
        {
            static bool down[256];
            const bool now = (GetAsyncKeyState(key) & 0x8000) != 0;
            const bool hit = now && !down[key];
            down[key] = now;
            return hit;
        }

        // Redux draws each frame on whichever of its threads is free, but SteamVR
        // only sees a new frame begin on the thread that showed it the last one:
        // from another it takes one picture and refuses the rest. So everything
        // said to the headset is said on this one, while the game's waits.
        struct Work
        {
            void (*run)(void*);
            void* what;
            HANDLE go, done;
        };
        Work g_work{};

        DWORD WINAPI headset_thread(void*)
        {
            for (;;)
            {
                WaitForSingleObject(g_work.go, INFINITE);
                g_work.run(g_work.what);
                SetEvent(g_work.done);
            }
        }

        template<class F> void on_headset_thread(F f)
        {
            static const bool there = []
            {
                g_work.go = CreateEventW(nullptr, FALSE, FALSE, nullptr);
                g_work.done = CreateEventW(nullptr, FALSE, FALSE, nullptr);
                HANDLE t = g_work.go && g_work.done
                    ? CreateThread(nullptr, 0, headset_thread, nullptr, 0, nullptr) : nullptr;
                if (!t)
                    return false;
                SetThreadPriority(t, THREAD_PRIORITY_ABOVE_NORMAL);
                CloseHandle(t);
                return true;
            }();
            if (!there)
            {
                f();
                return;
            }
            g_work.run = [](void* p) { (*(F*)p)(); };
            g_work.what = &f;
            SetEvent(g_work.go);
            WaitForSingleObject(g_work.done, INFINITE);
        }

        // Yaw and position only: the horizon stays the real one.
        void recentre(const Mat head)
        {
            const float x = head[2][0], z = head[2][2];
            const float n = sqrtf(x * x + z * z);
            if (n < 0.01f)
                return;
            const Mat origin = { { z / n, 0, -x / n, 0 }, { 0, 1, 0, 0 },
                                 { x / n, 0, z / n, 0 },
                                 { head[3][0], head[3][1], head[3][2], 1 } };
            rigid_inverse(origin, g_origin_inv);
            g_have_origin = true;
            ++g_recentres;
            log("vr: recentred");
        }

        // How far a head may be from the player's: x and z, down, up. Whoever
        // walks on takes the middle along, or would look at the player's back.
        void leash(Mat head)
        {
            const bool third = third_person() != FirstPerson;
            const float side = third ? 1.5f : 0.4f, down = 0.8f, up = third ? 1.0f : 0.25f;
            const float n = sqrtf(head[3][0] * head[3][0] + head[3][2] * head[3][2]);
            // With the weapon in the hand the player comes along: room_walk.cpp.
            const float k = n > side && !room_active() ? side / n : 1.0f;
            const float to[3] = { head[3][0] * k, fminf(fmaxf(head[3][1], -down), up),
                                  head[3][2] * k };
            for (int i = 0; i < 3; ++i)
            {
                g_origin_inv[3][i] += to[i] - head[3][i];
                head[3][i] = to[i];
            }
        }

        // Position from the grip, which is the palm on every controller; direction
        // from the pointing pose if any.
        void read_hands(const XrFrame& f, ReduxView& v)
        {
            const float scale = config().world_scale;
            for (int h = 0; h < 2; ++h)
            {
                const TrackedPose& grip = f.poses[kPoseLeft + h];
                if (!grip.bPoseIsValid)
                    continue;
                Mat m, aim;
                from_pose(grip.mDeviceToAbsoluteTracking, scale, m);
                // Back from the gun to the palm, see palm_to_gun.
                memcpy(aim, m, sizeof(m));
                for (int j = 0; j < 3; ++j)
                    aim[3][j] += scale * (0.0969f * m[2][j] - 0.0055f * m[1][j]);
                mul(aim, g_origin_inv, v.palm[h]);
                TrackedPose point{};
                if (!g_fake && xr_aim_pose(h, &point) && point.bPoseIsValid)
                {
                    from_pose(point.mDeviceToAbsoluteTracking, scale, aim);
                    memcpy(m, aim, 3 * sizeof(aim[0]));
                }
                mul(m, g_origin_inv, v.point[h]);
                gun_in_hand(v.point[h], v.palm[h][3], h, config().aim_pitch,
                            config().aim_yaw, v.hand[h]);
                v.hand_valid[h] = true;
            }
        }

        // With a gamepad there is one hand, wherever controllers may lie.
        void make_hand(ReduxView& v)
        {
            const int gun = config().left_handed ? 0 : 1;
            v.hand_valid[0] = v.hand_valid[1] = false;
            Mat& m = v.hand[gun];
            gamepad_hand(v.head, g_recentres, m, v.point[gun]);
            memcpy(v.palm[gun], m, sizeof(m));
            for (int j = 0; j < 3; ++j)
                v.palm[gun][3][j] += config().world_scale *
                                     (0.0969f * m[2][j] - 0.0055f * m[1][j]);
            v.hand_valid[gun] = true;
        }

        void publish(const XrFrame& f)
        {
            const float scale = config().world_scale;
            const int asked = gamepad_frame(vr_input_used(pad_buttons()));
            if (asked & GamepadMenu)
                settings_open(!settings_open());
            if (asked & GamepadRecentre)
                g_recentre = true;
            const TrackedPose& hmd = f.poses[kPoseHmd];
            ReduxView v{};
            v.valid = f.eyes_valid && hmd.bPoseIsValid;
            if (v.valid)
            {
                Mat head;
                from_pose(hmd.mDeviceToAbsoluteTracking, scale, head);
                if (pressed(VK_HOME) || g_recentre || !g_have_origin)
                    recentre(head);
                g_recentre = false;
                // The head's place alone, as far as sideways goes.
                if (g_middle && g_have_origin)
                {
                    Mat at;
                    mul(head, g_origin_inv, at);
                    g_origin_inv[3][0] -= at[3][0];
                    g_origin_inv[3][2] -= at[3][2];
                    ++g_recentres;
                }
                g_middle = false;
                mul(head, g_origin_inv, v.head);
                if (g_play)
                    leash(v.head);
                read_hands(f, v);
                if (gamepad_on())
                    make_hand(v);
                for (int e = 0; e < 2; ++e)
                {
                    const XrEyeView& s = f.eyes[e];
                    from_pose(s.eye_to_head, scale, v.eye[e]);
                    v.tan[e][0] = s.tan_left;
                    v.tan[e][1] = s.tan_right;
                    v.tan[e][2] = s.tan_top;        // named the wrong way round
                    v.tan[e][3] = s.tan_bottom;
                }
                static bool said = false;
                for (int e = 0; !said && e < 2; ++e)
                    log("vr: eye %d tangents L%.3f R%.3f D%.3f U%.3f, offset %.4f %.4f %.4f",
                        e, v.tan[e][0], v.tan[e][1], v.tan[e][2], v.tan[e][3],
                        v.eye[e][3][0], v.eye[e][3][1], v.eye[e][3][2]);
                for (int e = 0; !said && e < 2; ++e)
                    log("vr: eye %d is turned %.2f right, %.2f up, %.2f over (degrees)", e,
                        -57.29578f * atan2f(v.eye[e][2][0], v.eye[e][2][2]),
                        57.29578f * asinf(fmaxf(-1, fminf(1, -v.eye[e][2][1]))),
                        57.29578f * atan2f(v.eye[e][0][1], v.eye[e][0][0]));
                said = true;
            }
            two_hands_frame(v, pad_buttons());
            AcquireSRWLockExclusive(&g_lock);
            g_view = v;
            ReleaseSRWLockExclusive(&g_lock);
        }

        // No headset: a head and lenses to test with on the monitor.
        void publish_fake()
        {
            XrFrame f{};
            const float yaw = config().fake_yaw * 0.0174533f;
            Mat34& h = f.poses[kPoseHmd].mDeviceToAbsoluteTracking;
            h.m[0][0] = h.m[2][2] = cosf(yaw);
            h.m[0][2] = sinf(yaw);
            h.m[2][0] = -h.m[0][2];
            h.m[1][1] = 1.0f;
            // It walks to where it is sent.
            static float at[2];
            static DWORD last = GetTickCount();
            const DWORD ms = GetTickCount();
            const float most = 0.0012f * (ms - last);
            last = ms;
            const float to[2] = { config().fake_head[0] - at[0], config().fake_head[1] - at[1] };
            const float n = sqrtf(to[0] * to[0] + to[1] * to[1]);
            for (int j = 0; j < 2; ++j)
                at[j] += n > most ? to[j] * most / n : to[j];
            h.m[0][3] = at[0];
            h.m[2][3] = at[1];
            f.poses[kPoseHmd].bPoseIsValid = true;
            f.eyes_valid = true;
            for (int i = 0; config().fake_hands && i < 2; ++i)
            {
                const float t = GetTickCount() * 0.002f;
                const float a = (config().fake_hand_yaw +
                    config().fake_sway * sinf(t)) * -0.0174533f;
                const float b = config().fake_hand_pitch * 0.0174533f;
                TrackedPose& p = f.poses[kPoseLeft + i];
                const float m[3][4] = {
                    { cosf(a), sinf(a) * sinf(b), sinf(a) * cosf(b), i ? 0.2f : -0.2f },
                    { 0, cosf(b), -sinf(b), -0.25f },
                    { -sinf(a), cosf(a) * sinf(b), cosf(a) * cosf(b), -0.4f } };
                memcpy(p.mDeviceToAbsoluteTracking.m, m, sizeof(m));
                p.mDeviceToAbsoluteTracking.m[0][3] += at[0];
                p.mDeviceToAbsoluteTracking.m[2][3] += at[1];
                p.bPoseIsValid = p.bDeviceIsConnected = true;
            }
            for (int e = 0; e < 2; ++e)
            {
                static const float lens[3][4] = {   // out, in, down, up
                    { 1.30f, 0.95f, 1.20f, 0.95f },
                    { 1.38f, 0.84f, 1.43f, 0.97f },
                    { 1.20f, 0.95f, 1.11f, 1.11f } };
                XrEyeView& v = f.eyes[e];
                const int kind = config().fake_lens;
                const float* const l = lens[kind];
                v.tan_left = e ? -l[1] : -l[0];
                v.tan_right = e ? l[0] : l[1];
                v.tan_top = -l[2];
                v.tan_bottom = l[3];
                const float turn = kind == 2 ? (e ? -5.0f : 5.0f) * 0.0174533f : 0;
                v.eye_to_head.m[0][0] = v.eye_to_head.m[2][2] = cosf(turn);
                v.eye_to_head.m[0][2] = sinf(turn);
                v.eye_to_head.m[2][0] = -sinf(turn);
                v.eye_to_head.m[1][1] = 1.0f;
                v.eye_to_head.m[0][3] = config().ipd * (e ? 0.5f : -0.5f);
            }
            g_have_origin = true;       // where it starts, so fake_yaw turns it
            publish(f);
        }

        void refresh_rate()
        {
            static DWORD asked = 0;
            static double most = 0.0;
            if (asked && GetTickCount() - asked < 1000)
                return;
            asked = GetTickCount() | 1;
            const double hz = xr_refresh_hz();
            // A runtime that halves the rate for a slow game may give the half.
            if (hz < 45.0 || hz > 500.0 || hz < most + 0.5)
                return;
            g_hz = most = hz;
            log("vr: the headset runs at %.1f Hz", hz);
        }

        // Nothing else holds the game back while the headset does not.
        void cap_rate()
        {
            static LARGE_INTEGER freq{}, next{};
            static HANDLE timer = CreateWaitableTimerExW(nullptr, nullptr,
                CREATE_WAITABLE_TIMER_HIGH_RESOLUTION, TIMER_ALL_ACCESS);
            if (!freq.QuadPart)
                QueryPerformanceFrequency(&freq);
            LARGE_INTEGER now{};
            QueryPerformanceCounter(&now);
            const LONGLONG step = LONGLONG(double(freq.QuadPart) / g_hz);
            next.QuadPart += step;
            const LONGLONG left = next.QuadPart - now.QuadPart;
            if (left <= 0 || left > step)
            {
                next = now;     // late, or the first frame
                return;
            }
            LARGE_INTEGER due{};
            due.QuadPart = -(left * 10000000 / freq.QuadPart);
            if (timer && due.QuadPart && SetWaitableTimer(timer, &due, 0, nullptr, nullptr, FALSE))
                WaitForSingleObject(timer, 100);
        }

        void report()
        {
            static ULONGLONG since = GetTickCount64();
            static unsigned frames = 0;
            static double waited = 0;
            ++frames;
            waited += g_ready ? xr_frame_wait_ms() : 0;
            // An average hides a stutter: the longest, and how many took more
            // than one turn of the headset and a half.
            LARGE_INTEGER freq{}, now{};
            QueryPerformanceFrequency(&freq);
            QueryPerformanceCounter(&now);
            static LARGE_INTEGER before = now;
            static double longest = 0;
            static unsigned late = 0;
            const double took = double(now.QuadPart - before.QuadPart) * 1000.0 /
                                double(freq.QuadPart);
            before = now;
            longest = fmax(longest, took);
            late += took > 1500.0 / g_hz;
            const ULONGLONG ms = GetTickCount64() - since;
            if (ms < 10000)
                return;
            log("perf: %.0f fps, %.1f ms a frame, of which %.1f ms waiting for the headset; "
                "longest %.1f ms, %u of %u late", frames * 1000.0 / ms, double(ms) / frames,
                waited / frames, longest, late, frames);
            longest = 0;
            late = 0;
            since += ms;
            frames = 0;
            waited = 0;
        }

        void failed(const char* what)
        {
            static unsigned n = 0;
            if (n++ < 5)
                log("vr: %s", what);
        }

        bool submit_openxr(ID3D11DeviceContext* ctx, ID3D11Texture2D* const eye[2],
                           unsigned w, unsigned h)
        {
            if (!xr_swapchain_matches(w * 2, h) && !xr_swapchain_create(w * 2, h))
                return false;
            uint64_t image = 0;
            if (!xr_swapchain_acquire(&image))
                return false;
            for (UINT e = 0; e < 2; ++e)
                ctx->CopySubresourceRegion((ID3D11Texture2D*)image, 0, e * w, 0, 0,
                                           eye[e], 0, nullptr);
            xr_swapchain_release();
            const XrRect left{ 0, 0, int(w), int(h) }, right{ int(w), 0, int(w), int(h) };
            return xr_frame_end(&left, &right);
        }

        bool submit_openvr(ID3D11Texture2D* const eye[2])
        {
            OvrImage img[2]{};
            for (int e = 0; e < 2; ++e)
                img[e].image = (uint64_t)eye[e];
            const float whole[4] = { 0, 0, 1, 1 };
            const bool ok = ovr_submit(img[0], whole, img[1], whole);
            xr_frame_end(nullptr, nullptr);
            return ok;
        }
    }

    void session_start()
    {
        static bool tried = false;
        if (tried || !config().vr_enabled)
            return;
        tried = true;
        g_asked = true;
        g_fake = config().fake_headset;
        g_w = config().fake_shape ? 1536 : 1600;
        g_h = config().fake_shape ? 1501 : 1500;
        if (g_fake)
        {
            log("vr: simulated headset");
            g_hz = config().fake_hz;
            g_started = true;
            publish_fake();
        }
        else
        {
            log_set_activity("VR runtime start");
            g_started = xr_instance_init() && xr_recommended_size(&g_w, &g_h);
            log_set_activity(nullptr);
            if (!g_started)
            {
                log("vr: no headset (%s) -- the game runs flat", xr_last_error());
                return;
            }
            log("vr: the runtime recommends %ux%u per eye", g_w, g_h);
        }
        const float s = config().render_scale;
        g_w = (unsigned(g_w * s) + 4) & ~7u;
        g_h = (unsigned(g_h * s) + 4) & ~7u;
        if (g_w > 8192) g_w = 8192;
        if (g_h > 8192) g_h = 8192;
        log("vr: rendering %ux%u per eye (render_scale %.2f)", g_w, g_h, s);
    }

    bool session_active() { return g_started; }
    bool session_failed() { return g_asked && !g_started; }

    void session_eye_size(unsigned* w, unsigned* h)
    {
        *w = g_w;
        *h = g_h;
    }

    void vr_aim_turn(const Mat point, float up, float right, Mat out)
    {
        const float p = up * 0.0174533f, y = -right * 0.0174533f;
        const Mat pitch = { { 1, 0, 0, 0 }, { 0, cosf(p), sinf(p), 0 },
                            { 0, -sinf(p), cosf(p), 0 }, { 0, 0, 0, 1 } };
        const Mat yaw = { { cosf(y), 0, -sinf(y), 0 }, { 0, 1, 0, 0 },
                          { sinf(y), 0, cosf(y), 0 }, { 0, 0, 0, 1 } };
        Mat turned;
        mul(yaw, point, turned);
        mul(pitch, turned, out);
    }

    ReduxView session_view()
    {
        AcquireSRWLockShared(&g_lock);
        const ReduxView v = g_view;
        ReleaseSRWLockShared(&g_lock);
        return v;
    }

    void session_recentre() { g_recentre = true; }
    void session_step_in() { g_middle = true; }

    unsigned session_recentres() { return g_recentres; }

    void session_reach(const ReduxView& v, float* across, float* up)
    {
        *across = *up = 0.1f;
        for (int e = 0; e < 2; ++e)
            for (int i = 0; i < 4; ++i)
            {
                // A corner of the lens, turned as the lens is: an Index has
                // its two displays angled outward.
                const float x = v.tan[e][i & 1], y = v.tan[e][2 + (i >> 1)];
                float d[3];
                for (int j = 0; j < 3; ++j)
                    d[j] = x * v.eye[e][0][j] + y * v.eye[e][1][j] - v.eye[e][2][j];
                const float ahead = fmaxf(-d[2], 0.1f);
                *across = fmaxf(*across, fabsf(d[0]) / ahead);
                *up = fmaxf(*up, fabsf(d[1]) / ahead);
            }
    }

    ReduxView session_begin(ID3D11Device* dev, bool play, bool fresh)
    {
        report();
        g_play = play;
        g_recentre = g_recentre || (fresh && !g_fake);
        if (g_fake)
        {
            cap_rate();
            pad_read();
            publish_fake();
            pad_frame();
            return session_view();
        }
        bool ok = false;
        on_headset_thread([&]
        {
            if (!g_ready && !g_failed)
            {
                XrVulkanHandles h{};
                h.device = dev;
                g_ready = xr_session_create(h);
                g_failed = !g_ready;
                log("vr: %s", g_ready ? "session up" : xr_last_error());
            }
            XrFrame f{};
            if (g_ready)
            {
                log_set_activity("VR frame wait");
                ok = xr_frame_wait(&f);
                log_set_activity(nullptr);
            }
            if (ok)
            {
                // Just put on: until now it lay on the table.
                static bool worn = false;
                g_recentre = g_recentre || (xr_frame_should_render() && !worn);
                worn = xr_frame_should_render();
                pad_read();
                publish(f);
                pad_frame();
                refresh_rate();
            }
        });
        // Off the head, SteamVR lets the game run as fast as it can.
        if (!ok || !xr_frame_should_render())
            cap_rate();
        // The headset asleep or its menu open: the last pose will do.
        return session_view();
    }

    void session_end(ID3D11DeviceContext* ctx, ID3D11Texture2D* const eye[2])
    {
        if (!g_ready || !xr_frame_begun())
            return;
        on_headset_thread([&]
        {
            if (eye && xr_frame_should_render())
            {
                D3D11_TEXTURE2D_DESC d{};
                eye[0]->GetDesc(&d);
                log_set_activity("VR submit");
                const bool ok = vr_backend() == VrBackendOpenVr
                    ? submit_openvr(eye) : submit_openxr(ctx, eye, d.Width, d.Height);
                log_set_activity(nullptr);
                static bool said = false;
                if (ok && !said)
                    log("vr: first frame in the headset");
                said = said || ok;
                if (!ok)
                    failed("the headset did not take a frame");
            }
            // A frame begun and never ended stalls the session.
            if (xr_frame_begun())
                xr_frame_end(nullptr, nullptr);
        });
    }
}
