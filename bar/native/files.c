// The file manager's window. Windows draws and runs the list itself (IExplorerBrowser, the view that Explorer uses): menus, copying,
// undo, drag and drop, thumbnails. Everything around it is drawn in Blood (bar/files.blood).
#include "host.h"
#include <dwmapi.h>
#include <objbase.h>
#include <propkey.h>
#include <shellapi.h>
#include <shellscalingapi.h>
#include <shlobj.h>
#include <shlwapi.h>
#include <uxtheme.h>
#include <windowsx.h>

#ifndef FILES_CLASS
#define FILES_CLASS L"WinBloodFiles"
#endif

enum { ADDRESS, FILTER_FIELD, FILTER_TIMER = 1, CONTROL = 1, SHIFT = 2, ALT = 4 };

// One tab. Lives until the program ends, because the view may still hold one of its interfaces.
typedef struct View {
    IServiceProvider site;
    ICommDlgBrowser dialog;
    IExplorerBrowserEvents events;
    int id;
    IExplorerBrowser *browser; // nullptr once closed
    DWORD cookie;
    PIDLIST_ABSOLUTE at;
    wchar_t filter[200];
    struct View *next;
} View;

typedef struct { int32_t items, selected; int64_t size; int32_t sized; } Selection;
typedef struct { int32_t x, y, width, height, scale; } BarInfo;

static HWND window, fields[2];
static WNDPROC field_before[2];
static HFONT field_font;
static HBRUSH field_brush;
static COLORREF field_color, field_back;
static View *views, *current;
static RECT list, drag, maximize;
static wchar_t entered[32768];

// ---------------------------------------------------------------- the view's questions

static HWND view_window(void) {
    HWND h = nullptr;
    IShellView *v;
    if (current && current->browser && SUCCEEDED(IExplorerBrowser_GetCurrentView(current->browser, &IID_IShellView, (void **)&v))) {
        IShellView_GetWindow(v, &h);
        IShellView_Release(v);
    }
    return h;
}

static void *view_as(View *v, REFIID kind) {
    void *out = nullptr;
    if (v && v->browser && FAILED(IExplorerBrowser_GetCurrentView(v->browser, kind, &out))) out = nullptr;
    return out;
}

static void keep_name(IShellItem *item) {
    wchar_t *name = nullptr;
    entered[0] = 0;
    if (SUCCEEDED(IShellItem_GetDisplayName(item, SIGDN_DESKTOPABSOLUTEPARSING, &name))) lstrcpynW(entered, name, 32768);
    CoTaskMemFree(name);
}

// The one selected folder, also behind a shortcut, goes to `entered`.
static bool selected_folder(View *v) {
    IFolderView2 *f = view_as(v, &IID_IFolderView2);
    IShellItemArray *chosen = nullptr;
    IShellItem *item = nullptr, *behind = nullptr;
    SFGAOF facts = 0;
    DWORD count = 0;
    bool folder = false;
    if (!f) return false;
    if (IFolderView2_GetSelection(f, FALSE, &chosen) == S_OK && SUCCEEDED(IShellItemArray_GetCount(chosen, &count)) && count == 1
        && SUCCEEDED(IShellItemArray_GetItemAt(chosen, 0, &item))) {
        IShellItem_GetAttributes(item, SFGAO_FOLDER | SFGAO_STREAM | SFGAO_LINK, &facts);
        if (facts & SFGAO_LINK && SUCCEEDED(IShellItem_BindToHandler(item, nullptr, &BHID_LinkTargetItem, &IID_IShellItem, (void **)&behind))) {
            IShellItem_Release(item);
            item = behind;
            facts = 0;
            IShellItem_GetAttributes(item, SFGAO_FOLDER | SFGAO_STREAM, &facts);
        }
        folder = facts & SFGAO_FOLDER && !(facts & SFGAO_STREAM);
        if (folder) keep_name(item);
        IShellItem_Release(item);
    }
    if (chosen) IShellItemArray_Release(chosen);
    IFolderView2_Release(f);
    return folder;
}

#define VIEW_OF(part, field) ((View *)((char *)(part) - offsetof(View, field)))

static HRESULT ask(View *v, REFIID kind, void **out) {
    *out = nullptr;
    if (IsEqualIID(kind, &IID_IUnknown) || IsEqualIID(kind, &IID_IServiceProvider)) *out = &v->site;
    else if (IsEqualIID(kind, &IID_ICommDlgBrowser)) *out = &v->dialog;
    else if (IsEqualIID(kind, &IID_IExplorerBrowserEvents)) *out = &v->events;
    return *out ? S_OK : E_NOINTERFACE;
}

