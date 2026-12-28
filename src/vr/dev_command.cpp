#include "dev_command.h"
#include "camera.h"

#include "../common/config.h"
#include "../common/log.h"

#include <windows.h>
#include <cstdarg>
#include <cstdio>
#include <cstring>

namespace hrvr
{
    namespace
    {
        SRWLOCK g_lock = SRWLOCK_INIT;
        char g_line[256]{};
        volatile LONG g_weapons = 0;    // 1 = give all, 2 = put back
        volatile LONG g_since = 0;      // when it last was not play
        volatile LONG g_loaded = 1;     // a level was loaded since

        const char kOwned[] = "hrvr_owned", kBack[] = "weapons put back";

        void keep_owned(const char* list)
        {
            Config& c = config_edit();
            if (c.weapons_before[0])
                return;                 // given again, after a load
            strncpy_s(c.weapons_before, list, _TRUNCATE);
            wchar_t wide[_countof(c.weapons_before)]{};
            MultiByteToWideChar(CP_ACP, 0, c.weapons_before, -1, wide, _countof(wide));
            config_save(L"developer", L"weapons_before", wide);
        }

        void __cdecl script_print(void*, const char* format, ...)
        {
            char line[1024];
            va_list args;
            va_start(args, format);
            _vsnprintf_s(line, _TRUNCATE, format, args);
            va_end(args);
            if (strncmp(line, kOwned, sizeof(kOwned) - 1) == 0)
                keep_owned(line + sizeof(kOwned) - 1);
            if (strcmp(line, kBack) == 0)
            {
                config_edit().weapons_before[0] = 0;
                config_save(L"developer", L"weapons_before", L"");
            }
            log("script: %s", line);
        }

        // The script machine's print function, in its shared state.
        void listen()
        {
            BYTE* const vm = *(BYTE**)0x00ADDEDC;
            if (vm)
                *(void**)(*(BYTE**)(vm + 0x78) + 0xA0) = (void*)&script_print;
        }

        // The game's own `sqrun` takes a file from its debug folder; it is
        // there only while it runs.
        void run_script(const char* text, void (*run)(const char* line))
        {
            static const wchar_t* const kFolders[] = { L"data\\scriptsbin",
                L"data\\scriptsbin\\gameplay", L"data\\scriptsbin\\gameplay\\debug" };
            wchar_t path[MAX_PATH];
            for (const wchar_t* f : kFolders)
            {
                swprintf_s(path, L"%s%s", exe_dir(), f);
                CreateDirectoryW(path, nullptr);
            }
            wcscat_s(path, L"\\hrvr_dev.nut");
            FILE* f = nullptr;
            if (_wfopen_s(&f, path, L"wb") == 0 && f)
            {
                fputs(text, f);
                fclose(f);
                listen();
                run("sqrun hrvr_dev");
                DeleteFileW(path);
            }
            else
                log("dev: cannot write the script (error %lu)", GetLastError());
            for (int i = 2; i >= 0; --i)    // stay when they hold anything else
            {
                swprintf_s(path, L"%s%s", exe_dir(), kFolders[i]);
                RemoveDirectoryW(path);
            }
        }

        void weapons(bool give, void (*run)(const char* line))
        {
            char text[2048];
            if (give)
                strcpy_s(text,
                    "try {\nlocal had = \"\";\n"
                    "foreach (k, v in q_World.GetPC().qm_Template.Upgrades)\n{\n"
                    "  if (v.Group == \"kin\" || v.Group == \"el\")\n  {\n"
                    "    if (v.Active) { had = had + \" \" + k; }\n"
                    "    v.Active = true;\n  }\n}\n"
                    "print(\"hrvr_owned\" + had + \" .\");\n"
                    "} catch (e) { print(\"no player\"); }\n");
            else
                sprintf_s(text,
                    "try {\nlocal had = \" %s \";\n"
                    "foreach (k, v in q_World.GetPC().qm_Template.Upgrades)\n{\n"
                    "  if (v.Group == \"kin\" || v.Group == \"el\")\n  {\n"
                    "    v.Active = had.find(\" \" + k + \" \") != null;\n  }\n}\n"
                    "print(\"weapons put back\");\n"
                    "} catch (e) { print(\"no player\"); }\n", config().weapons_before);
            run_script(text, run);
        }
    }

