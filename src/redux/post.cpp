// What is done to both finished eyes, as in the mod for the first Hard Reset
// (src/vr/stereo.cpp): speed blur at the edges, sharpening, comfort vignette.

#include "redux.h"
#include "../vr/gamepad.h"

#include "../common/config.h"
#include "../common/log.h"

#include <d3d11.h>
#include <windows.h>
#include <cmath>

#include "shaders/post_vs.h"
#include "shaders/post_blur_ps.h"
#include "shaders/post_last_ps.h"

namespace hrvr
{
    namespace
    {
        const float kBlurReach = 70.0f;

        ID3D11Texture2D* g_copy = nullptr;      // of the eye being done
        ID3D11ShaderResourceView* g_view = nullptr;
        ID3D11VertexShader* g_vs = nullptr;
        ID3D11PixelShader *g_blur = nullptr, *g_last = nullptr;
        ID3D11Buffer* g_consts = nullptr;
        ID3D11SamplerState* g_sampler = nullptr;
        ID3D11RasterizerState* g_raster = nullptr;
        D3D11_TEXTURE2D_DESC g_desc{};
        bool g_failed = false;

        struct Constants { float texel[4], lens[4], ring[4]; };

        // How dark the comfort vignette is now, 0..1: quick to come, slower
        // to go.
        float vignette()
        {
            static float amount = 0;
            static DWORD last = 0;
            const DWORD now = GetTickCount();
            const float dt = fminf((now - last) * 0.001f, 0.1f);
            last = now;
            const int on = config().vignette;
            bool wanted = settings_vignette();
            if (on && !settings_open() && camera_playing())
            {
                const Buttons in = pad_buttons();
                const float* walk = in.stick[config().swap_sticks ? 1 : 0];
                if ((on & 2) && in.active && walk[0] * walk[0] + walk[1] * walk[1] > 0.04f)
                    wanted = true;
                if ((on & 2) && gamepad_on() && gamepad_walk() > 0.25f)
                    wanted = true;
                if ((on & 1) && config().snap_turn > 0)
                {
                    // Over before it could fade in: dark at once.
                    const DWORD at = hands_snapped();
                    if (at && now - at < 150)
                        amount = 1;
                }
                else if ((on & 1) && fabsf(pad_turn()) > 0.15f)
                    wanted = true;
            }
            amount += wanted ? dt / 0.12f : -dt / 0.3f;
            amount = fmaxf(0.0f, fminf(1.0f, amount));
            return amount;
        }

        bool make(ID3D11Device* dev, ID3D11Texture2D* eye)
        {
            D3D11_TEXTURE2D_DESC d{};
            eye->GetDesc(&d);
            if (g_view && d.Width == g_desc.Width && d.Height == g_desc.Height &&
                d.Format == g_desc.Format)
                return true;
            if (g_view)
                g_view->Release();
            if (g_copy)
                g_copy->Release();
            g_view = nullptr;
            g_copy = nullptr;
            g_desc = d;
            d.BindFlags = D3D11_BIND_SHADER_RESOURCE;
            bool ok = SUCCEEDED(dev->CreateTexture2D(&d, nullptr, &g_copy)) &&
                      SUCCEEDED(dev->CreateShaderResourceView(g_copy, nullptr, &g_view));
            if (!g_raster)
            {
                D3D11_BUFFER_DESC b{};
                b.ByteWidth = sizeof(Constants);
                b.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
                D3D11_SAMPLER_DESC s{};
                s.Filter = D3D11_FILTER_MIN_MAG_LINEAR_MIP_POINT;
                s.AddressU = s.AddressV = s.AddressW = D3D11_TEXTURE_ADDRESS_CLAMP;
                D3D11_RASTERIZER_DESC r{};
                r.FillMode = D3D11_FILL_SOLID;
                r.CullMode = D3D11_CULL_NONE;
                r.DepthClipEnable = TRUE;
                ok = ok &&
                     SUCCEEDED(dev->CreateVertexShader(kPostVs, sizeof(kPostVs), nullptr, &g_vs)) &&
                     SUCCEEDED(dev->CreatePixelShader(kPostBlurPs, sizeof(kPostBlurPs), nullptr, &g_blur)) &&
                     SUCCEEDED(dev->CreatePixelShader(kPostLastPs, sizeof(kPostLastPs), nullptr, &g_last)) &&
                     SUCCEEDED(dev->CreateBuffer(&b, nullptr, &g_consts)) &&
                     SUCCEEDED(dev->CreateSamplerState(&s, &g_sampler)) &&
                     SUCCEEDED(dev->CreateRasterizerState(&r, &g_raster));
            }
            g_failed = !ok;
            if (!ok)
                log("post: no sharpening, vignette or edge blur, their pass failed");
            return ok;
        }
    }

    bool post_draw(ID3D11Device* dev, ID3D11DeviceContext* ctx, const ReduxView& v,
                   ID3D11Texture2D* const eye[2], ID3D11RenderTargetView* const target[2],
                   float blur)
    {
        const float dark = vignette(), sharp = config().sharpening;
        const bool last = dark > 0 || sharp > 0, first = blur > 1e-4f;
        if ((!first && !last) || g_failed || !make(dev, eye[0]))
            return false;
        const float w = float(g_desc.Width), h = float(g_desc.Height);
        const D3D11_VIEWPORT port = { 0, 0, w, h, 0, 1 };
        ctx->IASetInputLayout(nullptr);
        ctx->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLESTRIP);
        ctx->VSSetShader(g_vs, nullptr, 0);
        ctx->PSSetConstantBuffers(0, 1, &g_consts);
        ctx->PSSetSamplers(0, 1, &g_sampler);
        ctx->PSSetShaderResources(0, 1, &g_view);
        ctx->OMSetBlendState(nullptr, nullptr, ~0u);
        ctx->OMSetDepthStencilState(nullptr, 0);
        ctx->RSSetViewports(1, &port);
        ctx->RSSetState(g_raster);
        for (int i = first ? 0 : 2; i < (last ? 4 : 2); ++i)
        {
            const int e = i & 1;
            const float* const t = v.tan[e];
            // The clear circle, in tangents from straight ahead: of the blur,
            // with how far it smears at the edge, and of the dark.
            Constants c = { { 1 / w, 1 / h, sharp, 0 },
                            { t[1] - t[0], t[2] - t[3], t[0], t[3] },
                            { 0.35f, 1 / 0.6f, fminf(blur * kBlurReach *
                                  config().speed_blur_strength, 0.3f), 0 } };
            if (i >= 2)
            {
                c.ring[0] = 1.0f - 0.75f * config().vignette_strength;
                c.ring[1] = 1 / 0.3f;
                c.ring[2] = dark;
            }
            ctx->CopyResource(g_copy, eye[e]);
            ctx->UpdateSubresource(g_consts, 0, nullptr, &c, 0, 0);
            ctx->OMSetRenderTargets(1, &target[e], nullptr);
            ctx->PSSetShader(i < 2 ? g_blur : g_last, nullptr, 0);
            ctx->Draw(4, 0);
        }
        return true;
    }
}
