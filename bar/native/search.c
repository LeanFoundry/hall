// The search window: its text field and hotkey, the list of apps, and opening what was found.
#include "index.h"
#include <dwmapi.h>
#include <objbase.h>
#include <process.h>
#include <shellapi.h>
#include <shellscalingapi.h>
#include <shlobj.h>
#define SECURITY_WIN32
#include <security.h>
#include <propkey.h>

#ifndef SEARCH_CLASS
#define SEARCH_CLASS L"HallSearch" // the dry build has its own, so that it never meets the one in use
#endif

enum { HOTKEY = 1, START = 2, SHOW = WM_APP + 1, APPS = WM_APP + 2, MAX_APPS = 2048 };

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

// `what`: 0 name, 1 id, 2 its program file, if it has one.
size_t wb_app(int32_t i, int32_t what, uint8_t *out, size_t cap) {
    if (what < 2) return narrow(what ? apps->apps[i].id : apps->apps[i].name, out, cap);
    wchar_t name[MAX_PATH + 32], *path = nullptr;
    IShellItem2 *item;
    size_t n = 0;
    swprintf(name, MAX_PATH + 32, L"shell:AppsFolder\\%ls", apps->apps[i].id);
    if (FAILED(SHCreateItemFromParsingName(name, nullptr, &IID_IShellItem2, (void **)&item))) return 0;
    if (SUCCEEDED(IShellItem2_GetString(item, &PKEY_Link_TargetParsingPath, &path)) && GetFileAttributesW(path) != INVALID_FILE_ATTRIBUTES) n = narrow(path, out, cap);
    CoTaskMemFree(path);
    IShellItem2_Release(item);
    return n;
}

int64_t wb_app_image(int32_t i) { return (int64_t)(intptr_t)apps->apps[i].icon; }

// ---------------------------------------------------------------- files

// `words` in lower case, separated by spaces.
int32_t wb_files(const uint8_t *words, size_t len, uint32_t *out, size_t cap) {
    char text[1024];
    if (len >= sizeof text) return 0;
    memcpy(text, words, len);
    text[len] = 0;
    return index_find(-1, text, out, (int)cap);
}

size_t wb_file(uint32_t id, uint8_t *out, size_t cap) {
    ROOM(path, 32768);
    uint8_t flags;
    return index_path(id, path, 32768, &flags) ? narrow(path, out, cap) : 0;
}

int32_t wb_file_count(bool *busy) {
    *busy = index_busy();
    return (int32_t)index_count();
}

bool wb_exists(const uint8_t *path, size_t len) {
    ROOM(p, 32768);
    widen(path, len, p, 32768);
    return GetFileAttributesW(p) != INVALID_FILE_ATTRIBUTES;
}

// One icon per type; programs, shortcuts and icons have their own. `size` 0: that of the search window.
int64_t wb_file_image(const uint8_t *path, size_t len, int32_t size) {
    typedef struct Kind { struct Kind *next; HICON icon; int size; wchar_t key[]; } Kind;
    static Kind *kinds;
    ROOM(p, 32768);
    widen(path, len, p, 32768);
    if (!size) size = icon_size;
    DWORD facts = GetFileAttributesW(p);
    if (facts == INVALID_FILE_ATTRIBUTES) return 0;
    const wchar_t *slash = wcsrchr(p, L'\\'), *dot = wcsrchr(slash ? slash : p, L'.'), *key = dot ? dot : L".";
    bool folder = facts & FILE_ATTRIBUTE_DIRECTORY;
    if (folder) key = L"\\";
    else if (!wcsicmp(key, L".exe") || !wcsicmp(key, L".lnk") || !wcsicmp(key, L".ico") || !wcsicmp(key, L".url")) key = p;
    for (Kind *k = kinds; k; k = k->next) if (k->size == size && !wcsicmp(k->key, key)) return (int64_t)(intptr_t)k->icon;
    Kind *k = malloc(sizeof *k + (wcslen(key) + 1) * sizeof *key);
    if (!k) ExitProcess(3);
    wcscpy(k->key, key);
    if (folder) { GetWindowsDirectoryW(p, MAX_PATH); wcscat(p, L"\\System32"); } // a folder with the plain icon
    k->size = size;
    k->icon = item_icon(p, size);
    k->next = kinds;
    kinds = k;
    return (int64_t)(intptr_t)k->icon;
}

