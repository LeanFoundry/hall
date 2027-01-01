// The photo viewer: the pictures of a folder, read by the codecs of Windows in a thread of their own, and what is done with one.
#include "host.h"
#include <process.h>
#include <shellapi.h>
#include <shlobj.h>
#include <shlwapi.h>
#include <wincodec.h>

#ifndef PHOTO_CLASS
#define PHOTO_CLASS L"HallPhoto"
#endif

enum { READY = WM_APP + 1, FRAME_TIMER = 1, LONGEST_PATH = 32768, LEVELS = 16, MOST_MOVING = 1 << 26 };
#define MOST_PIXELS 250000000ull // 1 GB
#define MOST_AHEAD 64000000ull   // what may be kept ready next to the picture on the screen
#define IN_CLOUD (FILE_ATTRIBUTE_OFFLINE | 0x40000 | 0x400000) // reading it would download it

// Pixels are BGRA, multiplied by their opacity. Each level of a picture has half the width and height of the one before, so that a
// small view reads few pixels and still shows all of them.
typedef struct { int w, h; uint32_t *px; } Level;
typedef struct { DWORD volume, high, low, size_high, size_low; FILETIME written; } Stamp;
typedef struct { int x, y, w, h; } Part;
typedef struct {
    IWICImagingFactory *codecs;
    IWICBitmapDecoder *file;
    UINT count, next;
    int w, h, leave; // what becomes of the last frame: 2 clears its part, 3 brings back what was there
    Part last;
    uint32_t *canvas, *before;
} Moving; // an animated GIF
typedef struct { Level level[LEVELS]; int levels; HRESULT error; Stamp stamp; wchar_t *path; ULONGLONG took; Moving *moving; UINT delay; } Picture; // level 0 has no pixels while they are not needed

static wchar_t (*names)[MAX_PATH], *folder, *dropped; // two paths of LONGEST_PATH, see buffers()
static size_t count, names_room;

static SRWLOCK lock = SRWLOCK_INIT;
static CONDITION_VARIABLE asked = CONDITION_VARIABLE_INIT;
static wchar_t *want, *ahead; // empty: nothing to read
static LONG turn_of; // counts the pictures asked for; one that comes late is dropped

static Picture *shown;
static int turns; // quarter turns to the right that the user has made
static double shown_zoom;
static bool full, hide_pointer;
static WINDOWPLACEMENT place_before;
static LONG style_before;

static void buffers(void) {
    folder = text_room(LONGEST_PATH);
    dropped = text_room(LONGEST_PATH);
    want = text_room(LONGEST_PATH);
    ahead = text_room(LONGEST_PATH);
}

// ---------------------------------------------------------------- pixels

static uint32_t *pixels(int w, int h) { return malloc((size_t)w * (size_t)h * 4); }

// The picture upright, for the orientation (1 to 8) a camera writes into its file. 6 is a quarter turn to the right, 8 one to the left.
static Level upright(Level from, int orientation) {
    int w = from.w, h = from.h;
    bool swap = orientation >= 5;
    Level to = { swap ? h : w, swap ? w : h, pixels(w, h) };
    if (!to.px) return to;
    bool right = orientation == 2 || orientation == 3 || orientation == 7 || orientation == 8; // reads from the right edge
    bool bottom = orientation == 3 || orientation == 4 || orientation == 6 || orientation == 7;
    ptrdiff_t start = (right ? w - 1 : 0) + (ptrdiff_t)(bottom ? h - 1 : 0) * w, one = right ? -1 : 1, line = bottom ? -w : w;
    ptrdiff_t across = swap ? line : one, down = swap ? one : line;
    for (int top = 0; top < to.h; top += 32) { // in small squares, which stay in the processor's memory
        for (int left = 0; left < to.w; left += 32) {
            for (int y = top; y < top + 32 && y < to.h; y++) {
                const uint32_t *s = from.px + start + down * y + across * left;
                uint32_t *d = to.px + (size_t)y * (size_t)to.w + left;
                for (int x = left; x < left + 32 && x < to.w; x++, s += across) *d++ = *s;
            }
        }
    }
    return to;
}

static void drop_levels(Picture *p, int from) {
    for (int i = from; i < p->levels; i++) free(p->level[i].px);
    if (p->levels > from) p->levels = from;
}

// Makes the smaller copies of level 0.
// Gives every row to `run`, on up to four processors at once.
typedef struct { void (*run)(const void *with, int y); const void *with; int count; volatile LONG next; } Rows;

static void some_rows(Rows *r) {
    for (int y; (y = (int)InterlockedExchangeAdd(&r->next, 16)) < r->count;) for (int i = y; i < min(y + 16, r->count); i++) r->run(r->with, i);
}

static void CALLBACK help_rows(PTP_CALLBACK_INSTANCE, void *r, PTP_WORK) { some_rows(r); }

