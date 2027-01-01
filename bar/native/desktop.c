// The desktop: Windows' own icon view, see-through, over a picture that is drawn once at the size of the screens.
#define INITGUID
#include "host.h"
#include <shlobj.h>
#include <shobjidl.h>
#include <shlwapi.h>
#include <commctrl.h>
#include <exdisp.h>
#include <propsys.h>
#include <propkey.h>
#include <wincodec.h>
#include <shellscalingapi.h>

DEFINE_GUID(TOP_BROWSER, 0x4C96BE40, 0x915C, 0x11CF, 0x99, 0xD3, 0x00, 0xAA, 0x00, 0x4A, 0xE8, 0x37); // SID_STopLevelBrowser

#ifndef DESKTOP_CLASS
#define DESKTOP_CLASS L"HallDesktop"
#endif

enum { SETTLE = 1, SETTLE_MS = 500, REPAINT = 2, KEPT_FLAGS = FWF_AUTOARRANGE | FWF_SNAPTOGRID };

typedef struct { int32_t width, height, style, tile; } PictureInfo;
typedef struct { HMONITOR monitor; RECT area, work; int scale; wchar_t picture[MAX_PATH]; } Screen;

static HWND top, view_window;
static bool real; // false: a preview in a window while Explorer's desktop is there
static Screen screens[MAX_BARS];
static int count, width, height;
static IShellView *view;
static IFolderView2 *icons;
static PITEMID_CHILD *items;
static int item_count;
static HDC paper;
static HBITMAP sheet;
static uint32_t *pixels;
static IWICImagingFactory *codecs;
static IWICBitmapSource *picture;

// ---------------------------------------------------------------- what the view asks of its frame

static HRESULT STDMETHODCALLTYPE frame_ask(IShellBrowser *, REFIID, void **);
static HRESULT STDMETHODCALLTYPE dialog_ask(ICommDlgBrowser *, REFIID, void **);
static ULONG STDMETHODCALLTYPE frame_ref(IShellBrowser *) { return 2; }
static ULONG STDMETHODCALLTYPE dialog_ref(ICommDlgBrowser *) { return 2; }
static HRESULT STDMETHODCALLTYPE frame_window(IShellBrowser *, HWND *out) { *out = top; return S_OK; }
static HRESULT STDMETHODCALLTYPE frame_help(IShellBrowser *, BOOL) { return E_NOTIMPL; }
static HRESULT STDMETHODCALLTYPE frame_menus(IShellBrowser *, HMENU, LPOLEMENUGROUPWIDTHS) { return E_NOTIMPL; }
static HRESULT STDMETHODCALLTYPE frame_menu(IShellBrowser *, HMENU, HOLEMENU, HWND) { return E_NOTIMPL; }
static HRESULT STDMETHODCALLTYPE frame_no_menus(IShellBrowser *, HMENU) { return E_NOTIMPL; }
static HRESULT STDMETHODCALLTYPE frame_status(IShellBrowser *, LPCOLESTR) { return S_OK; }
static HRESULT STDMETHODCALLTYPE frame_modeless(IShellBrowser *, BOOL) { return S_OK; }
static HRESULT STDMETHODCALLTYPE frame_keys(IShellBrowser *, MSG *, WORD) { return S_FALSE; }
static HRESULT STDMETHODCALLTYPE frame_stream(IShellBrowser *, DWORD, IStream **out) { *out = nullptr; return E_NOTIMPL; }
static HRESULT STDMETHODCALLTYPE frame_control(IShellBrowser *, UINT, HWND *out) { *out = nullptr; return E_FAIL; }
static HRESULT STDMETHODCALLTYPE frame_send(IShellBrowser *, UINT, UINT, WPARAM, LPARAM, LRESULT *) { return E_NOTIMPL; }
static HRESULT STDMETHODCALLTYPE frame_view(IShellBrowser *, IShellView **out) { *out = view; if (view) IShellView_AddRef(view); return view ? S_OK : E_FAIL; }
static HRESULT STDMETHODCALLTYPE frame_active(IShellBrowser *, IShellView *) { return S_OK; }
static HRESULT STDMETHODCALLTYPE frame_tools(IShellBrowser *, LPTBBUTTONSB, UINT, UINT) { return E_NOTIMPL; }

