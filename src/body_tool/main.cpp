// hrvr_get_body.exe: fetches the player's body for the original Hard Reset
// from the player's own Hard Reset Redux. It starts Redux, a helper asks the
// game for the body at the main menu, and Redux is closed again. Nothing in
// Redux's folder is changed.
//
//   hrvr_get_body.exe [--redux FOLDER] [--quiet]

#include "shared.h"

#include <commctrl.h>
#include <shellapi.h>
#include <shobjidl.h>
#include <tlhelp32.h>

#include <cstdio>
#include <cstring>
#include <fstream>
#include <string>
#include <vector>

#pragma comment(linker, "\"/manifestdependency:type='win32' name='Microsoft.Windows.Common-Controls' version='6.0.0.0' processorArchitecture='*' publicKeyToken='6595b64144ccf1df' language='*'\"")

using namespace hrvr_body;

namespace
{
    const wchar_t kTitle[] = L"Hard Reset VR: body from Redux";
    const wchar_t kExe[] = L"\\hr.x64.exe";

    std::wstring g_redux, g_helper, g_body;
    Share* g_share = nullptr;
    volatile LONG g_stop = 0, g_over = 0;
    std::wstring g_wrong;           // empty: it worked
    bool g_quiet = false;

    bool there(const std::wstring& path) { return GetFileAttributesW(path.c_str()) != INVALID_FILE_ATTRIBUTES; }

    std::wstring registry(HKEY root, const wchar_t* key, const wchar_t* value)
    {
        wchar_t text[MAX_PATH]{};
        DWORD size = sizeof(text) - 2;
        return RegGetValueW(root, key, value, RRF_RT_REG_SZ, nullptr, text, &size) ? L"" : text;
    }

    std::wstring wide(const std::string& s)
    {
        wchar_t out[1024]{};
        MultiByteToWideChar(CP_UTF8, 0, s.c_str(), -1, out, 1023);
        return out;
    }

    // Where GOG and Steam say it is; empty if nowhere.
    std::wstring find_redux()
    {
        std::vector<std::wstring> tries{
            registry(HKEY_LOCAL_MACHINE, L"SOFTWARE\\WOW6432Node\\GOG.com\\Games\\1459790972", L"path") };
        const std::wstring steam = registry(HKEY_CURRENT_USER, L"SOFTWARE\\Valve\\Steam", L"SteamPath");
        if (!steam.empty())
        {
            const std::wstring in = L"\\steamapps\\common\\Hard Reset Redux";
            tries.push_back(steam + in);
            std::ifstream list(steam + L"\\steamapps\\libraryfolders.vdf");
            for (std::string line; std::getline(list, line);)
            {
                const size_t key = line.find("\"path\"");
                if (key == std::string::npos)
                    continue;
                const size_t a = line.find('"', key + 6), b = line.rfind('"');
                if (a == std::string::npos || b <= a)
                    continue;
                std::string p;
                for (size_t i = a + 1; i < b; ++i)
                {
                    p += line[i];
                    if (line[i] == '\\' && line[i + 1] == '\\')
                        ++i;
                }
                tries.push_back(wide(p) + in);
            }
        }
        for (std::wstring& t : tries)
        {
            for (wchar_t& c : t)
                if (c == L'/')
                    c = L'\\';
            if (!t.empty() && there(t + kExe))
                return t;
        }
        return L"";
    }

    std::wstring pick_folder()
    {
        std::wstring out;
        IFileOpenDialog* dialog = nullptr;
        if (FAILED(CoCreateInstance(CLSID_FileOpenDialog, nullptr, CLSCTX_ALL, IID_PPV_ARGS(&dialog))))
            return out;
        dialog->SetOptions(FOS_PICKFOLDERS | FOS_FORCEFILESYSTEM | FOS_PATHMUSTEXIST);
        dialog->SetTitle(L"The folder Hard Reset Redux is installed in");
        IShellItem* item = nullptr;
        if (SUCCEEDED(dialog->Show(nullptr)) && SUCCEEDED(dialog->GetResult(&item)))
        {
            wchar_t* path = nullptr;
            if (SUCCEEDED(item->GetDisplayName(SIGDN_FILESYSPATH, &path)))
            {
                out = path;
                CoTaskMemFree(path);
            }
            item->Release();
        }
        dialog->Release();
        return out;
    }

