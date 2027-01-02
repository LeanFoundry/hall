// The bar's windows, drawing, input events and popup menus. All decisions are made in Blood.
#include "host.h"
#include <dwmapi.h>
#include <objbase.h>
#include <shellapi.h>
#include <shellscalingapi.h>
#include <windowsx.h>
#include <math.h>

typedef struct { int32_t kind, surface, x, y; int64_t data; } Event;
typedef struct { int32_t light; uint32_t accent; } Theme;

Surface surfaces[SURFACES];
Bar bars[MAX_BARS];
int bar_count;
bool live, alone, windows_dirty = true, tray_dirty;

static Event queue[256];
static unsigned head, tail;
static bool screen_dirty, tracking[SURFACES];
static int bar_height = 24;
static int old_state;
static UINT taskbar_created;

void emit(int kind, int surface, int x, int y, int64_t data) {
    Event e = { kind, surface, x, y, data };
    if ((kind == EV_MOVE || kind == EV_SIZE) && head != tail) {
        Event *last = &queue[(tail + 255) % 256];
        if (last->kind == kind && last->surface == surface) { *last = e; return; }
    }
    if ((tail + 1) % 256 == head) return;
    queue[tail] = e;
    tail = (tail + 1) % 256;
}

void widen(const uint8_t *from, size_t len, wchar_t *to, int cap) {
    int n = len ? MultiByteToWideChar(CP_UTF8, 0, (const char *)from, (int)len, to, cap - 1) : 0;
    to[n] = 0;
}

// Cuts at `cap` bytes only for text longer than any buffer used here; never splits a character.
size_t narrow(const wchar_t *from, uint8_t *to, size_t cap) {
    int chars = (int)wcslen(from);
    if (!chars) return 0;
    while (chars > 0 && WideCharToMultiByte(CP_UTF8, 0, from, chars, nullptr, 0, nullptr, nullptr) > (int)cap) chars--;
    return (size_t)WideCharToMultiByte(CP_UTF8, 0, from, chars, (char *)to, (int)cap, nullptr, nullptr);
}

void process_path(DWORD pid, wchar_t *out, DWORD cap) {
    out[0] = 0;
    HANDLE p = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
    if (!p) return;
    if (!QueryFullProcessImageNameW(p, 0, out, &cap)) out[0] = 0;
    CloseHandle(p);
}

// ---------------------------------------------------------------- windows

static int surface_of(HWND h) {
    for (int i = 0; i < SURFACES; i++) if (surfaces[i].hwnd == h) return i;
    return -1;
}

static void present(Surface *s, HDC to) {
    if (s->dc) BitBlt(to, 0, 0, s->width, s->height, s->dc, 0, 0, SRCCOPY);
}

LRESULT CALLBACK bar_proc(HWND h, UINT m, WPARAM wp, LPARAM lp) {
    int s = surface_of(h);
    int x = GET_X_LPARAM(lp), y = GET_Y_LPARAM(lp);
    if (s == PANEL && switch_key(m, wp)) return 0;
    switch (m) {
    case WM_PAINT: {
        PAINTSTRUCT ps;
        HDC dc = BeginPaint(h, &ps);
        if (s >= 0) present(&surfaces[s], dc);
        EndPaint(h, &ps);
        return 0;
    }
    case WM_PRINTCLIENT:
        if (s >= 0) present(&surfaces[s], (HDC)wp);
        return 0;
    case WM_ERASEBKGND: return 1;
    case WM_MOUSEACTIVATE: return MA_NOACTIVATE;
    case WM_MOUSEMOVE:
        if (s >= 0 && !tracking[s]) {
            TRACKMOUSEEVENT t = { sizeof t, TME_LEAVE, h, 0 };
            tracking[s] = TrackMouseEvent(&t);
        }
        emit(EV_MOVE, s, x, y, 0);
        return 0;
    case WM_MOUSELEAVE:
        if (s >= 0) tracking[s] = false;
        emit(EV_LEAVE, s, 0, 0, 0);
        return 0;
    case WM_LBUTTONDOWN: SetCapture(h); emit(EV_DOWN, s, x, y, 0); return 0;
    case WM_LBUTTONUP: ReleaseCapture(); emit(EV_UP, s, x, y, 0); return 0;
    case WM_RBUTTONUP: emit(EV_RIGHT, s, x, y, 0); return 0;
    case WM_MBUTTONUP: emit(EV_MIDDLE, s, x, y, 0); return 0;
    case WM_MOUSEWHEEL: {
        POINT p = { x, y };
        ScreenToClient(h, &p);
        emit(EV_WHEEL, s, p.x, p.y, GET_WHEEL_DELTA_WPARAM(wp));
        return 0;
    }
    case WM_CTLCOLOREDIT: return password_color((HDC)wp);
    case WM_CLOSE: emit(EV_QUIT, s, 0, 0, 0); return 0;
    }
    return DefWindowProcW(h, m, wp, lp);
}