// A folder opens in a window of its own, in the program that opens folders on this PC.
static HRESULT STDMETHODCALLTYPE frame_browse(IShellBrowser *, PCUIDLIST_RELATIVE to, UINT flags) {
    if (flags & (SBSP_RELATIVE | SBSP_PARENT | SBSP_NAVIGATEBACK | SBSP_NAVIGATEFORWARD)) return E_NOTIMPL;
    SHELLEXECUTEINFOW go = { .cbSize = sizeof go, .fMask = SEE_MASK_IDLIST | SEE_MASK_FLAG_NO_UI, .hwnd = top, .lpIDList = (void *)to, .nShow = SW_SHOWNORMAL };
    return ShellExecuteExW(&go) ? S_OK : E_FAIL;
}

static IShellBrowserVtbl frame_calls = { frame_ask, frame_ref, frame_ref, frame_window, frame_help, frame_menus, frame_menu, frame_no_menus, frame_status, frame_modeless, frame_keys,
    frame_browse, frame_stream, frame_control, frame_send, frame_view, frame_active, frame_tools };

static void settle_soon(void) { SetTimer(top, SETTLE, SETTLE_MS, nullptr); }

static HRESULT STDMETHODCALLTYPE dialog_open(ICommDlgBrowser *, IShellView *) { return S_FALSE; }
static HRESULT STDMETHODCALLTYPE dialog_changed(ICommDlgBrowser *, IShellView *, ULONG) { settle_soon(); return S_OK; }

// This PC, Network and the like are shown when the user has asked for them in Windows' settings, the Recycle Bin unless it was switched off.
static bool wanted(const wchar_t *name) {
    DWORD hidden, size = sizeof hidden;
    if (wcsncmp(name, L"::{", 3)) return true;
    if (RegGetValueW(HKEY_CURRENT_USER, L"Software\\Microsoft\\Windows\\CurrentVersion\\Explorer\\HideDesktopIcons\\NewStartPanel", name + 2, RRF_RT_REG_DWORD, nullptr, &hidden, &size)
        == ERROR_SUCCESS) return !hidden;
    return !_wcsicmp(name, L"::{645FF040-5081-101B-9F08-00AA002F954E}");
}

static HRESULT STDMETHODCALLTYPE dialog_include(ICommDlgBrowser *, IShellView *, PCUITEMID_CHILD item) {
    IShellFolder *desk = nullptr;
    STRRET packed;
    wchar_t name[MAX_PATH] = L"";
    settle_soon();
    if (FAILED(SHGetDesktopFolder(&desk))) return S_OK;
    if (SUCCEEDED(IShellFolder_GetDisplayNameOf(desk, item, SHGDN_INFOLDER | SHGDN_FORPARSING, &packed))) StrRetToBufW(&packed, item, name, MAX_PATH);
    IShellFolder_Release(desk);
    return wanted(name) ? S_OK : S_FALSE;
}

static ICommDlgBrowserVtbl dialog_calls = { dialog_ask, dialog_ref, dialog_ref, dialog_open, dialog_changed, dialog_include };
static IShellBrowser frame = { &frame_calls };
static ICommDlgBrowser dialog = { &dialog_calls };

static HRESULT ask(REFIID kind, void **out) {
    *out = nullptr;
    if (IsEqualIID(kind, &IID_IUnknown) || IsEqualIID(kind, &IID_IOleWindow) || IsEqualIID(kind, &IID_IShellBrowser)) *out = &frame;
    else if (IsEqualIID(kind, &IID_ICommDlgBrowser)) *out = &dialog;
    return *out ? S_OK : E_NOINTERFACE;
}
static HRESULT STDMETHODCALLTYPE frame_ask(IShellBrowser *, REFIID kind, void **out) { return ask(kind, out); }
static HRESULT STDMETHODCALLTYPE dialog_ask(ICommDlgBrowser *, REFIID kind, void **out) { return ask(kind, out); }

// ---------------------------------------------------------------- the picture

