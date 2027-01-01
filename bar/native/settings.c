// The settings window. What it changes is in files; the bar is told to read them again.
#include "host.h"

#ifndef SETTINGS_CLASS
#define SETTINGS_CLASS L"HallSettings"
#endif

// Every bar, the preview too.
void wb_settings_changed(void) {
    for (HWND h = nullptr; (h = FindWindowExW(nullptr, h, L"HallListener", nullptr));) PostMessageW(h, settings_message(), 0, 0);
    HWND search = FindWindowW(L"HallSearch", nullptr);
    if (search) PostMessageW(search, settings_message(), 0, 0);
}

// What a program calls itself.
size_t wb_program_name(const uint8_t *path, size_t len, uint8_t *out, size_t cap) {
    wchar_t exe[MAX_PATH], name[128] = L"";
    widen(path, len, exe, MAX_PATH);
    describe(exe, name, 128);
    return narrow(name, out, cap);
}

// The keys of a window full of switches; the tuning window has the same.
bool switch_keys(MSG *m) {
    if (m->message != WM_KEYDOWN) return false;
    int key = (int)m->wParam;
    bool again = m->lParam & 1 << 30, press = key == VK_SPACE || key == VK_RETURN || key == VK_ESCAPE;
    if (!press && key != VK_TAB && (key < VK_LEFT || key > VK_DOWN)) return false;
    if (!press || !again) emit(EV_KEY, PANEL, key, 0, GetKeyState(VK_SHIFT) < 0 ? SHIFT : 0);
    return true;
}

static bool message(UINT, WPARAM, LPARAM) { return false; }
static bool field_message(int, UINT, WPARAM) { return false; }

// False: the window is open already, and now in front.
bool wb_settings_start(const BarInfo *at) {
    HWND open = FindWindowW(SETTINGS_CLASS, nullptr);
    if (open) {
        if (IsIconic(open)) ShowWindowAsync(open, SW_RESTORE);
        SetForegroundWindow(open);
        return false;
    }
    frame_make(&(Frame){ SETTINGS_CLASS, L"Hall.Settings", SIID_SETTINGS, 860, 660, 400, 320, switch_keys, message, field_message }, at);
    return true;
}

void wb_settings_open(bool full) {
    frame_open(full);
    SetFocus(window);
}
