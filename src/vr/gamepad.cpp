#include "gamepad.h"

#include "../common/log.h"

#include <windows.h>
#include <setupapi.h>
#include <hidsdi.h>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>

namespace hrvr
{
    namespace
    {
        enum : WORD { Up = 1, Down = 2, Left = 4, Right = 8, Start = 0x10, Back = 0x20,
                      LThumb = 0x40, RThumb = 0x80, LB = 0x100, RB = 0x200,
                      A = 0x1000, B = 0x2000, X = 0x4000, Y = 0x8000 };
        const float kRad = 0.0174533f;

        SRWLOCK g_lock = SRWLOCK_INIT;
        GamepadGet g_get = nullptr;
        Gamepad g_x{}, g_ps{};              // from XInput, from a PlayStation pad
        bool g_x_there = false, g_ps_there = false, g_touch = false;
        ULONGLONG g_gyro_at = 0;            // when the gyro last said something
        float g_turned[2]{};                // degrees since last asked: left, up
        volatile LONG g_on = 0;
        volatile LONG g_shake = 0;          // strong << 16 | weak

        double seconds()
        {
            static LARGE_INTEGER freq{};
            if (!freq.QuadPart)
                QueryPerformanceFrequency(&freq);
            LARGE_INTEGER now{};
            QueryPerformanceCounter(&now);
            return double(now.QuadPart) / double(freq.QuadPart);
        }

        int s16(const BYTE* p) { return (SHORT)(p[0] | p[1] << 8); }

        // --- a PlayStation pad, on its own thread

        struct Device
        {
            HANDLE file = INVALID_HANDLE_VALUE;
            HANDLE read_event = nullptr, write_event = nullptr;
            OVERLAPPED reading{};
            bool waiting = false, five = false, radio = false;  // DualSense, Bluetooth
            DWORD in_size = 0, out_size = 0;
            BYTE in[1024]{};
            float scale[3]{};               // degrees a second for one step
            float bias[3]{}, up[3]{};
            unsigned stamp = 0;
            double at = 0;
            bool had = false;
            // To see whether it lies still.
            double still_since = 0;
            float low[3]{}, high[3]{}, sum[3]{};
            int count = 0;
        };
        Device g_dev;

        void close_device(const char* why)
        {
            Device& d = g_dev;
            if (d.file == INVALID_HANDLE_VALUE)
                return;
            if (d.waiting)
            {
                DWORD n = 0;
                CancelIoEx(d.file, &d.reading);
                GetOverlappedResult(d.file, &d.reading, &n, TRUE);
            }
            CloseHandle(d.file);
            CloseHandle(d.read_event);
            CloseHandle(d.write_event);
            d = Device{};
            AcquireSRWLockExclusive(&g_lock);
            g_ps_there = g_touch = false;
            g_ps = Gamepad{};
            ReleaseSRWLockExclusive(&g_lock);
            log("gamepad: PlayStation pad gone (%s)", why);
        }

        // The pad's own measurements of its gyro. Asking for them over
        // Bluetooth also makes it send full reports, with the gyro in them.
        void calibrate(Device& d, DWORD feature_size)
        {
            for (float& s : d.scale)
                s = 1.0f / 16.4f;
            BYTE b[256]{};
            const DWORD size = feature_size < 64 ? 64 : feature_size > 256 ? 256 : feature_size;
            b[0] = d.five || d.radio ? 5 : 2;
            if (!HidD_GetFeature(d.file, b, size))
            {
                log("gamepad: no gyro calibration (error %lu), usual values taken", GetLastError());
                return;
            }
            // The DualShock 4 orders them differently over Bluetooth.
            const bool grouped = !d.five && d.radio;
            const int speed = s16(b + 19) + s16(b + 21);
            for (int i = 0; i < 3; ++i)
            {
                const int zero = s16(b + 1 + i * 2);
                const int plus = s16(b + 7 + (grouped ? i * 2 : i * 4));
                const int minus = s16(b + (grouped ? 13 + i * 2 : 9 + i * 4));
                const int range = abs(plus - zero) + abs(minus - zero);
                const float s = range ? float(speed) / range : 0.0f;
                if (s > 0.03f && s < 0.12f)
                    d.scale[i] = s;
            }
            log("gamepad: gyro steps %.4f %.4f %.4f deg/s", d.scale[0], d.scale[1], d.scale[2]);
        }

