#pragma once
// Two complete engine renders per frame, one per eye.
//
// The render thread draws a frame with one call, RenderFrame(flags) at
// 0x975880, from the render camera at 0xDCCA70. The engine's own tiled
// screenshot code (0x978780) calls it repeatedly with changed matrices, and
// we do the same once per eye, with the headset's poses and lenses.

#include <d3d9.h>

namespace hrvr
{
    // Patches the RenderFrame call site after checking its bytes.
    void stereo_install();
    // From the proxy's Present, before the real one, when a headset is used.
    void stereo_present(IDirect3DDevice9* dev, HWND wnd);
    // From SetVertexShaderConstantF: may point `v` at `room`, which holds as
    // many registers as `count`.
    void stereo_vs_constants(const float** v, unsigned first, unsigned count,
                             float* room);
    // From SetPixelShaderConstantF, the same way; `caller` is the game's code.
    void stereo_ps_constants(const float** v, unsigned first, unsigned count,
                             float* room, const void* caller);
    // A target was cleared, by the code at `caller`; and before each indexed
    // draw. Two of the engine's passes begin with that: the arms go in there.
    void stereo_clear(const void* caller);
    void stereo_mesh(IDirect3DDevice9* dev);
    // Before DrawPrimitive on the real device: puts full-screen effects and
    // the crosshair where they belong.
    // True: it has drawn it itself.
    bool stereo_draw(IDirect3DDevice9* dev, D3DPRIMITIVETYPE type, UINT start,
                     UINT prims);
    // Around DrawPrimitive: the writing on the dial at the player's hand.
    bool stereo_near_text(IDirect3DDevice9* dev, UINT prims);
    void stereo_near_text_done(IDirect3DDevice9* dev);
    // Around the health and ammo dial's mesh: over hands and gun, if wanted.
    bool stereo_dial(IDirect3DDevice9* dev, UINT verts, UINT prims);
    void stereo_dial_done(IDirect3DDevice9* dev);
    // From SetScissorRect: may change the rectangle.
    void stereo_scissor(RECT* r);
    // While the world is drawn for an eye and the hand holds the gun, so that
    // the game's camera is elsewhere: where that eye is, and how many pixels
    // a tangent of 1 takes up.
    bool stereo_eye(float pos[3], float* pixels);
    // Before a device Reset: our targets live in the default pool.
    void stereo_release();
}
