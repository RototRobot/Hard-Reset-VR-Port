// The mod's own menu: a panel in front of the player, worked with a pointer
// from the hand. As in the mod for the first Hard Reset (src/vr), with the
// settings Redux has, and painted with Direct3D 11.

#include "redux.h"
#include "../vr/aim_target.h"
#include "../vr/bright_cross.h"
#include "../vr/gamepad.h"
#include "../vr/menu_buttons.h"
#include "../vr/two_hands.h"
#include "../vr/vr_backend.h"

#include "../common/config.h"
#include "../common/log.h"
#include "../common/version.h"

#include "imgui.h"

#include <d3d11.h>
#include <windows.h>
#include <cfloat>
#include <cmath>
#include <cstddef>
#include <cstdio>

#include "shaders/menu_ui_vs.h"
#include "shaders/menu_ui_ps.h"
#include "shaders/menu_panel_vs.h"
#include "shaders/menu_panel_ps.h"

namespace hrvr
{
    namespace
    {
        const int kSize = 1024;             // pixels, square
        const float kNear = 1.0f, kTarget = 5.0f;   // metres
        const float kLeft = 15.0f, kDown = 10.0f, kWidth = 38.0f;   // degrees
        const float kTargetWidth = 30.0f;
        const float kLabelLow = 0.74f;      // of the menu's half height

        volatile bool g_open = false;
        bool g_was_open = false;
        bool g_click_ready = false;         // the trigger was let go since opening
        int g_pointer = 1;                  // the hand that points: 0 left, 1 right
        unsigned g_placed = 0;              // the recentring it was placed after
        float g_centre[3], g_right[3], g_up[3];     // metres
        bool g_has_laser = false, g_hit = false;
        float g_laser[2][3];
        const char* g_tip = nullptr;
        bool g_preview = false;             // the vignette slider is held
        float g_distance = kNear, g_wide = kWidth;  // of the panel, for now
        bool g_alone = false;               // nothing else is to be seen

        struct Constants
        {
            float corner[4][4];
            Mat to_eye;
            float colour[4];
        };

        ID3D11Texture2D* g_picture = nullptr;
        ID3D11RenderTargetView* g_target = nullptr;
        ID3D11ShaderResourceView *g_view = nullptr, *g_font = nullptr;
        ID3D11VertexShader *g_ui_vs = nullptr, *g_panel_vs = nullptr;
        ID3D11PixelShader *g_ui_ps = nullptr, *g_panel_ps = nullptr;
        ID3D11InputLayout* g_layout = nullptr;
        ID3D11Buffer *g_consts = nullptr, *g_corners = nullptr, *g_indices = nullptr;
        UINT g_corner_room = 0, g_index_room = 0;
        ID3D11BlendState *g_blend = nullptr, *g_blend_done = nullptr;
        ID3D11RasterizerState* g_raster = nullptr;
        ID3D11DepthStencilState* g_no_depth = nullptr;
        ID3D11SamplerState* g_sampler = nullptr;

        // Before the head and a little to the left, facing it. It then stays.
        void place(const ReduxView& v, float left, float down, float distance, float wide)
        {
            g_distance = distance;
            g_wide = wide;
            const float scale = config().world_scale;
            float fx = -v.head[2][0], fz = -v.head[2][2];
            const float n = sqrtf(fx * fx + fz * fz);
            if (n < 0.01f)
                return;
            fx /= n;
            fz /= n;
            const float a = left * 0.0174533f, p = -down * 0.0174533f;
            const float gx = fx * cosf(a) + fz * sinf(a);
            const float gz = fz * cosf(a) - fx * sinf(a);
            const float d[3] = { gx * cosf(p), sinf(p), gz * cosf(p) };
            for (int j = 0; j < 3; ++j)
                g_centre[j] = v.head[3][j] / scale + d[j] * g_distance;
            g_right[0] = -gz;
            g_right[1] = 0;
            g_right[2] = gx;
            g_up[0] = -gx * sinf(p);
            g_up[1] = cosf(p);
            g_up[2] = -gz * sinf(p);
            g_placed = session_recentres();
        }

        float half_width() { return g_distance * tanf(g_wide * 0.5f * 0.0174533f); }

        // The other hand's trigger makes that one point; that pull does
        // nothing else.
        void choose_pointer(const Buttons& in)
        {
            static bool was[2];
            for (int h = 0; h < 2; ++h)
            {
                const bool down = in.trigger[h] > 0.6f;
                if (down && !was[h] && h != g_pointer && in.trigger[1 - h] < 0.3f)
                {
                    g_pointer = h;
                    g_click_ready = false;
                }
                was[h] = down;
            }
        }

        // Where the hand points: u, v from the top left.
        bool aim(const ReduxView& v, float at[2])
        {
            const float scale = config().world_scale, half = half_width();
            g_has_laser = v.hand_valid[g_pointer];
            g_hit = false;
            if (!g_has_laser)
                return false;
            // Not v.hand: that turns with the very sliders being dragged.
            const Mat& m = v.point[g_pointer];
            const float normal[3] = {
                g_right[1] * g_up[2] - g_right[2] * g_up[1],
                g_right[2] * g_up[0] - g_right[0] * g_up[2],
                g_right[0] * g_up[1] - g_right[1] * g_up[0] };
            float from[3], dn = 0, on = 0;
            for (int j = 0; j < 3; ++j)
            {
                from[j] = m[3][j] / scale;
                dn += -m[2][j] * normal[j];
                on += (g_centre[j] - from[j]) * normal[j];
            }
            float t = fabsf(dn) > 1e-4f ? on / dn : -1.0f;
            if (t > 0)
            {
                at[0] = at[1] = 0.5f;
                for (int j = 0; j < 3; ++j)
                {
                    const float d = from[j] - m[2][j] * t - g_centre[j];
                    at[0] += d * g_right[j] / (2 * half);
                    at[1] -= d * g_up[j] / (2 * half);
                }
                g_hit = at[0] >= 0 && at[0] <= 1 && at[1] >= 0 && at[1] <= 1;
            }
            if (!g_hit)
                t = 0.6f;
            for (int j = 0; j < 3; ++j)
            {
                g_laser[0][j] = from[j];
                g_laser[1][j] = from[j] - m[2][j] * t;
            }
            return g_hit;
        }

        bool make_font(ID3D11Device* dev)
        {
            unsigned char* pixels = nullptr;
            int w = 0, h = 0;
            ImGui::GetIO().Fonts->GetTexDataAsRGBA32(&pixels, &w, &h);
            D3D11_TEXTURE2D_DESC d{};
            d.Width = UINT(w);
            d.Height = UINT(h);
            d.MipLevels = d.ArraySize = 1;
            d.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
            d.SampleDesc.Count = 1;
            d.Usage = D3D11_USAGE_IMMUTABLE;
            d.BindFlags = D3D11_BIND_SHADER_RESOURCE;
            const D3D11_SUBRESOURCE_DATA data = { pixels, UINT(w) * 4, 0 };
            ID3D11Texture2D* t = nullptr;
            if (FAILED(dev->CreateTexture2D(&d, &data, &t)))
                return false;
            const bool ok = SUCCEEDED(dev->CreateShaderResourceView(t, nullptr, &g_font));
            t->Release();
            ImGui::GetIO().Fonts->SetTexID((ImTextureID)(uintptr_t)g_font);
            return ok;
        }

