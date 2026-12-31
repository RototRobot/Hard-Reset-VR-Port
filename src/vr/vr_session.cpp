#include "vr_session.h"
#include "aim_target.h"
#include "third_person.h"
#include "gamepad.h"
#include "vr_backend.h"
#include "camera.h"
#include "menu_buttons.h"
#include "settings_menu.h"
#include "two_hands.h"
#include "weapon_wheel.h"

#include "../common/config.h"
#include "../common/log.h"

#include <windows.h>
#include <d3d9_vr.h>

namespace hrvr
{
    namespace
    {
        typedef HRESULT(WINAPI* CreateVR9)(IDirect3DDevice9*, IDirect3DVR9**);

        bool g_started = false;     // a runtime answered
        bool g_fake = false;
        bool g_ready = false;       // session on a device
        unsigned g_w = 0, g_h = 0;
        IDirect3DVR9* g_vr = nullptr;
        IDirect3DDevice9* g_device = nullptr;   // the real one

        SRWLOCK g_lock = SRWLOCK_INIT;
        VrView g_view{};
        VrInput g_input{};
        volatile float g_rumble = 0.0f;

        Mat g_origin_inv = { {1,0,0,0}, {0,1,0,0}, {0,0,1,0}, {0,0,0,1} };
        bool g_have_origin = false;
        volatile bool g_recentre = false, g_middle = false;
        unsigned g_recentres = 0;
        bool g_swap = false;

        unsigned g_frames = 0;
        LARGE_INTEGER g_qpf{}, g_since{};
        double g_waited = 0.0;

        bool pressed(int key)
        {
            static bool down[256];
            const bool now = (GetAsyncKeyState(key) & 0x8000) != 0;
            const bool hit = now && !down[key];
            down[key] = now;
            return hit;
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
            g_recentre = false;
            ++g_recentres;
            log("vr: recentred");
        }

