// A normal window whose title bar Blood draws, with up to two text fields. The file manager, Task Manager, Disk usage, the photo viewer, the settings and the tuning window are built on it.
#include "host.h"
#include <dwmapi.h>
#include <propkey.h>
#include <propsys.h>
#include <shellscalingapi.h>
#include <shlobj.h>
#include <uxtheme.h>
#include <windowsx.h>

HWND window, fields[2];
static Frame kind;
static WNDPROC field_before[2];
static HFONT field_font;
static HBRUSH field_brush;
static COLORREF field_color, field_back;
static RECT drag, maximize;

// ---------------------------------------------------------------- the text fields

static LRESULT CALLBACK field_proc(HWND h, UINT m, WPARAM wp, LPARAM lp) {
    int which = h == fields[1];
    if (m == WM_KEYDOWN && (wp == VK_RETURN || wp == VK_ESCAPE)) { emit(EV_GO, PANEL, which, wp == VK_RETURN, 0); return 0; }
    if (m == WM_CHAR && (wp == '\r' || wp == '\n' || wp == 27 || wp == 127)) return 0;
    if (kind.field(which, m, wp)) return 0;
    return CallWindowProcW(field_before[which], h, m, wp, lp);
}

bool field_has_keys(void) { HWND f = GetFocus(); return f && (f == fields[0] || f == fields[1]); }

// `w` 0 hides it. The colors are 0xFFRRGGBB.
void wb_frame_field(int32_t which, int32_t x, int32_t y, int32_t w, int32_t h, int32_t size, uint32_t color, uint32_t back) {
    if (!w) { ShowWindow(fields[which], SW_HIDE); return; }
    static int made;
    if (made != size) {
        HFONT old = field_font;
        made = size;
        field_font = CreateFontW(-size, 0, 0, 0, FW_NORMAL, 0, 0, 0, DEFAULT_CHARSET, 0, 0, CLEARTYPE_QUALITY, 0, L"Segoe UI");
        for (int i = 0; i < 2; i++) SendMessageW(fields[i], WM_SETFONT, (WPARAM)field_font, TRUE);
        if (old) DeleteObject(old);
    }
    if (!field_brush || field_back != gdi(back)) {
        HBRUSH old = field_brush;
        field_back = gdi(back);
        field_brush = CreateSolidBrush(field_back);
        if (old) DeleteObject(old);
    }
    field_color = gdi(color);
    SetWindowPos(fields[which], HWND_TOP, x, y, w, h, SWP_NOACTIVATE | SWP_SHOWWINDOW);
}

// Puts the keyboard in a field, with all of its text marked.
void wb_frame_edit(int32_t which, const uint8_t *text, size_t len) {
    ROOM(t, 32768);
    widen(text, len, t, 32768);
    if (!which) SetWindowTextW(fields[0], t);
    SetFocus(fields[which]);
    SendMessageW(fields[which], EM_SETSEL, 0, -1);
}

// ---------------------------------------------------------------- the window

static int scale(void) { return (int)GetDpiForWindow(window) * 100 / 96; }

static RECT told;

static void tell_size(void) {
    RECT r;
    GetClientRect(window, &r);
    told = r;
    if (r.right > 0 && r.bottom > 0) emit(EV_SIZE, PANEL, r.right, r.bottom, scale());
    yield(); // Windows runs its own loop while the edge is dragged; the picture must follow
}

