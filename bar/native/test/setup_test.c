// Installing and removing, and the switch "Open folders with Hall", on keys and a Start menu folder of its own.
#include "../host.h"
#include <shlobj.h>
#include <stdio.h>
#define CLASSES L"Software\\HallTest\\"
static HRESULT test_folder(const GUID *, DWORD, HANDLE, wchar_t **out) {
    *out = CoTaskMemAlloc(MAX_PATH * 2);
    GetModuleFileNameW(nullptr, *out, MAX_PATH);
    *wcsrchr(*out, L'\\') = 0;
    return S_OK;
}
#define SHGetKnownFolderPath test_folder
#define SHChangeNotify(...) ((void)0)
static int starts = -1, shell = -1, searches = -1;
#define wb_autostart test_autostart
#define wb_shell_entry test_shell_entry
#define wb_tune_searches test_searches
static bool test_autostart(int32_t want) { if (want >= 0) starts = want; return starts == 1; }
static bool test_shell_entry(int32_t want) { if (want >= 0) shell = want; return shell == 1; }
static void test_searches(bool on) { searches = on; }
bool wb_close_running(void) { return false; }
bool wb_guard(void) { return true; }
#define RUN L"Software\\HallTest\\Run"
#define SHELL_KEY L"Software\\HallTest\\Winlogon"
#include "../setup.c"
const wchar_t *const photo_kinds[] = { L".jpg", L".png", nullptr };

static int failed, checks;
static void check(bool ok, const char *what) { checks++; if (!ok) { failed++; printf("FAILED %s\n", what); } }
static bool there(const wchar_t *key) { HKEY k; if (RegOpenKeyExW(HKEY_CURRENT_USER, key, 0, KEY_READ, &k)) return false; RegCloseKey(k); return true; }