static HRESULT STDMETHODCALLTYPE site_ask(IServiceProvider *me, REFIID kind, void **out) { return ask(VIEW_OF(me, site), kind, out); }
static HRESULT STDMETHODCALLTYPE dialog_ask(ICommDlgBrowser *me, REFIID kind, void **out) { return ask(VIEW_OF(me, dialog), kind, out); }
static HRESULT STDMETHODCALLTYPE events_ask(IExplorerBrowserEvents *me, REFIID kind, void **out) { return ask(VIEW_OF(me, events), kind, out); }
static ULONG STDMETHODCALLTYPE site_ref(IServiceProvider *) { return 2; }
static ULONG STDMETHODCALLTYPE dialog_ref(ICommDlgBrowser *) { return 2; }
static ULONG STDMETHODCALLTYPE events_ref(IExplorerBrowserEvents *) { return 2; }

static HRESULT STDMETHODCALLTYPE site_service(IServiceProvider *me, REFGUID service, REFIID kind, void **out) {
    *out = nullptr;
    return IsEqualGUID(service, &SID_SExplorerBrowserFrame) ? ask(VIEW_OF(me, site), kind, out) : E_NOINTERFACE;
}

// Folders open in this window; for everything else Windows does what it always does.
static HRESULT STDMETHODCALLTYPE dialog_open(ICommDlgBrowser *me, IShellView *) {
    View *v = VIEW_OF(me, dialog);
    if (!selected_folder(v)) return S_FALSE;
    emit(EV_ENTER, PANEL, v->id, 0, GetKeyState(VK_CONTROL) < 0);
    return S_OK;
}

static HRESULT STDMETHODCALLTYPE dialog_changed(ICommDlgBrowser *me, IShellView *, ULONG what) {
    if (what == CDBOSC_SELCHANGE) emit(EV_PICK, PANEL, VIEW_OF(me, dialog)->id, 0, 0);
    return S_OK;
}

// The filter: each word must be somewhere in the name.
static HRESULT STDMETHODCALLTYPE dialog_include(ICommDlgBrowser *me, IShellView *shown, PCUITEMID_CHILD item) {
    View *v = VIEW_OF(me, dialog);
    IFolderView *f = nullptr;
    IShellFolder *folder = nullptr;
    STRRET packed;
    wchar_t name[MAX_PATH] = L"", words[200], *rest;
    if (!v->filter[0]) return S_OK;
    if (FAILED(IShellView_QueryInterface(shown, &IID_IFolderView, (void **)&f))) return S_OK;
    if (SUCCEEDED(IFolderView_GetFolder(f, &IID_IShellFolder, (void **)&folder))) {
        if (SUCCEEDED(IShellFolder_GetDisplayNameOf(folder, item, SHGDN_INFOLDER, &packed))) StrRetToBufW(&packed, item, name, MAX_PATH);
        IShellFolder_Release(folder);
    }
    IFolderView_Release(f);
    wcscpy(words, v->filter);
    for (wchar_t *w = wcstok(words, L" ", &rest); w; w = wcstok(nullptr, L" ", &rest)) if (!StrStrIW(name, w)) return S_FALSE;
    return S_OK;
}

static HRESULT STDMETHODCALLTYPE nav_pending(IExplorerBrowserEvents *, PCIDLIST_ABSOLUTE) { return S_OK; }
static HRESULT STDMETHODCALLTYPE nav_created(IExplorerBrowserEvents *, IShellView *) { return S_OK; }

static bool field_has_keys(void) { HWND f = GetFocus(); return f && (f == fields[0] || f == fields[1]); }

static void focus_list(void) {
    IShellView *v = view_as(current, &IID_IShellView);
    if (!v) return;
    if (GetForegroundWindow() == window) IShellView_UIActivate(v, SVUIA_ACTIVATE_FOCUS);
    IShellView_Release(v);
}

static HRESULT STDMETHODCALLTYPE nav_done(IExplorerBrowserEvents *me, PCIDLIST_ABSOLUTE to) {
    View *v = VIEW_OF(me, events);
    PIDLIST_ABSOLUTE from = v->at;
    v->at = ILCloneFull(to);
    // Going up marks the folder just left.
    PUIDLIST_RELATIVE below = from && v->at ? ILFindChild(v->at, from) : nullptr;
    if (below && below->mkid.cb) {
        PITEMID_CHILD child = ILCloneFirst(below);
        IShellView *s = view_as(v, &IID_IShellView);
        if (s && child) IShellView_SelectItem(s, child, SVSI_SELECT | SVSI_FOCUSED | SVSI_ENSUREVISIBLE | SVSI_DESELECTOTHERS);
        if (s) IShellView_Release(s);
        ILFree(child);
    }
    ILFree(from);
    if (v == current && !field_has_keys()) focus_list();
    emit(EV_PLACE, PANEL, v->id, 0, 0);
    return S_OK;
}

static HRESULT STDMETHODCALLTYPE nav_failed(IExplorerBrowserEvents *me, PCIDLIST_ABSOLUTE) {
    emit(EV_PLACE, PANEL, VIEW_OF(me, events)->id, 1, 0);
    return S_OK;
}

