// IDirect3DDevice9 wrapper: forwards everything, and records one frame's
// calls when asked (frame_capture.h).

#include "proxy_device.h"
#include "proxy_swapchain.h"

#include "../vr/stereo.h"
#include "../vr/vr_session.h"
#include "../re/frame_capture.h"
#include "../common/log.h"

#include <cstdio>
#include <intrin.h>

#define WHERE capture_where(_ReturnAddress())

namespace hrvr
{
    namespace
    {
        const char* format_name(D3DFORMAT f, char (&t)[16])
        {
            const DWORD v = (DWORD)f;
            switch (f)
            {
            case D3DFMT_A8R8G8B8: return "A8R8G8B8";
            case D3DFMT_X8R8G8B8: return "X8R8G8B8";
            case D3DFMT_A16B16G16R16F: return "A16B16G16R16F";
            case D3DFMT_A2R10G10B10: return "A2R10G10B10";
            case D3DFMT_A2B10G10R10: return "A2B10G10R10";
            case D3DFMT_R32F: return "R32F";
            case D3DFMT_G16R16F: return "G16R16F";
            case D3DFMT_D24S8: return "D24S8";
            case D3DFMT_D16: return "D16";
            default: break;
            }
            if (v > 0xFFFF)
                sprintf_s(t, "'%c%c%c%c'", (char)v, (char)(v >> 8),
                          (char)(v >> 16), (char)(v >> 24));
            else
                sprintf_s(t, "%lu", v);
            return t;
        }

        void surface_line(const char* what, DWORD index, IDirect3DSurface9* s,
                          const char* where)
        {
            D3DSURFACE_DESC d{};
            char t[16];
            if (s && SUCCEEDED(s->GetDesc(&d)))
            {
                // The texture behind the surface, to match SetTexture lines.
                IDirect3DTexture9* tex = nullptr;
                s->GetContainer(IID_IDirect3DTexture9, (void**)&tex);
                capture_line("%s %lu = %p tex %p %ux%u %s ms%d  [%s]", what,
                             index, (void*)s, (void*)tex, d.Width, d.Height,
                             format_name(d.Format, t), (int)d.MultiSampleType,
                             where);
                if (tex)
                    tex->Release();
            }
            else
                capture_line("%s %lu = %p  [%s]", what, index, (void*)s, where);
        }

        void constants(const char* stage, UINT start, const float* v, UINT n,
                       const char* where)
        {
            capture_line("%s c%u..c%u  [%s]", stage, start, start + n - 1, where);
            for (UINT i = 0; v && i < n && i < 32; ++i)
                capture_line("    c%-3u %14.7g %14.7g %14.7g %14.7g", start + i,
                             v[i * 4], v[i * 4 + 1], v[i * 4 + 2], v[i * 4 + 3]);
        }

        void log_present_params(const char* what, const D3DPRESENT_PARAMETERS* p)
        {
            if (p)
                log("%s: %ux%u fmt=%d windowed=%d interval=0x%X", what,
                    p->BackBufferWidth, p->BackBufferHeight,
                    (int)p->BackBufferFormat, p->Windowed,
                    p->PresentationInterval);
        }
    }

    ProxyDevice::ProxyDevice(IDirect3DDevice9* device, IDirect3D9* parent)
        : _device(device), _parent(parent), _ref(1) {}

    ProxyDevice::~ProxyDevice()
    {
        stereo_release();
        vr_device_closing(_device);
        _device->Release();
        _parent->Release();
    }

    HRESULT ProxyDevice::QueryInterface(REFIID riid, void** ppvObj)
    {
        if (!ppvObj)
            return E_POINTER;
        if (riid == IID_IUnknown || riid == IID_IDirect3DDevice9)
        {
            AddRef();
            *ppvObj = this;
            return S_OK;
        }
        *ppvObj = nullptr;      // an Ex device would bypass the proxy
        return E_NOINTERFACE;
    }

    ULONG ProxyDevice::AddRef() { return (ULONG)InterlockedIncrement(&_ref); }

    ULONG ProxyDevice::Release()
    {
        const LONG n = InterlockedDecrement(&_ref);
        if (n == 0)
            delete this;
        return (ULONG)n;
    }

    HRESULT ProxyDevice::GetDirect3D(IDirect3D9** out)
    {
        if (!out)
            return D3DERR_INVALIDCALL;
        _parent->AddRef();
        *out = _parent;
        return D3D_OK;
    }

