// An entry is its parent's number and its name, so a renamed folder renames everything below it at once.
// Idea after WinRust's rust-search, which reads the NTFS tables as administrator; this one lists folders with the
// user's own rights, so it also shows only what the user may see.
#include "index.h"
#include <winioctl.h>
#include <process.h>

enum { MAX_ENTRIES = 1 << 24, MAX_ROOTS = 26, WORKERS = 6, LONGEST = 32768, NONE = -1, RECENT = 18 };
#define MAX_NAMES ((size_t)1 << 30)

// There are a million and more, so they are packed: 24 bits are enough for MAX_ENTRIES.
typedef struct { uint32_t flags : 8, parent : 24, name; } Entry;
typedef struct { const char *at; int length; } Name;

static Entry *entries;       // reserved for MAX_ENTRIES, backed by memory as it grows
static char *names;          // each with its length in front: one byte, or 255 and two more
static uint32_t *recent; // where names were kept lately, by their hash: index.js and the like are kept once
static uint32_t *folders;    // still to be listed
static uint32_t count, gone, waiting, working;
static size_t names_end, entries_backed, names_backed, folders_backed;
static uint32_t *table, table_size, slots; // open addressing by parent and name; 0 is free, else number + 1; up to 3/4 full
static wchar_t root_path[MAX_ROOTS][MAX_PATH];
static int roots;
static SRWLOCK lock = SRWLOCK_INIT;
static CONDITION_VARIABLE more = CONDITION_VARIABLE_INIT;
static volatile LONG again;
static uint8_t fold[256];

static void back(void *base, size_t *backed, size_t need) {
    if (need <= *backed) return;
    size_t size = (need + (1 << 20)) & ~(size_t)0xFFFF;
    if (!VirtualAlloc((char *)base + *backed, size - *backed, MEM_COMMIT, PAGE_READWRITE)) ExitProcess(3);
    *backed = size;
}

static Name name_of(const Entry *e) {
    const uint8_t *n = (const uint8_t *)names + e->name;
    return *n < 255 ? (Name){ (const char *)n + 1, *n } : (Name){ (const char *)n + 3, n[1] | n[2] << 8 };
}

static uint32_t hash(uint32_t parent, const char *name, int length) {
    uint64_t h = parent * 0x9E3779B97F4A7C15ull;
    for (int i = 0; i < length; i++) h = (h ^ fold[(uint8_t)name[i]]) * 0x100000001B3ull;
    return (uint32_t)((h ^ h >> 32) * 0x9E3779B97F4A7C15ull >> 32); // slot_of needs the last letters in the high bits
}

static bool same(const char *a, const char *b, int length) {
    for (int i = 0; i < length; i++) if (fold[(uint8_t)a[i]] != fold[(uint8_t)b[i]]) return false;
    return true;
}

static uint32_t slot_of(uint32_t h) { return (uint32_t)((uint64_t)h * table_size >> 32); }

static void hang(uint32_t id) {
    Name n = name_of(&entries[id]);
    uint32_t i = slot_of(hash(entries[id].parent, n.at, n.length));
    while (table[i]) i = i + 1 < table_size ? i + 1 : 0;
    table[i] = id + 1;
    slots++;
}

// Call after the entry has its name: a larger table takes up every entry, this one included.
static void place(uint32_t id) {
    if (table && slots + 1 < table_size / 4 * 3) { hang(id); return; }
    uint32_t size = !table ? 1 << 18 : count < table_size / 2 ? table_size : table_size / 4 * 5; // renames leave slots behind
    free(table);
    table = calloc(size, sizeof *table);
    if (!table) ExitProcess(3);
    table_size = size;
    slots = 0;
    for (uint32_t i = 0; i < count; i++) hang(i);
}