static void each_row(void (*run)(const void *with, int y), const void *with, int count) {
    Rows r = { run, with, count, 0 };
    PTP_WORK help = count > 64 ? CreateThreadpoolWork(help_rows, &r, nullptr) : nullptr;
    for (int i = 0; help && i < 3; i++) SubmitThreadpoolWork(help);
    some_rows(&r);
    if (!help) return;
    WaitForThreadpoolWorkCallbacks(help, TRUE);
    CloseThreadpoolWork(help);
}

static void halve(const void *with, int y) {
    const Level *l = with, a = l[0], b = l[1];
    const uint32_t *u = a.px + (size_t)(2 * y) * (size_t)a.w, *v = u + a.w;
    uint32_t *d = b.px + (size_t)y * (size_t)b.w;
    for (int x = 0; x < b.w; x++, u += 2, v += 2) {
        uint32_t even = (u[0] & 0xFF00FF) + (u[1] & 0xFF00FF) + (v[0] & 0xFF00FF) + (v[1] & 0xFF00FF) + 0x20002;
        uint32_t odd = (u[0] >> 8 & 0xFF00FF) + (u[1] >> 8 & 0xFF00FF) + (v[0] >> 8 & 0xFF00FF) + (v[1] >> 8 & 0xFF00FF) + 0x20002;
        d[x] = (even >> 2 & 0xFF00FF) | (odd >> 2 & 0xFF00FF) << 8;
    }
}

static void add_levels(Picture *p) {
    drop_levels(p, 1);
    while (p->levels < LEVELS) {
        Level a = p->level[p->levels - 1], b = { a.w / 2, a.h / 2, nullptr };
        if (b.w < 8 || b.h < 8 || !(b.px = pixels(b.w, b.h))) return;
        p->level[p->levels++] = b;
        each_row(halve, &p->level[p->levels - 2], b.h);
    }
}

static uint32_t over(uint32_t p, uint32_t back) {
    uint32_t left = 255 - (p >> 24);
    if (!left) return p;
    uint32_t a = (back & 0xFF00FF) * left + 0x800080, b = (back >> 8 & 0xFF) * left + 0x80;
    return 0xFF000000 | (p + ((a + (a >> 8 & 0xFF00FF)) >> 8 & 0xFF00FF) + (((b + (b >> 8)) >> 8 & 0xFF) << 8));
}

static uint32_t blend(uint32_t a, uint32_t b, uint32_t part) { // `part` of 256 is b
    uint32_t even = ((a & 0xFF00FF) * (256 - part) + (b & 0xFF00FF) * part) >> 8 & 0xFF00FF;
    uint32_t odd = ((a >> 8 & 0xFF00FF) * (256 - part) + (b >> 8 & 0xFF00FF) * part) & 0xFF00FF00;
    return even | odd;
}

// Where pixel `i` of the screen reads: the first of two pixels and how much of the second.
static void reads(int i, double zoom, int from, int size, bool smooth, int *at, uint32_t *part) {
    double p = (i + 0.5) / zoom * size / from - (smooth ? 0.5 : 0);
    p = min(max(p, 0), size - 1);
    *at = (int)p;
    *part = smooth ? (uint32_t)((p - *at) * 256) : 0;
}

// Draws the picture at `zoom` with its corner at `left`, `top` into a part of the surface `to`, over `back`.
typedef struct {
    Level s;
    uint32_t *to, back;
    const int *at;
    const uint32_t *part;
    int across, x0, x1, y0, from, until, upper, lower, top, height;
    double zoom;
    bool smooth;
} Drawing;

static void draw_row(const void *with, int line) {
    const Drawing *w = with;
    Level s = w->s;
    int y = w->y0 + line;
    uint32_t *d = w->to + (size_t)y * (size_t)w->across, back = w->back;
    bool inside = y >= w->upper && y < w->lower;
    for (int x = w->x0; x < (inside ? w->from : w->x1); x++) d[x] = back;
    if (!inside) return;
    int row;
    uint32_t below;
    reads(y - w->top, w->zoom, w->height, s.h, w->smooth, &row, &below);
    const uint32_t *u = s.px + (size_t)row * (size_t)s.w, *v = row + 1 < s.h ? u + s.w : u;
    for (int x = w->from; x < w->until; x++) {
        int a = w->at[x - w->from], b = a + (a + 1 < s.w);
        uint32_t f = w->part[x - w->from], c = f | below ? blend(blend(u[a], u[b], f), blend(v[a], v[b], f), below) : u[a];
        d[x] = over(c, back);
    }
    for (int x = w->until; x < w->x1; x++) d[x] = back;
}