enum { BACK_TO_EXPLORER = 4 }; // what the bar ends with, see core.guard

// The settings window sends it to the bars.
UINT settings_message(void) {
    static UINT m;
    return m ? m : (m = RegisterWindowMessageW(L"HallSettingsChanged"));
}

// A hidden top-level window for what Windows tells every program.
HWND listener;

static LRESULT CALLBACK listener_proc(HWND h, UINT m, WPARAM wp, LPARAM lp) {
    if (m == WM_DISPLAYCHANGE || m == WM_DPICHANGED || (m == WM_SETTINGCHANGE && wp != SPI_SETWORKAREA)) screen_dirty = true;
    else if (m == taskbar_created && m) screen_dirty = windows_dirty = true;
    else if (m == settings_message()) emit(EV_CONFIG, -1, 0, 0, 0);
    else if (m == WM_CLIPBOARDUPDATE) clips_changed();
    else if (devices_message(m, wp, lp)) return TRUE;
    else if (m == WM_HOTKEY) emit(EV_HOTKEY, -1, (int)wp - 1, 0, 0);
    else if (session_message(m)) emit(EV_QUIT, -1, 0, 0, BACK_TO_EXPLORER);
    else if (m == WM_ENDSESSION && wp && live) restore_taskbar(old_state);
    else if (windows_message(m, wp, lp)) return 0;
    return DefWindowProcW(h, m, wp, lp);
}

static HWND popup(const wchar_t *class) {
    return CreateWindowExW(WS_EX_TOOLWINDOW | WS_EX_TOPMOST | WS_EX_NOACTIVATE, class, L"Hall", WS_POPUP,
        0, 0, 0, 0, nullptr, nullptr, GetModuleHandleW(nullptr), nullptr);
}

// Windows keeps what a window shows, so Hall's own copy is needed only while it is drawn.
static void let_go(Surface *s) {
    if (!s->dc) return;
    DeleteDC(s->dc);
    DeleteObject(s->bitmap);
    s->dc = nullptr;
    s->bitmap = nullptr;
    s->bits = nullptr;
}

static void resize(Surface *s, int width, int height) {
    if (s->dc && s->width == width && s->height == height) return;
    let_go(s);
    BITMAPINFO info = { .bmiHeader = { sizeof(BITMAPINFOHEADER), width, -height, 1, 32, BI_RGB } };
    s->dc = CreateCompatibleDC(nullptr);
    s->bitmap = CreateDIBSection(nullptr, &info, DIB_RGB_COLORS, (void **)&s->bits, nullptr, 0);
    if (!s->dc || !s->bitmap) ExitProcess(3);
    SelectObject(s->dc, s->bitmap);
    SetBkMode(s->dc, TRANSPARENT);
    s->width = width;
    s->height = height;
}

