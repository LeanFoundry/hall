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

// Alt+Tab may still belong to an Explorer that is about to end: asked for again once a second until it is free.
static struct { int id; UINT mods; bool ours; } tabs[2];
static int tab_count, tries;

void take_tab(void) {
    bool all = true;
    for (int i = 0; i < tab_count; i++) {
        // It repeats while it is held.
        if (!tabs[i].ours) tabs[i].ours = RegisterHotKey(listener, tabs[i].id, tabs[i].mods, VK_TAB);
        all = all && tabs[i].ours;
    }
    if (tab_count && tries < 4 && (++tries == 4 || all)) { tries = 4; SetPropW(listener, TAB_TAKEN, (HANDLE)1); }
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
    if (key == VK_TAB && tab_count < 2) {
        tabs[tab_count].id = id + 1;
        tabs[tab_count++].mods = (UINT)mods;
        return;
    }
    bool again = key >= VK_LEFT && key <= VK_DOWN; // only the arrows repeat while they are held
    RegisterHotKey(listener, id + 1, (UINT)mods | (again ? 0 : MOD_NOREPEAT), (UINT)key);
}

// The panel has the keyboard while it shows the windows of Alt+Tab.
static bool switching;
static HWND came_from;

void wb_switch_begin(void) {
    came_from = GetForegroundWindow();
    switching = true;
    // Windows itself would go to another window with Alt+Esc.
    for (int i = 0; i < 2; i++) RegisterHotKey(surfaces[PANEL].hwnd, i + 1, MOD_ALT | (i ? MOD_SHIFT : 0), VK_ESCAPE);
    SetForegroundWindow(surfaces[PANEL].hwnd);
    SetFocus(surfaces[PANEL].hwnd);
}

void wb_switch_end(bool back) {
    if (!switching) return;
    if (back && came_from) SetForegroundWindow(came_from);
    for (int i = 0; i < 2; i++) UnregisterHotKey(surfaces[PANEL].hwnd, i + 1);
    switching = false;
}

bool wb_alt_held(void) { return GetAsyncKeyState(VK_MENU) < 0; }

// True: the key was for the list. Windows may not see it, since it would close the panel or open its menu.
bool switch_key(UINT m, WPARAM wp) {
    if (m == WM_HOTKEY) { emit(EV_KEY, PANEL, VK_ESCAPE, 0, 0); return true; }
    if (!switching || m < WM_KEYFIRST || m > WM_KEYLAST) return false;
    bool down = m == WM_KEYDOWN || m == WM_SYSKEYDOWN, up = m == WM_KEYUP || m == WM_SYSKEYUP;
    if (wp == VK_MENU ? up : down) emit(EV_KEY, PANEL, (int)wp, 0, 0);
    return true;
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
