// What the tuning window reads and changes in Windows: services, effects, the power plan and protection.
// What a service, the page file and the firewall were like is written down before they are switched off; switching them on brings exactly that back.
#include "host.h"
#include <netfw.h>
#include <powrprof.h>
#include <wtsapi32.h>

#ifndef TUNE_CLASS
#define TUNE_CLASS L"HallTune"
#endif
#ifndef KEPT // the test has its own
#define KEPT L"SOFTWARE\\Hall\\Tuning" // in HKEY_LOCAL_MACHINE: only an administrator can change what is brought back
#define USER_ROOT L""
#define MACHINE_ROOT L""
#endif

static DWORD number(HKEY root, const wchar_t *key, const wchar_t *name, DWORD otherwise) {
    DWORD value, size = sizeof value;
    return RegGetValueW(root, key, name, RRF_RT_REG_DWORD, nullptr, &value, &size) ? otherwise : value;
}

static LSTATUS put(HKEY root, const wchar_t *key, const wchar_t *name, DWORD value) { return RegSetKeyValueW(root, key, name, REG_DWORD, &value, sizeof value); }

static int answer(LSTATUS got) { return !got ? 0 : got == ERROR_ACCESS_DENIED ? 1 : 2; }

// ---------------------------------------------------------------- services

static SC_HANDLE open_service(const wchar_t *name, DWORD access) {
    SC_HANDLE all = OpenSCManagerW(nullptr, nullptr, SC_MANAGER_CONNECT), one = all ? OpenServiceW(all, name, access) : nullptr;
    DWORD error = GetLastError();
    if (all) CloseServiceHandle(all);
    SetLastError(error);
    return one;
}

// 2 automatic, 3 manual, 4 disabled, 5 delayed; 0: not known.
static DWORD start_type(SC_HANDLE one) {
    union { QUERY_SERVICE_CONFIGW config; BYTE room[8192]; } u;
    SERVICE_DELAYED_AUTO_START_INFO late = { 0 };
    DWORD need;
    if (!QueryServiceConfigW(one, &u.config, sizeof u, &need)) return 0;
    QueryServiceConfig2W(one, SERVICE_CONFIG_DELAYED_AUTO_START_INFO, (BYTE *)&late, sizeof late, &need);
    return u.config.dwStartType == SERVICE_AUTO_START && late.fDelayedAutostart ? 5 : u.config.dwStartType;
}

static bool set_start_type(SC_HANDLE one, DWORD type) {
    if (!ChangeServiceConfigW(one, SERVICE_NO_CHANGE, type == 5 ? SERVICE_AUTO_START : type, SERVICE_NO_CHANGE, nullptr, nullptr, nullptr, nullptr, nullptr, nullptr, nullptr)) return false;
    SERVICE_DELAYED_AUTO_START_INFO late = { type == 5 };
    return (type != SERVICE_AUTO_START && type != 5) || ChangeServiceConfig2W(one, SERVICE_CONFIG_DELAYED_AUTO_START_INFO, &late);
}

// The start type, and 8 more while it runs. -1: this PC has no such service.
int32_t wb_tune_service(const uint8_t *name, size_t len) {
    wchar_t n[257];
    SERVICE_STATUS now = { 0 };
    widen(name, len, n, 257);
    SC_HANDLE one = open_service(n, SERVICE_QUERY_CONFIG | SERVICE_QUERY_STATUS);
    if (!one) return -1;
    int type = (int)start_type(one);
    QueryServiceStatus(one, &now);
    CloseServiceHandle(one);
    return !type ? -1 : type | (now.dwCurrentState > SERVICE_STOPPED ? 8 : 0);
}