static BOOL CALLBACK add_bar(HMONITOR m, HDC, LPRECT, LPARAM) {
    if (bar_count == MAX_BARS) return FALSE;
    MONITORINFO mi = { sizeof mi };
    UINT dx = 96, dy = 96;
    GetMonitorInfoW(m, &mi);
    GetDpiForMonitor(m, MDT_EFFECTIVE_DPI, &dx, &dy);
    Bar b = { .monitor = m, .area = mi.rcMonitor, .scale = (int)dx * 100 / 96 };
    int height = (bar_height * b.scale + 50) / 100;
    b.rect = mi.rcMonitor;
    // A preview stands on top of the bar in use; the real one takes the screen edge.
    b.rect.bottom = live ? mi.rcMonitor.bottom : mi.rcWork.bottom;
    b.rect.top = b.rect.bottom - height;
    int at = mi.dwFlags & MONITORINFOF_PRIMARY ? 0 : bar_count;
    if (at != bar_count) bars[bar_count] = bars[at];
    bars[at] = b;
    bar_count++;
    return TRUE;
}

int32_t wb_bars(int32_t height) {
    bar_height = height;
    bar_count = 0;
    EnumDisplayMonitors(nullptr, nullptr, add_bar, 0);
    for (int i = 0; i < MAX_BARS; i++) {
        Surface *s = &surfaces[i];
        if (i >= bar_count) {
            if (s->hwnd) ShowWindow(s->hwnd, SW_HIDE);
            continue;
        }
        if (!s->hwnd) s->hwnd = popup(L"HallBar");
        RECT r = bars[i].rect;
        resize(s, r.right - r.left, r.bottom - r.top);
        SetWindowPos(s->hwnd, HWND_TOPMOST, r.left, r.top, s->width, s->height, SWP_NOACTIVATE | SWP_SHOWWINDOW);
    }
    if (live) { hide_explorer_taskbar(); reserve_strips(); tray_keep(); }
    return bar_count;
}

void wb_bar(int32_t i, BarInfo *out) {
    RECT r = bars[i].rect;
    *out = (BarInfo){ r.left, r.top, r.right - r.left, r.bottom - r.top, bars[i].scale };
}

// How much of the monitor lies above bar `i`.
int32_t wb_room(int32_t i) { return bars[i].rect.top - bars[i].area.top; }

// A bar steps aside while a window covers its whole monitor, and stays away while that window remains there.
static bool covers(HWND h, Bar *b) {
    RECT r;
    wchar_t class[40] = L"";
    if (!h || !IsWindowVisible(h) || IsIconic(h) || surface_of(h) >= 0 || !GetWindowRect(h, &r)) return false;
    GetClassNameW(h, class, 40);
    // The desktop, Start, search and task view may span the monitor as well; they are not full-screen programs.
    const wchar_t *shell[] = { L"Progman", L"WorkerW", L"HallDesktop", L"HallSnip", L"Shell_TrayWnd", L"Windows.UI.Core.CoreWindow", L"XamlExplorerHostIslandWindow" };
    for (int i = 0; i < 7; i++) if (!wcscmp(class, shell[i])) return false;
    int cloaked = 0;
    DwmGetWindowAttribute(h, DWMWA_CLOAKED, &cloaked, sizeof cloaked);
    return !cloaked && !(GetWindowLongW(h, GWL_EXSTYLE) & (WS_EX_TRANSPARENT | WS_EX_NOACTIVATE))
        && r.left <= b->area.left && r.top <= b->area.top && r.right >= b->area.right && r.bottom >= b->area.bottom;
}

static void step_aside(void) {
    HWND front = GetForegroundWindow();
    for (int i = 0; i < bar_count; i++) {
        Bar *b = &bars[i];
        HWND before = b->cover;
        bool same = front && MonitorFromWindow(front, MONITOR_DEFAULTTONULL) == b->monitor;
        if (covers(front, b)) b->cover = front;
        else if (same || !covers(before, b)) b->cover = nullptr;
        if (!before == !b->cover) continue;
        if (b->cover) ShowWindow(surfaces[i].hwnd, SW_HIDE);
        else SetWindowPos(surfaces[i].hwnd, HWND_TOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE | SWP_SHOWWINDOW);
    }
}

