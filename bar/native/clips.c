// The texts that were copied lately, while there is no Explorer. They stay in memory and go with the bar.
#include "host.h"

enum { MOST = 25, LONGEST = 1 << 20 }; // texts, and letters of one

#ifndef SWITCH // the test has its own
#define SWITCH L"Software\\Microsoft\\Clipboard"
#endif

static wchar_t *clips[MOST]; // the newest first
static int clip_count;

// Windows' own switch for the clipboard history: 1 on, 0 off, -1 only asks.
bool wb_clips_on(int32_t want) {
    DWORD on = want == 1, size = sizeof on;
    if (want >= 0) RegSetKeyValueW(HKEY_CURRENT_USER, SWITCH, L"EnableClipboardHistory", REG_DWORD, &on, size);
    on = 0;
    RegGetValueW(HKEY_CURRENT_USER, SWITCH, L"EnableClipboardHistory", RRF_RT_REG_DWORD, nullptr, &on, &size);
    return on;
}

static void drop(int i) {
    SecureZeroMemory(clips[i], wcslen(clips[i]) * sizeof(wchar_t));
    free(clips[i]);
    memmove(&clips[i], &clips[i + 1], (size_t)(--clip_count - i) * sizeof *clips);
}

void wb_clips_clear(void) { while (clip_count) drop(clip_count - 1); }

// Puts a text first. One that is there already moves.
static void remember(const wchar_t *text) {
    size_t n = wcslen(text);
    if (!n || n > LONGEST) return;
    wchar_t *copy = malloc((n + 1) * sizeof *copy);
    if (!copy) return;
    wcscpy(copy, text);
    for (int i = 0; i < clip_count; i++) if (!wcscmp(clips[i], copy)) { drop(i); break; }
    if (clip_count == MOST) drop(MOST - 1);
    memmove(&clips[1], &clips[0], (size_t)clip_count++ * sizeof *clips);
    clips[0] = copy;
}

// Password managers mark what they copy with these, so that nobody keeps it. The clipboard is open.
static bool secret(void) {
    if (IsClipboardFormatAvailable(RegisterClipboardFormatW(L"ExcludeClipboardContentFromMonitorProcessing"))) return true;
    if (IsClipboardFormatAvailable(RegisterClipboardFormatW(L"Clipboard Viewer Ignore"))) return true;
    HANDLE may = GetClipboardData(RegisterClipboardFormatW(L"CanIncludeInClipboardHistory"));
    const DWORD *yes = may ? GlobalLock(may) : nullptr;
    bool no = yes && GlobalSize(may) >= sizeof *yes && !*yes;
    if (yes) GlobalUnlock(may);
    return no;
}

void clips_changed(void) {
    if (!wb_clips_on(-1)) { wb_clips_clear(); return; }
    // The program that copied may still have it open.
    for (int i = 0; !OpenClipboard(listener); i++) { if (i == 5) return; Sleep(10); }
    HANDLE text = secret() ? nullptr : GetClipboardData(CF_UNICODETEXT);
    const wchar_t *t = text ? GlobalLock(text) : nullptr;
    if (t && wcsnlen(t, GlobalSize(text) / sizeof *t) < GlobalSize(text) / sizeof *t) remember(t);
    if (t) GlobalUnlock(text);
    CloseClipboard();
}

int32_t wb_clips(void) { return clip_count; }

// The start of text `i`, in one line.
size_t wb_clip(int32_t i, uint8_t *out, size_t cap) {
    wchar_t line[120];
    int n = 0;
    for (const wchar_t *c = clips[i]; *c && n < 119; c++) {
        bool space = *c <= L' ';
        if (!space) line[n++] = *c;
        else if (n && line[n - 1] != L' ') line[n++] = L' ';
    }
    line[n] = 0;
    return narrow(line, out, cap);
}

static void press(INPUT *in, int count) {
    for (int i = 0; i < count; i++) in[i].ki.dwExtraInfo = OURS;
    SendInput((UINT)count, in, sizeof *in);
}

// Copies text `i` again and pastes it where the user writes.
void wb_clip_paste(int32_t i) {
    size_t n = (wcslen(clips[i]) + 1) * sizeof(wchar_t);
    HGLOBAL memory = GlobalAlloc(GMEM_MOVEABLE, n);
    if (!memory) return;
    memcpy(GlobalLock(memory), clips[i], n);
    GlobalUnlock(memory);
    if (!OpenClipboard(listener)) { GlobalFree(memory); return; }
    EmptyClipboard();
    if (!SetClipboardData(CF_UNICODETEXT, memory)) GlobalFree(memory);
    CloseClipboard();
    INPUT in[4] = { 0 };
    for (int k = 0; k < 4; k++) in[k] = (INPUT){ INPUT_KEYBOARD, .ki = { .wVk = k == 0 || k == 3 ? VK_CONTROL : 'V', .dwFlags = k > 1 ? KEYEVENTF_KEYUP : 0 } };
    press(in, 4);
}

// Writes a few letters, such as an emoji, where the user writes.
void wb_type(const uint8_t *text, size_t len) {
    wchar_t t[32];
    INPUT in[64] = { 0 };
    int n = 0;
    widen(text, len, t, 32);
    for (const wchar_t *c = t; *c; c++) for (int up = 0; up < 2; up++) in[n++] = (INPUT){ INPUT_KEYBOARD, .ki = { .wScan = *c, .dwFlags = KEYEVENTF_UNICODE | (up ? KEYEVENTF_KEYUP : 0) } };
    press(in, n);
}
