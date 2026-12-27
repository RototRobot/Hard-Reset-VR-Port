#include "panels.h"
#include "stereo.h"

#include "../common/log.h"

#include <windows.h>
#include <cmath>

namespace hrvr
{
    namespace
    {
        const uintptr_t kDraw = 0x0096C6E0, kRest = 0x0096C6E6;
        const int kText = 14;

        // p: the panel, its picture's width and height at +8. box: where it
        // is in the world, two corners. The game picks the size by how large
        // the panel looks to its own camera; with hands that is at the gun,
        // and from the side the digits blurred and then went out.
        void __cdecl panel(float* p, int kind, const float* box)
        {
            float eye[3], pixels;
            if (kind != kText || !stereo_eye(eye, &pixels))
                return;
            float far_off = 0, size[3];
            for (int j = 0; j < 3; ++j)
            {
                const float d = (box[j] + box[j + 3]) * 0.5f - eye[j];
                far_off += d * d;
                size[j] = box[j + 3] - box[j];
            }
            const float scale = pixels / fmaxf(sqrtf(far_off), 0.1f);
            const float wide = sqrtf(size[0] * size[0] + size[1] * size[1]);
            // The engine keeps it within its own limit.
            p[2] = fmaxf(wide * scale, 8.0f);
            p[3] = fmaxf(fmaxf(size[2], wide * 0.5f) * scale, 8.0f);
        }

        __declspec(naked) void draw_hook()
        {
            __asm
            {
                pushad
                mov eax, [esp + 36]
                mov ecx, [esp + 40]
                push ebx
                push ecx
                push eax
                call panel
                add esp, 12
                popad
                push ebp
                mov ebp, esp
                and esp, 0xFFFFFFF0
                push kRest
                ret
            }
        }
    }

    bool panels_install()
    {
        static const BYTE start[] = { 0x55, 0x8B, 0xEC, 0x83, 0xE4, 0xF0 };
        DWORD old = 0;
        if (memcmp((void*)kDraw, start, sizeof(start)) != 0 ||
            !VirtualProtect((void*)kDraw, 6, PAGE_EXECUTE_READWRITE, &old))
        {
            log("panels: not the expected code, hook refused");
            return false;
        }
        BYTE jump[6] = { 0xE9, 0, 0, 0, 0, 0x90 };
        const INT32 rel = (INT32)((uintptr_t)&draw_hook - (kDraw + 5));
        memcpy(jump + 1, &rel, 4);
        memcpy((void*)kDraw, jump, 6);
        VirtualProtect((void*)kDraw, 6, old, &old);
        FlushInstructionCache(GetCurrentProcess(), (void*)kDraw, 6);
        log("panels: hooked");
        return true;
    }
}
