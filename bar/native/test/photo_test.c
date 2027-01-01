// The photo viewer's reading and drawing, on pictures made here. With an argument it reads that picture and says how long each part takes.
#include "../photo.c"

// What photo.c uses from the other files.
HWND window;
void (*at_rest)(void);
Surface surfaces[SURFACES];
void frame_make(const Frame *, const BarInfo *) {}
void frame_open(bool) {}
void emit(int, int, int, int, int64_t) {}
size_t narrow(const wchar_t *from, uint8_t *to, size_t cap) {
    int n = (int)wcslen(from);
    return n ? (size_t)WideCharToMultiByte(CP_UTF8, 0, from, n, (char *)to, (int)cap, nullptr, nullptr) : 0;
}
void widen(const uint8_t *from, size_t len, wchar_t *to, int cap) { to[MultiByteToWideChar(CP_UTF8, 0, (const char *)from, (int)len, to, cap - 1)] = 0; }

static int failed, checks;
static void check(bool ok, const char *what) { checks++; if (!ok) { failed++; printf("FAILED %s\n", what); } }

static wchar_t base[MAX_PATH];
static const wchar_t *at(const wchar_t *name) {
    static wchar_t out[4][1000];
    static int i;
    i = (i + 1) % 4;
    swprintf(out[i], 1000, L"%ls\\%ls", base, name);
    return out[i];
}

static void write(const wchar_t *name, const void *data, DWORD size) {
    HANDLE h = CreateFileW(at(name), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, 0, nullptr);
    DWORD n;
    WriteFile(h, data, size, &n, nullptr);
    CloseHandle(h);
}

// Writes BGRA pixels with a codec of Windows; `orientation` goes into a JPEG's Exif block.
static void save(const wchar_t *name, const GUID *kind, int w, int h, uint32_t *px, int orientation) {
    IWICImagingFactory *f;
    IWICStream *s;
    IWICBitmapEncoder *e;
    IWICBitmapFrameEncode *frame;
    IWICBitmap *b;
    CoCreateInstance(&CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, &IID_IWICImagingFactory, (void **)&f);
    IWICImagingFactory_CreateStream(f, &s);
    IWICStream_InitializeFromFilename(s, at(name), GENERIC_WRITE);
    IWICImagingFactory_CreateEncoder(f, kind, nullptr, &e);
    IWICBitmapEncoder_Initialize(e, (IStream *)s, WICBitmapEncoderNoCache);
    IWICBitmapEncoder_CreateNewFrame(e, &frame, nullptr);
    IWICBitmapFrameEncode_Initialize(frame, nullptr);
    if (orientation) {
        IWICMetadataQueryWriter *q;
        PROPVARIANT v = { .vt = VT_UI2, .uiVal = (USHORT)orientation };
        IWICBitmapFrameEncode_GetMetadataQueryWriter(frame, &q);
        IWICMetadataQueryWriter_SetMetadataByName(q, L"/app1/ifd/{ushort=274}", &v);
        IWICMetadataQueryWriter_Release(q);
    }
    IWICImagingFactory_CreateBitmapFromMemory(f, (UINT)w, (UINT)h, &GUID_WICPixelFormat32bppBGRA, (UINT)w * 4, (UINT)(w * h * 4), (BYTE *)px, &b);
    IWICBitmapFrameEncode_WriteSource(frame, (IWICBitmapSource *)b, nullptr);
    IWICBitmapFrameEncode_Commit(frame);
    IWICBitmapEncoder_Commit(e);
    IWICBitmap_Release(b);
    IWICBitmapFrameEncode_Release(frame);
    IWICBitmapEncoder_Release(e);
    IWICStream_Release(s);
    IWICImagingFactory_Release(f);
}

