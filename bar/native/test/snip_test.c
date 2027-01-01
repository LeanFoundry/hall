// A picture of the screen: the chosen part, what the clipboard gets, and the file. Takes no picture and leaves the clipboard alone.
#include "../snip.c"

static int failed, checks;
static void check(bool ok, const char *what) { checks++; if (!ok) { failed++; printf("FAILED %s\n", what); } }

static bool same(RECT a, int left, int top, int right, int bottom) { return a.left == left && a.top == top && a.right == right && a.bottom == bottom; }

int main(void) {
    CoInitialize(nullptr);
    check(same(between((POINT){ 30, 40 }, (POINT){ 10, 5 }, 100, 100), 10, 5, 30, 40), "drawn from the lower right");
    check(same(between((POINT){ -9, 40 }, (POINT){ 300, 500 }, 100, 90), 0, 40, 100, 90), "drawn past the edges");

    Shot s = room_for(50, 40);
    for (int i = 0; i < 50 * 40; i++) s.px[i] = 0xFF000000 | (uint32_t)i * 7919;
    Shot p = part(s, (RECT){ 10, 5, 30, 25 });
    check(p.w == 20 && p.h == 20 && p.px[0] == s.px[5 * 50 + 10] && p.px[19 * 20 + 19] == s.px[24 * 50 + 29], "the chosen part");
    Shot d = darker(s);
    check(d.px[0] == 0xFF000000 && (d.px[9] & 0xFF) == (s.px[9] & 0xFF) / 2, "the rest is darker");

    // The window while the user draws a frame.
    BITMAPINFO info = info_of(s, false);
    uint32_t *seen = nullptr;
    HDC dc = CreateCompatibleDC(nullptr);
    SelectObject(dc, CreateDIBSection(nullptr, &info, DIB_RGB_COLORS, (void **)&seen, nullptr, 0));
    all = s, dim = d, drawing = true, from = (POINT){ 30, 25 }, to = (POINT){ 10, 5 };
    draw(dc);
    GdiFlush();
    #define AT(px, x, y) ((px)[(y) * 50 + (x)] & 0xFFFFFF)
    check(AT(seen, 20, 15) == AT(s.px, 20, 15) && AT(seen, 9, 15) == AT(d.px, 9, 15) && AT(seen, 30, 15) == AT(d.px, 30, 15), "bright inside the frame, darker outside");
    check(AT(seen, 10, 5) == 0xFFFFFF && AT(seen, 29, 24) == 0xFFFFFF, "a white line around it");

    HGLOBAL memory = as_dib(p);
    BITMAPINFOHEADER *head = GlobalLock(memory);
    uint32_t *rows = (uint32_t *)(head + 1);
    check(head->biWidth == 20 && head->biHeight == 20 && head->biBitCount == 32, "the size for the clipboard");
    check(!memcmp(rows, p.px + 19 * 20, 80) && !memcmp(rows + 19 * 20, p.px, 80), "its lowest row comes first");
    GlobalUnlock(memory);
    GlobalFree(memory);

    wchar_t path[MAX_PATH];
    GetModuleFileNameW(nullptr, path, MAX_PATH);
    wcscpy(wcsrchr(path, L'\\'), L"\\snip test.png");
    check(save_png(p, path), "the file");
    IWICImagingFactory *codecs = nullptr;
    IWICBitmapDecoder *file = nullptr;
    IWICBitmapFrameDecode *frame = nullptr;
    IWICBitmapSource *plain = nullptr;
    uint32_t back[400] = { 0 };
    CoCreateInstance(&CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, &IID_IWICImagingFactory, (void **)&codecs);
    IWICImagingFactory_CreateDecoderFromFilename(codecs, path, nullptr, GENERIC_READ, WICDecodeMetadataCacheOnLoad, &file);
    if (file) IWICBitmapDecoder_GetFrame(file, 0, &frame);
    if (frame) WICConvertBitmapSource(&GUID_WICPixelFormat32bppBGRA, (IWICBitmapSource *)frame, &plain);
    if (plain) IWICBitmapSource_CopyPixels(plain, nullptr, 80, sizeof back, (BYTE *)back);
    check(!memcmp(back, p.px, sizeof back), "every pixel comes back from the file");
    if (plain) IWICBitmapSource_Release(plain);
    if (frame) IWICBitmapFrameDecode_Release(frame);
    if (file) IWICBitmapDecoder_Release(file);
    DeleteFileW(path);
    check(!save_png(p, L"Z:\\no such folder\\x.png"), "a folder that is not there");
    printf("%d checks, %d failed\n", checks, failed);
    return failed != 0;
}