// Windows keeps the picture of one screen in a value of 800 bytes: 24 bytes of facts, the path, then the screen's name.
static void chosen(Screen *s) {
    const wchar_t *key = L"Control Panel\\Desktop";
    struct { BYTE facts[24]; wchar_t path[MAX_PATH], screen[128]; } kept;
    MONITORINFOEXW info = { .cbSize = sizeof info };
    DISPLAY_DEVICEW device = { .cb = sizeof device };
    DWORD size = sizeof s->picture, many = 0;
    s->picture[0] = 0;
    RegGetValueW(HKEY_CURRENT_USER, key, L"WallPaper", RRF_RT_REG_SZ, nullptr, s->picture, &size);
    size = sizeof many;
    RegGetValueW(HKEY_CURRENT_USER, key, L"TranscodedImageCount", RRF_RT_REG_DWORD, nullptr, &many, &size);
    if (!GetMonitorInfoW(s->monitor, (MONITORINFO *)&info) || !EnumDisplayDevicesW(info.szDevice, 0, &device, EDD_GET_DEVICE_INTERFACE_NAME)) return;
    for (DWORD i = 0; i < min(many, 64u); i++) {
        wchar_t name[40];
        swprintf(name, 40, L"TranscodedImageCache_%03lu", i);
        size = sizeof kept;
        if (RegGetValueW(HKEY_CURRENT_USER, key, name, RRF_RT_REG_BINARY, nullptr, &kept, &size) != ERROR_SUCCESS || size != sizeof kept) continue;
        kept.path[MAX_PATH - 1] = kept.screen[127] = 0;
        if (kept.path[0] && !_wcsicmp(kept.screen, device.DeviceID)) { wcscpy(s->picture, kept.path); return; }
    }
}

static int setting(const wchar_t *name) {
    wchar_t text[16] = L"";
    DWORD size = sizeof text;
    RegGetValueW(HKEY_CURRENT_USER, L"Control Panel\\Desktop", name, RRF_RT_REG_SZ, nullptr, text, &size);
    return _wtoi(text);
}

// A photo says in which direction the camera was held.
static WICBitmapTransformOptions turned(IWICBitmapFrameDecode *from) {
    IWICMetadataQueryReader *facts = nullptr;
    PROPVARIANT v = { };
    int way = 1;
    if (SUCCEEDED(IWICBitmapFrameDecode_GetMetadataQueryReader(from, &facts))) {
        if (SUCCEEDED(IWICMetadataQueryReader_GetMetadataByName(facts, L"System.Photo.Orientation", &v)) && v.vt == VT_UI2) way = v.uiVal;
        PropVariantClear(&v);
        IWICMetadataQueryReader_Release(facts);
    }
    return way == 3 ? WICBitmapTransformRotate180 : way == 6 ? WICBitmapTransformRotate90 : way == 8 ? WICBitmapTransformRotate270 : WICBitmapTransformRotate0;
}

static void close_picture(void) {
    if (picture) IWICBitmapSource_Release(picture);
    picture = nullptr;
}

// Opens the picture of a screen; its pixels are read when it is drawn.
void wb_desktop_picture(int32_t i, PictureInfo *out) {
    IWICBitmapDecoder *file = nullptr;
    IWICBitmapFrameDecode *first = nullptr;
    IWICBitmapFlipRotator *turn = nullptr;
    IWICBitmap *whole = nullptr;
    UINT w = 0, h = 0;
    close_picture();
    *out = (PictureInfo){ .style = setting(L"WallpaperStyle"), .tile = setting(L"TileWallpaper") };
    chosen(&screens[i]);
    if (!screens[i].picture[0]) return;
    if (!codecs && FAILED(CoCreateInstance(&CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, &IID_IWICImagingFactory, (void **)&codecs))) return;
    HRESULT r = IWICImagingFactory_CreateDecoderFromFilename(codecs, screens[i].picture, nullptr, GENERIC_READ, WICDecodeMetadataCacheOnDemand, &file);
    if (SUCCEEDED(r)) r = IWICBitmapDecoder_GetFrame(file, 0, &first);
    if (SUCCEEDED(r)) {
        picture = (IWICBitmapSource *)first;
        IWICBitmapSource_AddRef(picture);
        WICBitmapTransformOptions way = turned(first);
        // Turning reads the picture in the wrong order, so it is taken into memory first.
        if (way != WICBitmapTransformRotate0 && SUCCEEDED(IWICImagingFactory_CreateBitmapFromSource(codecs, picture, WICBitmapCacheOnLoad, &whole))
            && SUCCEEDED(IWICImagingFactory_CreateBitmapFlipRotator(codecs, &turn)) && SUCCEEDED(IWICBitmapFlipRotator_Initialize(turn, (IWICBitmapSource *)whole, way))) {
            close_picture();
            picture = (IWICBitmapSource *)turn;
            turn = nullptr;
        }
        IWICBitmapSource_GetSize(picture, &w, &h);
    }
    if (turn) IWICBitmapFlipRotator_Release(turn);
    if (whole) IWICBitmap_Release(whole);
    if (first) IWICBitmapFrameDecode_Release(first);
    if (file) IWICBitmapDecoder_Release(file);
    out->width = (int32_t)w;
    out->height = (int32_t)h;
}

