// A picture of the screen: the whole, or the part the user draws a frame around. It goes to the clipboard and to Pictures\Screenshots.
#include "host.h"
#include <shlobj.h>
#include <wincodec.h>

typedef struct { int w, h; uint32_t *px; } Shot; // BGRA, the top row first

static Shot all, dim;
static POINT corner, from, to; // `corner`: of all screens together
static bool drawing, taken;

static Shot room_for(int w, int h) {
    Shot s = { w, h, malloc((size_t)w * (size_t)h * 4) };
    if (!s.px) ExitProcess(3);
    return s;
}

static BITMAPINFO info_of(Shot s, bool up) { return (BITMAPINFO){ .bmiHeader = { sizeof(BITMAPINFOHEADER), s.w, up ? s.h : -s.h, 1, 32, BI_RGB } }; }

static Shot screen(void) {
    Shot s = room_for(GetSystemMetrics(SM_CXVIRTUALSCREEN), GetSystemMetrics(SM_CYVIRTUALSCREEN));
    BITMAPINFO info = info_of(s, false);
    HDC from_dc = GetDC(nullptr), dc = CreateCompatibleDC(from_dc);
    void *bits = nullptr;
    HBITMAP b = CreateDIBSection(nullptr, &info, DIB_RGB_COLORS, &bits, nullptr, 0);
    if (!b) ExitProcess(3);
    HGDIOBJ old = SelectObject(dc, b);
    BitBlt(dc, 0, 0, s.w, s.h, from_dc, corner.x, corner.y, SRCCOPY | CAPTUREBLT);
    GdiFlush();
    for (size_t i = 0, n = (size_t)s.w * (size_t)s.h; i < n; i++) s.px[i] = ((uint32_t *)bits)[i] | 0xFF000000;
    SelectObject(dc, old);
    DeleteObject(b);
    DeleteDC(dc);
    ReleaseDC(nullptr, from_dc);
    return s;
}

static Shot darker(Shot s) {
    Shot d = room_for(s.w, s.h);
    for (size_t i = 0, n = (size_t)s.w * (size_t)s.h; i < n; i++) d.px[i] = (s.px[i] >> 1 & 0x7F7F7F) | 0xFF000000;
    return d;
}

// The frame between two points, in the order Windows wants, inside a picture of this size.
static RECT between(POINT a, POINT b, int w, int h) {
    return (RECT){ max(0, min(a.x, b.x)), max(0, min(a.y, b.y)), min(w, max(a.x, b.x)), min(h, max(a.y, b.y)) };
}

static Shot part(Shot s, RECT r) {
    Shot p = room_for(r.right - r.left, r.bottom - r.top);
    for (int y = 0; y < p.h; y++) memcpy(p.px + (size_t)y * (size_t)p.w, s.px + (size_t)(r.top + y) * (size_t)s.w + r.left, (size_t)p.w * 4);
    return p;
}

// What the clipboard takes: the lowest row first, since some programs read no other order.
static HGLOBAL as_dib(Shot s) {
    size_t row = (size_t)s.w * 4;
    HGLOBAL memory = GlobalAlloc(GMEM_MOVEABLE, sizeof(BITMAPINFOHEADER) + row * (size_t)s.h);
    if (!memory) return nullptr;
    uint8_t *to = GlobalLock(memory);
    BITMAPINFO info = info_of(s, true);
    memcpy(to, &info.bmiHeader, sizeof(BITMAPINFOHEADER));
    for (int y = 0; y < s.h; y++) memcpy(to + sizeof(BITMAPINFOHEADER) + row * (size_t)y, s.px + (size_t)(s.h - 1 - y) * (size_t)s.w, row);
    GlobalUnlock(memory);
    return memory;
}

static bool save_png(Shot s, const wchar_t *path) {
    IWICImagingFactory *codecs = nullptr;
    IWICStream *file = nullptr;
    IWICBitmapEncoder *png = nullptr;
    IWICBitmapFrameEncode *frame = nullptr;
    WICPixelFormatGUID format = GUID_WICPixelFormat32bppBGRA;
    UINT row = (UINT)s.w * 4;
    HRESULT r = CoCreateInstance(&CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, &IID_IWICImagingFactory, (void **)&codecs);
    if (SUCCEEDED(r)) r = IWICImagingFactory_CreateStream(codecs, &file);
    if (SUCCEEDED(r)) r = IWICStream_InitializeFromFilename(file, path, GENERIC_WRITE);
    if (SUCCEEDED(r)) r = IWICImagingFactory_CreateEncoder(codecs, &GUID_ContainerFormatPng, nullptr, &png);
    if (SUCCEEDED(r)) r = IWICBitmapEncoder_Initialize(png, (IStream *)file, WICBitmapEncoderNoCache);
    if (SUCCEEDED(r)) r = IWICBitmapEncoder_CreateNewFrame(png, &frame, nullptr);
    if (SUCCEEDED(r)) r = IWICBitmapFrameEncode_Initialize(frame, nullptr);
    if (SUCCEEDED(r)) r = IWICBitmapFrameEncode_SetSize(frame, (UINT)s.w, (UINT)s.h);
    if (SUCCEEDED(r)) r = IWICBitmapFrameEncode_SetPixelFormat(frame, &format);
    if (SUCCEEDED(r)) r = IWICBitmapFrameEncode_WritePixels(frame, (UINT)s.h, row, row * (UINT)s.h, (BYTE *)s.px);
    if (SUCCEEDED(r)) r = IWICBitmapFrameEncode_Commit(frame);
    if (SUCCEEDED(r)) r = IWICBitmapEncoder_Commit(png);
    if (frame) IWICBitmapFrameEncode_Release(frame);
    if (png) IWICBitmapEncoder_Release(png);
    if (file) IWICStream_Release(file);
    if (codecs) IWICImagingFactory_Release(codecs);
    return SUCCEEDED(r);
}