        bool open_device(const wchar_t* path)
        {
            HANDLE f = CreateFileW(path, GENERIC_READ | GENERIC_WRITE,
                                   FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING,
                                   FILE_FLAG_OVERLAPPED, nullptr);
            if (f == INVALID_HANDLE_VALUE)
                return false;
            HIDD_ATTRIBUTES a{ sizeof(a) };
            PHIDP_PREPARSED_DATA data = nullptr;
            HIDP_CAPS caps{};
            bool ok = HidD_GetAttributes(f, &a) && a.VendorID == 0x054C;
            const WORD id = a.ProductID;
            const bool four = id == 0x05C4 || id == 0x09CC || id == 0x0BA0;
            const bool five = id == 0x0CE6 || id == 0x0DF2;
            ok = ok && (four || five) && HidD_GetPreparsedData(f, &data);
            if (ok)
            {
                ok = HidP_GetCaps(data, &caps) == HIDP_STATUS_SUCCESS &&
                     caps.UsagePage == 1 && caps.Usage == 5 &&
                     caps.InputReportByteLength >= 32 &&
                     caps.InputReportByteLength <= sizeof(Device::in);
                HidD_FreePreparsedData(data);
            }
            if (!ok)
            {
                CloseHandle(f);
                return false;
            }
            Device& d = g_dev;
            d.file = f;
            d.five = five;
            d.radio = caps.InputReportByteLength != 64;
            d.in_size = caps.InputReportByteLength;
            d.out_size = caps.OutputReportByteLength;
            d.read_event = CreateEventW(nullptr, TRUE, FALSE, nullptr);
            d.write_event = CreateEventW(nullptr, TRUE, FALSE, nullptr);
            log("gamepad: %s over %s", five ? "DualSense" : "DualShock 4",
                d.radio ? "Bluetooth" : "USB");
            calibrate(d, caps.FeatureReportByteLength);
            return true;
        }

        void find_device()
        {
            GUID hid{};
            HidD_GetHidGuid(&hid);
            const HDEVINFO list = SetupDiGetClassDevsW(&hid, nullptr, nullptr,
                                                       DIGCF_PRESENT | DIGCF_DEVICEINTERFACE);
            if (list == INVALID_HANDLE_VALUE)
                return;
            SP_DEVICE_INTERFACE_DATA one{ sizeof(one) };
            bool found = false;
            for (DWORD i = 0; !found && SetupDiEnumDeviceInterfaces(list, nullptr, &hid, i, &one); ++i)
            {
                alignas(8) BYTE room[1200];
                auto* const detail = (SP_DEVICE_INTERFACE_DETAIL_DATA_W*)room;
                detail->cbSize = sizeof(*detail);
                if (!SetupDiGetDeviceInterfaceDetailW(list, &one, detail, sizeof(room),
                                                      nullptr, nullptr))
                    continue;
                // Sony's number is in the name: nobody else's is opened.
                wchar_t path[600];
                wcsncpy_s(path, detail->DevicePath, _TRUNCATE);
                _wcslwr_s(path);
                if (wcsstr(path, L"054c"))
                    found = open_device(detail->DevicePath);
            }
            SetupDiDestroyDeviceInfoList(list);
        }