// Copies the part of `from` that lies on the screen, with the picture's corner at x, y.
static void lay(IWICBitmapSource *from, const RECT *on, int x, int y, int w, int h) {
    RECT all = { on->left + x, on->top + y, on->left + x + w, on->top + y + h }, seen;
    if (!IntersectRect(&seen, &all, on)) return;
    WICRect part = { seen.left - all.left, seen.top - all.top, seen.right - seen.left, seen.bottom - seen.top };
    UINT line = (UINT)width * 4;
    IWICBitmapSource_CopyPixels(from, &part, line, line * (UINT)(part.Height - 1) + (UINT)part.Width * 4, (BYTE *)(pixels + (size_t)seen.top * (size_t)width + seen.left));
}

void wb_desktop_draw(int32_t i, int32_t x, int32_t y, int32_t w, int32_t h, bool tile) {
    IWICBitmapScaler *sized = nullptr;
    IWICFormatConverter *plain = nullptr;
    IWICBitmap *one = nullptr;
    const RECT *on = &screens[i].area;
    if (!picture || !pixels) return;
    HRESULT r = IWICImagingFactory_CreateBitmapScaler(codecs, &sized);
    if (SUCCEEDED(r)) r = IWICBitmapScaler_Initialize(sized, picture, (UINT)w, (UINT)h, WICBitmapInterpolationModeFant);
    if (SUCCEEDED(r)) r = IWICImagingFactory_CreateFormatConverter(codecs, &plain);
    if (SUCCEEDED(r)) r = IWICFormatConverter_Initialize(plain, (IWICBitmapSource *)sized, &GUID_WICPixelFormat32bppBGR, WICBitmapDitherTypeNone, nullptr, 0, WICBitmapPaletteTypeCustom);
    if (SUCCEEDED(r) && !tile) lay((IWICBitmapSource *)plain, on, x, y, w, h);
    if (SUCCEEDED(r) && tile && SUCCEEDED(IWICImagingFactory_CreateBitmapFromSource(codecs, (IWICBitmapSource *)plain, WICBitmapCacheOnLoad, &one)))
        for (int b = 0; b < on->bottom - on->top; b += h) for (int a = 0; a < on->right - on->left; a += w) lay((IWICBitmapSource *)one, on, a, b, w, h);
    if (one) IWICBitmap_Release(one);
    if (plain) IWICFormatConverter_Release(plain);
    if (sized) IWICBitmapScaler_Release(sized);
}