// `usual`: the start type when none is written down. Returns 0 done, 1 only for an administrator, 2 failed.
int32_t wb_tune_service_set(const uint8_t *name, size_t len, bool on, int32_t usual) {
    wchar_t n[257];
    SERVICE_STATUS now;
    widen(name, len, n, 257);
    SC_HANDLE one = open_service(n, SERVICE_QUERY_CONFIG | SERVICE_CHANGE_CONFIG | SERVICE_START | SERVICE_STOP);
    if (!one) return answer((LSTATUS)GetLastError());
    DWORD was = start_type(one);
    bool done = false;
    if (on) {
        DWORD type = number(HKEY_LOCAL_MACHINE, KEPT, n, (DWORD)usual);
        if (type != 2 && type != 3 && type != 5) type = (DWORD)usual;
        done = set_start_type(one, type);
        if (done) {
            RegDeleteKeyValueW(HKEY_LOCAL_MACHINE, KEPT, n);
            if (type != 3) StartServiceW(one, 0, nullptr); // a manual one starts when it is needed
        }
    } else if (was && was != SERVICE_DISABLED) {
        // Without the note there would be no way back, so nothing is changed then.
        done = !put(HKEY_LOCAL_MACHINE, KEPT, n, was) && set_start_type(one, SERVICE_DISABLED);
        // One that cannot be stopped now is gone after a restart; the window says so.
        if (done) ControlService(one, SERVICE_CONTROL_STOP, &now);
    } else done = was == SERVICE_DISABLED;
    CloseServiceHandle(one);
    return done ? 0 : 2;
}

// ---------------------------------------------------------------- effects

// False after another person's password was given for "run as administrator": what follows would change that person's account.
static bool own_account(void) {
    wchar_t *user = nullptr, *domain = nullptr, name[257] = L"", place[257] = L"";
    DWORD size, a = 257, b = 257;
    union { TOKEN_USER user; BYTE room[256]; } u;
    HANDLE token;
    SID_NAME_USE use;
    bool known = false;
    if (OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &token)) {
        known = GetTokenInformation(token, TokenUser, &u, sizeof u, &size) && LookupAccountSidW(nullptr, u.user.User.Sid, name, &a, place, &b, &use);
        CloseHandle(token);
    }
    known = known && WTSQuerySessionInformationW(WTS_CURRENT_SERVER_HANDLE, WTS_CURRENT_SESSION, WTSUserName, &user, &size)
        && WTSQuerySessionInformationW(WTS_CURRENT_SERVER_HANDLE, WTS_CURRENT_SESSION, WTSDomainName, &domain, &size)
        && !_wcsicmp(name, user) && !_wcsicmp(place, domain);
    if (user) WTSFreeMemory(user);
    if (domain) WTSFreeMemory(domain);
    return known;
}

#define THEMES USER_ROOT L"Software\\Microsoft\\Windows\\CurrentVersion\\Themes\\Personalize"
#define CAPTURE USER_ROOT L"Software\\Microsoft\\Windows\\CurrentVersion\\GameDVR"
#define GAMES USER_ROOT L"System\\GameConfigStore"

#define BITBUCKET USER_ROOT L"Software\\Microsoft\\Windows\\CurrentVersion\\Explorer\\BitBucket\\Volume\\"
#define BINS USER_ROOT L"Software\\Hall\\RecycleBin"
#define SMALL 100 // MB for each drive

// The Recycle Bin's size on every fixed drive, switched as below. Returns true while one of them has more than SMALL.
static bool large_bins(int want) {
    bool large = false;
    for (wchar_t root[] = L"A:\\"; *root <= L'Z'; ++*root) {
        wchar_t volume[64], key[200];
        if (GetDriveTypeW(root) != DRIVE_FIXED || !GetVolumeNameForVolumeMountPointW(root, volume, 64)) continue;
        wchar_t *id = wcschr(volume, L'{'), *end = wcschr(volume, L'}');
        if (!id || !end) continue;
        end[1] = 0;
        swprintf(key, 200, BITBUCKET L"%ls", id);
        DWORD now = number(HKEY_CURRENT_USER, key, L"MaxCapacity", 0), before = number(HKEY_CURRENT_USER, BINS, id, 0);
        // No size: Windows works out its own, and there is nothing to write down.
        if (want == 0 && (!now || (now > SMALL && !put(HKEY_CURRENT_USER, BINS, id, now)))) put(HKEY_CURRENT_USER, key, L"MaxCapacity", SMALL);
        if (want == 1 && now && now <= SMALL) {
            if (before) put(HKEY_CURRENT_USER, key, L"MaxCapacity", before); else RegDeleteKeyValueW(HKEY_CURRENT_USER, key, L"MaxCapacity");
            RegDeleteKeyValueW(HKEY_CURRENT_USER, BINS, id);
        }
        now = number(HKEY_CURRENT_USER, key, L"MaxCapacity", 0);
        large |= !now || now > SMALL;
    }
    return large;
}

