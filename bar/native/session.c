// Hall in place of Explorer: ending Explorer and starting it again, the two parts that then run, and what Explorer does when the user signs in.
#include "host.h"
#include <process.h>
#include <shellapi.h>
#include <shlobj.h>
#include <shlwapi.h>
#include <tlhelp32.h>

#ifndef WINLOGON // the test has its own
#define WINLOGON L"Software\\Microsoft\\Windows NT\\CurrentVersion\\Winlogon"
#define EXPLORER L"Software\\Microsoft\\Windows\\CurrentVersion\\Explorer\\SessionInfo\\"
#define RUN_ONCE L"Software\\Microsoft\\Windows\\CurrentVersion\\RunOnce"
#endif
#ifndef TAB_WAIT
#define TAB_WAIT 15000 // ms
#endif

enum { BAR, DESKTOP, PARTS };

static HANDLE parts[PARTS];
static ULONGLONG begun[PARTS];
static bool signing_in;

static void own_line(const wchar_t *arguments, wchar_t *out) {
    wchar_t self[MAX_PATH];
    GetModuleFileNameW(nullptr, self, MAX_PATH);
    swprintf(out, MAX_PATH + 32, L"\"%ls\" %ls", self, arguments);
}

static HANDLE run(wchar_t *line, const wchar_t *folder) {
    STARTUPINFOW si = { sizeof si };
    PROCESS_INFORMATION pi;
    if (!CreateProcessW(nullptr, line, nullptr, nullptr, FALSE, 0, nullptr, folder, &si, &pi)) return nullptr;
    CloseHandle(pi.hThread);
    AllowSetForegroundWindow(pi.dwProcessId);
    return pi.hProcess;
}

static bool in_session(DWORD pid) {
    DWORD own = 0, its = 0;
    return ProcessIdToSessionId(GetCurrentProcessId(), &own) && ProcessIdToSessionId(pid, &its) && own == its;
}

// Whether a program called `name` runs in this session. Adds the whole paths of all of them to `paths`, one per line.
static bool running(const wchar_t *name, wchar_t *paths, size_t cap) {
    PROCESSENTRY32W p = { .dwSize = sizeof p };
    HANDLE all = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    bool found = false;
    if (all == INVALID_HANDLE_VALUE) return false;
    for (BOOL more = Process32FirstW(all, &p); more; more = Process32NextW(all, &p)) {
        if (!in_session(p.th32ProcessID)) continue;
        if (name && !wcsicmp(p.szExeFile, name)) found = true;
        if (!paths) continue;
        wchar_t path[MAX_PATH];
        process_path(p.th32ProcessID, path, MAX_PATH);
        if (path[0] && wcslen(paths) + wcslen(path) + 2 < cap) { wcscat(paths, path); wcscat(paths, L"\n"); }
    }
    CloseHandle(all);
    return found;
}

// ---------------------------------------------------------------- what Windows starts at sign-in

// 1 makes Hall the shell of this user from the next sign-in, 0 leaves that to Explorer, -1 only asks.
bool wb_shell_entry(int32_t want) {
    wchar_t line[MAX_PATH + 32], now[MAX_PATH + 32] = L"";
    DWORD size = sizeof now;
    own_line(L"--shell", line);
    if (want == 1) RegSetKeyValueW(HKEY_CURRENT_USER, WINLOGON, L"Shell", REG_SZ, line, (DWORD)(wcslen(line) + 1) * 2);
    RegGetValueW(HKEY_CURRENT_USER, WINLOGON, L"Shell", RRF_RT_REG_SZ, nullptr, now, &size);
    bool ours = !wcsicmp(now, line);
    if (want == 0 && ours) return RegDeleteKeyValueW(HKEY_CURRENT_USER, WINLOGON, L"Shell") != ERROR_SUCCESS;
    return ours;
}