        // From outside the player may not walk off from the character.
        void leash(Mat head)
        {
            if (third_person() == FirstPerson)
                return;
            const float side = 1.5f, down = 0.8f, up = 1.0f;
            const float n = sqrtf(head[3][0] * head[3][0] + head[3][2] * head[3][2]);
            const float k = n > side ? side / n : 1.0f;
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
        void read_hands(const XrFrame& f, VrView& v)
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
        void make_hand(VrView& v)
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

        void read_input(VrInput& in)
        {
            in.active = xr_input_active();
            if (!in.active)
                return;
            for (int h = 0; h < 2; ++h)
            {
                xr_input_stick(h, &in.stick[h][0], &in.stick[h][1]);
                in.trigger[h] = xr_input_trigger(h);
                in.squeeze[h] = xr_input_squeeze(h);
                in.primary[h] = xr_input_button(h, XrButtonPrimary);
                in.secondary[h] = xr_input_button(h, XrButtonSecondary);
                in.click[h] = xr_input_button(h, XrButtonStick);
                in.menu[h] = xr_input_button(h, XrButtonMenu);
                in.trackpad[h] = xr_input_button(h, XrButtonTrackpad);
            }
            menu_buttons_frame(oxr_menu_lost(), in.menu);
            const float r = g_rumble * config().rumble;
            if (r > 0.02f)
                xr_input_haptic(config().left_handed ? 0 : 1, 0.05f, 0.0f, r);
        }

        void publish(const XrFrame& f)
        {
            const float scale = config().world_scale;
            const int asked = gamepad_frame(vr_input_used(g_input));
            if (asked & GamepadMenu)
                menu_toggle();
            if (asked & GamepadRecentre)
                g_recentre = true;
            const TrackedPose& hmd = f.poses[kPoseHmd];
            VrView v{};
            v.valid = f.eyes_valid && hmd.bPoseIsValid;
            if (v.valid)
            {
                Mat head;
                from_pose(hmd.mDeviceToAbsoluteTracking, scale, head);
                if (pressed(VK_HOME) || g_recentre || !g_have_origin)
                    recentre(head);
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
                if (!said)
                {
                    said = true;
                    for (int e = 0; e < 2; ++e)
                        log("vr: eye %d tangents L%.3f R%.3f D%.3f U%.3f, "
                            "offset %.4f %.4f %.4f", e, v.tan[e][0],
                            v.tan[e][1], v.tan[e][2], v.tan[e][3],
                            v.eye[e][3][0], v.eye[e][3][1], v.eye[e][3][2]);
                    for (int e = 0; e < 2; ++e)
                        log("vr: eye %d is turned %.2f right, %.2f up, %.2f over (degrees)", e,
                            -57.29578f * atan2f(v.eye[e][2][0], v.eye[e][2][2]),
                            57.29578f * asinf(fmaxf(-1, fminf(1, -v.eye[e][2][1]))),
                            57.29578f * atan2f(v.eye[e][0][1], v.eye[e][0][0]));
                }
            }
            VrInput in{};
            if (!g_fake)
                read_input(in);
            else if (config().fake_hands)
            {
                in.active = true;
                menu_buttons_frame(true, in.menu);
                in.stick[0][1] = config().fake_walk;
                in.stick[1][0] = config().fake_turn;
                if ((config().fake_buttons & 0x10000) && GetTickCount() % 3000 < 200)
                    in.trigger[1] = 1.0f;
                // X: a tap every 3 s (0x4000), or held in once (0x40000).
                static DWORD level = 0;
                const DWORD now = GetTickCount();
                if (!level && camera_in_game())
                    level = now;
                in.primary[0] = level &&
                    (((config().fake_buttons & 0x4000) && now % 3000 < 200) ||
                     ((config().fake_buttons & 0x40000) && now - level > 3000 &&
                      now - level < 4000));
                // Left stick held in once (0x80000), both (0x100000).
                const bool held = level && now - level > 3000 && now - level < 4500;
                in.click[0] = held && (config().fake_buttons & 0x180000);
                in.click[1] = held && (config().fake_buttons & 0x100000);
                // Left stick tapped every 4 s (0x800000).
                if (level && (config().fake_buttons & 0x800000) &&
                    (now - level) % 4000 > 3850)
                    in.click[0] = true;
                const int off = config().left_handed ? 1 : 0;
                in.squeeze[off] = config().fake_grip;
                in.trigger[1 - off] = fmaxf(in.trigger[1 - off], config().fake_trigger);
                in.trigger[off] = config().fake_off_trigger;
                in.primary[off] = in.primary[off] || config().fake_off_primary;
                in.secondary[1 - off] = config().fake_gun_secondary;
                // Grips in turn, 1.5 s every 3 s (0x200000), the stick
                // pointing at one mode after the other; only tapped (0x400000).
                if (level && (config().fake_buttons & 0x600000))
                {
                    const DWORD t = now - level, step = t / 3000, at = t % 3000;
                    const bool tap = (config().fake_buttons & 0x400000) != 0;
                    if (at < (tap ? 100u : 1500u))
                        in.squeeze[step & 1] = 1.0f;
                    if (!tap && at > 400 && at < 1600)
                    {
                        const float a = (step / 2 % 5) * 1.2566371f;
                        in.stick[1][0] = sinf(a);
                        in.stick[1][1] = cosf(a);
                    }
                }
            }
            two_hands_frame(v, in);
            AcquireSRWLockExclusive(&g_lock);
            g_input = in;
            g_view = v;
            ReleaseSRWLockExclusive(&g_lock);
        }

        // No headset: lenses to test with on the monitor. 0 = wide and plain,
        // 1 = like a Quest 3 (much further down and out), 2 = like an Index
        // (displays angled 5 degrees outward). Roughly theirs, not measured.
        void publish_fake()
        {
            XrFrame f{};
            const float yaw = config().fake_yaw * 0.0174533f;
            Mat34& h = f.poses[kPoseHmd].mDeviceToAbsoluteTracking;
            const float down = config().fake_down * -0.0174533f;
            const float c = cosf(yaw), s = sinf(yaw), cd = cosf(down), sd = sinf(down);
            const float turned[3][3] = { { c, s * sd, s * cd }, { 0, cd, -sd },
                                         { -s, c * sd, c * cd } };
            for (int i = 0; i < 3; ++i)
                memcpy(h.m[i], turned[i], sizeof(turned[i]));
            h.m[1][3] = config().fake_lift;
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
                if (config().fake_off_on && i == (config().left_handed ? 1 : 0))
                    for (int j = 0; j < 3; ++j)
                        p.mDeviceToAbsoluteTracking.m[j][3] = config().fake_off[j];
                p.mDeviceToAbsoluteTracking.m[0][3] += at[0];
                p.mDeviceToAbsoluteTracking.m[2][3] += at[1];
                p.bPoseIsValid = p.bDeviceIsConnected = true;
            }
            for (int e = 0; e < 2; ++e)
            {
                XrEyeView& v = f.eyes[e];
                static const float lens[3][4] = {   // out, in, down, up
                    { 1.30f, 0.95f, 1.20f, 0.95f },
                    { 1.38f, 0.84f, 1.43f, 0.97f },
                    { 1.20f, 0.95f, 1.11f, 1.11f } };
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
            if (!g_have_origin)
            {
                Mat id = { {1,0,0,0}, {0,1,0,0}, {0,0,1,0}, {0,0,0,1} };
                memcpy(g_origin_inv, id, sizeof(id));
                g_have_origin = true;
            }
            publish(f);
        }

        void queue_lock(bool lock)
        {
            if (lock)
                g_vr->LockSubmissionQueue();
            else
                g_vr->UnlockSubmissionQueue();
        }

        void end_empty()
        {
            g_vr->LockSubmissionQueue();
            xr_frame_end(nullptr, nullptr);
            g_vr->UnlockSubmissionQueue();
        }

        void failed(const char* what)
        {
            static unsigned n = 0;
            if (n++ < 5)
                log("vr: %s", what);
        }

        bool submit_openxr(IDirect3DSurface9* s[2], unsigned w, unsigned h)
        {
            if (!xr_swapchain_matches(w * 2, h))
            {
                // Waits for the GPU, so not under the queue lock.
                g_vr->ReleaseExternalImages();
                g_vr->LockSubmissionQueue();
                const bool made = xr_swapchain_create(w * 2, h);
                g_vr->UnlockSubmissionQueue();
                log("vr: swapchain %ux%u %s", w * 2, h, made ? "made" : "FAILED");
                if (!made)
                    return false;
            }
            uint64_t image = 0;
            g_vr->LockSubmissionQueue();
            const bool acquired = xr_swapchain_acquire(&image);
            g_vr->UnlockSubmissionQueue();
            if (!acquired)
                return false;
            D3D9_VR_EXTERNAL_IMAGE dst{};
            dst.Image = image;
            dst.Format = (VkFormat)xr_swapchain_format();
            dst.Width = w * 2;
            dst.Height = h;
            log_set_activity("DXVK CopySurfaceToImage");
            const bool ok =
                SUCCEEDED(g_vr->CopySurfaceToImage(s[0], &dst, 0, 0, FALSE)) &&
                SUCCEEDED(g_vr->CopySurfaceToImage(s[1], &dst, (INT)w, 0, FALSE));
            log_set_activity(nullptr);
            const XrRect left{ 0, 0, (int)w, (int)h };
            const XrRect right{ (int)w, 0, (int)w, (int)h };
            g_vr->LockSubmissionQueue();
            xr_swapchain_release();
            const bool ended = xr_frame_end(ok ? &left : nullptr,
                                            ok ? &right : nullptr);
            g_vr->UnlockSubmissionQueue();
            return ok && ended;
        }

        bool submit_openvr(IDirect3DSurface9* s[2])
        {
            OvrImage img[2]{};
            for (int e = 0; e < 2; ++e)
            {
                D3D9_TEXTURE_VR_DESC d{};
                log_set_activity("DXVK TransferSurface");
                const bool ok = SUCCEEDED(g_vr->TransferSurface(s[e], TRUE)) &&
                                SUCCEEDED(g_vr->GetVRDesc(s[e], &d));
                log_set_activity(nullptr);
                if (!ok || !d.Image || !d.Device || !d.PhysicalDevice ||
                    !d.Instance || !d.Queue || !d.Width || !d.Height ||
                    !d.Format || d.SampleCount != 1)
                    return false;
                img[e] = { d.Image, d.Instance, d.PhysicalDevice, d.Device,
                           d.Queue, d.QueueFamilyIndex, d.Width, d.Height,
                           (uint32_t)d.Format, d.SampleCount };
            }
            const float whole[4] = { 0, 0, 1, 1 };
            g_vr->LockSubmissionQueue();
            const bool ok = ovr_submit(img[0], whole, img[1], whole);
            xr_frame_end(nullptr, nullptr);
            g_vr->UnlockSubmissionQueue();
            return ok;
        }

        // The headset's own, 90 until it has said.
        double g_hz = 90.0;

        void refresh_rate()
        {
            // It can be changed while playing; once a second is enough.
            static DWORD asked = 0;
            if (asked && GetTickCount() - asked < 1000)
                return;
            asked = GetTickCount() | 1;
            const double hz = xr_refresh_hz();
            // A runtime that halves the rate for a slow game may give the half.
            static double most = 0.0;
            if (hz < 45.0 || hz > 500.0 || hz < most + 0.5)
                return;
            g_hz = most = hz;
            log("vr: the headset runs at %.1f Hz", hz);
        }

        // Nothing else holds the game back while the headset does not: menus
        // would run at hundreds of frames a second.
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
            if (timer && due.QuadPart &&
                SetWaitableTimer(timer, &due, 0, nullptr, nullptr, FALSE))
                WaitForSingleObject(timer, 100);
            else
                Sleep((DWORD)(left * 1000 / freq.QuadPart));
        }

