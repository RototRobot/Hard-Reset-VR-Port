// The game's own graphics settings, for the log: whoever reports a stutter or
// a fault in the picture has them set some way or other.

#include "redux.h"

#include "../common/log.h"

#include <windows.h>

#include <cstdio>
#include <cstring>

namespace hrvr
{
    namespace
    {
        const char* const kNames[] = {
            "r_vsync", "r_max_fps", "r_fxaa", "r_aa_quality", "r_ssao", "r_ssao_temporal_enabled",
            "r_shadows", "r_shadows_quality", "r_shadows_res", "r_shadows_filtering",
            "r_mirror_quality", "r_particle_quality", "r_foliage_quality", "g_physics_quality",
            "p_fps" };
        const int kCount = sizeof(kNames) / sizeof(kNames[0]);
        const size_t kNumber = 0x74;    // in a CCVar

        const IMAGE_SECTION_HEADER* section(const BYTE* base, const char* name)
        {
            const auto nt = (const IMAGE_NT_HEADERS*)(base + ((const IMAGE_DOS_HEADER*)base)->e_lfanew);
            const IMAGE_SECTION_HEADER* s = IMAGE_FIRST_SECTION(nt);
            for (int i = 0; i < nt->FileHeader.NumberOfSections; ++i)
                if (strncmp((const char*)s[i].Name, name, 8) == 0)
                    return s + i;
            return nullptr;
        }

        const BYTE* pointed(const BYTE* lea) { return lea + 7 + *(const int*)(lea + 3); }
    }

    // By their names, which the start of the game puts in rdx (lea) shortly
    // before the setting in rcx: so it is the same for every build.
    void game_settings_log()
    {
        const BYTE* const base = (const BYTE*)GetModuleHandleW(nullptr);
        const IMAGE_SECTION_HEADER* const code = section(base, ".text");
        const IMAGE_SECTION_HEADER* const data = section(base, ".data");
        if (!code || !data)
            return;
        const BYTE* const from = base + code->VirtualAddress;
        const BYTE* const to = from + code->Misc.VirtualSize - 80;
        const BYTE* const image_end = base +
            ((const IMAGE_NT_HEADERS*)(base + ((const IMAGE_DOS_HEADER*)base)->e_lfanew))
                ->OptionalHeader.SizeOfImage - 32;
        const BYTE* const vars = base + data->VirtualAddress;
        const BYTE* const vars_end = vars + data->Misc.VirtualSize - 0x90;
        float value[kCount];
        bool known[kCount] = {};
        for (const BYTE* p = from; p < to; ++p)
        {
            if (p[0] != 0x48 || p[1] != 0x8D || p[2] != 0x15)
                continue;
            const char* const s = (const char*)pointed(p);
            if ((const BYTE*)s < to || (const BYTE*)s >= image_end || s[1] != '_')
                continue;
            for (int i = 0; i < kCount; ++i)
            {
                if (known[i] || strcmp(s, kNames[i]) != 0)
                    continue;
                for (const BYTE* q = p + 7; q < p + 70; ++q)
                {
                    if (q[0] != 0x48 || q[1] != 0x8D || q[2] != 0x0D)
                        continue;
                    const BYTE* const var = pointed(q);
                    if (var >= vars && var < vars_end)
                    {
                        value[i] = *(const float*)(var + kNumber);
                        known[i] = true;
                    }
                    break;
                }
            }
        }
        char line[600] = "";
        for (int i = 0; i < kCount; ++i)
            if (known[i])
                sprintf_s(line + strlen(line), sizeof(line) - strlen(line), " %s %g", kNames[i],
                          value[i]);
        log("game settings:%s", line);
    }
}
