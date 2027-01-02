// Other programs' windows: listing them, what they are called, their icons, and acting on them.
#define INITGUID
#include "host.h"
#include <appmodel.h>
#include <dwmapi.h>
#include <propkey.h>
#include <propsys.h>
#include <shellapi.h>
#include <shlobj.h>
#include <shlwapi.h>
#include <shobjidl.h>
#include <wincodec.h>

typedef struct { int64_t handle; uint32_t facts; } WindowInfo;

enum { VISIBLE = 1, CLOAKED = 2, OWNED = 4, TOOL = 8, APP = 16, NO_ACTIVATE = 32, TITLED = 64 };

typedef struct {
    HWND hwnd;
    DWORD pid;
    uint32_t facts;
    bool seen, named;
    struct { HICON icon; int size; bool stale; } icons[2]; // for the bar, and for the list of Alt+Tab
    wchar_t key[MAX_PATH], exe[MAX_PATH], name[128];
} Window;

static Window *list;
static int count, room;
static UINT shell_hook;

static void CALLBACK changed(HWINEVENTHOOK, DWORD, HWND h, LONG object, LONG child, DWORD, DWORD) {
    if (h && object == OBJID_WINDOW && child == CHILDID_SELF && GetAncestor(h, GA_ROOT) == h) windows_dirty = true;
}

void windows_start(HWND listener) {
    shell_hook = RegisterWindowMessageW(L"SHELLHOOK");
    RegisterShellHookWindow(listener);
    const DWORD watched[][2] = {
        { EVENT_SYSTEM_FOREGROUND, EVENT_SYSTEM_FOREGROUND }, { EVENT_SYSTEM_MINIMIZESTART, EVENT_SYSTEM_MINIMIZEEND },
        { EVENT_OBJECT_DESTROY, EVENT_OBJECT_HIDE }, { EVENT_OBJECT_CLOAKED, EVENT_OBJECT_UNCLOAKED },
    };
    for (int i = 0; i < 4; i++)
        SetWinEventHook(watched[i][0], watched[i][1], nullptr, changed, 0, 0, WINEVENT_OUTOFCONTEXT | WINEVENT_SKIPOWNPROCESS);
}

static Window *find(HWND h) {
    for (int i = 0; i < count; i++) if (list[i].hwnd == h) return &list[i];
    return nullptr;
}

bool windows_message(UINT m, WPARAM wp, LPARAM lp) {
    if (!shell_hook || m != shell_hook) return false;
    windows_dirty = true;
    if (wp == HSHELL_FLASH) emit(EV_FLASH, -1, 0, 0, lp);
    if (wp == HSHELL_APPCOMMAND && alone) emit(EV_MEDIA, -1, GET_APPCOMMAND_LPARAM(lp), 0, 0);
    if (wp == HSHELL_REDRAW) {
        Window *w = find((HWND)lp);
        if (w) w->icons[0].stale = w->icons[1].stale = true; // a new title often comes with a new icon
    }
    return true;
}

static uint32_t facts_of(HWND h) {
    uint32_t f = 0;
    LONG ex = GetWindowLongW(h, GWL_EXSTYLE);
    int cloaked = 0;
    if (IsWindowVisible(h)) f |= VISIBLE;
    if (SUCCEEDED(DwmGetWindowAttribute(h, DWMWA_CLOAKED, &cloaked, sizeof cloaked)) && cloaked) f |= CLOAKED;
    if (GetWindow(h, GW_OWNER)) f |= OWNED;
    if (ex & WS_EX_TOOLWINDOW) f |= TOOL;
    if (ex & WS_EX_APPWINDOW) f |= APP;
    if (ex & WS_EX_NOACTIVATE) f |= NO_ACTIVATE;
    if (GetWindowTextLengthW(h) > 0) f |= TITLED;
    return f;
}

static BOOL CALLBACK add(HWND h, LPARAM) {
    if (!IsWindowVisible(h)) return TRUE;
    DWORD pid = 0;
    GetWindowThreadProcessId(h, &pid);
    Window *w = find(h);
    if (w && w->pid != pid) w->seen = false; // the handle was reused: dropped below, added again next time
    else if (w) { w->seen = true; w->facts = facts_of(h); }
    else {
        if (count == room) {
            room = room ? room * 2 : 64;
            list = realloc(list, (size_t)room * sizeof *list);
            if (!list) ExitProcess(3);
        }
        list[count++] = (Window){ .hwnd = h, .pid = pid, .seen = true, .facts = facts_of(h) };
    }
    return TRUE;
}

