// Pointing at the game's own menus. The hand's beam moves what the game takes
// for the mouse, and the trigger is its button. A stick or a button of the pad
// takes the choice over until the hand moves on.

#include "redux.h"
#include "../vr/gamepad.h"

#include "../common/config.h"
#include "../common/log.h"

#include <windows.h>
#include <cmath>

namespace hrvr
{
    namespace
    {
        void** const kCursorImport = (void**)game(0x140850598);       // GetCursorPos
        const HWND* const kWindow = (const HWND*)game(0x140D25138);
        const char* const kCursorLocked = (const char*)game(0x140D45938); // GInput.m_mouse
        // Where the game takes the window's inside to be, on the desktop.
        RECT* const kInside = (RECT*)game(0x140D4594C);
        const unsigned* const kScreen = (const unsigned*)game(0x140D67CD8);   // width, height
        const int* const kRawInput = (const int*)game(0x140D56030);   // mouse_raw_input
        char* const kKeyFocus = (char*)game(0x140D67689);     // GGameMenuManager.m_showFocus
        char* const kPadFocus = (char*)game(0x140D6768A);
        const uintptr_t kSetPadFocus = game(0x1400AC144);     // in CGamepadInput::Update
        const int* const kLoading = (const int*)game(0x140D675E4);    // GGameMenuManager's
        const int* const kFilm = (const int*)game(0x140C72320);       // GVideoPlayer

        // One word, so that any thread may read it: bit 31 = in use, then x
        // and y in 1/32767 and 1/65535.
        volatile LONG g_point = 0;
        POINT g_mouse{};
        ULONGLONG g_mouse_moved = 0;
        bool g_clicked = false;

        // Unlocked, the game takes the distance from the window's corner as
        // pixels of the picture, which is larger, and keeps it inside.
        BOOL WINAPI cursor_pos(LPPOINT p)
        {
            const BOOL ok = GetCursorPos(p);
            RECT c{};
            POINT o{};
            const int w = int(kScreen[0]), h = int(kScreen[1]);
            if (!ok || *kCursorLocked || !session_active() || w <= 0 || h <= 0 ||
                !GetClientRect(*kWindow, &c) || c.right <= 0 || c.bottom <= 0 ||
                !ClientToScreen(*kWindow, &o))
                return ok;
            *kInside = { o.x, o.y, o.x + w, o.y + h };
            const DWORD at = (DWORD)g_point;
            if (at >> 31)
            {
                p->x = o.x + LONG(float(at >> 16 & 0x7FFF) / 32767.0f * float(w - 1));
                p->y = o.y + LONG(float(at & 0xFFFF) / 65535.0f * float(h - 1));
                return ok;
            }
            p->x = o.x + MulDiv(p->x - o.x, w, c.right);
            p->y = o.y + MulDiv(p->y - o.y, h, c.bottom);
            return ok;
        }

        bool in_menu()
        {
            return !*kCursorLocked && !*(const volatile int*)kLoading && *kFilm <= 0;
        }

        // Where the gun hand points on it, 0..1 from the top left.
        bool aim(const ReduxView& v, const MenuScreen& s, float at[2])
        {
            const int hand = config().left_handed ? 0 : 1;
            // A gamepad has the menus' own way of choosing.
            if (!config().controls || !v.hand_valid[hand] || gamepad_on())
                return false;
            const Mat& m = v.point[hand];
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
            at[0] = at[1] = 0.5f;
            for (int j = 0; j < 3; ++j)
            {
                const float d = m[3][j] - m[2][j] * on / dn - s.c[j];
                at[0] += d * s.x[j] / xx * 0.5f;
                at[1] -= d * s.y[j] / yy * 0.5f;
            }
            return at[0] >= 0 && at[0] <= 1 && at[1] >= 0 && at[1] <= 1;
        }