// 2x1, three frames: red everywhere, then green on the right (cleared after it), then nothing new on the left.
static const BYTE gif[] = { 'G', 'I', 'F', '8', '9', 'a', 2, 0, 1, 0, 0x91, 0, 0, 255, 0, 0, 0, 255, 0, 0, 0, 255, 0, 0, 0,
    0x21, 0xF9, 4, 0x04, 5, 0, 0, 0, 0x2C, 0, 0, 0, 0, 2, 0, 1, 0, 0, 2, 2, 0x04, 0x0A, 0,
    0x21, 0xF9, 4, 0x08, 0, 0, 0, 0, 0x2C, 1, 0, 0, 0, 1, 0, 1, 0, 0, 2, 2, 0x4C, 0x01, 0,
    0x21, 0xF9, 4, 0x05, 7, 0, 3, 0, 0x2C, 0, 0, 0, 0, 1, 0, 1, 0, 0, 2, 2, 0x5C, 0x01, 0, 0x3B };

static bool close_to(uint32_t a, uint32_t b, int most) {
    for (int i = 0; i < 32; i += 8) if (abs((int)(a >> i & 255) - (int)(b >> i & 255)) > most) return false;
    return true;
}

static double ms(void) {
    LARGE_INTEGER n, f;
    QueryPerformanceCounter(&n);
    QueryPerformanceFrequency(&f);
    return (double)n.QuadPart * 1000 / (double)f.QuadPart;
}

static int measure(const wchar_t *path) {
    enum { W = 2940, H = 1846 };
    uint32_t *to = pixels(W, H);
    double a = ms();
    Picture *p = picture_read(path, MOST_PIXELS);
    double b = ms();
    if (!p->levels) { printf("cannot be read: %08lx\n", p->error); return 1; }
    int w = p->level[0].w, h = p->level[0].h;
    double fit = min((double)W / w, (double)H / h), c;
    printf("%d x %d, %d levels: read %.0f ms", w, h, p->levels, b - a);
    for (int i = 0; i < 4; i++) {
        double zoom = (double[]){ min(fit, 1), 0.9, 2, 8 }[i];
        c = ms();
        draw(p, to, W, H, (Part){ 0, 0, W, H }, 0, 0, zoom, 0);
        printf(", at %.0f%% %.0f ms", zoom * 100, ms() - c);
    }
    c = ms();
    Level l = upright(p->level[0], 6);
    printf(", a turn %.0f ms\n", ms() - c);
    free(l.px);
    return 0;
}

static bool alike(const Level *a, const Level *b) { return a->px && b->px && a->w == b->w && a->h == b->h && !memcmp(a->px, b->px, (size_t)a->w * (size_t)a->h * 4); }

// Level 0 is let go while it is not needed and comes back the same.
static void rest_and_return(void) {
    uint32_t *px = pixels(96, 64);
    for (int i = 0; i < 96 * 64; i++) px[i] = 0xFF000000 | (uint32_t)i * 2654435761u >> 8;
    save(L"5 rest.png", &GUID_ContainerFormatPng, 96, 64, px, 0);
    Picture *p = picture_read(at(L"5 rest.png"), MOST_PIXELS), *before = picture_read(at(L"5 rest.png"), MOST_PIXELS);
    part_only(p, 0.5);
    check(!p->level[0].px && p->level[0].w == 96 && p->level[1].px, "half the size needs no full picture");
    whole(p, 0);
    check(alike(&p->level[0], &before->level[0]), "it is read again");
    p->took = QUICK + 1;
    part_only(p, 0.6);
    check(p->level[0].px, "a picture that is slow to read stays");
    p->took = 0;
    part_only(p, 0.6);
    check(!p->level[0].px, "one that is quick to read does not");
    Level l = upright(before->level[0], turned[1]);
    p->level[0].w = 64;
    p->level[0].h = 96;
    whole(p, 1);
    check(alike(&p->level[0], &l), "it comes back as the user turned it");
    free(l.px);
    picture_free(p);
    p = picture_read(at(L"5 rest.png"), MOST_PIXELS);
    part_only(p, 0.5);
    DeleteFileW(at(L"5 rest.png"));
    whole(p, 0);
    check(p->level[0].px && p->level[0].px[0] == p->level[1].px[0] && p->level[0].px[96 * 64 - 1] == p->level[1].px[48 * 32 - 1], "from the smaller copy when the file is gone");
    picture_free(p);
    picture_free(before);
    free(px);
}