// Explorer leaves these marks so that it runs the sign-in programs once per session. True: the mark was there.
static bool mark(const wchar_t *name, bool set) {
    wchar_t key[200];
    DWORD session = 0;
    HKEY k;
    ProcessIdToSessionId(GetCurrentProcessId(), &session);
    swprintf(key, 200, L"%ls%lu\\%ls", EXPLORER, session, name);
    bool there = !RegOpenKeyExW(HKEY_CURRENT_USER, key, 0, KEY_READ, &k);
    if (there) RegCloseKey(k);
    // Gone when the user signs out, as Explorer's own.
    else if (set && !RegCreateKeyExW(HKEY_CURRENT_USER, key, 0, nullptr, REG_OPTION_VOLATILE, KEY_WRITE, nullptr, &k, nullptr)) RegCloseKey(k);
    return there;
}

static bool is_file(const wchar_t *path) {
    DWORD a = GetFileAttributesW(path);
    return a != INVALID_FILE_ATTRIBUTES && !(a & FILE_ATTRIBUTE_DIRECTORY);
}

// The program file of a command line. Without quotation marks it ends at the first space where there is such a file.
static void program_of(const wchar_t *command, wchar_t *out) {
    wchar_t *end, with[MAX_PATH + 8];
    while (*command == L' ') command++;
    lstrcpynW(out, *command == L'"' ? command + 1 : command, MAX_PATH);
    if (*command == L'"') {
        if ((end = wcschr(out, L'"'))) *end = 0;
        return;
    }
    for (end = out; (end = wcschr(end, L' ')); end++) {
        *end = 0;
        if (is_file(out)) return;
        swprintf(with, MAX_PATH + 8, L"%ls.exe", out);
        if (is_file(with)) { lstrcpynW(out, with, MAX_PATH); return; }
        *end = L' ';
    }
    if (!is_file(out) && (end = wcschr(out, L' '))) *end = 0;
}

static void target_of(const wchar_t *link, wchar_t *out) {
    IShellLinkW *l = nullptr;
    IPersistFile *f = nullptr;
    out[0] = 0;
    if (FAILED(CoCreateInstance(&CLSID_ShellLink, nullptr, CLSCTX_INPROC_SERVER, &IID_IShellLinkW, (void **)&l))) return;
    if (SUCCEEDED(IShellLinkW_QueryInterface(l, &IID_IPersistFile, (void **)&f))) {
        if (SUCCEEDED(IPersistFile_Load(f, link, STGM_READ))) IShellLinkW_GetPath(l, out, MAX_PATH, nullptr, 0);
        IPersistFile_Release(f);
    }
    IShellLinkW_Release(l);
}

// True when a program is to be left alone: it is Hall itself, or it ran before any sign-in program was started.
// That a program which opens other files runs says nothing about those.
static bool already_runs(const wchar_t *program, const wchar_t *paths) {
    static const wchar_t *const hosts[] = { L"cmd.exe", L"powershell.exe", L"pwsh.exe", L"rundll32.exe", L"wscript.exe", L"cscript.exe", L"mshta.exe", L"explorer.exe" };
    wchar_t self[MAX_PATH];
    size_t n = wcslen(program);
    GetModuleFileNameW(nullptr, self, MAX_PATH);
    if (!wcsicmp(program, self)) return true;
    for (int i = 0; i < 8; i++) if (!wcsicmp(PathFindFileNameW(program), hosts[i])) return false;
    for (const wchar_t *p = paths, *end; n && (end = wcschr(p, L'\n')); p = end + 1)
        if ((size_t)(end - p) == n && !wcsnicmp(p, program, n)) return true;
    return false;
}

