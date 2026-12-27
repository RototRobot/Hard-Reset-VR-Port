#include "script.h"

#include "../common/log.h"

#include <windows.h>
#include <cstring>

namespace hrvr
{
    namespace
    {
        // The script machine: its stack at +0C, eight bytes each, the first
        // free place at +24. The compiler left these functions with arguments
        // in registers: compile takes the machine in edi, call takes it in esi
        // and the number of arguments in eax, pop takes it in eax.
        BYTE* const* const kMachine = (BYTE* const*)0x00ADDEDC;
        const uintptr_t kCompile = 0x00528E80, kCall = 0x0052AA90, kPop = 0x0052A1B0;
        struct Object { unsigned type; int value; };
        const Object* const kRoot = (const Object*)0x00BAF7F0;
        // Types as this build has them, not the library's own numbers.
        const unsigned kCounted = 0x80000, kInteger = 0x50001;

        int __cdecl feed(void* text)
        {
            const char*& t = *(const char**)text;
            return *t ? *t++ : 0;
        }

        int compile(BYTE* vm, const char* text)
        {
            const char* at = text;
            void* const from = &at;
            static const char name[] = "hrvr";
            const char* const called = name;
            const uintptr_t f = kCompile;
            void* const feeder = (void*)&feed;
            int r;
            __asm
            {
                push edi
                mov edi, vm
                push 0
                push called
                push from
                push feeder
                call f
                add esp, 16
                pop edi
                mov r, eax
            }
            return r;
        }

        int call(BYTE* vm)
        {
            const uintptr_t f = kCall;
            int r;
            __asm
            {
                push esi
                mov esi, vm
                mov eax, 1
                push 0              // errors stay silent
                push 1              // the answer goes on the stack
                call f
                add esp, 8
                pop esi
                mov r, eax
            }
            return r;
        }

        void pop(BYTE* vm)
        {
            const uintptr_t f = kPop;
            __asm
            {
                mov eax, vm
                call f
            }
        }

        int& top(BYTE* vm) { return *(int*)(vm + 0x24); }
        Object* stack(BYTE* vm) { return *(Object**)(vm + 0x0C); }

        // Runs `text` and takes the whole number it returns.
        int ask(const char* text)
        {
            BYTE* const vm = *kMachine;
            if (!vm || !(kRoot->type & kCounted))
                return -1;
            const int before = top(vm);
            int answer = -1;
            if (compile(vm, text) >= 0)
            {
                // The free places of the stack hold null, so nothing is lost.
                Object& self = stack(vm)[top(vm)++];
                self = *kRoot;
                ++*(int*)(self.value + 4);
                if (call(vm) >= 0 && top(vm) > before)
                {
                    const Object& r = stack(vm)[top(vm) - 1];
                    if (r.type == kInteger)
                        answer = r.value;
                }
            }
            while (top(vm) > before)
                pop(vm);
            return answer;
        }
    }

    // The upgrades have the rockets before the grenades and the railgun before
    // the mortar; weapon_mode, the game's dial and our wheel after them.
    int script_owned(int* weapon)
    {
        const int r = ask(
            "local r = 0;\n"
            "try {\n"
            "  local u = q_World.GetPC().qm_Template.Upgrades;\n"
            "  for (local i = 0; i < 5; i++) {\n"
            "    local m = i == 2 ? 3 : i == 3 ? 2 : i;\n"
            "    if (u[\"kin_\" + i + \"_0\"].Active) r = r | (1 << m);\n"
            "    if (u[\"el_\" + i + \"_0\"].Active) r = r | (32 << m);\n"
            "  }\n"
            "} catch (e) { return -1; }\n"
            "try {\n"
            "  local s = q_World.GetPC().qm_CurrentWeaponSlot;\n"
            "  if (s == \"W1\") r = r | 4096; else if (s == \"W2\") r = r | 8192;\n"
            "} catch (e) {}\n"
            "return r;\n");
        static int said = -2;
        if (r != said)
            log("script: weapon slot and modes owned %X", said = r);
        *weapon = r < 0 ? 0 : r >> 12;
        return r < 0 ? r : r & 0x3FF;
    }
}
