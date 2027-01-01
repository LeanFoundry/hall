// Placing windows for the shortcuts, with windows of its own on a desktop that nobody sees. Also which windows make a bar step aside.
#include "../host.c"

void wb_window_place(int64_t window, BarInfo *out);
void wb_window_move(int64_t window, const BarInfo *to);
bool wb_window_resizes(int64_t window);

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

int main(void) {
    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    HDESK own = CreateDesktopW(L"HallKeysTest", nullptr, nullptr, 0, GENERIC_ALL, nullptr);
    check(own && SetThreadDesktop(own), "a desktop of its own");
    HINSTANCE self = GetModuleHandleW(nullptr);
    RegisterClassW(&(WNDCLASSW){ .lpfnWndProc = DefWindowProcW, .hInstance = self, .lpszClassName = L"HallKeys" });
    RegisterClassW(&(WNDCLASSW){ .lpfnWndProc = DefWindowProcW, .hInstance = self, .lpszClassName = L"HallDesktop" });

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
