// What the shortcuts need while there is no Explorer: the keys themselves, and placing other programs' windows.
#include "host.h"
#include <dwmapi.h>

enum { PLACED, WHOLE, MINIMIZED, BACK, QUIETLY }; // as in bar/keys.blood

enum { LATER = 60000 }; // ms
static int picture_id;

static void CALLBACK take_picture_key(HWND h, UINT, UINT_PTR timer, DWORD) {
    KillTimer(h, timer);
    RegisterHotKey(listener, picture_id, MOD_NOREPEAT, VK_SNAPSHOT);
}

// The numbers of the keys count from 1, since 0 is none.
void wb_hotkey(int32_t id, int32_t key, int32_t mods) {
    if (!alone) return;
    // A screenshot program that starts at sign-in gets the Print Screen key before Hall.
    if (key == VK_SNAPSHOT && !mods) {
        picture_id = id + 1;
        SetTimer(nullptr, 0, LATER, take_picture_key);
        return;
    }
    bool again = key >= VK_LEFT && key <= VK_DOWN; // only the arrows repeat while they are held
    RegisterHotKey(listener, id + 1, (UINT)mods | (again ? 0 : MOD_NOREPEAT), (UINT)key);
}

// The frame as it is seen: around most windows lies an edge of some pixels that is not.
void wb_window_place(int64_t window, BarInfo *out) {
    HWND h = (HWND)(intptr_t)window;
    RECT r = { 0 };
    if (FAILED(DwmGetWindowAttribute(h, DWMWA_EXTENDED_FRAME_BOUNDS, &r, sizeof r))) GetWindowRect(h, &r);
    *out = (BarInfo){ r.left, r.top, r.right - r.left, r.bottom - r.top, IsIconic(h) ? MINIMIZED : IsZoomed(h) ? WHOLE : PLACED };
}

bool wb_window_resizes(int64_t window) { return GetWindowLongW((HWND)(intptr_t)window, GWL_STYLE) & WS_THICKFRAME; }

bool wb_window_there(int64_t window) { return IsWindow((HWND)(intptr_t)window); }

void wb_window_move(int64_t window, const BarInfo *to) {
    HWND h = (HWND)(intptr_t)window;
    // These calls wait for the other program.
    if (IsHungAppWindow(h)) return;
    if (to->scale != PLACED) {
        ShowWindowAsync(h, to->scale == WHOLE ? SW_MAXIMIZE : to->scale == BACK ? SW_RESTORE : SW_SHOWNOACTIVATE);
        return;
    }
    if (IsZoomed(h) || IsIconic(h)) ShowWindow(h, SW_RESTORE);
    // A screen with another scale makes the window change its size itself: the second time puts that right.
    for (int i = 0; i < 2; i++) {
        BarInfo seen;
        RECT r;
        GetWindowRect(h, &r);
        wb_window_place(window, &seen);
        if (seen.x == to->x && seen.y == to->y && seen.width == to->width && seen.height == to->height) return;
        int left = seen.x - r.left, top = seen.y - r.top;
        SetWindowPos(h, nullptr, to->x - left, to->y - top, to->width + (r.right - r.left - seen.width), to->height + (r.bottom - r.top - seen.height),
            SWP_NOZORDER | SWP_NOACTIVATE);
    }
}

// What the bars of bar `i`'s screen leave free.
void wb_work(int32_t i, BarInfo *out) {
    MONITORINFO mi = { sizeof mi };
    GetMonitorInfoW(bars[i].monitor, &mi);
    *out = (BarInfo){ mi.rcWork.left, mi.rcWork.top, mi.rcWork.right - mi.rcWork.left, mi.rcWork.bottom - mi.rcWork.top, bars[i].scale };
}

void wb_next_language(void) {
    HWND h = GetForegroundWindow();
    if (h) PostMessageW(h, WM_INPUTLANGCHANGEREQUEST, INPUTLANGCHANGE_FORWARD, 0);
}
