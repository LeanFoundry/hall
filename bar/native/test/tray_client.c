// Plays the programs that own tray icons against build/dry.exe --bar. Prints the clicks it receives.
// Usage: tray_client SECONDS
#include "../host.h"
#include <shellapi.h>

static int failed;
#define CHECK(x) do { if (!(x)) { failed++; printf("FAILED line %d: %s\n", __LINE__, #x); } } while (0)

static HWND host, self;

static LRESULT CALLBACK proc(HWND h, UINT m, WPARAM wp, LPARAM lp) {
    if (m >= WM_APP && m < WM_APP + 8) { printf("icon %u got wp=%llx lp=%llx\n", m - WM_APP, (unsigned long long)wp, (unsigned long long)lp); fflush(stdout); }
    return DefWindowProcW(h, m, wp, lp);
}

static void put(uint8_t *d, size_t at, uint32_t v) { memcpy(d + at, &v, 4); }

static LRESULT notify(uint32_t op, uint32_t uid, uint32_t flags, HICON icon, const wchar_t *tip, uint32_t state, uint32_t version, HWND owner) {
    uint8_t d[964] = { 0 };
    put(d, 4, op);
    put(d, 12, (uint32_t)(uintptr_t)owner);
    put(d, 16, uid);
    put(d, 20, flags);
    put(d, 24, WM_APP + uid);
    put(d, 28, (uint32_t)(uintptr_t)icon);
    if (tip) memcpy(d + 32, tip, wcslen(tip) * 2);
    put(d, 288, state);
    put(d, 292, flags & NIF_STATE ? NIS_HIDDEN : 0);
    put(d, 808, version);
    COPYDATASTRUCT c = { 1, sizeof d, d };
    return SendMessageW(host, WM_COPYDATA, (WPARAM)owner, (LPARAM)&c);
}

static LRESULT where(uint32_t what, uint32_t uid) {
    uint8_t d[40] = { 0 };
    put(d, 4, what);
    put(d, 16, (uint32_t)(uintptr_t)self);
    put(d, 20, uid);
    COPYDATASTRUCT c = { 3, sizeof d, d };
    return SendMessageW(host, WM_COPYDATA, (WPARAM)self, (LPARAM)&c);
}

static void pump(DWORD ms) {
    for (DWORD end = GetTickCount() + ms; GetTickCount() < end; Sleep(10)) {
        MSG m;
        while (PeekMessageW(&m, nullptr, 0, 0, PM_REMOVE)) DispatchMessageW(&m);
    }
}

int main(int argc, char **argv) {
    host = FindWindowW(L"WinBloodTestTray", nullptr);
    CHECK(host != nullptr);
    if (!host) return 1;
    RegisterClassW(&(WNDCLASSW){ .lpfnWndProc = proc, .lpszClassName = L"TrayClient", .hInstance = GetModuleHandleW(nullptr) });
    self = CreateWindowW(L"TrayClient", L"", WS_POPUP, 0, 0, 0, 0, nullptr, nullptr, GetModuleHandleW(nullptr), nullptr);
    const uint32_t all = NIF_MESSAGE | NIF_ICON | NIF_TIP;
    HICON info = LoadIconW(nullptr, IDI_INFORMATION), warn = LoadIconW(nullptr, IDI_WARNING), shield = LoadIconW(nullptr, IDI_SHIELD);
    CHECK(notify(NIM_MODIFY, 1, all, info, L"early", 0, 0, self) == FALSE);
    CHECK(notify(NIM_ADD, 1, all, info, L"Information", 0, 0, self) == TRUE);
    CHECK(notify(NIM_ADD, 1, all, info, L"Added twice", 0, 0, self) == TRUE);
    CHECK(notify(NIM_ADD, 2, all, warn, L"Warning", 0, 0, self) == TRUE);
    CHECK(notify(NIM_SETVERSION, 2, 0, nullptr, nullptr, 0, 4, self) == TRUE);
    CHECK(notify(NIM_ADD, 3, all | NIF_STATE, shield, L"Hidden", NIS_HIDDEN, 0, self) == TRUE);
    CHECK(notify(NIM_ADD, 4, all, shield, L"No owner", 0, 0, nullptr) == FALSE);
    CHECK(notify(NIM_DELETE, 9, 0, nullptr, nullptr, 0, 0, self) == TRUE);
    CHECK(SendMessageW(host, WM_USER + 239, 0, 0) == 5);
    pump(500);
    LRESULT at = where(1, 1), size = where(2, 1);
    printf("icon 1 at %d,%d size %dx%d\n", (short)LOWORD(at), (short)HIWORD(at), LOWORD(size), HIWORD(size));
    printf("failed=%d\n", failed);
    fflush(stdout);
    pump((DWORD)(argc > 1 ? atoi(argv[1]) : 1) * 1000);
    return failed; // without removing the icons, as a crash does
}