// ---------------------------------------------------------------- start, stop, events

void dark_menus(void) {
    HMODULE ux = LoadLibraryW(L"uxtheme.dll");
    if (!ux) return;
    // Exported by number only; the same call Explorer makes so that its popup menus follow the theme.
    int (WINAPI *set_mode)(int) = (int (WINAPI *)(int))(void *)GetProcAddress(ux, MAKEINTRESOURCEA(135));
    if (set_mode) set_mode(1);
}

void wb_start(bool for_real, int32_t state) {
    live = for_real;
    old_state = state;
    alone = live && state < 0;
    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE);
    dark_menus();
    HINSTANCE self = GetModuleHandleW(nullptr);
    HCURSOR arrow = LoadCursorW(nullptr, IDC_ARROW);
    RegisterClassW(&(WNDCLASSW){ .lpfnWndProc = bar_proc, .hInstance = self, .hCursor = arrow, .lpszClassName = L"HallBar" });
    RegisterClassW(&(WNDCLASSW){ .lpfnWndProc = bar_proc, .hInstance = self, .hCursor = arrow, .lpszClassName = L"HallPanel" });
    RegisterClassW(&(WNDCLASSW){ .lpfnWndProc = listener_proc, .hInstance = self, .lpszClassName = L"HallListener" });
    surfaces[PANEL].hwnd = popup(L"HallPanel");
    int round = DWMWCP_ROUND;
    DwmSetWindowAttribute(surfaces[PANEL].hwnd, DWMWA_WINDOW_CORNER_PREFERENCE, &round, sizeof round);
    taskbar_created = RegisterWindowMessageW(L"TaskbarCreated");
    windows_start(listener = popup(L"HallListener"));
    if (live) { hide_explorer_taskbar(); tray_start(); start_entries(); }
    if (alone) AddClipboardFormatListener(listener);
    devices_start();
}

void wb_stop(void) {
    if (!live) return;
    tray_stop();
    restore_taskbar(old_state);
}

// A program with a normal window takes its messages on a fiber, a second stack on the same thread. While Windows runs a loop of its own,
// as it does when the user drags a window's edge, the window procedure can then still let Blood answer an event: see yield().
static void *blood_fiber, *pump_fiber;
static bool (*look_first)(MSG *);
static ULONGLONG due, drawn;
void (*at_rest)(void);
enum { PICTURE = 50, REST = 1000 }; // ms

static void CALLBACK pump(void *) {
    for (;;) {
        MSG m;
        for (int i = 0; i < 200 && head == tail && PeekMessageW(&m, nullptr, 0, 0, PM_REMOVE); i++) {
            if (look_first(&m)) continue;
            TranslateMessage(&m);
            DispatchMessageW(&m);
        }
        ULONGLONG now = GetTickCount64(), until = due;
        static ULONGLONG rested;
        if (window && now >= drawn + PICTURE) let_go(&surfaces[PANEL]); // it draws itself again when Windows asks, see frame_proc
        else if (window) until = min(until, drawn + PICTURE);
        if (at_rest && rested != drawn) {
            if (now >= drawn + REST) { at_rest(); rested = drawn; }
            else until = min(until, drawn + REST);
        }
        if (head != tail || now >= due) SwitchToFiber(blood_fiber);
        else MsgWaitForMultipleObjectsEx(0, nullptr, (DWORD)(until - now), QS_ALLINPUT, MWMO_INPUTAVAILABLE);
    }
}

void pump_on_fiber(bool (*first)(MSG *)) {
    look_first = first;
    blood_fiber = ConvertThreadToFiber(nullptr);
    pump_fiber = CreateFiberEx(0, 8 << 20, 0, pump, nullptr);
    if (!blood_fiber || !pump_fiber) ExitProcess(3);
}