    HRESULT ProxyDevice::Present(CONST RECT* src, CONST RECT* dst, HWND wnd,
                                 CONST RGNDATA* dirty)
    {
        if (capture_on())
            capture_line("Present (device)  [%s]", WHERE);
        static bool said = false;
        if (!said)
        {
            said = true;
            log("present: first frame through IDirect3DDevice9::Present from "
                "%s, thread %lu", WHERE, GetCurrentThreadId());
            log_install_crash_handler();
        }
        if (vr_active())
        {
            stereo_present(this, wnd);
            src = dst = nullptr;    // all of the picture, whatever the window
        }
        const HRESULT hr = _device->Present(src, dst, wnd, dirty);
        capture_frame_end();
        if (capture_frame_number() % 1000 == 0)
            log("frame %u", capture_frame_number());
        return hr;
    }

    HRESULT ProxyDevice::Reset(D3DPRESENT_PARAMETERS* pp)
    {
        log_present_params("Reset", pp);
        stereo_release();
        vr_present_params(pp);
        const HRESULT hr = _device->Reset(pp);
        log("Reset: hr=0x%08lX", hr);
        return hr;
    }

    HRESULT ProxyDevice::GetSwapChain(UINT i, IDirect3DSwapChain9** out)
    {
        if (!out)
            return D3DERR_INVALIDCALL;
        IDirect3DSwapChain9* real = nullptr;
        const HRESULT hr = _device->GetSwapChain(i, &real);
        *out = SUCCEEDED(hr) && real ? new ProxySwapChain(real, this) : nullptr;
        return hr;
    }

    HRESULT ProxyDevice::CreateAdditionalSwapChain(D3DPRESENT_PARAMETERS* pp,
                                                   IDirect3DSwapChain9** out)
    {
        if (!out)
            return D3DERR_INVALIDCALL;
        log_present_params("CreateAdditionalSwapChain", pp);
        IDirect3DSwapChain9* real = nullptr;
        const HRESULT hr = _device->CreateAdditionalSwapChain(pp, &real);
        *out = SUCCEEDED(hr) && real ? new ProxySwapChain(real, this) : nullptr;
        return hr;
    }

    HRESULT ProxyDevice::CreateVertexShader(CONST DWORD* code,
                                            IDirect3DVertexShader9** out)
    {
        const HRESULT hr = _device->CreateVertexShader(code, out);
        if (SUCCEEDED(hr) && out)
            capture_shader_created(false, *out, code);
        return hr;
    }

    HRESULT ProxyDevice::CreatePixelShader(CONST DWORD* code,
                                           IDirect3DPixelShader9** out)
    {
        const HRESULT hr = _device->CreatePixelShader(code, out);
        if (SUCCEEDED(hr) && out)
            capture_shader_created(true, *out, code);
        return hr;
    }

    HRESULT ProxyDevice::SetVertexShader(IDirect3DVertexShader9* s)
    {
        if (capture_on())
            capture_line("VS %u  [%s]", capture_shader_set(false, s), WHERE);
        return _device->SetVertexShader(s);
    }

    HRESULT ProxyDevice::SetPixelShader(IDirect3DPixelShader9* s)
    {
        if (capture_on())
            capture_line("PS %u  [%s]", capture_shader_set(true, s), WHERE);
        return _device->SetPixelShader(s);
    }

    HRESULT ProxyDevice::SetVertexShaderConstantF(UINT r, CONST float* v, UINT n)
    {
        if (capture_on())
            constants("VSC", r, v, n, WHERE);
        float room[256 * 4];
        if (v && n <= 256)
            stereo_vs_constants(&v, r, n, room);
        return _device->SetVertexShaderConstantF(r, v, n);
    }

    HRESULT ProxyDevice::SetPixelShaderConstantF(UINT r, CONST float* v, UINT n)
    {
        float room[256 * 4];
        if (v && n <= 256)
            stereo_ps_constants(&v, r, n, room, _ReturnAddress());
        if (capture_on())
            constants("PSC", r, v, n, WHERE);
        return _device->SetPixelShaderConstantF(r, v, n);
    }

    HRESULT ProxyDevice::SetScissorRect(CONST RECT* rect)
    {
        if (!rect)
            return _device->SetScissorRect(rect);
        RECT r = *rect;
        stereo_scissor(&r);
        if (capture_on())
            capture_line("SCISSOR %ld,%ld..%ld,%ld -> %ld,%ld..%ld,%ld  [%s]",
                         rect->left, rect->top, rect->right, rect->bottom,
                         r.left, r.top, r.right, r.bottom, WHERE);
        return _device->SetScissorRect(&r);
    }