static void start(const wchar_t *command, bool file) {
    wchar_t line[2048], folder[MAX_PATH] = L"", program[MAX_PATH];
    if (file) { ShellExecuteW(nullptr, nullptr, command, nullptr, nullptr, SW_SHOWNORMAL); return; }
    ExpandEnvironmentStringsW(command, line, 2048);
    GetEnvironmentVariableW(L"USERPROFILE", folder, MAX_PATH);
    HANDLE p = run(line, folder[0] ? folder : nullptr);
    if (p) { CloseHandle(p); return; }
    // A name that only Windows' list of programs knows, or a program that asks for more rights.
    ExpandEnvironmentStringsW(command, line, 2048);
    program_of(line, program);
    SHELLEXECUTEINFOW go = { .cbSize = sizeof go, .fMask = SEE_MASK_FLAG_NO_UI, .lpFile = program, .lpParameters = PathGetArgsW(line), .nShow = SW_SHOWNORMAL };
    ShellExecuteExW(&go);
}

// An entry goes before its program starts, so that one which fails is not tried again. An exclamation mark asks for the other order.
static void run_once(void (*go)(const wchar_t *, bool)) {
    HKEY key;
    if (RegOpenKeyExW(HKEY_CURRENT_USER, RUN_ONCE, 0, KEY_READ | KEY_SET_VALUE, &key)) return;
    for (int i = 0; i < 64; i++) {
        wchar_t name[256], command[2048] = L"";
        DWORD n = 256, size = sizeof command - 2;
        if (RegEnumValueW(key, 0, name, &n, nullptr, nullptr, (BYTE *)command, &size)) break;
        if (*name == L'!') go(command, false);
        if (RegDeleteValueW(key, name)) break;
        if (*name != L'!') go(command, false);
    }
    RegCloseKey(key);
}

static unsigned __stdcall sign_in(void *) {
    enum { ROOM_FOR_PATHS = 1 << 17 };
    wchar_t *paths = text_room(ROOM_FOR_PATHS), program[MAX_PATH], line[2048];
    CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE);
    // Should Windows start some of them by itself, they are there by then and not started twice.
    Sleep(3000);
    for (int i = 0; i < 60 && running(L"runonce.exe", nullptr, 0); i++) Sleep(500);
    if (!mark(L"RunStuffHasBeenRun", true)) {
        mark(L"StartupHasBeenRun", true);
        running(nullptr, paths, ROOM_FOR_PATHS);
        run_once(start);
        for (int i = 0, n = wb_tasks_startups(); i < n; i++) {
            const wchar_t *command;
            bool file;
            if (!startup_on(i, &command, &file)) continue;
            if (file) target_of(command, program);
            else { ExpandEnvironmentStringsW(command, line, 2048); program_of(line, program); }
            if (!already_runs(program, paths)) start(command, file);
        }
    }
    free(paths);
    CoUninitialize();
    return 0;
}

// ---------------------------------------------------------------- Explorer

static bool start_explorer(void) {
    wchar_t path[MAX_PATH + 16], now[1024] = L"";
    DWORD size = sizeof now;
    GetWindowsDirectoryW(path, MAX_PATH);
    wcscat(path, L"\\explorer.exe");
    // While another program is named here, Explorer would only open a folder.
    bool other = RegGetValueW(HKEY_CURRENT_USER, WINLOGON, L"Shell", RRF_RT_REG_SZ, nullptr, now, &size) == ERROR_SUCCESS;
    if (other) RegDeleteKeyValueW(HKEY_CURRENT_USER, WINLOGON, L"Shell");
    HANDLE p = run(path, nullptr);
    for (int i = 0; i < 100 && !explorer_taskbar(); i++) Sleep(200);
    if (p) CloseHandle(p);
    if (other) RegSetKeyValueW(HKEY_CURRENT_USER, WINLOGON, L"Shell", REG_SZ, now, (DWORD)(wcslen(now) + 1) * 2);
    return explorer_taskbar();
}

// Waits until Explorer has left the screen. Its process may go on for long after its taskbar and desktop are gone.
static bool gave_way(HANDLE process, HWND taskbar, HWND desktop, DWORD ms) {
    for (ULONGLONG end = GetTickCount64() + ms; GetTickCount64() < end;) {
        if (WaitForSingleObject(process, 100) == WAIT_OBJECT_0) return true;
        if (!IsWindow(taskbar) && !IsWindow(desktop)) return true;
    }
    return false;
}