static void draw(const Picture *p, uint32_t *to, int across, int down, Part in, int left, int top, double zoom, uint32_t back) {
    int x0 = max(in.x, 0), y0 = max(in.y, 0), x1 = min(in.x + in.w, across), y1 = min(in.y + in.h, down);
    if (x1 <= x0) return;
    int from = x1, until = x1, upper = y1, lower = y1;
    Level s = { 0 };
    bool smooth = zoom < 3; // closer than that, the pixels themselves are what one wants to see
    int *at = nullptr;
    uint32_t *part = nullptr;
    if (p && p->levels) {
        int w = p->level[0].w, h = p->level[0].h, i = 0;
        for (double z = zoom; z <= 0.5 && i + 1 < p->levels; z *= 2) i++;
        s = p->level[i];
        from = min(max(x0, left), x1);
        until = max(from, min(x1, left + max(1, (int)(w * zoom + 0.5))));
        upper = min(max(y0, top), y1);
        lower = max(upper, min(y1, top + max(1, (int)(h * zoom + 0.5))));
        at = malloc((size_t)(until - from + 1) * sizeof *at);
        part = malloc((size_t)(until - from + 1) * sizeof *part);
        if (!at || !part) ExitProcess(3);
        for (int x = from; x < until; x++) reads(x - left, zoom, w, s.w, smooth, &at[x - from], &part[x - from]);
    }
    each_row(draw_row, &(Drawing){ s, to, back, at, part, across, x0, x1, y0, from, until, upper, lower, top, p ? p->level[0].h : 0, zoom, smooth }, y1 - y0);
    free(at);
    free(part);
}

// ---------------------------------------------------------------- reading

static bool stamp_of(const wchar_t *path, Stamp *out, bool *cloud) {
    BY_HANDLE_FILE_INFORMATION i;
    HANDLE h = CreateFileW(path, 0, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING, FILE_FLAG_OPEN_NO_RECALL, nullptr);
    if (h == INVALID_HANDLE_VALUE) return false;
    bool ok = GetFileInformationByHandle(h, &i);
    CloseHandle(h);
    if (!ok) return false;
    *out = (Stamp){ i.dwVolumeSerialNumber, i.nFileIndexHigh, i.nFileIndexLow, i.nFileSizeHigh, i.nFileSizeLow, i.ftLastWriteTime };
    if (cloud) *cloud = i.dwFileAttributes & IN_CLOUD;
    return true;
}

static bool same(const Stamp *a, const Stamp *b) { return !memcmp(a, b, sizeof *a); }

static int number(IWICMetadataQueryReader *q, const wchar_t *name, int otherwise) {
    PROPVARIANT v = { 0 };
    if (!q || FAILED(IWICMetadataQueryReader_GetMetadataByName(q, name, &v))) return otherwise;
    int n = v.vt == VT_UI2 ? v.uiVal : v.vt == VT_UI1 ? v.bVal : otherwise;
    PropVariantClear(&v);
    return n;
}

static HRESULT pixels_of(IWICImagingFactory *codecs, IWICBitmapFrameDecode *frame, uint64_t most, Level *out) {
    IWICFormatConverter *as = nullptr;
    UINT w = 0, h = 0;
    HRESULT r = IWICImagingFactory_CreateFormatConverter(codecs, &as);
    if (FAILED(r)) return r;
    r = IWICFormatConverter_Initialize(as, (IWICBitmapSource *)frame, &GUID_WICPixelFormat32bppPBGRA, WICBitmapDitherTypeNone, nullptr, 0, WICBitmapPaletteTypeCustom);
    if (SUCCEEDED(r)) r = IWICFormatConverter_GetSize(as, &w, &h);
    if (SUCCEEDED(r) && (!w || !h || (uint64_t)w * h > most)) r = E_OUTOFMEMORY;
    if (SUCCEEDED(r)) {
        *out = (Level){ (int)w, (int)h, pixels((int)w, (int)h) };
        // In strips, as one call takes at most 4 GB.
        for (UINT y = 0; out->px && y < h && SUCCEEDED(r); y += 1024) {
            UINT rows = min(1024, h - y);
            if ((uint64_t)w * 4 * rows > UINT_MAX) r = E_OUTOFMEMORY;
            WICRect strip = { 0, (INT)y, (INT)w, (INT)rows };
            if (SUCCEEDED(r)) r = IWICFormatConverter_CopyPixels(as, &strip, w * 4, w * 4 * rows, (BYTE *)(out->px + (size_t)y * w));
        }
        if (!out->px) r = E_OUTOFMEMORY;
        if (FAILED(r)) { free(out->px); out->px = nullptr; }
    }
    IWICFormatConverter_Release(as);
    return r;
}

static void moving_free(Moving *m) {
    if (!m) return;
    if (m->file) IWICBitmapDecoder_Release(m->file);
    if (m->codecs) IWICImagingFactory_Release(m->codecs);
    free(m->canvas);
    free(m->before);
    free(m);
}

static void picture_free(Picture *p) {
    if (!p) return;
    drop_levels(p, 0);
    moving_free(p->moving);
    free(p->path);
    free(p);
}