// Also finds entries that are gone: a name that comes back takes its old place.
static int64_t find_child(uint32_t parent, const char *name, int length) {
    int64_t dead = NONE;
    for (uint32_t i = slot_of(hash(parent, name, length)); table[i]; i = i + 1 < table_size ? i + 1 : 0) {
        uint32_t id = table[i] - 1;
        Entry *e = &entries[id];
        if (e->parent != parent) continue;
        Name n = name_of(e);
        if (n.length != length || !same(n.at, name, length)) continue;
        if (!(e->flags & IS_GONE)) return id;
        dead = id;
    }
    return dead;
}

static bool is(const char *name, int length, const char *what) { return (int)strlen(what) == length && same(name, what, length); }

// Files of programs and tools: found, but after the user's own.
static bool background(uint32_t parent, const char *name, int length) {
    if (entries[parent].flags & IS_BACKGROUND) return true;
    if (name[0] == '.' || name[0] == '$' || is(name, length, "node_modules") || is(name, length, "AppData") || is(name, length, "__pycache__")) return true;
    return entries[parent].flags & IS_ROOT && (is(name, length, "Windows") || is(name, length, "ProgramData") || is(name, length, "Recovery")
        || is(name, length, "Program Files") || is(name, length, "Program Files (x86)"));
}

static bool skipped(uint32_t parent, const char *name, int length) {
    if (entries[parent].flags & IS_ROOT) return is(name, length, "$Recycle.Bin") || is(name, length, "System Volume Information");
    return is(name, length, "WinSxS");
}

static uint32_t keep_name(const char *name, int length) {
    uint32_t h = 0;
    for (int i = 0; i < length; i++) h = (h ^ (uint8_t)name[i]) * 0x9E3779B1u;
    uint32_t *kept = &recent[h >> (32 - RECENT)];
    if (*kept) {
        Name n = name_of(&(Entry){ .name = *kept });
        if (n.length == length && !memcmp(n.at, name, (size_t)length)) return *kept;
    }
    uint32_t start = (uint32_t)names_end;
    back(names, &names_backed, names_end + (size_t)length + 3);
    if (length < 255) names[names_end++] = (char)length;
    else { names[names_end++] = (char)255; names[names_end++] = (char)length; names[names_end++] = (char)(length >> 8); }
    memcpy(names + names_end, name, (size_t)length);
    names_end += (size_t)length;
    return *kept = start;
}

static int64_t put(uint32_t parent, const char *name, int length, uint8_t flags) {
    if (length <= 0 || skipped(parent, name, length)) return NONE;
    int64_t old = find_child(parent, name, length);
    // A folder that comes back starts empty: what was in the old one may be gone.
    if (old != NONE && (entries[old].flags & (IS_GONE | IS_FOLDER)) == (IS_GONE | IS_FOLDER)) old = NONE;
    if (background(parent, name, length)) flags |= IS_BACKGROUND;
    if (old != NONE) {
        if (entries[old].flags & IS_GONE) gone--;
        entries[old].flags = flags;
        return old;
    }
    if (count == MAX_ENTRIES || names_end + (size_t)length + 3 > MAX_NAMES) return NONE;
    back(entries, &entries_backed, (count + 1) * sizeof *entries);
    entries[count] = (Entry){ flags, parent, keep_name(name, length) };
    count++;
    place(count - 1);
    return count - 1;
}

// What the stack of folders took is given back once all are listed.
static void listed(void) {
    if (waiting || working || !folders_backed) return;
    VirtualFree(folders, folders_backed, MEM_DECOMMIT);
    folders_backed = 0;
}

static void list_later(uint32_t id) {
    back(folders, &folders_backed, (waiting + 1) * sizeof *folders);
    folders[waiting++] = id;
    WakeConditionVariable(&more);
}