void yield(void) {
    if (pump_fiber && GetCurrentFiber() == pump_fiber) SwitchToFiber(blood_fiber);
}

// Waits up to `timeout` ms. False is a tick: nothing happened.
bool wb_next(Event *out, int32_t timeout) {
    if (pump_fiber) {
        due = GetTickCount64() + (ULONGLONG)timeout;
        if (head == tail) SwitchToFiber(pump_fiber);
        *out = head == tail ? (Event){ EV_TICK } : queue[head];
        if (head == tail) return false;
        head = (head + 1) % 256;
        return true;
    }
    static ULONGLONG kept, listed;
    ULONGLONG end = GetTickCount64() + (ULONGLONG)timeout;
    for (;;) {
        MSG m;
        for (int i = 0; i < 200 && PeekMessageW(&m, nullptr, 0, 0, PM_REMOVE); i++) {
            TranslateMessage(&m);
            DispatchMessageW(&m);
        }
        ULONGLONG now = GetTickCount64();
        if (now - kept >= 1000 || windows_dirty) {
            step_aside();
            if (now - kept >= 1000) {
                kept = now;
                if (live) { hide_explorer_taskbar(); reserve_strips(); tray_keep(); }
                if (alone) take_tab();
            }
        }
        if (head != tail) { *out = queue[head]; head = (head + 1) % 256; return true; }
        if (screen_dirty) { screen_dirty = false; *out = (Event){ EV_SCREEN }; return true; }
        // Programs create and hide windows in bursts: one pass per 40 ms is enough.
        if (windows_dirty && now - listed >= 40) { windows_dirty = false; listed = now; *out = (Event){ EV_WINDOWS }; return true; }
        if (tray_dirty) { tray_dirty = false; *out = (Event){ EV_TRAY }; return true; }
        if (now >= end) { *out = (Event){ EV_TICK }; return false; }
        DWORD wait = (DWORD)(end - now);
        if (windows_dirty && wait > 40) wait = 40;
        MsgWaitForMultipleObjectsEx(0, nullptr, wait, QS_ALLINPUT, MWMO_INPUTAVAILABLE);
    }
}

// ---------------------------------------------------------------- drawing

static uint32_t mix(uint32_t under, uint32_t over, uint32_t alpha) {
    uint32_t out = 0;
    for (int shift = 0; shift < 24; shift += 8) {
        uint32_t a = under >> shift & 255, b = over >> shift & 255;
        out |= ((a * (255 - alpha) + b * alpha + 127) / 255) << shift;
    }
    return out;
}

// `color` is AARRGGBB.
void wb_fill(int32_t s, int32_t x, int32_t y, int32_t w, int32_t h, int32_t radius, uint32_t color) {
    Surface *f = &surfaces[s];
    if (!f->bits) return;
    GdiFlush();
    float r = (float)radius;
    int from = max(x, 0), until = min(x + w, f->width);
    for (int j = y < 0 ? 0 : y; j < y + h && j < f->height; j++) {
        float py = (float)(j - y) + 0.5f, dy = fmaxf(r - py, py - ((float)h - r));
        uint32_t *row = &f->bits[j * f->width];
        if (dy <= 0 && color >> 24 == 255) { // no corner in this row
            for (int i = from; i < until; i++) row[i] = color & 0xFFFFFF;
            continue;
        }
        for (int i = from; i < until; i++) {
            float px = (float)(i - x) + 0.5f, dx = fmaxf(r - px, px - ((float)w - r));
            float cover = dx > 0 && dy > 0 ? fminf(fmaxf(r - sqrtf(dx * dx + dy * dy) + 0.5f, 0), 1) : 1;
            uint32_t *p = &row[i];
            *p = mix(*p, color, (uint32_t)((float)(color >> 24) * cover + 0.5f));
        }
    }
}