        void make_context()
        {
            IMGUI_CHECKVERSION();
            ImGui::CreateContext();
            ImGuiIO& io = ImGui::GetIO();
            io.IniFilename = io.LogFilename = nullptr;
            io.MouseDrawCursor = true;
            io.BackendFlags |= ImGuiBackendFlags_RendererHasVtxOffset;
            io.ConfigFlags |= ImGuiConfigFlags_NoMouseCursorChange;
            char font[MAX_PATH]{};
            const UINT n = GetWindowsDirectoryA(font, MAX_PATH - 32);
            bool loaded = false;
            if (n && n < MAX_PATH - 32)
            {
                strcat_s(font, "\\Fonts\\segoeui.ttf");
                loaded = GetFileAttributesA(font) != INVALID_FILE_ATTRIBUTES &&
                         io.Fonts->AddFontFromFileTTF(font, 28.0f);
            }
            if (!loaded)
            {
                io.Fonts->AddFontDefault();
                io.FontGlobalScale = 2.0f;
            }
            ImGui::StyleColorsDark();
            ImGuiStyle& s = ImGui::GetStyle();
            s.WindowRounding = 10.0f;
            s.FrameRounding = s.GrabRounding = 6.0f;
            s.GrabMinSize = s.ScrollbarSize = 28.0f;    // easy for a laser
            s.FramePadding = ImVec2(12, 9);
            s.ItemSpacing = ImVec2(12, 12);
            s.WindowPadding = ImVec2(22, 18);
            s.Colors[ImGuiCol_WindowBg] = ImVec4(0.04f, 0.09f, 0.10f, 0.96f);
        }

        bool make(ID3D11Device* dev)
        {
            static bool tried = false, ok = false;
            if (tried)
                return ok;
            tried = true;
            make_context();
            D3D11_TEXTURE2D_DESC d{};
            d.Width = d.Height = kSize;
            d.ArraySize = 1;            // and all its smaller copies
            d.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
            d.SampleDesc.Count = 1;
            d.BindFlags = D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_RENDER_TARGET;
            d.MiscFlags = D3D11_RESOURCE_MISC_GENERATE_MIPS;
            D3D11_BUFFER_DESC b{};
            b.ByteWidth = sizeof(Constants);
            b.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
            D3D11_BLEND_DESC m{};
            D3D11_RENDER_TARGET_BLEND_DESC& r = m.RenderTarget[0];
            r.BlendEnable = TRUE;
            r.SrcBlend = D3D11_BLEND_SRC_ALPHA;
            r.DestBlend = r.DestBlendAlpha = D3D11_BLEND_INV_SRC_ALPHA;
            r.SrcBlendAlpha = D3D11_BLEND_ONE;
            r.BlendOp = r.BlendOpAlpha = D3D11_BLEND_OP_ADD;
            r.RenderTargetWriteMask = D3D11_COLOR_WRITE_ENABLE_ALL;
            D3D11_BLEND_DESC done = m;
            done.RenderTarget[0].SrcBlend = D3D11_BLEND_ONE;
            D3D11_RASTERIZER_DESC s{};
            s.FillMode = D3D11_FILL_SOLID;
            s.CullMode = D3D11_CULL_NONE;
            s.DepthClipEnable = s.ScissorEnable = TRUE;
            D3D11_DEPTH_STENCIL_DESC z{};
            z.DepthFunc = D3D11_COMPARISON_ALWAYS;
            D3D11_SAMPLER_DESC a{};
            a.Filter = D3D11_FILTER_ANISOTROPIC;
            a.MaxAnisotropy = 4;
            a.AddressU = a.AddressV = a.AddressW = D3D11_TEXTURE_ADDRESS_CLAMP;
            a.MaxLOD = D3D11_FLOAT32_MAX;
            const D3D11_INPUT_ELEMENT_DESC in[] = {
                { "POSITION", 0, DXGI_FORMAT_R32G32_FLOAT, 0, offsetof(ImDrawVert, pos),
                  D3D11_INPUT_PER_VERTEX_DATA, 0 },
                { "TEXCOORD", 0, DXGI_FORMAT_R32G32_FLOAT, 0, offsetof(ImDrawVert, uv),
                  D3D11_INPUT_PER_VERTEX_DATA, 0 },
                { "COLOR", 0, DXGI_FORMAT_R8G8B8A8_UNORM, 0, offsetof(ImDrawVert, col),
                  D3D11_INPUT_PER_VERTEX_DATA, 0 } };
            ok = SUCCEEDED(dev->CreateTexture2D(&d, nullptr, &g_picture)) &&
                 SUCCEEDED(dev->CreateRenderTargetView(g_picture, nullptr, &g_target)) &&
                 SUCCEEDED(dev->CreateShaderResourceView(g_picture, nullptr, &g_view)) &&
                 SUCCEEDED(dev->CreateBuffer(&b, nullptr, &g_consts)) &&
                 SUCCEEDED(dev->CreateBlendState(&m, &g_blend)) &&
                 SUCCEEDED(dev->CreateBlendState(&done, &g_blend_done)) &&
                 SUCCEEDED(dev->CreateRasterizerState(&s, &g_raster)) &&
                 SUCCEEDED(dev->CreateDepthStencilState(&z, &g_no_depth)) &&
                 SUCCEEDED(dev->CreateSamplerState(&a, &g_sampler)) &&
                 SUCCEEDED(dev->CreateVertexShader(kMenu_ui_vs, sizeof(kMenu_ui_vs), nullptr, &g_ui_vs)) &&
                 SUCCEEDED(dev->CreatePixelShader(kMenu_ui_ps, sizeof(kMenu_ui_ps), nullptr, &g_ui_ps)) &&
                 SUCCEEDED(dev->CreateVertexShader(kMenu_panel_vs, sizeof(kMenu_panel_vs), nullptr, &g_panel_vs)) &&
                 SUCCEEDED(dev->CreatePixelShader(kMenu_panel_ps, sizeof(kMenu_panel_ps), nullptr, &g_panel_ps)) &&
                 SUCCEEDED(dev->CreateInputLayout(in, 3, kMenu_ui_vs, sizeof(kMenu_ui_vs), &g_layout)) &&
                 make_font(dev);
            log("menu: %s", ok ? "ready" : "could not be made");
            return ok;
        }

        // A buffer with room for that many, larger ones as they are needed.
        bool room(ID3D11Device* dev, ID3D11Buffer*& to, UINT& has, UINT needs, UINT each, UINT kind)
        {
            if (to && has >= needs)
                return true;
            if (to)
                to->Release();
            to = nullptr;
            has = needs + 4000;
            D3D11_BUFFER_DESC b{};
            b.ByteWidth = has * each;
            b.Usage = D3D11_USAGE_DYNAMIC;
            b.BindFlags = kind;
            b.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;
            return SUCCEEDED(dev->CreateBuffer(&b, nullptr, &to));
        }