static IServiceProviderVtbl site_calls = { site_ask, site_ref, site_ref, site_service };
static ICommDlgBrowserVtbl dialog_calls = { dialog_ask, dialog_ref, dialog_ref, dialog_open, dialog_changed, dialog_include };
static IExplorerBrowserEventsVtbl event_calls = { events_ask, events_ref, events_ref, nav_pending, nav_created, nav_done, nav_failed };

// ---------------------------------------------------------------- tabs

static View *view_of(int id) {
    for (View *v = views; v; v = v->next) if (v->id == id && v->browser) return v;
    return nullptr;
}

static View *new_view(int id) {
    View *v = calloc(1, sizeof *v);
    if (!v) ExitProcess(3);
    *v = (View){ .site.lpVtbl = &site_calls, .dialog.lpVtbl = &dialog_calls, .events.lpVtbl = &event_calls, .id = id };
    FOLDERSETTINGS look = { FVM_DETAILS, 0 };
    if (FAILED(CoCreateInstance(&CLSID_ExplorerBrowser, nullptr, CLSCTX_INPROC_SERVER, &IID_IExplorerBrowser, (void **)&v->browser))) return nullptr;
    IUnknown_SetSite((IUnknown *)v->browser, (IUnknown *)&v->site);
    IExplorerBrowser_SetOptions(v->browser, EBO_NOBORDER | EBO_NOTRAVELLOG | EBO_ALWAYSNAVIGATE);
    if (FAILED(IExplorerBrowser_Initialize(v->browser, window, &list, &look))) { IExplorerBrowser_Release(v->browser); return nullptr; }
    IExplorerBrowser_SetPropertyBag(v->browser, L"WinBloodFiles"); // remembers each folder's view and columns
    IExplorerBrowser_Advise(v->browser, &v->events, &v->cookie);
    v->next = views;
    views = v;
    return v;
}

// "C:\" in quotes arrives from Windows with the last quote still on it.
static PIDLIST_ABSOLUTE place_of(const wchar_t *text, SFGAOF *facts) {
    static wchar_t full[32768];
    PIDLIST_ABSOLUTE item = nullptr;
    if (!ExpandEnvironmentStringsW(text, full, 32767)) return nullptr;
    StrTrimW(full, L" \"\t");
    if (full[0] && full[1] == L':' && !full[2]) wcscat(full, L"\\");
    if (FAILED(SHParseDisplayName(full, nullptr, &item, *facts, facts))) return nullptr;
    return item;
}

// Opens `place` in tab `id`, which is made when it is new. A file opens its folder and is marked there. False: there is no such place.
bool wb_files_go(int32_t id, const uint8_t *place, size_t len) {
    static wchar_t text[32768];
    SFGAOF facts = SFGAO_FOLDER | SFGAO_STREAM;
    widen(place, len, text, 32768);
    PIDLIST_ABSOLUTE item = place_of(text, &facts), file = nullptr;
    if (!item) return false;
    if (!(facts & SFGAO_FOLDER)) { file = ILCloneFull(item); ILRemoveLastID(item); }
    View *v = view_of(id);
    if (!v) v = new_view(id);
    bool ok = v != nullptr;
    if (ok) {
        v->filter[0] = 0;
        if (v == current) { KillTimer(window, FILTER_TIMER); SetWindowTextW(fields[FILTER_FIELD], L""); KillTimer(window, FILTER_TIMER); }
        ok = SUCCEEDED(IExplorerBrowser_BrowseToIDList(v->browser, item, SBSP_ABSOLUTE));
        IShellView *s = file ? view_as(v, &IID_IShellView) : nullptr;
        if (s) {
            IShellView_SelectItem(s, ILFindLastID(file), SVSI_SELECT | SVSI_FOCUSED | SVSI_ENSUREVISIBLE | SVSI_DESELECTOTHERS);
            IShellView_Release(s);
        }
    }
    ILFree(item);
    ILFree(file);
    return ok;
}

// A typed address: a folder opens in the tab, a file opens as if double-clicked.
bool wb_files_typed(int32_t id, const uint8_t *place, size_t len) {
    static wchar_t text[32768];
    SFGAOF facts = SFGAO_FOLDER | SFGAO_STREAM;
    widen(place, len, text, 32768);
    PIDLIST_ABSOLUTE item = place_of(text, &facts);
    if (!item) return false;
    bool folder = facts & SFGAO_FOLDER;
    if (!folder) {
        SHELLEXECUTEINFOW run = { .cbSize = sizeof run, .fMask = SEE_MASK_IDLIST, .hwnd = window, .lpIDList = item, .nShow = SW_SHOWNORMAL };
        ShellExecuteExW(&run);
    }
    ILFree(item);
    return folder ? wb_files_go(id, place, len) : true;
}