        // Turned so far, by the gyro: sideways about what is up in the room,
        // however the pad is held, and up and down about its own long side.
        void sense(Device& d, const BYTE* gyro, const BYTE* accel, float dt)
        {
            float w[3], a[3], n = 0;
            for (int i = 0; i < 3; ++i)
            {
                w[i] = s16(gyro + i * 2) * d.scale[i];
                a[i] = s16(accel + i * 2) / 8192.0f;
                n += a[i] * a[i];
            }
            n = sqrtf(n);
            // At rest for a second: what it still reads is its error.
            const double now = seconds();
            bool moved = !d.count;
            for (int i = 0; i < 3; ++i)
            {
                if (!d.count || w[i] < d.low[i]) d.low[i] = w[i];
                if (!d.count || w[i] > d.high[i]) d.high[i] = w[i];
                moved = moved || d.high[i] - d.low[i] > 1.2f || fabsf(w[i]) > 8.0f;
            }
            if (moved)
            {
                d.count = 0;
                d.still_since = now;
                for (int i = 0; i < 3; ++i)
                {
                    d.low[i] = d.high[i] = w[i];
                    d.sum[i] = 0;
                }
            }
            for (int i = 0; i < 3; ++i)
                d.sum[i] += w[i];
            ++d.count;
            if (now - d.still_since > 1.0 && d.count > 50)
            {
                for (int i = 0; i < 3; ++i)
                    d.bias[i] = d.sum[i] / d.count;
                d.count = 0;
            }
            for (int i = 0; i < 3; ++i)
                w[i] -= d.bias[i];

            // Up turns against the pad, and settles where gravity has it.
            const float r[3] = { w[0] * kRad * dt, w[1] * kRad * dt, w[2] * kRad * dt };
            const float u[3] = { d.up[0], d.up[1], d.up[2] };
            const bool first = u[0] == 0 && u[1] == 0 && u[2] == 0;
            const float blend = first ? 1.0f : n > 0.8f && n < 1.2f ? fminf(dt * 2.0f, 1.0f) : 0.0f;
            float len = 0;
            for (int i = 0; i < 3; ++i)
            {
                const int j = (i + 1) % 3, k = (i + 2) % 3;
                const float turned = u[i] - (r[j] * u[k] - r[k] * u[j]);
                d.up[i] = turned + (a[i] / fmaxf(n, 0.01f) - turned) * blend;
                len += d.up[i] * d.up[i];
            }
            len = sqrtf(len);
            float left = 0;
            for (int i = 0; i < 3; ++i)
            {
                d.up[i] /= fmaxf(len, 0.01f);
                left += w[i] * d.up[i];
            }
            // The trembling of a hand counts for less.
            const float speed = sqrtf(left * left + w[0] * w[0]);
            const float k = fminf(speed / 3.0f, 1.0f) * dt;
            AcquireSRWLockExclusive(&g_lock);
            g_turned[0] += left * k;
            g_turned[1] += w[0] * k;
            g_gyro_at = GetTickCount64();
            ReleaseSRWLockExclusive(&g_lock);
        }