static void keep(HWND h, Shot s) {
    wchar_t *folder = nullptr, path[MAX_PATH];
    SYSTEMTIME t;
    HGLOBAL memory = as_dib(s);
    if (memory && OpenClipboard(h)) {
        EmptyClipboard();
        if (SetClipboardData(CF_DIB, memory)) memory = nullptr;
        CloseClipboard();
    }
    GlobalFree(memory);
    if (FAILED(SHGetKnownFolderPath(&FOLDERID_Screenshots, KF_FLAG_CREATE, nullptr, &folder))) return;
    GetLocalTime(&t);
    int n = swprintf(path, MAX_PATH, L"%ls\\Screenshot %04d-%02d-%02d %02d%02d%02d.png", folder, t.wYear, t.wMonth, t.wDay, t.wHour, t.wMinute, t.wSecond);
    CoTaskMemFree(folder);
    if (n < 0 || !save_png(s, path)) MessageBoxW(h, L"The picture is on the clipboard, but it could not be saved in your Screenshots folder.", L"Hall", MB_OK | MB_ICONWARNING);
}

static void draw(HDC dc) {
    RECT r = between(from, to, all.w, all.h);
    BITMAPINFO info = info_of(all, false);
    if (drawing) ExcludeClipRect(dc, r.left, r.top, r.right, r.bottom);
    SetDIBitsToDevice(dc, 0, 0, (DWORD)all.w, (DWORD)all.h, 0, 0, 0, (UINT)all.h, dim.px, &info, DIB_RGB_COLORS);
    if (drawing) {
        HRGN inside = CreateRectRgnIndirect(&r);
        SelectClipRgn(dc, inside);
        DeleteObject(inside);
        SetDIBitsToDevice(dc, 0, 0, (DWORD)all.w, (DWORD)all.h, 0, 0, 0, (UINT)all.h, all.px, &info, DIB_RGB_COLORS);
        FrameRect(dc, &r, GetStockObject(WHITE_BRUSH));
    }
}

static LRESULT CALLBACK proc(HWND h, UINT m, WPARAM wp, LPARAM lp) {
    POINT at = { (short)LOWORD(lp), (short)HIWORD(lp) };
    switch (m) {
    case WM_ERASEBKGND: return 1;
    case WM_PAINT: {
        PAINTSTRUCT ps;
        draw(BeginPaint(h, &ps));
        EndPaint(h, &ps);
        return 0;
    }
    case WM_LBUTTONDOWN:
        SetCapture(h);
        from = to = at;
        drawing = true;
        return 0;
    case WM_MOUSEMOVE: {
        if (!drawing) return 0;
        // Only what the frame covered or covers now is drawn again.
        RECT was = between(from, to, all.w, all.h), is = between(from, at, all.w, all.h), both;
        to = at;
        UnionRect(&both, &was, &is);
        InvalidateRect(h, &both, FALSE);
        return 0;
    }
    case WM_LBUTTONUP: {
        if (!drawing) return 0;
        ReleaseCapture();
        to = at;
        RECT r = between(from, to, all.w, all.h);
        drawing = false;
        // A click is no frame: the user may try again.
        if (r.right - r.left < 4 || r.bottom - r.top < 4) { InvalidateRect(h, nullptr, FALSE); return 0; }
        taken = true;
        DestroyWindow(h);
        return 0;
    }
    case WM_RBUTTONUP: DestroyWindow(h); return 0;
    case WM_KEYDOWN: if (wp == VK_ESCAPE) DestroyWindow(h); return 0;
    case WM_DESTROY: PostQuitMessage(0); return 0;
    }
    return DefWindowProcW(h, m, wp, lp);
}

void wb_snip(bool whole) {
    HINSTANCE self = GetModuleHandleW(nullptr);
    CreateMutexW(nullptr, FALSE, L"HallSnip");
    if (GetLastError() == ERROR_ALREADY_EXISTS) return;
    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE);
    corner = (POINT){ GetSystemMetrics(SM_XVIRTUALSCREEN), GetSystemMetrics(SM_YVIRTUALSCREEN) };
    all = screen();
    if (!whole) {
        dim = darker(all);
        RegisterClassW(&(WNDCLASSW){ .lpfnWndProc = proc, .hInstance = self, .hCursor = LoadCursorW(nullptr, IDC_CROSS), .lpszClassName = L"HallSnip" });
        HWND h = CreateWindowExW(WS_EX_TOPMOST | WS_EX_TOOLWINDOW, L"HallSnip", L"Hall", WS_POPUP, corner.x, corner.y, all.w, all.h, nullptr, nullptr, self, nullptr);
        ShowWindow(h, SW_SHOW);
        SetForegroundWindow(h);
        for (MSG m; GetMessageW(&m, nullptr, 0, 0) > 0;) DispatchMessageW(&m);
        if (!taken) return;
        all = part(all, between(from, to, all.w, all.h));
    }
    // The clipboard wants a window that owns what is put there.
    keep(CreateWindowW(L"STATIC", L"", WS_POPUP, 0, 0, 0, 0, nullptr, nullptr, self, nullptr), all);
}