// An empty sheet in the background color. Its pixels live in a temporary file's memory: Windows can take that back while nothing is drawn.
void wb_desktop_clear(void) {
    static int w, h;
    if (w != width || h != height || !paper) {
        wchar_t folder[MAX_PATH], path[MAX_PATH];
        HANDLE file = INVALID_HANDLE_VALUE, memory = nullptr;
        if (paper) DeleteDC(paper);
        if (sheet) DeleteObject(sheet);
        paper = nullptr, sheet = nullptr, pixels = nullptr;
        if (GetTempPathW(MAX_PATH, folder) && GetTempFileNameW(folder, L"hal", 0, path))
            file = CreateFileW(path, GENERIC_READ | GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_TEMPORARY | FILE_FLAG_DELETE_ON_CLOSE, nullptr);
        if (file != INVALID_HANDLE_VALUE) memory = CreateFileMappingW(file, nullptr, PAGE_READWRITE, 0, (DWORD)width * (DWORD)height * 4, nullptr);
        BITMAPINFO shape = { { sizeof(BITMAPINFOHEADER), width, -height, 1, 32 } };
        sheet = CreateDIBSection(nullptr, &shape, DIB_RGB_COLORS, (void **)&pixels, memory, 0);
        // The sheet keeps the memory, and the memory the file, until it is deleted itself.
        if (memory) CloseHandle(memory);
        if (file != INVALID_HANDLE_VALUE) CloseHandle(file);
        if (!sheet) return;
        paper = CreateCompatibleDC(nullptr);
        SelectObject(paper, sheet);
        w = width, h = height;
    }
    COLORREF c = GetSysColor(COLOR_BACKGROUND);
    uint32_t color = (uint32_t)GetRValue(c) << 16 | (uint32_t)GetGValue(c) << 8 | GetBValue(c);
    for (size_t i = 0; i < (size_t)width * (size_t)height; i++) pixels[i] = color;
}

static void rest(void) { SetProcessWorkingSetSize(GetCurrentProcess(), (SIZE_T)-1, (SIZE_T)-1); }

void wb_desktop_painted(void) {
    close_picture();
    if (codecs) IWICImagingFactory_Release(codecs); // it keeps what it has decoded
    codecs = nullptr;
    RedrawWindow(top, nullptr, nullptr, RDW_INVALIDATE | RDW_ERASE | RDW_ALLCHILDREN);
    settle_soon();
}

// ---------------------------------------------------------------- the screens

static BOOL CALLBACK add_screen(HMONITOR m, HDC, RECT *, LPARAM) {
    MONITORINFO info = { .cbSize = sizeof info };
    UINT dpi = 96, same;
    if (count == MAX_BARS || !GetMonitorInfoW(m, &info)) return TRUE;
    int at = count++;
    // The main screen comes first.
    if (info.dwFlags & MONITORINFOF_PRIMARY) { screens[at] = screens[0]; at = 0; }
    GetDpiForMonitor(m, MDT_EFFECTIVE_DPI, &dpi, &same);
    screens[at] = (Screen){ .monitor = m, .area = info.rcMonitor, .work = info.rcWork, .scale = (int)dpi * 100 / 96 };
    return TRUE;
}

// The room for each icon. Explorer gives an icon of 48 points 77 by 98 when Windows' spacing is the usual 75; the view alone packs them closer.
static void space_icons(void) {
    HWND list = FindWindowExW(view_window, nullptr, WC_LISTVIEWW, nullptr);
    FOLDERVIEWMODE mode;
    UINT dpi = GetDpiForWindow(top);
    int size = 0;
    if (!list || FAILED(IFolderView2_GetViewModeAndIconSize(icons, &mode, &size))) return;
    int across = GetSystemMetricsForDpi(SM_CXICONSPACING, dpi), down = GetSystemMetricsForDpi(SM_CYICONSPACING, dpi);
    LPARAM want = MAKELPARAM(max(across, across + MulDiv(size - 46, (int)dpi, 96)), down + MulDiv(size - 25, (int)dpi, 96));
    if (SendMessageW(list, LVM_GETITEMSPACING, 0, 0) != want) SendMessageW(list, LVM_SETICONSPACING, 0, want);
}

// Finds the screens and measures them from the window's corner.
static void look_at_screens(void) {
    RECT all = { };
    count = 0;
    EnumDisplayMonitors(nullptr, nullptr, add_screen, 0);
    if (!real) {
        GetClientRect(top, &all);
        count = 1;
        screens[0].area = screens[0].work = all;
    } else {
        for (int i = 0; i < count; i++) UnionRect(&all, &all, &screens[i].area);
        SetWindowPos(top, HWND_BOTTOM, all.left, all.top, all.right - all.left, all.bottom - all.top, SWP_NOACTIVATE);
        for (int i = 0; i < count; i++) {
            OffsetRect(&screens[i].area, -all.left, -all.top);
            OffsetRect(&screens[i].work, -all.left, -all.top);
        }
    }
    width = all.right - all.left;
    height = all.bottom - all.top;
    if (!view_window) return;
    space_icons();
    MoveWindow(view_window, 0, 0, width, height, TRUE);
    HWND list = FindWindowExW(view_window, nullptr, WC_LISTVIEWW, nullptr);
    RECT free[MAX_BARS];
    for (int i = 0; i < count; i++) free[i] = screens[i].work;
    if (list) SendMessageW(list, LVM_SETWORKAREAS, (WPARAM)count, (LPARAM)free);
}

