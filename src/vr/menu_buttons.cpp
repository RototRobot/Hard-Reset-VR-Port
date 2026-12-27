#include "menu_buttons.h"

#include "../common/button_share.h"
#include "../common/config.h"
#include "../common/log.h"

#include <windows.h>
#include <cstdio>

namespace hrvr
{
    namespace
    {
#ifdef HRVR_D3D11
        const wchar_t* const kHelper = L"hrvr_buttons.exe";
#else
        const wchar_t* const kHelper = L"hrvr_launcher.exe";
#endif
        ButtonShare* g_share = nullptr;
        volatile bool g_missing = false;

        void start(bool helper)
        {
            wchar_t name[64], line[MAX_PATH + 64];
            swprintf_s(name, L"%s%lu", kButtonShare, GetCurrentProcessId());
            // Both stay open until the game ends.
            const HANDLE map = CreateFileMappingW(INVALID_HANDLE_VALUE, nullptr,
                PAGE_READWRITE, 0, sizeof(ButtonShare), name);
            if (map)
                g_share = (ButtonShare*)MapViewOfFile(map, FILE_MAP_ALL_ACCESS,
                                                      0, 0, sizeof(ButtonShare));
            if (!g_share || !helper)
                return;
            wchar_t exe[MAX_PATH];
            swprintf_s(exe, L"%s%s", exe_dir(), kHelper);
            swprintf_s(line, L"\"%s\" --buttons %lu", exe, GetCurrentProcessId());
            STARTUPINFOW si{ sizeof(si) };
            PROCESS_INFORMATION pi{};
            if (!CreateProcessW(exe, line, nullptr, nullptr, FALSE, 0, nullptr,
                                exe_dir(), &si, &pi))
            {
                log("menu buttons: no helper (error %lu), use X", GetLastError());
                return;
            }
            log("menu buttons: helper started, pid %lu", pi.dwProcessId);
            CloseHandle(pi.hThread);
            CloseHandle(pi.hProcess);
        }
    }

    void menu_buttons_frame(bool needed, bool down[2])
    {
        static bool tried = false;
        static DWORD heard = 0;
        if (needed && !tried)
        {
            tried = true;
            heard = GetTickCount();
            start(!config().fake_headset);
        }
        // A helper that is gone must not leave a button held.
        const DWORD now = GetTickCount();
        if (!g_share || now - (DWORD)g_share->beat > 500)
        {
            g_missing = needed && now - heard > 5000;
            return;
        }
        heard = now;
        g_missing = false;
        const long d = g_share->down;
        for (int h = 0; h < 2; ++h)
            down[h] = down[h] || (d >> h & 1);
    }

    bool menu_buttons_missing() { return g_missing; }
}
