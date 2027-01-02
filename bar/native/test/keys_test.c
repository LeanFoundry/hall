// Alt+Tab, and placing windows for the shortcuts, with windows of its own on a desktop that nobody sees. Also which windows make a bar step aside.
#include "../host.h"

// Alt+Tab of the person at this PC stays what it is.
static bool tab_free;
static int asked, dropped;
static HWND given;
static BOOL ask_key(HWND, int, UINT, UINT) { asked++; return tab_free; }
static BOOL drop_key(HWND, int) { dropped++; return TRUE; }
static BOOL give_front(HWND h) { given = h; return TRUE; }
#define RegisterHotKey ask_key
#define UnregisterHotKey drop_key
#define SetForegroundWindow give_front
#include "../host.c"
#include "../keys.c"

static int failed, checks;
static void check(bool ok, const char *what) { checks++; if (!ok) { failed++; printf("FAILED %s\n", what); } }

static void rest(void) {
    for (int i = 0; i < 20; i++, Sleep(10)) for (MSG m; PeekMessageW(&m, nullptr, 0, 0, PM_REMOVE);) DispatchMessageW(&m);
}

static HWND make(const wchar_t *class, DWORD style, RECT r) {
    HWND h = CreateWindowW(class, L"Test", style | WS_VISIBLE, r.left, r.top, r.right - r.left, r.bottom - r.top, nullptr, nullptr, GetModuleHandleW(nullptr), nullptr);
    rest();
    return h;
}

static bool is_at(HWND h, BarInfo want) {
    BarInfo p;
    rest();
    wb_window_place((int64_t)(intptr_t)h, &p);
    if (p.x == want.x && p.y == want.y && p.width == want.width && p.height == want.height && p.scale == want.scale) return true;
    printf("  at %d %d %d %d how %d\n", p.x, p.y, p.width, p.height, p.scale);
    return false;
}

static void move(HWND h, BarInfo to) { wb_window_move((int64_t)(intptr_t)h, &to); rest(); }

static void alt_tab(void) {
    wb_hotkey(0, VK_TAB, MOD_ALT);
    check(!tab_count, "beside Explorer its Alt+Tab stays");
    alone = true;
    wb_hotkey(0, VK_TAB, MOD_ALT);
    wb_hotkey(1, VK_TAB, MOD_ALT | MOD_SHIFT);
    take_tab();
    check(asked == 2 && !GetPropW(listener, TAB_TAKEN), "another program still has Alt+Tab");
    tab_free = true;
    take_tab();
    check(asked == 4 && GetPropW(listener, TAB_TAKEN), "it is asked for again until it is free");
    take_tab();
    check(asked == 4, "and then no more");
    RemovePropW(listener, TAB_TAKEN);
    tab_free = tabs[0].ours = tabs[1].ours = false;
    tries = 0;
    for (int i = 0; i < 4; i++) take_tab();
    check(GetPropW(listener, TAB_TAKEN) != nullptr, "the stand-in does not wait for ever");
    alone = false;

    HWND panel = surfaces[PANEL].hwnd;
    SendMessageW(panel, WM_SYSKEYDOWN, VK_DOWN, 0);
    check(head == tail, "no keys for a panel without the list");
    asked = 0;
    wb_switch_begin();
    check(given == panel, "the list has the keyboard");
    check(asked == 2, "and Alt+Esc, with which Windows would go to another window");
    SendMessageW(panel, WM_HOTKEY, 1, 0);
    check(tail - head == 1 && queue[head].kind == EV_KEY && queue[head].x == VK_ESCAPE, "which cancels");
    head = tail;
    SendMessageW(panel, WM_SYSKEYDOWN, VK_DOWN, 0);
    check(tail - head == 1 && queue[head].kind == EV_KEY && queue[head].surface == PANEL && queue[head].x == VK_DOWN, "an arrow key");
    head = tail;
    SendMessageW(panel, WM_SYSKEYDOWN, VK_MENU, 0);
    SendMessageW(panel, WM_SYSKEYUP, VK_DOWN, 0);
    check(head == tail, "Alt repeats while it is held, which means nothing");
    SendMessageW(panel, WM_SYSKEYUP, VK_MENU, 0);
    check(tail - head == 1 && queue[head].x == VK_MENU, "Alt is let go");
    head = tail;
    came_from = listener;
    wb_switch_end(true);
    check(given == listener, "Esc gives the keyboard back");
    check(dropped == 2, "and Windows has Alt+Esc again");
    given = nullptr;
    wb_switch_end(true);
    check(!given, "but only once");
}

int main(void) {
    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    HDESK own = CreateDesktopW(L"HallKeysTest", nullptr, nullptr, 0, GENERIC_ALL, nullptr);
    check(own && SetThreadDesktop(own), "a desktop of its own");
    HINSTANCE self = GetModuleHandleW(nullptr);
    RegisterClassW(&(WNDCLASSW){ .lpfnWndProc = DefWindowProcW, .hInstance = self, .lpszClassName = L"HallKeys" });
    RegisterClassW(&(WNDCLASSW){ .lpfnWndProc = DefWindowProcW, .hInstance = self, .lpszClassName = L"HallDesktop" });

    RegisterClassW(&(WNDCLASSW){ .lpfnWndProc = bar_proc, .hInstance = self, .lpszClassName = L"HallPanel" });
    surfaces[PANEL].hwnd = popup(L"HallPanel");
    listener = popup(L"HallKeys");
    alt_tab();

    HWND h = make(L"HallKeys", WS_OVERLAPPEDWINDOW, (RECT){ 50, 50, 450, 350 });
    const BarInfo left = { 0, 0, 500, 600, 0 }, right = { 500, 0, 400, 600, 0 };
    check(wb_window_resizes((int64_t)(intptr_t)h), "a window that can change its size");
    move(h, left);
    check(is_at(h, left), "its visible edge lies on the screen's edge");
    move(h, (BarInfo){ .scale = 1 });
    check(IsZoomed(h), "the whole screen");
    move(h, (BarInfo){ .scale = 3 });
    check(!IsZoomed(h) && is_at(h, left), "and back");
    move(h, (BarInfo){ .scale = 1 });
    move(h, right);
    check(is_at(h, right), "from the whole screen to a half");
    ShowWindow(h, SW_MINIMIZE);
    move(h, (BarInfo){ .scale = 4 });
    check(!IsIconic(h) && is_at(h, right), "from the bar without the keyboard");
    DestroyWindow(h);
    h = make(L"HallKeys", WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU, (RECT){ 50, 50, 450, 350 });
    check(!wb_window_resizes((int64_t)(intptr_t)h), "a window of a fixed size");
    DestroyWindow(h);

    MONITORINFO mi = { sizeof mi };
    GetMonitorInfoW(MonitorFromPoint((POINT){ 0, 0 }, MONITOR_DEFAULTTOPRIMARY), &mi);
    Bar bar = { .area = mi.rcMonitor };
    h = make(L"HallKeys", WS_POPUP, mi.rcMonitor);
    check(covers(h, &bar), "the bar steps aside for a full-screen program");
    DestroyWindow(h);
    h = make(L"HallDesktop", WS_POPUP, mi.rcMonitor);
    check(!covers(h, &bar), "but not for the desktop");
    DestroyWindow(h);
    printf("%d checks, %d failed\n", checks, failed);
    return failed != 0;
}
