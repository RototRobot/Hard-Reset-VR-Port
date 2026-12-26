#include "frame_capture.h"

#include "../common/config.h"
#include "../common/log.h"

#include <windows.h>
#include <cstdarg>
#include <cstdio>
#include <share.h>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace hrvr
{
    namespace
    {
        bool g_requested = false;
    }

    namespace
    {
        struct Shader
        {
            unsigned id = 0;
            std::vector<DWORD> code;
        };

        std::unordered_map<const void*, Shader> g_shaders[2];
        std::unordered_set<unsigned> g_saved[2];
        unsigned g_next_id[2] = { 1, 1 };
        CRITICAL_SECTION g_lock;
        bool g_lock_ready = false;

        FILE* g_file = nullptr;
        unsigned g_frame = 0;
        unsigned g_lines = 0;
        bool g_key_was = false;
        bool g_auto_done = false;
        const unsigned kMaxLines = 400000;

        void lock()
        {
            if (!g_lock_ready)
            {
                InitializeCriticalSection(&g_lock);
                g_lock_ready = true;
            }
            EnterCriticalSection(&g_lock);
        }

        void unlock()
        {
            LeaveCriticalSection(&g_lock);
        }

        void capture_dir(wchar_t* out)
        {
            swprintf_s(out, MAX_PATH, L"%shrvr_capture", exe_dir());
            CreateDirectoryW(out, nullptr);
        }

        // Shader bytecode length: tokens up to and including D3DSIO_END.
        size_t code_length(const DWORD* code)
        {
            size_t n = 0;
            __try
            {
                while (n < (1u << 20) && code[n] != 0x0000FFFF)
                    ++n;
            }
            __except (EXCEPTION_EXECUTE_HANDLER)
            {
                return 0;
            }
            return n < (1u << 20) ? n + 1 : 0;
        }

        bool our_window_foreground()
        {
            DWORD pid = 0;
            GetWindowThreadProcessId(GetForegroundWindow(), &pid);
            return pid == GetCurrentProcessId();
        }
    }

    unsigned capture_frame_number()
    {
        return g_frame;
    }

    bool capture_on()
    {
        return g_file != nullptr;
    }

    void capture_line(const char* fmt, ...)
    {
        if (!g_file || g_lines >= kMaxLines)
            return;
        ++g_lines;
        va_list args;
        va_start(args, fmt);
        vfprintf(g_file, fmt, args);
        va_end(args);
        fputc('\n', g_file);
        if (g_lines == kMaxLines)
            fputs("... capture truncated\n", g_file);
    }

    const char* capture_where(const void* address)
    {
        static char ring[8][64];
        static unsigned slot = 0;
        char* out = ring[slot++ & 7];
        HMODULE module = nullptr;
        if (!GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS |
                                GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                                static_cast<LPCWSTR>(address), &module) ||
            !module)
        {
            sprintf_s(out, 64, "%p", address);
            return out;
        }
        const uintptr_t offset = reinterpret_cast<uintptr_t>(address) -
                                 reinterpret_cast<uintptr_t>(module);
        if (module == GetModuleHandleW(nullptr))
        {
            // As a virtual address at the image's preferred base, to match
            // the dump and the file.
            const auto* dos = reinterpret_cast<const IMAGE_DOS_HEADER*>(module);
            const auto* nt = reinterpret_cast<const IMAGE_NT_HEADERS*>(
                reinterpret_cast<const char*>(module) + dos->e_lfanew);
            sprintf_s(out, 64, "hr:%08X",
                      (unsigned)(nt->OptionalHeader.ImageBase + offset));
            return out;
        }
        wchar_t path[MAX_PATH]{};
        GetModuleFileNameW(module, path, MAX_PATH);
        const wchar_t* leaf = wcsrchr(path, L'\\');
        sprintf_s(out, 64, "%S+0x%X", leaf ? leaf + 1 : path,
                  (unsigned)offset);
        return out;
    }

    void capture_shader_created(bool pixel, const void* shader,
                                const DWORD* code)
    {
        if (!shader || !code)
            return;
        const size_t n = code_length(code);
        lock();
        Shader& s = g_shaders[pixel][shader];
        s.id = g_next_id[pixel]++;
        s.code.assign(code, code + n);
        unlock();
    }

    unsigned capture_shader_set(bool pixel, const void* shader)
    {
        if (!shader)
            return 0;
        lock();
        auto it = g_shaders[pixel].find(shader);
        unsigned id = 0;
        if (it != g_shaders[pixel].end())
        {
            id = it->second.id;
            if (g_file && !it->second.code.empty() &&
                g_saved[pixel].insert(id).second)
            {
                wchar_t dir[MAX_PATH]{}, path[MAX_PATH]{};
                capture_dir(dir);
                swprintf_s(path, L"%s\\%s_%u.bin", dir, pixel ? L"ps" : L"vs",
                           id);
                FILE* f = nullptr;
                if (_wfopen_s(&f, path, L"wb") == 0 && f)
                {
                    fwrite(it->second.code.data(), sizeof(DWORD),
                           it->second.code.size(), f);
                    fclose(f);
                }
            }
        }
        unlock();
        return id;
    }

    void capture_request()
    {
        g_requested = true;
    }

    void capture_frame_end()
    {
        ++g_frame;
        if (g_file)
        {
            fprintf(g_file, "=== end of frame %u (%u lines)\n", g_frame - 1,
                    g_lines);
            fclose(g_file);
            g_file = nullptr;
            log("capture: frame %u written (%u lines)", g_frame - 1, g_lines);
        }
        bool start = false;
        if (config().capture_frame > 0 && !g_auto_done &&
            g_frame >= (unsigned)config().capture_frame)
        {
            g_auto_done = true;
            start = true;
        }
        const bool key = config().capture_key && our_window_foreground() &&
                         (GetAsyncKeyState(VK_F4) & 0x8000) != 0;
        if ((key && !g_key_was) || g_requested)
            start = true;
        g_requested = false;
        g_key_was = key;
        if (!start)
            return;
        wchar_t dir[MAX_PATH]{}, path[MAX_PATH]{};
        capture_dir(dir);
        swprintf_s(path, L"%s\\frame_%u.txt", dir, g_frame);
        g_file = _wfsopen(path, L"w", _SH_DENYWR);
        g_lines = 0;
        if (g_file)
        {
            fprintf(g_file, "=== frame %u\n", g_frame);
            log("capture: recording frame %u", g_frame);
        }
    }
}
