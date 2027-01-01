// The place of the Windows taskbar: taking it, giving it back, and the system state shown on the bar.
#define INITGUID
#include "host.h"
#include <ws2ipdef.h>
#include <iphlpapi.h>
#include <netioapi.h>
#include <mmdeviceapi.h>
#include <endpointvolume.h>
#include <shellapi.h>
#include <powrprof.h>

// ---------------------------------------------------------------- Explorer's taskbar

static bool is_explorer(HWND h) {
    wchar_t path[MAX_PATH];
    DWORD pid = 0;
    GetWindowThreadProcessId(h, &pid);
    process_path(pid, path, MAX_PATH);
    wchar_t *slash = wcsrchr(path, L'\\');
    return slash && !wcsicmp(slash + 1, L"explorer.exe");
}

static HWND next_taskbar(HWND after, const wchar_t *class) { return FindWindowExW(nullptr, after, class, nullptr); }

HWND explorer_taskbar(void) {
    static HWND known;
    DWORD pid = 0;
    if (known && GetWindowThreadProcessId(known, &pid) && IsWindow(known)) return known;
    known = nullptr;
    for (HWND h = nullptr; (h = next_taskbar(h, L"Shell_TrayWnd"));) if (is_explorer(h)) return known = h;
    return nullptr;
}

// The program that hosts a taskbar that is not Explorer's. 0 when there is none.
size_t wb_other_taskbar(uint8_t *out, size_t cap) {
    for (HWND h = nullptr; (h = next_taskbar(h, L"Shell_TrayWnd"));) {
        if (is_explorer(h)) continue;
        wchar_t path[MAX_PATH];
        DWORD pid = 0;
        GetWindowThreadProcessId(h, &pid);
        process_path(pid, path, MAX_PATH);
        wchar_t *slash = wcsrchr(path, L'\\');
        return narrow(slash ? slash + 1 : L"another program", out, cap);
    }
    return 0;
}

int32_t wb_taskbar_state(void) {
    APPBARDATA a = { sizeof a };
    return explorer_taskbar() ? (int32_t)SHAppBarMessage(ABM_GETSTATE, &a) : ABS_ALWAYSONTOP;
}

static void set_state(int state) {
    APPBARDATA a = { .cbSize = sizeof a, .hWnd = explorer_taskbar(), .lParam = state };
    if (a.hWnd) SHAppBarMessage(ABM_SETSTATE, &a);
}

static void show_taskbars(int how) {
    HWND main = explorer_taskbar();
    if (!main) return;
    if (!IsWindowVisible(main) != (how == SW_HIDE)) ShowWindow(main, how);
    for (HWND h = nullptr; (h = next_taskbar(h, L"Shell_SecondaryTrayWnd"));)
        if (!IsWindowVisible(h) != (how == SW_HIDE)) ShowWindow(h, how);
}

// An auto-hidden taskbar reserves no space, so Explorer and this bar do not fight over the work area.
void hide_explorer_taskbar(void) {
    static HWND done;
    HWND h = explorer_taskbar();
    if (h && h != done) set_state(ABS_AUTOHIDE | ABS_ALWAYSONTOP);
    done = h;
    show_taskbars(SW_HIDE);
}

static void set_work(RECT r) { SystemParametersInfoW(SPI_SETWORKAREA, 0, &r, SPIF_SENDCHANGE); }

void reserve_strips(void) {
    for (int i = 0; i < bar_count; i++) {
        MONITORINFO mi = { sizeof mi };
        if (!GetMonitorInfoW(bars[i].monitor, &mi)) continue;
        // Space that other programs keep on the other edges stays theirs.
        RECT free = alone ? mi.rcMonitor : mi.rcWork;
        free.bottom = bars[i].rect.top;
        if (alone) free = app_bars_leave(free);
        if (EqualRect(&free, &mi.rcWork)) continue;
        mi.rcWork = free;
        set_work(mi.rcWork);
    }
}