int32_t wb_windows(void) {
    for (int i = 0; i < count; i++) list[i].seen = false;
    EnumWindows(add, 0);
    int kept = 0;
    for (int i = 0; i < count; i++) {
        if (list[i].seen) list[kept++] = list[i];
        else for (int k = 0; k < 2; k++) if (list[i].icons[k].icon) DestroyIcon(list[i].icons[k].icon);
    }
    return count = kept;
}

void wb_window(int32_t i, WindowInfo *out) { *out = (WindowInfo){ (int64_t)(intptr_t)list[i].hwnd, list[i].facts }; }

static void file_name(const wchar_t *path, wchar_t *out, int cap) {
    const wchar_t *slash = wcsrchr(path, L'\\');
    lstrcpynW(out, slash ? slash + 1 : path, cap);
}

static IShellItem *app_item(const wchar_t *key) {
    wchar_t path[MAX_PATH + 32];
    IShellItem *item = nullptr;
    swprintf(path, MAX_PATH + 32, L"shell:AppsFolder\\%ls", key);
    SHCreateItemFromParsingName(path, nullptr, &IID_IShellItem, (void **)&item);
    return item;
}

void describe(const wchar_t *exe, wchar_t *out, int cap) {
    DWORD size = GetFileVersionInfoSizeW(exe, nullptr);
    void *data = size ? malloc(size) : nullptr;
    struct { WORD language, page; } *lang;
    UINT len;
    if (data && GetFileVersionInfoW(exe, 0, size, data) && VerQueryValueW(data, L"\\VarFileInfo\\Translation", (void **)&lang, &len) && len >= 4) {
        wchar_t query[64], *text;
        swprintf(query, 64, L"\\StringFileInfo\\%04x%04x\\FileDescription", lang->language, lang->page);
        if (VerQueryValueW(data, query, (void **)&text, &len) && len > 1) lstrcpynW(out, text, cap);
    }
    free(data);
    if (!out[0]) {
        file_name(exe, out, cap);
        wchar_t *dot = wcsrchr(out, L'.');
        if (dot) *dot = 0;
    }
}

// A program that is installed as a package has a '!' in its id and is started by that id.
static bool packaged(const wchar_t *key) { return wcschr(key, L'!') != nullptr; }

// Hall's own windows: "Hall.Files" is started with --files. The Start menu knows their names and icons.
static bool own(const wchar_t *key) { return !wcsncmp(key, L"Hall.", 5); }

static void name(Window *w) {
    if (w->named) return;
    w->named = true;
    process_path(w->pid, w->exe, MAX_PATH);
    IPropertyStore *store = nullptr;
    if (SUCCEEDED(SHGetPropertyStoreForWindow(w->hwnd, &IID_IPropertyStore, (void **)&store))) {
        PROPVARIANT v;
        PropVariantInit(&v);
        if (SUCCEEDED(IPropertyStore_GetValue(store, &PKEY_AppUserModel_ID, &v)) && v.vt == VT_LPWSTR) lstrcpynW(w->key, v.pwszVal, MAX_PATH);
        PropVariantClear(&v);
        IPropertyStore_Release(store);
    }
    if (!w->key[0]) {
        HANDLE p = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, w->pid);
        UINT32 len = MAX_PATH;
        if (p && GetApplicationUserModelId(p, &len, w->key) != ERROR_SUCCESS) w->key[0] = 0;
        if (p) CloseHandle(p);
    }
    if (!w->key[0]) { lstrcpynW(w->key, w->exe, MAX_PATH); CharLowerW(w->key); }
    if (!w->key[0]) swprintf(w->key, MAX_PATH, L"pid:%lu", w->pid);
    if (packaged(w->key) || own(w->key)) {
        IShellItem *item = app_item(w->key);
        wchar_t *text = nullptr;
        if (item && SUCCEEDED(IShellItem_GetDisplayName(item, SIGDN_NORMALDISPLAY, &text))) lstrcpynW(w->name, text, 128);
        CoTaskMemFree(text);
        if (item) IShellItem_Release(item);
    }
    if (!w->name[0]) describe(w->exe, w->name, 128);
    for (wchar_t *c = w->name; *c; c++) if (*c == L'|' || *c < 32) *c = L' ';
}

