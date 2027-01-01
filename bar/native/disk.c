// Disk usage: lists every folder of a drive with the user's own rights and adds the sizes up. WinRust's wiztree reads the NTFS tables
// as administrator instead; here only the folders that are closed to the user need that.
#include "host.h"
#include <process.h>

#ifndef DISK_CLASS
#define DISK_CLASS L"HallDisk"
#endif

enum { READERS = 6, LONGEST_PATH = 32768, BUFFER = 1 << 16, MAX_FOUND = BUFFER / 104 + 1, MOST_NODES = 1 << 25, READY = WM_APP + 1 };
#define MOST_NAMES ((size_t)1 << 30)

// `first` and `next` chain the entries of a folder; 0 ends the chain, as the root is in none.
typedef struct { int64_t size; uint32_t parent, name, first, next; uint16_t length; bool folder; } Node;
typedef struct { uint64_t number; uint32_t id; } Link; // a file by its number on the drive, and the entry that has its size
typedef struct { size_t backed; void *base; } Store; // address space for the most there can be, memory as it grows

typedef struct {
    wchar_t root[MAX_PATH];
    Store nodes, names, folders;  // `folders` are still to be listed
    uint32_t count, waiting, working, skipped;
    size_t names_end;
    Link *linked;                 // the files counted so far: a second name adds nothing
    uint32_t linked_size, linked_count;
    bool numbers;                 // the drive numbers its files
    volatile bool cancelled;
    SRWLOCK lock;
    CONDITION_VARIABLE more;
} Scan;

typedef struct { int64_t size; uint64_t number; uint32_t name; uint16_t length; bool folder, enter; } Found;
typedef struct { int64_t entries, skipped, total, free; } DiskInfo;
typedef struct { int64_t size; uint32_t id; int32_t folder; } DiskItem;

static Scan *current, *done; // the newest one, and the one on the screen
static DiskItem *kids;
static size_t kids_room;

static Node *node(const Scan *s, uint32_t id) { return (Node *)s->nodes.base + id; }

static void back(Store *s, size_t need) {
    if (need <= s->backed) return;
    size_t size = (need + (1 << 20)) & ~(size_t)0xFFFF;
    if (!VirtualAlloc((char *)s->base + s->backed, size - s->backed, MEM_COMMIT, PAGE_READWRITE)) ExitProcess(3);
    s->backed = size;
}

static Store reserve(size_t most) {
    Store s = { 0, VirtualAlloc(nullptr, most + (1 << 21), MEM_RESERVE, PAGE_READWRITE) };
    if (!s.base) ExitProcess(3);
    return s;
}

static void scan_free(Scan *s) {
    if (!s) return;
    VirtualFree(s->nodes.base, 0, MEM_RELEASE);
    VirtualFree(s->names.base, 0, MEM_RELEASE);
    VirtualFree(s->folders.base, 0, MEM_RELEASE);
    free(s->linked);
    free(s);
}

static Link *place_of(Link *in, uint32_t size, uint64_t number) {
    uint32_t k = (uint32_t)(number * 0x9E3779B97F4A7C15ull >> 32) & (size - 1);
    while (in[k].number && in[k].number != number) k = (k + 1) & (size - 1);
    return &in[k];
}

static int depth(const Scan *s, uint32_t id) { int n = 0; for (; id; id = node(s, id)->parent) n++; return n; }

// Which of a file's names gets its size: the one nearest to the top, as in System32 and not in WinSxS. Otherwise the names decide,
// from the last part up, so that it is the same one however the threads met them.
static bool better(const Scan *s, uint32_t a, uint32_t b) {
    int x = depth(s, a), y = depth(s, b);
    if (x != y) return x < y;
    for (; a != b; a = node(s, a)->parent, b = node(s, b)->parent) {
        const Node *p = node(s, a), *q = node(s, b);
        int order = memcmp((char *)s->names.base + p->name, (char *)s->names.base + q->name, min(p->length, q->length));
        if (!order) order = p->length - q->length;
        if (order) return order < 0;
    }
    return false;
}

// Gives the size of a file with several names to one of them.
static void count_once(Scan *s, uint32_t id, uint64_t number) {
    if (!s->numbers || !number) return;
    if (s->linked_count * 2 >= s->linked_size) {
        uint32_t size = s->linked_size ? s->linked_size * 2 : 1 << 16;
        Link *larger = calloc(size, sizeof *larger);
        if (!larger) ExitProcess(3);
        for (uint32_t i = 0; i < s->linked_size; i++) if (s->linked[i].number) *place_of(larger, size, s->linked[i].number) = s->linked[i];
        free(s->linked);
        s->linked = larger;
        s->linked_size = size;
    }
    Link *l = place_of(s->linked, s->linked_size, number);
    if (!l->number) {
        *l = (Link){ number, id };
        s->linked_count++;
        return;
    }
    // Windows brings the size in a folder's list up to date only for the name through which the file was written.
    int64_t size = max(node(s, l->id)->size, node(s, id)->size);
    uint32_t other = id;
    if (better(s, id, l->id)) { other = l->id; l->id = id; }
    node(s, other)->size = 0;
    node(s, l->id)->size = size;
}

