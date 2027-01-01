// What makes Windows use Hall's own windows: the program that opens folders, and the entries in the Start menu.
// Everything is written for this user only, so Windows asks for no approval, and taking it back leaves Windows as it was.
#include "host.h"
#include <commctrl.h>
#include <objbase.h>
#include <propkey.h>
#include <propvarutil.h>
#include <shlobj.h>
#include <shlwapi.h>

#ifndef CLASSES
#define CLASSES L"Software\\Classes\\" // the test has its own
#define RUN L"Software\\Microsoft\\Windows\\CurrentVersion\\Run"
#define SHELL_KEY L"Software\\Microsoft\\Windows NT\\CurrentVersion\\Winlogon"
#endif

// The last one is the folder window of Win+E and of Explorer's own button.
static const wchar_t *const kinds[] = { L"Directory\\shell\\open", L"Drive\\shell\\open", L"Folder\\shell\\open",
    L"CLSID\\{52205fd8-5dfb-447d-801a-d0b52f2e83e1}\\shell\\opennewwindow" };

static void key_of(int i, const wchar_t *below, wchar_t *out) { swprintf(out, 300, L"%ls%ls%ls", CLASSES, kinds[i], below); }

// Whether a command line starts a Hall with `mode`, also one in another folder, where this program was before.
static bool some_hall(const wchar_t *key, const wchar_t *name, const wchar_t *mode) {
    wchar_t value[1024] = L"", self[MAX_PATH], line[MAX_PATH + 32];
    DWORD size = sizeof value;
    if (RegGetValueW(HKEY_CURRENT_USER, key, name, RRF_RT_REG_SZ, nullptr, value, &size)) return false;
    GetModuleFileNameW(nullptr, self, MAX_PATH);
    swprintf(line, MAX_PATH + 32, L"\"%ls\" %ls", self, mode);
    if (StrStrIW(value, line)) return true;
    swprintf(line, MAX_PATH + 32, L"\\hall.exe\" %ls", mode);
    return StrStrIW(value, line);
}

static bool ours(int i) {
    wchar_t key[300], value[1024] = L"", self[MAX_PATH];
    DWORD size = sizeof value;
    key_of(i, L"\\command", key);
    GetModuleFileNameW(nullptr, self, MAX_PATH);
    return RegGetValueW(HKEY_CURRENT_USER, key, nullptr, RRF_RT_REG_SZ, nullptr, value, &size) == ERROR_SUCCESS && wcsstr(value, self);
}

static void shortcut(const wchar_t *name, const wchar_t *arguments, const wchar_t *id, const wchar_t *icon_file, int icon, bool want) {
    wchar_t *folder = nullptr, path[MAX_PATH], self[MAX_PATH];
    if (FAILED(SHGetKnownFolderPath(&FOLDERID_Programs, 0, nullptr, &folder))) return;
    swprintf(path, MAX_PATH, L"%ls\\%ls.lnk", folder, name);
    CoTaskMemFree(folder);
    if (!want) { DeleteFileW(path); return; }
    IShellLinkW *link = nullptr;
    IPropertyStore *facts = nullptr;
    IPersistFile *file = nullptr;
    PROPVARIANT value = { .vt = VT_LPWSTR, .pwszVal = (wchar_t *)id };
    GetModuleFileNameW(nullptr, self, MAX_PATH);
    if (FAILED(CoCreateInstance(&CLSID_ShellLink, nullptr, CLSCTX_INPROC_SERVER, &IID_IShellLinkW, (void **)&link))) return;
    IShellLinkW_SetPath(link, self);
    IShellLinkW_SetArguments(link, arguments);
    IShellLinkW_SetIconLocation(link, icon_file, icon);
    if (SUCCEEDED(IShellLinkW_QueryInterface(link, &IID_IPropertyStore, (void **)&facts))) {
        IPropertyStore_SetValue(facts, &PKEY_AppUserModel_ID, &value);
        IPropertyStore_Commit(facts);
        IPropertyStore_Release(facts);
    }
    if (SUCCEEDED(IShellLinkW_QueryInterface(link, &IID_IPersistFile, (void **)&file))) {
        IPersistFile_Save(file, path, TRUE);
        IPersistFile_Release(file);
    }
    IShellLinkW_Release(link);
}

static void set(const wchar_t *below, const wchar_t *name, const wchar_t *value) {
    wchar_t key[300];
    swprintf(key, 300, L"%ls%ls", CLASSES, below);
    RegSetKeyValueW(HKEY_CURRENT_USER, key, name, *value == L'%' ? REG_EXPAND_SZ : REG_SZ, value, (DWORD)(wcslen(value) + 1) * 2);
}