int32_t wb_desktop_screens(void) { return count; }

void wb_desktop_screen(int32_t i, bool free, BarInfo *out) {
    const RECT *r = free ? &screens[i].work : &screens[i].area;
    *out = (BarInfo){ r->left, r->top, r->right - r->left, r->bottom - r->top, screens[i].scale };
}

// ---------------------------------------------------------------- the icons

// The desktop's view in Explorer, as long as Explorer shows one.
static IFolderView2 *theirs(void) {
    IShellWindows *all = nullptr;
    IDispatch *desk = nullptr;
    IServiceProvider *services = nullptr;
    IShellBrowser *browser = nullptr;
    IShellView *shown = nullptr;
    IFolderView2 *out = nullptr;
    VARIANT where = { .vt = VT_I4, .lVal = CSIDL_DESKTOP }, none = { };
    LONG h = 0;
    if (FAILED(CoCreateInstance(&CLSID_ShellWindows, nullptr, CLSCTX_ALL, &IID_IShellWindows, (void **)&all))) return nullptr;
    if (IShellWindows_FindWindowSW(all, &where, &none, SWC_DESKTOP, &h, SWFO_NEEDDISPATCH, &desk) == S_OK && desk
        && SUCCEEDED(IDispatch_QueryInterface(desk, &IID_IServiceProvider, (void **)&services))
        && SUCCEEDED(IServiceProvider_QueryService(services, &TOP_BROWSER, &IID_IShellBrowser, (void **)&browser))
        && SUCCEEDED(IShellBrowser_QueryActiveShellView(browser, &shown))) IShellView_QueryInterface(shown, &IID_IFolderView2, (void **)&out);
    if (shown) IShellView_Release(shown);
    if (browser) IShellBrowser_Release(browser);
    if (services) IServiceProvider_Release(services);
    if (desk) IDispatch_Release(desk);
    IShellWindows_Release(all);
    return out;
}

// "view=size|flags|sort", then "x|y|name" for each icon; of Explorer's desktop when `windows`.
size_t wb_desktop_icons(bool windows, uint8_t *out, size_t cap) {
    IFolderView2 *from = windows ? theirs() : icons;
    IShellFolder *desk = nullptr;
    FOLDERVIEWMODE mode;
    SORTCOLUMN sort = { };
    DWORD flags = 0;
    int size = 0, n = 0;
    wchar_t line[MAX_PATH + 100], key[PKEYSTR_MAX] = L"";
    size_t used = 0;
    if (!from || FAILED(SHGetDesktopFolder(&desk))) return 0;
    IFolderView2_GetViewModeAndIconSize(from, &mode, &size);
    IFolderView2_GetCurrentFolderFlags(from, &flags);
    if (SUCCEEDED(IFolderView2_GetSortColumns(from, &sort, 1))) PSStringFromPropertyKey(&sort.propkey, key, PKEYSTR_MAX);
    swprintf(line, MAX_PATH + 100, L"view=%d|%lu|%ls%ls\n", size, flags & KEPT_FLAGS, sort.direction < 0 ? L"-" : L"+", key);
    used = narrow(line, out, cap);
    IFolderView2_ItemCount(from, SVGIO_ALLVIEW, &n);
    if (!windows) {
        for (int i = 0; i < item_count; i++) ILFree(items[i]);
        free(items);
        items = calloc((size_t)n + 1, sizeof *items);
        item_count = items ? n : 0;
        n = item_count;
    }
    for (int i = 0; i < n; i++) {
        PITEMID_CHILD id = nullptr;
        POINT p;
        STRRET packed;
        wchar_t name[MAX_PATH] = L"";
        if (FAILED(IFolderView2_Item(from, i, &id))) continue;
        if (SUCCEEDED(IFolderView2_GetItemPosition(from, id, &p)) && SUCCEEDED(IShellFolder_GetDisplayNameOf(desk, id, SHGDN_INFOLDER | SHGDN_FORPARSING, &packed))
            && SUCCEEDED(StrRetToBufW(&packed, id, name, MAX_PATH)) && used + 4 * MAX_PATH < cap) {
            swprintf(line, MAX_PATH + 100, L"%ld|%ld|%ls\n", p.x, p.y, name);
            used += narrow(line, out + used, cap - used);
        }
        if (windows) ILFree(id);
        else items[i] = id;
    }
    IShellFolder_Release(desk);
    if (windows) IFolderView2_Release(from);
    return used;
}

