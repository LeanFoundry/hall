// The switch "Open folders with WinBlood", on keys and a Start menu folder of its own.
#include "../host.h"
#include <shlobj.h>
#include <stdio.h>
#define CLASSES L"Software\\WinBloodTest\\"
static HRESULT test_folder(const GUID *, DWORD, HANDLE, wchar_t **out) {
    *out = CoTaskMemAlloc(MAX_PATH * 2);
    GetModuleFileNameW(nullptr, *out, MAX_PATH);
    *wcsrchr(*out, L'\\') = 0;
    return S_OK;
}
#define SHGetKnownFolderPath test_folder
#define SHChangeNotify(...) ((void)0)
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
    swprintf(link, MAX_PATH, L"%ls\\WinBlood Files.lnk", folder);
    GetModuleFileNameW(nullptr, self, MAX_PATH);
    RegDeleteTreeW(HKEY_CURRENT_USER, L"Software\\WinBloodTest");
    const wchar_t *other = L"Software\\WinBloodTest\\Directory\\shell\\BashHere\\command", *drive = L"Software\\WinBloodTest\\Drive\\shell\\open\\command";
    RegSetKeyValueW(HKEY_CURRENT_USER, other, nullptr, REG_SZ, L"bash", 10);

    check(!wb_folders(-1), "off at first");
    check(wb_folders(1), "on");
    RegGetValueW(HKEY_CURRENT_USER, drive, nullptr, RRF_RT_REG_SZ, nullptr, value, &size);
    swprintf(want, 1100, L"\"%ls\" --files \"%%1\"", self);
    check(!wcscmp(value, want), "the command of a drive");
    check(RegGetValueW(HKEY_CURRENT_USER, drive, L"DelegateExecute", RRF_RT_REG_SZ, nullptr, nullptr, nullptr) == ERROR_SUCCESS, "no component of Windows before it");
    check(GetFileAttributesW(link) != INVALID_FILE_ATTRIBUTES, "the Start menu entry");
    check(!wb_folders(0), "off again");
    check(there(other), "other entries of the folder menu stay");
    check(!there(L"Software\\WinBloodTest\\Directory\\shell\\open"), "nothing of ours stays");
    check(!there(L"Software\\WinBloodTest\\Drive\\shell"), "no empty key stays");
    check(GetFileAttributesW(link) == INVALID_FILE_ATTRIBUTES, "no Start menu entry stays");
    RegSetKeyValueW(HKEY_CURRENT_USER, drive, nullptr, REG_SZ, L"other.exe", 20);
    wb_folders(0);
    check(there(drive), "another program's entry stays");

    const wchar_t *open = L"Software\\WinBloodTest\\WinBlood.Photo\\shell\\open\\command", *png = L"Software\\WinBloodTest\\.png\\OpenWithProgids";
    RegSetKeyValueW(HKEY_CURRENT_USER, png, L"Other.Viewer", REG_SZ, L"", 2);
    photo_types();
    size = sizeof value;
    RegGetValueW(HKEY_CURRENT_USER, open, nullptr, RRF_RT_REG_SZ, nullptr, value, &size);
    swprintf(want, 1100, L"\"%ls\" --photo \"%%1\"", self);
    check(!wcscmp(value, want), "the command for a picture");
    size = sizeof value;
    RegGetValueW(HKEY_CURRENT_USER, L"Software\\WinBloodTest\\WinBlood.Photo\\DefaultIcon", nullptr, RRF_RT_REG_SZ, nullptr, value, &size);
    check(!wcschr(value, L'%'), "the icon's path is complete");
    check(RegGetValueW(HKEY_CURRENT_USER, png, L"WinBlood.Photo", RRF_RT_REG_SZ, nullptr, nullptr, nullptr) == ERROR_SUCCESS, "offered for a picture");
    check(RegGetValueW(HKEY_CURRENT_USER, png, L"Other.Viewer", RRF_RT_REG_SZ, nullptr, nullptr, nullptr) == ERROR_SUCCESS, "beside the other programs");
    check(RegGetValueW(HKEY_CURRENT_USER, L"Software\\WinBloodTest\\.png", nullptr, RRF_RT_REG_SZ, nullptr, nullptr, nullptr) != ERROR_SUCCESS, "the program in use stays");
    RegDeleteTreeW(HKEY_CURRENT_USER, L"Software\\WinBloodTest");
    printf("%d checks, %d failed\n", checks, failed);
    return failed != 0;
}