// Puts the next frame on the canvas. Returns how long it stays, or 0 when it cannot be read.
static UINT step(Moving *m) {
    IWICBitmapFrameDecode *frame = nullptr;
    IWICMetadataQueryReader *q = nullptr;
    Level f = { 0 };
    size_t all = (size_t)m->w * (size_t)m->h * 4;
    if (!m->next) memset(m->canvas, 0, all);
    else if (m->leave == 3) memcpy(m->canvas, m->before, all);
    else if (m->leave == 2) for (int y = m->last.y; y < m->last.y + m->last.h; y++) memset(m->canvas + (size_t)y * (size_t)m->w + m->last.x, 0, (size_t)m->last.w * 4);
    if (FAILED(IWICBitmapDecoder_GetFrame(m->file, m->next, &frame))) return 0;
    IWICBitmapFrameDecode_GetMetadataQueryReader(frame, &q);
    int left = number(q, L"/imgdesc/Left", 0), top = number(q, L"/imgdesc/Top", 0), delay = number(q, L"/grctlext/Delay", 0);
    m->leave = number(q, L"/grctlext/Disposal", 0);
    bool ok = SUCCEEDED(pixels_of(m->codecs, frame, MOST_MOVING, &f));
    if (q) IWICMetadataQueryReader_Release(q);
    IWICBitmapFrameDecode_Release(frame);
    if (!ok) return 0;
    if (m->leave == 3) memcpy(m->before, m->canvas, all);
    left = min(left, m->w);
    top = min(top, m->h);
    m->last = (Part){ left, top, min(f.w, m->w - left), min(f.h, m->h - top) };
    for (int y = 0; y < m->last.h; y++) {
        const uint32_t *s = f.px + (size_t)y * (size_t)f.w;
        uint32_t *d = m->canvas + (size_t)(top + y) * (size_t)m->w + left;
        for (int x = 0; x < m->last.w; x++) if (s[x] >> 24) d[x] = s[x];
    }
    free(f.px);
    m->next = (m->next + 1) % m->count;
    return delay < 2 ? 100 : (UINT)delay * 10; // files that ask for no time get what browsers give them
}

// Opens a GIF with more than one frame from a copy in memory, so that the file stays free to be moved or deleted.
static Moving *moving_open(IWICImagingFactory *codecs, const wchar_t *path) {
    IStream *file = nullptr, *copy = nullptr;
    STATSTG facts;
    Moving *m = nullptr;
    BYTE *bytes = nullptr;
    ULONG got = 0;
    if (FAILED(SHCreateStreamOnFileEx(path, STGM_READ | STGM_SHARE_DENY_NONE, 0, FALSE, nullptr, &file))) return nullptr;
    if (SUCCEEDED(IStream_Stat(file, &facts, STATFLAG_NONAME)) && facts.cbSize.QuadPart < MOST_MOVING && (bytes = malloc((size_t)facts.cbSize.QuadPart + 1))
        && SUCCEEDED(IStream_Read(file, bytes, (ULONG)facts.cbSize.QuadPart, &got)) && (copy = SHCreateMemStream(bytes, got)) && (m = calloc(1, sizeof *m))) {
        IWICMetadataQueryReader *q = nullptr;
        bool ok = SUCCEEDED(IWICImagingFactory_CreateDecoderFromStream(codecs, copy, nullptr, WICDecodeMetadataCacheOnDemand, &m->file))
            && SUCCEEDED(IWICBitmapDecoder_GetFrameCount(m->file, &m->count)) && m->count > 1 && SUCCEEDED(IWICBitmapDecoder_GetMetadataQueryReader(m->file, &q));
        m->w = number(q, L"/logscrdesc/Width", 0);
        m->h = number(q, L"/logscrdesc/Height", 0);
        if (q) IWICMetadataQueryReader_Release(q);
        ok = ok && m->w > 0 && m->h > 0 && (uint64_t)m->w * (uint64_t)m->h <= MOST_MOVING && (m->canvas = pixels(m->w, m->h)) && (m->before = pixels(m->w, m->h));
        if (ok) { m->codecs = codecs; IWICImagingFactory_AddRef(codecs); }
        else { moving_free(m); m = nullptr; }
    }
    if (copy) IStream_Release(copy);
    free(bytes);
    IStream_Release(file);
    return m;
}

enum { QUICK = 50 }; // ms
static const int turned[] = { 1, 6, 3, 8 }; // the orientation after this many quarter turns to the right

// Takes the canvas of an animation as the picture.
static bool take_canvas(Picture *p, int quarter) {
    Level l = upright((Level){ p->moving->w, p->moving->h, p->moving->canvas }, turned[quarter]);
    if (!l.px) return false;
    drop_levels(p, 0);
    p->level[0] = l;
    p->levels = 1;
    add_levels(p);
    return true;
}

