// The notification area: a window that programs take for the Windows taskbar, and the icons they register with it.
// The message layouts and the delivery rules follow WinRust's topbar (MIT, Copyright (c) 2026 Lemxy).
#include "host.h"
#include <shellapi.h>

typedef struct { int64_t id, icon; } IconInfo;

typedef struct {
    int64_t id;
    HWND hwnd;
    DWORD pid;
    UINT uid, callback, version;
    GUID guid;
    bool has_guid, hidden;
    HICON icon;
    wchar_t tip[128], exe[64];
    RECT rect; // on screen, where the bar last drew it
} Icon;

#ifndef HOST_CLASS
#define HOST_CLASS L"Shell_TrayWnd"
#endif

enum { MAX_ICONS = 128 };

static Icon icons[MAX_ICONS];
static int count;
static int64_t next_id = 1;
static HWND host, notify;

static uint32_t u32(const uint8_t *d, size_t at) { uint32_t v; memcpy(&v, d + at, 4); return v; }

static Icon *find(HWND hwnd, UINT uid, const GUID *guid) {
    for (int i = 0; i < count; i++) {
        Icon *t = &icons[i];
        if (guid ? t->has_guid && IsEqualGUID(&t->guid, guid) : t->hwnd == hwnd && t->uid == uid) return t;
    }
    return nullptr;
}

static Icon *by_id(int64_t id) {
    for (int i = 0; i < count; i++) if (icons[i].id == id) return &icons[i];
    return nullptr;
}

static void drop(Icon *t) {
    if (t->icon) DestroyIcon(t->icon);
    memmove(t, t + 1, (size_t)(&icons[count] - (t + 1)) * sizeof *t);
    count--;
    tray_dirty = true;
}

// Explorer's own volume, network and power icons: the bar has its own.
static bool system_icon(const GUID *g) {
    return g->Data1 >= 0x7820AE73 && g->Data1 <= 0x7820AE75 && g->Data2 == 0x23E3 && g->Data3 == 0x4229;
}

static void update(Icon *t, const uint8_t *d) {
    uint32_t flags = u32(d, 20);
    if (flags & NIF_MESSAGE) t->callback = u32(d, 24);
    if (flags & NIF_ICON) {
        if (t->icon) DestroyIcon(t->icon);
        HICON given = (HICON)(intptr_t)(int32_t)u32(d, 28);
        t->icon = given ? CopyIcon(given) : nullptr;
    }
    if (flags & NIF_TIP) { memcpy(t->tip, d + 32, 254); t->tip[127] = 0; }
    if (flags & NIF_STATE && u32(d, 292) & NIS_HIDDEN) t->hidden = u32(d, 288) & NIS_HIDDEN;
    tray_dirty = true;
}

static bool notify_icon(const uint8_t *d) {
    uint32_t op = u32(d, 4), flags = u32(d, 20);
    HWND hwnd = (HWND)(intptr_t)(int32_t)u32(d, 12);
    UINT uid = u32(d, 16);
    GUID guid;
    memcpy(&guid, d + 944, 16);
    bool has_guid = flags & NIF_GUID;
    if (has_guid && system_icon(&guid)) return true;
    Icon *t = find(hwnd, uid, has_guid ? &guid : nullptr);
    switch (op) {
    case NIM_ADD: {
        DWORD pid = 0;
        GetWindowThreadProcessId(hwnd, &pid);
        if (!pid) return false;
        if (t && has_guid && t->pid != pid && IsWindow(t->hwnd)) return false;
        if (!t) {
            if (count == MAX_ICONS) return false;
            t = &icons[count++];
            *t = (Icon){ .id = next_id++, .guid = guid, .has_guid = has_guid };
        }
        t->hwnd = hwnd;
        t->pid = pid;
        t->uid = uid;
        wchar_t path[MAX_PATH];
        process_path(pid, path, MAX_PATH);
        wchar_t *slash = wcsrchr(path, L'\\');
        lstrcpynW(t->exe, slash ? slash + 1 : path, 64);
        update(t, d);
        return true;
    }
    case NIM_MODIFY:
        if (!t) return false; // the program then adds it
        update(t, d);
        return true;
    case NIM_DELETE:
        if (t) drop(t);
        return true;
    case NIM_SETVERSION:
        if (t) t->version = u32(d, 808);
        return true;
    }
    return true;
}

