// What Hall needs to stand in for Explorer, on registry keys of its own: the sign-in entry, the command lines, and which programs are started.
#include "../host.h"
#define WINLOGON L"Software\\HallTestShell\\Winlogon"
#define EXPLORER L"Software\\HallTestShell\\Session\\"
#define RUN_ONCE L"Software\\HallTestShell\\RunOnce"
#define TAB_WAIT 1500
#include "../session.c"

static int failed, checks;
static void check(bool ok, const char *what) { checks++; if (!ok) { failed++; printf("FAILED %s\n", what); } }

static wchar_t ran[256];
static bool left_over;
static void note(const wchar_t *command, bool) {
    wcscat(ran, command);
    wcscat(ran, L";");
    left_over = RegGetValueW(HKEY_CURRENT_USER, RUN_ONCE, command, RRF_RT_REG_SZ, nullptr, nullptr, nullptr) == ERROR_SUCCESS;
}

static void put(const wchar_t *key, const wchar_t *name, const wchar_t *value) { RegSetKeyValueW(HKEY_CURRENT_USER, key, name, REG_SZ, value, (DWORD)(wcslen(value) + 1) * 2); }

static void programs(void) {
    wchar_t out[MAX_PATH], windows[MAX_PATH], line[MAX_PATH + 40], spaced[MAX_PATH], self[MAX_PATH];
    GetWindowsDirectoryW(windows, MAX_PATH);
    program_of(L"\"C:\\Some Folder\\a b.exe\" --min", out);
    check(!wcscmp(out, L"C:\\Some Folder\\a b.exe"), "a command in quotation marks");
    swprintf(line, MAX_PATH + 40, L"%ls\\explorer.exe /x /y", windows);
    program_of(line, out);
    check(!wcsicmp(PathFindFileNameW(out), L"explorer.exe"), "a command without them");
    swprintf(line, MAX_PATH + 40, L"%ls\\explorer /x", windows);
    program_of(line, out);
    check(!wcsicmp(PathFindFileNameW(out), L"explorer.exe"), "a command without its ending");
    // A folder may have the same name as the first word of the path.
    GetModuleFileNameW(nullptr, self, MAX_PATH);
    wcscpy(spaced, self);
    wcscpy(wcsrchr(spaced, L'\\'), L"\\some folder");
    CreateDirectoryW(spaced, nullptr);
    wcscat(spaced, L"\\two words.exe");
    CloseHandle(CreateFileW(spaced, GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, 0, nullptr));
    swprintf(line, MAX_PATH + 40, L"%ls -a", spaced);
    program_of(line, out);
    check(!wcscmp(out, spaced), "a path with spaces and no quotation marks");
    DeleteFileW(spaced);
    *wcsrchr(spaced, L'\\') = 0;
    RemoveDirectoryW(spaced);

    const wchar_t *paths = L"C:\\a\\one.exe\nC:\\b\\two.exe\nC:\\Windows\\System32\\cmd.exe\n";
    check(already_runs(L"C:\\B\\TWO.exe", paths), "a program that runs");
    check(!already_runs(L"C:\\b\\tw.exe", paths), "one with a shorter name");
    check(!already_runs(L"C:\\Windows\\System32\\cmd.exe", paths), "a program that runs others");
    check(!already_runs(L"", paths), "no program");
    check(already_runs(self, paths), "Hall itself");
}

static void entries(void) {
    wchar_t now[MAX_PATH + 32] = L"";
    DWORD size = sizeof now;
    check(!wb_shell_entry(-1), "off at first");
    check(wb_shell_entry(1) && wb_shell_entry(-1), "on");
    RegGetValueW(HKEY_CURRENT_USER, WINLOGON, L"Shell", RRF_RT_REG_SZ, nullptr, now, &size);
    check(wcsstr(now, L"session_test.exe\" --shell") != nullptr, "the command");
    check(!wb_shell_entry(0) && !wb_shell_entry(-1), "off again");
    put(WINLOGON, L"Shell", L"other.exe");
    check(!wb_shell_entry(-1) && !wb_shell_entry(0), "another program's entry is not ours");
    check(RegGetValueW(HKEY_CURRENT_USER, WINLOGON, L"Shell", RRF_RT_REG_SZ, nullptr, nullptr, nullptr) == ERROR_SUCCESS, "and it stays");

    RegSetKeyValueW(HKEY_CURRENT_USER, L"Software\\HallTestShell\\Session", nullptr, REG_SZ, L"", 2);
    check(!mark(L"Done", false) && !mark(L"Done", true) && mark(L"Done", true), "the mark of a session");

    put(RUN_ONCE, L"first", L"first");
    run_once(note);
    check(!wcscmp(ran, L"first;") && !left_over, "gone before it starts");
    put(RUN_ONCE, L"!late", L"!late");
    run_once(note);
    check(!wcscmp(ran, L"first;!late;") && left_over, "gone after it has started");
    run_once(note);
    check(!wcscmp(ran, L"first;!late;"), "nothing twice");
}

// On a desktop of its own, so that a Hall in use does not count.
static unsigned __stdcall waiting(void *) {
    HDESK own = CreateDesktopW(L"HallSessionTest", nullptr, nullptr, 0, GENERIC_ALL, nullptr);
    check(own && SetThreadDesktop(own), "a desktop of its own");
    RegisterClassW(&(WNDCLASSW){ .lpfnWndProc = DefWindowProcW, .lpszClassName = L"HallListener" });
    check(!tab_taken(), "no bar yet");
    HWND h = CreateWindowW(L"HallListener", L"", WS_POPUP, 0, 0, 0, 0, nullptr, nullptr, nullptr, nullptr);
    check(!tab_taken(), "a bar that does not have Alt+Tab yet");
    SetPropW(h, TAB_TAKEN, (HANDLE)1);
    check(tab_taken(), "a bar that has it");
    DestroyWindow(h);
    return 0;
}

