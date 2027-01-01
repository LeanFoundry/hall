// The search window: its text field and hotkey, the list of apps, and opening what was found.
#include "index.h"
#include <dwmapi.h>
#include <objbase.h>
#include <process.h>
#include <shellapi.h>
#include <shellscalingapi.h>
#include <shlobj.h>

#ifndef SEARCH_CLASS
#define SEARCH_CLASS L"WinBloodSearch" // the dry build has its own, so that it never meets the one in use
#endif

enum { HOTKEY = 1, SHOW = WM_APP + 1, APPS = WM_APP + 2, MAX_APPS = 2048 };

typedef struct { int32_t x, y, width, height, scale; } BarInfo;
typedef struct { wchar_t name[128], id[MAX_PATH]; HICON icon; } App;
typedef struct { int count; App apps[]; } AppList;

static HWND field;
static WNDPROC edit_proc;
static HFONT field_font;
static HBRUSH field_brush;
static COLORREF field_color, field_back;
static int icon_size;
static AppList *apps;
static volatile LONG listing;
static ULONGLONG listed;

// ---------------------------------------------------------------- apps

static AppList *list_apps(void) {
    AppList *list = calloc(1, sizeof *list + MAX_APPS * sizeof *list->apps);
    IShellItem *folder = nullptr, *item;
    IEnumShellItems *all = nullptr;
    if (!list) ExitProcess(3);
    if (SUCCEEDED(SHCreateItemFromParsingName(L"shell:AppsFolder", nullptr, &IID_IShellItem, (void **)&folder))) {
        IShellItem_BindToHandler(folder, nullptr, &BHID_EnumItems, &IID_IEnumShellItems, (void **)&all);
        IShellItem_Release(folder);
    }
    while (all && list->count < MAX_APPS && IEnumShellItems_Next(all, 1, &item, nullptr) == S_OK) {
        wchar_t *name = nullptr, *id = nullptr;
        if (SUCCEEDED(IShellItem_GetDisplayName(item, SIGDN_NORMALDISPLAY, &name)) && SUCCEEDED(IShellItem_GetDisplayName(item, SIGDN_PARENTRELATIVEPARSING, &id))
            && wcslen(id) < MAX_PATH) {
            App *a = &list->apps[list->count++];
            lstrcpynW(a->name, name, 128);
            lstrcpynW(a->id, id, MAX_PATH);
        }
        CoTaskMemFree(name);
        CoTaskMemFree(id);
        IShellItem_Release(item);
    }
    if (all) IEnumShellItems_Release(all);
    return list;
}

// Hands over the names at once and the icons when they are loaded. Icons stay for the life of the program.
static unsigned __stdcall app_worker(void *window) {
    CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE);
    AppList *list = list_apps();
    size_t size = sizeof *list + (size_t)list->count * sizeof *list->apps;
    AppList *first = malloc(size);
    if (!first) ExitProcess(3);
    memcpy(first, list, size);
    PostMessageW(window, APPS, 0, (LPARAM)first);
    for (int i = 0; i < list->count; i++) list->apps[i].icon = app_icon(list->apps[i].id, L"", icon_size);
    PostMessageW(window, APPS, 1, (LPARAM)list);
    CoUninitialize();
    return 0;
}

static void refresh_apps(void) {
    ULONGLONG now = GetTickCount64();
    if (listing || (listed && now - listed < 60000)) return;
    listing = 1;
    listed = now;
    CloseHandle((HANDLE)_beginthreadex(nullptr, 0, app_worker, surfaces[PANEL].hwnd, 0, nullptr));
}

static void take_apps(AppList *list, bool whole) {
    // Until the icons are there, a list that has them already is the better one.
    if (!whole && apps) { free(list); return; }
    free(apps);
    apps = list;
    if (whole) listing = 0;
    emit(EV_READY, PANEL, 0, 0, 0);
}

int32_t wb_apps(void) { return apps ? apps->count : 0; }

// `what`: 0 name, 1 id.
size_t wb_app(int32_t i, int32_t what, uint8_t *out, size_t cap) { return narrow(what ? apps->apps[i].id : apps->apps[i].name, out, cap); }

int64_t wb_app_image(int32_t i) { return (int64_t)(intptr_t)apps->apps[i].icon; }

// ---------------------------------------------------------------- files

// `words` in lower case, separated by spaces.
int32_t wb_files(const uint8_t *words, size_t len, uint32_t *out, size_t cap) {
    char text[1024];
    if (len >= sizeof text) return 0;
    memcpy(text, words, len);
    text[len] = 0;
    return index_find(text, out, (int)cap);
}

size_t wb_file(uint32_t id, uint8_t *out, size_t cap) {
    static wchar_t path[32768];
    uint8_t flags;
    return index_path(id, path, 32768, &flags) ? narrow(path, out, cap) : 0;
}

int32_t wb_file_count(bool *busy) {
    *busy = index_busy();
    return (int32_t)index_count();
}

bool wb_exists(const uint8_t *path, size_t len) {
    static wchar_t p[32768];
    widen(path, len, p, 32768);
    return GetFileAttributesW(p) != INVALID_FILE_ATTRIBUTES;
}