static int path_of(const Scan *s, uint32_t id, wchar_t *out, int cap) {
    uint32_t chain[512];
    int n = 0, at = (int)wcslen(s->root);
    for (uint32_t i = id; i; i = node(s, i)->parent) {
        if (n == 512) return 0;
        chain[n++] = i;
    }
    if (at + 2 > cap) return 0;
    wmemcpy(out, s->root, (size_t)at);
    if (!n && out[at - 1] == L':') out[at++] = L'\\';
    while (n--) {
        const Node *e = node(s, chain[n]);
        if (at + 2 > cap) return 0;
        out[at++] = L'\\';
        int wide = MultiByteToWideChar(CP_UTF8, 0, (char *)s->names.base + e->name, e->length, out + at, cap - at - 1);
        if (!wide) return 0;
        at += wide;
    }
    out[at] = 0;
    return at;
}

static void add(Scan *s, uint32_t parent, const Found *f, const char *names) {
    if (s->count == MOST_NODES || s->names_end + f->length > MOST_NAMES) { s->skipped++; return; }
    back(&s->nodes, (s->count + 1) * sizeof(Node));
    back(&s->names, s->names_end + f->length);
    memcpy((char *)s->names.base + s->names_end, names + f->name, f->length);
    *node(s, s->count) = (Node){ .size = f->size, .parent = parent, .name = (uint32_t)s->names_end, .length = f->length, .folder = f->folder };
    s->names_end += f->length;
    if (!f->folder) count_once(s, s->count, f->number);
    if (f->enter) {
        back(&s->folders, (s->waiting + 1) * sizeof(uint32_t));
        ((uint32_t *)s->folders.base)[s->waiting++] = s->count;
        WakeConditionVariable(&s->more);
    }
    s->count++;
}

// Windows keeps many of its own files compressed and lists them with no room on the disk. Those have to be asked one by one;
// files that are only in the cloud really have none.
static int64_t room_of(const FILE_ID_BOTH_DIR_INFO *d, wchar_t *path, int folder) {
    enum { CLOUD = FILE_ATTRIBUTE_OFFLINE | FILE_ATTRIBUTE_RECALL_ON_OPEN | FILE_ATTRIBUTE_RECALL_ON_DATA_ACCESS | FILE_ATTRIBUTE_REPARSE_POINT };
    int length = (int)(d->FileNameLength / sizeof(wchar_t));
    // The smallest files lie in the drive's own table.
    if (d->AllocationSize.QuadPart || d->EndOfFile.QuadPart <= 1024 || d->FileAttributes & CLOUD || folder + length + 2 > LONGEST_PATH) return d->AllocationSize.QuadPart;
    ULARGE_INTEGER size;
    path[folder] = L'\\';
    wmemcpy(path + folder + 1, d->FileName, (size_t)length);
    path[folder + 1 + length] = 0;
    size.LowPart = GetCompressedFileSizeW(path, &size.HighPart);
    return size.LowPart == INVALID_FILE_SIZE && GetLastError() ? 0 : (int64_t)size.QuadPart;
}

// One buffer of a folder's list, read into `found` and `names`. `path` is the folder's, `at` long.
static int unpack(const FILE_ID_BOTH_DIR_INFO *d, wchar_t *path, int at, Found *found, char *names) {
    int n = 0;
    uint32_t end = 0;
    for (;; d = (const FILE_ID_BOTH_DIR_INFO *)((const char *)d + d->NextEntryOffset)) {
        int length = (int)(d->FileNameLength / sizeof(wchar_t));
        bool self = d->FileName[0] == L'.' && (length == 1 || (length == 2 && d->FileName[1] == L'.'));
        if (!self && n < MAX_FOUND) {
            bool folder = d->FileAttributes & FILE_ATTRIBUTE_DIRECTORY;
            // A link leads to what is counted in its own place. Windows gives the kind of link in the field for the attributes' size.
            bool link = d->FileAttributes & FILE_ATTRIBUTE_REPARSE_POINT && IsReparseTagNameSurrogate(d->EaSize);
            int bytes = WideCharToMultiByte(CP_UTF8, 0, d->FileName, length, names + end, BUFFER * 2 - (int)end, nullptr, nullptr);
            found[n++] = (Found){ folder || link ? 0 : room_of(d, path, at), (uint64_t)d->FileId.QuadPart, end, (uint16_t)bytes, folder, folder && !link };
            end += (uint32_t)bytes;
        }
        if (!d->NextEntryOffset) return n;
    }
}

