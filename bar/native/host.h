// Shared between the host's C files. The functions named wb_* in the .c files are the ones Blood calls (bar/host.blood).
#pragma once
#ifndef UNICODE
#define UNICODE
#endif
#undef _WIN32_WINNT
#define _WIN32_WINNT 0x0A00
#define NTDDI_VERSION 0x0A000006
#define COBJMACROS
#include <winsock2.h>
#include <windows.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <wchar.h>

enum { MAX_BARS = 8, PANEL = MAX_BARS, SURFACES };

typedef struct {
    HWND hwnd;
    HDC dc;
    HBITMAP bitmap;
    uint32_t *bits;
    int width, height;
} Surface;

typedef struct {
    HMONITOR monitor;
    RECT area;    // the whole monitor
    RECT rect;    // the bar on it
    int scale;    // percent
    HWND cover;   // the full-screen window that hides this bar
} Bar;

typedef struct { int32_t x, y, width, height, scale; } BarInfo;

enum {
    EV_TICK, EV_QUIT, EV_WINDOWS, EV_TRAY, EV_SCREEN, EV_MOVE, EV_LEAVE, EV_DOWN, EV_UP, EV_RIGHT, EV_MIDDLE, EV_WHEEL, EV_FLASH,
    EV_HOTKEY, EV_TEXT, EV_KEY, EV_BLUR, EV_READY, EV_PLACE, EV_SIZE, EV_ENTER, EV_PICK, EV_GO, EV_CONFIG, EV_MEDIA
};

extern Surface surfaces[SURFACES];
extern Bar bars[MAX_BARS];
extern int bar_count;
extern bool live;
extern bool alone; // Explorer does not run: its other duties are the bar's too
extern bool windows_dirty, tray_dirty;
extern HWND listener; // hears what Windows tells every program, and the shortcuts

extern void (*at_rest)(void); // called when the window has not been drawn for a while

// A large buffer is made when it is first needed: each part of Hall is a process of its own and uses few of them.
static inline wchar_t *text_room(size_t chars) {
    wchar_t *t = calloc(chars, sizeof *t);
    if (!t) ExitProcess(3);
    return t;
}
#define ROOM(name, chars) static wchar_t *name; if (!name) name = text_room(chars)

void emit(int kind, int surface, int x, int y, int64_t data);
size_t narrow(const wchar_t *from, uint8_t *to, size_t cap);
void widen(const uint8_t *from, size_t len, wchar_t *to, int cap);
LRESULT CALLBACK bar_proc(HWND h, UINT m, WPARAM wp, LPARAM lp);
COLORREF gdi(uint32_t color);
void dark_menus(void);
void pump_on_fiber(bool (*first)(MSG *));
void yield(void);
UINT settings_message(void);
void process_path(DWORD pid, wchar_t *out, DWORD cap);

int32_t wb_menu(int32_t x, int32_t y, const uint8_t *text, size_t len);

// frame.c
enum { CONTROL = 1, SHIFT = 2, ALT = 4 };
typedef struct {
    const wchar_t *class, *id; // `id` keeps its buttons on the bar apart from the other windows of this program
    int icon;                  // SHSTOCKICONID
    int width, height, least_width, least_height;
    bool (*before)(MSG *);     // these three return true when the message is dealt with
    bool (*message)(UINT, WPARAM, LPARAM);
    bool (*field)(int which, UINT, WPARAM);
} Frame;
extern HWND window, fields[2];
BarInfo fit_place(BarInfo at, RECT room, int now);
void frame_make(const Frame *what, const BarInfo *at);
void frame_open(bool full);
void wb_frame_do(int32_t what);
bool field_has_keys(void);

// tasks.c
bool as_admin(const wchar_t *parameters);
int32_t wb_tasks_startups(void);
bool startup_on(int i, const wchar_t **command, bool *file);

// settings.c
bool switch_keys(MSG *m);

// setup.c, and what it needs of the others
void start_entries(void);
bool wb_close_running(void);
bool wb_guard(void);
bool wb_autostart(int32_t want);
bool wb_shell_entry(int32_t want);
void wb_tune_searches(bool on);

// photo.c
extern const wchar_t *const photo_kinds[]; // ends with a null

// shell.c
HWND explorer_taskbar(void);
void hide_explorer_taskbar(void);
void reserve_strips(void);
void restore_taskbar(int state);
enum { OURS = 0x48616C6C }; // marks the keys that Hall presses itself
void forget_speaker(void);

// panels.c
LRESULT password_color(HDC dc);

// search.c
bool lone_key(bool start, bool down, bool fresh);
int start_hotkey(HWND h);
size_t below_ask(HWND me, const wchar_t *folder, const uint8_t *words, size_t len, uint8_t *out, size_t cap, int *state);
void below_take(const COPYDATASTRUCT *answer);
void wb_search_quit(void);

// keys.c
#define TAB_TAKEN L"HallTabTaken" // on the listener once Alt+Tab is Hall's, or stays another program's
void take_tab(void);
bool switch_key(UINT m, WPARAM wp);

// devices.c
void devices_start(void);
bool devices_message(UINT m, WPARAM wp, LPARAM lp);

// clips.c
void clips_changed(void);

// session.c
bool session_message(UINT m);

// tray.c
void tray_start(void);
void tray_keep(void);
void tray_stop(void);
RECT app_bars_leave(RECT area);
bool app_bar_move(HWND h, UINT edge, RECT *r, bool keep);

// windows.c
void windows_start(HWND listener);
bool windows_message(UINT message, WPARAM wp, LPARAM lp);
HICON item_icon(const wchar_t *path, int size);
HICON app_icon(const wchar_t *key, const wchar_t *exe, int size);
void describe(const wchar_t *exe, wchar_t *out, int cap);