int wmain(int n, wchar_t **args) {
    CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    buffers();
    if (n > 1) return measure(args[1]);
    GetModuleFileNameW(nullptr, base, MAX_PATH);
    wcscpy(wcsrchr(base, L'\\'), L"\\photo_test_files");
    CreateDirectoryW(base, nullptr);

    // 1 2 / 3 4 / 5 6 as the eye should see it, stored in each of the eight ways
    uint32_t right[] = { 1, 2, 3, 4, 5, 6 };
    uint32_t ways[9][6] = { { 0 }, { 1, 2, 3, 4, 5, 6 }, { 2, 1, 4, 3, 6, 5 }, { 6, 5, 4, 3, 2, 1 }, { 5, 6, 3, 4, 1, 2 }, { 1, 3, 5, 2, 4, 6 }, { 2, 4, 6, 1, 3, 5 }, { 6, 4, 2, 5, 3, 1 }, { 5, 3, 1, 6, 4, 2 } };
    for (int o = 1; o <= 8; o++) {
        Level l = upright(o < 5 ? (Level){ 2, 3, ways[o] } : (Level){ 3, 2, ways[o] }, o);
        char what[40];
        sprintf(what, "orientation %d", o);
        check(l.w == 2 && l.h == 3 && !memcmp(l.px, right, sizeof right), what);
        free(l.px);
    }
    int w = 67, h = 35;
    uint32_t *px = pixels(w, h);
    for (int i = 0; i < w * h; i++) px[i] = 0xFF000000 | (uint32_t)i;
    Level once = upright((Level){ w, h, px }, 6), again = upright(once, 8);
    check(!memcmp(again.px, px, (size_t)(w * h) * 4), "there and back over the edges of the squares");
    free(once.px);
    free(again.px);
    free(px);

    rest_and_return();

    px = pixels(64, 32);
    for (int i = 0; i < 64 * 32; i++) px[i] = i % 64 < 32 ? 0xFFFF0000 : 0xFF0000FF; // red on the left, blue on the right
    save(L"2 turned.jpg", &GUID_ContainerFormatJpeg, 64, 32, px, 6);
    Picture *p = picture_read(at(L"2 turned.jpg"), MOST_PIXELS);
    check(p->levels && p->level[0].w == 32 && p->level[0].h == 64, "the camera's orientation is followed");
    check(p->levels && close_to(p->level[0].px[32 * 4 + 16], 0xFFFF0000, 12) && close_to(p->level[0].px[32 * 60 + 16], 0xFF0000FF, 12), "turned to the right");
    picture_free(p);
    p = picture_read(at(L"2 turned.jpg"), 64 * 32 - 1);
    check(!p->levels && p->error == E_OUTOFMEMORY, "a picture that is too large is refused");
    picture_free(p);

    for (int i = 0; i < 64 * 32; i++) px[i] = i % 64 < 32 ? 0xFF2060A0 : 0x00FFFFFF;
    save(L"10 half.PNG", &GUID_ContainerFormatPng, 64, 32, px, 0);
    p = picture_read(at(L"10 half.PNG"), MOST_PIXELS);
    check(p->levels == 3 && p->level[1].w == 32 && p->level[2].h == 8, "smaller copies down to 8 pixels");
    check(p->levels == 3 && p->level[2].px[2] == 0xFF2060A0 && p->level[2].px[13] == 0, "a flat color stays the same in them");
    uint32_t to[40 * 20];
    draw(p, to, 40, 20, (Part){ 2, 2, 36, 16 }, 4, 3, 0.5, 0xFF101010);
    check(to[2 * 40 + 2] == 0xFF101010 && to[10 * 40 + 3] == 0xFF101010 && to[10 * 40 + 36] == 0xFF101010, "the background around it");
    check(to[3 * 40 + 4] == 0xFF2060A0 && to[17 * 40 + 18] == 0xFF2060A0, "half size");
    check(to[10 * 40 + 30] == 0xFF101010, "the background through the clear part");
    draw(p, to, 40, 20, (Part){ 0, 0, 40, 20 }, -12, -6, 1, 0xFF101010);
    check(to[0] == 0xFF2060A0 && to[19] == 0xFF2060A0 && to[20] == 0xFF101010, "actual size is exact to the pixel");
    draw(p, to, 40, 20, (Part){ 0, 0, 40, 20 }, -31 * 8, 0, 8, 0xFF101010);
    check(to[7] == 0xFF2060A0 && to[8] == 0xFF101010, "close up, pixels keep sharp edges");
    draw(nullptr, to, 40, 20, (Part){ 0, 0, 40, 20 }, 0, 0, 1, 0xFF303030);
    check(to[799] == 0xFF303030, "no picture");
    picture_free(p);
    free(px);
    check(over(0x80404040, 0xFFFFFFFF) == 0xFFBFBFBF, "half opaque over white");

    write(L"1 moving.gif", gif, sizeof gif);
    p = picture_read(at(L"1 moving.gif"), MOST_PIXELS);
    Moving *m = p->moving;
    check(m && m->count == 3, "a GIF with three frames moves");
    if (m) {
        check(p->delay == 50 && m->canvas[0] == 0xFFFF0000 && m->canvas[1] == 0xFFFF0000, "first frame");
        check(step(m) == 100 && m->canvas[0] == 0xFFFF0000 && m->canvas[1] == 0xFF00FF00, "second frame over it, at the speed of browsers");
        check(step(m) == 70 && m->canvas[0] == 0xFFFF0000 && m->canvas[1] == 0, "third: its clear pixel shows the first, the second is gone");
        check(step(m) == 50 && m->canvas[1] == 0xFFFF0000, "from the start again");
        check(take_canvas(p, 1) && p->level[0].w == 1 && p->level[0].h == 2, "frames follow the user's turn");
        check(DeleteFileW(at(L"1 moving.gif")), "the file is free while it plays");
    }
    picture_free(p);

    write(L"3 broken.jpg", "not a picture", 13);
    write(L"notes.txt", "x", 1);
    CreateDirectoryW(at(L"4 folder.jpg"), nullptr);
    p = picture_read(at(L"3 broken.jpg"), MOST_PIXELS);
    check(!p->levels && FAILED(p->error), "a broken file says so");
    int32_t here = -1;
    uint8_t path[1000], name[300];
    size_t len = narrow(at(L"10 HALF.png"), path, sizeof path);
    check(wb_photo_list(path, len, &here) == 3 && here == 2, "three pictures, the numbers in their order");
    size_t got = wb_photo_name(0, false, name, sizeof name);
    check(got == 12 && !memcmp(name, "2 turned.jpg", got), "the first by name");
    len = narrow(at(L"notes.txt"), path, sizeof path);
    check(wb_photo_list(path, len, &here) == 4 && here == 3, "a file that was asked for by name is among them");
    len = narrow(at(L"gone.jpg"), path, sizeof path);
    check(wb_photo_list(path, len, &here) == 4, "also when it is not there");
    len = narrow(base, path, sizeof path);
    check(wb_photo_list(path, len, &here) == 3 && here == 0, "a folder starts with its first");

    shown = p;
    write(L"3 broken.jpg", "another picture", 15);
    check(discard(at(L"3 broken.jpg")) == S_FALSE && GetFileAttributesW(at(L"3 broken.jpg")) != INVALID_FILE_ATTRIBUTES, "a file that was replaced is not deleted");
    shown = nullptr;
    picture_free(p);

    const wchar_t *made[] = { L"2 turned.jpg", L"10 half.PNG", L"3 broken.jpg", L"notes.txt" };
    for (int i = 0; i < 4; i++) DeleteFileW(at(made[i]));
    RemoveDirectoryW(at(L"4 folder.jpg"));
    RemoveDirectoryW(base);
    printf("%d checks, %d failed\n", checks, failed);
    return failed != 0;
}