// 0 transparency, 1 animations, 2 game recording, 3 a Recycle Bin of more than 100 MB. `want` 1 or 0 switches it, -1 only asks. Returns what is on now; -1: not for this account.
int32_t wb_tune_effect(int32_t which, int32_t want) {
    static int own = -1;
    if (own < 0) own = own_account();
    if (!own) return -1;
    if (which == 0) {
        if (want >= 0) {
            DWORD_PTR heard;
            put(HKEY_CURRENT_USER, THEMES, L"EnableTransparency", (DWORD)want);
            SendMessageTimeoutW(HWND_BROADCAST, WM_SETTINGCHANGE, 0, (LPARAM)L"ImmersiveColorSet", SMTO_ABORTIFHUNG, 200, &heard);
        }
        return number(HKEY_CURRENT_USER, THEMES, L"EnableTransparency", 1) != 0;
    }
    if (which == 1) {
        BOOL on = TRUE;
        if (want >= 0) SystemParametersInfoW(SPI_SETCLIENTAREAANIMATION, 0, (void *)(intptr_t)want, SPIF_UPDATEINIFILE | SPIF_SENDCHANGE);
        SystemParametersInfoW(SPI_GETCLIENTAREAANIMATION, 0, &on, 0);
        return on != 0;
    }
    if (which == 3) return large_bins(want);
    if (want >= 0) {
        put(HKEY_CURRENT_USER, CAPTURE, L"AppCaptureEnabled", (DWORD)want);
        put(HKEY_CURRENT_USER, GAMES, L"GameDVR_Enabled", (DWORD)want);
    }
    return number(HKEY_CURRENT_USER, CAPTURE, L"AppCaptureEnabled", 1) && number(HKEY_CURRENT_USER, GAMES, L"GameDVR_Enabled", 1);
}

// ---------------------------------------------------------------- the power plan

#define PLANS L"Software\\Hall"

// As above, for Windows' plan "High performance". Switched off, the plan from before comes back. -1: this PC does not have it.
int32_t wb_tune_plan(int32_t want) {
    static const GUID fast = { 0x8c5e7fda, 0xe8bf, 0x4a96, { 0x9a, 0x85, 0xa6, 0xe2, 0x3a, 0x8c, 0x63, 0x5c } };
    static const GUID balanced = { 0x381b4222, 0xf694, 0x41f0, { 0x96, 0x85, 0xff, 0x5b, 0xb2, 0x60, 0xdf, 0x2e } };
    bool there = false;
    GUID plan, *now = nullptr;
    DWORD size = sizeof plan;
    for (ULONG i = 0; !there && !PowerEnumerate(nullptr, nullptr, nullptr, ACCESS_SCHEME, i, (UCHAR *)&plan, &size); i++, size = sizeof plan) there = IsEqualGUID(&plan, &fast);
    if (!there || PowerGetActiveScheme(nullptr, &now)) return -1;
    bool on = IsEqualGUID(now, &fast);
    if (want == 1 && !on && !RegSetKeyValueW(HKEY_CURRENT_USER, PLANS, L"PlanBefore", REG_BINARY, now, sizeof *now)) on = !PowerSetActiveScheme(nullptr, &fast);
    if (want == 0 && on) {
        size = sizeof plan;
        if (RegGetValueW(HKEY_CURRENT_USER, PLANS, L"PlanBefore", RRF_RT_REG_BINARY, nullptr, &plan, &size) || size != sizeof plan) plan = balanced;
        // A plan that was deleted since gives way to the one every PC has.
        on = PowerSetActiveScheme(nullptr, &plan) && PowerSetActiveScheme(nullptr, &balanced);
        if (!on) RegDeleteKeyValueW(HKEY_CURRENT_USER, PLANS, L"PlanBefore");
    }
    LocalFree(now);
    return on;
}

// ---------------------------------------------------------------- room on the disk

#define MEMORY MACHINE_ROOT L"SYSTEM\\CurrentControlSet\\Control\\Session Manager\\Memory Management"
#define RESTORE MACHINE_ROOT L"SOFTWARE\\Microsoft\\Windows NT\\CurrentVersion\\SystemRestore"
#define SHADOWS MACHINE_ROOT L"SOFTWARE\\Microsoft\\Windows NT\\CurrentVersion\\SPP\\Clients"