static LRESULT icon_rect(const uint8_t *d) {
    GUID guid, none = { 0 };
    memcpy(&guid, d + 24, 16);
    Icon *t = find((HWND)(intptr_t)(int32_t)u32(d, 16), u32(d, 20), IsEqualGUID(&guid, &none) ? nullptr : &guid);
    if (!t) return 0;
    RECT r = t->rect;
    return u32(d, 4) == 1 ? MAKELRESULT(r.left, r.top) : MAKELRESULT(r.right - r.left, r.bottom - r.top);
}

static LRESULT forward(const COPYDATASTRUCT *c, WPARAM wp) {
    HWND explorer = explorer_taskbar();
    DWORD_PTR answer = 0;
    if (explorer) SendMessageTimeoutW(explorer, WM_COPYDATA, wp, (LPARAM)c, SMTO_ABORTIFHUNG, 300, &answer);
    return (LRESULT)answer;
}

// SHAppBarMessage from any program. Explorer keeps the list; only "where is the taskbar?" is ours to answer.
static LRESULT app_bar(const COPYDATASTRUCT *c, WPARAM wp) {
    const uint8_t *d = c->lpData;
    if (c->cbData < 0x34) return 0;
    uint32_t message = u32(d, 0x28);
    if (message == ABM_GETSTATE) return ABS_ALWAYSONTOP;
    if (message != ABM_GETTASKBARPOS) return forward(c, wp);
    bool wide = c->cbData >= 0x40;
    HANDLE shared = (HANDLE)(intptr_t)(wide ? *(const int64_t *)(d + 0x30) : (int64_t)u32(d, 0x2C));
    DWORD pid = u32(d, wide ? 0x38 : 0x30);
    HMODULE api = GetModuleHandleW(L"shlwapi.dll");
    if (!api) api = LoadLibraryW(L"shlwapi.dll");
    void *(WINAPI *lock)(HANDLE, DWORD) = (void *(WINAPI *)(HANDLE, DWORD))(void *)GetProcAddress(api, MAKEINTRESOURCEA(8));
    BOOL (WINAPI *unlock)(void *) = (BOOL (WINAPI *)(void *))(void *)GetProcAddress(api, MAKEINTRESOURCEA(9));
    uint8_t *out = lock && unlock ? lock(shared, pid) : nullptr;
    if (!out) return 0;
    UINT edge = ABE_BOTTOM;
    memcpy(out + 0x0C, &edge, 4);
    memcpy(out + 0x10, &bars[0].rect, 16);
    unlock(out);
    return TRUE;
}

static LRESULT CALLBACK host_proc(HWND h, UINT m, WPARAM wp, LPARAM lp) {
    if (m == WM_COPYDATA && lp) {
        const COPYDATASTRUCT *c = (const COPYDATASTRUCT *)lp;
        if (c->dwData == 1 && c->cbData >= 964) {
            bool ok = notify_icon(c->lpData);
            forward(c, wp); // so that Explorer has every icon when it takes over again
            return ok;
        }
        if (c->dwData == 3 && c->cbData >= 40) return icon_rect(c->lpData);
        if (c->dwData == 0) return app_bar(c, wp);
        return forward(c, wp);
    }
    if (m == WM_USER + 239) return bars[0].cover ? 2 : 5; // may a program show a notification now?
    if (m == WM_CLOSE) return 0;
    return DefWindowProcW(h, m, wp, lp);
}

void tray_start(void) {
    HINSTANCE self = GetModuleHandleW(nullptr);
    RegisterClassW(&(WNDCLASSW){ .lpfnWndProc = host_proc, .hInstance = self, .lpszClassName = HOST_CLASS });
    RegisterClassW(&(WNDCLASSW){ .lpfnWndProc = DefWindowProcW, .hInstance = self, .lpszClassName = L"TrayNotifyWnd" });
    host = CreateWindowExW(WS_EX_TOOLWINDOW | WS_EX_TOPMOST | WS_EX_NOACTIVATE, HOST_CLASS, L"", WS_POPUP, 0, 0, 0, 0, nullptr, nullptr, self, nullptr);
    notify = CreateWindowExW(0, L"TrayNotifyWnd", nullptr, WS_CHILD, 0, 0, 0, 0, host, nullptr, self, nullptr);
    SetPropW(host, L"TaskbandHWND", host);
    ChangeWindowMessageFilterEx(host, WM_COPYDATA, MSGFLT_ALLOW, nullptr);
    tray_keep();
    SendNotifyMessageW(HWND_BROADCAST, RegisterWindowMessageW(L"TaskbarCreated"), 0, 0);
}