// Faces: 0 text, 1 bold text, 2 symbols.
static HFONT font(int size, int face) {
    static struct { int size, face; HFONT font; } made[24];
    static int count;
    for (int i = 0; i < count; i++) if (made[i].size == size && made[i].face == face) return made[i].font;
    const wchar_t *names[2] = { face == 2 ? L"Segoe Fluent Icons" : L"Segoe UI Variable Text", face == 2 ? L"Segoe MDL2 Assets" : L"Segoe UI" };
    HFONT f = nullptr;
    HDC dc = GetDC(nullptr);
    for (int i = 0; i < 2; i++) {
        f = CreateFontW(-size, 0, 0, 0, face == 1 ? FW_SEMIBOLD : FW_NORMAL, 0, 0, 0, DEFAULT_CHARSET, 0, 0,
            face == 2 ? ANTIALIASED_QUALITY : CLEARTYPE_QUALITY, 0, names[i]);
        wchar_t got[LF_FACESIZE] = L"";
        HGDIOBJ old = SelectObject(dc, f);
        GetTextFaceW(dc, LF_FACESIZE, got);
        SelectObject(dc, old);
        if (i == 1 || !wcsicmp(got, names[i])) break;
        DeleteObject(f);
    }
    ReleaseDC(nullptr, dc);
    if (count == 24) { DeleteObject(made[0].font); made[0] = made[--count]; }
    made[count].size = size;
    made[count].face = face;
    made[count++].font = f;
    return f;
}

COLORREF gdi(uint32_t c) { return RGB(c >> 16 & 255, c >> 8 & 255, c & 255); }

// `align`: 0 left, 1 center, 2 right.
void wb_text(int32_t s, int32_t x, int32_t y, int32_t w, int32_t h, int32_t size, int32_t face, int32_t align, uint32_t color,
             const uint8_t *text, size_t len) {
    Surface *f = &surfaces[s];
    wchar_t t[1024];
    if (!f->dc) return;
    widen(text, len, t, 1024);
    RECT r = { x, y, x + w, y + h };
    SelectObject(f->dc, font(size, face));
    SetTextColor(f->dc, gdi(color));
    DrawTextW(f->dc, t, -1, &r, (UINT)align | DT_SINGLELINE | DT_VCENTER | DT_NOPREFIX | DT_END_ELLIPSIS);
}

void wb_symbol(int32_t s, int32_t x, int32_t y, int32_t w, int32_t h, int32_t size, uint32_t color, int32_t code) {
    Surface *f = &surfaces[s];
    wchar_t t[2] = { (wchar_t)code, 0 };
    if (!f->dc) return;
    RECT r = { x, y, x + w, y + h };
    SelectObject(f->dc, font(size, 2));
    SetTextColor(f->dc, gdi(color));
    DrawTextW(f->dc, t, 1, &r, DT_CENTER | DT_SINGLELINE | DT_VCENTER | DT_NOPREFIX | DT_NOCLIP);
}

int32_t wb_measure(int32_t size, int32_t face, const uint8_t *text, size_t len) {
    wchar_t t[1024];
    SIZE z = { 0 };
    widen(text, len, t, 1024);
    HDC dc = GetDC(nullptr);
    HGDIOBJ old = SelectObject(dc, font(size, face));
    GetTextExtentPoint32W(dc, t, (int)wcslen(t), &z);
    SelectObject(dc, old);
    ReleaseDC(nullptr, dc);
    return z.cx;
}

void wb_icon(int32_t s, int32_t x, int32_t y, int32_t size, int64_t icon) {
    if (surfaces[s].dc && icon) DrawIconEx(surfaces[s].dc, x, y, (HICON)(intptr_t)icon, size, size, 0, nullptr, DI_NORMAL);
}

