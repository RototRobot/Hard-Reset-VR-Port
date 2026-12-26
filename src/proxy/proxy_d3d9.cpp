#include "proxy_d3d9.h"
#include "proxy_device.h"

#include "../vr/vr_session.h"

#include "../common/log.h"

namespace hrvr
{
    namespace
    {
        const char* devtype_name(D3DDEVTYPE t)
        {
            switch (t)
            {
            case D3DDEVTYPE_HAL:     return "HAL";
            case D3DDEVTYPE_REF:     return "REF";
            case D3DDEVTYPE_SW:      return "SW";
            case D3DDEVTYPE_NULLREF: return "NULLREF";
            default:                 return "?";
            }
        }
    }

    HRESULT ProxyD3D9::QueryInterface(REFIID riid, void** ppvObj)
    {
        if (!ppvObj)
            return E_POINTER;
        if (riid == IID_IUnknown || riid == IID_IDirect3D9)
        {
            AddRef();
            *ppvObj = this;
            return S_OK;
        }
        // IDirect3D9Ex would let the caller create a device we never see.
        HRESULT hr = _d3d9->QueryInterface(riid, ppvObj);
        if (SUCCEEDED(hr))
        {
            ((IUnknown*)*ppvObj)->Release();
            *ppvObj = nullptr;
            return E_NOINTERFACE;
        }
        return hr;
    }

    HRESULT ProxyD3D9::CreateDevice(UINT Adapter, D3DDEVTYPE DeviceType,
                                    HWND hFocusWindow, DWORD BehaviorFlags,
                                    D3DPRESENT_PARAMETERS* pp,
                                    IDirect3DDevice9** out)
    {
        if (pp)
        {
            log("CreateDevice: adapter=%u type=%s hwnd=0x%p flags=0x%08lX",
                Adapter, devtype_name(DeviceType), (void*)hFocusWindow,
                BehaviorFlags);
            log("  backbuffer %ux%u fmt=%d count=%u windowed=%d refresh=%u "
                "interval=0x%X", pp->BackBufferWidth, pp->BackBufferHeight,
                (int)pp->BackBufferFormat, pp->BackBufferCount, pp->Windowed,
                pp->FullScreen_RefreshRateInHz, pp->PresentationInterval);
            log("  depth fmt=%d autodepth=%d swapeffect=%d multisample=%d "
                "quality=%lu flags=0x%lX", (int)pp->AutoDepthStencilFormat,
                pp->EnableAutoDepthStencil, (int)pp->SwapEffect,
                (int)pp->MultiSampleType, pp->MultiSampleQuality, pp->Flags);
        }
        if (vr_active())
        {
            vr_present_params(pp);
            // Without it DXVK's queue lock does nothing.
            BehaviorFlags |= D3DCREATE_MULTITHREADED;
        }
        IDirect3DDevice9* real = nullptr;
        const HRESULT hr = _d3d9->CreateDevice(Adapter, DeviceType,
            hFocusWindow, BehaviorFlags, pp, &real);
        if (FAILED(hr) || !real)
        {
            log("CreateDevice: FAILED hr=0x%08lX", hr);
            if (out)
                *out = nullptr;
            return hr;
        }
        vr_device_created(real);
        AddRef();   // the device holds its parent
        *out = new ProxyDevice(real, this);
        log("CreateDevice: ok, wrapped");
        return hr;
    }
}
