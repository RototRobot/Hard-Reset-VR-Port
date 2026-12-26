// hrvr_launcher.exe --buttons PID: reads the controllers' menu buttons from
// SteamVR for the game with that process id, and ends with it. See
// src/vr/menu_buttons.h.

#include "../common/button_share.h"

#include <windows.h>
#include <openvr.h>

#include <cstdarg>
#include <cstdio>
#include <cstdlib>
#include <share.h>

namespace
{
    FILE* g_out = nullptr;

    void say(const char* fmt, ...)
    {
        if (!g_out)
            return;
        va_list args;
        va_start(args, fmt);
        vfprintf(g_out, fmt, args);
        va_end(args);
        fputc('\n', g_out);
        fflush(g_out);
    }

    typedef uint32_t(__cdecl* Init)(vr::EVRInitError*, vr::EVRApplicationType,
                                    const char*);
    typedef void(__cdecl* Shutdown)();
    typedef void*(__cdecl* Interface)(const char*, vr::EVRInitError*);

    void read(const wchar_t* dir, HANDLE game, hrvr::ButtonShare* share)
    {
        wchar_t path[MAX_PATH];
        swprintf_s(path, L"%sopenvr_api.dll", dir);
        const HMODULE dll = LoadLibraryW(path);
        const Init init = dll ? (Init)GetProcAddress(dll, "VR_InitInternal2") : nullptr;
        const Shutdown shutdown =
            dll ? (Shutdown)GetProcAddress(dll, "VR_ShutdownInternal") : nullptr;
        const Interface get =
            dll ? (Interface)GetProcAddress(dll, "VR_GetGenericInterface") : nullptr;
        if (!init || !shutdown || !get)
        {
            say("openvr_api.dll is missing or not usable");
            return;
        }
        vr::EVRInitError e = vr::VRInitError_None;
        // An overlay runs beside the game and never starts SteamVR's scene.
        init(&e, vr::VRApplication_Overlay, nullptr);
        if (e != vr::VRInitError_None)
        {
            say("SteamVR said no, error %d", (int)e);
            return;
        }
        auto* const system = (vr::IVRSystem*)get(vr::IVRSystem_Version, &e);
        auto* const input = (vr::IVRInput*)get(vr::IVRInput_Version, &e);
        swprintf_s(path, L"%shrvr_buttons.json", dir);
        char manifest[MAX_PATH * 3] = "";
        WideCharToMultiByte(CP_UTF8, 0, path, -1, manifest, sizeof(manifest),
                            nullptr, nullptr);
        vr::VRActiveActionSet_t set{};
        vr::VRActionHandle_t action[2]{};
        int r = -1;
        if (system && input)
            r = input->SetActionManifestPath(manifest);
        if (r == vr::VRInputError_None)
            r = input->GetActionSetHandle("/actions/buttons", &set.ulActionSet);
        if (r == vr::VRInputError_None)
            r = input->GetActionHandle("/actions/buttons/in/menu_left", &action[0]);
        if (r == vr::VRInputError_None)
            r = input->GetActionHandle("/actions/buttons/in/menu_right", &action[1]);
        say("actions from %s: %d (0 is good)", manifest, r);
        bool quit = r != vr::VRInputError_None;
        bool active[2] = {}, was[2] = {};
        while (!quit && WaitForSingleObject(game, 8) == WAIT_TIMEOUT)
        {
            vr::VREvent_t event;
            while (system->PollNextEvent(&event, sizeof(event)))
                if (event.eventType == vr::VREvent_Quit)
                {
                    system->AcknowledgeQuit_Exiting();
                    quit = true;
                }
            input->UpdateActionState(&set, sizeof(set), 1);
            long down = 0;
            for (int h = 0; h < 2; ++h)
            {
                vr::InputDigitalActionData_t d{};
                input->GetDigitalActionData(action[h], &d, sizeof(d),
                                            vr::k_ulInvalidInputValueHandle);
                if (d.bActive != active[h])
                    say("%s menu button %s", h ? "right" : "left",
                        d.bActive ? "bound" : "not bound");
                active[h] = d.bActive;
                if (d.bActive && d.bState)
                {
                    down |= 1 << h;
                    if (!was[h])
                        say("%s menu button works", h ? "right" : "left");
                    was[h] = true;
                }
            }
            share->down = down;
            share->beat = (long)GetTickCount();
        }
        share->down = 0;
        shutdown();
        say("done");
    }
}

int read_buttons(const wchar_t* dir, const wchar_t* pid)
{
    wchar_t text[MAX_PATH];
    swprintf_s(text, L"%shrvr_buttons.log", dir);
    g_out = _wfsopen(text, L"w", _SH_DENYWR);
    // Or SteamVR takes this for the game and gives it the game's bindings.
    SetEnvironmentVariableW(L"SteamAppId", nullptr);
    SetEnvironmentVariableW(L"SteamGameId", nullptr);
    const DWORD id = wcstoul(pid, nullptr, 10);
    const HANDLE game = OpenProcess(SYNCHRONIZE, FALSE, id);
    swprintf_s(text, L"%s%lu", hrvr::kButtonShare, id);
    const HANDLE map = OpenFileMappingW(FILE_MAP_ALL_ACCESS, FALSE, text);
    auto* const share = map ? (hrvr::ButtonShare*)MapViewOfFile(
        map, FILE_MAP_ALL_ACCESS, 0, 0, sizeof(hrvr::ButtonShare)) : nullptr;
    if (game && share)
        read(dir, game, share);
    else
        say("no game with process id %lu", id);
    if (g_out)
        fclose(g_out);
    return 0;
}