        // Dear ImGui's frame into the panel's picture.
        bool paint(ID3D11Device* dev, ID3D11DeviceContext* ctx)
        {
            ImGui::Render();
            const ImDrawData* const data = ImGui::GetDrawData();
            if (data->TotalVtxCount <= 0 ||
                !room(dev, g_corners, g_corner_room, UINT(data->TotalVtxCount),
                      sizeof(ImDrawVert), D3D11_BIND_VERTEX_BUFFER) ||
                !room(dev, g_indices, g_index_room, UINT(data->TotalIdxCount),
                      sizeof(ImDrawIdx), D3D11_BIND_INDEX_BUFFER))
                return false;
            D3D11_MAPPED_SUBRESOURCE v{}, i{};
            if (FAILED(ctx->Map(g_corners, 0, D3D11_MAP_WRITE_DISCARD, 0, &v)))
                return false;
            if (FAILED(ctx->Map(g_indices, 0, D3D11_MAP_WRITE_DISCARD, 0, &i)))
            {
                ctx->Unmap(g_corners, 0);
                return false;
            }
            ImDrawVert* to = (ImDrawVert*)v.pData;
            ImDrawIdx* to_index = (ImDrawIdx*)i.pData;
            for (const ImDrawList* l : data->CmdLists)
            {
                memcpy(to, l->VtxBuffer.Data, l->VtxBuffer.Size * sizeof(ImDrawVert));
                memcpy(to_index, l->IdxBuffer.Data, l->IdxBuffer.Size * sizeof(ImDrawIdx));
                to += l->VtxBuffer.Size;
                to_index += l->IdxBuffer.Size;
            }
            ctx->Unmap(g_corners, 0);
            ctx->Unmap(g_indices, 0);

            Constants c{};
            c.corner[0][0] = c.corner[0][1] = 2.0f / kSize;
            ctx->UpdateSubresource(g_consts, 0, nullptr, &c, 0, 0);
            const float clear[4]{};
            const D3D11_VIEWPORT port = { 0, 0, float(kSize), float(kSize), 0, 1 };
            const UINT stride = sizeof(ImDrawVert), zero = 0;
            ctx->ClearRenderTargetView(g_target, clear);
            ctx->OMSetRenderTargets(1, &g_target, nullptr);
            ctx->OMSetBlendState(g_blend, nullptr, ~0u);
            ctx->OMSetDepthStencilState(g_no_depth, 0);
            ctx->RSSetViewports(1, &port);
            ctx->RSSetState(g_raster);
            ctx->IASetInputLayout(g_layout);
            ctx->IASetVertexBuffers(0, 1, &g_corners, &stride, &zero);
            ctx->IASetIndexBuffer(g_indices, sizeof(ImDrawIdx) == 2 ? DXGI_FORMAT_R16_UINT
                                                                    : DXGI_FORMAT_R32_UINT, 0);
            ctx->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
            ctx->VSSetShader(g_ui_vs, nullptr, 0);
            ctx->VSSetConstantBuffers(0, 1, &g_consts);
            ctx->PSSetShader(g_ui_ps, nullptr, 0);
            ctx->PSSetSamplers(0, 1, &g_sampler);
            ctx->PSSetShaderResources(0, 1, &g_font);
            UINT first = 0;
            INT base = 0;
            for (const ImDrawList* l : data->CmdLists)
            {
                for (const ImDrawCmd& d : l->CmdBuffer)
                {
                    const D3D11_RECT cut = { LONG(d.ClipRect.x), LONG(d.ClipRect.y),
                                             LONG(d.ClipRect.z), LONG(d.ClipRect.w) };
                    if (d.UserCallback || cut.right <= cut.left || cut.bottom <= cut.top)
                        continue;
                    ctx->RSSetScissorRects(1, &cut);
                    ctx->DrawIndexed(d.ElemCount, first + d.IdxOffset, base + INT(d.VtxOffset));
                }
                first += UINT(l->IdxBuffer.Size);
                base += l->VtxBuffer.Size;
            }
            ID3D11RenderTargetView* const none = nullptr;
            ctx->OMSetRenderTargets(1, &none, nullptr);
            ctx->GenerateMips(g_view);
            return true;
        }

