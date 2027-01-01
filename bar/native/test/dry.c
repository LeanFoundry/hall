// Linked into build/dry.exe instead of the real actions: every action is written to stderr and nothing else happens.
// The bar can then be driven with posted mouse messages while another taskbar is in use.
#include "../host.h"

static void say(const char *what, long long a, long long b) { fprintf(stderr, "%s %lld %lld\n", what, a, b); fflush(stderr); }

void __wrap_wb_act(int64_t window, int32_t what) { say("act", window != 0, what); }
void __wrap_wb_launch(const uint8_t *, size_t, const uint8_t *exe, size_t n) { fprintf(stderr, "launch %.*s\n", (int)n, exe); fflush(stderr); }
void __wrap_wb_win_key(int32_t key) { say("win_key", key, 0); }
void __wrap_wb_set_volume(int32_t percent) { say("volume", percent, 0); }
void __wrap_wb_toggle_mute(void) { say("mute", 0, 0); }
bool __wrap_wb_autostart(int32_t want) { say("autostart", want, 0); return false; }
bool __wrap_wb_folders(int32_t want) { say("folders", want, 0); return false; }
int32_t __wrap_wb_menu(int32_t, int32_t, const uint8_t *text, size_t n) {
    fprintf(stderr, "menu\n%.*s\n", (int)n, text);
    fflush(stderr);
    const char *pick = getenv("DRY_PICK");
    return pick ? atoi(pick) : -1;
}
void __wrap_wb_search(int32_t what) { say("search", what, 0); }
void __wrap_wb_power(int32_t what) { say("power", what, 0); }
void __wrap_wb_search_quit(void) { say("search_quit", 0, 0); }
void __wrap_wb_open(const uint8_t *target, size_t n, int32_t how) { fprintf(stderr, "open %d %.*s\n", how, (int)n, target); fflush(stderr); }
void __wrap_wb_copy(const uint8_t *text, size_t n) { fprintf(stderr, "copy %.*s\n", (int)n, text); fflush(stderr); }
void __wrap_wb_files_window(const uint8_t *place, size_t n) { fprintf(stderr, "window %.*s\n", (int)n, place); fflush(stderr); }
int32_t __wrap_wb_tasks_act(int32_t pid, int64_t, int32_t what) { say("tasks_act", pid > 0, what); return getenv("DRY_CODE") ? atoi(getenv("DRY_CODE")) : 0; }
int32_t __wrap_wb_tasks_startup_set(int32_t i, bool on) { say("startup_set", i, on); return 0; }
int32_t __wrap_wb_tasks_service_set(const uint8_t *name, size_t n, bool run) { fprintf(stderr, "service_set %d %.*s\n", run, (int)n, name); fflush(stderr); return 0; }
bool __wrap_wb_tasks_ask(const uint8_t *text, size_t n) { fprintf(stderr, "ask %.*s\n", (int)n, text); fflush(stderr); return getenv("DRY_YES"); }
void __wrap_wb_tasks_run(void) { say("run", 0, 0); }
void __wrap_wb_tasks_properties(const uint8_t *path, size_t n) { fprintf(stderr, "properties %.*s\n", (int)n, path); fflush(stderr); }
bool __wrap_wb_disk_admin(int32_t letter) { if (letter) say("disk_admin", letter, 0); return false; }
int32_t __wrap_wb_photo_do(int32_t i, int32_t what) { say("photo_do", i, what); return getenv("DRY_CODE") ? atoi(getenv("DRY_CODE")) : 0; }
void __wrap_wb_photo_full(bool on) { say("photo_full", on, 0); }
void __real_wb_settings_changed(void);
// A bar that runs for real reads its own files again, which changes nothing.
void __wrap_wb_settings_changed(void) { say("settings_changed", 0, 0); __real_wb_settings_changed(); }
bool __wrap_wb_tasks_admin(bool go) { if (go) say("admin", 0, 0); return false; }
HWND __wrap_explorer_taskbar(void) { return nullptr; }
void __wrap_hide_explorer_taskbar(void) {}
void __wrap_reserve_strips(void) {}
void __wrap_restore_taskbar(int state) { say("restore", state, 0); }
// The real pointer is somewhere else, so Windows would report at once that it left the bar.
BOOL dry_track(TRACKMOUSEEVENT *) { return TRUE; }
BOOL dry_broadcast(HWND, UINT, WPARAM, LPARAM) { say("broadcast", 0, 0); return TRUE; }
// The search window must not take the keyboard from the person at the PC, nor Alt+Space.
BOOL dry_front(HWND) { return TRUE; }
HWND dry_focus(HWND) { return nullptr; }
BOOL dry_hotkey(HWND, int, UINT, UINT) { return TRUE; }
HHOOK dry_hook(int, HOOKPROC, HINSTANCE, DWORD) { say("hook", 0, 0); return nullptr; }
// The file manager shows behind everything else and leaves the keyboard alone.
static LRESULT CALLBACK stay_back(int what, WPARAM wp, LPARAM lp) {
    return what == HCBT_ACTIVATE || what == HCBT_SETFOCUS ? 1 : CallNextHookEx(nullptr, what, wp, lp);
}
BOOL dry_show(HWND h, int how) {
    static HHOOK hook;
    if (!hook) hook = SetWindowsHookExW(WH_CBT, stay_back, nullptr, GetCurrentThreadId());
    return how == SW_SHOWNORMAL ? SetWindowPos(h, HWND_BOTTOM, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE | SWP_SHOWWINDOW) : ShowWindow(h, how);
}
HWND dry_foreground(void) { return nullptr; }
// The renamed functions are still declared as imports from a DLL.
void *__imp_dry_track = dry_track, *__imp_dry_broadcast = dry_broadcast, *__imp_dry_front = dry_front, *__imp_dry_focus = dry_focus, *__imp_dry_hotkey = dry_hotkey, *__imp_dry_hook = dry_hook,
     *__imp_dry_show = dry_show, *__imp_dry_foreground = dry_foreground;