static Picture *picture_read(const wchar_t *path, uint64_t most) {
    Picture *p = calloc(1, sizeof *p);
    if (!p) ExitProcess(3);
    IWICImagingFactory *codecs = nullptr;
    IWICBitmapDecoder *file = nullptr;
    IWICBitmapFrameDecode *frame = nullptr;
    IWICMetadataQueryReader *q = nullptr;
    GUID kind = { 0 };
    ULONGLONG start = GetTickCount64();
    p->path = _wcsdup(path);
    if (!p->path) ExitProcess(3);
    stamp_of(path, &p->stamp, nullptr);
    HRESULT r = CoCreateInstance(&CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, &IID_IWICImagingFactory, (void **)&codecs);
    if (SUCCEEDED(r)) r = IWICImagingFactory_CreateDecoderFromFilename(codecs, path, nullptr, GENERIC_READ, WICDecodeMetadataCacheOnDemand, &file);
    if (SUCCEEDED(r)) r = IWICBitmapDecoder_GetFrame(file, 0, &frame);
    if (SUCCEEDED(r)) {
        IWICBitmapDecoder_GetContainerFormat(file, &kind);
        if (IsEqualGUID(&kind, &GUID_ContainerFormatGif) && (p->moving = moving_open(codecs, path))) {
            p->delay = step(p->moving);
            if (!p->delay || !take_canvas(p, 0)) { moving_free(p->moving); p->moving = nullptr; }
        }
    }
    if (SUCCEEDED(r) && !p->moving) {
        r = pixels_of(codecs, frame, most, &p->level[0]);
        if (SUCCEEDED(r)) {
            p->levels = 1;
            IWICBitmapFrameDecode_GetMetadataQueryReader(frame, &q);
            int o = number(q, IsEqualGUID(&kind, &GUID_ContainerFormatTiff) ? L"/ifd/{ushort=274}" : L"/app1/ifd/{ushort=274}", 1);
            if (q) IWICMetadataQueryReader_Release(q);
            if (o > 1 && o < 9) {
                Level l = upright(p->level[0], o);
                if (l.px) { free(p->level[0].px); p->level[0] = l; }
            }
            add_levels(p);
        }
    }
    p->error = r;
    p->took = GetTickCount64() - start;
    if (frame) IWICBitmapFrameDecode_Release(frame);
    if (file) IWICBitmapDecoder_Release(file);
    if (codecs) IWICImagingFactory_Release(codecs);
    return p;
}

// Three quarters of a picture's memory is its level 0. A view at half the size or less does not read it, and for
// a closer view it is read again when that is quick.
static void part_only(Picture *p, double zoom) {
    if ((zoom > 0.5 && p->took > QUICK) || p->levels < 2 || p->moving) return;
    free(p->level[0].px);
    p->level[0].px = nullptr;
}

// Level 0 again: from the file, or from level 1 when the file has changed or is gone.
static void whole(Picture *p, int quarter) {
    if (!p->levels || p->level[0].px) return;
    Stamp s;
    Level *to = &p->level[0];
    Picture *again = stamp_of(p->path, &s, nullptr) && same(&s, &p->stamp) ? picture_read(p->path, MOST_PIXELS) : nullptr;
    if (again && again->levels) {
        Level l = quarter ? upright(again->level[0], turned[quarter]) : again->level[0];
        if (!quarter) again->level[0].px = nullptr;
        if (l.px && l.w == to->w && l.h == to->h) to->px = l.px;
        else free(l.px);
    }
    picture_free(again);
    if (to->px) return;
    to->px = pixels(to->w, to->h);
    if (!to->px) ExitProcess(3);
    const Level *half = &p->level[1];
    for (int y = 0; y < to->h; y++) for (int x = 0; x < to->w; x++)
        to->px[(size_t)y * (size_t)to->w + x] = half->px[(size_t)min(y / 2, half->h - 1) * (size_t)half->w + min(x / 2, half->w - 1)];
}

// One picture at a time: the one that was asked for last, and when that is done the one that is probably next.
[[noreturn]] static unsigned __stdcall reader(void *) {
    ROOM(path, LONGEST_PATH);
    ROOM(ready, LONGEST_PATH);
    Picture *spare = nullptr;
    CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    for (;;) {
        AcquireSRWLockExclusive(&lock);
        while (!want[0] && !ahead[0]) SleepConditionVariableSRW(&asked, &lock, INFINITE, 0);
        bool now = want[0];
        wcscpy(path, now ? want : ahead);
        (now ? want : ahead)[0] = 0;
        LONG mine = turn_of;
        ReleaseSRWLockExclusive(&lock);
        Stamp s;
        bool cloud = false, there = stamp_of(path, &s, &cloud), have = spare && there && !_wcsicmp(path, ready) && same(&s, &spare->stamp);
        if (now) {
            Picture *p = have ? spare : picture_read(path, MOST_PIXELS);
            if (have) spare = nullptr;
            if (!PostMessageW(window, READY, (WPARAM)mine, (LPARAM)p)) picture_free(p);
        } else if (!have) {
            picture_free(spare);
            spare = there && !cloud ? picture_read(path, MOST_AHEAD) : nullptr;
            if (spare && FAILED(spare->error)) { picture_free(spare); spare = nullptr; }
            wcscpy(ready, path);
        }
    }
}

// ---------------------------------------------------------------- the pictures of a folder

const wchar_t *const photo_kinds[] = { L".jpg", L".jpeg", L".jfif", L".png", L".bmp", L".gif", L".tif", L".tiff", L".webp", L".heic", L".avif", nullptr };