        void send(const float* at, bool click)
        {
            const HWND wnd = *kWindow;
            const ULONGLONG now = GetTickCount64();
            const LONG next = at ? LONG(0x80000000u | DWORD(at[0] * 32767.0f) << 16 |
                                        DWORD(at[1] * 65535.0f)) : 0;
            const bool moved = next != g_point;
            g_point = next;
            // Either makes the game ask for the cursor, by its raw mouse
            // setting. Repeated, as a new menu starts without one.
            static ULONGLONG sent = 0;
            if (at && wnd && (moved || now - sent > 100))
            {
                sent = now;
                PostMessageW(wnd, *kRawInput ? WM_INPUT : WM_MOUSEMOVE, 0, 0);
            }
            // Let go even when the hand has left the screen meanwhile.
            const bool down = at && click;
            if (wnd && down != g_clicked)
            {
                g_clicked = down;
                PostMessageW(wnd, down ? WM_LBUTTONDOWN : WM_LBUTTONUP, down ? MK_LBUTTON : 0, 0);
            }
        }
    }

    bool pointer_active() { return (DWORD)g_point >> 31 != 0; }

    // The bar on the pad's or the keyboard's choice is no use to a hand that
    // points at another. The game shows it as long as there is a pad.
    void pointer_focus(bool pad)
    {
        static bool was = false;
        const bool on = pointer_active();
        if (on && !was)
            *kKeyFocus = 0;
        was = on;
        *kPadFocus = pad && !on;
    }

    int pointer_frame(const ReduxView& v, const MenuScreen* s, float from[3], float to[3])
    {
        const Buttons in = pad_buttons();
        const int gun = config().left_handed ? 0 : 1;
        // A trigger still held from the game is not a click.
        static bool armed = false, resting = false;
        const bool press = in.trigger[gun] > 0.6f || in.primary[gun];
        float at[2] = { 0.5f, 0.5f };
        const bool here = s && in_menu() && !settings_open();
        const bool hit = here && in.active && aim(v, *s, at);
        if (!here)
            armed = resting = false;
        else if (!press)
            armed = true;

        // The pad has the choice once it is used, until the hand moves on.
        static float rest[2]{};
        bool pad = false;
        for (int h = 0; h < 2; ++h)
            pad = pad || fabsf(in.stick[h][0]) > 0.5f || fabsf(in.stick[h][1]) > 0.5f;
        if (pad)
        {
            resting = true;
            rest[0] = at[0];
            rest[1] = at[1];
        }
        else if (resting && hit && fabsf(at[0] - rest[0]) + fabsf(at[1] - rest[1]) > 0.04f)
            resting = false;

        // So has the real mouse while it is moved.
        POINT m{};
        const ULONGLONG now = GetTickCount64();
        if (GetCursorPos(&m) && (m.x != g_mouse.x || m.y != g_mouse.y))
        {
            g_mouse = m;
            g_mouse_moved = now;
        }
        const bool on = hit && !resting && now - g_mouse_moved > 1000;
        send(on ? at : nullptr, armed && press);
        if (!hit)
            return 0;
        for (int j = 0; j < 3; ++j)
        {
            from[j] = v.point[gun][3][j];
            to[j] = s->c[j] + s->x[j] * (at[0] * 2 - 1) + s->y[j] * (1 - at[1] * 2);
        }
        return on ? 2 : 1;
    }

    bool pointer_install()
    {
        unsigned char was[6] = { 0x88, 0x05 };      // mov [kPadFocus], al
        const int32_t rel = int32_t((uintptr_t)kPadFocus - (kSetPadFocus + 6));
        memcpy(was + 2, &rel, 4);
        const unsigned char now[] = { 0x66, 0x0F, 0x1F, 0x44, 0x00, 0x00 };
        return patch_bytes(kSetPadFocus, was, now, sizeof(now)) &&
               patch_pointer((uintptr_t)kCursorImport, (void*)cursor_pos);
    }
}