    int ask(const std::wstring& head, const std::wstring& text, PCWSTR icon,
            const TASKDIALOG_BUTTON* buttons = nullptr, int count = 0)
    {
        if (g_quiet)
        {
            fwprintf(stderr, L"%s %s\n", head.c_str(), text.c_str());
            return 0;
        }
        TASKDIALOGCONFIG c{ sizeof(c) };
        c.dwFlags = TDF_ALLOW_DIALOG_CANCELLATION | TDF_SIZE_TO_CONTENT | (count ? TDF_USE_COMMAND_LINKS : 0);
        c.dwCommonButtons = count ? TDCBF_CANCEL_BUTTON : TDCBF_CLOSE_BUTTON;
        c.pszWindowTitle = kTitle;
        c.pszMainIcon = icon;
        c.pszMainInstruction = head.c_str();
        c.pszContent = text.c_str();
        c.pButtons = buttons;
        c.cButtons = count;
        int pressed = 0;
        TaskDialogIndirect(&c, &pressed, nullptr, nullptr);
        return pressed;
    }

    // Redux from that very folder, or 0. Steam may start it anew under
    // another number, so the one started here is not always the one to find.
    DWORD running()
    {
        DWORD found = 0;
        const HANDLE list = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
        PROCESSENTRY32W e{ sizeof(e) };
        for (BOOL more = Process32FirstW(list, &e); more && !found; more = Process32NextW(list, &e))
            if (!_wcsicmp(e.szExeFile, kExe + 1))
                if (const HANDLE p = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, e.th32ProcessID))
                {
                    wchar_t path[MAX_PATH]{};
                    DWORD size = MAX_PATH;
                    if (QueryFullProcessImageNameW(p, 0, path, &size) && !_wcsicmp(path, (g_redux + kExe).c_str()))
                        found = e.th32ProcessID;
                    CloseHandle(p);
                }
        CloseHandle(list);
        return found;
    }

    bool known_version()
    {
        std::ifstream f(g_redux + kExe, std::ios::binary);
        LONG nt = 0;
        DWORD stamp = 0;
        f.seekg(0x3C).read((char*)&nt, 4);
        f.seekg(nt + 8).read((char*)&stamp, 4);
        return f && (stamp == kGog || stamp == kSteam);
    }

    BOOL CALLBACK has_window(HWND w, LPARAM pid)
    {
        DWORD p = 0;
        GetWindowThreadProcessId(w, &p);
        return !(p == (DWORD)pid && IsWindowVisible(w));
    }

    bool put_helper_in(HANDLE game)
    {
        const size_t size = (g_helper.size() + 1) * sizeof(wchar_t);
        void* const there = VirtualAllocEx(game, nullptr, size, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
        if (!there || !WriteProcessMemory(game, there, g_helper.c_str(), size, nullptr))
            return false;
        const auto load = (LPTHREAD_START_ROUTINE)GetProcAddress(GetModuleHandleW(L"kernel32.dll"), "LoadLibraryW");
        const HANDLE t = CreateRemoteThread(game, nullptr, 0, load, there, 0, nullptr);
        if (!t)
            return false;
        WaitForSingleObject(t, 15000);
        DWORD module = 0;
        GetExitCodeThread(t, &module);
        CloseHandle(t);
        return module && module != STILL_ACTIVE;
    }

    std::wstring fetch()
    {
        STARTUPINFOW si{ sizeof(si) };
        PROCESS_INFORMATION pi{};
        SetEnvironmentVariableW(L"HRVR_OFF", L"1");     // for the VR mod, if it is there too
        // Steam's version would have Steam start it anew, with questions and
        // its own launcher. Told which game it is, it goes on as it is; Steam
        // still has to run and to know the game as the player's.
        if (there(g_redux + L"\\steam_api64.dll"))
        {
            SetEnvironmentVariableW(L"SteamAppId", L"407810");
            SetEnvironmentVariableW(L"SteamGameId", L"407810");
        }
        std::wstring line = L"\"" + g_redux + kExe + L"\"";
        if (!CreateProcessW((g_redux + kExe).c_str(), &line[0], nullptr, nullptr, FALSE, 0, nullptr,
                            g_redux.c_str(), &si, &pi))
            return L"Hard Reset Redux could not be started.";
        CloseHandle(pi.hThread);
        CloseHandle(pi.hProcess);

        const wchar_t* wrong = L"Hard Reset Redux did not open. With the Steam version, Steam has to be running and signed in. If Redux still does not open, start it once from Steam yourself.";
        HANDLE game = nullptr;
        int gone = 0;
        for (int i = 0; i < 600 && !game && !g_stop; ++i)
        {
            Sleep(200);
            const DWORD pid = running();
            gone = pid ? 0 : gone + 1;
            if (gone > 100)     // 20 s: it closed again, or Steam has a question
                break;
            if (pid && !EnumWindows(has_window, pid))
                game = OpenProcess(PROCESS_ALL_ACCESS, FALSE, pid);
        }
        if (game)
        {
            wrong = L"The helper could not be started inside Redux. An antivirus program may have stopped it.";
            if (!g_stop && put_helper_in(game))
            {
                wrong = L"Hard Reset Redux took too long.";
                for (int i = 0; i < 1200 && g_share->state < Done && !g_stop; ++i)
                    if (WaitForSingleObject(game, 100) == WAIT_OBJECT_0)
                    {
                        wrong = L"Hard Reset Redux was closed before the body was read.";
                        break;
                    }
            }
            // At the menu there is nothing to lose.
            TerminateProcess(game, 0);
            WaitForSingleObject(game, 5000);
            CloseHandle(game);
        }
        if (g_stop)
            return L"Stopped.";
        if (g_share->state == Failed)
            return wide(g_share->message);
        return g_share->state == Done ? L"" : wrong;
    }

    DWORD WINAPI worker(void*)
    {
        g_wrong = fetch();
        g_over = 1;
        return 0;
    }

    HRESULT CALLBACK progress(HWND w, UINT what, WPARAM p, LPARAM, LONG_PTR)
    {
        if (what == TDN_CREATED)
            SendMessageW(w, TDM_SET_PROGRESS_BAR_MARQUEE, TRUE, 0);
        if (what == TDN_TIMER && g_over)
            EndDialog(w, IDOK);
        if (what == TDN_BUTTON_CLICKED && p == IDCANCEL)
        {
            g_stop = 1;
            return g_over ? S_OK : S_FALSE;     // the worker closes Redux first
        }
        return S_OK;
    }

    int finish(const std::wstring& wrong)
    {
        if (!wrong.empty())
        {
            ask(L"The body was not fetched.", wrong, TD_ERROR_ICON);
            return 1;
        }
        ask(L"Done.", L"The body from Hard Reset Redux is in\n" + g_body, TD_INFORMATION_ICON);
        return 0;
    }
}