static BOOL CALLBACK free_strip(HMONITOR m, HDC, LPRECT, LPARAM) {
    MONITORINFO mi = { sizeof mi };
    if (GetMonitorInfoW(m, &mi) && mi.rcWork.bottom != mi.rcMonitor.bottom) {
        mi.rcWork.bottom = mi.rcMonitor.bottom;
        set_work(mi.rcWork);
    }
    return TRUE;
}

// Safe to call twice: the bar calls it when it quits, its guard after the process is gone.
void restore_taskbar(int state) {
    EnumDisplayMonitors(nullptr, nullptr, free_strip, 0);
    set_state(ABS_AUTOHIDE | ABS_ALWAYSONTOP);
    show_taskbars(SW_SHOWNA);
    set_state(state); // Explorer now takes its space back
}

// The guard's version also brings Explorer back when it is not running.
void wb_restore(int32_t state) {
    if (!explorer_taskbar()) {
        wchar_t path[MAX_PATH];
        GetWindowsDirectoryW(path, MAX_PATH - 16);
        wcscat(path, L"\\explorer.exe");
        ShellExecuteW(nullptr, nullptr, path, nullptr, nullptr, SW_SHOWNORMAL);
        for (int i = 0; i < 50 && !explorer_taskbar(); i++) Sleep(200);
    }
    restore_taskbar(state);
}

// ---------------------------------------------------------------- the guard and its bar

// Starts this program again as the bar, waits for its end, and returns its exit code.
int64_t wb_run_bar(int32_t state, int32_t *seconds) {
    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2); // restoring works with real pixels
    wchar_t self[MAX_PATH], line[MAX_PATH + 32];
    GetModuleFileNameW(nullptr, self, MAX_PATH);
    swprintf(line, MAX_PATH + 32, L"\"%ls\" --bar %d", self, state);
    STARTUPINFOW si = { sizeof si };
    PROCESS_INFORMATION pi;
    DWORD code = 1;
    ULONGLONG begin = GetTickCount64();
    *seconds = 0;
    if (!CreateProcessW(self, line, nullptr, nullptr, FALSE, 0, nullptr, nullptr, &si, &pi)) return 1;
    CloseHandle(pi.hThread);
    AllowSetForegroundWindow(pi.dwProcessId);
    WaitForSingleObject(pi.hProcess, INFINITE);
    GetExitCodeProcess(pi.hProcess, &code);
    CloseHandle(pi.hProcess);
    *seconds = (int32_t)((GetTickCount64() - begin) / 1000);
    return code;
}

// `want`: -1 asks, 0 removes, 1 adds the sign-in entry of the current user.
bool wb_autostart(int32_t want) {
    const wchar_t *key = L"Software\\Microsoft\\Windows\\CurrentVersion\\Run";
    if (want == 1) {
        wchar_t self[MAX_PATH], line[MAX_PATH + 16];
        GetModuleFileNameW(nullptr, self, MAX_PATH);
        swprintf(line, MAX_PATH + 16, L"\"%ls\" --live", self);
        RegSetKeyValueW(HKEY_CURRENT_USER, key, L"Hall", REG_SZ, line, (DWORD)(wcslen(line) + 1) * 2);
    } else if (want == 0) RegDeleteKeyValueW(HKEY_CURRENT_USER, key, L"Hall");
    return RegGetValueW(HKEY_CURRENT_USER, key, L"Hall", RRF_RT_REG_SZ, nullptr, nullptr, nullptr) == ERROR_SUCCESS;
}