static void show_view(View *v, bool on) {
    IShellView *s = view_as(v, &IID_IShellView);
    HWND h = nullptr;
    if (!s) return;
    IShellView_GetWindow(s, &h);
    IShellView_Release(s);
    for (HWND up = GetParent(h); up && up != window; up = GetParent(h)) h = up;
    ShowWindow(h, on ? SW_SHOWNA : SW_HIDE);
}

void wb_files_show(int32_t id) {
    View *v = view_of(id);
    if (!v) return;
    for (View *o = views; o; o = o->next) if (o != v) show_view(o, false);
    if (v != current) {
        current = v;
        SetWindowTextW(fields[FILTER_FIELD], v->filter);
        KillTimer(window, FILTER_TIMER);
    }
    IExplorerBrowser_SetRect(v->browser, nullptr, list);
    show_view(v, true);
    focus_list();
}

void wb_files_drop(int32_t id) {
    View *v = view_of(id);
    if (!v) return;
    if (current == v) current = nullptr;
    IExplorerBrowser_Unadvise(v->browser, v->cookie);
    IUnknown_SetSite((IUnknown *)v->browser, nullptr);
    IExplorerBrowser_Destroy(v->browser);
    IExplorerBrowser_Release(v->browser);
    v->browser = nullptr;
}

void wb_files_list(int32_t x, int32_t y, int32_t w, int32_t h) {
    list = (RECT){ x, y, x + w, y + h };
    if (current) IExplorerBrowser_SetRect(current->browser, nullptr, list);
}

// ---------------------------------------------------------------- what Blood asks

static int put(wchar_t *out, int at, int cap, const wchar_t *name, const wchar_t *place) {
    int n = swprintf(out + at, (size_t)(cap - at), L"%ls\t%ls\n", name, place);
    return n < 0 ? at : at + n;
}

// From This PC down to the folder itself: one "name<tab>place" per line.
static void address(View *v, wchar_t *out, int cap) {
    IShellItem *chain[64], *item = nullptr, *up;
    int count = 0, at = 0;
    if (v->at) SHCreateItemFromIDList(v->at, &IID_IShellItem, (void **)&item);
    while (item && count < 64) {
        chain[count++] = item;
        up = nullptr;
        if (FAILED(IShellItem_GetParent(item, &up))) up = nullptr;
        item = up;
    }
    // The last one is the desktop, which holds everything; it only counts when it is the place itself.
    for (int i = count - 1; i >= 0; i--) {
        wchar_t *name = nullptr, *place = nullptr;
        if ((i < count - 1 || count == 1) && SUCCEEDED(IShellItem_GetDisplayName(chain[i], SIGDN_NORMALDISPLAY, &name))
            && SUCCEEDED(IShellItem_GetDisplayName(chain[i], SIGDN_DESKTOPABSOLUTEPARSING, &place))) at = put(out, at, cap, name, place);
        CoTaskMemFree(name);
        CoTaskMemFree(place);
        IShellItem_Release(chain[i]);
    }
}

static void drives(wchar_t *out, int cap) {
    wchar_t roots[512], name[MAX_PATH];
    int at = 0;
    if (!GetLogicalDriveStringsW(510, roots)) return;
    for (wchar_t *r = roots; *r; r += wcslen(r) + 1) {
        UINT kind = GetDriveTypeW(r);
        int used = -1;
        ULARGE_INTEGER total, left;
        // A network drive that does not answer would hold up the window.
        bool local = kind == DRIVE_FIXED || kind == DRIVE_REMOVABLE;
        name[0] = 0;
        if (local) GetVolumeInformationW(r, name, MAX_PATH, nullptr, nullptr, nullptr, nullptr, 0);
        if (local && GetDiskFreeSpaceExW(r, nullptr, &total, &left) && total.QuadPart) used = (int)((total.QuadPart - left.QuadPart) * 100 / total.QuadPart);
        if (!name[0]) wcscpy(name, kind == DRIVE_REMOTE ? L"Network drive" : kind == DRIVE_CDROM ? L"Disc" : kind == DRIVE_REMOVABLE ? L"Removable disk" : L"Local disk");
        int n = swprintf(out + at, (size_t)(cap - at), L"%ls (%.2ls)\t%ls\t%d\n", name, r, r, used);
        if (n > 0) at += n;
    }
}