static LRESULT CALLBACK frame_proc(HWND h, UINT m, WPARAM wp, LPARAM lp) {
    if (window && kind.message(m, wp, lp)) return 0;
    POINT p = { GET_X_LPARAM(lp), GET_Y_LPARAM(lp) };
    switch (m) {
    case WM_NCCALCSIZE: {
        if (!wp) break;
        RECT *r = &((NCCALCSIZE_PARAMS *)lp)->rgrc[0];
        LONG top = r->top;
        DefWindowProcW(h, m, wp, lp);
        UINT dpi = GetDpiForWindow(h);
        r->top = top + (IsZoomed(h) ? GetSystemMetricsForDpi(SM_CYSIZEFRAME, dpi) + GetSystemMetricsForDpi(SM_CXPADDEDBORDER, dpi) : 0);
        return 0;
    }
    case WM_NCHITTEST: {
        LRESULT at = DefWindowProcW(h, m, wp, lp);
        if (at != HTCLIENT) return at;
        ScreenToClient(h, &p);
        if (!IsZoomed(h) && GetWindowLongW(h, GWL_STYLE) & WS_THICKFRAME && p.y < 4 * scale() / 100) return HTTOP;
        if (PtInRect(&maximize, p)) return HTMAXBUTTON; // shows the snap layouts of Windows 11
        return PtInRect(&drag, p) ? HTCAPTION : HTCLIENT;
    }
    case WM_NCMOUSEMOVE:
        if (wp == HTMAXBUTTON) {
            TRACKMOUSEEVENT t = { sizeof t, TME_LEAVE | TME_NONCLIENT, h, 0 };
            TrackMouseEvent(&t);
            emit(EV_MOVE, PANEL, maximize.left + 1, maximize.top + 1, 0);
        } else emit(EV_LEAVE, PANEL, 0, 0, 0);
        break;
    case WM_NCMOUSELEAVE: emit(EV_LEAVE, PANEL, 0, 0, 0); break;
    case WM_NCLBUTTONDOWN: if (wp == HTMAXBUTTON) return 0; break;
    case WM_NCLBUTTONUP: if (wp == HTMAXBUTTON) { wb_frame_do(1); return 0; } break;
    case WM_MOUSEACTIVATE: return DefWindowProcW(h, m, wp, lp);
    case WM_SIZE: {
        RECT r;
        GetClientRect(h, &r);
        if (wp != SIZE_MINIMIZED && !EqualRect(&r, &told)) tell_size();
        return 0;
    }
    case WM_PAINT: case WM_PRINTCLIENT: if (!surfaces[PANEL].dc) tell_size(); break; // the picture was let go: it is drawn again
    case WM_DPICHANGED: {
        RECT *r = (RECT *)lp;
        SetWindowPos(h, nullptr, r->left, r->top, r->right - r->left, r->bottom - r->top, SWP_NOZORDER | SWP_NOACTIVATE);
        tell_size();
        return 0;
    }
    case WM_GETMINMAXINFO: {
        MINMAXINFO *i = (MINMAXINFO *)lp;
        i->ptMinTrackSize = (POINT){ kind.least_width * scale() / 100, kind.least_height * scale() / 100 };
        return 0;
    }
    case WM_SETTINGCHANGE: if (lp && !wcscmp((wchar_t *)lp, L"ImmersiveColorSet")) tell_size(); break;
    case WM_CTLCOLOREDIT:
        SetTextColor((HDC)wp, field_color);
        SetBkColor((HDC)wp, field_back);
        return (LRESULT)field_brush;
    }
    return bar_proc(h, m, wp, lp);
}

static bool near_monitor(BarInfo at) {
    RECT r = { at.x, at.y, at.x + at.width, at.y + at.height };
    return MonitorFromRect(&r, MONITOR_DEFAULTTONULL) != nullptr;
}

// Other programs cannot read the id of a process. The bar needs it to start one more window of this kind.
static void tell_id(void) {
    IPropertyStore *store = nullptr;
    PROPVARIANT value = { .vt = VT_LPWSTR, .pwszVal = (wchar_t *)kind.id };
    if (FAILED(SHGetPropertyStoreForWindow(window, &IID_IPropertyStore, (void **)&store))) return;
    IPropertyStore_SetValue(store, &PKEY_AppUserModel_ID, &value);
    IPropertyStore_Release(store);
}

// Gives a window kept at another scale the same size to the eye, inside `room`. `scale` 1 or -1: not known.
BarInfo fit_place(BarInfo at, RECT room, int now) {
    int was = abs(at.scale);
    if (was == now) return at;
    if (was > 1) { at.width = MulDiv(at.width, now, was); at.height = MulDiv(at.height, now, was); }
    at.width = min(at.width, room.right - room.left);
    at.height = min(at.height, room.bottom - room.top);
    at.x = max(room.left, min(at.x, room.right - at.width));
    at.y = max(room.top, min(at.y, room.bottom - at.height));
    return at;
}