// The newest of `values` is at the right edge and `across` of them fill the width. The area below the line is tinted.
void wb_graph(int32_t s, int32_t x, int32_t y, int32_t w, int32_t h, uint32_t color, const int64_t *values, size_t count, int32_t across, int64_t top) {
    Surface *f = &surfaces[s];
    if (!f->bits || count < 2 || across < 2 || top < 1 || w < 2) return;
    GdiFlush();
    float step = (float)(w - 1) / (float)(across - 1), before = 0;
    for (int i = w - 1, first = 1; i >= 0; i--) {
        float back = (float)(w - 1 - i) / step;
        size_t k = (size_t)back;
        if (k + 1 >= count) break;
        float part = back - (float)k, value = (float)values[count - 1 - k] * (1 - part) + (float)values[count - 2 - k] * part;
        float level = (float)(h - 1) * (1 - fminf(value / (float)top, 1));
        if (first) { before = level; first = 0; }
        // The line covers what lies between this column and the one before, so steep parts have no gaps.
        float high = fminf(level, before) - 0.75f, low = fmaxf(level, before) + 0.75f;
        before = level;
        for (int j = high < 0 ? 0 : (int)high; j < h; j++) {
            int px = x + i, py = y + j;
            if (px < 0 || py < 0 || px >= f->width || py >= f->height) continue;
            float cover = fminf(fmaxf(fminf(low, (float)j + 1) - fmaxf(high, (float)j), 0), 1);
            uint32_t *p = &f->bits[py * f->width + px];
            if ((float)j > level) *p = mix(*p, color, 48);
            *p = mix(*p, color, (uint32_t)(cover * 255));
        }
    }
}

void wb_present(int32_t s) {
    if (!surfaces[s].hwnd) return;
    HDC dc = GetDC(surfaces[s].hwnd);
    present(&surfaces[s], dc);
    ReleaseDC(surfaces[s].hwnd, dc);
    drawn = GetTickCount64();
}

// `apps`: the setting for programs; otherwise the one for the taskbar.
void wb_theme(bool apps, Theme *out) {
    DWORD light = 0, size = sizeof light, color = 0xFF0078D4;
    BOOL opaque;
    RegGetValueW(HKEY_CURRENT_USER, L"Software\\Microsoft\\Windows\\CurrentVersion\\Themes\\Personalize", apps ? L"AppsUseLightTheme" : L"SystemUsesLightTheme",
        RRF_RT_REG_DWORD, nullptr, &light, &size);
    DwmGetColorizationColor(&color, &opaque);
    *out = (Theme){ light != 0, color | 0xFF000000 };
}

// ---------------------------------------------------------------- the panel: tooltips, window previews, hidden tray icons

static HTHUMBNAIL thumbs[16];

static void drop_thumbs(void) {
    for (int i = 0; i < 16; i++) if (thumbs[i]) { DwmUnregisterThumbnail(thumbs[i]); thumbs[i] = nullptr; }
}

// Draw first, then wb_panel_show: the panel never appears with old contents.
void wb_panel_size(int32_t w, int32_t h) {
    drop_thumbs();
    resize(&surfaces[PANEL], w, h);
}

void wb_panel_show(int32_t x, int32_t y) {
    Surface *s = &surfaces[PANEL];
    SetWindowPos(s->hwnd, HWND_TOPMOST, x, y, s->width, s->height, SWP_NOACTIVATE | SWP_SHOWWINDOW);
    wb_present(PANEL);
    GetAsyncKeyState(VK_LBUTTON);
    GetAsyncKeyState(VK_RBUTTON);
}

void wb_panel_hide(void) {
    drop_thumbs();
    ShowWindow(surfaces[PANEL].hwnd, SW_HIDE);
    let_go(&surfaces[PANEL]);
}