// The path without a lock of its own.
static int path_of(uint32_t id, wchar_t *out, int cap) {
    uint32_t chain[256];
    int n = 0, at;
    for (uint32_t i = id;; i = entries[i].parent) {
        if (entries[i].flags & IS_GONE || n == 256) return 0;
        if (entries[i].flags & IS_ROOT) {
            at = (int)wcslen(root_path[i]);
            if (at + 2 > cap) return 0;
            wmemcpy(out, root_path[i], (size_t)at);
            break;
        }
        chain[n++] = i;
    }
    if (!n && out[at - 1] == L':') out[at++] = L'\\';
    while (n--) {
        Name e = name_of(&entries[chain[n]]);
        if (at + 2 > cap) return 0;
        out[at++] = L'\\';
        int wide = MultiByteToWideChar(CP_UTF8, 0, e.at, e.length, out + at, cap - at - 1);
        if (!wide) return 0;
        at += wide;
    }
    out[at] = 0;
    return at;
}

int index_path(uint32_t id, wchar_t *out, int cap, uint8_t *flags) {
    AcquireSRWLockShared(&lock);
    int n = id < count ? path_of(id, out, cap) : 0;
    if (n) *flags = entries[id].flags;
    ReleaseSRWLockShared(&lock);
    return n;
}

// ---------------------------------------------------------------- listing

typedef struct { int length; uint8_t flags; char name[780]; } Found;

static unsigned __stdcall worker(void *) {
    enum { BATCH = 128 };
    wchar_t *path = malloc((LONGEST + 8) * sizeof *path);
    Found *batch = malloc(BATCH * sizeof *batch);
    if (!path || !batch) ExitProcess(3);
    SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_BELOW_NORMAL);
    wcscpy(path, L"\\\\?\\");
    AcquireSRWLockExclusive(&lock);
    for (;;) {
        while (!waiting) SleepConditionVariableSRW(&more, &lock, INFINITE, 0);
        uint32_t id = folders[--waiting];
        LONG round = again;
        int n = path_of(id, path + 4, LONGEST - 4);
        working++;
        ReleaseSRWLockExclusive(&lock);
        WIN32_FIND_DATAW d;
        HANDLE h = INVALID_HANDLE_VALUE;
        if (n) {
            wcscpy(path + 4 + n, path[3 + n] == L'\\' ? L"*" : L"\\*");
            h = FindFirstFileExW(path, FindExInfoBasic, &d, FindExSearchNameMatch, nullptr, FIND_FIRST_EX_LARGE_FETCH);
        }
        bool going = h != INVALID_HANDLE_VALUE;
        while (going) {
            int found = 0;
            while (going && found < BATCH) {
                const wchar_t *f = d.cFileName;
                if (wcscmp(f, L".") && wcscmp(f, L"..")) {
                    Found *b = &batch[found];
                    b->length = WideCharToMultiByte(CP_UTF8, 0, f, -1, b->name, sizeof b->name, nullptr, nullptr) - 1;
                    bool folder = d.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY;
                    // Links lead to folders that are listed in their own place; a cloud folder is only marked as one.
                    bool link = d.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT && IsReparseTagNameSurrogate(d.dwReserved0);
                    b->flags = (folder ? IS_FOLDER : 0) | (link ? 128 : 0);
                    found++;
                }
                going = FindNextFileW(h, &d);
            }
            AcquireSRWLockExclusive(&lock);
            for (int i = 0; i < found && round == again; i++) {
                int64_t e = put(id, batch[i].name, batch[i].length, batch[i].flags & 127);
                if (e != NONE && batch[i].flags == IS_FOLDER) list_later((uint32_t)e);
            }
            ReleaseSRWLockExclusive(&lock);
        }
        if (h != INVALID_HANDLE_VALUE) FindClose(h);
        AcquireSRWLockExclusive(&lock);
        working--;
        listed();
    }
}

static void add_roots(void) {
    for (int i = 0; i < roots; i++) {
        back(entries, &entries_backed, (count + 1) * sizeof *entries);
        entries[count] = (Entry){ IS_FOLDER | IS_ROOT, (uint32_t)i, 0 };
        count++;
        place(count - 1);
        list_later((uint32_t)i);
    }
}