// One icon per type; programs, shortcuts and icons have their own.
int64_t wb_file_image(const uint8_t *path, size_t len) {
    typedef struct Kind { struct Kind *next; HICON icon; wchar_t key[]; } Kind;
    static Kind *kinds;
    static wchar_t p[32768];
    widen(path, len, p, 32768);
    DWORD facts = GetFileAttributesW(p);
    if (facts == INVALID_FILE_ATTRIBUTES) return 0;
    const wchar_t *slash = wcsrchr(p, L'\\'), *dot = wcsrchr(slash ? slash : p, L'.'), *key = dot ? dot : L".";
    bool folder = facts & FILE_ATTRIBUTE_DIRECTORY;
    if (folder) key = L"\\";
    else if (!wcsicmp(key, L".exe") || !wcsicmp(key, L".lnk") || !wcsicmp(key, L".ico") || !wcsicmp(key, L".url")) key = p;
    for (Kind *k = kinds; k; k = k->next) if (!wcsicmp(k->key, key)) return (int64_t)(intptr_t)k->icon;
    Kind *k = malloc(sizeof *k + (wcslen(key) + 1) * sizeof *key);
    if (!k) ExitProcess(3);
    wcscpy(k->key, key);
    if (folder) { GetWindowsDirectoryW(p, MAX_PATH); wcscat(p, L"\\System32"); } // a folder with the plain icon
    k->icon = item_icon(p, icon_size);
    k->next = kinds;
    kinds = k;
    return (int64_t)(intptr_t)k->icon;
}

// ---------------------------------------------------------------- the window

static LRESULT CALLBACK field_proc(HWND h, UINT m, WPARAM wp, LPARAM lp) {
    if (m == WM_KEYDOWN && (wp == VK_UP || wp == VK_DOWN || wp == VK_PRIOR || wp == VK_NEXT || wp == VK_RETURN || wp == VK_ESCAPE)) {
        emit(EV_KEY, PANEL, (int)wp, 0, (GetKeyState(VK_CONTROL) < 0 ? 1 : 0) | (GetKeyState(VK_SHIFT) < 0 ? 2 : 0));
        return 0;
    }
    if (m == WM_CHAR && (wp == '\r' || wp == '\n' || wp == 27 || wp == 127)) return 0; // these would only beep or show a box
    return CallWindowProcW(edit_proc, h, m, wp, lp);
}

static LRESULT CALLBACK search_proc(HWND h, UINT m, WPARAM wp, LPARAM lp) {
    switch (m) {
    case WM_MOUSEACTIVATE: return MA_ACTIVATE;
    case WM_ACTIVATE:
        if (LOWORD(wp) == WA_INACTIVE) emit(EV_BLUR, PANEL, 0, 0, 0);
        else SetFocus(field);
        return 0;
    case WM_HOTKEY:
    case SHOW: emit(EV_HOTKEY, PANEL, 0, 0, m == SHOW); return 0;
    case APPS: take_apps((AppList *)lp, wp); return 0;
    case WM_TIMER: // another program may hold the keys; it may also end
        if (RegisterHotKey(h, HOTKEY, MOD_ALT | MOD_NOREPEAT, VK_SPACE)) KillTimer(h, HOTKEY);
        return 0;
    case WM_COMMAND:
        if (HIWORD(wp) == EN_CHANGE) emit(EV_TEXT, PANEL, 0, 0, 0);
        return 0;
    case WM_CTLCOLOREDIT:
        SetTextColor((HDC)wp, field_color);
        SetBkColor((HDC)wp, field_back);
        return (LRESULT)field_brush;
    case WM_SYSCOMMAND:
        if ((wp & 0xFFF0) == SC_CLOSE) { emit(EV_BLUR, PANEL, 0, 0, 0); return 0; } // Alt+F4 only puts it away
        break;
    }
    return bar_proc(h, m, wp, lp);
}

// False when it runs already.
bool wb_search_start(int32_t icons) {
    CreateMutexW(nullptr, FALSE, SEARCH_CLASS);
    if (GetLastError() == ERROR_ALREADY_EXISTS) return false;
    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE);
    icon_size = icons * (int)GetDpiForSystem() / 96;
    HINSTANCE self = GetModuleHandleW(nullptr);
    RegisterClassW(&(WNDCLASSW){ .lpfnWndProc = search_proc, .hInstance = self, .hCursor = LoadCursorW(nullptr, IDC_ARROW), .lpszClassName = SEARCH_CLASS });
    HWND h = CreateWindowExW(WS_EX_TOOLWINDOW | WS_EX_TOPMOST, SEARCH_CLASS, L"WinBlood search", WS_POPUP | WS_CLIPCHILDREN,
        0, 0, 0, 0, nullptr, nullptr, self, nullptr);
    surfaces[PANEL].hwnd = h;
    int round = DWMWCP_ROUND;
    DwmSetWindowAttribute(h, DWMWA_WINDOW_CORNER_PREFERENCE, &round, sizeof round);
    field = CreateWindowExW(0, L"EDIT", nullptr, WS_CHILD | WS_VISIBLE | ES_AUTOHSCROLL, 0, 0, 0, 0, h, nullptr, self, nullptr);
    if (!h || !field) ExitProcess(3);
    edit_proc = (WNDPROC)SetWindowLongPtrW(field, GWLP_WNDPROC, (LONG_PTR)field_proc);
    SendMessageW(field, EM_SETLIMITTEXT, 200, 0);
    SetTimer(h, HOTKEY, 2000, nullptr);
    SendMessageW(h, WM_TIMER, HOTKEY, 0);
    refresh_apps();
    index_start_drives();
    return true;
}