// Presses the Windows key, with `key` unless it is 0: Start, quick settings (A) and notifications (N) are Windows' own.
void wb_win_key(int32_t key) {
    INPUT in[4] = { 0 };
    int n = 0;
    WORD keys[4] = { VK_LWIN, (WORD)key, (WORD)key, VK_LWIN };
    for (int i = 0; i < 4; i++) {
        if (!keys[i]) continue;
        in[n].type = INPUT_KEYBOARD;
        in[n].ki.wVk = keys[i];
        in[n].ki.dwExtraInfo = OURS;
        in[n++].ki.dwFlags = i >= 2 ? KEYEVENTF_KEYUP : 0;
    }
    SendInput((UINT)n, in, sizeof *in);
}

// ---------------------------------------------------------------- power

// AoAc in Microsoft's header; the one of MinGW has no name for it yet.
static bool modern(const SYSTEM_POWER_CAPABILITIES *c) { return c->spare2[2]; }

bool wb_can_sleep(void) {
    SYSTEM_POWER_CAPABILITIES c = { 0 };
    return GetPwrCapabilities(&c) && (c.SystemS1 || c.SystemS2 || c.SystemS3 || modern(&c));
}

// Windows' own Shut down keeps its core for a faster start when this is switched on.
static bool fast_startup(void) {
    SYSTEM_POWER_CAPABILITIES c = { 0 };
    DWORD on = 0, size = sizeof on;
    RegGetValueW(HKEY_LOCAL_MACHINE, L"SYSTEM\\CurrentControlSet\\Control\\Session Manager\\Power", L"HiberbootEnabled", RRF_RT_REG_DWORD, nullptr, &on, &size);
    return on == 1 && GetPwrCapabilities(&c) && c.SystemS4 && c.HiberFilePresent;
}

static void allow_shutdown(void) {
    HANDLE token;
    TOKEN_PRIVILEGES p = { .PrivilegeCount = 1, .Privileges[0].Attributes = SE_PRIVILEGE_ENABLED };
    if (!OpenProcessToken(GetCurrentProcess(), TOKEN_ADJUST_PRIVILEGES | TOKEN_QUERY, &token)) return;
    LookupPrivilegeValueW(nullptr, SE_SHUTDOWN_NAME, &p.Privileges[0].Luid);
    AdjustTokenPrivileges(token, FALSE, &p, 0, nullptr, nullptr);
    CloseHandle(token);
}

// `what`: 0 lock, 1 sleep, 2 restart, 3 shut down, 4 sign out. Programs with unsaved work can still hold Windows back.
void wb_power(int32_t what) {
    SYSTEM_POWER_CAPABILITIES c = { 0 };
    const DWORD reason = SHTDN_REASON_MAJOR_OTHER | SHTDN_REASON_MINOR_OTHER | SHTDN_REASON_FLAG_PLANNED;
    BOOL done = FALSE;
    allow_shutdown();
    switch (what) {
    case 0: done = LockWorkStation(); break;
    case 1:
        // A PC with Modern Standby would hibernate on SetSuspendState; it sleeps when the screen goes off.
        if (GetPwrCapabilities(&c) && modern(&c)) done = PostMessageW(HWND_BROADCAST, WM_SYSCOMMAND, SC_MONITORPOWER, 2);
        else done = SetSuspendState(FALSE, FALSE, FALSE);
        break;
    case 2: done = ExitWindowsEx(EWX_REBOOT, reason); break;
    case 3: done = ExitWindowsEx(EWX_POWEROFF | (fast_startup() ? EWX_SHUTDOWN | EWX_HYBRID_SHUTDOWN : 0), reason); break;
    case 4: done = ExitWindowsEx(EWX_LOGOFF, reason); break;
    }
    if (done) return;
    wchar_t why[512] = L"Windows refused.";
    FormatMessageW(FORMAT_MESSAGE_FROM_SYSTEM | FORMAT_MESSAGE_IGNORE_INSERTS, nullptr, GetLastError(), 0, why, 512, nullptr);
    MessageBoxW(nullptr, why, L"Hall", MB_OK | MB_ICONWARNING | MB_SETFOREGROUND);
}

// ---------------------------------------------------------------- system state

