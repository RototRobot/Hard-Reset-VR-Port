// d3d9.dll proxy for Hard Reset.
//
// The game loads d3d9.dll by name, which searches its own folder first, so
// this file beside hardreset.exe is the whole injection story.

#include "backend.h"
#include "proxy_d3d9.h"

#include "../vr/stereo.h"
#include "../vr/vr_session.h"

#include "../common/config.h"
#include "../common/log.h"

#include <d3d9.h>
#include <windows.h>

using namespace hrvr;

namespace
{
    template <typename T>
    T backend_fn(const char* name)
    {
        return reinterpret_cast<T>(backend_proc(name));
    }
}

extern "C"
{
    IDirect3D9* WINAPI Direct3DCreate9(UINT SDKVersion)
    {
        typedef IDirect3D9*(WINAPI * fn)(UINT);
        // First: DXVK reads the runtime's Vulkan needs when it starts.
        vr_start();
        fn real = backend_fn<fn>("Direct3DCreate9");
        if (!real)
        {
            log("Direct3DCreate9: backend has no Direct3DCreate9");
            return nullptr;
        }
        IDirect3D9* d3d9 = real(SDKVersion);
        if (!d3d9)
        {
            log("Direct3DCreate9: backend returned null (SDKVersion=%u)",
                SDKVersion);
            return nullptr;
        }
        log("Direct3DCreate9: SDKVersion=%u, wrapped", SDKVersion);
        stereo_install();
        return new ProxyD3D9(d3d9);
    }

    // Not wrapped: an Ex device would bypass the proxy.
    HRESULT WINAPI Direct3DCreate9Ex(UINT SDKVersion, IDirect3D9Ex** ppD3D)
    {
        typedef HRESULT(WINAPI * fn)(UINT, IDirect3D9Ex**);
        fn real = backend_fn<fn>("Direct3DCreate9Ex");
        if (!real)
            return E_NOTIMPL;
        log("Direct3DCreate9Ex: passed through unwrapped");
        return real(SDKVersion, ppD3D);
    }

    int WINAPI D3DPERF_BeginEvent(D3DCOLOR col, LPCWSTR wszName)
    {
        typedef int(WINAPI * fn)(D3DCOLOR, LPCWSTR);
        fn real = backend_fn<fn>("D3DPERF_BeginEvent");
        return real ? real(col, wszName) : 0;
    }

    int WINAPI D3DPERF_EndEvent(void)
    {
        typedef int(WINAPI * fn)(void);
        fn real = backend_fn<fn>("D3DPERF_EndEvent");
        return real ? real() : 0;
    }

    void WINAPI D3DPERF_SetMarker(D3DCOLOR col, LPCWSTR wszName)
    {
        typedef void(WINAPI * fn)(D3DCOLOR, LPCWSTR);
        fn real = backend_fn<fn>("D3DPERF_SetMarker");
        if (real)
            real(col, wszName);
    }

    void WINAPI D3DPERF_SetRegion(D3DCOLOR col, LPCWSTR wszName)
    {
        typedef void(WINAPI * fn)(D3DCOLOR, LPCWSTR);
        fn real = backend_fn<fn>("D3DPERF_SetRegion");
        if (real)
            real(col, wszName);
    }

    BOOL WINAPI D3DPERF_QueryRepeatFrame(void)
    {
        typedef BOOL(WINAPI * fn)(void);
        fn real = backend_fn<fn>("D3DPERF_QueryRepeatFrame");
        return real ? real() : FALSE;
    }

    void WINAPI D3DPERF_SetOptions(DWORD dwOptions)
    {
        typedef void(WINAPI * fn)(DWORD);
        fn real = backend_fn<fn>("D3DPERF_SetOptions");
        if (real)
            real(dwOptions);
    }

    // Does nothing, as in Windows, but must exist. D3DX looks it up when it
    // makes a texture and remembers it once found. Without it, it goes through
    // a DLL load for every texture, which made levels load far slower.
    // D3DX passes one number and takes it off the stack itself.
    void __cdecl DebugSetMute(int) {}

    DWORD WINAPI D3DPERF_GetStatus(void)
    {
        typedef DWORD(WINAPI * fn)(void);
        fn real = backend_fn<fn>("D3DPERF_GetStatus");
        return real ? real() : 0;
    }
}

BOOL APIENTRY DllMain(HMODULE module, DWORD reason, LPVOID)
{
    switch (reason)
    {
    case DLL_PROCESS_ATTACH:
    {
        DisableThreadLibraryCalls(module);
        load_config();
        if (config().logging)
        {
            log_open();
            wchar_t exe[MAX_PATH]{};
            GetModuleFileNameW(nullptr, exe, MAX_PATH);
            log("host: %S", exe);
            log("config: backend=%S capture_frame=%d capture_key=%d",
                config().backend, config().capture_frame,
                config().capture_key);
        }
        break;
    }
    case DLL_PROCESS_DETACH:
        log("unloading");
        log_close();
        break;
    }
    return TRUE;
}