static bool is_picture(const wchar_t *name) {
    for (int i = 0; photo_kinds[i]; i++) if (!_wcsicmp(PathFindExtensionW(name), photo_kinds[i])) return true;
    return false;
}

static int by_name(const void *a, const void *b) {
    int order = StrCmpLogicalW(a, b);
    return order ? order : wcscmp(a, b);
}

static void add(const wchar_t *name) {
    if (wcslen(name) >= MAX_PATH) return;
    if (count == names_room) {
        names_room = names_room ? names_room * 2 : 256;
        void *more = realloc(names, names_room * sizeof *names);
        if (!more) ExitProcess(3);
        names = more;
    }
    wcscpy(names[count++], name);
}

static bool path_at(int32_t i, wchar_t *out) {
    return i >= 0 && (size_t)i < count && swprintf(out, LONGEST_PATH, L"%ls\\%ls", folder, names[i]) > 0;
}

// Lists the folder of a picture, or a folder itself, in the order of their names. `at` is the picture's place.
int32_t wb_photo_list(const uint8_t *path, size_t len, int32_t *at) {
    ROOM(given, LONGEST_PATH);
    ROOM(whole, LONGEST_PATH);
    ROOM(pattern, LONGEST_PATH);
    WIN32_FIND_DATAW f;
    wchar_t *name = nullptr;
    widen(path, len, given, LONGEST_PATH);
    count = 0;
    *at = 0;
    if (!given[0] || !GetFullPathNameW(given, LONGEST_PATH, whole, nullptr)) return 0;
    DWORD facts = GetFileAttributesW(whole);
    if (facts == INVALID_FILE_ATTRIBUTES || !(facts & FILE_ATTRIBUTE_DIRECTORY)) {
        name = wcsrchr(whole, L'\\');
        if (!name || !name[1]) return 0;
        *name++ = 0;
    }
    wcscpy(folder, whole);
    size_t end = wcslen(folder);
    if (end && folder[end - 1] == L'\\') folder[end - 1] = 0;
    if (swprintf(pattern, LONGEST_PATH, L"%ls\\*", folder) < 0) return 0;
    HANDLE h = FindFirstFileExW(pattern, FindExInfoBasic, &f, FindExSearchNameMatch, nullptr, FIND_FIRST_EX_LARGE_FETCH);
    bool listed = false;
    if (h != INVALID_HANDLE_VALUE) {
        do {
            bool it = name && !_wcsicmp(f.cFileName, name);
            if (f.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY || (!it && !is_picture(f.cFileName))) continue;
            add(f.cFileName);
            listed |= it;
        } while (FindNextFileW(h, &f));
        FindClose(h);
    }
    if (name && !listed) add(name); // it is shown why it cannot be opened
    qsort(names, count, sizeof *names, by_name);
    for (size_t i = 0; name && i < count; i++) if (!_wcsicmp(names[i], name)) { *at = (int32_t)i; break; }
    return (int32_t)count;
}

// The name of a picture, or its whole path; -1 is what was dropped on the window.
size_t wb_photo_name(int32_t i, bool whole, uint8_t *out, size_t cap) {
    ROOM(path, LONGEST_PATH);
    if (i == -1) return narrow(dropped, out, cap);
    if (!path_at(i, path)) return 0;
    return narrow(whole ? path : names[i], out, cap);
}

static void stop_moving(void) { KillTimer(window, FRAME_TIMER); }

// Asks for a picture, which comes with EV_READY. -1 shows none.
void wb_photo_show(int32_t i) {
    AcquireSRWLockExclusive(&lock);
    turn_of++;
    ahead[0] = 0;
    if (!path_at(i, want)) want[0] = 0;
    ReleaseSRWLockExclusive(&lock);
    WakeConditionVariable(&asked);
    stop_moving();
    if (i < 0) { picture_free(shown); shown = nullptr; }
}

void wb_photo_ahead(int32_t i) {
    AcquireSRWLockExclusive(&lock);
    if (!path_at(i, ahead)) ahead[0] = 0;
    ReleaseSRWLockExclusive(&lock);
    WakeConditionVariable(&asked);
}

void wb_photo_draw(int32_t x, int32_t y, int32_t w, int32_t h, int32_t left, int32_t top, double zoom, uint32_t back) {
    Surface *s = &surfaces[PANEL];
    if (!s->bits) return;
    GdiFlush();
    shown_zoom = zoom;
    if (shown && zoom > 0.5) whole(shown, turns);
    draw(shown, s->bits, s->width, s->height, (Part){ x, y, w, h }, left, top, zoom, back);
}

// A quarter turn to the right or to the left.
void wb_photo_turn(bool right) {
    if (!shown || !shown->levels) return;
    whole(shown, turns);
    Level l = upright(shown->level[0], right ? 6 : 8);
    if (!l.px) return;
    free(shown->level[0].px);
    shown->level[0] = l;
    add_levels(shown);
    turns = (turns + (right ? 1 : 3)) % 4;
}