// A list of texts, each with its end, and one more end. Returns its size in bytes; an empty or missing one: 0.
static DWORD list(const wchar_t *key, const wchar_t *name, wchar_t *out, DWORD size) {
    return RegGetValueW(HKEY_LOCAL_MACHINE, key, name, RRF_RT_REG_MULTI_SZ, nullptr, out, &size) || !*out ? 0 : size;
}

// 0 page file, 1 hibernation, 2 restore points. 1 on, 0 off; 3 and 2 the same after a restart.
int32_t wb_tune_space(int32_t which) {
    wchar_t text[2048];
    if (which == 0) {
        bool on = list(MEMORY, L"PagingFiles", text, sizeof text), now = list(MEMORY, L"ExistingPageFiles", text, sizeof text);
        return on | (on != now ? 2 : 0);
    }
    if (which == 1) {
        SYSTEM_POWER_CAPABILITIES can = { 0 };
        return GetPwrCapabilities(&can) && can.HiberFilePresent;
    }
    return number(HKEY_LOCAL_MACHINE, RESTORE, L"RPSessionInterval", 0) != 0;
}

static int set_page_file(bool on) {
    wchar_t text[2048];
    DWORD size = list(on ? KEPT : MEMORY, L"PagingFiles", text, sizeof text);
    if (!on && !size) return 0;
    if (!on) {
        int code = answer(RegSetKeyValueW(HKEY_LOCAL_MACHINE, KEPT, L"PagingFiles", REG_MULTI_SZ, text, size));
        return code ? code : answer(RegSetKeyValueW(HKEY_LOCAL_MACHINE, MEMORY, L"PagingFiles", REG_MULTI_SZ, L"\0", 4));
    }
    static const wchar_t usual[] = L"?:\\pagefile.sys\0"; // Windows chooses the drive and the size
    int code = answer(RegSetKeyValueW(HKEY_LOCAL_MACHINE, MEMORY, L"PagingFiles", REG_MULTI_SZ, size ? text : usual, size ? size : sizeof usual));
    if (!code) RegDeleteKeyValueW(HKEY_LOCAL_MACHINE, KEPT, L"PagingFiles");
    return code;
}

static int set_hibernation(bool on) {
    TOKEN_PRIVILEGES may = { .PrivilegeCount = 1, .Privileges[0].Attributes = SE_PRIVILEGE_ENABLED };
    HANDLE token;
    BOOLEAN want = on;
    if (OpenProcessToken(GetCurrentProcess(), TOKEN_ADJUST_PRIVILEGES, &token)) {
        if (LookupPrivilegeValueW(nullptr, L"SeCreatePagefilePrivilege", &may.Privileges[0].Luid)) AdjustTokenPrivileges(token, FALSE, &may, 0, nullptr, nullptr);
        CloseHandle(token);
    }
    LONG got = CallNtPowerInformation(SystemReserveHiberFile, &want, sizeof want, nullptr, 0);
    if (got && on) { // Windows writes down that it is on all the same
        want = FALSE;
        CallNtPowerInformation(SystemReserveHiberFile, &want, sizeof want, nullptr, 0);
    }
    return !got ? 0 : on && got == (LONG)0xC00000BB ? 4 : 2; // STATUS_NOT_SUPPORTED
}