// Makes the window without showing it. `at` with width 0 lets Windows choose; its `scale` is that of the screen it was on, negative for a maximized window.
void frame_make(const Frame *what, const BarInfo *at) {
    kind = *what;
    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    OleInitialize(nullptr);
    SetCurrentProcessExplicitAppUserModelID(kind.id);
    HINSTANCE self = GetModuleHandleW(nullptr);
    RegisterClassW(&(WNDCLASSW){ .lpfnWndProc = frame_proc, .hInstance = self, .hCursor = LoadCursorW(nullptr, IDC_ARROW), .lpszClassName = kind.class });
    BarInfo place = at->width > 0 && near_monitor(*at) ? *at : (BarInfo){ CW_USEDEFAULT, CW_USEDEFAULT, kind.width, kind.height, 0 };
    // Not exactly on top of a window that is open already.
    for (HWND o = nullptr; place.x != CW_USEDEFAULT && (o = FindWindowExW(nullptr, o, kind.class, nullptr));) {
        RECT r;
        GetWindowRect(o, &r);
        if (r.left == place.x && r.top == place.y) { place.x += 28; place.y += 28; o = nullptr; }
    }
    window = CreateWindowExW(0, kind.class, nullptr, WS_OVERLAPPEDWINDOW | WS_CLIPCHILDREN, place.x, place.y, place.width, place.height, nullptr, nullptr, self, nullptr);
    if (!window) ExitProcess(3);
    surfaces[PANEL].hwnd = window;
    tell_id();
    MONITORINFO m = { .cbSize = sizeof m };
    GetMonitorInfoW(MonitorFromWindow(window, MONITOR_DEFAULTTONEAREST), &m);
    if (place.x == CW_USEDEFAULT) { // the first size is for 100%, and Windows may have put the corner far to the right
        RECT r;
        GetWindowRect(window, &r);
        place = (BarInfo){ r.left, r.top, kind.width, kind.height, 100 };
    }
    place = fit_place(place, m.rcWork, scale());
    SetWindowPos(window, nullptr, place.x, place.y, place.width, place.height, SWP_NOZORDER | SWP_NOACTIVATE);
    SetWindowPos(window, nullptr, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE | SWP_FRAMECHANGED); // drops the title bar of Windows
    for (int i = 0; i < 2; i++) {
        fields[i] = CreateWindowExW(0, L"EDIT", nullptr, WS_CHILD | WS_CLIPSIBLINGS | ES_AUTOHSCROLL, 0, 0, 0, 0, window, nullptr, self, nullptr);
        if (!fields[i]) ExitProcess(3);
        field_before[i] = (WNDPROC)SetWindowLongPtrW(fields[i], GWLP_WNDPROC, (LONG_PTR)field_proc);
        SendMessageW(fields[i], EM_SETLIMITTEXT, 190, 0);
    }
    pump_on_fiber(kind.before);
    tell_size();
}

void frame_open(bool full) {
    ShowWindow(window, full ? SW_SHOWMAXIMIZED : SW_SHOWNORMAL);
    SetForegroundWindow(window);
    SHSTOCKICONINFO icon = { .cbSize = sizeof icon };
    if (SUCCEEDED(SHGetStockIconInfo(kind.icon, SHGSI_ICON | SHGSI_LARGEICON, &icon))) SendMessageW(window, WM_SETICON, ICON_BIG, (LPARAM)icon.hIcon);
    if (SUCCEEDED(SHGetStockIconInfo(kind.icon, SHGSI_ICON | SHGSI_SMALLICON, &icon))) SendMessageW(window, WM_SETICON, ICON_SMALL, (LPARAM)icon.hIcon);
}

// 0 minimize, 1 maximize or back, 2 close.
void wb_frame_do(int32_t what) {
    if (what == 0) ShowWindow(window, SW_MINIMIZE);
    if (what == 1) ShowWindow(window, IsZoomed(window) ? SW_RESTORE : SW_MAXIMIZE);
    if (what == 2) PostMessageW(window, WM_CLOSE, 0, 0);
}

// The empty part of the top row moves the window; the other part is the maximize button.
void wb_frame_caption(int32_t left, int32_t right, int32_t height, int32_t button, int32_t width) {
    drag = (RECT){ left, 0, right, height };
    maximize = (RECT){ button, 0, button + width, height };
}

void wb_frame_title(const uint8_t *text, size_t len, bool light) {
    wchar_t t[300];
    BOOL dark = !light;
    widen(text, len, t, 300);
    SetWindowTextW(window, t);
    DwmSetWindowAttribute(window, DWMWA_USE_IMMERSIVE_DARK_MODE, &dark, sizeof dark);
    for (int i = 0; i < 2; i++) SetWindowTheme(fields[i], dark ? L"DarkMode_CFD" : nullptr, nullptr);
}

// Where the window is when it is not maximized or minimized; `scale` is negative when it is maximized.
void wb_frame_place(BarInfo *out) {
    WINDOWPLACEMENT p = { sizeof p };
    GetWindowPlacement(window, &p);
    RECT r = p.rcNormalPosition;
    HMONITOR on = MonitorFromWindow(window, MONITOR_DEFAULTTONEAREST);
    MONITORINFO mi = { sizeof mi };
    GetMonitorInfoW(on, &mi);
    // Windows counts these from the corner of the free part of the monitor.
    OffsetRect(&r, mi.rcWork.left - mi.rcMonitor.left, mi.rcWork.top - mi.rcMonitor.top);
    *out = (BarInfo){ r.left, r.top, r.right - r.left, r.bottom - r.top, IsZoomed(window) ? -scale() : scale() };
}

bool wb_frame_full(void) { return IsZoomed(window); }

// As wb_menu, at a place in the window.
int32_t wb_frame_menu(int32_t x, int32_t y, const uint8_t *items, size_t len) {
    POINT p = { x, y };
    ClientToScreen(window, &p);
    return wb_menu(p.x, p.y, items, len);
}