// `field`: 0 title, 1 key, 2 program file, 3 program name.
size_t wb_window_text(int64_t window, int32_t field, uint8_t *out, size_t cap) {
    HWND h = (HWND)(intptr_t)window;
    Window *w = find(h);
    if (field == 0) {
        wchar_t title[512] = L"";
        GetWindowTextW(h, title, 512);
        return narrow(title, out, cap);
    }
    if (!w) return 0;
    name(w);
    return narrow(field == 1 ? w->key : field == 2 ? w->exe : w->name, out, cap);
}

// ---------------------------------------------------------------- icons

HICON item_icon(const wchar_t *path, int size) {
    IShellItem *item = nullptr;
    SHCreateItemFromParsingName(path, nullptr, &IID_IShellItem, (void **)&item);
    IShellItemImageFactory *factory = nullptr;
    HBITMAP color = nullptr;
    HICON icon = nullptr;
    SIZE square = { size, size };
    if (!item) return nullptr;
    if (SUCCEEDED(IShellItem_QueryInterface(item, &IID_IShellItemImageFactory, (void **)&factory))) {
        IShellItemImageFactory_GetImage(factory, square, SIIGBF_ICONONLY, &color);
        IShellItemImageFactory_Release(factory);
    }
    IShellItem_Release(item);
    if (color) {
        HBITMAP mask = CreateBitmap(size, size, 1, 1, nullptr);
        ICONINFO info = { TRUE, 0, 0, mask, color };
        icon = CreateIconIndirect(&info);
        DeleteObject(mask);
        DeleteObject(color);
    }
    return icon;
}

// The picture in `file`, scaled to fill the middle `inner` pixels of a square of `size`. False when it cannot be read.
static bool read_picture(const wchar_t *file, int size, int inner, uint32_t *bits) {
    IWICImagingFactory *codecs = nullptr;
    IWICBitmapDecoder *from = nullptr;
    IWICBitmapFrameDecode *first = nullptr;
    IWICFormatConverter *plain = nullptr;
    IWICBitmapScaler *sized = nullptr;
    UINT w = 0, h = 0;
    HRESULT r = CoCreateInstance(&CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, &IID_IWICImagingFactory, (void **)&codecs);
    if (SUCCEEDED(r)) r = IWICImagingFactory_CreateDecoderFromFilename(codecs, file, nullptr, GENERIC_READ, WICDecodeMetadataCacheOnDemand, &from);
    if (SUCCEEDED(r)) r = IWICBitmapDecoder_GetFrame(from, 0, &first);
    if (SUCCEEDED(r)) r = IWICBitmapFrameDecode_GetSize(first, &w, &h);
    if (SUCCEEDED(r)) r = IWICImagingFactory_CreateFormatConverter(codecs, &plain);
    if (SUCCEEDED(r)) r = IWICFormatConverter_Initialize(plain, (IWICBitmapSource *)first, &GUID_WICPixelFormat32bppBGRA, WICBitmapDitherTypeNone, nullptr, 0, WICBitmapPaletteTypeCustom);
    if (SUCCEEDED(r)) r = IWICImagingFactory_CreateBitmapScaler(codecs, &sized);
    if (SUCCEEDED(r)) {
        UINT longest = max(max(w, h), 1);
        w = max(w * (UINT)inner / longest, 1);
        h = max(h * (UINT)inner / longest, 1);
        r = IWICBitmapScaler_Initialize(sized, (IWICBitmapSource *)plain, w, h, WICBitmapInterpolationModeFant);
    }
    memset(bits, 0, (size_t)(size * size) * 4);
    if (SUCCEEDED(r)) {
        size_t skip = ((size_t)size - h) / 2 * (size_t)size + ((size_t)size - w) / 2;
        r = IWICBitmapScaler_CopyPixels(sized, nullptr, (UINT)size * 4, (UINT)(((size_t)size * (h - 1) + w) * 4), (BYTE *)(bits + skip));
    }
    if (sized) IWICBitmapScaler_Release(sized);
    if (plain) IWICFormatConverter_Release(plain);
    if (first) IWICBitmapFrameDecode_Release(first);
    if (from) IWICBitmapDecoder_Release(from);
    if (codecs) IWICImagingFactory_Release(codecs);
    return SUCCEEDED(r);
}

