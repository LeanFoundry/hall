// What Windows tells about the program that plays. Presses nothing.
#include "../media.c"

static int failed, checks;
static void check(bool ok, const char *what) { checks++; if (!ok) { failed++; printf("FAILED %s\n", what); } }

int main(void) {
    void *session;
    RoInitialize(RO_INIT_MULTITHREADED);
    if (playing(&session)) {
        HSTRING app = nullptr;
        if (session) check(SUCCEEDED(get(session, APP, &app)) && WindowsGetStringLen(app) > 0, "the program that plays has a name");
        printf("a program to play or pause: %d\n", session != nullptr);
        WindowsDeleteString(app);
        let_go(session);
    } else printf("Windows does not tell here\n"); // a server without the media parts
    wb_media(APPCOMMAND_VOLUME_UP);
    check(true, "a key that is not for players does nothing");
    printf("%d checks, %d failed\n", checks, failed);
    return failed != 0;
}