        void report()
        {
            LARGE_INTEGER now{};
            QueryPerformanceCounter(&now);
            if (!g_qpf.QuadPart)
            {
                QueryPerformanceFrequency(&g_qpf);
                g_since = now;
            }
            ++g_frames;
            g_waited += xr_frame_wait_ms();
            // An average hides a stutter: the longest, and how many took more
            // than one turn of the headset and a half.
            static LARGE_INTEGER before = now;
            static double longest = 0;
            static unsigned late = 0;
            const double took = double(now.QuadPart - before.QuadPart) * 1000.0 /
                                double(g_qpf.QuadPart);
            before = now;
            longest = fmax(longest, took);
            late += took > 1500.0 / g_hz;
            const double ms = double(now.QuadPart - g_since.QuadPart) * 1000.0 /
                              double(g_qpf.QuadPart);
            if (ms < 10000.0)
                return;
            log("perf: %.0f fps, %.1f ms a frame, of which %.1f ms waiting for "
                "the headset; longest %.1f ms, %u of %u late", g_frames * 1000.0 / ms,
                ms / g_frames, g_waited / g_frames, longest, late, g_frames);
            longest = 0;
            late = 0;
            g_since = now;
            g_frames = 0;
            g_waited = 0.0;
        }
    }

    bool vr_active() { return g_started; }