// Puts the photo viewer among the programs of "Open with". Which one opens pictures is for the user to choose there.
static void photo_types(void) {
    wchar_t self[MAX_PATH], line[MAX_PATH + 32], key[300], now[MAX_PATH + 32] = L"";
    DWORD size = sizeof now;
    GetModuleFileNameW(nullptr, self, MAX_PATH);
    swprintf(line, MAX_PATH + 32, L"\"%ls\" --photo \"%%1\"", self);
    swprintf(key, 300, L"%lsHall.Photo\\shell\\open\\command", CLASSES);
    RegGetValueW(HKEY_CURRENT_USER, key, nullptr, RRF_RT_REG_SZ, nullptr, now, &size);
    if (!wcscmp(now, line)) return;
    set(L"Hall.Photo", nullptr, L"Picture");
    set(L"Hall.Photo", L"AppUserModelID", L"Hall.Photo");
    set(L"Hall.Photo\\DefaultIcon", nullptr, L"%SystemRoot%\\System32\\imageres.dll,-72");
    set(L"Hall.Photo\\Application", L"ApplicationName", L"Hall Photos");
    set(L"Hall.Photo\\Application", L"ApplicationIcon", L"%SystemRoot%\\System32\\imageres.dll,-72");
    set(L"Hall.Photo\\shell\\open\\command", nullptr, line);
    for (int i = 0; photo_kinds[i]; i++) {
        swprintf(key, 300, L"%ls\\OpenWithProgids", photo_kinds[i]);
        set(key, L"Hall.Photo", L"");
    }
    SHChangeNotify(SHCNE_ASSOCCHANGED, SHCNF_IDLIST, nullptr, nullptr);
}

// How many values and keys a key holds. 0 when there is no such key.
static DWORD holds(HKEY root, const wchar_t *key) {
    DWORD keys = 0, values = 0;
    HKEY k;
    if (RegOpenKeyExW(root, key, 0, KEY_READ, &k)) return 0;
    RegQueryInfoKeyW(k, nullptr, nullptr, nullptr, &keys, nullptr, nullptr, &values, nullptr, nullptr, nullptr, nullptr);
    RegCloseKey(k);
    return keys + values;
}

static void no_photo_types(void) {
    wchar_t key[300];
    swprintf(key, 300, L"%lsHall.Photo", CLASSES);
    RegDeleteTreeW(HKEY_CURRENT_USER, key);
    for (int i = 0; photo_kinds[i]; i++) {
        swprintf(key, 300, L"%ls%ls\\OpenWithProgids", CLASSES, photo_kinds[i]);
        RegDeleteKeyValueW(HKEY_CURRENT_USER, key, L"Hall.Photo");
        for (int up = 0; up < 2 && !holds(HKEY_CURRENT_USER, key); up++) {
            RegDeleteKeyW(HKEY_CURRENT_USER, key);
            *wcsrchr(key, L'\\') = 0;
        }
    }
    SHChangeNotify(SHCNE_ASSOCCHANGED, SHCNF_IDLIST, nullptr, nullptr);
}

// The Start menu entries, which also give the windows' buttons on the bar a name and an icon.
static void entries(bool want) {
    shortcut(L"Hall Taskbar", L"--live", L"Hall.Taskbar", L"%SystemRoot%\\System32\\shell32.dll", -40, want);
    shortcut(L"Hall Shell", L"--shell ask", L"Hall.Shell", L"%SystemRoot%\\System32\\shell32.dll", -35, want);
    shortcut(L"Hall Files", L"--files", L"Hall.Files", L"%SystemRoot%\\System32\\imageres.dll", -3, want);
    shortcut(L"Hall Task Manager", L"--tasks", L"Hall.Tasks", L"%SystemRoot%\\System32\\taskmgr.exe", 0, want);
    shortcut(L"Hall Disk Usage", L"--disk", L"Hall.Disk", L"%SystemRoot%\\System32\\imageres.dll", -36, want);
    shortcut(L"Hall Photos", L"--photo", L"Hall.Photo", L"%SystemRoot%\\System32\\imageres.dll", -72, want);
    shortcut(L"Hall Settings", L"--settings", L"Hall.Settings", L"%SystemRoot%\\System32\\shell32.dll", -16826, want);
    shortcut(L"Hall Tuning", L"--tune", L"Hall.Tune", L"%SystemRoot%\\System32\\perfmon.exe", 0, want);
}

void start_entries(void) {
    entries(true);
    photo_types();
}