// Changes were lost, or too many names are gone: list everything again.
static void start_over(void) {
    AcquireSRWLockExclusive(&lock);
    InterlockedIncrement(&again);
    count = gone = waiting = 0;
    names_end = 1; // a root has the empty name at 0
    slots = 0;
    memset(recent, 0, sizeof *recent << RECENT);
    memset(table, 0, table_size * sizeof *table);
    add_roots();
    ReleaseSRWLockExclusive(&lock);
}

// ---------------------------------------------------------------- following changes

// The folder that holds `path` (relative to the root) and the last name in it.
static int64_t parent_of(uint32_t root, char *path, char **last) {
    int64_t at = root;
    for (char *slash; (slash = strchr(path, '\\')); path = slash + 1) {
        at = find_child((uint32_t)at, path, (int)(slash - path));
        if (at == NONE || entries[at].flags & IS_GONE) return NONE;
    }
    *last = path;
    return at;
}

static int64_t look_up(uint32_t root, char *path) {
    char *last;
    int64_t parent = parent_of(root, path, &last);
    int64_t id = parent == NONE ? NONE : find_child((uint32_t)parent, last, (int)strlen(last));
    return id != NONE && entries[id].flags & IS_GONE ? NONE : id;
}

int64_t index_folder(const wchar_t *path) {
    char *rest = malloc(LONGEST * 3);
    int64_t id = NONE;
    if (!rest) ExitProcess(3);
    AcquireSRWLockShared(&lock);
    for (int i = 0; i < roots && id == NONE; i++) {
        size_t n = wcslen(root_path[i]);
        if (wcsnicmp(path, root_path[i], n) || (path[n] && path[n] != L'\\')) continue;
        int length = WideCharToMultiByte(CP_UTF8, 0, path + n + (path[n] != 0), -1, rest, LONGEST * 3, nullptr, nullptr) - 1;
        if (length > 0 && rest[length - 1] == '\\') rest[--length] = 0;
        if (length >= 0) id = length ? look_up((uint32_t)i, rest) : i;
    }
    ReleaseSRWLockShared(&lock);
    free(rest);
    return id;
}

static void drop(int64_t id) {
    if (id == NONE || entries[id].flags & (IS_GONE | IS_ROOT)) return;
    entries[id].flags |= IS_GONE;
    gone++;
}

static void added(uint32_t root, char *path, const wchar_t *wide) {
    wchar_t *full = malloc((LONGEST + 8) * sizeof *full);
    if (!full) return;
    swprintf(full, LONGEST + 8, L"\\\\?\\%ls\\%ls", root_path[root], wide);
    WIN32_FIND_DATAW d;
    HANDLE h = FindFirstFileExW(full, FindExInfoBasic, &d, FindExSearchNameMatch, nullptr, 0);
    free(full);
    if (h == INVALID_HANDLE_VALUE) return; // gone again
    FindClose(h);
    bool folder = d.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY;
    bool link = d.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT && IsReparseTagNameSurrogate(d.dwReserved0);
    char *last;
    AcquireSRWLockExclusive(&lock);
    int64_t parent = parent_of(root, path, &last);
    if (parent != NONE) {
        int64_t id = put((uint32_t)parent, last, (int)strlen(last), folder ? IS_FOLDER : 0);
        if (id != NONE && folder && !link) list_later((uint32_t)id);
    }
    ReleaseSRWLockExclusive(&lock);
}

// False when the old name was not known.
static bool renamed(uint32_t root, char *from, char *to) {
    char *last;
    AcquireSRWLockExclusive(&lock);
    int64_t id = look_up(root, from), parent = parent_of(root, to, &last);
    bool ok = id != NONE && parent != NONE && names_end + 1024 < MAX_NAMES;
    if (ok) {
        int length = (int)strlen(last);
        int64_t old = find_child((uint32_t)parent, last, length);
        if (old != id) drop(old);
        entries[id].parent = (uint32_t)parent;
        entries[id].name = keep_name(last, length);
        entries[id].flags = (entries[id].flags & IS_FOLDER) | (background((uint32_t)parent, last, length) ? IS_BACKGROUND : 0);
        place((uint32_t)id); // the place under the old name no longer fits and is passed over
    }
    ReleaseSRWLockExclusive(&lock);
    return ok;
}