// `what`: 0 place, 1 name, 2 address, 3 drives, 4 address field, 5 folder from EV_ENTER, 6 usual folders.
size_t wb_files_text(int32_t id, int32_t what, uint8_t *out, size_t cap) {
    static wchar_t text[32768];
    View *v = view_of(id);
    text[0] = 0;
    if (what < 2 && v && v->at) {
        wchar_t *name = nullptr;
        if (SUCCEEDED(SHGetNameFromIDList(v->at, what ? SIGDN_NORMALDISPLAY : SIGDN_DESKTOPABSOLUTEPARSING, &name))) lstrcpynW(text, name, 32768);
        CoTaskMemFree(name);
    }
    if (what == 2 && v) address(v, text, 32768);
    if (what == 3) drives(text, 32768);
    if (what == 4) GetWindowTextW(fields[ADDRESS], text, 32768);
    if (what == 5) return narrow(entered, out, cap);
    if (what == 6) {
        const KNOWNFOLDERID *ids[] = { &FOLDERID_Desktop, &FOLDERID_Downloads, &FOLDERID_Documents, &FOLDERID_Pictures };
        for (int i = 0; i < 4; i++) {
            wchar_t *path = nullptr;
            if (SUCCEEDED(SHGetKnownFolderPath(ids[i], 0, nullptr, &path)) && wcslen(text) + wcslen(path) < 32760) { wcscat(text, path); wcscat(text, L"\n"); }
            CoTaskMemFree(path);
        }
    }
    return narrow(text, out, cap);
}

// The name and icon of any place, kept for the life of the program.
typedef struct Known { struct Known *next; HICON icon; int size; wchar_t name[128], place[]; } Known;

static Known *known(const uint8_t *place, size_t len, int size) {
    static Known *all;
    static wchar_t p[32768];
    widen(place, len, p, 32768);
    for (Known *k = all; k; k = k->next) if (k->size == size && !wcscmp(k->place, p)) return k;
    Known *k = calloc(1, sizeof *k + (wcslen(p) + 1) * sizeof *p);
    IShellItem *item = nullptr;
    wchar_t *name = nullptr;
    if (!k) ExitProcess(3);
    wcscpy(k->place, p);
    k->size = size;
    k->icon = item_icon(p, size);
    if (SUCCEEDED(SHCreateItemFromParsingName(p, nullptr, &IID_IShellItem, (void **)&item))) {
        if (SUCCEEDED(IShellItem_GetDisplayName(item, SIGDN_NORMALDISPLAY, &name))) lstrcpynW(k->name, name, 128);
        CoTaskMemFree(name);
        IShellItem_Release(item);
    }
    k->next = all;
    all = k;
    return k;
}

int64_t wb_files_icon(const uint8_t *place, size_t len, int32_t size) { return (int64_t)(intptr_t)known(place, len, size)->icon; }
size_t wb_files_name(const uint8_t *place, size_t len, uint8_t *out, size_t cap) { return narrow(known(place, len, 16)->name, out, cap); }

// Sizes of up to 2,000 chosen files; `sized` is 0 when a folder or too many are chosen.
void wb_files_count(Selection *out) {
    *out = (Selection){ 0 };
    IFolderView2 *f = view_as(current, &IID_IFolderView2);
    IShellItemArray *chosen = nullptr;
    int n = 0;
    if (!f) return;
    if (SUCCEEDED(IFolderView2_ItemCount(f, SVGIO_ALLVIEW, &n))) out->items = n;
    n = 0;
    if (SUCCEEDED(IFolderView2_ItemCount(f, SVGIO_SELECTION, &n))) out->selected = n;
    if (n > 0 && n <= 2000 && IFolderView2_GetSelection(f, FALSE, &chosen) == S_OK) {
        out->sized = 1;
        for (DWORD i = 0; i < (DWORD)n; i++) {
            IShellItem2 *item = nullptr;
            ULONGLONG size;
            if (FAILED(IShellItemArray_GetItemAt(chosen, i, (IShellItem **)&item))) continue;
            IShellItem2 *full = nullptr;
            if (FAILED(IShellItem2_QueryInterface(item, &IID_IShellItem2, (void **)&full)) || FAILED(IShellItem2_GetUInt64(full, &PKEY_Size, &size))) out->sized = 0;
            else out->size += (int64_t)size;
            if (full) IShellItem2_Release(full);
            IShellItem2_Release(item);
        }
        IShellItemArray_Release(chosen);
    }
    IFolderView2_Release(f);
}

int32_t wb_files_view(void) {
    IFolderView2 *f = view_as(current, &IID_IFolderView2);
    FOLDERVIEWMODE mode = FVM_DETAILS;
    int size = 0;
    if (!f) return 0;
    IFolderView2_GetViewModeAndIconSize(f, &mode, &size);
    IFolderView2_Release(f);
    return mode == FVM_LIST ? 1 : mode == FVM_TILE ? 2 : mode == FVM_ICON || mode == FVM_THUMBNAIL ? (size >= 200 ? 5 : size >= 90 ? 4 : 3) : 0;
}

