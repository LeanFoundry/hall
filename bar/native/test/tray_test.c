// The space that bars of other programs keep for themselves while there is no Explorer, asked for the way SHAppBarMessage does.
#include "../tray.c"

static int failed, checks;
static void check(bool ok, const char *what) { checks++; if (!ok) { failed++; printf("FAILED %s\n", what); } }

static void put(uint8_t *d, size_t at, uint32_t v) { memcpy(d + at, &v, 4); }

static LRESULT ask(uint32_t message, HWND h, uint32_t edge, RECT r) {
    uint8_t d[0x40] = { 0 };
    put(d, 4, (uint32_t)(uintptr_t)h);
    put(d, 8, WM_APP);
    put(d, 0x0C, edge);
    memcpy(d + 0x10, &r, sizeof r);
    put(d, 0x28, message);
    COPYDATASTRUCT c = { 0, sizeof d, d };
    return app_bar(&c, 0);
}

static bool told(HWND h) {
    MSG m;
    bool any = false;
    while (PeekMessageW(&m, h, WM_APP, WM_APP, PM_REMOVE)) any |= m.wParam == ABN_POSCHANGED;
    return any;
}

int main(void) {
    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    HWND a = CreateWindowW(L"STATIC", L"", WS_POPUP, 0, 0, 0, 0, nullptr, nullptr, nullptr, nullptr);
    HWND b = CreateWindowW(L"STATIC", L"", WS_POPUP, 0, 0, 0, 0, nullptr, nullptr, nullptr, nullptr);
    MONITORINFO mi = { sizeof mi };
    HMONITOR on = MonitorFromPoint((POINT){ 0, 0 }, MONITOR_DEFAULTTOPRIMARY);
    GetMonitorInfoW(on, &mi);
    // No bar of our own, so that the test leaves the work area of this PC alone.
    alone = true;
    const RECT all = mi.rcMonitor, left = { all.left, all.top, all.left + 60, all.bottom };
    RECT r = left, free;

    check(!app_bar_move(a, ABE_LEFT, &r, true), "a program that did not register");
    check(ask(ABM_NEW, a, 0, left) && !ask(ABM_NEW, a, 0, left), "registered once");
    check(ask(ABM_NEW, b, 0, left), "the second program");
    free = app_bars_leave(all);
    check(EqualRect(&free, &all), "registering alone takes no space");

    check(app_bar_move(a, ABE_LEFT, &r, false) && EqualRect(&r, &left), "the whole edge is free");
    free = app_bars_leave(all);
    check(EqualRect(&free, &all), "asking takes no space");
    told(b);
    check(app_bar_move(a, ABE_LEFT, &r, true), "taken");
    free = app_bars_leave(all);
    check(free.left == all.left + 60 && free.right == all.right, "60 pixels less on the left");
    check(told(b) && !told(a), "only the other program hears of it");
    check(app_bar_move(a, ABE_LEFT, &r, true) && !told(b), "the same place again is no news");

    r = left;
    check(app_bar_move(b, ABE_LEFT, &r, true) && r.left == all.left + 60 && r.right == all.left + 120, "the second lies beside the first");
    r = (RECT){ all.left, all.top, all.right, all.top + 30 };
    check(app_bar_move(b, ABE_TOP, &r, true) && r.left == all.left + 60 && r.bottom == all.top + 30, "and below none at the top");
    free = app_bars_leave(all);
    check(free.top == all.top + 30 && free.left == all.left + 60, "both edges");

    check(ask(ABM_REMOVE, a, 0, left), "removed");
    free = app_bars_leave(all);
    check(free.left == all.left && free.top == all.top + 30, "its space is free again");
    check(ask(ABM_REMOVE, b, 0, left) && app_bar_count == 0, "none left");
    printf("%d checks, %d failed\n", checks, failed);
    return failed != 0;
}
