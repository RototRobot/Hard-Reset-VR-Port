// XINPUT9_1_0.dll for Hard Reset Redux (64-bit).
//
// The game loads this library by name, which searches its own folder first,
// so this file beside hr.x64.exe is the whole injection story. Calls go on to
// Windows' own copy.

#include "redux.h"
#include "../vr/gamepad.h"

#include "../common/config.h"
#include "../common/log.h"

#include <windows.h>

namespace
{
    FARPROC real(const char* name)
    {
        static HMODULE dll = nullptr;
        if (!dll)
        {
            wchar_t path[MAX_PATH]{};
            GetSystemDirectoryW(path, MAX_PATH);
            wcscat_s(path, L"\\XINPUT9_1_0.dll");
            dll = LoadLibraryW(path);
        }
        return dll ? GetProcAddress(dll, name) : nullptr;
    }
}

extern "C"
{
    DWORD WINAPI XInputGetState(DWORD user, void* state)
    {
        static auto fn = (DWORD(WINAPI*)(DWORD, void*))real("XInputGetState");
        if (!user && hrvr::session_active())
            hrvr::gamepad_start((hrvr::GamepadGet)fn);
        const DWORD r = fn ? fn(user, state) : ERROR_DEVICE_NOT_CONNECTED;
        return user ? r : hrvr::pad_state(state, r);
    }

    DWORD WINAPI XInputSetState(DWORD user, void* vibration)
    {
        static auto fn = (DWORD(WINAPI*)(DWORD, void*))real("XInputSetState");
        if (!user)
            hrvr::pad_rumble(vibration);
        return fn ? fn(user, vibration) : ERROR_DEVICE_NOT_CONNECTED;
    }

    DWORD WINAPI XInputGetCapabilities(DWORD user, DWORD flags, void* caps)
    {
        static auto fn = (DWORD(WINAPI*)(DWORD, DWORD, void*))real("XInputGetCapabilities");
        return fn ? fn(user, flags, caps) : ERROR_DEVICE_NOT_CONNECTED;
    }

    DWORD WINAPI XInputGetDSoundAudioDeviceGuids(DWORD user, GUID* out, GUID* in)
    {
        static auto fn = (DWORD(WINAPI*)(DWORD, GUID*, GUID*))real("XInputGetDSoundAudioDeviceGuids");
        return fn ? fn(user, out, in) : ERROR_DEVICE_NOT_CONNECTED;
    }
}

BOOL WINAPI DllMain(HINSTANCE module, DWORD reason, void*)
{
    if (reason == DLL_PROCESS_ATTACH)
    {
        DisableThreadLibraryCalls(module);
        // hrvr_get_body.exe only wants the game's main menu.
        if (GetEnvironmentVariableW(L"HRVR_OFF", nullptr, 0))
            return TRUE;
        hrvr::load_config();
        hrvr::log_open();
        // Without a headset the game stays as it is but for these calls.
        if (hrvr::config().vr_enabled && hrvr::patch_possible())
            hrvr::log("redux: %s", hrvr::camera_install() && hrvr::hands_install() &&
                                           hrvr::frame_install() && hrvr::pointer_install() &&
                                           hrvr::dial_install()
                                       ? "ready" : "not all of the game could be changed");
    }
    return TRUE;
}
