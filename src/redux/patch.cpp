#include "redux.h"

#include "../common/log.h"

#include <windows.h>
#include <cstring>

namespace hrvr
{
    namespace
    {
        // The exe's own build time.
        const DWORD kGog = 0x579719BE, kSteam = 0x57971AE6;
        struct Moved { uintptr_t gog, steam; };
        constexpr Moved kMoved[] = {
#include "steam.inc"
        };
        uintptr_t g_unknown = 0;    // asked for, and not in the list

        // Works while the constants of the other files are being made.
        DWORD stamp()
        {
            const auto* base = (const unsigned char*)GetModuleHandleW(nullptr);
            return ((const IMAGE_NT_HEADERS64*)(base + ((const IMAGE_DOS_HEADER*)base)->e_lfanew))
                ->FileHeader.TimeDateStamp;
        }

        // Jumps within reach of the game's calls: jmp [rip+0], address.
        unsigned char* g_stubs = nullptr;
        size_t g_used = 0;

        bool write(uintptr_t at, const void* from, size_t size)
        {
            DWORD old = 0;
            if (!VirtualProtect((void*)at, size, PAGE_EXECUTE_READWRITE, &old))
                return false;
            memcpy((void*)at, from, size);
            VirtualProtect((void*)at, size, old, &old);
            FlushInstructionCache(GetCurrentProcess(), (void*)at, size);
            return true;
        }
    }

    uintptr_t game(uintptr_t gog)
    {
        static const bool steam = stamp() == kSteam;
        if (!steam)
            return gog;
        for (const Moved& m : kMoved)
            if (m.gog == gog)
                return m.steam;
        g_unknown = gog;
        return 0;
    }

    bool patch_possible()
    {
        const HMODULE base = GetModuleHandleW(nullptr);
        const DWORD is = stamp();
        if (base != (HMODULE)0x140000000 || (is != kGog && is != kSteam))
        {
            log("redux: not an hr.x64.exe this was made for (%p, %08X); left alone", base, is);
            return false;
        }
        log("redux: %s's program", is == kSteam ? "Steam" : "GOG");
        if (g_unknown)
            log("redux: %p is not known in it; left alone", (void*)g_unknown);
        return !g_unknown;
    }

    bool patch_call(uintptr_t at, uintptr_t was, void* to)
    {
        int32_t rel = 0;
        memcpy(&rel, (void*)(at + 1), 4);
        if ((*(unsigned char*)at & 0xFE) != 0xE8 || at + 5 + rel != was)   // call or jmp
        {
            log("redux: the call at %p is not the one expected", (void*)at);
            return false;
        }
        for (uintptr_t p = 0x144000000; !g_stubs && p < 0x1B0000000; p += 0x10000)
            g_stubs = (unsigned char*)VirtualAlloc((void*)p, 0x1000,
                MEM_RESERVE | MEM_COMMIT, PAGE_EXECUTE_READWRITE);
        if (!g_stubs || g_used + 16 > 0x1000)
        {
            log("redux: no memory near the program");
            return false;
        }
        unsigned char* const stub = g_stubs + g_used;
        g_used += 16;
        const unsigned char jump[6] = { 0xFF, 0x25 };
        memcpy(stub, jump, 6);
        memcpy(stub + 6, &to, 8);
        rel = int32_t(uintptr_t(stub) - (at + 5));
        return write(at + 1, &rel, 4);
    }

    bool patch_pointer(uintptr_t at, void* to)
    {
        return write(at, &to, sizeof(to));
    }

    bool patch_bytes(uintptr_t at, const void* was, const void* now, size_t size)
    {
        if (memcmp((void*)at, was, size))
        {
            log("redux: the code at %p is not what was expected", (void*)at);
            return false;
        }
        return write(at, now, size);
    }
}