// Windows has no plain function for this, but a PowerShell command.
static int set_restore_points(bool on) {
    wchar_t drives[64] = L"", clients[2048], folder[MAX_PATH], line[MAX_PATH + 200];
    DWORD size = sizeof drives;
    if (on) {
        if (RegGetValueW(HKEY_LOCAL_MACHINE, KEPT, L"RestorePoints", RRF_RT_REG_SZ, nullptr, drives, &size)) *drives = 0;
    } else if (list(SHADOWS, L"{09F7EDC5-294E-4180-AF6A-FB0E6A0E9513}", clients, sizeof clients)) {
        // One text for each drive: \\?\Volume{...}\:(C%3A)
        for (const wchar_t *one = clients; *one && wcslen(drives) < 50; one += wcslen(one) + 1) {
            const wchar_t *at = wcsstr(one, L"%3A)");
            if (at && at > one && iswalpha(at[-1])) swprintf(drives + wcslen(drives), 8, L"%ls'%lc:\\'", *drives ? L"," : L"", at[-1]);
        }
    }
    if (!*drives) wcscpy(drives, L"$env:SystemDrive+'\\'");
    if (!on) {
        int code = answer(RegSetKeyValueW(HKEY_LOCAL_MACHINE, KEPT, L"RestorePoints", REG_SZ, drives, (DWORD)(wcslen(drives) + 1) * 2));
        if (code) return code;
    }
    GetSystemDirectoryW(folder, MAX_PATH);
    swprintf(line, MAX_PATH + 200, L"\"%ls\\WindowsPowerShell\\v1.0\\powershell.exe\" -NoProfile -NonInteractive -Command \"%ls-ComputerRestore -Drive (%ls)\"", folder, on ? L"Enable" : L"Disable", drives);
    STARTUPINFOW start = { .cb = sizeof start };
    PROCESS_INFORMATION made;
    if (!CreateProcessW(nullptr, line, nullptr, nullptr, FALSE, CREATE_NO_WINDOW, nullptr, folder, &start, &made)) return 2;
    WaitForSingleObject(made.hProcess, 60000);
    CloseHandle(made.hThread);
    CloseHandle(made.hProcess);
    if ((wb_tune_space(2) == 1) != on) return 2;
    if (on) RegDeleteKeyValueW(HKEY_LOCAL_MACHINE, KEPT, L"RestorePoints");
    return 0;
}

// Returns 0 done, 1 only for an administrator, 2 failed, 4 this PC cannot.
int32_t wb_tune_space_set(int32_t which, bool on) {
    if (!as_admin(nullptr)) return 1;
    return which == 0 ? set_page_file(on) : which == 1 ? set_hibernation(on) : set_restore_points(on);
}

// ---------------------------------------------------------------- protection

#define DEFENDER MACHINE_ROOT L"SOFTWARE\\Microsoft\\Windows Defender"
#define DEFENDER_RULE MACHINE_ROOT L"SOFTWARE\\Policies\\Microsoft\\Windows Defender\\Real-Time Protection"
#define UPDATE_RULE MACHINE_ROOT L"SOFTWARE\\Policies\\Microsoft\\Windows\\WindowsUpdate\\AU"
#define INTEGRITY MACHINE_ROOT L"SYSTEM\\CurrentControlSet\\Control\\DeviceGuard\\Scenarios\\HypervisorEnforcedCodeIntegrity"

static const NET_FW_PROFILE_TYPE2 profiles[] = { NET_FW_PROFILE2_DOMAIN, NET_FW_PROFILE2_PRIVATE, NET_FW_PROFILE2_PUBLIC };

static INetFwPolicy2 *firewall(void) {
    static const GUID class = { 0xe2b3c97f, 0x6ae1, 0x41ac, { 0x81, 0x7a, 0xf6, 0xf9, 0x21, 0x66, 0xd7, 0xdd } };
    static const GUID face = { 0x98325047, 0xc671, 0x4174, { 0x8d, 0x81, 0xde, 0xfc, 0xd3, 0xf0, 0x31, 0x86 } };
    static INetFwPolicy2 *kept;
    if (!kept && FAILED(CoCreateInstance(&class, nullptr, CLSCTX_INPROC_SERVER, &face, (void **)&kept))) kept = nullptr;
    return kept;
}

// One bit for each kind of network where the firewall is on. -1: it does not answer.
static int firewall_on(void) {
    INetFwPolicy2 *f = firewall();
    int on = 0;
    for (int i = 0; i < 3; i++) {
        VARIANT_BOOL one;
        if (!f || FAILED(INetFwPolicy2_get_FirewallEnabled(f, profiles[i], &one))) return -1;
        if (one) on |= 1 << i;
    }
    return on;
}

// Nobody but the user can switch Defender off while this is on, and that is how it stays.
static bool tamper_protected(void) { return number(HKEY_LOCAL_MACHINE, DEFENDER L"\\Features", L"TamperProtection", 0) & 1; }