    void dev_queue(const char* line)
    {
        AcquireSRWLockExclusive(&g_lock);
        strncpy_s(g_line, line, _TRUNCATE);
        ReleaseSRWLockExclusive(&g_lock);
    }

    void dev_all_weapons(bool on) { g_weapons = on ? 1 : 2; }

    void dev_watch()
    {
        const DWORD now = GetTickCount();
        if (camera_loading())
            g_loaded = 1;
        if (!camera_in_game() || camera_loading())
            g_since = (LONG)now;
        static DWORD last = 0;
        if (!config().command_file || now - last < 100)
            return;
        last = now;
        wchar_t path[MAX_PATH];
        swprintf_s(path, L"%shrvr_command.txt", exe_dir());
        FILE* f = nullptr;
        if (GetFileAttributesW(path) == INVALID_FILE_ATTRIBUTES ||
            _wfopen_s(&f, path, L"r") || !f)
            return;
        char line[sizeof(g_line)]{};
        fgets(line, sizeof(line), f);
        fclose(f);
        DeleteFileW(path);
        line[strcspn(line, "\r\n")] = 0;
        float x, y, z, a, t = 0;
        int b = 0;
        if (sscanf_s(line, "point %f %f", &x, &y) == 2)
        {
            config_edit().fake_point_x = x;
            config_edit().fake_point_y = y;
        }
        else if (sscanf_s(line, "gun %f %f %f %d", &x, &y, &a, &b) >= 3)
        {
            config_edit().fake_hand_yaw = x;
            config_edit().fake_hand_pitch = y;
            config_edit().fake_trigger = a;
            config_edit().fake_gun_secondary = b != 0;
        }
        else if (sscanf_s(line, "off %f %f %f %f %d %f", &x, &y, &z, &a, &b, &t) >= 4)
        {
            Config& c = config_edit();
            c.fake_off_on = true;
            c.fake_off[0] = x;
            c.fake_off[1] = y;
            c.fake_off[2] = z;
            c.fake_grip = a;
            c.fake_off_primary = b != 0;
            c.fake_off_trigger = t;
        }
        else if (sscanf_s(line, "look %f %f %f", &x, &(y = 0), &(z = 0)) >= 1)
        {
            config_edit().fake_yaw = x;
            config_edit().fake_down = y;
            config_edit().fake_lift = z;
        }
        else if (sscanf_s(line, "head %f %f", &x, &z) == 2)
        {
            config_edit().fake_head[0] = x;
            config_edit().fake_head[1] = z;
        }
        else if (strcmp(line, "reload") == 0)
            load_config();
        else
            dev_queue(line);
    }

    void dev_command_frame(void (*run)(const char* line))
    {
        // Leaving a level looks like play for a frame with no player in it,
        // and a script error there ends the game: only after a second of it.
        if (!camera_in_game() || camera_loading() ||
            GetTickCount() - (DWORD)g_since < 1000)
            return;
        // A load brings back what that save had: give them again.
        if (InterlockedExchange(&g_loaded, 0) && config().weapons_before[0] &&
            config().test_menu)
            InterlockedCompareExchange(&g_weapons, 1, 0);
        if (const LONG w = InterlockedExchange(&g_weapons, 0))
            weapons(w == 1, run);
        char line[sizeof(g_line)]{};
        AcquireSRWLockExclusive(&g_lock);
        strcpy_s(line, g_line);
        g_line[0] = 0;
        ReleaseSRWLockExclusive(&g_lock);
        if (!line[0])
            return;
        listen();
        log("command: %s", line);
        if (strncmp(line, "all_weapons ", 12) == 0)
            dev_all_weapons(line[12] == '1');
        else if (strncmp(line, "script ", 7) == 0)
        {
            char text[sizeof(line) + 64];
            sprintf_s(text, "try {\n%s\n} catch (e) { print(e); }\n", line + 7);
            run_script(text, run);
        }
        else
            run(line);
    }
}