// "time\ndate" in the user's own short formats, or the long date for the tooltip.
size_t wb_clock(bool full, uint8_t *out, size_t cap) {
    wchar_t text[256], date[128] = L"";
    GetDateFormatEx(LOCALE_NAME_USER_DEFAULT, full ? DATE_LONGDATE : DATE_SHORTDATE, nullptr, nullptr, date, 128, nullptr);
    if (full) return narrow(date, out, cap);
    wchar_t time[64] = L"";
    GetTimeFormatEx(LOCALE_NAME_USER_DEFAULT, TIME_NOSECONDS, nullptr, nullptr, time, 64);
    swprintf(text, 256, L"%ls\n%ls", time, date);
    return narrow(text, out, cap);
}

static ULONGLONG asked;

// Another one was chosen: the next call looks at once.
void forget_speaker(void) { asked = 0; }

static IAudioEndpointVolume *speaker(void) {
    static IAudioEndpointVolume *volume;
    ULONGLONG now = GetTickCount64();
    if (asked && now - asked < 5000) return volume; // the default device may change: look again every 5 s
    asked = now;
    if (volume) IAudioEndpointVolume_Release(volume);
    volume = nullptr;
    IMMDeviceEnumerator *all = nullptr;
    IMMDevice *device = nullptr;
    if (FAILED(CoCreateInstance(&CLSID_MMDeviceEnumerator, nullptr, CLSCTX_ALL, &IID_IMMDeviceEnumerator, (void **)&all))) return nullptr;
    if (SUCCEEDED(IMMDeviceEnumerator_GetDefaultAudioEndpoint(all, eRender, eMultimedia, &device))) {
        IMMDevice_Activate(device, &IID_IAudioEndpointVolume, CLSCTX_ALL, nullptr, (void **)&volume);
        IMMDevice_Release(device);
    }
    IMMDeviceEnumerator_Release(all);
    return volume;
}

typedef struct { int32_t volume, muted, network, battery, charging; } Status;

// Volume and battery are percentages, -1 when there is no such device. Network: 0 none, 1 cable, 2 Wi-Fi.
void wb_status(Status *out) {
    *out = (Status){ .volume = -1, .battery = -1 };
    IAudioEndpointVolume *v = speaker();
    float level;
    BOOL muted;
    if (v && SUCCEEDED(IAudioEndpointVolume_GetMasterVolumeLevelScalar(v, &level)) && SUCCEEDED(IAudioEndpointVolume_GetMute(v, &muted))) {
        out->volume = (int32_t)(level * 100 + 0.5f);
        out->muted = muted != 0;
    }
    DWORD best = 0;
    MIB_IF_ROW2 row = { 0 };
    // Only reads the routing table: nothing is sent.
    if (GetBestInterface(0x08080808, &best) == NO_ERROR) {
        row.InterfaceIndex = best;
        if (GetIfEntry2(&row) == NO_ERROR) out->network = row.Type == IF_TYPE_IEEE80211 ? 2 : 1;
    }
    SYSTEM_POWER_STATUS power;
    if (GetSystemPowerStatus(&power) && !(power.BatteryFlag & 128) && power.BatteryLifePercent <= 100) {
        out->battery = power.BatteryLifePercent;
        out->charging = power.ACLineStatus == 1;
    }
}

void wb_set_volume(int32_t percent) {
    IAudioEndpointVolume *v = speaker();
    if (!v) return;
    IAudioEndpointVolume_SetMasterVolumeLevelScalar(v, (float)percent / 100, nullptr);
    if (percent > 0) IAudioEndpointVolume_SetMute(v, FALSE, nullptr);
}

void wb_toggle_mute(void) {
    IAudioEndpointVolume *v = speaker();
    BOOL muted;
    if (v && SUCCEEDED(IAudioEndpointVolume_GetMute(v, &muted))) IAudioEndpointVolume_SetMute(v, !muted, nullptr);
}