// ---------------------------------------------------------------- what is done with one

static bool give(UINT format, HGLOBAL memory) {
    if (memory && SetClipboardData(format, memory)) return true;
    if (memory) GlobalFree(memory);
    return false;
}

// The file for programs that take files, and its pixels for those that take a picture.
static HRESULT copy(const wchar_t *path) {
    if (!OpenClipboard(window)) return HRESULT_FROM_WIN32(GetLastError());
    EmptyClipboard();
    size_t bytes = (wcslen(path) + 2) * sizeof(wchar_t);
    HGLOBAL files = GlobalAlloc(GMEM_MOVEABLE | GMEM_ZEROINIT, sizeof(DROPFILES) + bytes);
    bool ok = files;
    if (files) {
        DROPFILES *d = GlobalLock(files);
        *d = (DROPFILES){ .pFiles = sizeof *d, .fWide = TRUE };
        wcscpy((wchar_t *)(d + 1), path);
        GlobalUnlock(files);
        ok = give(CF_HDROP, files);
    }
    if (shown && shown->levels) {
        whole(shown, turns);
        Level l = shown->level[0];
        HGLOBAL image = GlobalAlloc(GMEM_MOVEABLE, sizeof(BITMAPINFOHEADER) + (size_t)l.w * (size_t)l.h * 4);
        if (image) {
            BITMAPINFOHEADER *b = GlobalLock(image);
            *b = (BITMAPINFOHEADER){ sizeof *b, l.w, l.h, 1, 32, BI_RGB };
            uint32_t *d = (uint32_t *)(b + 1);
            for (int y = l.h - 1; y >= 0; y--) for (int x = 0; x < l.w; x++) *d++ = over(l.px[(size_t)y * (size_t)l.w + x], 0xFFFFFFFF);
            GlobalUnlock(image);
            give(CF_DIB, image);
        }
    }
    CloseClipboard();
    return ok ? S_OK : E_OUTOFMEMORY;
}

static HRESULT background(const wchar_t *path) {
    if (!FindWindowW(L"Progman", nullptr)) { // without Explorer's desktop there is nobody to ask: Hall's reads the setting itself
        const wchar_t *key = L"Control Panel\\Desktop";
        LSTATUS r = RegSetKeyValueW(HKEY_CURRENT_USER, key, L"WallPaper", REG_SZ, path, (DWORD)(wcslen(path) + 1) * 2);
        RegDeleteKeyValueW(HKEY_CURRENT_USER, key, L"TranscodedImageCount"); // the pictures of single screens
        SendNotifyMessageW(HWND_BROADCAST, WM_SETTINGCHANGE, SPI_SETDESKWALLPAPER, 0);
        return HRESULT_FROM_WIN32(r);
    }
    IDesktopWallpaper *w = nullptr;
    HRESULT r = CoCreateInstance(&CLSID_DesktopWallpaper, nullptr, CLSCTX_ALL, &IID_IDesktopWallpaper, (void **)&w);
    if (FAILED(r)) return r;
    r = IDesktopWallpaper_SetWallpaper(w, nullptr, path);
    IDesktopWallpaper_Release(w);
    return r;
}

// To the Recycle Bin. Not when another file has taken the name since: the user has not seen that one.
static HRESULT discard(const wchar_t *path) {
    ROOM(list, LONGEST_PATH + 1);
    Stamp s;
    if (!shown || !stamp_of(path, &s, nullptr) || !same(&s, &shown->stamp)) return S_FALSE;
    wcscpy(list, path);
    list[wcslen(path) + 1] = 0; // the list ends with an empty name
    SHFILEOPSTRUCTW op = { .hwnd = window, .wFunc = FO_DELETE, .pFrom = list, .fFlags = FOF_ALLOWUNDO };
    int code = SHFileOperationW(&op);
    return op.fAnyOperationsAborted ? E_ABORT : code ? E_FAIL : S_OK;
}

// 0 copy, 1 print, 2 background of the desktop, 3 Recycle Bin. 0 when it is done, 1 when the file is not the one on the screen any more.
int32_t wb_photo_do(int32_t i, int32_t what) {
    ROOM(path, LONGEST_PATH);
    if (!path_at(i, path)) return E_FAIL;
    if (what == 0) return copy(path);
    if (what == 2) return background(path);
    if (what == 3) return discard(path);
    SHELLEXECUTEINFOW run = { .cbSize = sizeof run, .hwnd = window, .lpVerb = L"print", .lpFile = path, .nShow = SW_SHOWNORMAL };
    return ShellExecuteExW(&run) ? S_OK : HRESULT_FROM_WIN32(GetLastError());
}

// ---------------------------------------------------------------- the window

