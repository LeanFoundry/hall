// The fast way to fill a box, compared pixel by pixel with the plain formula. Then the names of the places in the left pane of Files, the id of a window, and the Windows key pressed alone.
#include "../host.c"

static uint32_t plain[64 * 48], made[64 * 48];

static void plain_fill(int x, int y, int w, int h, int radius, uint32_t color) {
    float r = (float)radius;
    for (int j = max(y, 0); j < min(y + h, 48); j++) for (int i = max(x, 0); i < min(x + w, 64); i++) {
        float px = (float)(i - x) + 0.5f, py = (float)(j - y) + 0.5f;
        float dx = fmaxf(r - px, px - ((float)w - r)), dy = fmaxf(r - py, py - ((float)h - r));
        float cover = dx > 0 && dy > 0 ? fminf(fmaxf(r - sqrtf(dx * dx + dy * dy) + 0.5f, 0), 1) : 1;
        uint32_t *p = &plain[j * 64 + i];
        *p = mix(*p, color, (uint32_t)((float)(color >> 24) * cover + 0.5f));
    }
}

size_t wb_files_name(const uint8_t *place, size_t len, uint8_t *out, size_t cap);
int32_t wb_windows(void);
size_t wb_window_text(int64_t window, int32_t field, uint8_t *out, size_t cap);

static bool before(MSG *) { return false; }
static bool message(UINT, WPARAM, LPARAM) { return false; }
static bool field_message(int, UINT, WPARAM) { return false; }

int main(void) {
    static const int boxes[][5] = { { 0, 0, 64, 48, 0 }, { 5, 4, 40, 30, 8 }, { -6, -5, 30, 20, 6 }, { 50, 40, 30, 30, 10 }, { 3, 3, 9, 9, 5 }, { 10, 10, 1, 20, 0 }, { 70, 0, 5, 5, 0 } };
    static const uint32_t colors[] = { 0xFF0078D4, 0x800078D4, 0x10FFFFFF, 0x00FFFFFF };
    int failed = 0, checks = 0;
    surfaces[PANEL] = (Surface){ .bits = made, .width = 64, .height = 48 };
    for (int b = 0; b < 7; b++) for (int c = 0; c < 4; c++) {
        for (int i = 0; i < 64 * 48; i++) plain[i] = made[i] = (uint32_t)i * 2654435761u >> 8;
        plain_fill(boxes[b][0], boxes[b][1], boxes[b][2], boxes[b][3], boxes[b][4], colors[c]);
        wb_fill(PANEL, boxes[b][0], boxes[b][1], boxes[b][2], boxes[b][3], boxes[b][4], colors[c]);
        checks++;
        if (memcmp(plain, made, sizeof plain)) { failed++; printf("FAILED box %d, color %08X\n", b, colors[c]); }
    }
    // Files leaves out a place without a name, as Linux is on a PC without WSL.
    static const char *places[] = { "::{20D04FE0-3AEA-1069-A2D8-08002B30309D}", "::{F02C1A0D-BE21-4350-88B0-7367FC96EF3C}", "::{11111111-2222-3333-4444-555555555555}" };
    CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    for (int i = 0; i < 3; i++) {
        uint8_t name[256];
        size_t n = wb_files_name((const uint8_t *)places[i], strlen(places[i]), name, sizeof name);
        checks++;
        if ((n > 0) != (i < 2)) { failed++; printf("FAILED name of %s: %zu bytes\n", places[i], n); }
    }
    // The bar starts one more window by the id it reads from an open one.
    uint8_t id[64];
    frame_make(&(Frame){ L"HallTest", L"Hall.Files", SIID_FOLDER, 200, 100, 100, 100, before, message, field_message }, &(BarInfo){});
    SetWindowPos(window, HWND_BOTTOM, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE | SWP_SHOWWINDOW);
    wb_windows();
    size_t n = wb_window_text((int64_t)(intptr_t)window, 1, id, sizeof id);
    checks++;
    if (n != 10 || memcmp(id, "Hall.Files", 10)) { failed++; printf("FAILED id of a window: %.*s\n", (int)n, id); }
    // A window keeps its size to the eye when the scale of the screen has changed.
    static const struct { BarInfo was; int now; BarInfo is; } fits[] = {
        { { 400, 300, 1720, 1300, 200 }, 100, { 400, 300, 860, 650 } },
        { { 400, 300, 860, 400, -100 }, 150, { 400, 300, 1290, 600 } },    // maximized: the size it goes back to
        { { 1000, 600, 1000, 700, 100 }, 200, { 0, 0, 1920, 1040 } },      // larger than the screen
        { { -8, 500, 900, 600, 100 }, 100, { -8, 500, 900, 600 } },        // nothing changed: left as the user put it
        { { 300, 300, 1439, 1480, 1 }, 100, { 300, 0, 1439, 1040 } },      // kept by v0.1.0, without the scale
    };
    for (size_t i = 0; i < sizeof fits / sizeof *fits; i++) {
        BarInfo got = fit_place(fits[i].was, (RECT){ 0, 0, 1920, 1040 }, fits[i].now), want = fits[i].is;
        checks++;
        if (got.x != want.x || got.y != want.y || got.width != want.width || got.height != want.height) { failed++; printf("FAILED place %zu: %d %d %d %d\n", i, got.x, got.y, got.width, got.height); }
    }
    // Start opens when the Windows key goes up, unless another key came in between or was held before.
    static const struct { bool start, down, fresh, opens; } keys[] = {
        { 1, 1, 1, 0 }, { 1, 1, 0, 0 }, { 1, 0, 0, 1 },                 // alone, held long enough to repeat
        { 1, 1, 1, 0 }, { 0, 1, 0, 0 }, { 0, 0, 0, 0 }, { 1, 0, 0, 0 }, // Win+E
        { 1, 1, 0, 0 }, { 1, 0, 0, 0 },                                 // Ctrl held before
        { 1, 1, 1, 0 }, { 0, 1, 0, 0 }, { 1, 1, 1, 0 }, { 1, 0, 0, 1 }, // Win+L, whose release nobody saw, then alone
        { 0, 1, 0, 0 }, { 1, 1, 1, 0 }, { 0, 0, 0, 0 }, { 1, 0, 0, 1 }, // the last letter typed comes up late
    };
    for (size_t i = 0; i < sizeof keys / sizeof *keys; i++) {
        checks++;
        if (lone_key(keys[i].start, keys[i].down, keys[i].fresh) != keys[i].opens) { failed++; printf("FAILED key %zu\n", i); }
    }
    // Other programs hold some of the Win+F keys.
    bool mine = RegisterHotKey(nullptr, 1, MOD_WIN, VK_F24);
    int key = start_hotkey(window);
    checks++;
    if (key < VK_F13 || key >= VK_F24) { failed++; printf("FAILED key for Start: %d\n", key); }
    if (mine) UnregisterHotKey(nullptr, 1);
    printf("%d checks, %d failed\n", checks, failed);
    return failed != 0;
}