// 0 Defender's real-time protection, 1 firewall, 2 automatic updates, 3 memory integrity, 4 Tamper Protection. 1 on, 0 off, -1 not on this PC.
int32_t wb_tune_shield(int32_t which) {
    if (which == 0 || which == 4) {
        int state = wb_tune_service((const uint8_t *)"WinDefend", 9);
        if (state < 0 || !(state & 8)) return -1; // another program protects this PC
        if (which == 4 || tamper_protected()) return tamper_protected(); // while it is on, Windows does not look at the rule
        return !number(HKEY_LOCAL_MACHINE, DEFENDER_RULE, L"DisableRealtimeMonitoring", 0) && !number(HKEY_LOCAL_MACHINE, DEFENDER L"\\Real-Time Protection", L"DisableRealtimeMonitoring", 0);
    }
    if (which == 1) { int on = firewall_on(); return on < 0 ? -1 : on != 0; }
    if (which == 2) return !number(HKEY_LOCAL_MACHINE, UPDATE_RULE, L"NoAutoUpdate", 0);
    return number(HKEY_LOCAL_MACHINE, INTEGRITY, L"Enabled", 0) != 0;
}

static LSTATUS drop(const wchar_t *key, const wchar_t *name) {
    LSTATUS got = RegDeleteKeyValueW(HKEY_LOCAL_MACHINE, key, name);
    return got == ERROR_FILE_NOT_FOUND ? ERROR_SUCCESS : got;
}

// Returns 0 done, 1 only for an administrator, 2 failed, 3 the user has to switch Tamper Protection.
int32_t wb_tune_shield_set(int32_t which, bool on) {
    if (which == 4) return 3;
    if (which == 0) {
        if (!on && tamper_protected()) return 3;
        if (!on) return answer(put(HKEY_LOCAL_MACHINE, DEFENDER_RULE, L"DisableRealtimeMonitoring", 1));
        int code = answer(drop(DEFENDER_RULE, L"DisableRealtimeMonitoring"));
        return code ? code : wb_tune_shield(0) == 1 ? 0 : 2;
    }
    if (which == 1) {
        INetFwPolicy2 *f = firewall();
        int was = firewall_on(), want = on ? (int)number(HKEY_LOCAL_MACHINE, KEPT, L"Firewall", 7) & 7 : 0;
        if (was < 0) return 2;
        if (!want && on) want = 7;
        if (!on && was) {
            int code = answer(put(HKEY_LOCAL_MACHINE, KEPT, L"Firewall", (DWORD)was));
            if (code) return code;
        }
        for (int i = 0; i < 3; i++) {
            HRESULT got = INetFwPolicy2_put_FirewallEnabled(f, profiles[i], want >> i & 1 ? VARIANT_TRUE : VARIANT_FALSE);
            if (FAILED(got)) return got == E_ACCESSDENIED ? 1 : 2;
        }
        if (on) drop(KEPT, L"Firewall");
        return firewall_on() == want ? 0 : 2; // a company's rules may say otherwise
    }
    if (which == 2) return answer(on ? drop(UPDATE_RULE, L"NoAutoUpdate") : put(HKEY_LOCAL_MACHINE, UPDATE_RULE, L"NoAutoUpdate", 1));
    return answer(put(HKEY_LOCAL_MACHINE, INTEGRITY, L"Enabled", on));
}

// ---------------------------------------------------------------- the window

// True when this program runs as administrator. With `what` from 0 up, Windows asks the user for that, and the new window does `what` first.
bool wb_tune_admin(int32_t what) {
    wchar_t how[32];
    swprintf(how, 32, L"--tune again %d", what);
    return as_admin(what < 0 ? nullptr : how);
}

// With `choice` a question; without, a message.
bool wb_tune_ask(const uint8_t *text, size_t len, bool choice) {
    wchar_t t[1024];
    widen(text, len, t, 1024);
    return MessageBoxW(window, t, L"Hall Tuning", MB_ICONWARNING | (choice ? MB_YESNO | MB_DEFBUTTON2 : MB_OK)) == IDYES;
}

static bool message(UINT, WPARAM, LPARAM) { return false; }
static bool field_message(int, UINT, WPARAM) { return false; }

// See frame_make. False: a window is open already and comes to the front instead, unless `again`.
bool wb_tune_start(const BarInfo *at, bool again) {
    HWND open = again ? nullptr : FindWindowW(TUNE_CLASS, nullptr);
    if (open) {
        if (IsIconic(open)) ShowWindowAsync(open, SW_RESTORE);
        SetForegroundWindow(open);
        return false;
    }
    frame_make(&(Frame){ TUNE_CLASS, L"Hall.Tune", SIID_SETTINGS, 920, 850, 400, 320, switch_keys, message, field_message }, at);
    return true;
}

void wb_tune_open(bool full) {
    frame_open(full);
    SetFocus(window);
}