int main(void) {
    CoInitialize(nullptr);
    wchar_t *folder, link[MAX_PATH], value[1024], self[MAX_PATH], want[1100];
    DWORD size = sizeof value;
    test_folder(nullptr, 0, nullptr, &folder);
    swprintf(link, MAX_PATH, L"%ls\\Hall Files.lnk", folder);
    GetModuleFileNameW(nullptr, self, MAX_PATH);
    RegDeleteTreeW(HKEY_CURRENT_USER, L"Software\\HallTest");
    const wchar_t *other = L"Software\\HallTest\\Directory\\shell\\BashHere\\command", *drive = L"Software\\HallTest\\Drive\\shell\\open\\command";
    RegSetKeyValueW(HKEY_CURRENT_USER, other, nullptr, REG_SZ, L"bash", 10);

    check(!wb_folders(-1), "off at first");
    check(wb_folders(1), "on");
    RegGetValueW(HKEY_CURRENT_USER, drive, nullptr, RRF_RT_REG_SZ, nullptr, value, &size);
    swprintf(want, 1100, L"\"%ls\" --files \"%%1\"", self);
    check(!wcscmp(value, want), "the command of a drive");
    check(RegGetValueW(HKEY_CURRENT_USER, drive, L"DelegateExecute", RRF_RT_REG_SZ, nullptr, nullptr, nullptr) == ERROR_SUCCESS, "no component of Windows before it");
    check(!wb_folders(0), "off again");
    check(there(other), "other entries of the folder menu stay");
    check(!there(L"Software\\HallTest\\Directory\\shell\\open"), "nothing of ours stays");
    check(!there(L"Software\\HallTest\\Drive\\shell"), "no empty key stays");
    RegSetKeyValueW(HKEY_CURRENT_USER, drive, nullptr, REG_SZ, L"other.exe", 20);
    wb_folders(0);
    check(there(drive), "another program's entry stays");

    const wchar_t *open = L"Software\\HallTest\\Hall.Photo\\shell\\open\\command", *png = L"Software\\HallTest\\.png\\OpenWithProgids";
    RegSetKeyValueW(HKEY_CURRENT_USER, png, L"Other.Viewer", REG_SZ, L"", 2);
    photo_types();
    size = sizeof value;
    RegGetValueW(HKEY_CURRENT_USER, open, nullptr, RRF_RT_REG_SZ, nullptr, value, &size);
    swprintf(want, 1100, L"\"%ls\" --photo \"%%1\"", self);
    check(!wcscmp(value, want), "the command for a picture");
    size = sizeof value;
    RegGetValueW(HKEY_CURRENT_USER, L"Software\\HallTest\\Hall.Photo\\DefaultIcon", nullptr, RRF_RT_REG_SZ, nullptr, value, &size);
    check(!wcschr(value, L'%'), "the icon's path is complete");
    check(RegGetValueW(HKEY_CURRENT_USER, png, L"Hall.Photo", RRF_RT_REG_SZ, nullptr, nullptr, nullptr) == ERROR_SUCCESS, "offered for a picture");
    check(RegGetValueW(HKEY_CURRENT_USER, png, L"Other.Viewer", RRF_RT_REG_SZ, nullptr, nullptr, nullptr) == ERROR_SUCCESS, "beside the other programs");
    check(RegGetValueW(HKEY_CURRENT_USER, L"Software\\HallTest\\.png", nullptr, RRF_RT_REG_SZ, nullptr, nullptr, nullptr) != ERROR_SUCCESS, "the program in use stays");

    static const wchar_t *const names[] = { L"Taskbar", L"Shell", L"Files", L"Task Manager", L"Disk Usage", L"Photos", L"Settings", L"Tuning" };
    const wchar_t *old = L"\"C:\\Old\\hall.exe\" --files \"%1\"", *home = L"Software\\HallTest\\Folder\\shell\\open\\command";
    RegDeleteTreeW(HKEY_CURRENT_USER, L"Software\\HallTest");
    setup_entries(true);
    for (int i = 0; i < 8; i++) {
        swprintf(link, MAX_PATH, L"%ls\\Hall %ls.lnk", folder, names[i]);
        check(GetFileAttributesW(link) != INVALID_FILE_ATTRIBUTES, "a Start menu entry");
    }
    check(there(open), "installing offers the photo viewer");
    check(!there(home) && starts == -1 && shell == -1 && searches == -1, "installing switches nothing on");
    RegSetKeyValueW(HKEY_CURRENT_USER, home, nullptr, REG_SZ, old, (DWORD)(wcslen(old) + 1) * 2);
    RegSetKeyValueW(HKEY_CURRENT_USER, RUN, L"Hall", REG_SZ, L"old", 8);
    RegSetKeyValueW(HKEY_CURRENT_USER, SHELL_KEY, L"Shell", REG_SZ, L"\"C:\\Old\\hall.exe\" --shell", 52);
    setup_entries(true);
    size = sizeof value;
    RegGetValueW(HKEY_CURRENT_USER, home, nullptr, RRF_RT_REG_SZ, nullptr, value, &size);
    check(wcsstr(value, self) && starts == 1 && shell == 1, "what was on follows the program to its new place");
    check(searches == 0, "Hall Shell does without Windows' searches");
    RegSetKeyValueW(HKEY_CURRENT_USER, home, nullptr, REG_SZ, old, (DWORD)(wcslen(old) + 1) * 2);
    RegSetKeyValueW(HKEY_CURRENT_USER, png, L"Other.Viewer", REG_SZ, L"", 2);
    setup_entries(false);
    for (int i = 0; i < 8; i++) {
        swprintf(link, MAX_PATH, L"%ls\\Hall %ls.lnk", folder, names[i]);
        check(GetFileAttributesW(link) == INVALID_FILE_ATTRIBUTES, "no Start menu entry stays");
    }
    check(!there(home), "folders go back to Explorer, also from an older place");
    check(!starts && !shell, "nothing starts at sign-in");
    check(searches == 1, "Windows' searches are back");
    check(!there(L"Software\\HallTest\\Hall.Photo"), "no photo viewer stays");
    check(!there(L"Software\\HallTest\\.jpg"), "no empty key of a picture stays");
    check(RegGetValueW(HKEY_CURRENT_USER, png, L"Hall.Photo", RRF_RT_REG_SZ, nullptr, nullptr, nullptr) != ERROR_SUCCESS, "no longer offered for a picture");
    check(RegGetValueW(HKEY_CURRENT_USER, png, L"Other.Viewer", RRF_RT_REG_SZ, nullptr, nullptr, nullptr) == ERROR_SUCCESS, "the other programs stay");
    RegSetKeyValueW(HKEY_CURRENT_USER, SHELL_KEY, L"Shell", REG_SZ, L"other.exe", 20);
    starts = shell = searches = -1;
    setup_entries(true);
    check(shell == -1, "another shell stays");
    setup_entries(false);
    check(shell == -1 && searches == -1, "also when Hall goes");
    RegDeleteTreeW(HKEY_CURRENT_USER, L"Software\\HallTest");
    printf("%d checks, %d failed\n", checks, failed);
    return failed != 0;
}
