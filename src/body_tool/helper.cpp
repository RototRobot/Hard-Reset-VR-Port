// Inside Hard Reset Redux, at its main menu: asks the game for the player's
// body and writes it down. The game reads its own files, nothing here opens
// them. Everything runs on the thread of the game's window.

#include "shared.h"

#include <cstdio>
#include <cstring>
#include <string>

using namespace hrvr_body;

namespace
{
    struct String { void* table; const char* text; };   // characters at text + 0x10
    struct Path { void* names; unsigned count, room; };

    // Where these are in the game, by its build.
    struct Game
    {
        DWORD stamp;
        void (*set_path)(Path*, const char*);                   // CPath::Set
        void* (*get_memory)(size_t, unsigned char);             // GMallocTagged
        String* (*make_string)(String*, const char*);
        // CFileSystem::GetRepoPath: the file of a texture (0) known by its
        // name. The name is given away.
        String* (*find_file)(void*, String*, int, String*);
        char* (*make_mesh)(void*, const Path*);                 // CAnimSkinnedMeshRes
        bool (*load_meta)(void*);
        bool (*load_skin)(void*);
        char* (*get_havok)(void*, const Path*, unsigned long long);
        bool (*load_texture)(void*, const char*, unsigned*, unsigned char**, void*);
        void *files, *havok, *render;
        const unsigned* meshes;                                 // how many are loaded
    };

    Game make(DWORD stamp, const uintptr_t (&a)[13])
    {
        Game g{ stamp };
        static_assert(sizeof(Game) == 8 + sizeof(a), "one address for each");
        memcpy((char*)&g + 8, a, sizeof(a));
        return g;
    }

    const Game kGames[] = {
        make(kGog, { 0x140071D2C, 0x14004BC20, 0x14004E534, 0x14005B4C0, 0x140208790, 0x14020CC20, 0x14020AEF0,
                     0x14020EEB0, 0x14013FDB0, 0x140D22BB0, 0x140D45DA0, 0x140D67CD0, 0x140D45E10 }),
        make(kSteam, { 0x140071D1C, 0x14004BC20, 0x14004E534, 0x14005B4AC, 0x14020E7C0, 0x140212C50, 0x140210F20,
                       0x140214EE0, 0x140140810, 0x140D2B3A0, 0x140D4E590, 0x140D704C0, 0x140D4E600 }) };
    const Game* g_game = nullptr;

    const char kMesh[] = "data/characters/player/player";
    const char kSkeleton[] = "data/characters/player/player_skeleton";
    const char* const kTextures[] = {
        "fletcher_01_a_d", "fletcher_01_a_n", "fletcher_01_a_s", "fletcher_01_a_e",
        "fletcher_head_01_a_d", "fletcher_head_01_a_n", "fletcher_head_01_a_s", "fletcher_head_01_a_e" };

    Share* g_share = nullptr;
    WNDPROC g_before = nullptr;
    UINT g_message = 0;

    template <class T> T at(const void* p, size_t offset) { return *(const T*)((const char*)p + offset); }

    void say(State state, const char* text)
    {
        strcpy_s(g_share->message, text);
        MemoryBarrier();
        g_share->state = state;
    }

    bool write(const wchar_t* name, const void* data, size_t size)
    {
        wchar_t path[MAX_PATH];
        swprintf_s(path, L"%s\\%s", g_share->folder, name);
        const HANDLE f = CreateFileW(path, GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, 0, nullptr);
        if (f == INVALID_HANDLE_VALUE)
            return false;
        DWORD done = 0;
        const bool ok = WriteFile(f, data, (DWORD)size, &done, nullptr) && done == size;
        CloseHandle(f);
        return ok;
    }

    // Null: all well.
    const char* mesh()
    {
        Path path{};
        g_game->set_path(&path, kMesh);
        void* const memory = g_game->get_memory(0xF0, 0x19);
        memset(memory, 0, 0xF0);
        const char* const res = g_game->make_mesh(memory, &path);
        if (!g_game->load_meta((void*)res) || !g_game->load_skin((void*)res))
            return "Redux did not give out the body's mesh.";

        Path bones_path{};
        g_game->set_path(&bones_path, kSkeleton);
        const char* const havok = g_game->get_havok(g_game->havok, &bones_path, 1);
        const char* const animations = havok ? at<const char*>(havok, 0x58) : nullptr;
        if (!animations || at<int>(animations, 0x18) < 1)
            return "Redux did not give out the body's skeleton.";
        const char* const skeleton = *at<const char* const*>(animations, 0x10);

        Header h{ kMagic, kVersion, at<unsigned>(res, 0x48), at<unsigned>(skeleton, 0x30),
                  at<unsigned>(res, 0x80), at<unsigned>(res, 0x7C) };
        if (!h.chunks || h.chunks > 64 || !h.bones || h.bones > 255 || h.bones != at<unsigned>(res, 0xD0) ||
            !h.vertices || h.vertices > 65535 || !h.indices || h.indices > 1000000 ||
            !at<void*>(res, 0xA0) || !at<void*>(res, 0xA8))
            return "The body in this Redux is not the one this tool knows.";

        std::string out((const char*)&h, sizeof(h));
        const char* const chunks = at<const char*>(res, 0x40);
        for (unsigned i = 0; i < h.chunks; ++i)
        {
            Chunk c{};
            c.first = at<unsigned>(chunks + i * 0x40, 0x2C);
            c.count = at<unsigned>(chunks + i * 0x40, 0x30) * 3;
            if (c.first + c.count > h.indices)
                return "The body in this Redux is not the one this tool knows.";
            const char* const text = at<const char*>(chunks + i * 0x40, 8);
            const char* const name = text ? at<const char*>(text, 0x10) : nullptr;
            if (!name)
                return "Redux did not give out the body's materials.";
            const char* last = name;
            for (const char* p = name; *p; ++p)
                if (*p == '/' || *p == '\\')
                    last = p + 1;
            strncpy_s(c.material, last, _TRUNCATE);
            out.append((const char*)&c, sizeof(c));
        }
        const char* const bones = at<const char*>(skeleton, 0x28);
        const short* const parents = at<const short*>(skeleton, 0x18);
        const float* const rest = at<const float*>(skeleton, 0x38);
        const float* const bind = at<const float*>(res, 0xC8);
        for (unsigned i = 0; i < h.bones; ++i)
        {
            Bone b{};
            strncpy_s(b.name, (const char*)(at<uintptr_t>(bones, i * 16) & ~uintptr_t(1)), _TRUNCATE);
            b.parent = parents[i];
            memcpy(b.move, rest + i * 12, 48);
            memcpy(b.bind, bind + i * 16, 64);
            out.append((const char*)&b, sizeof(b));
        }
        out.append(at<const char*>(res, 0xA0), h.vertices * kVertexSize);
        out.append(at<const char*>(res, 0xA8), h.indices * 2);
        return write(L"body.bin", out.data(), out.size()) ? nullptr : "The files could not be written.";
    }