// Once a second: stay ahead of Explorer's window, follow the bar, forget programs that ended without a word.
void tray_keep(void) {
    if (!host) return;
    RECT r = bars[0].rect, now;
    GetWindowRect(host, &now);
    if (FindWindowW(HOST_CLASS, nullptr) != host || !EqualRect(&r, &now)) {
        SetWindowPos(host, HWND_TOPMOST, r.left, r.top, r.right - r.left, r.bottom - r.top, SWP_NOACTIVATE);
        int half = (r.right - r.left) / 2;
        SetWindowPos(notify, nullptr, half, 0, half, r.bottom - r.top, SWP_NOACTIVATE | SWP_NOZORDER);
    }
    for (int i = count - 1; i >= 0; i--) if (!IsWindow(icons[i].hwnd)) drop(&icons[i]);
}

void tray_stop(void) {
    if (host) DestroyWindow(host);
    host = nullptr;
}

int32_t wb_tray(void) { return count; }

// An icon the program hides, or has not drawn yet, has `icon` 0.
void wb_tray_icon(int32_t i, IconInfo *out) { *out = (IconInfo){ icons[i].id, icons[i].hidden ? 0 : (int64_t)(intptr_t)icons[i].icon }; }

// `field`: 0 tooltip, 1 program file name, 2 its whole path.
size_t wb_tray_text(int64_t id, int32_t field, uint8_t *out, size_t cap) {
    Icon *t = by_id(id);
    wchar_t path[MAX_PATH] = L"";
    if (t && field == 2) process_path(t->pid, path, MAX_PATH);
    return t ? narrow(field == 2 ? path : field ? t->exe : t->tip, out, cap) : 0;
}

void wb_tray_place(int64_t id, int32_t x, int32_t y, int32_t w, int32_t h) {
    Icon *t = by_id(id);
    if (t) t->rect = (RECT){ x, y, x + w, y + h };
}

static void post(Icon *t, UINT event, POINT p) {
    if (t->version >= 4) PostMessageW(t->hwnd, t->callback, MAKEWPARAM(p.x, p.y), MAKELPARAM(event, t->uid));
    else PostMessageW(t->hwnd, t->callback, t->uid, event);
}

// `button`: 0 left, 1 right, 2 middle, 3 pointer moved over the icon.
// What Explorer sends: the raw mouse messages always, plus NIN_SELECT or WM_CONTEXTMENU from version 3 on.
void wb_tray_click(int64_t id, int32_t button) {
    static int64_t last_id;
    static DWORD last_time;
    Icon *t = by_id(id);
    POINT p;
    if (!t || !t->callback) return;
    GetCursorPos(&p);
    if (button == 3) { post(t, WM_MOUSEMOVE, p); return; }
    AllowSetForegroundWindow(t->pid); // so that its menu can come to the front
    if (button == 2) { post(t, WM_MBUTTONDOWN, p); post(t, WM_MBUTTONUP, p); return; }
    if (button == 1) {
        post(t, WM_RBUTTONDOWN, p);
        post(t, WM_RBUTTONUP, p);
        if (t->version >= 3) post(t, WM_CONTEXTMENU, p);
        return;
    }
    DWORD now = GetTickCount();
    bool twice = last_id == id && now - last_time <= GetDoubleClickTime();
    last_id = twice ? 0 : id;
    last_time = now;
    post(t, WM_LBUTTONDOWN, p);
    post(t, WM_LBUTTONUP, p);
    if (t->version >= 3) post(t, NIN_SELECT, p);
    if (twice) post(t, WM_LBUTTONDBLCLK, p);
}