static unsigned __stdcall reader(void *of) {
    Scan *s = of;
    wchar_t *path = malloc((LONGEST_PATH + 8) * sizeof *path);
    void *buffer = malloc(BUFFER);
    Found *found = malloc(MAX_FOUND * sizeof *found);
    char *names = malloc(BUFFER * 2);
    if (!path || !buffer || !found || !names) ExitProcess(3);
    wcscpy(path, L"\\\\?\\");
    AcquireSRWLockExclusive(&s->lock);
    for (;;) {
        while (!s->waiting && s->working && !s->cancelled) SleepConditionVariableSRW(&s->more, &s->lock, INFINITE, 0);
        if (!s->waiting || s->cancelled) break;
        uint32_t id = ((uint32_t *)s->folders.base)[--s->waiting];
        int n = path_of(s, id, path + 4, LONGEST_PATH);
        s->working++;
        ReleaseSRWLockExclusive(&s->lock);
        HANDLE h = n ? CreateFileW(path, FILE_LIST_DIRECTORY, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS, nullptr) : INVALID_HANDLE_VALUE;
        bool whole = false;
        while (h != INVALID_HANDLE_VALUE && !s->cancelled) {
            if (!GetFileInformationByHandleEx(h, FileIdBothDirectoryInfo, buffer, BUFFER)) { whole = GetLastError() == ERROR_NO_MORE_FILES; break; }
            int got = unpack(buffer, path, n + 4, found, names);
            AcquireSRWLockExclusive(&s->lock);
            for (int i = 0; i < got; i++) add(s, id, &found[i], names);
            ReleaseSRWLockExclusive(&s->lock);
        }
        if (h != INVALID_HANDLE_VALUE) CloseHandle(h);
        AcquireSRWLockExclusive(&s->lock);
        if (!whole) s->skipped++;
        s->working--;
    }
    WakeAllConditionVariable(&s->more);
    ReleaseSRWLockExclusive(&s->lock);
    free(path);
    free(buffer);
    free(found);
    free(names);
    return 0;
}

// Lists everything, then adds the sizes up. An entry always comes after its folder, so one pass from the end is enough.
static void scan_run(Scan *s) {
    HANDLE threads[READERS];
    DWORD n = 0;
    for (int i = 0; i < READERS; i++) if ((threads[n] = (HANDLE)_beginthreadex(nullptr, 0, reader, s, 0, nullptr))) n++;
    if (!n) ExitProcess(3);
    WaitForMultipleObjects(n, threads, TRUE, INFINITE);
    while (n) CloseHandle(threads[--n]);
    if (s->cancelled) return;
    for (uint32_t i = s->count - 1; i; i--) {
        Node *e = node(s, i), *up = node(s, e->parent);
        up->size += e->size;
        e->next = up->first;
        up->first = i;
    }
    free(s->linked);
    s->linked = nullptr;
}

static Scan *scan_make(const wchar_t *root) {
    Scan *s = calloc(1, sizeof *s);
    wchar_t volume[MAX_PATH], system[32] = L"";
    if (!s) ExitProcess(3);
    lstrcpynW(s->root, root, MAX_PATH);
    if (GetVolumePathNameW(root, volume, MAX_PATH)) GetVolumeInformationW(volume, nullptr, 0, nullptr, nullptr, nullptr, system, 32);
    s->numbers = !wcscmp(system, L"NTFS");
    s->nodes = reserve(MOST_NODES * sizeof(Node));
    s->names = reserve(MOST_NAMES);
    s->folders = reserve(MOST_NODES * sizeof(uint32_t));
    back(&s->nodes, sizeof(Node));
    back(&s->folders, sizeof(uint32_t));
    *node(s, 0) = (Node){ .folder = true };
    s->count = s->waiting = 1; // the root is number 0
    return s;
}

static unsigned __stdcall scan_always(void *of) {
    scan_run(of);
    if (!PostMessageW(window, READY, 0, (LPARAM)of)) scan_free(of);
    return 0;
}

// ---------------------------------------------------------------- what Blood calls

// The letters of the built-in drives.
size_t wb_disk_drives(uint8_t *out, size_t cap) {
    size_t n = 0;
    for (int i = 0; i < 26; i++) {
        wchar_t root[] = { (wchar_t)(L'A' + i), L':', L'\\', 0 };
        if (GetLogicalDrives() >> i & 1 && GetDriveTypeW(root) == DRIVE_FIXED && n < cap) out[n++] = (uint8_t)('A' + i);
    }
    return n;
}

// Forgets the drive on the screen and reads this one. EV_READY says that it is done.
void wb_disk_scan(int32_t letter) {
    wchar_t root[] = { (wchar_t)letter, L':', 0 };
    if (current && current != done) {
        current->cancelled = true;
        WakeAllConditionVariable(&current->more);
    }
    scan_free(done);
    done = nullptr;
    current = scan_make(root);
    HANDLE t = (HANDLE)_beginthreadex(nullptr, 0, scan_always, current, 0, nullptr);
    if (!t) ExitProcess(3);
    CloseHandle(t);
}