static unsigned __stdcall watcher(void *arg) {
    uint32_t root = (uint32_t)(uintptr_t)arg;
    enum { SIZE = 1 << 18 };
    DWORD *buffer = malloc(SIZE), got;
    wchar_t path[MAX_PATH + 2], *wide = malloc((LONGEST + 1) * sizeof *wide);
    char *name = malloc(LONGEST * 3), *before = malloc(LONGEST * 3);
    if (!buffer || !wide || !name || !before) ExitProcess(3);
    swprintf(path, MAX_PATH + 2, L"%ls\\", root_path[root]);
    HANDLE h = CreateFileW(path, FILE_LIST_DIRECTORY, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS, nullptr);
    if (h == INVALID_HANDLE_VALUE) return 0;
    while (ReadDirectoryChangesW(h, buffer, SIZE, TRUE, FILE_NOTIFY_CHANGE_FILE_NAME | FILE_NOTIFY_CHANGE_DIR_NAME, &got, nullptr, nullptr)) {
        if (!got) { start_over(); continue; }
        before[0] = 0;
        for (char *at = (char *)buffer;;) {
            FILE_NOTIFY_INFORMATION *n = (void *)at;
            int chars = (int)(n->FileNameLength / 2);
            if (chars < LONGEST) {
                wmemcpy(wide, n->FileName, (size_t)chars);
                wide[chars] = 0;
                WideCharToMultiByte(CP_UTF8, 0, wide, -1, name, LONGEST * 3, nullptr, nullptr);
                if (n->Action == FILE_ACTION_ADDED) added(root, name, wide);
                else if (n->Action == FILE_ACTION_REMOVED) {
                    AcquireSRWLockExclusive(&lock);
                    drop(look_up(root, name));
                    ReleaseSRWLockExclusive(&lock);
                } else if (n->Action == FILE_ACTION_RENAMED_OLD_NAME) strcpy(before, name);
                else if (n->Action == FILE_ACTION_RENAMED_NEW_NAME) {
                    if (!before[0] || !renamed(root, before, name)) added(root, name, wide);
                    before[0] = 0;
                }
            }
            if (!n->NextEntryOffset) break;
            at += n->NextEntryOffset;
        }
        if (gone > 200000 && gone > count / 4) start_over();
    }
    return 0;
}

void index_start(const wchar_t *const *list) {
    for (int i = 0; i < 256; i++) fold[i] = (uint8_t)(i >= 'A' && i <= 'Z' ? i + 32 : i);
    entries = VirtualAlloc(nullptr, MAX_ENTRIES * sizeof *entries, MEM_RESERVE, PAGE_READWRITE);
    folders = VirtualAlloc(nullptr, MAX_ENTRIES * sizeof *folders, MEM_RESERVE, PAGE_READWRITE);
    names = VirtualAlloc(nullptr, MAX_NAMES, MEM_RESERVE, PAGE_READWRITE);
    recent = calloc((size_t)1 << RECENT, sizeof *recent);
    if (!entries || !folders || !names || !recent) ExitProcess(3);
    for (; list[roots] && roots < MAX_ROOTS; roots++) lstrcpynW(root_path[roots], list[roots], MAX_PATH);
    back(names, &names_backed, 1);
    names_end = 1; // a root has the empty name at 0
    AcquireSRWLockExclusive(&lock);
    add_roots();
    ReleaseSRWLockExclusive(&lock);
    // First the watchers: what changes while the folders are listed is not missed.
    for (int i = 0; i < roots; i++) CloseHandle((HANDLE)_beginthreadex(nullptr, 0, watcher, (void *)(uintptr_t)i, 0, nullptr));
    for (int i = 0; i < WORKERS; i++) CloseHandle((HANDLE)_beginthreadex(nullptr, 0, worker, nullptr, 0, nullptr));
}