    HRESULT ProxyDevice::SetTexture(DWORD stage, IDirect3DBaseTexture9* t)
    {
        if (capture_on())
        {
            D3DSURFACE_DESC d{};
            char f[16];
            if (t && t->GetType() == D3DRTYPE_TEXTURE &&
                SUCCEEDED(static_cast<IDirect3DTexture9*>(t)->GetLevelDesc(0, &d)))
                capture_line("TEX %lu = %p %ux%u %s%s", stage, (void*)t, d.Width,
                             d.Height, format_name(d.Format, f),
                             (d.Usage & (D3DUSAGE_RENDERTARGET |
                                         D3DUSAGE_DEPTHSTENCIL)) ? " TARGET" : "");
            else
                capture_line("TEX %lu = %p", stage, (void*)t);
        }
        return _device->SetTexture(stage, t);
    }

    HRESULT ProxyDevice::SetRenderTarget(DWORD i, IDirect3DSurface9* s)
    {
        if (capture_on())
            surface_line("RT", i, s, WHERE);
        return _device->SetRenderTarget(i, s);
    }

    HRESULT ProxyDevice::SetDepthStencilSurface(IDirect3DSurface9* s)
    {
        if (capture_on())
            surface_line("DS", 0, s, WHERE);
        return _device->SetDepthStencilSurface(s);
    }

    HRESULT ProxyDevice::SetViewport(CONST D3DVIEWPORT9* v)
    {
        if (capture_on() && v)
            capture_line("VP %lu,%lu %lux%lu z %g..%g  [%s]", v->X, v->Y,
                         v->Width, v->Height, v->MinZ, v->MaxZ, WHERE);
        return _device->SetViewport(v);
    }

    HRESULT ProxyDevice::Clear(DWORD n, CONST D3DRECT* r, DWORD flags,
                               D3DCOLOR c, float z, DWORD stencil)
    {
        if (capture_on())
            capture_line("CLEAR flags %lX colour %08lX z %g  [%s]", flags, c, z,
                         WHERE);
        stereo_clear(_ReturnAddress());
        return _device->Clear(n, r, flags, c, z, stencil);
    }

    HRESULT ProxyDevice::BeginScene()
    {
        if (capture_on())
            capture_line("BeginScene  [%s] thread %lu", WHERE,
                         GetCurrentThreadId());
        return _device->BeginScene();
    }

    HRESULT ProxyDevice::EndScene()
    {
        if (capture_on())
            capture_line("EndScene  [%s]", WHERE);
        return _device->EndScene();
    }

    HRESULT ProxyDevice::DrawPrimitive(D3DPRIMITIVETYPE t, UINT start, UINT n)
    {
        if (capture_on())
            capture_line("DRAW type %d prims %u  [%s]", (int)t, n, WHERE);
        if (stereo_draw(_device, t, start, n))
            return D3D_OK;
        const bool text = stereo_near_text(_device, n);
        const HRESULT hr = _device->DrawPrimitive(t, start, n);
        if (text)
            stereo_near_text_done(_device);
        return hr;
    }

    HRESULT ProxyDevice::DrawIndexedPrimitive(D3DPRIMITIVETYPE t, INT base,
        UINT min_index, UINT verts, UINT start, UINT n)
    {
        if (capture_on())
            capture_line("DRAWI type %d verts %u prims %u  [%s]", (int)t, verts,
                         n, WHERE);
        stereo_mesh(_device);
        const bool dial = stereo_dial(_device, verts, n);
        const HRESULT hr = _device->DrawIndexedPrimitive(t, base, min_index, verts, start, n);
        if (dial)
            stereo_dial_done(_device);
        return hr;
    }

    HRESULT ProxyDevice::DrawPrimitiveUP(D3DPRIMITIVETYPE t, UINT n,
                                         CONST void* data, UINT stride)
    {
        if (capture_on())
            capture_line("DRAWUP type %d prims %u stride %u  [%s]", (int)t, n,
                         stride, WHERE);
        return _device->DrawPrimitiveUP(t, n, data, stride);
    }

    HRESULT ProxyDevice::DrawIndexedPrimitiveUP(D3DPRIMITIVETYPE t,
        UINT min_index, UINT verts, UINT n, CONST void* idx, D3DFORMAT f,
        CONST void* data, UINT stride)
    {
        if (capture_on())
            capture_line("DRAWIUP type %d prims %u stride %u  [%s]", (int)t, n,
                         stride, WHERE);
        return _device->DrawIndexedPrimitiveUP(t, min_index, verts, n, idx, f,
                                               data, stride);
    }

    HRESULT ProxyDevice::StretchRect(IDirect3DSurface9* src, CONST RECT* sr,
        IDirect3DSurface9* dst, CONST RECT* dr, D3DTEXTUREFILTERTYPE f)
    {
        if (capture_on())
        {
            surface_line("STRETCH from", 0, src, WHERE);
            surface_line("STRETCH to", 0, dst, WHERE);
        }
        return _device->StretchRect(src, sr, dst, dr, f);
    }
}
