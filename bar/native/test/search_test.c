// The question that Files asks the search program: both ends of it in this process, on a folder made here.
#define SEARCH_CLASS L"HallTestAsk" // never the search program in use
#include "../search.c"

static int failed, checks;
static void check(bool ok, const char *what) { checks++; if (!ok) { failed++; printf("FAILED %s\n", what); } }

static wchar_t base[MAX_PATH];
static uint8_t got[BELOW_ROOM];

static wchar_t *at(const wchar_t *name) {
    static wchar_t path[2][MAX_PATH];
    static int n;
    wchar_t *p = path[n++ % 2];
    swprintf(p, MAX_PATH, L"%ls\\%ls", base, name);
    return p;
}

static void file(const wchar_t *name) { CloseHandle(CreateFileW(at(name), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, 0, nullptr)); }

static LRESULT CALLBACK files_side(HWND h, UINT m, WPARAM wp, LPARAM lp) {
    if (m == WM_COPYDATA) { below_take((const COPYDATASTRUCT *)lp); return 0; }
    return DefWindowProcW(h, m, wp, lp);
}

// The answer to `words` in `folder`, without `base` in front of each path.
static const char *ask(HWND me, const wchar_t *folder, const char *words, int *state) {
    static char out[BELOW_ROOM];
    char start[MAX_PATH * 3];
    size_t n = below_ask(me, folder, (const uint8_t *)words, strlen(words), got, sizeof got, state), to = 0;
    size_t skip = narrow(base, (uint8_t *)start, sizeof start) + 1;
    for (size_t i = 0; i < n; i++) {
        if (!i || got[i - 1] == '\n') i += skip;
        if (i < n) out[to++] = (char)got[i];
    }
    out[to] = 0;
    return out;
}

int main(void) {
    int state = -1;
    wchar_t temp[MAX_PATH];
    GetTempPathW(MAX_PATH, temp);
    GetLongPathNameW(temp, temp, MAX_PATH);
    swprintf(base, MAX_PATH, L"%lshall-search-%lu", temp, GetCurrentProcessId());
    static const wchar_t *const folders[] = { L"", L"Iso", L"Iso\\Linux", L"Iso\\Linux\\Old iso", L"Isolated" };
    static const wchar_t *const names[] = { L"Iso\\top.iso", L"Iso\\Linux\\Debian.iso", L"Iso\\Linux\\D\u00e9j\u00e0 vu.iso", L"Iso\\Linux\\notes.txt", L"Isolated\\other.iso" };
    for (int i = 0; i < 5; i++) CreateDirectoryW(at(folders[i]), nullptr);
    for (int i = 0; i < 5; i++) file(names[i]);

    WNDCLASSW kind = { .lpfnWndProc = files_side, .lpszClassName = L"HallTestAsker" };
    RegisterClassW(&kind);
    HWND me = CreateWindowExW(0, kind.lpszClassName, L"", 0, 0, 0, 0, 0, HWND_MESSAGE, nullptr, nullptr, nullptr);
    ask(me, at(L"Iso"), "iso", &state);
    check(state == 2, "no search program");

    kind = (WNDCLASSW){ .lpfnWndProc = search_proc, .lpszClassName = SEARCH_CLASS };
    RegisterClassW(&kind);
    HWND search = CreateWindowExW(0, SEARCH_CLASS, L"", WS_POPUP, 0, 0, 0, 0, nullptr, nullptr, nullptr, nullptr);
    const wchar_t *roots[] = { base, nullptr };
    index_start(roots);
    do Sleep(50); while (index_busy());

    const char *all = ask(me, at(L"Iso"), "iso", &state);
    check(state == 0, "searched");
    check(strstr(all, "Iso\\Linux\\Debian.iso\n"), "a file in a subfolder");
    check(strstr(all, "Iso\\Linux\\D\xC3\xA9j\xC3\xA0 vu.iso\n"), "a name with accents");
    check(strstr(all, "Iso\\Linux\\Old iso\\\n"), "a folder ends with a backslash");
    check(!strstr(all, "top.iso"), "what lies in the folder itself is in the list already");
    check(!strstr(all, "other.iso"), "a folder whose name only begins the same");
    check(!strcmp(ask(me, at(L"iso\\"), "debian iso", &state), "Iso\\Linux\\Debian.iso\n"), "every word, and the folder in other letters");
    check(!*ask(me, at(L"Iso"), "nothing like it", &state) && state == 0, "nothing found");
    ask(me, at(L"Missing"), "iso", &state);
    check(state == 3, "a folder that is not listed");
    ask(me, L"Q:\\elsewhere", "iso", &state);
    check(state == 3, "a drive that is not listed");

    wchar_t n[64];
    for (int i = 0; i < 300; i++) { swprintf(n, 64, L"Iso\\Linux\\many%d.tmp", i); file(n); }
    int lines = 0;
    for (int tries = 0; tries < 100 && lines < BELOW_MOST; tries++) {
        lines = 0;
        for (const char *c = ask(me, at(L"Iso"), "many", &state); *c; c++) lines += *c == '\n';
        Sleep(20);
    }
    check(lines == BELOW_MOST, "no more than the most");

    DestroyWindow(search);
    for (int i = 0; i < 300; i++) { swprintf(n, 64, L"Iso\\Linux\\many%d.tmp", i); DeleteFileW(at(n)); }
    for (int i = 4; i >= 0; i--) DeleteFileW(at(names[i]));
    for (int i = 4; i > 0; i--) RemoveDirectoryW(at(folders[i]));
    RemoveDirectoryW(base); // the index may still watch it; then it goes when this process ends
    printf("%d checks, %d failed\n", checks, failed);
    return failed != 0;
}
