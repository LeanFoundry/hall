// The disk reader on a folder made here. With an argument it reads that drive instead and compares the sum with what Windows says is used.
#include "../disk.c"

// What disk.c uses from the other files.
HWND window;
void frame_make(const Frame *, const BarInfo *) {}
void frame_open(bool) {}
bool as_admin(const wchar_t *) { return false; }
void emit(int, int, int, int, int64_t) {}
size_t narrow(const wchar_t *from, uint8_t *to, size_t cap) {
    int n = (int)wcslen(from);
    return n ? (size_t)WideCharToMultiByte(CP_UTF8, 0, from, n, (char *)to, (int)cap, nullptr, nullptr) : 0;
}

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

static void file(const wchar_t *name, DWORD size) {
    HANDLE h = CreateFileW(at(name), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, 0, nullptr);
    void *data = calloc(1, size + 1);
    DWORD n;
    if (size) { memset(data, 'x', size); WriteFile(h, data, size, &n, nullptr); FlushFileBuffers(h); } // Windows compresses only when it writes to the disk
    free(data);
    CloseHandle(h);
}

// New files in a compressed folder are compressed too, and then take less room than the checks expect.
static bool plain(void) {
    USHORT how = COMPRESSION_FORMAT_NONE;
    DWORD n;
    HANDLE h = CreateFileW(base, GENERIC_READ | GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS, nullptr);
    bool ok = DeviceIoControl(h, FSCTL_SET_COMPRESSION, &how, sizeof how, nullptr, 0, &n, nullptr);
    CloseHandle(h);
    return ok;
}

// Compresses a file the way Windows does its own.
static bool pack(const wchar_t *name) {
    DWORD how[] = { 1, 2, 1, 0, 0 }, n; // version, provider "file"; version, XPRESS4K, flags
    HANDLE h = CreateFileW(at(name), GENERIC_READ | GENERIC_WRITE, FILE_SHARE_READ, nullptr, OPEN_EXISTING, 0, nullptr);
    bool ok = DeviceIoControl(h, 0x9030C /* FSCTL_SET_EXTERNAL_BACKING */, how, sizeof how, nullptr, 0, &n, nullptr);
    if (!ok) printf("error %lu\n", GetLastError());
    CloseHandle(h);
    return ok;
}

static uint32_t kid(uint32_t folder, const char *name) {
    uint8_t t[300];
    int n = wb_disk_kids(folder);
    for (int i = 0; i < n; i++) {
        size_t k = wb_disk_text(kids[i].id, false, t, sizeof t);
        if (k == strlen(name) && !memcmp(t, name, k)) return kids[i].id;
    }
    return 0;
}

static void read_all(const wchar_t *root) {
    current = scan_make(root);
    scan_run(current);
    done = current;
}