static void new_folder(void) {
    IShellView *v = view_as(current, &IID_IShellView);
    IContextMenu *menu = nullptr;
    if (!v) return;
    if (SUCCEEDED(IShellView_GetItemObject(v, SVGIO_BACKGROUND, &IID_IContextMenu, (void **)&menu))) {
        HMENU m = CreatePopupMenu();
        IContextMenu_QueryContextMenu(menu, m, 0, 1, 0x7FFF, CMF_NORMAL);
        CMINVOKECOMMANDINFO run = { .cbSize = sizeof run, .hwnd = window, .lpVerb = CMDSTR_NEWFOLDERA, .nShow = SW_SHOWNORMAL };
        IContextMenu_InvokeCommand(menu, &run);
        DestroyMenu(m);
        IContextMenu_Release(menu);
    }
    IShellView_Release(v);
}

// 0 minimize, 1 maximize or back, 2 close, 3 refresh, 4 new folder, 5 keyboard to the list, 10 and up: the views of wb_files_view.
void wb_files_do(int32_t what) {
    if (what == 0) ShowWindow(window, SW_MINIMIZE);
    if (what == 1) ShowWindow(window, IsZoomed(window) ? SW_RESTORE : SW_MAXIMIZE);
    if (what == 2) PostMessageW(window, WM_CLOSE, 0, 0);
    if (what == 3) {
        IShellView *v = view_as(current, &IID_IShellView);
        if (v) { IShellView_Refresh(v); IShellView_Release(v); }
    }
    if (what == 4) new_folder();
    if (what == 5) focus_list();
    if (what >= 10 && what <= 15) {
        static const struct { FOLDERVIEWMODE mode; int size; } looks[] = { { FVM_DETAILS, 16 }, { FVM_LIST, 16 }, { FVM_TILE, 48 }, { FVM_ICON, 48 }, { FVM_ICON, 96 }, { FVM_ICON, 256 } };
        IFolderView2 *f = view_as(current, &IID_IFolderView2);
        if (f) { IFolderView2_SetViewModeAndIconSize(f, looks[what - 10].mode, looks[what - 10].size); IFolderView2_Release(f); }
    }
}

// ---------------------------------------------------------------- the two text fields

static LRESULT CALLBACK field_proc(HWND h, UINT m, WPARAM wp, LPARAM lp) {
    int which = h == fields[FILTER_FIELD];
    if (m == WM_KEYDOWN && (wp == VK_RETURN || wp == VK_ESCAPE)) { emit(EV_GO, PANEL, which, wp == VK_RETURN, 0); return 0; }
    if (m == WM_KEYDOWN && wp == VK_DOWN && which) { focus_list(); return 0; }
    if (m == WM_CHAR && (wp == '\r' || wp == '\n' || wp == 27 || wp == 127)) return 0;
    if (m == WM_KILLFOCUS && !which) emit(EV_GO, PANEL, ADDRESS, 0, 0);
    return CallWindowProcW(field_before[which], h, m, wp, lp);
}