// ---------------------------------------------------------------- what Files asks: the matches in the subfolders of its folder

// The question is "words<line end>folder"; the answer one path per line, where a folder ends with a backslash.
enum { BELOW_MOST = 200, BELOW_ROOM = 60000 };

static uint8_t *below_out;
static size_t below_cap, below_size;
static int below_state; // see below_ask; the search program gives 0, 1 or 3

// In the search program.
static void below_answer(HWND from, const COPYDATASTRUCT *question) {
    static char asked[BELOW_ROOM], text[BELOW_ROOM];
    ROOM(path, 32768);
    uint32_t ids[BELOW_MOST];
    uint8_t flags;
    if (question->dwData != OURS || question->cbData >= sizeof asked) return;
    memcpy(asked, question->lpData, question->cbData);
    asked[question->cbData] = 0;
    char *folder = strchr(asked, '\n');
    if (!folder) return;
    *folder++ = 0;
    widen((const uint8_t *)folder, strlen(folder), path, 32768);
    int64_t below = index_folder(path);
    int found = below < 0 ? 0 : index_find(below, asked, ids, BELOW_MOST);
    size_t at = 0;
    for (int i = 0; i < found; i++) {
        if (!index_path(ids[i], path, 32768, &flags)) continue;
        size_t n = (size_t)WideCharToMultiByte(CP_UTF8, 0, path, -1, nullptr, 0, nullptr, nullptr) - 1;
        if (at + n + 2 > sizeof text) break;
        at += narrow(path, (uint8_t *)text + at, sizeof text - at);
        if (flags & IS_FOLDER) text[at++] = '\\';
        text[at++] = '\n';
    }
    // While the drives are being listed, a folder that is not there may still come.
    COPYDATASTRUCT answer = { index_busy() ? 1 : below < 0 ? 3 : 0, (DWORD)at, text };
    SendMessageTimeoutW(from, WM_COPYDATA, 0, (LPARAM)&answer, SMTO_ABORTIFHUNG, 1000, nullptr);
}

// In Files: the answer arrives while below_ask waits.
void below_take(const COPYDATASTRUCT *answer) {
    if (!below_out || answer->cbData > below_cap) return;
    memcpy(below_out, answer->lpData, answer->cbData);
    below_size = answer->cbData;
    below_state = (int)answer->dwData;
}

// In Files. `state`: 0 searched, 1 searched while the drives are still being listed, 2 no answer, 3 a folder that is not listed.
size_t below_ask(HWND me, const wchar_t *folder, const uint8_t *words, size_t len, uint8_t *out, size_t cap, int *state) {
    static uint8_t text[BELOW_ROOM];
    HWND h = FindWindowW(SEARCH_CLASS, nullptr);
    *state = 2;
    if (!h || len >= 1024) return 0;
    memcpy(text, words, len);
    text[len] = '\n';
    COPYDATASTRUCT question = { OURS, (DWORD)(len + 1 + narrow(folder, text + len + 1, sizeof text - len - 2)), text };
    below_out = out;
    below_cap = cap;
    below_size = 0;
    below_state = 2;
    SendMessageTimeoutW(h, WM_COPYDATA, (WPARAM)me, (LPARAM)&question, SMTO_ABORTIFHUNG, 1000, nullptr);
    below_out = nullptr;
    *state = below_state;
    return below_size;
}

// ---------------------------------------------------------------- the Windows key

// True when the Windows key was pressed and released with nothing in between. `start`: this is the Windows key;
// `fresh`: it was up before, and no Ctrl, Shift or Alt is held.
bool lone_key(bool start, bool down, bool fresh) {
    static bool alone;
    if (start && !down) { bool was = alone; alone = false; return was; }
    if (!start) { if (down) alone = false; }
    else if (fresh) alone = true;
    return false;
}

static int start_key;

