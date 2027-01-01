// The list of copied texts, with Windows' switch on a registry key of its own. Leaves the clipboard alone.
#define SWITCH L"Software\\HallTestClips"
#include "../clips.c"

static int failed, checks;
static void check(bool ok, const char *what) { checks++; if (!ok) { failed++; printf("FAILED %s\n", what); } }

static bool is(int i, const char *want) {
    uint8_t out[400];
    size_t n = wb_clip(i, out, sizeof out);
    return n == strlen(want) && !memcmp(out, want, n);
}

int main(void) {
    RegDeleteTreeW(HKEY_CURRENT_USER, SWITCH);
    check(!wb_clips_on(-1), "off until the user wants it");
    check(wb_clips_on(1) && wb_clips_on(-1), "on");
    check(!wb_clips_on(0), "off");

    remember(L"");
    check(wb_clips() == 0, "nothing for no text");
    remember(L"one");
    remember(L"  two\r\n\tlines  ");
    check(wb_clips() == 2 && is(0, "two lines "), "the newest first, in one line");
    remember(L"one");
    check(wb_clips() == 2 && is(0, "one") && !wcscmp(clips[1], L"  two\r\n\tlines  "), "copied again it moves up, and the whole text stays");
    for (int i = 0; i < 40; i++) {
        wchar_t t[20];
        swprintf(t, 20, L"text %d", i);
        remember(t);
    }
    check(wb_clips() == MOST && is(0, "text 39") && is(MOST - 1, "text 15"), "the oldest go");
    wchar_t *huge = text_room(LONGEST + 2);
    wmemset(huge, L'x', LONGEST + 1);
    remember(huge);
    check(is(0, "text 39"), "a huge text is not kept");
    // Switched off, nothing of it stays.
    clips_changed();
    check(wb_clips() == 0, "gone when the switch is off");
    RegDeleteTreeW(HKEY_CURRENT_USER, SWITCH);
    printf("%d checks, %d failed\n", checks, failed);
    return failed != 0;
}
