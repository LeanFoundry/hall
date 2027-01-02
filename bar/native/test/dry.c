// Linked into build/dry.exe instead of the real actions: every action is written to stderr and nothing else happens.
// The bar can then be driven with posted mouse messages while another taskbar is in use.
#include "../host.h"

static void say(const char *what, long long a, long long b) { fprintf(stderr, "%s %lld %lld\n", what, a, b); fflush(stderr); }

void __wrap_wb_act(int64_t window, int32_t what) { say("act", window != 0, what); }
void __wrap_wb_launch(const uint8_t *, size_t, const uint8_t *exe, size_t n) { fprintf(stderr, "launch %.*s\n", (int)n, exe); fflush(stderr); }
void __wrap_wb_window_move(int64_t window, const BarInfo *to) { fprintf(stderr, "move %d: %d %d %d %d how %d\n", window != 0, to->x, to->y, to->width, to->height, to->scale); fflush(stderr); }
// DRY_FRONT: the class of the window that counts as the one in front.
int64_t __real_wb_foreground(void);
int64_t __wrap_wb_foreground(void) { const char *class = getenv("DRY_FRONT"); return class ? (int64_t)(intptr_t)FindWindowA(class, nullptr) : __real_wb_foreground(); }
void __wrap_wb_type(const uint8_t *text, size_t n) { fprintf(stderr, "type %.*s\n", (int)n, text); fflush(stderr); }
bool __wrap_wb_clips_on(int32_t want) { static bool on; if (want >= 0) { say("clips_on", want, 0); on = want; } return on || getenv("DRY_SAMPLE"); }
int32_t __wrap_wb_clips(void) { return getenv("DRY_SAMPLE") ? 4 : 0; }
size_t __wrap_wb_clip(int32_t i, uint8_t *out, size_t) {
    static const char *const texts[] = { "https://leanfoundry.github.io/hall/", "The meeting moved to Thursday at ten, in the small room on the second floor", "git status", "#0078D4" };
    memcpy(out, texts[i], strlen(texts[i]));
    return strlen(texts[i]);
}
void __wrap_wb_clip_paste(int32_t i) { say("paste", i, 0); }
void __wrap_wb_clips_clear(void) { say("clips_clear", 0, 0); }
void __wrap_wb_media(int32_t key) { say("media", key, 0); }
// DRY_NEWS: a notification comes with the third look. DRY_KEYS: the media keys are heard as without Explorer.
bool __wrap_wb_panels_news(void) { static int looks; if (getenv("DRY_KEYS")) alone = true; return getenv("DRY_NEWS") && ++looks == 3; }
void __wrap_wb_next_language(void) { say("next_language", 0, 0); }
void __wrap_wb_win_key(int32_t key) { say("win_key", key, 0); }
void __wrap_wb_set_volume(int32_t percent) { say("volume", percent, 0); }
void __wrap_wb_toggle_mute(void) { say("mute", 0, 0); }
bool __wrap_wb_autostart(int32_t want) { say("autostart", want, 0); return false; }
bool __wrap_wb_folders(int32_t want) { say("folders", want, 0); return false; }
bool __wrap_wb_shell_entry(int32_t want) { if (want >= 0) say("shell_entry", want, 0); return false; }
bool __wrap_wb_shell_now(int32_t want) { if (want >= 0) say("shell_now", want, 0); return getenv("DRY_ALONE"); }
bool __wrap_wb_shell_ask(void) { say("shell_ask", 0, 0); return getenv("DRY_YES"); }
int32_t __wrap_wb_setup_ask(void) { say("setup_ask", 0, 0); return getenv("DRY_CODE") ? atoi(getenv("DRY_CODE")) : 0; }
void __wrap_wb_setup(bool want) { say("setup", want, 0); }
void __wrap_start_entries(void) { say("start_entries", 0, 0); }
bool __wrap_wb_guard(void) { say("guard", 0, 0); return false; }
bool __wrap_wb_shell_begin(bool now) { say("shell_begin", now, 0); return getenv("DRY_ENDS"); }
void __wrap_wb_shell_run(int32_t part) { say("shell_run", part, 0); }
void __wrap_wb_shell_end(int32_t how) { say("shell_end", how, 0); }
// DRY_ENDS: "part code seconds" for each part that ends, one after the other, with commas between them.
int32_t __wrap_wb_shell_wait(int64_t *code, int32_t *seconds) {
    static const char *at;
    long long c = 0;
    int part = -1, s = 0;
    at = at ? strchr(at, ',') : getenv("DRY_ENDS");
    if (!at) return -1;
    if (*at == ',') at++;
    sscanf(at, "%d %lld %d", &part, &c, &s);
    *code = c;
    *seconds = s;
    return part;
}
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
int32_t __wrap_wb_tune_service_set(const uint8_t *name, size_t n, bool on, int32_t usual) { fprintf(stderr, "tune_service %d %d %.*s\n", on, usual, (int)n, name); fflush(stderr); return getenv("DRY_CODE") ? atoi(getenv("DRY_CODE")) : 0; }
int32_t __real_wb_tune_effect(int32_t, int32_t);
int32_t __wrap_wb_tune_effect(int32_t which, int32_t want) { if (want < 0) return __real_wb_tune_effect(which, want); say("tune_effect", which, want); return want; }
int32_t __real_wb_tune_plan(int32_t);
int32_t __wrap_wb_tune_plan(int32_t want) { if (want < 0) return __real_wb_tune_plan(want); say("tune_plan", want, 0); return want; }
int32_t __wrap_wb_tune_space_set(int32_t which, bool on) { say("tune_space", which, on); return getenv("DRY_CODE") ? atoi(getenv("DRY_CODE")) : 0; }
int32_t __wrap_wb_tune_shield_set(int32_t which, bool on) { say("tune_shield", which, on); return getenv("DRY_CODE") ? atoi(getenv("DRY_CODE")) : 0; }
int32_t __wrap_wb_tune_rule_set(int32_t which, bool on) { say("tune_rule", which, on); return getenv("DRY_CODE") ? atoi(getenv("DRY_CODE")) : 0; }
bool __wrap_wb_tune_ask(const uint8_t *text, size_t n, bool) { fprintf(stderr, "ask %.*s\n", (int)n, text); fflush(stderr); return getenv("DRY_YES"); }
void __wrap_wb_tune_searches(bool on) { say("tune_searches", on, 0); }
bool __wrap_wb_tune_admin(int32_t what) { if (what >= 0) say("tune_admin", what, 0); return false; }
int32_t __wrap_wb_photo_do(int32_t i, int32_t what) { say("photo_do", i, what); return getenv("DRY_CODE") ? atoi(getenv("DRY_CODE")) : 0; }
void __wrap_wb_photo_full(bool on) { say("photo_full", on, 0); }
void __wrap_wb_panels_do(int32_t, int32_t what, int32_t value) { say("panels_do", what, value); }
int32_t __wrap_wb_panels_join(int32_t, const uint8_t *, size_t len) { say("join", (long long)len, 0); return getenv("DRY_CODE") ? atoi(getenv("DRY_CODE")) : 0; }
void __wrap_wb_panels_open(int32_t, const uint8_t *, size_t, bool link) { say("note_open", link, 0); }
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
// DRY_ALT: Alt is held.
SHORT dry_alt(int) { return getenv("DRY_ALT") ? (SHORT)0x8000 : 0; }
// The renamed functions are still declared as imports from a DLL.
void *__imp_dry_track = dry_track, *__imp_dry_broadcast = dry_broadcast, *__imp_dry_front = dry_front, *__imp_dry_focus = dry_focus, *__imp_dry_hotkey = dry_hotkey, *__imp_dry_hook = dry_hook,
     *__imp_dry_show = dry_show, *__imp_dry_foreground = dry_foreground, *__imp_dry_alt = dry_alt;

