// Draws small pictures on the desktop's sheet and looks at the pixels. Shows no window and changes no setting.
#include "../desktop.c"

static int checks, failed;
#define CHECK(what) do { checks++; if (!(what)) { failed++; printf("FAILED line %d: %s\n", __LINE__, #what); } } while (0)

static uint32_t at(int x, int y) { return pixels[(size_t)y * (size_t)width + (size_t)x] & 0xFFFFFF; }

// A picture of 2 x 2 points: red, green, blue, white.
static void open_sample(void) {
    static uint32_t four[] = { 0xFFFF0000, 0xFF00FF00, 0xFF0000FF, 0xFFFFFFFF };
    IWICBitmap *made = nullptr;
    close_picture();
    if (!codecs) CoCreateInstance(&CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, &IID_IWICImagingFactory, (void **)&codecs);
    IWICImagingFactory_CreateBitmapFromMemory(codecs, 2, 2, &GUID_WICPixelFormat32bppBGR, 8, sizeof four, (BYTE *)four, &made);
    picture = (IWICBitmapSource *)made;
}

int main(void) {
    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);

    CHECK(wanted(L"notes.txt"));
    CHECK(!wanted(L"::{00000000-1111-2222-3333-444444444444}"));

    // Two screens of 6 x 4 points side by side.
    width = 12, height = 4, count = 2;
    screens[0].area = (RECT){ 0, 0, 6, 4 };
    screens[1].area = (RECT){ 6, 0, 12, 4 };
    wb_desktop_clear();
    CHECK(pixels);
    uint32_t back = at(0, 0);

    open_sample();
    wb_desktop_draw(0, 0, 0, 2, 2, true); // tiles, cut off at the edge of the first screen
    CHECK(at(0, 0) == 0xFF0000 && at(1, 0) == 0x00FF00 && at(0, 1) == 0x0000FF && at(1, 1) == 0xFFFFFF);
    CHECK(at(4, 2) == 0xFF0000 && at(5, 3) == 0xFFFFFF);
    CHECK(at(6, 0) == back && at(11, 3) == back);

    wb_desktop_draw(1, 2, 1, 2, 2, false); // in the middle of the second
    CHECK(at(8, 1) == 0xFF0000 && at(9, 2) == 0xFFFFFF && at(7, 1) == back && at(10, 2) == back && at(8, 0) == back);

    wb_desktop_draw(1, -1, -1, 8, 6, false); // larger than the screen: the colors run into each other, the first screen is not touched
    CHECK(at(6, 0) >> 16 > (at(6, 0) & 0xFF) && at(11, 3) == 0xFFFFFF && at(5, 3) == 0xFFFFFF && at(0, 0) == 0xFF0000);

    wb_desktop_draw(1, 20, 20, 2, 2, false); // beside it: nothing
    CHECK(at(11, 3) == 0xFFFFFF);

    width = 6, count = 1;
    wb_desktop_clear(); // a new size makes a new sheet
    CHECK(at(0, 0) == back && at(5, 3) == back);

    PictureInfo none;
    wcscpy(screens[0].picture, L"");
    wb_desktop_picture(0, &none); // whatever is chosen on this PC, or nothing
    CHECK((none.width > 0) == (none.height > 0) && (none.width > 0) == (picture != nullptr));
    close_picture();

    printf("%d checks, %d failed\n", checks, failed);
    return failed != 0;
}