// Registers the first of Win+F24 to Win+F13 that no other program holds. 0: none is free.
int start_hotkey(HWND h) {
    for (int key = VK_F24; key >= VK_F13; key--) if (RegisterHotKey(h, START, MOD_WIN | MOD_NOREPEAT, key)) return key;
    return 0;
}

static bool key_down(int key) { return GetAsyncKeyState(key) < 0; }

// On release Windows sees Win+`start_key` instead, a hotkey of this window. So its own Start stays closed, and this window may take the keyboard.
static LRESULT CALLBACK key_hook(int code, WPARAM wp, LPARAM lp) {
    const KBDLLHOOKSTRUCT *k = (const KBDLLHOOKSTRUCT *)lp;
    if (code != HC_ACTION || k->dwExtraInfo == OURS) return CallNextHookEx(nullptr, code, wp, lp);
    bool start = k->vkCode == VK_LWIN || k->vkCode == VK_RWIN, down = !(k->flags & LLKHF_UP);
    bool fresh = start && down && !key_down(VK_LWIN) && !key_down(VK_RWIN) && !key_down(VK_CONTROL) && !key_down(VK_SHIFT) && !key_down(VK_MENU);
    if (lone_key(start, down, fresh)) {
        INPUT in[3] = { 0 };
        for (int i = 0; i < 3; i++) in[i] = (INPUT){ INPUT_KEYBOARD, .ki = { .wVk = (WORD)start_key, .dwFlags = i ? KEYEVENTF_KEYUP : 0, .dwExtraInfo = OURS } };
        in[2].ki.wVk = (WORD)k->vkCode;
        in[2].ki.dwFlags |= KEYEVENTF_EXTENDEDKEY;
        if (SendInput(3, in, sizeof *in) == 3) return 1;
    }
    return CallNextHookEx(nullptr, code, wp, lp);
}

// A thread of its own: Windows drops a keyboard hook that answers late.
static unsigned __stdcall key_thread(void *) {
    MSG m;
    SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_TIME_CRITICAL);
    HHOOK hook = SetWindowsHookExW(WH_KEYBOARD_LL, key_hook, GetModuleHandleW(nullptr), 0);
    while (GetMessageW(&m, nullptr, 0, 0) > 0) {}
    UnhookWindowsHookEx(hook);
    return 0;
}

// Takes the Windows key for Start, or gives it back to Windows.
void wb_search_keys(bool on) {
    static HANDLE thread;
    HWND h = surfaces[PANEL].hwnd;
    if (on == (thread != nullptr)) return;
    if (!on) {
        PostThreadMessageW(GetThreadId(thread), WM_QUIT, 0, 0);
        CloseHandle(thread);
        thread = nullptr;
        UnregisterHotKey(h, START);
    } else if ((start_key = start_hotkey(h))) {
        thread = (HANDLE)_beginthreadex(nullptr, 0, key_thread, nullptr, 0, nullptr);
    }
}

// ---------------------------------------------------------------- the window

static LRESULT CALLBACK field_proc(HWND h, UINT m, WPARAM wp, LPARAM lp) {
    if (m == WM_KEYDOWN && (wp == VK_UP || wp == VK_DOWN || wp == VK_PRIOR || wp == VK_NEXT || wp == VK_RETURN || wp == VK_ESCAPE)) {
        emit(EV_KEY, PANEL, (int)wp, 0, (GetKeyState(VK_CONTROL) < 0 ? 1 : 0) | (GetKeyState(VK_SHIFT) < 0 ? 2 : 0));
        return 0;
    }
    // Without a text these move through Start.
    if (m == WM_KEYDOWN && (wp == VK_LEFT || wp == VK_RIGHT || wp == VK_TAB || wp == VK_APPS) && !GetWindowTextLengthW(h)) {
        emit(EV_KEY, PANEL, (int)wp, 0, GetKeyState(VK_SHIFT) < 0 ? 2 : 0);
        return 0;
    }
    if (m == WM_PAINT && !GetWindowTextLengthW(h)) {
        LRESULT r = CallWindowProcW(edit_proc, h, m, wp, lp);
        RECT at;
        HideCaret(h);
        HDC dc = GetDC(h);
        SelectObject(dc, field_font);
        SetBkMode(dc, TRANSPARENT);
        SetTextColor(dc, RGB((GetRValue(field_color) + GetRValue(field_back)) / 2, (GetGValue(field_color) + GetGValue(field_back)) / 2, (GetBValue(field_color) + GetBValue(field_back)) / 2));
        SendMessageW(h, EM_GETRECT, 0, (LPARAM)&at);
        DrawTextW(dc, L"Search apps and files", -1, &at, DT_SINGLELINE | DT_NOPREFIX);
        ReleaseDC(h, dc);
        ShowCaret(h);
        return r;
    }
    if (m == WM_CHAR && (wp == '\r' || wp == '\n' || wp == '\t' || wp == 27 || wp == 127)) return 0; // these would only beep or show a box
    return CallWindowProcW(edit_proc, h, m, wp, lp);
}