void wb_disk_info(DiskInfo *out) {
    ULARGE_INTEGER total = { 0 }, left = { 0 };
    wchar_t root[] = { current->root[0], L':', L'\\', 0 };
    GetDiskFreeSpaceExW(root, nullptr, &total, &left);
    *out = (DiskInfo){ current->count - 1, current->skipped, (int64_t)total.QuadPart, (int64_t)left.QuadPart };
}

static int by_size(const void *a, const void *b) {
    const DiskItem *x = a, *y = b;
    return x->size != y->size ? (x->size < y->size ? 1 : -1) : x->id < y->id ? -1 : 1;
}

// The entries of a folder, the largest first.
int32_t wb_disk_kids(uint32_t folder) {
    size_t n = 0;
    if (!done || folder >= done->count) return 0;
    for (uint32_t i = node(done, folder)->first; i; i = node(done, i)->next) {
        if (n == kids_room) {
            kids_room = kids_room ? kids_room * 2 : 1024;
            DiskItem *more = realloc(kids, kids_room * sizeof *kids);
            if (!more) ExitProcess(3);
            kids = more;
        }
        kids[n++] = (DiskItem){ node(done, i)->size, i, node(done, i)->folder };
    }
    qsort(kids, n, sizeof *kids, by_size);
    return (int32_t)n;
}

void wb_disk_kid(int32_t i, DiskItem *out) { *out = kids[i]; }
int64_t wb_disk_size(uint32_t id) { return done && id < done->count ? node(done, id)->size : 0; }

// The name of an entry, or its whole path.
size_t wb_disk_text(uint32_t id, bool whole, uint8_t *out, size_t cap) {
    ROOM(path, LONGEST_PATH);
    if (!done || id >= done->count) return 0;
    if (whole) return path_of(done, id, path, LONGEST_PATH) ? narrow(path, out, cap) : 0;
    const Node *e = node(done, id);
    size_t n = e->length < cap ? e->length : cap;
    memcpy(out, (char *)done->names.base + e->name, n);
    return n;
}

bool wb_disk_admin(int32_t letter) {
    wchar_t how[32];
    swprintf(how, 32, L"--disk %lc: again", (wint_t)letter);
    return as_admin(letter ? how : nullptr);
}

static bool before(MSG *m) {
    if (m->message != WM_KEYDOWN && m->message != WM_SYSKEYDOWN) return false;
    bool alt = GetKeyState(VK_MENU) < 0, held = GetKeyState(VK_CONTROL) < 0 || m->lParam & 1 << 30;
    int key = alt && (m->wParam == VK_LEFT || m->wParam == VK_UP) ? VK_BACK : alt ? 0 : (int)m->wParam;
    if (held || (key != VK_BACK && key != VK_TAB && key != VK_F5 && key != VK_ESCAPE)) return false;
    emit(EV_KEY, PANEL, key, 0, GetKeyState(VK_SHIFT) < 0 ? SHIFT : 0);
    return true;
}

static bool message(UINT m, WPARAM, LPARAM lp) {
    if (m != READY) return false;
    if ((Scan *)lp != current) scan_free((Scan *)lp);
    else {
        done = current;
        emit(EV_READY, PANEL, 0, 0, 0);
    }
    return true;
}

static bool field_message(int, UINT, WPARAM) { return false; }

// As wb_tasks_start.
bool wb_disk_start(const BarInfo *at, bool again) {
    HWND open = again ? nullptr : FindWindowW(DISK_CLASS, nullptr);
    if (open) {
        if (IsIconic(open)) ShowWindowAsync(open, SW_RESTORE);
        SetForegroundWindow(open);
        return false;
    }
    // An administrator may read every folder, but has to say so.
    HANDLE token;
    TOKEN_PRIVILEGES p = { .PrivilegeCount = 1, .Privileges[0].Attributes = SE_PRIVILEGE_ENABLED };
    if (as_admin(nullptr) && OpenProcessToken(GetCurrentProcess(), TOKEN_ADJUST_PRIVILEGES, &token)) {
        if (LookupPrivilegeValueW(nullptr, L"SeBackupPrivilege", &p.Privileges[0].Luid)) AdjustTokenPrivileges(token, FALSE, &p, 0, nullptr, nullptr);
        CloseHandle(token);
    }
    frame_make(&(Frame){ DISK_CLASS, L"Hall.Disk", SIID_DRIVEFIXED, 1100, 740, 460, 320, before, message, field_message }, at);
    return true;
}

void wb_disk_open(bool full) {
    frame_open(full);
    SetFocus(window);
}