// `w` 0 hides it. The colors are 0xFFRRGGBB.
void wb_files_field(int32_t which, int32_t x, int32_t y, int32_t w, int32_t h, int32_t size, uint32_t color, uint32_t back) {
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
void wb_files_edit(int32_t which, const uint8_t *text, size_t len) {
    static wchar_t t[32768];
    widen(text, len, t, 32768);
    if (which == ADDRESS) SetWindowTextW(fields[ADDRESS], t);
    SetFocus(fields[which]);
    SendMessageW(fields[which], EM_SETSEL, 0, -1);
}

static void apply_filter(void) {
    KillTimer(window, FILTER_TIMER);
    wchar_t text[200];
    GetWindowTextW(fields[FILTER_FIELD], text, 200);
    if (!current || !wcscmp(text, current->filter)) return;
    wcscpy(current->filter, text);
    wb_files_do(3);
    emit(EV_PICK, PANEL, current->id, 0, 0);
}

// ---------------------------------------------------------------- keys

// Keys of the window itself, before the list or a field sees them. Blood decides what they do.
static bool own_key(WPARAM key, int held, bool typing) {
    if (held == CONTROL) return key == 'T' || key == 'W' || key == 'L' || key == 'F' || key == 'E' || key == 'N' || key == VK_TAB || (key >= '1' && key <= '9' && !typing);
    if (held == (CONTROL | SHIFT)) return key == VK_TAB || (key == 'N' && !typing);
    if (held == ALT) return key == VK_LEFT || key == VK_RIGHT || key == VK_UP || key == 'D';
    if (held) return false;
    return key == VK_F5 || key == VK_F4 || (key == VK_BACK && !typing);
}

// True: the message is dealt with.
static bool before(MSG *m) {
    if (m->message == WM_XBUTTONUP && IsChild(GetAncestor(m->hwnd, GA_ROOT), m->hwnd)) {
        emit(EV_KEY, PANEL, HIWORD(m->wParam) == XBUTTON1 ? VK_LEFT : VK_RIGHT, 0, ALT);
        return true;
    }
    HWND shown = view_window();
    if (m->message == WM_MBUTTONUP && shown && IsChild(shown, m->hwnd)) {
        // A click of the left button marks the item under the pointer; then it opens in a tab of its own.
        SendMessageW(m->hwnd, WM_LBUTTONDOWN, MK_LBUTTON, m->lParam);
        SendMessageW(m->hwnd, WM_LBUTTONUP, 0, m->lParam);
        if (selected_folder(current)) emit(EV_ENTER, PANEL, current->id, 0, 1);
        return true;
    }
    if (m->message != WM_KEYDOWN && m->message != WM_SYSKEYDOWN) return false;
    HWND focus = GetFocus();
    bool mine = field_has_keys(), inside = shown && (focus == shown || IsChild(shown, focus));
    wchar_t class[16] = L"";
    if (focus) GetClassNameW(focus, class, 16);
    bool renaming = inside && !wcsicmp(class, L"Edit");
    int held = (GetKeyState(VK_CONTROL) < 0 ? CONTROL : 0) | (GetKeyState(VK_SHIFT) < 0 ? SHIFT : 0) | (GetKeyState(VK_MENU) < 0 ? ALT : 0);
    if (!renaming && own_key(m->wParam, held, mine)) {
        emit(EV_KEY, PANEL, (int)m->wParam, 0, held);
        return true;
    }
    if (!inside || !current) return false;
    IInputObject *keys = nullptr;
    HRESULT done = S_FALSE;
    if (SUCCEEDED(IExplorerBrowser_QueryInterface(current->browser, &IID_IInputObject, (void **)&keys))) {
        done = IInputObject_TranslateAcceleratorIO(keys, m);
        IInputObject_Release(keys);
    }
    return done == S_OK;
}

// ---------------------------------------------------------------- the window

static int scale(void) { return (int)GetDpiForWindow(window) * 100 / 96; }

static void tell_size(void) {
    RECT r;
    GetClientRect(window, &r);
    if (r.right > 0 && r.bottom > 0) emit(EV_SIZE, PANEL, r.right, r.bottom, scale());
    yield(); // Windows runs its own loop while the edge is dragged; the picture must follow
}

static LRESULT CALLBACK files_proc(HWND h, UINT m, WPARAM wp, LPARAM lp) {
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
        if (!IsZoomed(h) && p.y < 4 * scale() / 100) return HTTOP;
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
    case WM_NCLBUTTONUP: if (wp == HTMAXBUTTON) { wb_files_do(1); return 0; } break;
    case WM_MOUSEACTIVATE: return DefWindowProcW(h, m, wp, lp);
    case WM_SETFOCUS: focus_list(); return 0;
    case WM_SIZE: if (wp != SIZE_MINIMIZED) tell_size(); return 0;
    case WM_DPICHANGED: {
        RECT *r = (RECT *)lp;
        SetWindowPos(h, nullptr, r->left, r->top, r->right - r->left, r->bottom - r->top, SWP_NOZORDER | SWP_NOACTIVATE);
        tell_size();
        return 0;
    }
    case WM_GETMINMAXINFO: {
        MINMAXINFO *i = (MINMAXINFO *)lp;
        i->ptMinTrackSize = (POINT){ 480 * scale() / 100, 260 * scale() / 100 };
        return 0;
    }
    case WM_SETTINGCHANGE: if (lp && !wcscmp((wchar_t *)lp, L"ImmersiveColorSet")) tell_size(); break;
    case WM_TIMER: if (wp == FILTER_TIMER) apply_filter(); return 0;
    case WM_COMMAND:
        if (HIWORD(wp) == EN_CHANGE && (HWND)lp == fields[FILTER_FIELD]) SetTimer(h, FILTER_TIMER, 200, nullptr);
        return 0;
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

// Makes the window without showing it. `at` with width 0 lets Windows choose; its `scale` is 1 for a maximized window.
void wb_files_start(const BarInfo *at) {
    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    OleInitialize(nullptr);
    SetCurrentProcessExplicitAppUserModelID(L"WinBlood.Files");
    dark_menus();
    HINSTANCE self = GetModuleHandleW(nullptr);
    RegisterClassW(&(WNDCLASSW){ .lpfnWndProc = files_proc, .hInstance = self, .hCursor = LoadCursorW(nullptr, IDC_ARROW), .lpszClassName = FILES_CLASS });
    BarInfo place = at->width > 0 && near_monitor(*at) ? *at : (BarInfo){ CW_USEDEFAULT, CW_USEDEFAULT, 1000, 640, 0 };
    // Not exactly on top of a window that is open already.
    for (HWND o = nullptr; place.x != CW_USEDEFAULT && (o = FindWindowExW(nullptr, o, FILES_CLASS, nullptr));) {
        RECT r;
        GetWindowRect(o, &r);
        if (r.left == place.x && r.top == place.y) { place.x += 28; place.y += 28; o = nullptr; }
    }
    window = CreateWindowExW(0, FILES_CLASS, L"Files", WS_OVERLAPPEDWINDOW | WS_CLIPCHILDREN, place.x, place.y, place.width, place.height, nullptr, nullptr, self, nullptr);
    if (!window) ExitProcess(3);
    surfaces[PANEL].hwnd = window;
    SetWindowPos(window, nullptr, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE | SWP_FRAMECHANGED); // drops the title bar of Windows
    for (int i = 0; i < 2; i++) {
        fields[i] = CreateWindowExW(0, L"EDIT", nullptr, WS_CHILD | WS_CLIPSIBLINGS | ES_AUTOHSCROLL, 0, 0, 0, 0, window, nullptr, self, nullptr);
        if (!fields[i]) ExitProcess(3);
        field_before[i] = (WNDPROC)SetWindowLongPtrW(fields[i], GWLP_WNDPROC, (LONG_PTR)field_proc);
    }
    SendMessageW(fields[ADDRESS], EM_SETLIMITTEXT, 32000, 0);
    SendMessageW(fields[FILTER_FIELD], EM_SETLIMITTEXT, 190, 0);
    SendMessageW(fields[FILTER_FIELD], EM_SETCUEBANNER, TRUE, (LPARAM)L"Filter");
    SHAutoComplete(fields[ADDRESS], SHACF_FILESYS_DIRS | SHACF_AUTOSUGGEST_FORCE_ON | SHACF_AUTOAPPEND_FORCE_OFF);
    SHSTOCKICONINFO folder = { .cbSize = sizeof folder };
    if (SUCCEEDED(SHGetStockIconInfo(SIID_FOLDER, SHGSI_ICON | SHGSI_LARGEICON, &folder))) SendMessageW(window, WM_SETICON, ICON_BIG, (LPARAM)folder.hIcon);
    if (SUCCEEDED(SHGetStockIconInfo(SIID_FOLDER, SHGSI_ICON | SHGSI_SMALLICON, &folder))) SendMessageW(window, WM_SETICON, ICON_SMALL, (LPARAM)folder.hIcon);
    pump_on_fiber(before);
    tell_size();
}

void wb_files_open(bool full) {
    ShowWindow(window, full ? SW_SHOWMAXIMIZED : SW_SHOWNORMAL);
    SetForegroundWindow(window);
    focus_list();
}

// The empty part of the top row moves the window; the other part is the maximize button.
void wb_files_caption(int32_t left, int32_t right, int32_t height, int32_t button, int32_t width) {
    drag = (RECT){ left, 0, right, height };
    maximize = (RECT){ button, 0, button + width, height };
}

void wb_files_title(const uint8_t *text, size_t len, bool light) {
    wchar_t t[300];
    BOOL dark = !light;
    widen(text, len, t, 300);
    SetWindowTextW(window, t);
    DwmSetWindowAttribute(window, DWMWA_USE_IMMERSIVE_DARK_MODE, &dark, sizeof dark);
    for (int i = 0; i < 2; i++) SetWindowTheme(fields[i], dark ? L"DarkMode_CFD" : nullptr, nullptr);
}

// Where the window is when it is not maximized or minimized; `scale` is 1 when it is maximized.
void wb_files_place(BarInfo *out) {
    WINDOWPLACEMENT p = { sizeof p };
    GetWindowPlacement(window, &p);
    RECT r = p.rcNormalPosition;
    HMONITOR on = MonitorFromWindow(window, MONITOR_DEFAULTTONEAREST);
    MONITORINFO mi = { sizeof mi };
    GetMonitorInfoW(on, &mi);
    // Windows counts these from the corner of the free part of the monitor.
    OffsetRect(&r, mi.rcWork.left - mi.rcMonitor.left, mi.rcWork.top - mi.rcMonitor.top);
    *out = (BarInfo){ r.left, r.top, r.right - r.left, r.bottom - r.top, IsZoomed(window) };
}

bool wb_files_full(void) { return IsZoomed(window); }

// Empties the filter at once.
void wb_files_filter(void) {
    SetWindowTextW(fields[FILTER_FIELD], L"");
    apply_filter();
}

// As wb_menu, at a place in the window.
int32_t wb_files_menu(int32_t x, int32_t y, const uint8_t *items, size_t len) {
    POINT p = { x, y };
    ClientToScreen(window, &p);
    return wb_menu(p.x, p.y, items, len);
}

// Starts another window in a process of its own.
void wb_files_window(const uint8_t *place, size_t len) {
    static wchar_t line[32768], p[32000];
    wchar_t self[MAX_PATH];
    widen(place, len, p, 32000);
    GetModuleFileNameW(nullptr, self, MAX_PATH);
    swprintf(line, 32768, L"--files \"%ls\"", p);
    ShellExecuteW(nullptr, nullptr, self, line, nullptr, SW_SHOWNORMAL);
}