    void vr_eye_size(unsigned* w, unsigned* h)
    {
        *w = g_w;
        *h = g_h;
    }

    void vr_reach(const VrView& v, float* across, float* up)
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

    void vr_start()
    {
        static bool tried = false;
        if (tried || !config().vr_enabled)
            return;
        tried = true;
        g_fake = config().fake_headset;
        g_w = config().fake_shape ? 1536 : 1600;
        g_h = config().fake_shape ? 1501 : 1500;
        if (g_fake)
        {
            log("vr: simulated headset");
            g_hz = config().fake_hz;
            g_started = true;
            publish_fake();
            return;
        }
        log_set_activity("VR runtime start");
        const bool ok = xr_instance_init() && xr_recommended_size(&g_w, &g_h);
        log_set_activity(nullptr);
        if (!ok)
        {
            log("vr: no headset (%s) -- the game runs flat", xr_last_error());
            return;
        }
        log("vr: the runtime recommends %ux%u per eye", g_w, g_h);
        const float s = config().render_scale;
        g_w = ((unsigned)(g_w * s) + 4) & ~7u;
        g_h = ((unsigned)(g_h * s) + 4) & ~7u;
        // The engine's targets are capped by D3D9 at 8192; 4096 is plenty.
        if (g_w > 4096) g_w = 4096;
        if (g_h > 4096) g_h = 4096;
        log("vr: rendering %ux%u per eye (render_scale %.2f)", g_w, g_h, s);
        g_started = true;
    }

    void vr_present_params(D3DPRESENT_PARAMETERS* pp)
    {
        if (!g_started || !pp)
            return;
        pp->BackBufferWidth = g_w;
        pp->BackBufferHeight = g_h;
        pp->Windowed = TRUE;
        pp->FullScreen_RefreshRateInHz = 0;
        // The headset paces the game, not the monitor.
        pp->PresentationInterval = D3DPRESENT_INTERVAL_IMMEDIATE;
    }