// The same as "Exit Explorer" in the menu of its taskbar: Windows does not start it again by itself.
static bool end_explorer(void) {
    enum { EXIT_EXPLORER = WM_USER + 436 };
    HWND h = explorer_taskbar();
    DWORD pid = 0;
    if (!h) return true;
    GetWindowThreadProcessId(h, &pid);
    HANDLE p = OpenProcess(SYNCHRONIZE, FALSE, pid);
    if (!p) return false;
    HWND desktop = GetShellWindow();
    PostMessageW(h, EXIT_EXPLORER, 0, 0);
    bool gone = gave_way(p, h, desktop, 15000);
    CloseHandle(p);
    return gone;
}

static BOOL CALLBACK look_for_copying(HWND h, LPARAM pid) {
    wchar_t class[40] = L"";
    DWORD its;
    GetWindowThreadProcessId(h, &its);
    GetClassNameW(h, class, 40);
    return its != (DWORD)pid || !IsWindowVisible(h) || wcscmp(class, L"OperationStatusWindow");
}

// Ends the programs called `name` in this session. False: one of them still copies files, and goes on.
static bool end_all(const wchar_t *name) {
    PROCESSENTRY32W p = { .dwSize = sizeof p };
    HANDLE all = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    bool done = true;
    if (all == INVALID_HANDLE_VALUE) return false;
    for (BOOL more = Process32FirstW(all, &p); more; more = Process32NextW(all, &p)) {
        if (wcsicmp(p.szExeFile, name) || !in_session(p.th32ProcessID)) continue;
        if (!EnumWindows(look_for_copying, p.th32ProcessID)) { done = false; continue; }
        HANDLE h = OpenProcess(PROCESS_TERMINATE | SYNCHRONIZE, FALSE, p.th32ProcessID);
        if (!h) continue;
        TerminateProcess(h, 1); // with 1 Windows does not start Explorer again
        WaitForSingleObject(h, 2000);
        CloseHandle(h);
    }
    CloseHandle(all);
    return done;
}

// Programs from the Store, Windows' settings among them, need a part of Explorer. ShellAppRuntime is Windows' own stand-in for it.
// It quits while an old Explorer is left, and the window frames that belonged to the old one never show again.
static wchar_t stand_in[MAX_PATH + 24];
static HANDLE keeper, enough;

static void end_frames(void) {
    end_all(L"ApplicationFrameHost.exe");
    end_all(L"SystemSettings.exe");
}

// The stand-in takes Alt+Tab when it starts, and its own list of windows may stay hidden. So the bar has to be first.
static bool tab_taken(void) {
    for (HWND h = nullptr; (h = FindWindowExW(nullptr, h, L"HallListener", nullptr));) if (GetPropW(h, TAB_TAKEN)) return true;
    return false;
}

static unsigned __stdcall keep_stores(void *after_explorer) {
    bool left = after_explorer, first = true;
    for (DWORD pause = 1000;; pause = min(pause * 2, 60000)) {
        if (left && end_all(L"explorer.exe")) { left = false; end_frames(); }
        for (int i = 0; first && i < TAB_WAIT / 100 && !tab_taken() && WaitForSingleObject(enough, 100) == WAIT_TIMEOUT; i++) {}
        first = false;
        ULONGLONG start = GetTickCount64();
        HANDLE on[] = { enough, run(stand_in, nullptr) };
        bool stop = WaitForMultipleObjects(on[1] ? 2 : 1, on, FALSE, on[1] ? INFINITE : 0) == WAIT_OBJECT_0;
        if (stop && on[1]) TerminateProcess(on[1], 1); // as in end_all: with 0 Windows starts Explorer too, and ours only opens a folder
        if (on[1]) CloseHandle(on[1]);
        if (GetTickCount64() - start > 30000) pause = 1000;
        if (stop || WaitForSingleObject(enough, pause) == WAIT_OBJECT_0) return 0;
    }
}