// 1 opens folders with Hall, 0 gives them back to Explorer, -1 only asks. True: Hall opens them.
bool wb_folders(int32_t want) {
    wchar_t key[300], line[MAX_PATH + 32], self[MAX_PATH];
    GetModuleFileNameW(nullptr, self, MAX_PATH);
    for (int i = 0; i < 4 && want >= 0; i++) {
        key_of(i, L"\\command", key);
        if (want) {
            swprintf(line, MAX_PATH + 32, i == 3 ? L"\"%ls\" --files" : L"\"%ls\" --files \"%%1\"", self);
            RegSetKeyValueW(HKEY_CURRENT_USER, key, nullptr, REG_SZ, line, (DWORD)(wcslen(line) + 1) * 2);
            // Windows' own entry names a component here, which would win over the line above.
            RegSetKeyValueW(HKEY_CURRENT_USER, key, L"DelegateExecute", REG_SZ, L"", 2);
        } else if (some_hall(key, nullptr, L"--files")) {
            key_of(i, L"", key);
            RegDeleteTreeW(HKEY_CURRENT_USER, key);
            *wcsrchr(key, L'\\') = 0;
            SHDeleteEmptyKeyW(HKEY_CURRENT_USER, key); // stays when it holds other menu entries
        }
    }
    if (want >= 0) SHChangeNotify(SHCNE_ASSOCCHANGED, SHCNF_IDLIST, nullptr, nullptr);
    return ours(0) && ours(1) && ours(2);
}

// ---------------------------------------------------------------- installing and removing

// What the settings switched on stays on when installing, and then starts this program instead of one in an older place.
static void setup_entries(bool want) {
    wchar_t key[300];
    bool folders = false;
    for (int i = 0; i < 4; i++) { key_of(i, L"\\command", key); folders |= some_hall(key, nullptr, L"--files"); }
    bool shell = some_hall(SHELL_KEY, L"Shell", L"--shell");
    bool starts = RegGetValueW(HKEY_CURRENT_USER, RUN, L"Hall", RRF_RT_REG_SZ, nullptr, nullptr, nullptr) == ERROR_SUCCESS;
    if (want) start_entries(); else { entries(false); no_photo_types(); }
    if (!want || folders) wb_folders(want);
    if (shell) wb_shell_entry(1);
    if (shell && !want) wb_shell_entry(0);
    if (shell) wb_tune_searches(!want);
    if (!want || starts) wb_autostart(want);
}

void wb_setup(bool want) {
    // First Windows gets its taskbar or Explorer back, which the guard does when the bar has closed.
    if (!want && wb_close_running()) {
        for (int i = 0; i < 100 && FindWindowW(L"HallBar", nullptr); i++) Sleep(100);
        wb_guard();
    }
    setup_entries(want);
}

// 0 nothing, 1 install, 2 remove.
int32_t wb_setup_ask(void) {
    wchar_t self[MAX_PATH], text[MAX_PATH + 300];
    GetModuleFileNameW(nullptr, self, MAX_PATH);
    bool tuned = holds(HKEY_LOCAL_MACHINE, L"SOFTWARE\\Hall\\Tuning") || holds(HKEY_CURRENT_USER, L"Software\\Hall\\RecycleBin")
        || RegGetValueW(HKEY_CURRENT_USER, L"Software\\Hall", L"PlanBefore", RRF_RT_REG_BINARY, nullptr, nullptr, nullptr) == ERROR_SUCCESS;
    swprintf(text, MAX_PATH + 300, L"This program: %ls%ls", self,
        tuned ? L"\n\nWhat you switched off in Hall Tuning stays off in Windows after uninstalling. To have it back, switch it on there first." : L"");
    const TASKDIALOG_BUTTON buttons[] = {
        { 101, L"Install or update\nAdds Hall to the Start menu and to \"Open with\", and opens the web page that explains each entry. Keep the program where it is now." },
        { 102, L"Uninstall\nCloses Hall, brings back Windows' taskbar, and removes Hall from the Start menu, \"Open with\", folders and the sign-in." } };
    const TASKDIALOGCONFIG c = { .cbSize = sizeof c, .dwFlags = TDF_USE_COMMAND_LINKS | TDF_ALLOW_DIALOG_CANCELLATION,
        .dwCommonButtons = TDCBF_CANCEL_BUTTON, .pszWindowTitle = L"Hall", .pszMainInstruction = L"Install or uninstall Hall?", .pszContent = text,
        .cButtons = 2, .pButtons = buttons, .nDefaultButton = 101 };
    // Looked up here: the tests have no manifest, and the library they get without one does not have it.
    HRESULT (WINAPI *show)(const TASKDIALOGCONFIG *, int *, int *, BOOL *) = (void *)GetProcAddress(LoadLibraryW(L"comctl32.dll"), "TaskDialogIndirect");
    int pick = 0;
    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE);
    if (!show || FAILED(show(&c, &pick, nullptr, nullptr))) return 0;
    return pick == 101 ? 1 : pick == 102 ? 2 : 0;
}