// The picture that a sender of notifications without an entry in Start registered, as Windows' own ones do.
static HICON sender_icon(const wchar_t *id, int size) {
    wchar_t key[MAX_PATH + 50], file[600] = L"", name[620];
    DWORD bytes = sizeof file;
    swprintf(key, MAX_PATH + 50, L"Software\\Classes\\AppUserModelId\\%ls", id);
    if (RegGetValueW(HKEY_CURRENT_USER, key, L"IconUri", RRF_RT_REG_SZ | RRF_RT_REG_EXPAND_SZ, nullptr, file, &bytes)) {
        bytes = sizeof file;
        if (RegGetValueW(HKEY_LOCAL_MACHINE, key, L"IconUri", RRF_RT_REG_SZ | RRF_RT_REG_EXPAND_SZ, nullptr, file, &bytes)) return nullptr;
    }
    // "@{file?resource}" names a picture in a program's resources; without a file it is one of Windows'.
    swprintf(name, 620, wcsncmp(file, L"ms-resource:", 12) ? L"%ls" : L"@{Windows?%ls}", file);
    if (!wcsncmp(name, L"@{", 2) && FAILED(SHLoadIndirectString(name, file, 600, nullptr))) return nullptr;
    HICON icon = nullptr;
    uint32_t *bits = malloc((size_t)(size * size) * 4);
    if (!bits) ExitProcess(3);
    if (read_picture(file, size, size, bits)) {
        // Many are white and nothing else, made for a plate of Windows' own: without one they cannot be seen on a light panel.
        bool white = true;
        for (int i = 0; i < size * size; i++) if (bits[i] >> 24 > 127 && ((bits[i] & 0xFF) < 230 || (bits[i] >> 8 & 0xFF) < 230 || (bits[i] >> 16 & 0xFF) < 230)) white = false;
        if (white && read_picture(file, size, size * 5 / 8, bits)) {
            for (int i = 0; i < size * size; i++) {
                uint32_t a = bits[i] >> 24, r = 0, g = 0x67, b = 0xC0;
                bits[i] = 0xFF000000 | (r + (255 - r) * a / 255) << 16 | (g + (255 - g) * a / 255) << 8 | (b + (255 - b) * a / 255);
            }
        }
        HBITMAP mask = CreateBitmap(size, size, 1, 1, nullptr), color = CreateBitmap(size, size, 1, 32, bits);
        ICONINFO info = { TRUE, 0, 0, mask, color };
        icon = CreateIconIndirect(&info);
        DeleteObject(mask);
        DeleteObject(color);
    }
    free(bits);
    return icon;
}

// Kept for the life of the bar: one per program and size.
HICON app_icon(const wchar_t *key, const wchar_t *exe, int size) {
    typedef struct App { struct App *next; int size; HICON icon; wchar_t key[MAX_PATH]; } App;
    static App *apps;
    for (App *a = apps; a; a = a->next) if (a->size == size && !wcscmp(a->key, key)) return a->icon;
    App *a = calloc(1, sizeof *a);
    if (!a) ExitProcess(3);
    lstrcpynW(a->key, key, MAX_PATH);
    a->size = size;
    // Without a program file the key is an id from the apps folder.
    if (packaged(key) || own(key) || !exe[0]) {
        wchar_t path[MAX_PATH + 32];
        swprintf(path, MAX_PATH + 32, L"shell:AppsFolder\\%ls", key);
        a->icon = item_icon(path, size);
        if (!a->icon) a->icon = sender_icon(key, size);
    }
    if (!a->icon && exe[0]) PrivateExtractIconsW(exe, 0, size, size, &a->icon, nullptr, 1, 0);
    if (!a->icon) a->icon = CopyIcon(LoadIconW(nullptr, IDI_APPLICATION));
    a->next = apps;
    apps = a;
    return a->icon;
}

static HICON ask(HWND h, WPARAM which) {
    DWORD_PTR icon = 0;
    SendMessageTimeoutW(h, WM_GETICON, which, 0, SMTO_ABORTIFHUNG | SMTO_BLOCK, 50, &icon);
    return (HICON)icon;
}