static void start_stores(bool after_explorer) {
    enough = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    keeper = (HANDLE)_beginthreadex(nullptr, 0, keep_stores, after_explorer ? &keeper : nullptr, 0, nullptr);
}

static void stop_stores(void) {
    if (!keeper) return;
    SetEvent(enough);
    WaitForSingleObject(keeper, 5000);
    CloseHandle(keeper);
    keeper = nullptr;
}

// ---------------------------------------------------------------- the guard

// One guard at a time: the next one waits until the last has given the taskbar back.
static HANDLE one;

bool wb_guard(void) {
    if (!one) one = CreateMutexW(nullptr, FALSE, L"HallGuard");
    DWORD got = WaitForSingleObject(one, 0);
    if (got == WAIT_TIMEOUT && FindWindowW(L"HallBar", nullptr)) return false; // it runs, and is not about to end
    if (got == WAIT_TIMEOUT) got = WaitForSingleObject(one, 30000);
    return got == WAIT_OBJECT_0 || got == WAIT_ABANDONED;
}

static void close_all(const wchar_t *class) {
    for (int i = 0; i < 50; i++) {
        HWND h = FindWindowW(class, nullptr);
        if (!h) return;
        if (i % 10 == 0) PostMessageW(h, WM_CLOSE, 0, 0);
        Sleep(100);
    }
}

static void signal(const wchar_t *name) {
    HANDLE e = OpenEventW(EVENT_MODIFY_STATE, FALSE, name);
    if (e) { SetEvent(e); CloseHandle(e); }
}

// `now`: the user is signed in already, and Explorer makes room. Otherwise Windows started this at sign-in.
// False: Explorer stays.
bool wb_shell_begin(bool now) {
    wchar_t line[MAX_PATH + 32];
    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    signing_in = !now;
    if (!now && GetSystemMetrics(SM_CLEANBOOT)) { start_explorer(); return false; }
    if (!now && explorer_taskbar()) return false;
    bool had_bar = FindWindowW(L"HallBar", nullptr);
    close_all(L"HallBar");
    close_all(L"HallDesktop");
    if (!wb_guard()) return false;
    if (!end_explorer()) {
        own_line(L"--live", line);
        ReleaseMutex(one); // the bar comes back while the message below is open
        HANDLE p = had_bar ? run(line, nullptr) : nullptr;
        if (p) CloseHandle(p);
        MessageBoxW(nullptr, L"Explorer did not close, so Windows stays as it was.", L"Hall", MB_OK | MB_ICONWARNING | MB_SETFOREGROUND);
        return false;
    }
    // Without this Windows keeps a small title bar on the desktop for every minimized window.
    MINIMIZEDMETRICS m = { .cbSize = sizeof m };
    SystemParametersInfoW(SPI_GETMINIMIZEDMETRICS, sizeof m, &m, 0);
    m.iArrange |= ARW_HIDE;
    SystemParametersInfoW(SPI_SETMINIMIZEDMETRICS, sizeof m, &m, 0);
    GetSystemDirectoryW(stand_in, MAX_PATH);
    wcscat(stand_in, L"\\ShellAppRuntime.exe");
    if (!running(L"ShellAppRuntime.exe", nullptr, 0)) start_stores(now);
    return true;
}

// `part`: 0 the bar, 1 the desktop.
void wb_shell_run(int32_t part) {
    wchar_t line[MAX_PATH + 32];
    own_line(part == BAR ? L"--bar -1" : L"--desktop", line);
    if (parts[part]) CloseHandle(parts[part]);
    // The stand-in for Explorer wants to be the first with a desktop window. Ours works with and without that.
    for (int i = 0; part == DESKTOP && keeper && i < 50 && !GetShellWindow(); i++) Sleep(100);
    parts[part] = run(line, nullptr);
    begun[part] = GetTickCount64();
    if (part != BAR || !signing_in) return;
    signing_in = false;
    for (int i = 0; i < 100 && !FindWindowW(L"HallBar", nullptr); i++) Sleep(100);
    // Windows takes its welcome screen away when it hears these.
    signal(L"msgina: ShellReadyEvent");
    signal(L"ShellDesktopSwitchEvent");
    HANDLE t = (HANDLE)_beginthreadex(nullptr, 0, sign_in, nullptr, 0, nullptr);
    if (t) CloseHandle(t);
}