void wb_desktop_move(int32_t i, int32_t x, int32_t y) {
    POINT to = { x, y };
    if (i < item_count && items[i]) IFolderView2_SelectAndPositionItems(icons, 1, (PCUITEMID_CHILD *)&items[i], &to, SVSI_POSITIONITEM);
}

void wb_desktop_cell(int32_t *w, int32_t *h) {
    POINT p = { };
    if (icons) IFolderView2_GetSpacing(icons, &p);
    *w = p.x;
    *h = p.y;
}

// ---------------------------------------------------------------- the window

static bool before(MSG *m) {
    if (view && m->message >= WM_KEYFIRST && m->message <= WM_KEYLAST && IShellView_TranslateAccelerator(view, m) == S_OK) return true;
    if (m->message == WM_LBUTTONUP || m->message == WM_KEYUP || m->message == WM_MOUSEWHEEL || m->message == WM_RBUTTONUP) settle_soon();
    return false;
}

// A command of the view's menu may have changed the size or the order. It works after the menu is gone.
static LRESULT CALLBACK view_proc(HWND h, UINT m, WPARAM wp, LPARAM lp, UINT_PTR, DWORD_PTR) {
    if (m == WM_EXITMENULOOP || m == WM_COMMAND) settle_soon();
    return DefSubclassProc(h, m, wp, lp);
}

static LRESULT CALLBACK proc(HWND h, UINT m, WPARAM wp, LPARAM lp) {
    switch (m) {
    case WM_ERASEBKGND:
    case WM_PRINTCLIENT:
        if (paper) BitBlt((HDC)wp, 0, 0, width, height, paper, 0, 0, SRCCOPY);
        return 1;
    case WM_PAINT: {
        PAINTSTRUCT p;
        BeginPaint(h, &p);
        EndPaint(h, &p);
        return 0;
    }
    case WM_WINDOWPOSCHANGING:
        if (real) ((WINDOWPOS *)lp)->hwndInsertAfter = HWND_BOTTOM;
        break;
    case WM_SETFOCUS:
        if (view_window) SetFocus(view_window);
        return 0;
    case WM_TIMER:
        KillTimer(h, wp);
        if (wp == SETTLE) { space_icons(); emit(EV_PLACE, PANEL, 0, 0, 0); rest(); }
        else if (wp == REPAINT) emit(EV_CONFIG, PANEL, 0, 0, 0);
        return 0;
    case WM_SIZE:
        if (real || !view) break;
        [[fallthrough]];
    case WM_DISPLAYCHANGE:
        look_at_screens();
        emit(EV_SCREEN, PANEL, 0, 0, 0);
        return 0;
    case WM_SYSCOLORCHANGE:
        SetTimer(h, REPAINT, 200, nullptr);
        break;
    case WM_SETTINGCHANGE:
        if (wp == SPI_SETDESKWALLPAPER) SetTimer(h, REPAINT, 200, nullptr);
        if (wp == SPI_SETWORKAREA && real) { look_at_screens(); emit(EV_SCREEN, PANEL, 0, 0, 0); }
        if (view_window) SendMessageW(view_window, m, wp, lp); // it shows or hides the icons, file endings and the like
        return 0;
    case WM_SYSCOMMAND:
        if (real && (wp & 0xFFF0) == SC_CLOSE) return 0; // Alt+F4
        break;
    case WM_CLOSE:
        emit(EV_QUIT, PANEL, 0, 0, 0);
        return 0;
    }
    return DefWindowProcW(h, m, wp, lp);
}