        void take_report(Device& d, DWORD size)
        {
            const BYTE* b = nullptr;
            if (!d.radio && d.in[0] == 1)
                b = d.in + 1;
            else if (d.radio && !d.five && d.in[0] >= 0x11 && d.in[0] <= 0x19)
                b = d.in + 3;
            else if (d.radio && d.five && d.in[0] == 0x31)
                b = d.in + 2;
            if (!b || size < 40)
                return;
            const BYTE *keys, *gyro;
            Gamepad p{};
            float dt;
            if (d.five)
            {
                keys = b + 7;
                gyro = b + 15;
                p.left_trigger = b[4];
                p.right_trigger = b[5];
                unsigned t;
                memcpy(&t, b + 27, 4);
                dt = (t - d.stamp) / 3.0e6f;
                d.stamp = t;
            }
            else
            {
                keys = b + 4;
                gyro = b + 12;
                p.left_trigger = b[7];
                p.right_trigger = b[8];
                const unsigned t = b[9] | b[10] << 8;
                dt = ((t - d.stamp) & 0xFFFF) * 5.3333e-6f;
                d.stamp = t;
            }
            const double now = seconds();
            // Its clock comes round again soon; after a gap ours is right.
            const float since = float(now - d.at);
            if (since > 0.1f || dt > 0.1f)
                dt = fminf(since, 0.1f);
            d.at = now;
            auto axis = [](BYTE v) { return (SHORT)((v * 257) - 32768); };
            p.lx = axis(b[0]);
            p.ly = (SHORT)(-1 - axis(b[1]));
            p.rx = axis(b[2]);
            p.ry = (SHORT)(-1 - axis(b[3]));
            static const WORD hat[8] = { Up, Up | Right, Right, Right | Down, Down,
                                         Down | Left, Left, Left | Up };
            WORD k = (keys[0] & 15) < 8 ? hat[keys[0] & 15] : 0;
            if (keys[0] & 0x10) k |= X;
            if (keys[0] & 0x20) k |= A;
            if (keys[0] & 0x40) k |= B;
            if (keys[0] & 0x80) k |= Y;
            if (keys[1] & 0x01) k |= LB;
            if (keys[1] & 0x02) k |= RB;
            if (keys[1] & 0x10) k |= Back;
            if (keys[1] & 0x20) k |= Start;
            if (keys[1] & 0x40) k |= LThumb;
            if (keys[1] & 0x80) k |= RThumb;
            p.buttons = k;
            AcquireSRWLockExclusive(&g_lock);
            g_ps = p;
            g_ps_there = true;
            g_touch = (keys[2] & 2) != 0;
            ReleaseSRWLockExclusive(&g_lock);
            if (d.had)
                sense(d, gyro, gyro + 6, dt);
            d.had = true;
        }

        void crc(BYTE* b, int size)         // of a Bluetooth report, at its end
        {
            DWORD c = 0xFFFFFFFF;
            for (int i = -1; i < size - 4; ++i)
            {
                c ^= i < 0 ? 0xA2 : b[i];
                for (int k = 0; k < 8; ++k)
                    c = c >> 1 ^ (c & 1 ? 0xEDB88320 : 0);
            }
            c = ~c;
            memcpy(b + size - 4, &c, 4);
        }

        void write_rumble(Device& d)
        {
            static LONG was = 0;
            static ULONGLONG at = 0;
            const LONG want = g_x_there ? 0 : g_shake;
            const ULONGLONG now = GetTickCount64();
            if (want == was && (!want || now - at < 1000))
                return;
            was = want;
            at = now;
            const BYTE strong = BYTE((DWORD)want >> 24), weak = BYTE(want >> 8);
            BYTE b[1024]{};
            DWORD size;
            if (d.five)
            {
                static BYTE turn = 0;
                BYTE* const c = b + (d.radio ? 3 : 1);
                b[0] = d.radio ? 0x31 : 0x02;
                if (d.radio)
                {
                    b[1] = BYTE(turn++ << 4);
                    b[2] = 0x10;
                }
                c[0] = 0x03;
                c[2] = weak;
                c[3] = strong;
                size = d.radio ? 78 : 48;
            }
            else
            {
                BYTE* const c = b + (d.radio ? 3 : 1);
                b[0] = d.radio ? 0x11 : 0x05;
                if (d.radio)
                    b[1] = 0xC0;
                c[0] = 0x01;
                c[3] = weak;
                c[4] = strong;
                size = d.radio ? 78 : 32;
            }
            if (d.radio)
                crc(b, 78);
            if (size < d.out_size && d.out_size <= sizeof(b))
                size = d.out_size;
            OVERLAPPED o{};
            o.hEvent = d.write_event;
            DWORD n = 0;
            if (!WriteFile(d.file, b, size, nullptr, &o) && GetLastError() != ERROR_IO_PENDING)
                return;
            if (WaitForSingleObject(o.hEvent, 50) != WAIT_OBJECT_0)
                CancelIoEx(d.file, &o);
            GetOverlappedResult(d.file, &o, &n, TRUE);
        }