// Waits until a part ends, and says which one, its exit code and how long it ran. -1: the user signs out.
int32_t wb_shell_wait(int64_t *code, int32_t *seconds) {
    DWORD got = ERROR_FILE_NOT_FOUND, which = !parts[BAR] ? BAR : DESKTOP; // one that did not even start
    if (parts[BAR] && parts[DESKTOP]) which = WaitForMultipleObjects(PARTS, parts, FALSE, INFINITE) - WAIT_OBJECT_0;
    if (which >= PARTS) ExitProcess(3);
    if (GetSystemMetrics(SM_SHUTTINGDOWN)) return -1;
    if (parts[which]) GetExitCodeProcess(parts[which], &got);
    *code = got;
    *seconds = (int32_t)((GetTickCount64() - begun[which]) / 1000);
    return (int32_t)which;
}

// Gives Windows back to Explorer. `how`: 0 until the next sign-in, 1 with Hall's bar over it, 2 for good, since Hall fails.
void wb_shell_end(int32_t how) {
    static const wchar_t *const classes[PARTS] = { L"HallBar", L"HallDesktop" };
    wchar_t line[MAX_PATH + 32];
    for (int i = 0; i < PARTS; i++) {
        if (!parts[i]) continue;
        close_all(classes[i]);
        if (WaitForSingleObject(parts[i], 3000)) TerminateProcess(parts[i], 0);
        CloseHandle(parts[i]);
        parts[i] = nullptr;
    }
    wb_search_quit();
    if (keeper) { stop_stores(); end_frames(); }
    if (how == 2) wb_shell_entry(0);
    mark(L"RunStuffHasBeenRun", true);
    mark(L"StartupHasBeenRun", true);
    if (!start_explorer()) MessageBoxW(nullptr, L"Explorer did not start. Press Ctrl+Alt+Del, choose Task Manager, and run explorer.exe.", L"Hall", MB_OK | MB_ICONWARNING | MB_SETFOREGROUND);
    restore_taskbar(ABS_ALWAYSONTOP);
    if (how != 1) return;
    own_line(L"--live", line);
    HANDLE p = run(line, nullptr); // waits until this guard has ended
    if (p) CloseHandle(p);
}

// ---------------------------------------------------------------- called by the settings window

static UINT leave_message(void) {
    static UINT m;
    return m ? m : (m = RegisterWindowMessageW(L"HallLeaveShell"));
}

// The bar hears it.
bool session_message(UINT m) { return m == leave_message(); }

// 1 puts Hall in Explorer's place now, 0 brings Explorer back, -1 only asks. True: Hall is in its place.
bool wb_shell_now(int32_t want) {
    bool alone = !explorer_taskbar() && FindWindowW(L"HallBar", nullptr);
    if (want == 1 && !alone) {
        wchar_t self[MAX_PATH];
        GetModuleFileNameW(nullptr, self, MAX_PATH);
        ShellExecuteW(nullptr, nullptr, self, L"--shell now", nullptr, SW_SHOWNORMAL);
    } else if (want == 0 && alone) {
        for (HWND h = nullptr; (h = FindWindowExW(nullptr, h, L"HallListener", nullptr));) PostMessageW(h, leave_message(), 0, 0);
    }
    return alone;
}

bool wb_shell_ask(void) {
    return MessageBoxW(window, L"Explorer closes, and its folder windows with it. Other programs stay open. Hall then shows the desktop.\n\n"
        L"To come back, switch off \"Run without Explorer now\" in Hall Settings. If Hall does not answer: press Ctrl+Alt+Del, choose Task Manager, and run explorer.exe.",
        L"Hall", MB_OKCANCEL | MB_ICONINFORMATION) == IDOK;
}