int WINAPI wWinMain(HINSTANCE, HINSTANCE, PWSTR, int)
{
    CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    int n = 0;
    wchar_t** const args = CommandLineToArgvW(GetCommandLineW(), &n);
    for (int i = 1; i < n; ++i)
        if (!wcscmp(args[i], L"--quiet"))
            g_quiet = true;
        else if (!wcscmp(args[i], L"--redux") && i + 1 < n)
            g_redux = args[++i];

    wchar_t own[MAX_PATH]{};
    GetModuleFileNameW(nullptr, own, MAX_PATH);
    *wcsrchr(own, L'\\') = 0;
    const std::wstring here = own;
    g_helper = here + L"\\HardResetVR\\hrvr_body_helper.dll";
    g_body = here + L"\\HardResetVR\\body";
    if (!there(g_helper) || !there(here + L"\\hardreset.exe"))
        return finish(L"This program belongs in the folder of the original Hard Reset, with the rest of the VR mod. "
                      L"Please extract the whole zip there.");

    if (g_redux.empty())
        g_redux = find_redux();
    while (!g_quiet)
    {
        const bool good = !g_redux.empty() && there(g_redux + kExe);
        const TASKDIALOG_BUTTON buttons[] = {
            { 101, L"Fetch the body\nRedux opens for a moment and closes by itself. Please leave it alone meanwhile." },
            { 102, L"Choose the Redux folder" } };
        const int pressed = ask(
            good ? L"Hard Reset Redux is here:" : L"Where is Hard Reset Redux installed?",
            good ? g_redux + L"\n\nThis copies the player's body from your own Redux, to be seen in the original "
                             L"Hard Reset. Nothing in Redux is changed."
                 : L"It was not found by itself. The right folder has hr.x64.exe in it.",
            good ? TD_INFORMATION_ICON : TD_WARNING_ICON, good ? buttons : buttons + 1, good ? 2 : 1);
        if (pressed == 101)
            break;
        if (pressed != 102)
            return 2;
        const std::wstring chosen = pick_folder();
        if (!chosen.empty())
            g_redux = chosen;
    }
    if (!there(g_redux + kExe))
        return finish(L"There is no hr.x64.exe in " + g_redux);
    if (!known_version())
        return finish(L"This is another version of Hard Reset Redux than the one this tool knows.");
    if (running())
        return finish(L"Hard Reset Redux is running. Please quit it first.");
    CreateDirectoryW(g_body.c_str(), nullptr);
    // Gone until the new one is complete, so a half set is never used.
    DeleteFileW((g_body + L"\\body.bin").c_str());
    const std::wstring probe = g_body + L"\\test.tmp";
    const HANDLE f = CreateFileW(probe.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_FLAG_DELETE_ON_CLOSE, nullptr);
    if (f == INVALID_HANDLE_VALUE)
        return finish(L"Nothing can be written to\n" + g_body);
    CloseHandle(f);

    const HANDLE map = CreateFileMappingW(INVALID_HANDLE_VALUE, nullptr, PAGE_READWRITE, 0, sizeof(Share), kShareName);
    const bool second = GetLastError() == ERROR_ALREADY_EXISTS;
    g_share = map ? (Share*)MapViewOfFile(map, FILE_MAP_ALL_ACCESS, 0, 0, sizeof(Share)) : nullptr;
    if (!g_share || second || g_body.size() >= MAX_PATH)
        return finish(L"This tool is already running.");
    wcscpy_s(g_share->folder, g_body.c_str());

    const HANDLE thread = CreateThread(nullptr, 0, worker, nullptr, 0, nullptr);
    if (!g_quiet)
    {
        TASKDIALOGCONFIG c{ sizeof(c) };
        c.dwFlags = TDF_SHOW_MARQUEE_PROGRESS_BAR | TDF_CALLBACK_TIMER | TDF_ALLOW_DIALOG_CANCELLATION;
        c.dwCommonButtons = TDCBF_CANCEL_BUTTON;
        c.pszWindowTitle = kTitle;
        c.pszMainInstruction = L"Fetching the body from Redux...";
        c.pszContent = L"Redux opens, goes to its main menu and closes by itself.";
        c.pfCallback = progress;
        TaskDialogIndirect(&c, nullptr, nullptr, nullptr);
    }
    WaitForSingleObject(thread, INFINITE);
    return finish(g_wrong);
}
