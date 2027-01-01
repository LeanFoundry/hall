// Switching things off and on again, on a service and registry keys of the test's own. The service is never started: it has no program.
// The firewall, the power plan and hibernation are only read.
#include "../host.h"
#define KEPT L"SOFTWARE\\HallTest\\Tuning"
#define USER_ROOT L"Software\\HallTest\\"
#define MACHINE_ROOT L"SOFTWARE\\HallTest\\"
#include "../tune.c"

static int failed, checks;
static void check(bool ok, const char *what) { checks++; if (!ok) { failed++; printf("FAILED %s\n", what); } }

static const char name[] = "HallTestService";
#define SERVICE (const uint8_t *)name, sizeof name - 1
static int state(void) { return wb_tune_service(SERVICE); }

static void services(SC_HANDLE all) {
    SC_HANDLE one = OpenServiceW(all, L"HallTestService", SERVICE_ALL_ACCESS); // left by a run that was cut off
    if (!one) one = CreateServiceW(all, L"HallTestService", L"Hall test", SERVICE_ALL_ACCESS, SERVICE_WIN32_OWN_PROCESS, SERVICE_DEMAND_START, SERVICE_ERROR_IGNORE, L"C:\\HallTest\\none.exe", nullptr, nullptr, nullptr, nullptr, nullptr);
    check(one, "a service of its own");
    if (!one) return;
    for (int type = 2; type <= 5; type++) {
        if (type == 4) continue;
        set_start_type(one, (DWORD)type);
        check(state() == type, "the start type is read");
        check(!wb_tune_service_set(SERVICE, false, 2) && state() == 4, "switched off");
        check(number(HKEY_LOCAL_MACHINE, KEPT, L"HallTestService", 0) == (DWORD)type, "written down");
        check(!wb_tune_service_set(SERVICE, false, 2) && number(HKEY_LOCAL_MACHINE, KEPT, L"HallTestService", 0) == (DWORD)type, "a second time keeps the note");
        check(!wb_tune_service_set(SERVICE, true, 2) && state() == type, "as it was before");
        check(!number(HKEY_LOCAL_MACHINE, KEPT, L"HallTestService", 0), "no note stays");
    }
    set_start_type(one, SERVICE_DISABLED);
    check(!wb_tune_service_set(SERVICE, true, 5) && state() == 5, "without a note Windows' usual way counts");
    DeleteService(one);
    CloseServiceHandle(one);
}

static void page_file(void) {
    static const wchar_t own[] = L"C:\\pagefile.sys 16 32\0D:\\pagefile.sys 0 0\0";
    wchar_t back[200];
    RegSetKeyValueW(HKEY_LOCAL_MACHINE, MEMORY, L"PagingFiles", REG_MULTI_SZ, own, sizeof own);
    RegSetKeyValueW(HKEY_LOCAL_MACHINE, MEMORY, L"ExistingPageFiles", REG_MULTI_SZ, own, sizeof own);
    check(wb_tune_space(0) == 1, "a page file");
    check(!wb_tune_space_set(0, false) && wb_tune_space(0) == 2, "off after a restart");
    check(!wb_tune_space_set(0, false), "off twice is no failure");
    RegSetKeyValueW(HKEY_LOCAL_MACHINE, MEMORY, L"ExistingPageFiles", REG_MULTI_SZ, L"\0", 4);
    check(wb_tune_space(0) == 0, "off");
    check(!wb_tune_space_set(0, true) && wb_tune_space(0) == 3, "on after a restart");
    check(list(MEMORY, L"PagingFiles", back, sizeof back) == sizeof own && !memcmp(back, own, sizeof own), "the drives and sizes from before");
    RegSetKeyValueW(HKEY_LOCAL_MACHINE, MEMORY, L"PagingFiles", REG_MULTI_SZ, L"\0", 4);
    check(!wb_tune_space_set(0, true) && list(MEMORY, L"PagingFiles", back, sizeof back) && !wcscmp(back, L"?:\\pagefile.sys"), "without a note Windows chooses");
}