void index_start_drives(void) {
    static wchar_t text[26][4];
    const wchar_t *list[27] = { 0 };
    int n = 0;
    for (int i = 0; i < 26; i++) {
        wchar_t path[4] = { (wchar_t)(L'A' + i), L':', L'\\', 0 };
        if (!(GetLogicalDrives() >> i & 1) || GetDriveTypeW(path) != DRIVE_FIXED) continue;
        path[2] = 0;
        wcscpy(text[n], path);
        list[n] = text[n];
        n++;
    }
    index_start(list);
}

bool index_busy(void) {
    AcquireSRWLockShared(&lock);
    bool busy = waiting || working;
    ReleaseSRWLockShared(&lock);
    return busy;
}

uint32_t index_count(void) { return count - gone; }

// ---------------------------------------------------------------- finding

// Where `word` is in `name`: -1 nowhere. `start` tells whether some match begins a word of the name.
static int match(const char *name, int length, const char *word, int size, bool *start) {
    int first = -1;
    for (int i = 0; i + size <= length; i++) {
        if (fold[(uint8_t)name[i]] != (uint8_t)word[0] || !same(name + i, word, size)) continue;
        if (first < 0) first = i;
        uint8_t before = i ? (uint8_t)name[i - 1] : ' ';
        if (!i || !((before | 32) >= 'a' && (before | 32) <= 'z') ) { *start = true; return first; }
    }
    return first;
}

int index_find(int64_t below, const char *words, uint32_t *out, int cap) {
    const char *word[8];
    int size[8], n = 0, kept = 0;
    uint32_t keys[256];
    for (const char *w = words; *w && n < 8;) {
        int l = (int)strcspn(w, " ");
        if (l) { word[n] = w; size[n++] = l; }
        w += l;
        while (*w == ' ') w++;
    }
    if (!n) return 0;
    if (cap > 256) cap = 256;
    AcquireSRWLockShared(&lock);
    for (uint32_t id = (uint32_t)roots; id < count; id++) {
        Entry *e = &entries[id];
        if (e->flags & IS_GONE) continue;
        Name found = name_of(e);
        const char *name = found.at;
        int length = found.length;
        bool start = false;
        int at = match(name, length, word[0], size[0], &start);
        if (at < 0) continue;
        int i = 1;
        for (bool other = false; i < n && match(name, length, word[i], size[i], &other) >= 0;) i++;
        if (i < n) continue;
        // 0 the whole name, with or without its ending; 1 begins the name; 2 begins a word; 3 inside
        uint32_t fit = start ? 2 : 3;
        if (!at) fit = length == size[0] || (name[size[0]] == '.' && !memchr(name + size[0] + 1, '.', (size_t)(length - size[0] - 1))) ? 0 : 1;
        uint32_t key = ((e->flags & IS_BACKGROUND ? 4 : 0) + fit) << 20 | (e->flags & IS_FOLDER ? 1 : 2) << 12 | (uint32_t)length;
        // A program called by its name, such as cmd, stands first wherever it is, except the 32-bit copies in Windows.
        Name in = name_of(&entries[e->parent]);
        if (!fit && length == size[0] + 4 && same(name + size[0], ".exe", 4) && !is(in.at, in.length, "SysWOW64")) key = (uint32_t)length;
        if (kept == cap && key >= keys[kept - 1]) continue;
        if (e->parent == below) continue;
        uint32_t up = id;
        bool inside = below == NONE;
        while (!(entries[up].flags & (IS_ROOT | IS_GONE))) { up = entries[up].parent; inside |= up == below; }
        if (!inside || entries[up].flags & IS_GONE) continue; // elsewhere, or below a folder that was deleted
        int to = kept < cap ? kept++ : kept - 1;
        for (; to > 0 && keys[to - 1] > key; to--) { keys[to] = keys[to - 1]; out[to] = out[to - 1]; }
        keys[to] = key;
        out[to] = id;
    }
    ReleaseSRWLockShared(&lock);
    return kept;
}
