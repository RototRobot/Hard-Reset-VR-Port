#include "proxy_swapchain.h"
#include "../re/frame_capture.h"
#include "../common/log.h"
#include <intrin.h>

namespace hrvr
{
    ProxySwapChain::ProxySwapChain(IDirect3DSwapChain9* chain,
                                   IDirect3DDevice9* device)
        : _chain(chain), _device(device), _ref(1) {}

    ProxySwapChain::~ProxySwapChain() { _chain->Release(); }

    HRESULT ProxySwapChain::QueryInterface(REFIID riid, void** ppvObj)
    {
        if (!ppvObj)
            return E_POINTER;
        if (riid == IID_IUnknown || riid == IID_IDirect3DSwapChain9)
        {
            AddRef();
            *ppvObj = this;
            return S_OK;
        }
        *ppvObj = nullptr;
        return E_NOINTERFACE;
    }

    ULONG ProxySwapChain::AddRef() { return (ULONG)InterlockedIncrement(&_ref); }

    ULONG ProxySwapChain::Release()
    {
        const LONG n = InterlockedDecrement(&_ref);
        if (n == 0)
            delete this;
        return (ULONG)n;
    }

    HRESULT ProxySwapChain::GetDevice(IDirect3DDevice9** ppDevice)
    {
        if (!ppDevice)
            return D3DERR_INVALIDCALL;
        _device->AddRef();
        *ppDevice = _device;
        return D3D_OK;
    }

    HRESULT ProxySwapChain::Present(CONST RECT* src, CONST RECT* dst, HWND wnd,
                                    CONST RGNDATA* dirty, DWORD flags)
    {
        if (capture_on())
            capture_line("Present (swapchain)  [%s]",
                         capture_where(_ReturnAddress()));
        static bool said = false;
        if (!said)
        {
            said = true;
            log("present: first frame through IDirect3DSwapChain9::Present, "
                "thread %lu", GetCurrentThreadId());
            log_install_crash_handler();
        }
        const HRESULT hr = _chain->Present(src, dst, wnd, dirty, flags);
        capture_frame_end();
        return hr;
    }
}