static void bins(void) {
    wchar_t volume[64], key[200];
    GetVolumeNameForVolumeMountPointW(L"C:\\", volume, 64);
    wchar_t *id = wcschr(volume, L'{');
    id[38] = 0;
    swprintf(key, 200, BITBUCKET L"%ls", id);
    check(wb_tune_effect(3, -1) == 1, "the Recycle Bin is large when Windows says nothing");
    put(HKEY_CURRENT_USER, key, L"MaxCapacity", 1234);
    check(wb_tune_effect(3, 0) == 0 && number(HKEY_CURRENT_USER, key, L"MaxCapacity", 0) == 100, "100 MB");
    wb_tune_effect(3, 0);
    check(wb_tune_effect(3, 1) == 1 && number(HKEY_CURRENT_USER, key, L"MaxCapacity", 0) == 1234, "its size from before");
    put(HKEY_CURRENT_USER, key, L"MaxCapacity", 100);
    wb_tune_effect(3, 0);
    check(wb_tune_effect(3, 1) == 1 && !number(HKEY_CURRENT_USER, key, L"MaxCapacity", 0), "without a note Windows chooses");
}

static void shields(void) {
    check(wb_tune_shield(2) == 1, "updates are on when no rule says otherwise");
    check(!wb_tune_shield_set(2, false) && wb_tune_shield(2) == 0, "updates off");
    check(!wb_tune_shield_set(2, true) && wb_tune_shield(2) == 1, "updates on");
    check(!wb_tune_shield_set(2, true), "on twice is no failure");
    check(wb_tune_shield(3) == 0, "no memory integrity where Windows has none");
    check(!wb_tune_shield_set(3, true) && wb_tune_shield(3) == 1, "memory integrity on");
    check(!wb_tune_shield_set(3, false) && wb_tune_shield(3) == 0, "memory integrity off");

    put(HKEY_LOCAL_MACHINE, DEFENDER L"\\Features", L"TamperProtection", 5);
    check(wb_tune_shield_set(0, false) == 3, "Tamper Protection is respected");
    check(!number(HKEY_LOCAL_MACHINE, DEFENDER_RULE, L"DisableRealtimeMonitoring", 0), "and nothing is written then");
    check(wb_tune_shield_set(4, false) == 3 && number(HKEY_LOCAL_MACHINE, DEFENDER L"\\Features", L"TamperProtection", 0) == 5, "Hall never touches Tamper Protection");
    put(HKEY_LOCAL_MACHINE, DEFENDER L"\\Features", L"TamperProtection", 4);
    if (wb_tune_shield(0) < 0) { printf("Defender does not run: left out\n"); return; }
    check(wb_tune_shield(4) == 0, "Tamper Protection is read");
    check(wb_tune_shield(0) == 1, "Defender is on");
    check(!wb_tune_shield_set(0, false) && wb_tune_shield(0) == 0, "Defender off");
    check(!wb_tune_shield_set(0, true) && wb_tune_shield(0) == 1, "Defender on");
}

int main(void) {
    CoInitialize(nullptr);
    check(wb_tune_service((const uint8_t *)"HallNoSuchService", 17) == -1, "a service this PC does not have");
    check(wb_tune_service((const uint8_t *)"RpcSs", 5) == 10, "one that always runs");
    SC_HANDLE all = OpenSCManagerW(nullptr, nullptr, SC_MANAGER_CONNECT | SC_MANAGER_CREATE_SERVICE);
    if (all) {
        RegDeleteTreeW(HKEY_LOCAL_MACHINE, L"SOFTWARE\\HallTest");
        services(all);
        page_file();
        shields();
        RegDeleteTreeW(HKEY_LOCAL_MACHINE, L"SOFTWARE\\HallTest");
        CloseServiceHandle(all);
    } else {
        check(wb_tune_service_set((const uint8_t *)"Spooler", 7, true, 2) == 1, "only for an administrator");
        printf("not an administrator: services and protection left out\n");
    }
    RegDeleteTreeW(HKEY_CURRENT_USER, L"Software\\HallTest");
    if (own_account()) {
        check(wb_tune_effect(2, -1) == 1, "game recording is on when Windows says nothing");
        check(wb_tune_effect(2, 0) == 0, "off");
        check(wb_tune_effect(2, 1) == 1, "and on");
        put(HKEY_CURRENT_USER, GAMES, L"GameDVR_Enabled", 0);
        check(wb_tune_effect(2, -1) == 0, "off when one of its two switches is");
        bins();
        check(wb_tune_effect(0, -1) == 1, "transparency is on when Windows says nothing");
    } else printf("another account's session: effects left out\n");
    RegDeleteTreeW(HKEY_CURRENT_USER, L"Software\\HallTest");
    check(wb_tune_space(1) >= 0 && wb_tune_space(1) <= 1, "hibernation is read");
    check(wb_tune_shield(1) >= -1 && wb_tune_shield(1) <= 1, "the firewall is read");
    check(wb_tune_plan(-1) >= -1 && wb_tune_plan(-1) <= 1, "the power plan is read");
    printf("%d checks, %d failed\n", checks, failed);
    return failed != 0;
}
