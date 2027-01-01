// What makes Windows use Hall's own windows: the program that opens folders, and the entries in the Start menu.
// Everything is written for this user only, so Windows asks for no approval, and taking it back leaves Windows as it was.
#include "host.h"
#include <objbase.h>
#include <propkey.h>
#include <propvarutil.h>
#include <shlobj.h>
#include <shlwapi.h>

#ifndef CLASSES
#define CLASSES L"Software\\Classes\\" // the test has its own
#endif

// The last one is the folder window of Win+E and of Explorer's own button.
static const wchar_t *const kinds[] = { L"Directory\\shell\\open", L"Drive\\shell\\open", L"Folder\\shell\\open",
    L"CLSID\\{52205fd8-5dfb-447d-801a-d0b52f2e83e1}\\shell\\opennewwindow" };

static void key_of(int i, const wchar_t *below, wchar_t *out) { swprintf(out, 300, L"%ls%ls%ls", CLASSES, kinds[i], below); }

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

// The Start menu entries of Task Manager, Disk usage, the photo viewer, the settings and the tuning window, which also give their buttons on the bar a name and an icon.
void start_entries(void) {
    shortcut(L"Hall Task Manager", L"--tasks", L"Hall.Tasks", L"%SystemRoot%\\System32\\taskmgr.exe", 0, true);
    shortcut(L"Hall Disk Usage", L"--disk", L"Hall.Disk", L"%SystemRoot%\\System32\\imageres.dll", -36, true);
    shortcut(L"Hall Photos", L"--photo", L"Hall.Photo", L"%SystemRoot%\\System32\\imageres.dll", -72, true);
    shortcut(L"Hall Settings", L"--settings", L"Hall.Settings", L"%SystemRoot%\\System32\\shell32.dll", -16826, true);
    shortcut(L"Hall Tuning", L"--tune", L"Hall.Tune", L"%SystemRoot%\\System32\\perfmon.exe", 0, true);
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
        } else if (ours(i)) {
            key_of(i, L"", key);
            RegDeleteTreeW(HKEY_CURRENT_USER, key);
            *wcsrchr(key, L'\\') = 0;
            SHDeleteEmptyKeyW(HKEY_CURRENT_USER, key); // stays when it holds other menu entries
        }
    }
    if (want >= 0) {
        shortcut(L"Hall Files", L"--files", L"Hall.Files", L"%SystemRoot%\\System32\\imageres.dll", -3, want);
        SHChangeNotify(SHCNE_ASSOCCHANGED, SHCNF_IDLIST, nullptr, nullptr);
    }
    return ours(0) && ours(1) && ours(2);
}
