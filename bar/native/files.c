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
#define FILES_CLASS L"HallFiles"
#endif

enum { ADDRESS, FILTER_FIELD, FILTER_TIMER = 1 };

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

static View *views, *current;
static RECT list;
static wchar_t *entered; // of 32768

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

// The search in the folder itself: each word must be somewhere in the name.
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
    IExplorerBrowser_SetPropertyBag(v->browser, L"HallFiles"); // remembers each folder's view and columns
    IExplorerBrowser_Advise(v->browser, &v->events, &v->cookie);
    v->next = views;
    views = v;
    return v;
}

// "C:\" in quotes arrives from Windows with the last quote still on it.
static PIDLIST_ABSOLUTE place_of(const wchar_t *text, SFGAOF *facts) {
    ROOM(full, 32768);
    PIDLIST_ABSOLUTE item = nullptr;
    if (!ExpandEnvironmentStringsW(text, full, 32767)) return nullptr;
    StrTrimW(full, L" \"\t");
    if (full[0] && full[1] == L':' && !full[2]) wcscat(full, L"\\");
    if (FAILED(SHParseDisplayName(full, nullptr, &item, *facts, facts))) return nullptr;
    return item;
}

// Opens `place` in tab `id`, which is made when it is new. A file opens its folder and is marked there. False: there is no such place.
bool wb_files_go(int32_t id, const uint8_t *place, size_t len) {
    ROOM(text, 32768);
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
    ROOM(text, 32768);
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

// `what`: 0 place, 1 name, 2 address, 3 drives, 4 address field, 5 folder from EV_ENTER, 6 usual folders, 7 search words.
size_t wb_files_text(int32_t id, int32_t what, uint8_t *out, size_t cap) {
    ROOM(text, 32768);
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
    if (what == 7 && v) return narrow(v->filter, out, cap);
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

// The matches of `words` in the subfolders of a tab's folder: first the folder, then see below_ask in search.c, one per line.
size_t wb_files_below(int32_t id, const uint8_t *words, size_t len, int32_t *state, uint8_t *out, size_t cap) {
    ROOM(folder, 32768);
    View *v = view_of(id);
    *state = 3;
    if (!v || !v->at || !SHGetPathFromIDListEx(v->at, folder, 32768, GPFIDL_DEFAULT)) return 0;
    size_t n = narrow(folder, out, cap - 1);
    out[n++] = '\n';
    return n + below_ask(window, folder, words, len, out + n, cap - n, state);
}

// The name and icon of any place, kept for the life of the program.
typedef struct Known { struct Known *next; HICON icon; int size; wchar_t name[128], place[]; } Known;

// `size` 0: only the name.
static Known *known(const uint8_t *place, size_t len, int size) {
    static Known *all;
    ROOM(p, 32768);
    widen(place, len, p, 32768);
    for (Known *k = all; k; k = k->next) {
        if (wcscmp(k->place, p) || (size && k->size && k->size != size)) continue;
        if (size && !k->size) { k->size = size; k->icon = item_icon(p, size); }
        return k;
    }
    Known *k = calloc(1, sizeof *k + (wcslen(p) + 1) * sizeof *p);
    IShellItem *item = nullptr;
    wchar_t *name = nullptr;
    if (!k) ExitProcess(3);
    wcscpy(k->place, p);
    k->size = size;
    if (size) k->icon = item_icon(p, size);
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
size_t wb_files_name(const uint8_t *place, size_t len, uint8_t *out, size_t cap) { return narrow(known(place, len, 0)->name, out, cap); }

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

// 3 refresh, 4 new folder, 5 keyboard to the list, 10 and up: the views of wb_files_view.
void wb_files_do(int32_t what) {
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

// What a field does besides editing. True: the message is dealt with.
static bool field_message(int which, UINT m, WPARAM wp) {
    if (m == WM_KEYDOWN && wp == VK_DOWN && which == FILTER_FIELD) { focus_list(); return true; }
    if (m == WM_KILLFOCUS && which == ADDRESS) emit(EV_GO, PANEL, ADDRESS, 0, 0);
    return false;
}

static void apply_filter(void) {
    KillTimer(window, FILTER_TIMER);
    wchar_t text[200];
    GetWindowTextW(fields[FILTER_FIELD], text, 200);
    if (!current || !wcscmp(text, current->filter)) return;
    wcscpy(current->filter, text);
    wb_files_do(3);
    emit(EV_PICK, PANEL, current->id, 1, 0);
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

static bool message(UINT m, WPARAM wp, LPARAM lp) {
    if (m == WM_SETFOCUS) { focus_list(); return true; }
    if (m == WM_COPYDATA) { below_take((const COPYDATASTRUCT *)lp); return true; }
    if (m == WM_TIMER && wp == FILTER_TIMER) { apply_filter(); return true; }
    if (m == WM_COMMAND && HIWORD(wp) == EN_CHANGE && (HWND)lp == fields[FILTER_FIELD]) { SetTimer(window, FILTER_TIMER, 200, nullptr); return true; }
    return false;
}

// See frame_make.
void wb_files_start(const BarInfo *at) {
    entered = text_room(32768);
    dark_menus();
    frame_make(&(Frame){ FILES_CLASS, L"Hall.Files", SIID_FOLDER, 1000, 640, 480, 260, before, message, field_message }, at);
    SendMessageW(fields[ADDRESS], EM_SETLIMITTEXT, 32000, 0);
    SendMessageW(fields[FILTER_FIELD], EM_SETCUEBANNER, TRUE, (LPARAM)L"Search");
}

void wb_files_open(bool full) {
    frame_open(full);
    focus_list();
    SHAutoComplete(fields[ADDRESS], SHACF_FILESYS_DIRS | SHACF_AUTOSUGGEST_FORCE_ON | SHACF_AUTOAPPEND_FORCE_OFF);
}

// Empties the filter at once.
void wb_files_filter(void) {
    SetWindowTextW(fields[FILTER_FIELD], L"");
    apply_filter();
}

// Starts another window in a process of its own.
void wb_files_window(const uint8_t *place, size_t len) {
    ROOM(line, 32768);
    ROOM(p, 32000);
    wchar_t self[MAX_PATH];
    widen(place, len, p, 32000);
    GetModuleFileNameW(nullptr, self, MAX_PATH);
    swprintf(line, 32768, L"--files \"%ls\"", p);
    ShellExecuteW(nullptr, nullptr, self, line, nullptr, SW_SHOWNORMAL);
}
