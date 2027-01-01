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
int32_t __wrap_wb_menu(int32_t, int32_t, const uint8_t *text, size_t n) {
    fprintf(stderr, "menu\n%.*s\n", (int)n, text);
    fflush(stderr);
    const char *pick = getenv("DRY_PICK");
    return pick ? atoi(pick) : -1;
}
HWND __wrap_explorer_taskbar(void) { return nullptr; }
void __wrap_hide_explorer_taskbar(void) {}
void __wrap_reserve_strips(void) {}
void __wrap_restore_taskbar(int state) { say("restore", state, 0); }
// The real pointer is somewhere else, so Windows would report at once that it left the bar.
BOOL dry_track(TRACKMOUSEEVENT *) { return TRUE; }
BOOL dry_broadcast(HWND, UINT, WPARAM, LPARAM) { say("broadcast", 0, 0); return TRUE; }
// The renamed functions are still declared as imports from a DLL.
void *__imp_dry_track = dry_track, *__imp_dry_broadcast = dry_broadcast;