    const char* textures()
    {
        for (const char* name : kTextures)
        {
            String asked{}, file{};
            g_game->make_string(&asked, name);
            g_game->find_file(g_game->files, &file, 0, &asked);
            const char* const path = file.text ? at<const char*>(file.text, 0x10) : nullptr;
            unsigned size = 0;
            unsigned char* data = nullptr;
            if (!path || !g_game->load_texture(g_game->render, path, &size, &data, nullptr) || size < 128 || memcmp(data, "DDS ", 4))
                return "Redux did not give out the body's textures.";
            wchar_t wide[128];
            swprintf_s(wide, L"%S.dds", name);
            if (!write(wide, data, size))
                return "The files could not be written.";
        }
        return nullptr;
    }

    int note(const EXCEPTION_POINTERS* e, char (&text)[256])
    {
        const EXCEPTION_RECORD& r = *e->ExceptionRecord;
        char* const here = (char*)GetModuleHandleW(nullptr);
        sprintf_s(text, "Redux stopped while the body was read (%08lX at %p, helper at %p, game at %p).",
                  r.ExceptionCode, r.ExceptionAddress, (void*)&note, here);
        return EXCEPTION_EXECUTE_HANDLER;
    }

    void work()
    {
        static char crash[256];
        const char* wrong = nullptr;
        __try
        {
            wrong = textures();
            if (!wrong)
                wrong = mesh();     // last: with it the set is complete
        }
        __except (note(GetExceptionInformation(), crash))
        {
            wrong = crash;
        }
        say(wrong ? Failed : Done, wrong ? wrong : "");
    }

    LRESULT CALLBACK window(HWND w, UINT message, WPARAM a, LPARAM b)
    {
        if (message == g_message)
        {
            if (g_share->state == Waiting)
            {
                say(Working, "");
                work();
            }
            return 0;
        }
        return CallWindowProcA(g_before, w, message, a, b);
    }

    BOOL CALLBACK find(HWND w, LPARAM out)
    {
        DWORD pid = 0;
        GetWindowThreadProcessId(w, &pid);
        RECT r{};
        GetClientRect(w, &r);
        if (pid != GetCurrentProcessId() || !IsWindowVisible(w) || r.right < 320)
            return TRUE;
        *(HWND*)out = w;
        return FALSE;
    }

    DWORD WINAPI wait(void*)
    {
        const char* const exe = (const char*)GetModuleHandleW(nullptr);
        const auto nt = (const IMAGE_NT_HEADERS64*)(exe + at<LONG>(exe, 0x3C));
        for (const Game& g : kGames)
            if (g.stamp == nt->FileHeader.TimeDateStamp)
                g_game = &g;
        if (exe != (const char*)0x140000000 || !g_game)
        {
            say(Failed, "This is another version of Hard Reset Redux than the one this tool knows.");
            return 0;
        }
        // The menu shows a machine with a mesh of its own: with that loaded
        // the game is up.
        HWND w = nullptr;
        for (int i = 0; i < 900 && !(*g_game->meshes && w); ++i)
        {
            Sleep(100);
            EnumWindows(find, (LPARAM)&w);
        }
        if (!w || !*g_game->meshes)
        {
            say(Failed, "Redux did not reach its main menu.");
            return 0;
        }
        Sleep(1500);
        g_message = RegisterWindowMessageW(L"hrvr_get_body");
        g_before = (WNDPROC)SetWindowLongPtrA(w, GWLP_WNDPROC, (LONG_PTR)window);
        PostMessageA(w, g_message, 0, 0);
        return 0;
    }
}

BOOL WINAPI DllMain(HINSTANCE module, DWORD reason, void*)
{
    if (reason == DLL_PROCESS_ATTACH)
    {
        DisableThreadLibraryCalls(module);
        const HANDLE map = OpenFileMappingW(FILE_MAP_ALL_ACCESS, FALSE, kShareName);
        g_share = map ? (Share*)MapViewOfFile(map, FILE_MAP_ALL_ACCESS, 0, 0, sizeof(Share)) : nullptr;
        if (!g_share)
            return FALSE;
        CloseHandle(CreateThread(nullptr, 0, wait, nullptr, 0, nullptr));
    }
    return TRUE;
}
