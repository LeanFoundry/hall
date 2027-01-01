// The fast way to fill a box, compared pixel by pixel with the plain formula.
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
    printf("%d checks, %d failed\n", checks, failed);
    return failed != 0;
}
