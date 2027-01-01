// Switching things off and on again, on a service and registry keys of the test's own. The service is never started: it has no program.
// The firewall, the power plan and hibernation are only read.
#include "../host.h"
#define KEPT L"SOFTWARE\\HallTest\\Tuning"
#define USER_ROOT L"Software\\HallTest\\"
#define MACHINE_ROOT L"SOFTWARE\\HallTest\\"
#define NETWORK HKEY_LOCAL_MACHINE, MACHINE_ROOT
#define INDEX_SERVICE "HallTestService"
#define AI_SERVICES { "HallTestService", 3 }
#define END_IDLE false // the real Edge and search window stay
#include "../tune.c"

static int failed, checks;
static void check(bool ok, const char *what) { checks++; if (!ok) { failed++; printf("FAILED %s\n", what); } }

static const char name[] = "HallTestService";
#define SERVICE (const uint8_t *)name, sizeof name - 1
static int state(void) { return wb_tune_service(SERVICE); }

static DWORD rule(const wchar_t *key, const wchar_t *name) { return number(HKEY_LOCAL_MACHINE, key, name, 99); }

// Needs the test's service.
static void artificial(void) {
    const wchar_t *ai = WINDOWS_RULES L"WindowsAI", *copilot = WINDOWS_RULES L"WindowsCopilot";
    put(HKEY_LOCAL_MACHINE, copilot, L"TurnOffWindowsCopilot", 1); // off before Hall
    put(HKEY_LOCAL_MACHINE, ai, L"AllowRecallEnablement", 1);
    check(wb_tune_rule(AI) == 1, "AI is on while a part of it is");
    check(!wb_tune_rule_set(AI, false) && wb_tune_rule(AI) == 0, "AI off");
    check(state() == 4 && rule(ai, L"AllowRecallEnablement") == 0 && rule(ai, L"DisableClickToDo") == 1, "its service and its rules");
    drop(ai, L"DisableClickToDo");
    check(wb_tune_rule(AI) == 1, "another program switched a part on");
    check(!wb_tune_rule_set(AI, false) && !wb_tune_rule_set(AI, false) && wb_tune_rule(AI) == 0, "off again, and twice is no failure");
    check(!wb_tune_rule_set(AI, true) && wb_tune_rule(AI) == 1 && state() == 5, "AI on, its service as before");
    check(rule(copilot, L"TurnOffWindowsCopilot") == 1 && rule(ai, L"AllowRecallEnablement") == 1 && rule(ai, L"DisableClickToDo") == 99, "every rule as it was before");
}

// Needs the test's service.
static void searches(SC_HANDLE one) {
    set_start_type(one, 5);
    wb_tune_searches(false);
    check(wb_tune_rule(SEARCH) == 0 && state() == 4, "Hall Shell switches both searches off");
    wb_tune_searches(false);
    wb_tune_searches(true);
    check(wb_tune_rule(SEARCH) == 1 && state() == 5, "and on again without it, also after two times off");
    check(rule(KEPT, L"ShellSearch") == 99, "no note stays");
    wb_tune_service_set(SERVICE, false, 5);
    wb_tune_searches(false);
    check(wb_tune_rule(SEARCH) == 0 && state() == 4, "the other one off");
    wb_tune_searches(true);
    check(wb_tune_rule(SEARCH) == 1 && state() == 4, "what the user had switched off stays off");
    wb_tune_rule_set(SEARCH, false);
    wb_tune_searches(false);
    wb_tune_searches(true);
    check(wb_tune_rule(SEARCH) == 0 && state() == 4 && rule(KEPT, L"ShellSearch") == 99, "also when that was both");
    wb_tune_rule_set(SEARCH, true);
    wb_tune_service_set(SERVICE, true, 5);
}

static void policies(void) {
    for (int which = WIDGETS; which <= EDGE; which++) {
        check(wb_tune_rule(which) == 1, "on when no rule says otherwise");
        check(!wb_tune_rule_set(which, false) && wb_tune_rule(which) == 0, "switched off");
        check(!wb_tune_rule_set(which, true) && wb_tune_rule(which) == 1, "switched on");
    }
    put(HKEY_LOCAL_MACHINE, WIDGET_RULES, OLD_WIDGET_RULE, 0);
    check(wb_tune_rule(WIDGETS) == 0 && !wb_tune_rule_set(WIDGETS, true) && wb_tune_rule(WIDGETS) == 1, "widgets on although the older rule had them off");
    check(rule(EDGE_RULES, L"StartupBoostEnabled") == 99 && rule(KEPT, L"Rule3") == 99, "nothing stays behind");
    put(HKEY_LOCAL_MACHINE, WINDOWS_RULES L"Windows Search", L"DisableSearch", 1);
    check(wb_tune_rule(SEARCH) == 0 && !wb_tune_rule_set(SEARCH, true) && wb_tune_rule(SEARCH) == 1, "on although it was off before Hall");
}