// With DRY_SAMPLE set the panels show sound, a battery and notifications that this PC may not have.
typedef struct { const char *name, *xml; int32_t kind, value, flags; const wchar_t *app; } Sample; // `app`: whose icon it has
static const Sample sounds[] = { { "Speakers (Realtek Audio)", "", 0, 0, 1 }, { "Headphones (USB)", "", 0, 0, 0 }, { "Windows Media Player", "", 1, 62, 0, L"Microsoft.Windows.MediaPlayer32" }, { "Microsoft Edge", "", 1, 100, 0, L"MSEdge" }, { "System sounds", "", 1, 30, 1 } };
static const Sample notes[] = {
    { "Microsoft Edge", "<toast launch='a'><visual><binding template='ToastGeneric'><text>Design review</text><text>Today at 3:00 PM in the small room, bring the drawings of the new entrance</text></binding></visual></toast>", 0, 40, 0, L"MSEdge" },
    { "Windows Backup", "<toast><visual><binding template='ToastGeneric'><text>Backup finished</text><text>1,204 files</text></binding></visual></toast>", 0, 7300, 0, L"MicrosoftWindows.Client.CBS_cw5n1h2txyewy!WindowsBackup" },
    { "Windows Update", "<toast><visual><binding template='ToastGeneric'><text>Restart &amp; update</text><text>Friday</text></binding></visual></toast>", 0, 90000, 0, L"Windows.SystemToast.WindowsUpdate.MoNotification" },
};
static const Sample *samples;
typedef struct { int32_t kind, value, flags; int64_t icon; } SampleRow;
int32_t __real_wb_panels_load(int32_t);
void __real_wb_panels_row(int32_t, SampleRow *);
size_t __real_wb_panels_text(int32_t, int32_t, uint8_t *, size_t);
int64_t __real_wb_battery_left(void);
void __real_wb_status(int32_t *);
int32_t __wrap_wb_panels_load(int32_t what) {
    bool on = getenv("DRY_SAMPLE");
    samples = on && what == 0 ? sounds : on && what == 2 ? notes : nullptr;
    return samples == sounds ? 5 : samples == notes ? 3 : __real_wb_panels_load(what);
}
void __wrap_wb_panels_row(int32_t i, SampleRow *out) {
    if (!samples) { __real_wb_panels_row(i, out); return; }
    *out = (SampleRow){ samples[i].kind, samples[i].value, samples[i].flags, samples[i].app ? (int64_t)(intptr_t)app_icon(samples[i].app, L"", 32) : 0 };
}
size_t __wrap_wb_panels_text(int32_t i, int32_t field, uint8_t *out, size_t cap) {
    if (!samples) return __real_wb_panels_text(i, field, out, cap);
    const char *t = field == 2 ? samples[i].xml : field ? "" : samples[i].name;
    memcpy(out, t, strlen(t));
    return strlen(t);
}
int64_t __wrap_wb_battery_left(void) { return getenv("DRY_SAMPLE") ? 9300 : __real_wb_battery_left(); }
void __wrap_wb_status(int32_t *out) {
    __real_wb_status(out);
    if (getenv("DRY_SAMPLE")) out[0] = 48, out[1] = 0, out[3] = 73, out[4] = 0;
}