// The free part of the monitor with the pointer.
void wb_search_place(BarInfo *out) {
    POINT p;
    MONITORINFO mi = { sizeof mi };
    UINT dx = 96, dy = 96;
    GetCursorPos(&p);
    HMONITOR m = MonitorFromPoint(p, MONITOR_DEFAULTTOPRIMARY);
    GetMonitorInfoW(m, &mi);
    GetDpiForMonitor(m, MDT_EFFECTIVE_DPI, &dx, &dy);
    RECT r = mi.rcWork;
    *out = (BarInfo){ r.left, r.top, r.right - r.left, r.bottom - r.top, (int)dx * 100 / 96 };
}

// Empties the text field and puts it at its place in the window; `color` and `back` are 0xFFRRGGBB.
void wb_search_field(int32_t x, int32_t y, int32_t w, int32_t h, int32_t size, uint32_t color, uint32_t back) {
    field_color = gdi(color);
    field_back = gdi(back);
    if (field_brush) DeleteObject(field_brush);
    field_brush = CreateSolidBrush(field_back);
    if (field_font) DeleteObject(field_font);
    field_font = CreateFontW(-size, 0, 0, 0, FW_NORMAL, 0, 0, 0, DEFAULT_CHARSET, 0, 0, CLEARTYPE_QUALITY, 0, L"Segoe UI");
    SendMessageW(field, WM_SETFONT, (WPARAM)field_font, FALSE);
    SetWindowPos(field, nullptr, x, y, w, h, SWP_NOZORDER | SWP_NOACTIVATE);
    SetWindowTextW(field, L"");
    refresh_apps();
}

// After wb_panel_show: takes the keyboard.
void wb_search_focus(void) {
    SetForegroundWindow(surfaces[PANEL].hwnd);
    SetFocus(field);
}

size_t wb_search_text(uint8_t *out, size_t cap) {
    wchar_t text[256];
    GetWindowTextW(field, text, 256);
    return narrow(text, out, cap);
}

// ---------------------------------------------------------------- actions

// `how`: 0 open, 1 open as administrator (Windows asks), 2 show in its folder.
void wb_open(const uint8_t *target, size_t len, int32_t how) {
    static wchar_t t[32768], folder[32768];
    widen(target, len, t, 32768);
    if (how == 2) {
        PIDLIST_ABSOLUTE item = ILCreateFromPathW(t);
        if (item) { SHOpenFolderAndSelectItems(item, 0, nullptr, 0); ILFree(item); }
        return;
    }
    wcscpy(folder, t);
    wchar_t *slash = wcsrchr(folder, L'\\');
    bool file = t[0] && t[1] == L':' && slash;
    if (file) slash[1] = 0;
    SHELLEXECUTEINFOW run = { .cbSize = sizeof run, .lpVerb = how ? L"runas" : nullptr, .lpFile = t, .lpDirectory = file ? folder : nullptr, .nShow = SW_SHOWNORMAL };
    ShellExecuteExW(&run);
}

void wb_copy(const uint8_t *text, size_t len) {
    HGLOBAL memory = GlobalAlloc(GMEM_MOVEABLE, (len + 1) * sizeof(wchar_t));
    if (!memory || !OpenClipboard(surfaces[PANEL].hwnd)) { GlobalFree(memory); return; }
    widen(text, len, GlobalLock(memory), (int)len + 1);
    GlobalUnlock(memory);
    EmptyClipboard();
    if (!SetClipboardData(CF_UNICODETEXT, memory)) GlobalFree(memory);
    CloseClipboard();
}

// ---------------------------------------------------------------- called by the bar

// Starts the search program when it does not run; `show` also opens its window.
void wb_search(bool show) {
    HWND h = FindWindowW(SEARCH_CLASS, nullptr);
    if (h) {
        DWORD pid;
        if (!show) return;
        GetWindowThreadProcessId(h, &pid);
        AllowSetForegroundWindow(pid);
        PostMessageW(h, SHOW, 0, 0);
        return;
    }
    wchar_t self[MAX_PATH];
    GetModuleFileNameW(nullptr, self, MAX_PATH);
    ShellExecuteW(nullptr, nullptr, self, show ? L"--search show" : L"--search", nullptr, SW_SHOWNORMAL);
}

void wb_search_quit(void) {
    HWND h = FindWindowW(SEARCH_CLASS, nullptr);
    if (h) PostMessageW(h, WM_CLOSE, 0, 0);
}
