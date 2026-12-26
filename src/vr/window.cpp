#include "window.h"
#include "vr_session.h"

#include "../common/log.h"

#include <cstring>

namespace hrvr
{
    namespace
    {
        const uintptr_t kSettings = 0x0097BDA0;     // stdcall(from WM_SIZE)
        const uintptr_t kCalls[] = { 0x0097C233, 0x0097C298, 0x0097C378,
                                     0x0099EF63 };
        void** const kGetWindowInfo = (void**)0x00A4126C;
        void** const kGetCursorPos = (void**)0x00A412DC;
        BYTE* const kFullscreen = (BYTE*)0x00BC1BEC;
        // Two copies each of width and height.
        unsigned* const kSize[2][2] = {
            { (unsigned*)0x00BC1BB0, (unsigned*)0x00BC1BBC },
            { (unsigned*)0x00BC1BB4, (unsigned*)0x00BC1BC0 } };
        int* const kWinWidth = (int*)0x00DD0C78;    // r_win_width
        int* const kWinHeight = (int*)0x00DD0CD0;   // r_win_height
        const BYTE* const kCursorLocked = (const BYTE*)0x00DCD57C;
        const int* const kRawInput = (const int*)0x00DD4C28;
        HWND* const kWindow = (HWND*)0x00BAF8B4;

        bool g_fitted = false;

        // The controller's cursor: one 32-bit word, so any thread may read it.
        // Bit 31 = in use, then x and y in 1/32767 and 1/65535.
        volatile LONG g_point = 0;
        POINT g_mouse{};
        DWORD g_mouse_moved = 0;
        bool g_clicked = false;

        bool pointed(float at[2])
        {
            const DWORD p = (DWORD)g_point;
            at[0] = float((p >> 16) & 0x7FFF) / 32767.0f;
            at[1] = float(p & 0xFFFF) / 65535.0f;
            return (p >> 31) != 0;
        }

        // Reads the player's display settings; then we put the eye size in.
        void __stdcall settings(int resized)
        {
            // The window we size must not end up in the player's settings.
            static const int w0 = *kWinWidth, h0 = *kWinHeight;
            *kWinWidth = w0;
            *kWinHeight = h0;
            ((void(__stdcall*)(int))kSettings)(resized);
            unsigned size[2];
            vr_eye_size(&size[0], &size[1]);
            *kFullscreen = 0;
            for (int a = 0; a < 2; ++a)
                for (unsigned* p : kSize[a])
                    *p = size[a];
        }

        BOOL WINAPI window_info(HWND wnd, PWINDOWINFO info)
        {
            const BOOL ok = GetWindowInfo(wnd, info);
            if (ok && wnd == *kWindow)
            {
                unsigned w, h;
                vr_eye_size(&w, &h);
                info->rcClient.right = info->rcClient.left + (LONG)w;
                info->rcClient.bottom = info->rcClient.top + (LONG)h;
            }
            return ok;
        }

        // Unlocked, the game takes the distance from the client corner as
        // pixels of the picture. Locked, it compares with the window centre.
        BOOL WINAPI cursor_pos(LPPOINT p)
        {
            const BOOL ok = GetCursorPos(p);
            RECT c{};
            POINT o{};
            if (!ok || *kCursorLocked || !GetClientRect(*kWindow, &c) ||
                c.right <= 0 || c.bottom <= 0 || !ClientToScreen(*kWindow, &o))
                return ok;
            unsigned w, h;
            vr_eye_size(&w, &h);
            float at[2];
            if (pointed(at))
            {
                p->x = o.x + (LONG)(at[0] * (w - 1));
                p->y = o.y + (LONG)(at[1] * (h - 1));
                return ok;
            }
            p->x = o.x + MulDiv(p->x - o.x, (int)w, c.right);
            p->y = o.y + MulDiv(p->y - o.y, (int)h, c.bottom);
            return ok;
        }

        bool set_import(void** slot, const char* name, void* to)
        {
            if (*slot != (void*)GetProcAddress(GetModuleHandleW(L"user32.dll"), name))
                log("window: %s was already redirected", name);
            DWORD old = 0;
            if (!VirtualProtect(slot, 4, PAGE_READWRITE, &old))
                return false;
            *slot = to;
            VirtualProtect(slot, 4, old, &old);
            return true;
        }
    }