void wb_panel_window(int32_t slot, int64_t window, int32_t x, int32_t y, int32_t w, int32_t h) {
    SIZE z;
    if (slot < 0 || slot >= 16 || FAILED(DwmRegisterThumbnail(surfaces[PANEL].hwnd, (HWND)(intptr_t)window, &thumbs[slot]))) return;
    if (FAILED(DwmQueryThumbnailSourceSize(thumbs[slot], &z)) || z.cx <= 0 || z.cy <= 0) return;
    int tw = w, th = MulDiv(w, z.cy, z.cx);
    if (th > h) { th = h; tw = MulDiv(h, z.cx, z.cy); }
    x += (w - tw) / 2;
    y += (h - th) / 2;
    DWM_THUMBNAIL_PROPERTIES p = { .dwFlags = DWM_TNP_RECTDESTINATION | DWM_TNP_VISIBLE, .rcDestination = { x, y, x + tw, y + th }, .fVisible = TRUE };
    DwmUpdateThumbnailProperties(thumbs[slot], &p);
}

// A mouse button went down outside the bar's own windows since the last call.
bool wb_pressed_elsewhere(void) {
    bool pressed = (GetAsyncKeyState(VK_LBUTTON) & 1) | (GetAsyncKeyState(VK_RBUTTON) & 1);
    POINT p;
    GetCursorPos(&p);
    return pressed && surface_of(GetAncestor(WindowFromPoint(p), GA_ROOT)) < 0;
}

// ---------------------------------------------------------------- menus

// One item per line. A line is its marks, then its text: '>' opens a submenu, a tab puts the item inside it,
// '*' is checked, '~' is disabled, and "-" alone is a separator. Returns the line number, or -1.
int32_t wb_menu(int32_t x, int32_t y, const uint8_t *text, size_t len) {
    ROOM(t, 16384);
    widen(text, len, t, 16384);
    HMENU root = CreatePopupMenu(), sub = nullptr;
    int id = 1;
    for (wchar_t *line = t, *next; line && *line; line = next, id++) {
        next = wcschr(line, L'\n');
        if (next) *next++ = 0;
        HMENU into = root;
        UINT flags = MF_STRING;
        bool opens = false;
        for (;; line++) {
            if (*line == L'\t') into = sub ? sub : root;
            else if (*line == L'>') opens = true;
            else if (*line == L'*') flags |= MF_CHECKED;
            else if (*line == L'~') flags |= MF_GRAYED;
            else break;
        }
        if (!wcscmp(line, L"-")) { AppendMenuW(into, MF_SEPARATOR, 0, nullptr); continue; }
        wchar_t shown[512];
        int n = 0;
        for (wchar_t *c = line; *c && n < 510; c++) { if (*c == L'&') shown[n++] = L'&'; shown[n++] = *c; }
        shown[n] = 0;
        if (opens) { sub = CreatePopupMenu(); AppendMenuW(into, MF_POPUP, (UINT_PTR)sub, shown); }
        else AppendMenuW(into, flags, (UINT_PTR)id, shown);
    }
    HWND owner = surfaces[PANEL].hwnd;
    SetForegroundWindow(owner); // without it the menu stays open when the user clicks elsewhere
    int picked = TrackPopupMenuEx(root, TPM_RETURNCMD | TPM_NONOTIFY | (bar_count ? TPM_BOTTOMALIGN : 0) | TPM_RIGHTBUTTON, x, y, owner, nullptr);
    PostMessageW(owner, WM_NULL, 0, 0);
    DestroyMenu(root);
    return picked - 1;
}

void wb_say(const uint8_t *text, size_t len) {
    wchar_t t[1024];
    widen(text, len, t, 1024);
    MessageBoxW(nullptr, t, L"Hall", MB_OK | MB_ICONINFORMATION | MB_SETFOREGROUND);
}

// Closes a bar started earlier, the same way as Quit in its menu.
bool wb_close_running(void) {
    HWND h = FindWindowW(L"HallBar", nullptr);
    return h && PostMessageW(h, WM_CLOSE, 0, 0);
}

int64_t wb_now(void) { return (int64_t)GetTickCount64(); }