int main(int argc, char **argv) {
    if (argc > 1) {
        wchar_t root[] = { (wchar_t)argv[1][0], L':', 0 };
        ULONGLONG start = GetTickCount64();
        read_all(root);
        ULONGLONG end = GetTickCount64();
        DiskInfo d;
        wb_disk_info(&d);
        printf("%c: %lld entries in %llu ms, %lld folders closed, %.1f GB counted, %.1f GB in use\n", argv[1][0], (long long)d.entries, end - start,
            (long long)d.skipped, (double)wb_disk_size(0) / 1073741824, (double)(d.total - d.free) / 1073741824);
        return 0;
    }
    GetCurrentDirectoryW(MAX_PATH - 60, base);
    swprintf(base + wcslen(base), 60, L"\\build\\disk_test_%lu", GetCurrentProcessId());
    CreateDirectoryW(base, nullptr);
    check(plain(), "a folder that does not compress its files");
    CreateDirectoryW(at(L"a"), nullptr);
    CreateDirectoryW(at(L"a\\b"), nullptr);
    CreateDirectoryW(at(L"system"), nullptr);
    CreateDirectoryW(at(L"many"), nullptr);
    file(L"a\\one.bin", 1 << 20);
    file(L"a\\b\\two.bin", 2 << 20);
    file(L"\x00fc\x4e2d.bin", 3 << 20);
    file(L"nothing.bin", 0);
    file(L"system\\packed.bin", 4 << 20);
    check(pack(L"system\\packed.bin"), "Windows can compress a file as it does its own");
    DWORD packed = GetCompressedFileSizeW(at(L"system\\packed.bin"), nullptr);
    bool linked = CreateHardLinkW(at(L"a\\again.bin"), at(L"a\\one.bin"), nullptr);
    for (int i = 0; i < 2000; i++) {
        wchar_t name[40];
        swprintf(name, 40, L"many\\file number %d.txt", i);
        file(name, 0);
    }

    read_all(base);
    check(linked, "a hard link can be made");
    if (wb_disk_size(kid(0, "a")) != 3 << 20) { // what Windows listed, to find out why
        uint32_t a = kid(0, "a");
        for (int i = 0, n = wb_disk_kids(a); i < n; i++) {
            uint8_t name[300];
            size_t k = wb_disk_text(kids[i].id, false, name, sizeof name);
            printf("a\\%.*s: %lld\n", (int)k, name, (long long)kids[i].size);
        }
    }
    check(wb_disk_size(0) == (6 << 20) + packed, "the sum, with the hard link counted once");
    check(packed && packed < 1 << 20 && wb_disk_size(kid(0, "system")) == packed, "a file that Windows keeps compressed has its real size");
    check(wb_disk_size(kid(0, "a")) == 3 << 20, "a folder has what is in the folders below it");
    check(wb_disk_kids(0) == 5, "five entries");
    check(kids[0].size == 3 << 20 && kids[1].size == 3 << 20 && kids[4].size == 0, "the largest first");
    check(kid(0, "\xc3\xbc\xe4\xb8\xad.bin"), "a name that is not English");
    check(wb_disk_kids(kid(0, "many")) == 2000, "a folder larger than one buffer");
    check(wb_disk_kids(kid(0, "many")) && wb_disk_kids(kids[0].id) == 0, "a file has no entries");
    uint8_t path[1000], want[1000];
    size_t n = wb_disk_text(kid(kid(kid(0, "a"), "b"), "two.bin"), true, path, sizeof path);
    size_t w = narrow(at(L"a\\b\\two.bin"), want, sizeof want);
    check(n == w && !memcmp(path, want, n), "the whole path");
    DiskInfo d;
    wb_disk_info(&d);
    check(d.entries == 2010 && !d.skipped && d.total > d.free, "the numbers below the map");

    // A file with several names, met in both orders: the name nearest to the top gets the size, then always the same one.
    for (int turn = 0; turn < 2; turn++) {
        Scan *s = scan_make(base);
        s->numbers = true;
        const char *names = "folderaabb";
        Found folder = { .name = 0, .length = 6, .folder = true }, a = { 100, 7, 6, 2, false, false }, b = { 100, 7, 8, 2, false, false };
        add(s, 0, &folder, names);             // 1
        add(s, 1, turn ? &a : &b, names);      // 2
        add(s, 1, turn ? &b : &a, names);      // 3
        check(node(s, turn ? 2 : 3)->size == 100 && node(s, turn ? 3 : 2)->size == 0, "the same name gets the size in any order");
        add(s, 0, &b, names);                  // 4
        check(node(s, 4)->size == 100 && !node(s, 2)->size && !node(s, 3)->size, "the name nearest to the top gets the size");
        add(s, 1, &a, names);                  // 5
        check(node(s, 4)->size == 100 && !node(s, 5)->size, "and keeps it");
        scan_free(s);
    }

    // Windows may list a name of such a file with an old size.
    for (int turn = 0; turn < 2; turn++) {
        Scan *s = scan_make(base);
        s->numbers = true;
        Found old = { 0, 7, 0, 1, false, false }, right = { 100, 7, 1, 1, false, false };
        add(s, 0, turn ? &old : &right, "ab"); // 1
        add(s, 0, turn ? &right : &old, "ab"); // 2
        check(node(s, 1)->size + node(s, 2)->size == 100, "an old size does not hide the right one");
        scan_free(s);
    }

    Scan *stopped = scan_make(base);
    stopped->cancelled = true;
    scan_run(stopped);
    check(stopped->count == 1, "a stopped scan ends at once");
    scan_free(stopped);
    scan_free(done);
    done = nullptr;
    wcscat(base, L"\\not there");
    read_all(base);
    check(done->skipped == 1 && !wb_disk_size(0), "a folder that cannot be read is counted as skipped");
    *wcsrchr(base, L'\\') = 0;

    for (int i = 0; i < 2000; i++) {
        wchar_t name[40];
        swprintf(name, 40, L"many\\file number %d.txt", i);
        DeleteFileW(at(name));
    }
    DeleteFileW(at(L"system\\packed.bin"));
    DeleteFileW(at(L"a\\one.bin")); DeleteFileW(at(L"a\\again.bin")); DeleteFileW(at(L"a\\b\\two.bin"));
    DeleteFileW(at(L"\x00fc\x4e2d.bin")); DeleteFileW(at(L"nothing.bin"));
    RemoveDirectoryW(at(L"a\\b")); RemoveDirectoryW(at(L"a")); RemoveDirectoryW(at(L"system")); RemoveDirectoryW(at(L"many"));
    check(RemoveDirectoryW(base), "the test cleans up");
    printf("%d checks, %d failed\n", checks, failed);
    return failed != 0;
}