int64_t wb_window_icon(int64_t window, int32_t size) {
    HWND h = (HWND)(intptr_t)window;
    Window *w = find(h);
    if (!w) return 0;
    int k = !w->icons[0].icon || w->icons[0].size == size ? 0 : 1;
    if (w->icons[k].icon && w->icons[k].size == size && !w->icons[k].stale) return (int64_t)(intptr_t)w->icons[k].icon;
    name(w);
    w->icons[k].stale = false;
    HICON found = nullptr;
    if (packaged(w->key)) found = app_icon(w->key, w->exe, size);
    bool small = size <= 16;
    if (!found && small) found = ask(h, ICON_SMALL2);
    if (!found && small) found = (HICON)GetClassLongPtrW(h, GCLP_HICONSM);
    if (!found) found = ask(h, ICON_BIG);
    if (!found) found = (HICON)GetClassLongPtrW(h, GCLP_HICON);
    if (!found) found = app_icon(w->key, w->exe, size);
    HICON copy = CopyIcon(found); // the owner may destroy its own at any time
    if (copy) {
        if (w->icons[k].icon) DestroyIcon(w->icons[k].icon);
        w->icons[k].icon = copy;
        w->icons[k].size = size;
    }
    return (int64_t)(intptr_t)w->icons[k].icon;
}

int64_t wb_app_icon(const uint8_t *key, size_t key_len, const uint8_t *exe, size_t exe_len, int32_t size) {
    wchar_t k[MAX_PATH], e[MAX_PATH];
    widen(key, key_len, k, MAX_PATH);
    widen(exe, exe_len, e, MAX_PATH);
    return (int64_t)(intptr_t)app_icon(k, e, size);
}

// ---------------------------------------------------------------- actions

int64_t wb_foreground(void) {
    HWND h = GetForegroundWindow();
    HWND owner = h ? GetAncestor(h, GA_ROOTOWNER) : nullptr;
    return (int64_t)(intptr_t)(find(h) && !(find(h)->facts & OWNED) ? h : owner);
}

// `what`: 0 bring to the front, 1 minimize, 2 close.
void wb_act(int64_t window, int32_t what) {
    HWND h = (HWND)(intptr_t)window;
    if (what) { PostMessageW(h, WM_SYSCOMMAND, what == 1 ? SC_MINIMIZE : SC_CLOSE, 0); return; }
    if (IsIconic(h)) ShowWindowAsync(h, SW_RESTORE);
    HWND front = GetLastActivePopup(h);
    if (!SetForegroundWindow(IsWindowVisible(front) ? front : h)) SwitchToThisWindow(h, TRUE);
}

void wb_launch(const uint8_t *key, size_t key_len, const uint8_t *exe, size_t exe_len) {
    wchar_t k[MAX_PATH], e[MAX_PATH], folder[MAX_PATH];
    widen(key, key_len, k, MAX_PATH);
    widen(exe, exe_len, e, MAX_PATH);
    if (packaged(k)) {
        IApplicationActivationManager *m = nullptr;
        if (SUCCEEDED(CoCreateInstance(&CLSID_ApplicationActivationManager, nullptr, CLSCTX_LOCAL_SERVER, &IID_IApplicationActivationManager, (void **)&m))) {
            DWORD pid;
            CoAllowSetForegroundWindow((IUnknown *)m, nullptr);
            IApplicationActivationManager_ActivateApplication(m, k, nullptr, AO_NONE, &pid);
            IApplicationActivationManager_Release(m);
        }
        return;
    }
    if (own(k)) {
        wchar_t self[MAX_PATH], mode[40];
        swprintf(mode, 40, L"--%ls", k + 5);
        CharLowerW(mode);
        GetModuleFileNameW(nullptr, self, MAX_PATH);
        ShellExecuteW(nullptr, nullptr, self, mode, nullptr, SW_SHOWNORMAL);
        return;
    }
    lstrcpynW(folder, e, MAX_PATH);
    wchar_t *slash = wcsrchr(folder, L'\\');
    if (slash) *slash = 0;
    ShellExecuteW(nullptr, nullptr, e, nullptr, slash ? folder : nullptr, SW_SHOWNORMAL);
}