static LRESULT CALLBACK search_proc(HWND h, UINT m, WPARAM wp, LPARAM lp) {
    if (m == settings_message()) { emit(EV_CONFIG, PANEL, 0, 0, 0); return 0; }
    switch (m) {
    case WM_MOUSEACTIVATE: return MA_ACTIVATE;
    case WM_ACTIVATE:
        if (LOWORD(wp) == WA_INACTIVE) emit(EV_BLUR, PANEL, 0, 0, 0);
        else SetFocus(field);
        return 0;
    case WM_HOTKEY: emit(EV_HOTKEY, PANEL, 0, 0, wp == START ? 2 : 0); return 0;
    case SHOW: emit(EV_HOTKEY, PANEL, 0, 0, (int64_t)wp); return 0;
    case WM_COPYDATA: below_answer((HWND)wp, (const COPYDATASTRUCT *)lp); return 1;
    case APPS: take_apps((AppList *)lp, wp); return 0;
    case WM_TIMER: // another program may hold the keys; it may also end
        if (RegisterHotKey(h, HOTKEY, MOD_ALT | MOD_NOREPEAT, VK_SPACE)) KillTimer(h, HOTKEY);
        return 0;
    case WM_COMMAND:
        if (HIWORD(wp) == EN_CHANGE) { InvalidateRect(field, nullptr, TRUE); emit(EV_TEXT, PANEL, 0, 0, 0); }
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
    HWND h = CreateWindowExW(WS_EX_TOOLWINDOW | WS_EX_TOPMOST, SEARCH_CLASS, L"Hall search", WS_POPUP | WS_CLIPCHILDREN,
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

// The user's full name, or the one they sign in with.
size_t wb_user(uint8_t *out, size_t cap) {
    wchar_t name[256] = L"";
    ULONG n = 256;
    if (!GetUserNameExW(NameDisplay, name, &n) || !name[0]) { n = 256; GetUserNameW(name, &n); }
    return narrow(name, out, cap);
}

// ---------------------------------------------------------------- actions

// `how`: 0 open, 1 open as administrator (Windows asks), 2 show in its folder.
void wb_open(const uint8_t *target, size_t len, int32_t how) {
    ROOM(t, 32768);
    ROOM(folder, 32768);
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

// Starts the search program when it does not run. `what`: 0 nothing more, 1 opens the search window, 2 opens or closes Start.
void wb_search(int32_t what) {
    HWND h = FindWindowW(SEARCH_CLASS, nullptr);
    if (h) {
        DWORD pid;
        if (!what) return;
        GetWindowThreadProcessId(h, &pid);
        AllowSetForegroundWindow(pid);
        PostMessageW(h, SHOW, (WPARAM)what, 0);
        return;
    }
    wchar_t self[MAX_PATH];
    GetModuleFileNameW(nullptr, self, MAX_PATH);
    ShellExecuteW(nullptr, nullptr, self, what == 2 ? L"--search start" : what ? L"--search show" : L"--search", nullptr, SW_SHOWNORMAL);
}

void wb_search_quit(void) {
    HWND h = FindWindowW(SEARCH_CLASS, nullptr);
    if (h) PostMessageW(h, WM_CLOSE, 0, 0);
}