// Windows' stand-in for Explorer has a desktop window too, but shows nothing in it.
static bool others_desktop(void) {
    wchar_t path[MAX_PATH] = L"";
    DWORD pid = 0;
    GetWindowThreadProcessId(GetShellWindow(), &pid);
    if (pid) process_path(pid, path, MAX_PATH);
    return pid && !StrStrIW(path, L"\\ShellAppRuntime.exe");
}

// 1: this is the desktop. 0: a preview, since another program shows the desktop. -1: this program does already.
int32_t wb_desktop_start(void) {
    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    OleInitialize(nullptr);
    dark_menus();
    WNDCLASSW c = { .lpfnWndProc = proc, .hInstance = GetModuleHandleW(nullptr), .lpszClassName = DESKTOP_CLASS, .hCursor = LoadCursorW(nullptr, IDC_ARROW) };
    real = !others_desktop();
    if (!real && FindWindowW(DESKTOP_CLASS, nullptr)) return -1;
    RegisterClassW(&c);
    top = CreateWindowExW(real ? WS_EX_TOOLWINDOW : 0, DESKTOP_CLASS, real ? L"" : L"Hall: the desktop, as a preview", (real ? WS_POPUP : WS_OVERLAPPEDWINDOW) | WS_CLIPCHILDREN,
        real ? 0 : CW_USEDEFAULT, 0, real ? 1 : 1200, real ? 1 : 800, nullptr, nullptr, c.hInstance, nullptr);
    BOOL (WINAPI *shell)(HWND) = (void *)GetProcAddress(GetModuleHandleW(L"user32"), "SetShellWindow");
    if (real && shell) shell(top);
    look_at_screens();
    pump_on_fiber(before);
    return real;
}

void wb_desktop_open(int32_t size, int32_t flags, const uint8_t *sort, size_t sort_len) {
    IShellFolder *desk = nullptr;
    DWORD hidden = 0, hidden_size = sizeof hidden;
    RegGetValueW(HKEY_CURRENT_USER, L"Software\\Microsoft\\Windows\\CurrentVersion\\Explorer\\Advanced", L"HideIcons", RRF_RT_REG_DWORD, nullptr, &hidden, &hidden_size);
    FOLDERSETTINGS look = { FVM_ICON, (hidden ? FWF_NOICONS : 0) | FWF_DESKTOP | FWF_TRANSPARENT | FWF_NOCLIENTEDGE | FWF_NOSCROLL | (flags & KEPT_FLAGS) };
    RECT all = { 0, 0, width, height };
    wchar_t key[PKEYSTR_MAX + 1];
    SORTCOLUMN by = { }, now = { };
    ShowWindow(top, SW_SHOWNOACTIVATE);
    if (FAILED(SHGetDesktopFolder(&desk))) ExitProcess(3);
    HRESULT r = IShellFolder_CreateViewObject(desk, top, &IID_IShellView, (void **)&view);
    IShellFolder_Release(desk);
    if (SUCCEEDED(r)) r = IShellView_CreateViewWindow(view, nullptr, &look, &frame, &all, &view_window);
    if (SUCCEEDED(r)) r = IShellView_QueryInterface(view, &IID_IFolderView2, (void **)&icons);
    if (FAILED(r)) ExitProcess(3);
    SetWindowSubclass(view_window, view_proc, 1, 0);
    if (size > 0) IFolderView2_SetViewModeAndIconSize(icons, FVM_ICON, size);
    widen(sort, sort_len, key, PKEYSTR_MAX + 1);
    if (key[0] && SUCCEEDED(PSPropertyKeyFromString(key + 1, &by.propkey))) {
        by.direction = key[0] == L'-' ? SORT_DESCENDING : SORT_ASCENDING;
        if (SUCCEEDED(IFolderView2_GetSortColumns(icons, &now, 1)) && memcmp(&now, &by, sizeof by)) IFolderView2_SetSortColumns(icons, &by, 1);
    }
    IShellView_UIActivate(view, SVUIA_ACTIVATE_NOFOCUS);
    look_at_screens(); // now that there is a list to tell
}

void wb_desktop_stop(void) {
    if (icons) IFolderView2_Release(icons);
    if (view) { IShellView_UIActivate(view, SVUIA_DEACTIVATE); IShellView_DestroyViewWindow(view); IShellView_Release(view); }
    DestroyWindow(top);
    OleUninitialize();
}