        // One report, waited for a little while.
        void read_device()
        {
            Device& d = g_dev;
            if (!d.waiting)
            {
                ResetEvent(d.read_event);
                d.reading = OVERLAPPED{};
                d.reading.hEvent = d.read_event;
                if (!ReadFile(d.file, d.in, d.in_size, nullptr, &d.reading) &&
                    GetLastError() != ERROR_IO_PENDING)
                {
                    close_device("cannot be read");
                    return;
                }
                d.waiting = true;
            }
            if (WaitForSingleObject(d.read_event, 8) != WAIT_OBJECT_0)
                return;
            DWORD n = 0;
            d.waiting = false;
            if (GetOverlappedResult(d.file, &d.reading, &n, FALSE))
                take_report(d, n);
            else
                close_device("switched off");
        }

        // Developer: a gamepad out of a file. Buttons, triggers, sticks as
        // XInput has them, then the gyro's degrees a second: left, up.
        void read_fake()
        {
            static double last = seconds();
            const double now = seconds();
            const float dt = float(now - last);
            last = now;
            wchar_t path[MAX_PATH];
            swprintf_s(path, L"%shrvr_gamepad.txt", exe_dir());
            FILE* f = nullptr;
            int v[8]{};
            float g[2]{};
            if (_wfopen_s(&f, path, L"r") || !f)
                return;
            const int n = fscanf_s(f, "%i %d %d %d %d %d %d %f %f", &v[0], &v[1], &v[2], &v[3],
                                   &v[4], &v[5], &v[6], &g[0], &g[1]);
            fclose(f);
            if (n < 7)
                return;
            AcquireSRWLockExclusive(&g_lock);
            g_ps = { (WORD)v[0], (BYTE)v[1], (BYTE)v[2], (SHORT)v[3], (SHORT)v[4],
                     (SHORT)v[5], (SHORT)v[6] };
            g_ps_there = true;
            if (n == 9)
            {
                g_turned[0] += g[0] * dt;
                g_turned[1] += g[1] * dt;
                g_gyro_at = GetTickCount64();
            }
            ReleaseSRWLockExclusive(&g_lock);
        }

        void read_xinput()
        {
            // Asking for one that is not there takes long.
            static ULONGLONG asked = 0;
            const ULONGLONG now = GetTickCount64();
            if (!g_get || (!g_x_there && asked && now - asked < 2000))
                return;
            asked = now;
            GamepadPacket s{};
            const bool there = g_get(0, &s) == ERROR_SUCCESS;
            if (there != g_x_there)
                log("gamepad: Xbox type %s", there ? "found" : "gone");
            AcquireSRWLockExclusive(&g_lock);
            g_x_there = there;
            g_x = there ? s.pad : Gamepad{};
            ReleaseSRWLockExclusive(&g_lock);
        }

        DWORD WINAPI run(void*)
        {
            SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_ABOVE_NORMAL);
            ULONGLONG looked = 0;
            for (;;)
            {
                if (!config().gamepad || !config().controls)
                {
                    close_device("not wanted");
                    Sleep(200);
                    continue;
                }
                if (config().fake_pad)
                {
                    read_fake();
                    Sleep(10);
                    continue;
                }
                read_xinput();
                const ULONGLONG now = GetTickCount64();
                if (g_dev.file == INVALID_HANDLE_VALUE && (!looked || now - looked > 3000))
                {
                    looked = now;
                    find_device();
                }
                if (g_dev.file == INVALID_HANDLE_VALUE)
                {
                    Sleep(8);
                    continue;
                }
                read_device();
                if (g_dev.file != INVALID_HANDLE_VALUE)
                    write_rumble(g_dev);
            }
        }

        bool in_front()
        {
            DWORD process = 0;
            GetWindowThreadProcessId(GetForegroundWindow(), &process);
            return process == GetCurrentProcessId();
        }

        float wrap(float a)
        {
            while (a > 3.14159265f) a -= 6.2831853f;
            while (a < -3.14159265f) a += 6.2831853f;
            return a;
        }