static void sharing(void) {
    DWORD own[] = { 3, 1 };
    check(!set_shared(false) && number(DOWNLOADS, L"DownloadMode", 99) == 0, "no updates from other PCs");
    check(!set_shared(true) && number(DOWNLOADS, L"DownloadMode", 99) == 99, "no value, as before");
    for (int i = 0; i < 2; i++) {
        put(DOWNLOADS, L"DownloadMode", own[i]);
        check(!set_shared(false) && !set_shared(false) && number(DOWNLOADS, L"DownloadMode", 99) == 0, "off, and twice is no failure");
        check(!set_shared(true) && number(DOWNLOADS, L"DownloadMode", 99) == own[i] && rule(KEPT, L"DownloadMode") == 99, "the value from before, and no note stays");
    }
    put(DOWNLOADS, L"DownloadMode", 0); // off in Windows' settings
    check(!set_shared(true) && number(DOWNLOADS, L"DownloadMode", 99) == 99, "on without a note: Windows' usual way");
}

static void picture(void) {
    wchar_t path[MAX_PATH];
    put_text(DESKTOP, L"WallPaper", L"C:\\own.jpg");
    picture_setting(false);
    check(!text(DESKTOP, L"WallPaper", path), "no picture");
    picture_setting(false);
    picture_setting(true);
    check(text(DESKTOP, L"WallPaper", path) && !wcscmp(path, L"C:\\own.jpg"), "the picture from before");
    picture_setting(false);
    RegDeleteKeyValueW(HKEY_CURRENT_USER, HALL, L"Picture");
    picture_setting(true);
    check(text(DESKTOP, L"WallPaper", path) && wcsstr(path, L"TranscodedWallpaper"), "without a note Explorer's copy");
}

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
    artificial();
    searches(one);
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

static void split(void) {
    put(HKEY_LOCAL_MACHINE, CONTROL, SPLIT, 3000000);
    check(wb_tune_space(3) == 1, "a process for each service");
    check(!wb_tune_space_set(3, false) && wb_tune_space(3) == 2, "grouped after a restart");
    check(!wb_tune_space_set(3, false) && rule(KEPT, SPLIT) == 3000000, "grouped twice keeps the note");
    check(!wb_tune_space_set(3, true) && wb_tune_space(3) == 1, "back before the restart: nothing to wait for");
    check(rule(CONTROL, SPLIT) == 3000000 && rule(KEPT, SPLIT) == 99, "the value from before, and no note stays");
    wb_tune_space_set(3, false);
    RegDeleteKeyW(HKEY_LOCAL_MACHINE, KEPT L"\\Restart"); // as a restart does
    check(wb_tune_space(3) == 0, "grouped");
    check(!wb_tune_space_set(3, true) && wb_tune_space(3) == 3, "separate after a restart");
    put(HKEY_LOCAL_MACHINE, CONTROL, SPLIT, 0xFFFFFFFF);
    check(!wb_tune_space_set(3, true) && rule(CONTROL, SPLIT) == USUAL_SPLIT, "without a note Windows' usual value");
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
        split();
        sharing();
        shields();
        policies();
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
        picture();
        check(wb_tune_effect(0, -1) == 1, "transparency is on when Windows says nothing");
    } else printf("another account's session: effects left out\n");
    RegDeleteTreeW(HKEY_CURRENT_USER, L"Software\\HallTest");
    check(wb_tune_space(1) >= 0 && wb_tune_space(1) <= 1, "hibernation is read");
    check(wb_tune_rule(SHARING) >= 0 && wb_tune_rule(SHARING) <= 1, "Windows tells whether updates come from other PCs");
    check(wb_tune_shield(1) >= -1 && wb_tune_shield(1) <= 1, "the firewall is read");
    check(wb_tune_plan(-1) >= -1 && wb_tune_plan(-1) <= 1, "the power plan is read");
    printf("%d checks, %d failed\n", checks, failed);
    return failed != 0;
}