        void tip(const char* text)
        {
            if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenBlockedByActiveItem))
                g_tip = text;
        }

        const wchar_t* const kVr = L"vr";
        const wchar_t* const kHands = L"controllers";

        void save(const wchar_t* section, const wchar_t* key, float v)
        {
            wchar_t text[32];
            swprintf_s(text, L"%.4g", v);
            config_save(section, key, text);
        }

        // Applies while it is dragged, saved when let go.
        void slider(const char* label, float* v, float low, float high, const char* format,
                    const wchar_t* section, const wchar_t* key, const char* help)
        {
            float edit = *v;
            if (ImGui::SliderFloat(label, &edit, low, high, format, ImGuiSliderFlags_AlwaysClamp))
                *v = edit;
            tip(help);
            if (ImGui::IsItemDeactivatedAfterEdit())
                save(section, key, *v);
        }

        void toggle(const char* label, bool* v, const wchar_t* section, const wchar_t* key,
                    const char* help)
        {
            if (ImGui::Checkbox(label, v))
                save(section, key, *v ? 1.0f : 0.0f);
            tip(help);
        }

        // One of a few, side by side; true when `on` or pressed.
        bool choice(const char* label, bool on, bool first)
        {
            if (!first)
                ImGui::SameLine();
            if (on)
                ImGui::PushStyleColor(ImGuiCol_Button,
                                      ImGui::GetStyleColorVec4(ImGuiCol_ButtonActive));
            const bool hit = ImGui::Button(label);
            if (on)
                ImGui::PopStyleColor();
            return hit;
        }

        void controls_page(Config& c)
        {
            ImGui::SeparatorText("Turning");
            static const struct { const char* label; float angle; } turns[] = {
                { "Smooth", 0 }, { "30", 30 }, { "45", 45 }, { "60", 60 }, { "90", 90 } };
            for (const auto& t : turns)
            {
                if (choice(t.label, fabsf(c.snap_turn - t.angle) < 0.5f, &t == turns))
                {
                    c.snap_turn = t.angle;
                    save(kHands, L"snap_turn", t.angle);
                }
                tip("Smooth turning, or that many degrees for each flick of the stick.");
            }
            ImGui::BeginDisabled(c.snap_turn > 0);
            slider("Turn speed", &c.turn_speed, 30, 360, "%.0f deg/s", kHands, L"turn_speed",
                   "How fast smooth turning goes.");
            ImGui::EndDisabled();
            ImGui::SeparatorText("Movement");
            toggle("Swap sticks and buttons", &c.swap_sticks, kHands, L"swap_sides",
                   "Walking and turning change sides, and A, B, X and Y change sides with them.");
            const bool walk_right = c.swap_sticks;
            ImGui::TextDisabled("Now: %s stick walks, %s stick turns.",
                                walk_right ? "right" : "left", walk_right ? "left" : "right");
            toggle("Walk where I look", &c.move_from_head, kHands, L"move_from_head",
                   "Off: the stick walks where the body faces, wherever you look.");
            toggle("Real steps walk", &c.room_walk, kHands, L"room_walk",
                   "Walk in your room and the player walks along. Walls still stop you. "
                   "Off: only the stick walks.");
            toggle("Smooth walking", &c.smooth_walk, kHands, L"smooth_walk",
                   "Moves you as smoothly as your headset's refresh rate allows. "
                   "Off: in the game's own 60 steps a second.");
            ImGui::SeparatorText("Hands");
            toggle("Left-handed", &c.left_handed, kHands, L"left_handed",
                   "The gun, the triggers and the grips change hands. Sticks and "
                   "buttons stay, unless you swap them above.");
            toggle("Weapon wheel on the gun hand only", &c.wheel_gun_hand, kHands,
                   L"wheel_gun_hand", "The other grip only holds the gun with both hands.");
            slider("Rumble", &c.rumble, 0, 1, "%.2f", kHands, L"rumble",
                   "Strength of the controllers' vibration. 0 = off.");
            ImGui::SeparatorText("Buttons");
            const char* const o = walk_right ? "A" : "X";
            const char* const p = walk_right ? "B" : "Y";
            ImGui::TextDisabled("Hold either stick in: recentre");
            ImGui::TextDisabled("%s: jump and use", walk_right ? "X" : "A");
            ImGui::TextDisabled("%s stick click and push: dash", walk_right ? "Right" : "Left");
            ImGui::TextDisabled("%s stick click: flashlight", walk_right ? "Left" : "Right");
            if (menu_buttons_missing())
                ImGui::TextDisabled("%s: pause, hold: this menu", o);
            else
            {
                ImGui::TextDisabled("%s: way to the goal, hold: quick save", o);
                ImGui::TextDisabled("Left menu button: pause, hold: this menu");
            }
            ImGui::TextDisabled("%s: PDA, hold: objectives", p);
            if (c.wheel_gun_hand)
                ImGui::TextDisabled("%s grip, hold: weapon wheel", c.left_handed ? "Left" : "Right");
            else
                ImGui::TextDisabled("Grips: last weapons, hold: weapon wheel");
        }

        void gamepad_page(Config& c)
        {
            ImGui::TextDisabled(!gamepad_connected() ? "No gamepad is connected."
                : gamepad_gyro() ? "A gamepad with a gyro is connected."
                                 : "A gamepad without a gyro is connected.");
            toggle("Use a gamepad", &c.gamepad, kHands, L"gamepad",
                   "Pick it up and it has the gun; use a VR controller and that has it "
                   "again. Off: a gamepad works as in the game without VR.");
            ImGui::SeparatorText("The gun follows");
            if (choice("Your head", !c.gamepad_gyro_aim, true))
            {
                c.gamepad_gyro_aim = false;
                save(kHands, L"gamepad_gyro", 0);
            }
            tip("The gun points where you look.");
            if (choice("The gamepad's gyro", c.gamepad_gyro_aim, false))
            {
                c.gamepad_gyro_aim = true;
                save(kHands, L"gamepad_gyro", 1);
            }
            tip("Turn the gamepad to aim. Works with PlayStation 4 and 5 gamepads. "
                "With any other the gun follows your head.");
            ImGui::BeginDisabled(!c.gamepad_gyro_aim);
            slider("Gyro speed", &c.gyro_speed, 0.5f, 5, "%.1f", kHands, L"gyro_speed",
                   "How far the gun turns when you turn the gamepad. 1 = just as far.");
            ImGui::EndDisabled();
            ImGui::SeparatorText("Buttons");
            ImGui::TextDisabled("As in the game without VR, and:");
            ImGui::TextDisabled("Right stick click: gun back to where you look");
            ImGui::TextDisabled("Right stick click, hold: recentre");
            ImGui::TextDisabled("Both stick clicks, hold: this menu");
            ImGui::TextDisabled("Touchpad click (PlayStation): this menu");
        }

        void gun_page(Config& c)
        {
            const Config defaults;
            ImGui::SeparatorText("Aim: where the crosshair goes");
            // In menus there is no barrel to go by.
            ImGui::BeginDisabled((c.crosshair_free && !camera_playing()) || gamepad_on());
            if (ImGui::Button("Set it with a target"))
                target_start();
            tip("Aim at a target and pull the trigger. It turns the gun in your "
                "hand, or only the crosshair when that is uncoupled. The game "
                "goes on meanwhile.");
            ImGui::EndDisabled();
            slider("Gun up / down", &c.aim_pitch, -60, 60, "%.1f deg", kHands,
                   L"aim_pitch", "Tilts the gun in your hand. The crosshair goes "
                   "with it.");
            slider("Gun left / right", &c.aim_yaw, -60, 60, "%.1f deg", kHands,
                   L"aim_yaw", "Turns the gun in your hand. The crosshair goes "
                   "with it.");
            toggle("Uncouple crosshair", &c.crosshair_free, kHands, L"crosshair_free",
                   "Gives crosshair and shots an angle of their own, for when "
                   "they do not leave along the barrel.");
            if (c.crosshair_free)
            {
                slider("Crosshair up / down", &c.crosshair_pitch, -60, 60, "%.1f deg",
                       kHands, L"crosshair_pitch", "Moves crosshair and shots; "
                       "the gun stays as it is.");
                slider("Crosshair left / right", &c.crosshair_yaw, -60, 60, "%.1f deg",
                       kHands, L"crosshair_yaw", "Moves crosshair and shots; "
                       "the gun stays as it is.");
            }
            ImGui::SeparatorText("Where the hand holds it");
            slider("Sideways", &c.gun_x, -0.5f, 0.5f, "%.2f m", kHands,
                   L"gun_right", "Slides the gun sideways in your hand.");
            slider("Along the barrel", &c.gun_y, -0.5f, 1.0f, "%.2f m", kHands,
                   L"gun_forward", "Slides the gun forward or back in your hand.");
            slider("Height", &c.gun_z, -0.8f, 0.3f, "%.2f m", kHands,
                   L"gun_up", "Slides the gun up or down in your hand.");
            if (ImGui::Button("Back to defaults"))
            {
                save(kHands, L"aim_pitch", c.aim_pitch = defaults.aim_pitch);
                save(kHands, L"aim_yaw", c.aim_yaw = defaults.aim_yaw);
                save(kHands, L"crosshair_free", 0);
                save(kHands, L"crosshair_pitch", c.crosshair_pitch = 0);
                save(kHands, L"crosshair_yaw", c.crosshair_yaw = 0);
                c.crosshair_free = false;
                save(kHands, L"gun_right", c.gun_x = defaults.gun_x);
                save(kHands, L"gun_forward", c.gun_y = defaults.gun_y);
                save(kHands, L"gun_up", c.gun_z = defaults.gun_z);
            }
            tip("Puts the aim and the place in the hand back.");
            ImGui::SeparatorText("Two-handed hold");
            static const char* const hold[] = { "Off", "Hold the grip", "Press the grip" };
            for (int i = 0; i < 3; ++i)
            {
                if (choice(hold[i], c.two_handed == i, i == 0))
                {
                    c.two_handed = i;
                    save(kHands, L"two_handed", float(i));
                }
                tip("Put the other hand to the front of the gun and grip. Hold: "
                    "until you let go. Press: until you press again.");
            }
        }

        void katana_page(Config& c)
        {
            const Config defaults;
            slider("Swing speed", &c.swing_speed, 2, 15, "%.1f m/s", kHands, L"swing_speed",
                   "How fast the tip must go to cut. Higher needs a harder swing.");
            slider("Blade angle", &c.sword_pitch, -30, 90, "%.0f deg", kHands, L"sword_pitch",
                   "How steeply the blade stands up from where the hand points.");
            toggle("Katana from the start", &c.katana_always, kHands, L"katana_always",
                   "Have it before the game hands it over.");
            ImGui::Spacing();
            if (ImGui::Button("Back to defaults"))
            {
                save(kHands, L"swing_speed", c.swing_speed = defaults.swing_speed);
                save(kHands, L"sword_pitch", c.sword_pitch = defaults.sword_pitch);
            }
            tip("Puts the swing speed and the blade's angle back.");
        }

        void display_page(Config& c)
        {
            ImGui::SeparatorText("Health and ammo dial");
            static const char* const where[] = { "In view", "Other wrist", "Gun wrist" };
            for (int i = 0; i < 3; ++i)
            {
                if (choice(where[i], c.dial_place == i, i == 0))
                {
                    c.dial_place = i;
                    save(kVr, L"dial_place", float(i));
                }
                tip("Hangs at the edge of your view, or is worn like a watch.");
            }
            toggle("Always on top", &c.dial_on_top, kVr, L"dial_on_top",
                   "On: the dial shows through your hands, arms and gun. Off: "
                   "they cover it when they are in front of it.");
            if (c.dial_place == 0)
            {
                slider("Left / right", &c.dial_right, -0.5f, 0.5f, "%.2f m", kVr,
                       L"dial_right", "Moves the dial sideways.");
                slider("Down / up", &c.dial_up, -0.5f, 0.5f, "%.2f m", kVr,
                       L"dial_up", "Moves the dial down or up.");
                slider("Nearer / further", &c.dial_ahead, -0.3f, 0.7f, "%.2f m", kVr,
                       L"dial_ahead", "Further away it also looks smaller.");
                slider("Dial size", &c.dial_size, 0.4f, 1.6f, "%.2f", kVr,
                       L"dial_size", "1 = as the game has it.");
            }
            else
            {
                toggle("Always faces you", &c.wrist_faces, kVr, L"wrist_faces",
                       "Off: it lies flat on the wrist like a watch, so you turn "
                       "your hand to read it.");
                slider("Along the arm", &c.wrist_along, -0.1f, 0.3f, "%.2f m", kVr,
                       L"wrist_along", "From the palm towards the elbow.");
                slider("Off the wrist", &c.wrist_out, -0.05f, 0.15f, "%.2f m", kVr,
                       L"wrist_out", "How far it sits above the back of the hand.");
                slider("Around the wrist", &c.wrist_turn, -180, 180, "%.0f deg", kVr,
                       L"wrist_turn", "0 = on the back of the hand, more goes "
                       "towards the thumb.");
                slider("Dial size", &c.wrist_size, 0.3f, 1.2f, "%.2f", kVr,
                       L"wrist_size", "1 = as large as in the view.");
            }
            ImGui::SeparatorText("High visibility crosshair");
            for (int i = 0; i < kCrossLooks; ++i)
            {
                if (choice(kCrossNames[i], c.bright_cross == i, i == 0))
                {
                    c.bright_cross = i;
                    save(kVr, L"bright_crosshair", float(i));
                }
                tip("Draws the crosshair in a bright colour, thicker and with a "
                    "dark edge. Off: as the game has it.");
            }
            ImGui::SeparatorText("Messages and hints");
            slider("HUD distance", &c.hud_distance, 0.5f, 8, "%.1f m", kVr, L"hud_distance",
                   "How far away the messages and the display float.");
            slider("HUD size", &c.hud_size, 0.2f, 1.2f, "%.2f", kVr, L"hud_size",
                   "Smaller brings the edges of the HUD closer together.");
            ImGui::SeparatorText("Menus and films");
            toggle("Main menu in 3D", &c.main_menu_3d, kVr, L"main_menu_3d",
                   "Off: the main menu is on the flat screen, like films.");
            slider("Screen distance", &c.screen_distance, 1, 8, "%.1f m", kVr,
                   L"screen_distance", "How far away the screen stands.");
            slider("Screen height", &c.screen_height, 1, 8, "%.1f m", kVr, L"screen_height",
                   "How tall the screen is.");
        }

        void comfort_page(Config& c)
        {
            ImGui::SeparatorText("Vignette");
            static const char* const when[] = { "Off", "Turning", "Moving", "Both" };
            for (int i = 0; i < 4; ++i)
            {
                if (choice(when[i], c.vignette == i, i == 0))
                {
                    c.vignette = i;
                    save(kVr, L"vignette", float(i));
                }
                tip("Darkens the edges of the view while the stick turns or "
                    "moves you, which helps against motion sickness.");
            }
            ImGui::BeginDisabled(c.vignette == 0);
            slider("Intensity", &c.vignette_strength, 0, 1, "%.2f", kVr,
                   L"vignette_strength", "Higher leaves a smaller clear circle. "
                   "It is shown while you drag this.");
            g_preview = ImGui::IsItemActive();
            ImGui::EndDisabled();
            ImGui::SeparatorText("Blur when sprinting and in explosions");
            static const char* const blur[] = { "None", "Edges only", "Whole view" };
            for (int i = 0; i < 3; ++i)
            {
                if (choice(blur[i], c.speed_blur == i, i == 0))
                {
                    c.speed_blur = i;
                    save(kVr, L"speed_blur", float(i));
                }
                tip("Edges only keeps what you look at sharp. Whole view is "
                    "how the game has it on a monitor.");
            }
            ImGui::BeginDisabled(c.speed_blur != 1);
            slider("Edge blur", &c.speed_blur_strength, 0, 1, "%.2f", kVr,
                   L"speed_blur_strength", "How strongly the edges smear.");
            ImGui::EndDisabled();
        }

        void picture_page(Config& c)
        {
            slider("Sharpening", &c.sharpening, 0, 1, "%.2f", kVr, L"sharpening",
                   "Brings out fine detail. 0 = off. Too much makes edges shimmer.");
            slider("World scale", &c.world_scale, 0.5f, 2, "%.2f", kVr, L"world_scale",
                   "Higher makes the world look smaller. You, your body and your gun stay as large as they are.");
            slider("Player height", &c.player_height, -0.6f, 0.6f, "%+.2f m", kVr,
                   L"player_height", "Lifts or lowers your eyes, whatever the world scale.");
            slider("Weapon scale", &c.weapon_scale, 0.5f, 1.5f, "%.2f", kVr, L"weapon_scale",
                   "The size of the weapon in your hand.");
            static const char* const bodies[] = { "None", "Hands", "Whole body" };
            ImGui::SeparatorText("Your body");
            for (int i = 0; i < 3; ++i)
            {
                if (choice(bodies[i], c.body == i, i == 0))
                {
                    c.body = i;
                    save(kVr, L"body", float(i));
                }
                tip("What you see of yourself. The arms follow the controllers.");
            }
            ImGui::BeginDisabled(!c.body);
            slider("Wrist angle", &c.hand_lean, -30, 90, "%.0f deg", kVr, L"hand_lean",
                   "The free hand, seen from the wrist. Higher turns it up "
                   "towards the thumb. Set it so that hand and arm are in line.");
            ImGui::EndDisabled();
            ImGui::Separator();
            slider("Render scale", &c.render_scale, 0.5f, 1.5f, "%.2f", kVr, L"render_scale",
                   "Sharpness, compared with the size the headset asks for. Lower is "
                   "faster. Takes effect when the game is restarted.");
            unsigned w, h;
            session_eye_size(&w, &h);
            ImGui::TextDisabled("Now %u x %u per eye. Restart the game to change it.", w, h);
            ImGui::SeparatorText("VR runtime");
            static const char* const runtimes[] = { "Automatic", "OpenXR", "OpenVR" };
            static const wchar_t* const names[] = { L"auto", L"openxr", L"openvr" };
            for (int i = 0; i < 3; ++i)
            {
                if (choice(runtimes[i], c.vr_runtime == i, i == 0))
                {
                    c.vr_runtime = i;
                    config_save(kVr, L"runtime", names[i]);
                }
                tip("How the game reaches the headset. Automatic takes OpenXR first. OpenVR "
                    "is SteamVR's own. Takes effect when the game is restarted.");
            }
            ImGui::TextDisabled("Now %s. Restart the game to change it.",
                                vr_backend() == VrBackendOpenVr ? "OpenVR"
                                : vr_backend() == VrBackendOpenXr ? "OpenXR" : "no headset");
        }

        void view_page(Config& c)
        {
            static const char* const views[] = { "First person", "Over the shoulder",
                                                 "Board game" };
            for (int i = 0; i < 3; ++i)
            {
                if (choice(views[i], c.view == i, i == 0))
                {
                    c.view = i;
                    save(kVr, L"view", float(i));
                }
                tip("Behind your own eyes, close behind your character, or with the world "
                    "as a small model before you. The character aims where you point.");
            }
            ImGui::Spacing();
            if (c.view == 1)
            {
                slider("Distance", &c.shoulder_distance, 0.8f, 4, "%.2f m", kVr,
                       L"shoulder_distance", "How far behind the character you are.");
                slider("Height", &c.shoulder_height, -0.5f, 1.5f, "%+.2f m", kVr,
                       L"shoulder_height", "Your eyes above the character's.");
                slider("Side", &c.shoulder_side, -1, 1, "%+.2f m", kVr, L"shoulder_side",
                       "How far you are to the side, so that you see past it.");
            }
            else if (c.view == 2)
            {
                slider("Character's size", &c.board_size, 6, 60, "%.0f cm", kVr, L"board_size",
                       "How tall the character is on your table. The world goes with it.");
                slider("Distance", &c.board_distance, 0.2f, 1.5f, "%.2f m", kVr,
                       L"board_distance", "How far before you the character stands.");
                slider("Height", &c.board_height, 0.1f, 1.5f, "%.2f m", kVr, L"board_height",
                       "How far below your eyes the character is.");
            }
            if (c.view)
                slider("Aim assist", &c.aim_help, 0, 1, "%.2f", kVr, L"aim_help",
                       "Pointing near an enemy aims at it. Higher helps from further "
                       "off, 0 = off.");
            if (c.view)
                toggle("Stay out of walls", &c.view_collision, kVr, L"view_collision",
                       "You come nearer when a wall would be in the way.");
        }

        void build()
        {
            Config& c = config_edit();
            g_tip = nullptr;
            g_preview = false;
            bool keep = true;
            ImGui::SetNextWindowPos(ImVec2(0, 0));
            ImGui::SetNextWindowSize(ImVec2(float(kSize), float(kSize)));
            if (ImGui::Begin("Hard Reset Redux VR settings", &keep,
                             ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoResize |
                             ImGuiWindowFlags_NoCollapse | ImGuiWindowFlags_NoSavedSettings))
            {
                if (ImGui::Button("Recentre"))
                    session_recentre();
                tip("Makes where you look now the middle. So does holding a stick in for "
                    "a second, or the Home key.");
                ImGui::SameLine();
                ImGui::TextDisabled("Changes are saved at once.");
                const float help = ImGui::GetTextLineHeightWithSpacing() * 3.0f;
                static const struct { const char* name; void (*draw)(Config&); } pages[] = {
                    { "View", view_page },
                    { "Controls", controls_page }, { "Gamepad", gamepad_page },
                    { "Gun", gun_page },
                    { "Katana", katana_page }, { "HUD and screen", display_page },
                    { "Comfort", comfort_page }, { "Picture", picture_page } };
                if (ImGui::BeginTabBar("##pages"))
                {
                    for (const auto& p : pages)
                        if (ImGui::BeginTabItem(p.name))
                        {
                            ImGui::BeginChild("##page", ImVec2(0, -help));
                            ImGui::PushItemWidth(ImGui::GetContentRegionAvail().x * 0.62f);
                            p.draw(c);
                            ImGui::PopItemWidth();
                            ImGui::EndChild();
                            ImGui::EndTabItem();
                        }
                    ImGui::EndTabBar();
                }
                ImGui::Separator();
                ImGui::PushTextWrapPos(0);
                ImGui::TextUnformatted(g_tip ? g_tip : gamepad_on()
                    ? "Point by looking, or with the gyro. A presses, held it drags. "
                      "The right stick scrolls. B closes this menu."
                    : c.left_handed
                    ? "Pull the trigger to press, hold it to drag. The other hand's "
                      "trigger gives that hand the pointer. Y or A closes this menu."
                    : "Pull the trigger to press, hold it to drag. The other hand's "
                      "trigger gives that hand the pointer. B or X closes this menu.");
                ImGui::PopTextWrapPos();
            }
            ImGui::End();
            if (!keep)
                settings_open(false);
        }

        // The mod's name and number, in the middle at the picture's bottom.
        void label_build(float size)
        {
            const char* const by = vr_backend() == VrBackendOpenVr ? "OpenVR"
                                 : vr_backend() == VrBackendOpenXr ? "OpenXR" : "no headset";
            char text[64];
            sprintf_s(text, "Hard Reset VR %s (%s)", HRVR_VERSION, by);
            ImDrawList* const d = ImGui::GetForegroundDrawList();
            ImFont* const font = ImGui::GetFont();
            const float tall = ImGui::GetFontSize() * 1.9f;
            const ImVec2 wide = font->CalcTextSizeA(tall, FLT_MAX, 0, text);
            const ImVec2 at((size - wide.x) * 0.5f, size - wide.y * 1.5f);
            for (int i = 0; i < 9; ++i)     // dark around it, to be read on anything
                if (i != 4)
                    d->AddText(font, tall, ImVec2(at.x + (i % 3 - 1) * 3.0f, at.y + (i / 3 - 1) * 3.0f),
                               IM_COL32(0, 0, 0, 110), text);
            d->AddText(font, tall, at, IM_COL32_WHITE, text);
        }

        // Upright on the menu's bottom edge, as large from wherever that is.
        void place_label(const float* c, const float* x, const float* y, float far_off)
        {
            const float scale = config().world_scale;
            float nx = 0, ny = 0;
            for (int j = 0; j < 3; ++j)
            {
                nx += x[j] * x[j];
                ny += y[j] * y[j];
            }
            nx = fmaxf(sqrtf(nx), 1e-6f);
            ny = fmaxf(sqrtf(ny), 1e-6f);
            const float half = far_off * tanf(kWidth * 0.5f * 0.0174533f);
            const float low = kLabelLow;
            for (int j = 0; j < 3; ++j)
            {
                g_right[j] = x[j] / nx;
                g_up[j] = y[j] / ny;
                g_centre[j] = (c[j] - y[j] * low) / scale + g_up[j] * half;
            }
            g_distance = far_off;
            g_wide = kWidth;
        }

        // The target: a picture without a pointer.
        void work_target()
        {
            ImGuiIO& io = ImGui::GetIO();
            io.DeltaTime = 1.0f / 90;
            io.DisplaySize = ImVec2(float(kSize), float(kSize));
            io.AddMousePosEvent(-FLT_MAX, -FLT_MAX);
            io.AddMouseButtonEvent(0, false);
            ImGui::NewFrame();
            target_build(float(kSize));
        }

        void work(const Buttons& in, const float* at)
        {
            ImGuiIO& io = ImGui::GetIO();
            static LARGE_INTEGER freq{}, last{};
            LARGE_INTEGER now{};
            QueryPerformanceFrequency(&freq);
            QueryPerformanceCounter(&now);
            const float dt = float(double(now.QuadPart - last.QuadPart) / double(freq.QuadPart));
            last = now;
            io.DeltaTime = dt > 0.0001f && dt < 0.1f ? dt : 1.0f / 90;
            io.DisplaySize = ImVec2(float(kSize), float(kSize));
            const int hand = g_pointer;
            // The off hand's lower button closes the menu.
            const bool press = in.trigger[hand] > 0.6f ||
                (hand == (config().left_handed ? 0 : 1) && in.primary[hand]);
            if (!press)
                g_click_ready = true;
            // A drag goes on when the hand strays off the panel.
            static float last_at[2] = { 0.5f, 0.5f };
            const bool drag = io.MouseDown[0] && press && g_click_ready;
            if (at)
                memcpy(last_at, at, sizeof(last_at));
            if (at || drag)
                io.AddMousePosEvent(last_at[0] * kSize, last_at[1] * kSize);
            else
                io.AddMousePosEvent(-FLT_MAX, -FLT_MAX);
            io.AddMouseButtonEvent(0, press && g_click_ready && (at || drag));
            if (at && fabsf(in.stick[hand][1]) > 0.3f)
                io.AddMouseWheelEvent(0, in.stick[hand][1] * io.DeltaTime * 12);
            ImGui::NewFrame();
            build();
        }

        // Panels and beams, into an eye.
        void begin(ID3D11DeviceContext* ctx, ID3D11RenderTargetView* eye, unsigned w, unsigned h)
        {
            const D3D11_VIEWPORT port = { 0, 0, float(w), float(h), 0, 1 };
            const D3D11_RECT all = { 0, 0, LONG(w), LONG(h) };
            ctx->OMSetRenderTargets(1, &eye, nullptr);
            ctx->OMSetBlendState(g_blend_done, nullptr, ~0u);
            ctx->OMSetDepthStencilState(g_no_depth, 0);
            ctx->RSSetViewports(1, &port);
            ctx->RSSetScissorRects(1, &all);
            ctx->RSSetState(g_raster);
            ctx->IASetInputLayout(nullptr);
            ctx->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLESTRIP);
            ctx->VSSetShader(g_panel_vs, nullptr, 0);
            ctx->VSSetConstantBuffers(0, 1, &g_consts);
            ctx->PSSetShader(g_panel_ps, nullptr, 0);
            ctx->PSSetSamplers(0, 1, &g_sampler);
            ctx->PSSetShaderResources(0, 1, &g_view);
        }

        void quad(ID3D11DeviceContext* ctx, const float (&corner)[4][3], const Mat to_eye,
                  const float* colour)
        {
            Constants c{};
            for (int i = 0; i < 4; ++i)
                for (int j = 0; j < 3; ++j)
                    c.corner[i][j] = corner[i][j] * config().world_scale;
            memcpy(c.to_eye, to_eye, sizeof(Mat));
            if (colour)
                memcpy(c.colour, colour, sizeof(c.colour));
            ctx->UpdateSubresource(g_consts, 0, nullptr, &c, 0, 0);
            ctx->Draw(4, 0);
        }

        // A thin strip, its flat side to this eye. Metres, but for `eye_at`.
        void beam(ID3D11DeviceContext* ctx, const float a0[3], const float a1[3],
                  const float eye_at[3], const Mat to_eye, const float* colour)
        {
            float d[3], e[3], side[3], n = 0, corner[4][3];
            for (int j = 0; j < 3; ++j)
            {
                d[j] = a1[j] - a0[j];
                e[j] = a0[j] - eye_at[j] / config().world_scale;
            }
            for (int j = 0; j < 3; ++j)
            {
                const int a = (j + 1) % 3, b = (j + 2) % 3;
                side[j] = d[a] * e[b] - d[b] * e[a];
                n += side[j] * side[j];
            }
            n = sqrtf(n);
            if (n < 1e-5f)
                return;
            for (int i = 0; i < 4; ++i)
                for (int j = 0; j < 3; ++j)
                    corner[i][j] = (i >> 1 ? a1 : a0)[j] +
                                   side[j] / n * (i & 1 ? 0.0015f : -0.0015f);
            quad(ctx, corner, to_eye, colour);
        }
    }

    bool settings_open() { return g_open; }
    bool settings_vignette() { return g_open && g_preview; }

    void settings_open(bool open)
    {
        if (open != g_open)
            log("menu: %s", open ? "opened" : "closed");
        target_stop(false);
        g_open = open;
    }

    bool settings_frame(ID3D11Device* dev, ID3D11DeviceContext* ctx, const ReduxView& v)
    {
        if (!g_open || !v.valid || !make(dev))
        {
            g_was_open = false;
            return false;
        }
        const Buttons in = gamepad_on() ? gamepad_menu_input<Buttons>() : pad_buttons();
        const int gun = config().left_handed ? 0 : 1;
        static bool target = false, was_back = false;
        const bool back = in.secondary[gun] && !was_back;
        was_back = in.secondary[gun];
        // The controllers' own is in pad.cpp.
        if (gamepad_on() && back && !target_on())
        {
            settings_open(false);
            g_was_open = false;
            return false;
        }
        bool fresh = !g_was_open || g_placed != session_recentres();
        if (!g_was_open)
            g_pointer = gun;
        if (!g_was_open || target != target_on())
        {
            fresh = true;
            g_click_ready = false;      // the same pull is not for the other
        }
        g_was_open = true;
        target = target_on();
        g_alone = target && !camera_playing();   // no gun to see there
        if (target)
        {
            if (fresh)
                place(v, 0, 0, kTarget, kTargetWidth);
            const float scale = config().world_scale;
            const float middle[3] = { g_centre[0] * scale, g_centre[1] * scale,
                                      g_centre[2] * scale };
            target_frame(v, in, back, middle, g_right, g_up, half_width() * scale);
            g_has_laser = g_hit = false;
            work_target();
            return paint(dev, ctx);
        }
        if (fresh)
            place(v, kLeft, kDown, kNear, kWidth);
        if (gamepad_on())
            g_pointer = gun;
        else
            choose_pointer(in);
        float at[2];
        const bool hit = aim(v, at);
        work(in, hit ? at : nullptr);
        return paint(dev, ctx);
    }

    bool settings_label(ID3D11Device* dev, ID3D11DeviceContext* ctx, const MenuScreen& s,
                        float far_off)
    {
        if (!make(dev))
            return false;
        place_label(s.c, s.x, s.y, far_off);
        g_alone = g_has_laser = g_hit = false;
        ImGuiIO& io = ImGui::GetIO();
        io.DeltaTime = 1.0f / 90;
        io.DisplaySize = ImVec2(float(kSize), float(kSize));
        io.AddMousePosEvent(-FLT_MAX, -FLT_MAX);
        io.AddMouseButtonEvent(0, false);
        ImGui::NewFrame();
        label_build(float(kSize));
        return paint(dev, ctx);
    }

    void settings_draw(ID3D11DeviceContext* ctx, ID3D11RenderTargetView* eye, unsigned w,
                       unsigned h, const Mat to_eye, const float from[3])
    {
        const float black[4] = { 0.024f, 0.035f, 0.043f, 1 };
        if (g_alone)
            ctx->ClearRenderTargetView(eye, black);
        begin(ctx, eye, w, h);
        float corner[4][3];
        const float half = half_width();
        for (int i = 0; i < 4; ++i)
            for (int j = 0; j < 3; ++j)
                corner[i][j] = g_centre[j] + g_right[j] * (i & 1 ? half : -half) +
                               g_up[j] * (i & 2 ? -half : half);
        quad(ctx, corner, to_eye, nullptr);
        if (!g_has_laser)
            return;
        const float k = g_hit ? 0.9f : 0.45f;
        const float colour[4] = { 0.25f * k, 0.9f * k, k, k };
        beam(ctx, g_laser[0], g_laser[1], from, to_eye, colour);
    }

    bool settings_ready(ID3D11Device* dev) { return make(dev); }

    void settings_beam(ID3D11DeviceContext* ctx, ID3D11RenderTargetView* eye, unsigned w,
                       unsigned h, const Mat to_eye, const float eye_at[3], const float from[3],
                       const float to[3], int state)
    {
        const float scale = config().world_scale;
        const float k = state == 2 ? 0.9f : 0.35f;
        const float colour[4] = { 0.25f * k, 0.9f * k, k, k }, white[4] = { 1, 1, 1, 1 };
        float a[3], b[3], n[3], far_off = 0;
        for (int j = 0; j < 3; ++j)
        {
            a[j] = from[j] / scale;
            b[j] = to[j] / scale;
            n[j] = eye_at[j] / scale - b[j];
            far_off += n[j] * n[j];
        }
        begin(ctx, eye, w, h);
        beam(ctx, a, b, eye_at, to_eye, colour);
        if (state != 2)
            return;
        // A diamond facing the eye, as large wherever the menu is.
        far_off = sqrtf(far_off);
        const float side = sqrtf(n[0] * n[0] + n[2] * n[2]);
        if (far_off < 0.05f || side < 1e-4f)
            return;
        const float half = 0.006f * far_off;
        const float right[3] = { n[2] / side * half, 0, -n[0] / side * half };
        const float up[3] = { -n[0] * n[1] / (side * far_off) * half, side / far_off * half,
                              -n[2] * n[1] / (side * far_off) * half };
        float corner[4][3];
        for (int j = 0; j < 3; ++j)
        {
            corner[0][j] = b[j] + up[j];
            corner[1][j] = b[j] + right[j];
            corner[2][j] = b[j] - right[j];
            corner[3][j] = b[j] - up[j];
        }
        quad(ctx, corner, to_eye, white);
    }

    bool settings_hand(ID3D11Device* dev, const ReduxView& v)
    {
        return !body_shown() && two_hands_state() != OffHand::Hidden &&
               v.hand_valid[config().left_handed ? 1 : 0] && make(dev);
    }

    void settings_hand_draw(ID3D11DeviceContext* ctx, ID3D11RenderTargetView* eye, unsigned w,
                            unsigned h, const Mat to_eye, const float from[3], const ReduxView& v)
    {
        const bool near_gun = two_hands_state() == OffHand::Near;
        const Mat& m = v.palm[config().left_handed ? 1 : 0];
        const float half = 0.035f, scale = config().world_scale;
        // Grey; lighter where it can take the gun.
        const float grey = near_gun ? 0.88f : 0.59f, alpha = near_gun ? 0.6f : 0.38f;
        begin(ctx, eye, w, h);
        for (int f = 0; f < 6; ++f)
        {
            // Only the sides that face the eye: they never overlap.
            const int a = f / 2, b = (a + 1) % 3, d = (a + 2) % 3;
            const float s = f & 1 ? half : -half;
            float facing = 0, corner[4][3];
            for (int j = 0; j < 3; ++j)
                facing += ((from[j] - m[3][j]) / scale - m[a][j] * s) * m[a][j] * s;
            if (facing <= 0)
                continue;
            // Lit from above.
            const float k = grey * alpha * (0.75f + 0.25f * m[a][1] * (f & 1 ? 1.0f : -1.0f));
            const float colour[4] = { k, k, k, alpha };
            for (int i = 0; i < 4; ++i)
                for (int j = 0; j < 3; ++j)
                    corner[i][j] = m[3][j] / scale + m[a][j] * s +
                                   m[b][j] * (i & 1 ? half : -half) +
                                   m[d][j] * (i & 2 ? half : -half);
            quad(ctx, corner, to_eye, colour);
        }
    }
}
