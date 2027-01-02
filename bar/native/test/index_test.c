// Checks the file index on a folder of its own, or (with "drives") measures it on the real drives.
// Usage: index_test <empty folder> | index_test - drives [words]
#include "../index.h"

static int failed;
static wchar_t base[MAX_PATH];

static wchar_t *at(const wchar_t *name) {
    static wchar_t path[4][MAX_PATH];
    static int n;
    wchar_t *p = path[n++ % 4];
    swprintf(p, MAX_PATH, L"%ls\\%ls", base, name);
    return p;
}

static void file(const wchar_t *name) {
    HANDLE h = CreateFileW(at(name), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, 0, nullptr);
    if (h == INVALID_HANDLE_VALUE) { printf("cannot create %ls\n", name); failed++; return; }
    CloseHandle(h);
}

// Within 3 s the first result becomes `want`, relative to the base folder ("" for none).
static void expect(const char *words, const wchar_t *want) {
    uint32_t ids[4];
    wchar_t got[MAX_PATH] = L"";
    uint8_t flags;
    for (int i = 0; i < 150; i++) {
        int n = index_find(-1, words, ids, 4);
        got[0] = 0;
        if (n) index_path(ids[0], got, MAX_PATH, &flags);
        if (n ? !wcscmp(got, at(want)) : !*want) { printf("ok      %s\n", words); return; }
        Sleep(20);
    }
    printf("FAILED  %s: wanted '%ls', got '%ls'\n", words, want, got);
    failed++;
}

static int drives(const char *words) {
    ULONGLONG from = GetTickCount64();
    index_start_drives();
    do Sleep(100); while (index_busy() && GetTickCount64() - from < 50000);
    printf("%u names in %.1f s, still busy: %d\n", index_count(), (double)(GetTickCount64() - from) / 1000, index_busy());
    LARGE_INTEGER a, b, f;
    QueryPerformanceFrequency(&f);
    uint32_t ids[50];
    const char *list[] = { "a", "blood", "read me", "zzqx", words };
    for (int i = 0; i < 5; i++) {
        QueryPerformanceCounter(&a);
        int n = index_find(-1, list[i], ids, 50);
        QueryPerformanceCounter(&b);
        printf("%5.1f ms  %2d found for '%s'\n", (double)(b.QuadPart - a.QuadPart) * 1000 / (double)f.QuadPart, n, list[i]);
    }
    return 0;
}

int wmain(int argc, wchar_t **argv) {
    if (argc < 2) return 2;
    if (argc > 2) {
        char words[200] = "";
        if (argc > 3) WideCharToMultiByte(CP_UTF8, 0, argv[3], -1, words, 200, nullptr, nullptr);
        return drives(words);
    }
    lstrcpynW(base, argv[1], MAX_PATH);
    CreateDirectoryW(at(L"One"), nullptr);
    CreateDirectoryW(at(L"One\\Deep"), nullptr);
    CreateDirectoryW(at(L"node_modules"), nullptr);
    file(L"One\\Deep\\Quarter Report.txt");
    file(L"node_modules\\report");
    file(L"One\\old report.txt");
    file(L"node_modules\\tool.exe");
    file(L"One\\tool.c");
    wchar_t longest[121] = L"lengthy"; // 7 + 113 letters of three bytes each: more than one byte can count
    for (int i = 7; i < 120; i++) longest[i] = L'\u3042';
    wchar_t in_one[140], in_deep[140];
    swprintf(in_one, 140, L"One\\%ls", longest);
    swprintf(in_deep, 140, L"One\\%ls2", longest);
    file(in_one);
    file(in_deep);
    CreateDirectoryW(at(L"One\\Twin"), nullptr);
    file(L"One\\same.txt");
    file(L"One\\Twin\\same.txt");
    const wchar_t *roots[] = { base, nullptr };
    index_start(roots);
    do Sleep(50); while (index_busy());
    expect("quarter", L"One\\Deep\\Quarter Report.txt");
    expect("txt quarter", L"One\\Deep\\Quarter Report.txt");
    expect("report", L"One\\old report.txt"); // not the one in node_modules, though it fits better
    expect("tool", L"node_modules\\tool.exe"); // a program called by its name
    expect("nothing like it", L"");
    expect("lengthy", in_one);
    expect("2 lengthy", in_deep);
    expect("same", L"One\\same.txt");
    DeleteFileW(at(L"One\\same.txt")); // the same name elsewhere stays
    expect("same", L"One\\Twin\\same.txt");
    file(L"One\\fresh.md");
    expect("fresh", L"One\\fresh.md");
    MoveFileW(at(L"One\\fresh.md"), at(L"One\\stale.md"));
    expect("stale", L"One\\stale.md");
    expect("fresh", L"");
    MoveFileW(at(L"One"), at(L"Two"));
    expect("quarter", L"Two\\Deep\\Quarter Report.txt");
    MoveFileW(at(L"Two\\Deep"), at(L"Moved"));
    expect("quarter", L"Moved\\Quarter Report.txt");
    DeleteFileW(at(L"Two\\stale.md"));
    expect("stale", L"");
    file(L"Two\\stale.md");
    expect("stale", L"Two\\stale.md");
    DeleteFileW(at(L"Moved\\Quarter Report.txt"));
    RemoveDirectoryW(at(L"Moved"));
    expect("quarter", L"");
    CreateDirectoryW(at(L"Moved"), nullptr);
    expect("moved", L"Moved");
    expect("quarter", L"");
    wchar_t n[40];
    for (int i = 0; i < 3000; i++) { swprintf(n, 40, L"Moved\\many%d.tmp", i); file(n); }
    expect("many2999", L"Moved\\many2999.tmp");
    for (int i = 0; i < 3000; i++) { swprintf(n, 40, L"Moved\\many%d.tmp", i); DeleteFileW(at(n)); }
    expect("many", L"");
    printf("failed=%d\n", failed);
    return failed != 0;
}