    bool window_install()
    {
        for (uintptr_t at : kCalls)
        {
            INT32 rel = 0;
            memcpy(&rel, (void*)(at + 1), 4);
            if (*(BYTE*)at != 0xE8 || at + 5 + rel != kSettings)
            {
                log("window: unexpected code at %08X, hook refused", (unsigned)at);
                return false;
            }
        }
        for (uintptr_t at : kCalls)
        {
            const INT32 rel = (INT32)((uintptr_t)&settings - (at + 5));
            DWORD old = 0;
            if (!VirtualProtect((void*)at, 5, PAGE_EXECUTE_READWRITE, &old))
                return false;
            memcpy((void*)(at + 1), &rel, 4);
            VirtualProtect((void*)at, 5, old, &old);
        }
        FlushInstructionCache(GetCurrentProcess(), nullptr, 0);
        set_import(kGetWindowInfo, "GetWindowInfo", (void*)&window_info);
        set_import(kGetCursorPos, "GetCursorPos", (void*)&cursor_pos);
        log("window: hooked");
        return true;
    }

    void window_point(const float* at, bool click)
    {
        POINT m{};
        const DWORD now = GetTickCount();
        if (GetCursorPos(&m) && (m.x != g_mouse.x || m.y != g_mouse.y))
        {
            g_mouse = m;
            g_mouse_moved = now;
        }
        const HWND wnd = *kWindow;
        if (!wnd || *kCursorLocked || now - g_mouse_moved < 1000)
            at = nullptr;
        LONG next = 0;
        if (at)
            next = (LONG)(0x80000000u | ((DWORD)(at[0] * 32767.0f) << 16) |
                          (DWORD)(at[1] * 65535.0f));
        const bool moved = next != g_point;
        g_point = next;
        // Either message makes the game ask for the cursor, depending on its
        // raw mouse setting. Repeated, as a new menu starts without one.
        static DWORD sent = 0;
        if (at && (moved || now - sent > 100))
        {
            sent = now;
            PostMessageW(wnd, *kRawInput ? WM_INPUT : WM_MOUSEMOVE, 0, 0);
        }
        // Let go even when the hand has left the screen meanwhile.
        const bool down = at && click;
        if (wnd && down != g_clicked)
        {
            g_clicked = down;
            PostMessageW(wnd, down ? WM_LBUTTONDOWN : WM_LBUTTONUP,
                         down ? MK_LBUTTON : 0, 0);
        }
    }

    bool window_cursor(float at[2])
    {
        if (*kCursorLocked)
            return false;
        if (pointed(at))
            return true;
        RECT c{};
        POINT p = g_mouse;
        if (GetTickCount() - g_mouse_moved > 3000 || !ScreenToClient(*kWindow, &p) ||
            !GetClientRect(*kWindow, &c) || c.right <= 0 || c.bottom <= 0)
            return false;
        at[0] = float(p.x) / float(c.right);
        at[1] = float(p.y) / float(c.bottom);
        return at[0] >= 0 && at[0] <= 1 && at[1] >= 0 && at[1] <= 1;
    }

    void window_refit() { g_fitted = false; }

    void window_fit(HWND wnd)
    {
        if (g_fitted || !wnd)
            return;
        g_fitted = true;
        unsigned w, h;
        vr_eye_size(&w, &h);
        MONITORINFO mi{ sizeof(mi) };
        if (!GetMonitorInfoW(MonitorFromWindow(wnd, MONITOR_DEFAULTTOPRIMARY), &mi))
            return;
        const RECT& a = mi.rcWork;
        float s = 0.85f * float(a.bottom - a.top) / float(h);
        const float sw = 0.85f * float(a.right - a.left) / float(w);
        if (sw < s)
            s = sw;
        RECT r{ 0, 0, LONG(w * s), LONG(h * s) };
        AdjustWindowRect(&r, (DWORD)GetWindowLongW(wnd, GWL_STYLE), FALSE);
        // The window belongs to the game's thread, which may be waiting for
        // this one, so do not wait for it.
        SetWindowPos(wnd, nullptr, a.left + 40, a.top + 20, r.right - r.left,
                     r.bottom - r.top, SWP_NOZORDER | SWP_NOACTIVATE |
                     SWP_ASYNCWINDOWPOS);
    }
}
