#pragma once
// The headset: start-up, the frame loop and handing over the finished eyes.
// xr_runtime.h hides whether that is OpenXR or OpenVR.

#include "vr_math.h"

#include <d3d9.h>

namespace hrvr
{
    // From Direct3DCreate9, before DXVK makes its Vulkan instance. When it
    // fails the game runs flat.
    void vr_start();
    // A headset (or the developer's simulated one) is in use.
    bool vr_active();
    // One eye's size: the game's back buffer is made this big.
    void vr_eye_size(unsigned* w, unsigned* h);
    void vr_present_params(D3DPRESENT_PARAMETERS* pp);

    void vr_device_created(IDirect3DDevice9* real);
    void vr_device_closing(IDirect3DDevice9* real);

    struct VrView
    {
        bool valid;
        Mat head;           // head to recentred tracking space
        Mat eye[2];         // eye to head
        float tan[2][4];    // left, right, down, up
        bool hand_valid[2]; // left, right
        Mat hand[2];        // where it points (-Z), at the grip
        Mat point[2];       // the same without the player's gun angle
        Mat palm[2];        // the middle of the palm
    };
    // How far the two lenses together see from straight ahead, as tangents.
    void vr_reach(const VrView& v, float* across, float* up);
    // A hand's pointing pose with the gun turned in it, degrees up and right.
    void vr_aim_turn(const Mat point, float up, float right, Mat out);
    // The poses the next frame is to be drawn with. Any thread.
    VrView vr_view();
    // The same for a world this many times as large.
    void vr_view_scale(VrView& v, float scale);

    // The controllers' buttons and sticks, read once per headset frame.
    struct VrInput
    {
        bool active;
        float stick[2][2];      // hand; x, y
        float trigger[2], squeeze[2];
        bool primary[2], secondary[2], click[2], menu[2], trackpad[2];
    };
    VrInput vr_input();
    // Which hand's stick walks (the other one turns), and the turning one.
    int vr_move_hand();
    float vr_turn_stick();
    // Makes where the player looks the middle, at the next frame; and how
    // often that has happened.
    void vr_recentre();
    void vr_step_in();          // the middle under the head, facing as before
    unsigned vr_recentres();
    // Rumble until the next call, 0..1. Any thread.
    void vr_rumble(float strength);

    // Render thread, once per frame: hand over, then wait for the next frame.
    // `again`: the same picture as last time, which stays where it was.
    void vr_submit(IDirect3DSurface9* left, IDirect3DSurface9* right,
                   bool again = false);
    void vr_wait();
}
