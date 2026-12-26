#pragma once
// One frame of the game's Direct3D calls, written to
// hrvr_capture\frame_<n>.txt -- the first map of how the game renders:
// which shader constants carry the camera, which render targets make up a
// frame, and which game code issues each call (as tru+offset, to look up in
// the decrypted image, image_dump.h).
//
// Every shader the game creates is remembered; the ones a captured frame
// uses are saved as vs_<id>.bin / ps_<id>.bin. Their constant tables name
// the registers.

#include <d3d9.h>

namespace hrvr
{
    // At each present: closes a finished capture, starts the next one when
    // asked (F4, or [developer] capture_frame).
    void capture_frame_end();
    bool capture_on();
    void capture_line(const char* fmt, ...);
    // "tru+0x123456" or "module+0x..." for a code address.
    const char* capture_where(const void* address);

    void capture_shader_created(bool pixel, const void* shader,
                                const DWORD* code);
    // The shader's id (0 = unknown); saves its bytecode while capturing.
    unsigned capture_shader_set(bool pixel, const void* shader);

    unsigned capture_frame_number();
    // As F4: the next frame is captured.
    void capture_request();
}