    void vr_device_created(IDirect3DDevice9* real)
    {
        if (!g_started || g_fake)
            return;
        if (g_ready)
            vr_device_closing(g_device);
        HMODULE backend = GetModuleHandleW(L"d3d9_dxvk.dll");
        auto create = backend ? (CreateVR9)GetProcAddress(
            backend, "Direct3DCreateVR9") : nullptr;
        IDirect3DVR9* vr = nullptr;
        if (!create || FAILED(create(real, &vr)) || !vr)
        {
            log("vr: d3d9_dxvk.dll is missing or not our build -- no headset");
            return;
        }
        D3D9_VR_DEVICE_DESC d{};
        if (FAILED(vr->GetDeviceDesc(&d)) || !d.Device)
        {
            vr->Release();
            log("vr: DXVK did not describe its Vulkan device");
            return;
        }
        XrVulkanHandles vk{};
        vk.instance = d.Instance;
        vk.physical_device = d.PhysicalDevice;
        vk.device = d.Device;
        vk.queue_family = d.QueueFamilyIndex;
        vk.queue_index = d.QueueIndex;
        vr->LockSubmissionQueue();
        const bool ok = xr_session_create(vk);
        vr->UnlockSubmissionQueue();
        if (!ok)
        {
            vr->Release();
            log("vr: no session (%s)", xr_last_error());
            return;
        }
        g_vr = vr;
        g_device = real;
        g_ready = true;
        oxr_set_queue_lock(queue_lock);
        log("vr: session up");
    }

    void vr_device_closing(IDirect3DDevice9* real)
    {
        // The session lives on this device's VkDevice, so it goes first.
        if (!g_ready || real != g_device)
            return;
        g_ready = false;
        oxr_set_queue_lock(nullptr);
        log("vr: ending the session");
        g_vr->ReleaseExternalImages();
        g_vr->LockSubmissionQueue();
        xr_session_destroy();
        g_vr->UnlockSubmissionQueue();
        g_vr->Release();
        g_vr = nullptr;
        g_device = nullptr;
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

    VrView vr_view()
    {
        AcquireSRWLockShared(&g_lock);
        const VrView v = g_view;
        ReleaseSRWLockShared(&g_lock);
        return v;
    }

    VrInput vr_input()
    {
        AcquireSRWLockShared(&g_lock);
        const VrInput in = g_input;
        ReleaseSRWLockShared(&g_lock);
        return in;
    }

    int vr_move_hand()
    {
        return config().swap_sticks ? 1 : 0;
    }

    float vr_turn_stick()
    {
        if (gamepad_on())
            return menu_open() ? 0.0f : gamepad_turn();
        const VrInput in = vr_input();
        return in.active && !menu_open() && !wheel_has_stick() ? in.stick[1 - vr_move_hand()][0] : 0.0f;
    }

    void vr_recentre() { g_recentre = true; }
    void vr_step_in() { g_middle = true; }

    void vr_view_scale(VrView& v, float scale)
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
    unsigned vr_recentres() { return g_recentres; }

    void vr_rumble(float strength) { g_rumble = strength; }

    void vr_submit(IDirect3DSurface9* left, IDirect3DSurface9* right, bool again)
    {
        oxr_same_views(again);
        if (!g_ready || !xr_frame_begun())
            return;
        D3DSURFACE_DESC d{};
        if (pressed(VK_END))
        {
            g_swap = !g_swap;
            log("vr: eyes %s", g_swap ? "swapped" : "normal");
        }
        IDirect3DSurface9* s[2] = { g_swap ? right : left, g_swap ? left : right };
        bool ok = left && right && SUCCEEDED(left->GetDesc(&d)) &&
                  xr_frame_should_render();
        if (ok)
        {
            ok = vr_backend() == VrBackendOpenVr
                ? submit_openvr(s) : submit_openxr(s, d.Width, d.Height);
            static bool said = false;
            if (ok && !said)
            {
                said = true;
                log("vr: first frame in the headset");
            }
            if (!ok)
                failed("the headset did not take a frame");
        }
        // A frame begun and never ended stalls the session.
        if (xr_frame_begun())
            end_empty();
    }

    void vr_wait()
    {
        if (g_fake)
        {
            publish_fake();
            cap_rate();
            report();
            return;
        }
        if (!g_ready)
        {
            cap_rate();
            return;
        }
        if (xr_frame_begun())
            end_empty();
        XrFrame f{};
        log_set_activity("VR frame wait");
        const bool ok = xr_frame_wait(&f);
        log_set_activity(nullptr);
        if (!ok)
        {
            cap_rate();
            return;
        }
        publish(f);
        refresh_rate();
        report();
    }
}