// The picture alone on its monitor, or back.
void wb_photo_full(bool on) {
    if (on == full) return;
    full = on;
    if (on) {
        MONITORINFO m = { .cbSize = sizeof m };
        place_before.length = sizeof place_before;
        GetWindowPlacement(window, &place_before);
        GetMonitorInfoW(MonitorFromWindow(window, MONITOR_DEFAULTTONEAREST), &m);
        RECT r = m.rcMonitor;
        style_before = GetWindowLongW(window, GWL_STYLE);
        SetWindowLongW(window, GWL_STYLE, style_before & ~(LONG)(WS_OVERLAPPEDWINDOW | WS_MAXIMIZE));
        SetWindowPos(window, HWND_TOP, r.left, r.top, r.right - r.left, r.bottom - r.top, SWP_FRAMECHANGED | SWP_NOOWNERZORDER);
    } else {
        SetWindowLongW(window, GWL_STYLE, style_before);
        SetWindowPlacement(window, &place_before);
        SetWindowPos(window, nullptr, 0, 0, 0, 0, SWP_FRAMECHANGED | SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER | SWP_NOOWNERZORDER);
    }
}

// The screen stays on while pictures follow each other.
void wb_photo_awake(bool on) { SetThreadExecutionState(ES_CONTINUOUS | (on ? ES_DISPLAY_REQUIRED : 0)); }

void wb_photo_pointer(bool on) {
    hide_pointer = !on;
    POINT p;
    if (GetCursorPos(&p) && WindowFromPoint(p) == window) SetCursor(on ? LoadCursorW(nullptr, IDC_ARROW) : nullptr);
}

static bool before(MSG *m) {
    if (m->message != WM_KEYDOWN || GetKeyState(VK_MENU) < 0) return false;
    int key = (int)m->wParam, held = (GetKeyState(VK_CONTROL) < 0 ? CONTROL : 0) | (GetKeyState(VK_SHIFT) < 0 ? SHIFT : 0);
    if (key == VK_ADD) key = VK_OEM_PLUS;
    if (key == VK_SUBTRACT) key = VK_OEM_MINUS;
    bool once = key == VK_DELETE || key == 'R' || key == 'P'; // not again while the key is held
    if (once && m->lParam & 1 << 30) return true;
    emit(EV_KEY, PANEL, key, 0, held);
    return true;
}

static bool message(UINT m, WPARAM wp, LPARAM lp) {
    static LONG when;
    static POINT where;
    switch (m) {
    case READY: {
        Picture *p = (Picture *)lp;
        if ((LONG)wp != turn_of) { picture_free(p); return true; }
        picture_free(shown);
        shown = p;
        turns = 0;
        if (p->moving) SetTimer(window, FRAME_TIMER, p->delay, nullptr);
        emit(EV_READY, PANEL, p->levels ? p->level[0].w : 0, p->levels ? p->level[0].h : 0, p->error);
        return true;
    }
    case WM_TIMER:
        if (wp != FRAME_TIMER) return false;
        stop_moving();
        if (shown && shown->moving && (shown->delay = step(shown->moving)) && take_canvas(shown, turns)) {
            SetTimer(window, FRAME_TIMER, shown->delay, nullptr);
            emit(EV_TEXT, PANEL, 0, 0, 0);
        }
        return true;
    case WM_DROPFILES:
        DragQueryFileW((HDROP)wp, 0, dropped, LONGEST_PATH);
        DragFinish((HDROP)wp);
        emit(EV_PICK, PANEL, 0, 0, 0);
        return true;
    case WM_LBUTTONDOWN: {
        POINT p = { (short)LOWORD(lp), (short)HIWORD(lp) };
        LONG now = GetMessageTime();
        bool twice = when && now - when <= (LONG)GetDoubleClickTime() && abs(p.x - where.x) <= GetSystemMetrics(SM_CXDOUBLECLK) && abs(p.y - where.y) <= GetSystemMetrics(SM_CYDOUBLECLK);
        when = twice ? 0 : now;
        where = p;
        if (!twice) return false;
        emit(EV_ENTER, PANEL, p.x, p.y, 0);
        return true;
    }
    case WM_CAPTURECHANGED: // another window took the mouse in the middle of a drag
        if (GetKeyState(VK_LBUTTON) < 0) emit(EV_BLUR, PANEL, 0, 0, 0);
        return false;
    case WM_SETCURSOR:
        if (!hide_pointer || LOWORD(lp) != HTCLIENT) return false;
        SetCursor(nullptr);
        return true;
    }
    return false;
}

static bool field_message(int, UINT, WPARAM) { return false; }

static void rest(void) { if (shown) part_only(shown, shown_zoom); }

void wb_photo_start(const BarInfo *at) {
    buffers();
    at_rest = rest;
    frame_make(&(Frame){ PHOTO_CLASS, L"Hall.Photo", SIID_IMAGEFILES, 1280, 800, 420, 320, before, message, field_message }, at);
    DragAcceptFiles(window, TRUE);
    CloseHandle((HANDLE)_beginthreadex(nullptr, 0, reader, nullptr, 0, nullptr));
}

void wb_photo_open(bool maximized) {
    frame_open(maximized);
    SetFocus(window);
}