        // Upright at `at`, metres from the head, and pointing where a look along
        // `line` meets something `far_off` away.
        void towards(const Mat head, const float at[3], const float line[3], float far_off,
                     Mat out)
        {
            float back[3], n = 0;
            for (int j = 0; j < 3; ++j)
            {
                out[3][j] = head[3][j] + at[j] * config().world_scale;
                back[j] = at[j] - line[j] * far_off;
                n += back[j] * back[j];
            }
            n = sqrtf(n);
            for (int j = 0; j < 3; ++j)
                out[2][j] = back[j] / n;
            const float level = fmaxf(sqrtf(out[2][0] * out[2][0] + out[2][2] * out[2][2]), 1e-3f);
            out[0][0] = out[2][2] / level;
            out[0][1] = 0;
            out[0][2] = -out[2][0] / level;
            for (int j = 0; j < 3; ++j)
            {
                const int a = (j + 1) % 3, b = (j + 2) % 3;
                out[1][j] = out[2][a] * out[0][b] - out[2][b] * out[0][a];
            }
            out[0][3] = out[1][3] = out[2][3] = 0;
            out[3][3] = 1;
        }

        volatile LONG g_aim_home = 0;       // the gun back to where the eyes look
    }

    void gamepad_start(GamepadGet get)
    {
        static bool started = false;
        if (started)
            return;
        started = true;
        g_get = get;
        if (const HANDLE t = CreateThread(nullptr, 0, run, nullptr, 0, nullptr))
            CloseHandle(t);
    }

    bool gamepad_direct(Gamepad* out)
    {
        AcquireSRWLockShared(&g_lock);
        const bool there = g_ps_there && !g_x_there;
        if (there)
            *out = g_ps;
        ReleaseSRWLockShared(&g_lock);
        return there;
    }

    void gamepad_rumble(unsigned short strong, unsigned short weak)
    {
        g_shake = LONG(DWORD(strong) << 16 | weak);
    }

    bool gamepad_on() { return g_on != 0; }

    bool gamepad_connected() { return g_x_there || g_ps_there; }

    bool gamepad_gyro()
    {
        AcquireSRWLockShared(&g_lock);
        const ULONGLONG at = g_gyro_at;
        ReleaseSRWLockShared(&g_lock);
        return at && GetTickCount64() - at < 1000;
    }

    // With both, one is the other seen twice (Steam makes an Xbox pad of a
    // PlayStation one), or lies about.
    Gamepad gamepad_state()
    {
        AcquireSRWLockShared(&g_lock);
        const Gamepad p = g_x_there ? g_x : g_ps;
        ReleaseSRWLockShared(&g_lock);
        return p;
    }

    float gamepad_turn() { return gamepad_state().rx / 32767.0f; }

    float gamepad_walk()
    {
        const Gamepad p = gamepad_state();
        return fminf(sqrtf(float(p.lx) * p.lx + float(p.ly) * p.ly) / 32767.0f, 1.0f);
    }

    int gamepad_frame(bool vr_used)
    {
        const Gamepad p = gamepad_state();
        const bool wanted = config().gamepad && config().controls && gamepad_connected();
        const bool used = p.buttons || p.left_trigger > 40 || p.right_trigger > 40 ||
            abs(p.lx) > 13000 || abs(p.ly) > 13000 || abs(p.rx) > 13000 || abs(p.ry) > 13000;
        bool on = g_on != 0;
        if (!wanted || vr_used)
            on = false;
        else if (used)
            on = true;
        else if (on && in_front())
            // Back to the mouse and keyboard, which the hand would hold up.
        {
            static const int keys[] = { VK_LBUTTON, VK_RBUTTON, 'W', 'A', 'S', 'D' };
            for (const int key : keys)
                on = on && !(GetAsyncKeyState(key) & 0x8000);
        }
        if (on != (g_on != 0))
        {
            log("gamepad: %s", on ? "has the gun" : "put down");
            g_on = on;
            g_aim_home = 1;
        }

        static bool both_down = false, both_used = false, right_down = false,
                    right_used = false, touch_down = false;
        static ULONGLONG both_since = 0, right_since = 0;
        const ULONGLONG now = GetTickCount64();
        int r = 0;
        const bool both = on && (p.buttons & LThumb) && (p.buttons & RThumb);
        if (both && !both_down)
        {
            both_since = now;
            both_used = false;
        }
        if (both && !both_used && now - both_since > 900)
        {
            both_used = true;
            r |= GamepadMenu;
        }
        both_down = both;
        const bool right = on && (p.buttons & RThumb);
        if (right && !right_down)
        {
            right_since = now;
            right_used = false;
        }
        if (both)
            right_used = true;
        if (right && !right_used && now - right_since > 900)
        {
            right_used = true;
            r |= GamepadRecentre;
        }
        if (!right && right_down && !right_used)
            g_aim_home = 1;
        right_down = right;
        const bool touch = on && g_touch;
        if (touch && !touch_down)
            r |= GamepadMenu;
        touch_down = touch;
        if (r)
            g_aim_home = 1;
        return r;
    }

    void gamepad_hand(const Mat head, unsigned recentres, Mat hand, Mat point)
    {
        static float yaw = 0, pitch = 0;    // where the gun points
        static unsigned seen = ~0u;
        static double last = 0;
        const double now = seconds();
        const float dt = fminf(fmaxf(float(now - last), 0.0f), 0.1f);
        last = now;
        const float fx = -head[2][0], fy = -head[2][1], fz = -head[2][2];
        // Looking straight up or down there is no heading: the last one stays.
        static float look = 0;
        if (fx * fx + fz * fz > 0.01f)
            look = atan2f(-fx, -fz);
        const float tilt = asinf(fmaxf(-1.0f, fminf(1.0f, fy)));

        AcquireSRWLockExclusive(&g_lock);
        const float turned[2] = { g_turned[0], g_turned[1] };
        g_turned[0] = g_turned[1] = 0;
        ReleaseSRWLockExclusive(&g_lock);
        if (InterlockedExchange(&g_aim_home, 0) || seen != recentres)
        {
            yaw = look;
            pitch = tilt;
        }
        seen = recentres;
        if (config().gamepad_gyro_aim && gamepad_gyro())
        {
            // Free of the head, but never far out of sight.
            const float k = config().gyro_speed * kRad, side = 40 * kRad, high = 35 * kRad;
            yaw = look + fmaxf(-side, fminf(side, wrap(yaw + turned[0] * k - look)));
            pitch = tilt + fmaxf(-high, fminf(high, pitch + turned[1] * k - tilt));
        }
        else
        {
            // A moment behind the head, so that it has some weight.
            const float k = 1.0f - expf(-dt / 0.05f);
            yaw = wrap(yaw + wrap(look - yaw) * k);
            pitch += (tilt - pitch) * k;
        }
        pitch = fmaxf(-1.4f, fminf(1.4f, pitch));

        // Beside and below the eye. It goes only part of the way that it is
        // turned from the head, as an arm would, and so stays in sight.
        const float by = look + wrap(yaw - look) * 0.4f, bt = tilt + (pitch - tilt) * 0.4f;
        const float c = cosf(by), s = sinf(by), cp = cosf(bt), sp = sinf(bt);
        const float ahead[3] = { -s * cp, sp, -c * cp }, right[3] = { c, 0, -s };
        const float up[3] = { s * sp, cp, c * sp };
        const float line[3] = { -sinf(yaw) * cosf(pitch), sinf(pitch), -cosf(yaw) * cosf(pitch) };
        const float hold[3] = { config().left_handed ? -0.17f : 0.17f, -0.27f, 0.38f };
        float at[3];
        for (int j = 0; j < 3; ++j)
            at[j] = right[j] * hold[0] + up[j] * hold[1] + ahead[j] * hold[2];
        // Turned in to meet the line of sight: a gun far off, a pointer on
        // the panel it is for.
        towards(head, at, line, 10.0f, hand);
        towards(head, at, line, 1.0f, point);
    }
}