static void giving_way(void) {
    HANDLE self = OpenProcess(SYNCHRONIZE, FALSE, GetCurrentProcessId()), ended;
    HWND one = CreateWindowW(L"STATIC", L"", WS_POPUP, 0, 0, 0, 0, nullptr, nullptr, nullptr, nullptr);
    HWND two = CreateWindowW(L"STATIC", L"", WS_POPUP, 0, 0, 0, 0, nullptr, nullptr, nullptr, nullptr);
    check(!gave_way(self, one, two, 300), "Explorer with its taskbar and desktop is still there");
    DestroyWindow(one);
    check(!gave_way(self, one, two, 300), "and with its desktop alone");
    DestroyWindow(two);
    check(gave_way(self, one, two, 300), "without both it has made room, though its process goes on");
    CloseHandle(self);
    one = CreateWindowW(L"STATIC", L"", WS_POPUP, 0, 0, 0, 0, nullptr, nullptr, nullptr, nullptr);
    ended = CreateEventW(nullptr, TRUE, TRUE, nullptr);
    check(gave_way(ended, one, one, 300), "a process that has ended");
    CloseHandle(ended);
    DestroyWindow(one);
}

// A second copy of this test, under a name of its own, stands for the other programs.
static int other(const wchar_t *how) {
    if (!wcscmp(how, L"quit")) {
        HANDLE s = OpenSemaphoreW(SEMAPHORE_MODIFY_STATE, FALSE, L"HallTestStarts");
        ReleaseSemaphore(s, 1, nullptr);
        return 2;
    }
    if (!wcscmp(how, L"copies")) {
        RegisterClassW(&(WNDCLASSW){ .lpfnWndProc = DefWindowProcW, .lpszClassName = L"OperationStatusWindow" });
        CreateWindowW(L"OperationStatusWindow", L"", WS_POPUP | WS_VISIBLE, 0, 0, 0, 0, nullptr, nullptr, nullptr, nullptr);
    }
    HANDLE ready = OpenEventW(EVENT_MODIFY_STATE, FALSE, L"HallTestReady");
    SetEvent(ready);
    Sleep(20000);
    return 0;
}

static void leftovers(void) {
    wchar_t self[MAX_PATH], copy[MAX_PATH], line[MAX_PATH + 20];
    HANDLE ready = CreateEventW(nullptr, FALSE, FALSE, L"HallTestReady"), starts = CreateSemaphoreW(nullptr, 0, 100, L"HallTestStarts");
    GetModuleFileNameW(nullptr, self, MAX_PATH);
    wcscpy(copy, self);
    wcscpy(wcsrchr(copy, L'\\'), L"\\hall_left_test.exe");
    CopyFileW(self, copy, FALSE);

    swprintf(line, MAX_PATH + 20, L"\"%ls\" copies", copy);
    HANDLE p = run(line, nullptr);
    WaitForSingleObject(ready, 10000);
    check(!end_all(L"hall_left_test.exe") && WaitForSingleObject(p, 0) == WAIT_TIMEOUT, "an old Explorer that copies files goes on");
    TerminateProcess(p, 0);
    WaitForSingleObject(p, 5000);
    CloseHandle(p);
    swprintf(line, MAX_PATH + 20, L"\"%ls\" idle", copy);
    p = run(line, nullptr);
    WaitForSingleObject(ready, 10000);
    check(end_all(L"hall_left_test.exe") && WaitForSingleObject(p, 0) == WAIT_OBJECT_0, "one that does nothing ends");
    CloseHandle(p);

    swprintf(stand_in, MAX_PATH + 24, L"\"%ls\" quit", copy);
    start_stores(false);
    check(WaitForSingleObject(starts, 10000) == WAIT_OBJECT_0 && WaitForSingleObject(starts, 10000) == WAIT_OBJECT_0, "the stand-in for Explorer starts again after it quit");
    stop_stores();
    Sleep(300);
    while (WaitForSingleObject(starts, 0) == WAIT_OBJECT_0) {}
    check(WaitForSingleObject(starts, 2500) == WAIT_TIMEOUT, "and not once Explorer is back");
    for (int i = 0; i < 20 && !DeleteFileW(copy); i++) Sleep(100);
    CloseHandle(starts);
    CloseHandle(ready);
}

int main(void) {
    int n = 0;
    wchar_t **words = CommandLineToArgvW(GetCommandLineW(), &n);
    if (n > 1) return other(words[1]);
    CoInitialize(nullptr);
    RegDeleteTreeW(HKEY_CURRENT_USER, L"Software\\HallTestShell");
    programs();
    entries();
    giving_way();
    HANDLE t = (HANDLE)_beginthreadex(nullptr, 0, waiting, nullptr, 0, nullptr);
    WaitForSingleObject(t, 10000);
    CloseHandle(t);
    leftovers();
    check(running(L"session_test.exe", nullptr, 0) && !running(L"no such program.exe", nullptr, 0), "programs of this session");
    RegDeleteTreeW(HKEY_CURRENT_USER, L"Software\\HallTestShell");
    printf("%d checks, %d failed\n", checks, failed);
    return failed != 0;
}
