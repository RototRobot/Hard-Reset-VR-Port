// hrvr_buttons.exe --buttons PID: see src/vr/menu_buttons.h.

#include <windows.h>
#include <cstdlib>
#include <cwchar>

int read_buttons(const wchar_t* dir, const wchar_t* pid);

int WINAPI wWinMain(HINSTANCE, HINSTANCE, PWSTR, int)
{
    if (__argc != 3 || wcscmp(__wargv[1], L"--buttons") != 0)
        return 1;
    wchar_t dir[MAX_PATH]{};
    GetModuleFileNameW(nullptr, dir, MAX_PATH);
    if (wchar_t* const end = wcsrchr(dir, L'\\'))
        end[1] = 0;
    return read_buttons(dir, __wargv[2]);
}
