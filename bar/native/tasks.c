// What Task Manager shows and does: processes, devices, startup apps and services. A thread reads them once a second;
// wb_tasks_take hands the newest reading to Blood, so a slow counter of Windows never holds up the window.
#define INITGUID
#include "host.h"
#include <dwmapi.h>
#include <dxgi.h>
#include <ws2tcpip.h>
#include <iphlpapi.h>
#include <knownfolders.h>
#include <pdh.h>
#include <pdhmsg.h>
#include <psapi.h>
#include <shellapi.h>
#include <shlobj.h>
#include <winternl.h>
#include <commctrl.h>
#include <stdatomic.h>

#ifndef TASKS_CLASS
#define TASKS_CLASS L"HallTasks"
#endif

enum { MAX_DEVICES = 16, MAX_CORES = 256, READY = WM_APP + 1 };
enum { WINDOWED = 1, OF_WINDOWS = 2, SUSPENDED = 4 };
enum { CPU, MEMORY, DISK, NETWORK, GPU };

// `cpu` and `gpu` are tenths of a percent, `io` is bytes per second.
typedef struct { int64_t started, memory, io; int32_t pid, parent, cpu, gpu, threads, handles, flags, unused; } ProcInfo;
// `load` is tenths of a percent, except for networks: there `n` counts alone. The meaning of `n` is in bar/tasks.blood.
typedef struct { int64_t n[6]; int32_t kind, load; } DeviceInfo;

typedef struct { LONG held; wchar_t file[64], name[160], path[MAX_PATH], user[64], command[]; } Texts; // shared by the readings, so never changed
typedef struct Known { struct Known *next; int pid; int64_t started, time, bytes; bool seen; Texts *texts; } Known;
typedef struct { wchar_t name[128], about[160]; } DeviceTexts;

typedef struct {
    int count, devices, cores;
    ProcInfo *procs;
    Texts **texts;
    DeviceInfo device[MAX_DEVICES];
    DeviceTexts device_texts[MAX_DEVICES];
    int64_t core[MAX_CORES];
} Reading;

static Reading *shown;             // used by Blood's thread only
static Reading *_Atomic waiting;   // the newest one that Blood has not taken

// ---------------------------------------------------------------- what Windows tells only through its inner functions

typedef struct {
    ULONG next, threads;
    LARGE_INTEGER private_set;
    ULONG faults, most_threads;
    ULONGLONG cycles;
    LARGE_INTEGER created, user, kernel;
    UNICODE_STRING name;
    LONG priority;
    HANDLE pid, parent;
    ULONG handles, session;
    ULONG_PTR key;
    SIZE_T sizes[2];
    ULONG page_faults;
    SIZE_T more_sizes[9];
    LARGE_INTEGER reads, writes, others, read_bytes, write_bytes, other_bytes;
} RawProcess;
typedef struct { LARGE_INTEGER times[3]; ULONG wait_time; PVOID start; HANDLE ids[2]; LONG priority, base; ULONG switches, state, reason; } RawThread;
typedef struct { LARGE_INTEGER idle, kernel, user, dpc, interrupt; ULONG count; } RawCore;
static_assert(sizeof(RawProcess) == 256 && sizeof(RawThread) == 80 && sizeof(RawCore) == 48);

NTSTATUS NTAPI NtSuspendProcess(HANDLE);
NTSTATUS NTAPI NtResumeProcess(HANDLE);

// ---------------------------------------------------------------- processes

static Known *known;
static int cpus;
static int64_t last_time; // of the reading before, in 100 ns

static int64_t ticks(void) {
    LARGE_INTEGER now, rate;
    QueryPerformanceCounter(&now);
    QueryPerformanceFrequency(&rate);
    return now.QuadPart / rate.QuadPart * 10000000 + now.QuadPart % rate.QuadPart * 10000000 / rate.QuadPart;
}

// Windows gives the path of every process without opening it, as \Device\HarddiskVolume3\...
static void path_of(int pid, wchar_t *out) {
    struct { HANDLE pid; UNICODE_STRING name; } ask = { (HANDLE)(intptr_t)pid, { 0, 2048, nullptr } };
    wchar_t raw[1024];
    out[0] = 0;
    ask.name.Buffer = raw;
    if (!NT_SUCCESS(NtQuerySystemInformation((SYSTEM_INFORMATION_CLASS)88, &ask, sizeof ask, nullptr))) return;
    int length = ask.name.Length / 2;
    if (length >= 1024) return;
    raw[length] = 0;
    for (wchar_t drive[3] = L"A:"; drive[0] <= L'Z'; drive[0]++) {
        wchar_t device[200];
        if (!QueryDosDeviceW(drive, device, 200)) continue;
        size_t n = wcslen(device);
        if (wcsncmp(raw, device, n) || raw[n] != L'\\') continue;
        if (wcslen(raw + n) + 3 < MAX_PATH) swprintf(out, MAX_PATH, L"%ls%ls", drive, raw + n);
        return;
    }
}

static void one_line(wchar_t *t) { for (; *t; t++) if (*t < 32) *t = L' '; }

static void let_go(Texts *t) { if (!InterlockedDecrement(&t->held)) free(t); }

static Texts *texts_make(const Texts *from, const wchar_t *command) {
    size_t size = (wcslen(command) + 1) * sizeof *command;
    Texts *t = malloc(sizeof *t + size);
    if (!t) ExitProcess(3);
    *t = *from;
    t->held = 1;
    memcpy(t->command, command, size);
    return t;
}

// The name that a program file has in itself. Most files run more than once, and reading one takes 0.1 ms.
static const wchar_t *described(const wchar_t *path) {
    static struct Described { struct Described *next; wchar_t name[160], path[]; } *all;
    for (struct Described *d = all; d; d = d->next) if (!wcscmp(d->path, path)) return d->name;
    struct Described *d = calloc(1, sizeof *d + (wcslen(path) + 1) * sizeof *path);
    if (!d) ExitProcess(3);
    wcscpy(d->path, path);
    describe(path, d->name, 160);
    d->next = all;
    all = d;
    return d->name;
}

// Windows asks another process for the name of a user, so each is asked for once.
static const wchar_t *user_name(PSID id) {
    static struct { BYTE id[SECURITY_MAX_SID_SIZE]; wchar_t name[64]; } users[32];
    static int count;
    for (int i = 0; i < count; i++) if (EqualSid(users[i].id, id)) return users[i].name;
    int i = count < 32 ? count++ : 31;
    DWORD name = 64, domain = 64;
    wchar_t ignored[64];
    SID_NAME_USE use;
    CopySid(sizeof users[i].id, users[i].id, id);
    if (!LookupAccountSidW(nullptr, id, users[i].name, &name, ignored, &domain, &use)) users[i].name[0] = 0;
    return users[i].name;
}

static Texts *read_texts(const RawProcess *p) {
    int pid = (int)(intptr_t)p->pid, n = p->name.Length / 2;
    Texts made = { 0 }, *t = &made;
    wchar_t image[64] = L"", command[1024] = L"";
    if (n > 63) n = 63;
    wmemcpy(image, p->name.Buffer ? p->name.Buffer : L"", p->name.Buffer ? (size_t)n : 0);
    lstrcpynW(t->file, image, 64);
    path_of(pid, t->path);
    if (t->path[0]) lstrcpynW(t->name, described(t->path), 160);
    else lstrcpynW(t->name, image, 160);
    one_line(t->name);
    HANDLE h = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, (DWORD)pid), token;
    if (!h) return texts_make(t, command);
    static _Alignas(8) BYTE buffer[70000];
    if (NT_SUCCESS(NtQueryInformationProcess(h, (PROCESSINFOCLASS)60, buffer, sizeof buffer, nullptr))) {
        UNICODE_STRING *line = (UNICODE_STRING *)buffer;
        int chars = line->Length / 2 < 1023 ? line->Length / 2 : 1023;
        if (line->Buffer) wmemcpy(command, line->Buffer, (size_t)chars);
        one_line(command);
    }
    if (OpenProcessToken(h, TOKEN_QUERY, &token)) {
        DWORD size = 0;
        if (GetTokenInformation(token, TokenUser, buffer, sizeof buffer, &size)) wcscpy(t->user, user_name(((TOKEN_USER *)buffer)->User.Sid));
        CloseHandle(token);
    }
    CloseHandle(h);
    return texts_make(t, command);
}

static Known *know(const RawProcess *p) {
    int pid = (int)(intptr_t)p->pid;
    for (Known *k = known; k; k = k->next) if (k->pid == pid && k->started == p->created.QuadPart) return k;
    Known *k = calloc(1, sizeof *k);
    if (!k) ExitProcess(3);
    *k = (Known){ .next = known, .pid = pid, .started = p->created.QuadPart, .time = -1 };
    k->texts = read_texts(p);
    return known = k;
}

static DWORD windowed[512];
static int windowed_count;

static BOOL CALLBACK of_store_app(HWND h, LPARAM found) {
    wchar_t class[40];
    if (!GetClassNameW(h, class, 40) || wcscmp(class, L"Windows.UI.Core.CoreWindow")) return TRUE;
    GetWindowThreadProcessId(h, (DWORD *)found);
    return FALSE;
}

// The windows that Alt+Tab shows.
static BOOL CALLBACK add_windowed(HWND h, LPARAM) {
    LONG ex = GetWindowLongW(h, GWL_EXSTYLE);
    int cloaked = 0;
    wchar_t class[40] = L"";
    if (windowed_count == 512) return FALSE;
    if (!IsWindowVisible(h) || GetWindow(h, GW_OWNER) || ex & (WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE)) return TRUE;
    DwmGetWindowAttribute(h, DWMWA_CLOAKED, &cloaked, sizeof cloaked);
    GetClassNameW(h, class, 40);
    DWORD pid = 0;
    GetWindowThreadProcessId(h, &pid);
    if (cloaked || !wcscmp(class, L"Progman") || (pid != GetCurrentProcessId() && !GetWindowTextLengthW(h))) return TRUE;
    // The frame around a Store app belongs to another process than the app.
    if (!wcscmp(class, L"ApplicationFrameWindow")) EnumChildWindows(h, of_store_app, (LPARAM)&pid);
    windowed[windowed_count++] = pid;
    return TRUE;
}

static ENUM_SERVICE_STATUS_PROCESSW *services; // for the names of the hosts
static DWORD service_count;

static ENUM_SERVICE_STATUS_PROCESSW *list_services(DWORD *count) {
    SC_HANDLE all = OpenSCManagerW(nullptr, nullptr, SC_MANAGER_ENUMERATE_SERVICE);
    DWORD need = 0, resume = 0;
    *count = 0;
    if (!all) return nullptr;
    EnumServicesStatusExW(all, SC_ENUM_PROCESS_INFO, SERVICE_WIN32, SERVICE_STATE_ALL, nullptr, 0, &need, count, &resume, nullptr);
    need += 4096;
    BYTE *out = malloc(need);
    resume = 0;
    if (!out || !EnumServicesStatusExW(all, SC_ENUM_PROCESS_INFO, SERVICE_WIN32, SERVICE_STATE_ALL, out, need, &need, count, &resume, nullptr)) {
        free(out);
        out = nullptr;
        *count = 0;
    }
    CloseServiceHandle(all);
    return (ENUM_SERVICE_STATUS_PROCESSW *)out;
}

// "Service Host: Windows Update" says more than the thirtieth "Host Process for Windows Services".
static void name_host(int pid, Known *k) {
    int more = -1;
    const wchar_t *first = nullptr;
    for (DWORD i = 0; i < service_count; i++) if ((int)services[i].ServiceStatusProcess.dwProcessId == pid) {
        if (!first) first = services[i].lpDisplayName;
        more++;
    }
    if (!first) return;
    wchar_t name[160];
    if (more) swprintf(name, 160, L"Service Host: %.100ls (+%d)", first, more);
    else swprintf(name, 160, L"Service Host: %.120ls", first);
    if (!wcscmp(name, k->texts->name)) return;
    Texts *old = k->texts;
    k->texts = texts_make(old, old->command);
    wcscpy(k->texts->name, name);
    let_go(old);
}

static void read_processes(Reading *r, int *busy, int64_t totals[3]) {
    BYTE *buffer = nullptr;
    static ULONG room = 512 << 10;
    ULONG need = 0;
    NTSTATUS status;
    while (!buffer || (status = NtQuerySystemInformation(SystemProcessInformation, buffer, room, &need)) == (NTSTATUS)0xC0000004) {
        if (buffer) room = need + (64 << 10);
        buffer = realloc(buffer, room);
        if (!buffer) ExitProcess(3);
    }
    if (!NT_SUCCESS(status)) { free(buffer); return; }
    int64_t now = ticks(), passed = now - last_time;
    bool first = !last_time;
    last_time = now;
    if (passed < 1) passed = 1;
    windowed_count = 0;
    EnumWindows(add_windowed, 0);
    wchar_t windows[MAX_PATH];
    UINT length = GetWindowsDirectoryW(windows, MAX_PATH);
    int count = 0;
    for (RawProcess *p = (RawProcess *)buffer;; p = (RawProcess *)((BYTE *)p + p->next)) { count++; if (!p->next) break; }
    r->procs = calloc((size_t)count, sizeof *r->procs);
    r->texts = calloc((size_t)count, sizeof *r->texts);
    if (!r->procs || !r->texts) ExitProcess(3);
    for (Known *k = known; k; k = k->next) k->seen = false;
    for (RawProcess *p = (RawProcess *)buffer;; p = (RawProcess *)((BYTE *)p + p->next)) {
        int pid = (int)(intptr_t)p->pid;
        static int64_t idle;
        int64_t time = p->user.QuadPart + p->kernel.QuadPart, bytes = p->read_bytes.QuadPart + p->write_bytes.QuadPart;
        if (!pid) {
            int64_t free_share = (time - idle) * 1000 / (passed * cpus);
            idle = time;
            *busy = first || free_share > 1000 ? 0 : 1000 - (int)free_share;
        } else {
            Known *k = know(p);
            ProcInfo *o = &r->procs[r->count];
            k->seen = true;
            if (!_wcsicmp(k->texts->file, L"svchost.exe")) name_host(pid, k);
            *o = (ProcInfo){ .started = k->started, .memory = p->private_set.QuadPart, .pid = pid, .parent = (int)(intptr_t)p->parent, .threads = (int)p->threads, .handles = (int)p->handles };
            if (k->time >= 0) {
                o->cpu = (int)((time - k->time) * 1000 / (passed * cpus));
                o->io = (bytes - k->bytes) * 10000000 / passed;
            }
            k->time = time;
            k->bytes = bytes;
            RawThread *t = (RawThread *)(p + 1);
            bool still = p->threads > 0;
            for (ULONG i = 0; i < p->threads && still; i++) still = t[i].state == 5 && t[i].reason == 5;
            if (still) o->flags |= SUSPENDED;
            if (!k->texts->path[0] || (!_wcsnicmp(k->texts->path, windows, length) && k->texts->path[length] == L'\\')) o->flags |= OF_WINDOWS;
            for (int i = 0; i < windowed_count; i++) if ((int)windowed[i] == pid) o->flags |= WINDOWED;
            InterlockedIncrement(&k->texts->held);
            r->texts[r->count++] = k->texts;
            totals[0]++;
            totals[1] += p->threads;
            totals[2] += p->handles;
        }
        if (!p->next) break;
    }
    free(buffer);
    for (Known **at = &known; *at;) {
        Known *k = *at;
        if (k->seen) at = &k->next;
        else { *at = k->next; let_go(k->texts); free(k); }
    }
}

// ---------------------------------------------------------------- devices

static PDH_HQUERY query;
static PDH_HCOUNTER engines, gpu_memory, gpu_shared, disk_idle, disk_read, disk_write, speed;
static struct { LUID id; int64_t memory; wchar_t name[128]; } adapters[4];
static int adapter_count;

static void find_adapters(void) {
    IDXGIFactory1 *factory = nullptr;
    IDXGIAdapter1 *a = nullptr;
    if (FAILED(CreateDXGIFactory1(&IID_IDXGIFactory1, (void **)&factory))) return;
    for (UINT i = 0; adapter_count < 4 && SUCCEEDED(IDXGIFactory1_EnumAdapters1(factory, i, &a)); i++) {
        DXGI_ADAPTER_DESC1 d;
        if (SUCCEEDED(IDXGIAdapter1_GetDesc1(a, &d)) && !(d.Flags & DXGI_ADAPTER_FLAG_SOFTWARE)) {
            adapters[adapter_count].id = d.AdapterLuid;
            adapters[adapter_count].memory = (int64_t)d.DedicatedVideoMemory;
            lstrcpynW(adapters[adapter_count++].name, d.Description, 128);
        }
        IDXGIAdapter1_Release(a);
    }
    IDXGIFactory1_Release(factory);
}

static void open_counters(void) {
    if (PdhOpenQueryW(nullptr, 0, &query)) return;
    PdhAddEnglishCounterW(query, L"\\GPU Engine(*)\\Utilization Percentage", 0, &engines);
    PdhAddEnglishCounterW(query, L"\\GPU Adapter Memory(*)\\Dedicated Usage", 0, &gpu_memory);
    PdhAddEnglishCounterW(query, L"\\GPU Adapter Memory(*)\\Shared Usage", 0, &gpu_shared);
    PdhAddEnglishCounterW(query, L"\\PhysicalDisk(*)\\% Idle Time", 0, &disk_idle);
    PdhAddEnglishCounterW(query, L"\\PhysicalDisk(*)\\Disk Read Bytes/sec", 0, &disk_read);
    PdhAddEnglishCounterW(query, L"\\PhysicalDisk(*)\\Disk Write Bytes/sec", 0, &disk_write);
    PdhAddEnglishCounterW(query, L"\\Processor Information(_Total)\\% Processor Performance", 0, &speed);
    PdhCollectQueryData(query);
}

// The values of a counter with one per instance; the caller frees them. Null when there are none.
static PDH_FMT_COUNTERVALUE_ITEM_W *values(PDH_HCOUNTER c, DWORD *count) {
    DWORD size = 0;
    *count = 0;
    if (!c || PdhGetFormattedCounterArrayW(c, PDH_FMT_DOUBLE | PDH_FMT_NOCAP100, &size, count, nullptr) != (PDH_STATUS)PDH_MORE_DATA) return nullptr;
    PDH_FMT_COUNTERVALUE_ITEM_W *v = malloc(size);
    if (v && !PdhGetFormattedCounterArrayW(c, PDH_FMT_DOUBLE | PDH_FMT_NOCAP100, &size, count, v)) return v;
    free(v);
    *count = 0;
    return nullptr;
}

static double value_of(PDH_HCOUNTER c, const wchar_t *instance) {
    DWORD count;
    double out = 0;
    PDH_FMT_COUNTERVALUE_ITEM_W *v = values(c, &count);
    for (DWORD i = 0; i < count; i++) if (!v[i].FmtValue.CStatus && !wcscmp(v[i].szName, instance)) out = v[i].FmtValue.doubleValue;
    free(v);
    return out;
}

static DeviceInfo *device(Reading *r, int kind, const wchar_t *name, const wchar_t *about) {
    if (r->devices == MAX_DEVICES) return nullptr;
    lstrcpynW(r->device_texts[r->devices].name, name, 128);
    lstrcpynW(r->device_texts[r->devices].about, about, 160);
    r->device[r->devices].kind = kind;
    return &r->device[r->devices++];
}

static int tenths(double percent) { return percent <= 0 ? 0 : percent >= 100 ? 1000 : (int)(percent * 10 + 0.5); }

static void read_cpu(Reading *r, int busy, const int64_t totals[3]) {
    static wchar_t model[128];
    static DWORD base;
    if (!model[0]) {
        DWORD size = sizeof model;
        const wchar_t *key = L"HARDWARE\\DESCRIPTION\\System\\CentralProcessor\\0";
        RegGetValueW(HKEY_LOCAL_MACHINE, key, L"ProcessorNameString", RRF_RT_REG_SZ, nullptr, model, &size);
        for (size_t n = wcslen(model); n && model[n - 1] == L' ';) model[--n] = 0;
        size = sizeof base;
        RegGetValueW(HKEY_LOCAL_MACHINE, key, L"~MHz", RRF_RT_REG_DWORD, nullptr, &base, &size);
    }
    DeviceInfo *d = device(r, CPU, L"CPU", model);
    if (!d) return;
    PDH_FMT_COUNTERVALUE v;
    double share = speed && !PdhGetFormattedCounterValue(speed, PDH_FMT_DOUBLE | PDH_FMT_NOCAP100, nullptr, &v) ? v.doubleValue : 100;
    d->load = busy;
    d->n[0] = (int64_t)(base * share / 100);
    for (int i = 0; i < 3; i++) d->n[1 + i] = totals[i];
    d->n[4] = (int64_t)(GetTickCount64() / 1000);
    d->n[5] = cpus;
}

static void read_cores(Reading *r) {
    static RawCore before[MAX_CORES];
    RawCore now[MAX_CORES];
    ULONG got = 0;
    if (!NT_SUCCESS(NtQuerySystemInformation(SystemProcessorPerformanceInformation, now, sizeof now, &got))) return;
    r->cores = (int)(got / sizeof(RawCore));
    for (int i = 0; i < r->cores; i++) {
        int64_t all = now[i].kernel.QuadPart + now[i].user.QuadPart - before[i].kernel.QuadPart - before[i].user.QuadPart;
        int64_t idle = now[i].idle.QuadPart - before[i].idle.QuadPart;
        r->core[i] = all > 0 && idle <= all ? 1000 - idle * 1000 / all : 0;
        before[i] = now[i];
    }
}

static void read_memory(Reading *r) {
    MEMORYSTATUSEX m = { .dwLength = sizeof m };
    PERFORMANCE_INFORMATION p = { .cb = sizeof p };
    GlobalMemoryStatusEx(&m);
    GetPerformanceInfo(&p, sizeof p);
    DeviceInfo *d = device(r, MEMORY, L"Memory", L"");
    int64_t total = (int64_t)m.ullTotalPhys, used = total - (int64_t)m.ullAvailPhys, page = (int64_t)p.PageSize;
    if (!d || !total) return;
    d->load = (int)(used * 1000 / total);
    int64_t n[] = { used, total, (int64_t)p.CommitTotal * page, (int64_t)p.CommitLimit * page, (int64_t)p.SystemCache * page, 0 };
    memcpy(d->n, n, sizeof n);
}

// An instance is a number and the drives on that disk: "1 C: D:".
static void read_disks(Reading *r) {
    DWORD count;
    PDH_FMT_COUNTERVALUE_ITEM_W *v = values(disk_idle, &count);
    for (int number = 0; number < 8; number++) for (DWORD i = 0; i < count; i++) {
        wchar_t *drives, name[128];
        if (!wcscmp(v[i].szName, L"_Total") || wcstol(v[i].szName, &drives, 10) != number) continue;
        while (*drives == L' ') drives++;
        swprintf(name, 128, L"Disk %d%ls%.60ls%ls", number, *drives ? L" (" : L"", drives, *drives ? L")" : L"");
        DeviceInfo *d = device(r, DISK, name, L"");
        if (!d) break;
        d->load = tenths(100 - v[i].FmtValue.doubleValue);
        d->n[0] = (int64_t)value_of(disk_read, v[i].szName);
        d->n[1] = (int64_t)value_of(disk_write, v[i].szName);
        for (wchar_t *c = drives; *c; c++) if (c[1] == L':') {
            wchar_t root[4] = { *c, L':', L'\\', 0 };
            ULARGE_INTEGER total, available;
            if (GetDiskFreeSpaceExW(root, nullptr, &total, &available)) { d->n[2] += (int64_t)total.QuadPart; d->n[3] += (int64_t)available.QuadPart; }
        }
    }
    free(v);
}

static void read_networks(Reading *r, int64_t passed) {
    static struct { NET_LUID id; uint64_t in, out; } before[8];
    static int known_networks;
    MIB_IF_TABLE2 *t;
    if (GetIfTable2(&t)) return;
    for (ULONG i = 0; i < t->NumEntries; i++) {
        MIB_IF_ROW2 *f = &t->Table[i];
        if (!f->InterfaceAndOperStatusFlags.HardwareInterface || f->InterfaceAndOperStatusFlags.FilterInterface || f->OperStatus != IfOperStatusUp
            || (f->Type != IF_TYPE_ETHERNET_CSMACD && f->Type != IF_TYPE_IEEE80211)) continue;
        int k = 0;
        while (k < known_networks && before[k].id.Value != f->InterfaceLuid.Value) k++;
        if (k == 8) break;
        if (k == known_networks) { known_networks++; before[k].id = f->InterfaceLuid; before[k].in = f->InOctets; before[k].out = f->OutOctets; }
        DeviceInfo *d = device(r, NETWORK, f->Alias, f->Description);
        if (!d) break;
        d->n[0] = f->InOctets < before[k].in ? 0 : (int64_t)((f->InOctets - before[k].in) * 10000000 / (uint64_t)passed);
        d->n[1] = f->OutOctets < before[k].out ? 0 : (int64_t)((f->OutOctets - before[k].out) * 10000000 / (uint64_t)passed);
        d->n[2] = (int64_t)(f->ReceiveLinkSpeed / 8);
        d->n[3] = (int64_t)f->InOctets;
        d->n[4] = (int64_t)f->OutOctets;
        before[k].in = f->InOctets;
        before[k].out = f->OutOctets;
    }
    FreeMibTable(t);
}

// Instances are "pid_1234_luid_0x00000000_0x00012445_phys_0_eng_3_engtype_3D". As in Windows' own Task Manager, the busiest engine counts.
static void read_gpus(Reading *r) {
    DWORD count;
    double busy[4][64] = { 0 };
    PDH_FMT_COUNTERVALUE_ITEM_W *v = values(engines, &count);
    for (DWORD i = 0; i < count; i++) {
        int pid, engine;
        unsigned high, low;
        double now = v[i].FmtValue.doubleValue;
        if (v[i].FmtValue.CStatus || now <= 0 || swscanf(v[i].szName, L"pid_%d_luid_0x%x_0x%x_phys_%*d_eng_%d", &pid, &high, &low, &engine) != 4) continue;
        for (int a = 0; a < adapter_count; a++) if (adapters[a].id.LowPart == low && engine >= 0 && engine < 64) busy[a][engine] += now;
        for (int p = 0; p < r->count; p++) if (r->procs[p].pid == pid && tenths(now) > r->procs[p].gpu) r->procs[p].gpu = tenths(now);
    }
    free(v);
    for (int a = 0; a < adapter_count; a++) {
        wchar_t name[16], instance[80];
        double most = 0;
        for (int e = 0; e < 64; e++) if (busy[a][e] > most) most = busy[a][e];
        swprintf(name, 16, L"GPU %d", a);
        swprintf(instance, 80, L"luid_0x%08lX_0x%08lX_phys_0", (unsigned long)adapters[a].id.HighPart, adapters[a].id.LowPart);
        DeviceInfo *d = device(r, GPU, name, adapters[a].name);
        if (!d) break;
        d->load = tenths(most);
        d->n[0] = (int64_t)value_of(gpu_memory, instance);
        d->n[1] = adapters[a].memory;
        d->n[2] = (int64_t)value_of(gpu_shared, instance);
    }
}

static void drop(Reading *r) {
    if (!r) return;
    for (int i = 0; i < r->count; i++) let_go(r->texts[i]);
    free(r->procs);
    free(r->texts);
    free(r);
}

static DWORD WINAPI read_always(void *) {
    SYSTEM_INFO system;
    GetNativeSystemInfo(&system);
    cpus = (int)system.dwNumberOfProcessors;
    for (unsigned round = 0;; round++) {
        Reading *r = calloc(1, sizeof *r);
        int64_t totals[3] = { 0 }, before = last_time;
        int busy = 0;
        if (!r) ExitProcess(3);
        if (round % 10 == 0) { free(services); services = list_services(&service_count); }
        read_processes(r, &busy, totals);
        // The first list appears without waiting for the graphics cards and the counters, which need a second reading anyway.
        if (round == 1) { find_adapters(); open_counters(); }
        else if (round && query) PdhCollectQueryData(query);
        read_cores(r);
        read_cpu(r, busy, totals);
        read_memory(r);
        read_disks(r);
        read_networks(r, last_time > before ? last_time - before : 1);
        read_gpus(r);
        drop(atomic_exchange(&waiting, r));
        if (window) PostMessageW(window, READY, 0, 0); // without one, see wb_tasks_start
        Sleep(round ? 1000 : 300);
    }
}

void wb_tasks_filter(const uint8_t *text, size_t len) {
    wchar_t t[200];
    widen(text, len, t, 200);
    SetWindowTextW(fields[0], t);
    SetFocus(window);
}

// Makes the newest reading the current one. False: there is no new one.
bool wb_tasks_take(void) {
    Reading *r = atomic_exchange(&waiting, nullptr);
    if (!r) return false;
    drop(shown);
    shown = r;
    return true;
}

// 0 processes, 1 devices, 2 processor cores.
int32_t wb_tasks_count(int32_t what) { return !shown ? 0 : what == 0 ? shown->count : what == 1 ? shown->devices : shown->cores; }
void wb_tasks_proc(int32_t i, ProcInfo *out) { *out = shown->procs[i]; }
void wb_tasks_device(int32_t i, DeviceInfo *out) { *out = shown->device[i]; }
int64_t wb_tasks_core(int32_t i) { return shown->core[i]; }

// `what`: 0 file name in small letters, 1 name, 2 path, 3 command line, 4 user, 5 the name of device i, 6 its model, 7 the filter field.
size_t wb_tasks_text(int32_t i, int32_t what, uint8_t *out, size_t cap) {
    wchar_t t[200];
    if (what == 7) { GetWindowTextW(fields[0], t, 200); return narrow(t, out, cap); }
    if (what == 5) return narrow(shown->device_texts[i].name, out, cap);
    if (what == 6) return narrow(shown->device_texts[i].about, out, cap);
    const Texts *p = shown->texts[i];
    if (!what) { lstrcpynW(t, p->file, 64); CharLowerW(t); return narrow(t, out, cap); }
    return narrow(what == 1 ? p->name : what == 2 ? p->path : what == 3 ? p->command : p->user, out, cap);
}

int64_t wb_tasks_icon(int32_t i, int32_t size) { return (int64_t)(intptr_t)app_icon(shown->texts[i]->path, shown->texts[i]->path, size); }

// ---------------------------------------------------------------- acting on a process

static int refusal(void) { return GetLastError() == ERROR_ACCESS_DENIED ? 1 : 2; }

// Only the process that was shown: its number may belong to another one by now.
static HANDLE open_same(int pid, int64_t started, DWORD access) {
    HANDLE h = OpenProcess(access | PROCESS_QUERY_LIMITED_INFORMATION, FALSE, (DWORD)pid);
    FILETIME t[4];
    DWORD code;
    if (!h) return nullptr;
    // One that has ended stays known to Windows for as long as another program holds on to it.
    if (GetExitCodeProcess(h, &code) && code == STILL_ACTIVE && GetProcessTimes(h, &t[0], &t[1], &t[2], &t[3]) && ((int64_t)t[0].dwHighDateTime << 32 | t[0].dwLowDateTime) == started) return h;
    CloseHandle(h);
    SetLastError(ERROR_NOT_FOUND);
    return nullptr;
}

static const DWORD classes[] = { REALTIME_PRIORITY_CLASS, HIGH_PRIORITY_CLASS, ABOVE_NORMAL_PRIORITY_CLASS, NORMAL_PRIORITY_CLASS, BELOW_NORMAL_PRIORITY_CLASS, IDLE_PRIORITY_CLASS };

// `what`: 0 end, 1 suspend, 2 resume, 3 and 4 efficiency mode on and off, 10 to 15 a priority from real time down to low.
// 0 done, 1 Windows refused, 2 the process is gone or the action failed.
int32_t wb_tasks_act(int32_t pid, int64_t started, int32_t what) {
    HANDLE h = open_same(pid, started, what == 0 ? PROCESS_TERMINATE : what <= 2 ? PROCESS_SUSPEND_RESUME : PROCESS_SET_INFORMATION);
    bool done = false;
    if (!h) return refusal();
    if (what == 0) done = TerminateProcess(h, 1);
    else if (what <= 2) done = NT_SUCCESS(what == 1 ? NtSuspendProcess(h) : NtResumeProcess(h));
    else if (what <= 4) {
        PROCESS_POWER_THROTTLING_STATE s = { PROCESS_POWER_THROTTLING_CURRENT_VERSION, PROCESS_POWER_THROTTLING_EXECUTION_SPEED, what == 3 ? PROCESS_POWER_THROTTLING_EXECUTION_SPEED : 0 };
        done = SetProcessInformation(h, ProcessPowerThrottling, &s, sizeof s) && SetPriorityClass(h, what == 3 ? IDLE_PRIORITY_CLASS : NORMAL_PRIORITY_CLASS);
    } else if (what >= 10 && what <= 15) done = SetPriorityClass(h, classes[what - 10]);
    int code = done ? 0 : refusal();
    CloseHandle(h);
    return code;
}

// The place of its priority in the menu, 16 for efficiency mode, 32 when Windows stops without this process. -1: not known.
int32_t wb_tasks_state(int32_t pid, int64_t started) {
    HANDLE h = open_same(pid, started, 0);
    if (!h) return -1;
    DWORD now = GetPriorityClass(h);
    PROCESS_POWER_THROTTLING_STATE s = { .Version = PROCESS_POWER_THROTTLING_CURRENT_VERSION };
    BOOL critical = FALSE;
    int out = 3;
    for (int i = 0; i < 6; i++) if (classes[i] == now) out = i;
    if (GetProcessInformation(h, ProcessPowerThrottling, &s, sizeof s) && s.StateMask & PROCESS_POWER_THROTTLING_EXECUTION_SPEED) out |= 16;
    if (IsProcessCritical(h, &critical) && critical) out |= 32;
    CloseHandle(h);
    return out;
}

// ---------------------------------------------------------------- startup apps

typedef struct { HKEY root; const wchar_t *run, *approved; } Source;
#ifndef RUN // the test has its own
#define RUN L"Software\\Microsoft\\Windows\\CurrentVersion\\Run"
#define APPROVED L"Software\\Microsoft\\Windows\\CurrentVersion\\Explorer\\StartupApproved\\"
#endif
// The last two are the startup folders.
static const Source sources[] = {
    { HKEY_CURRENT_USER, RUN, APPROVED L"Run" }, { HKEY_LOCAL_MACHINE, RUN, APPROVED L"Run" },
    { HKEY_LOCAL_MACHINE, L"Software\\WOW6432Node\\Microsoft\\Windows\\CurrentVersion\\Run", APPROVED L"Run32" },
    { HKEY_CURRENT_USER, nullptr, APPROVED L"StartupFolder" }, { HKEY_LOCAL_MACHINE, nullptr, APPROVED L"StartupFolder" },
};
static struct { int source; bool on; wchar_t name[MAX_PATH], command[1024]; } *startups; // 128 of them
static int startup_count;

static void add_startup(int source, const wchar_t *name, const wchar_t *command) {
    if (startup_count == 128) return;
    BYTE state[12] = { 2 };
    DWORD size = sizeof state;
    // An odd first byte means switched off; no entry means on.
    RegGetValueW(sources[source].root, sources[source].approved, name, RRF_RT_REG_BINARY, nullptr, state, &size);
    startups[startup_count].source = source;
    startups[startup_count].on = !(state[0] & 1);
    lstrcpynW(startups[startup_count].name, name, MAX_PATH);
    lstrcpynW(startups[startup_count].command, command, 1024);
    one_line(startups[startup_count++].command);
}

int32_t wb_tasks_startups(void) {
    startup_count = 0;
    if (!startups) startups = calloc(128, sizeof *startups);
    if (!startups) ExitProcess(3);
    for (int s = 0; s < 3; s++) {
        HKEY key;
        if (RegOpenKeyExW(sources[s].root, sources[s].run, 0, KEY_READ, &key)) continue;
        for (DWORD i = 0;; i++) {
            wchar_t name[MAX_PATH], command[4096] = L"";
            DWORD n = MAX_PATH, size = sizeof command - 2;
            LSTATUS got = RegEnumValueW(key, i, name, &n, nullptr, nullptr, (BYTE *)command, &size);
            if (got == ERROR_NO_MORE_ITEMS) break;
            if (!got && n) add_startup(s, name, command);
        }
        RegCloseKey(key);
    }
    for (int s = 3; s < 5; s++) {
        wchar_t *folder = nullptr, path[MAX_PATH];
        WIN32_FIND_DATAW f;
        if (FAILED(SHGetKnownFolderPath(s == 3 ? &FOLDERID_Startup : &FOLDERID_CommonStartup, 0, nullptr, &folder))) continue;
        swprintf(path, MAX_PATH, L"%ls\\*", folder);
        HANDLE h = FindFirstFileW(path, &f);
        for (BOOL more = h != INVALID_HANDLE_VALUE; more; more = FindNextFileW(h, &f)) {
            if (f.dwFileAttributes & (FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_HIDDEN)) continue;
            swprintf(path, MAX_PATH, L"%ls\\%ls", folder, f.cFileName);
            add_startup(s, f.cFileName, path);
        }
        if (h != INVALID_HANDLE_VALUE) FindClose(h);
        CoTaskMemFree(folder);
    }
    return startup_count;
}

// Name, 1 when switched on, 1 for all users, command; separated by tabs.
size_t wb_tasks_startup(int32_t i, uint8_t *out, size_t cap) {
    wchar_t line[1400];
    int s = startups[i].source;
    swprintf(line, 1400, L"%ls\t%d\t%d\t%ls", startups[i].name, startups[i].on, sources[s].root == HKEY_LOCAL_MACHINE, startups[i].command);
    return narrow(line, out, cap);
}

// For the sign-in of a PC without Explorer. False: this one is switched off. `file`: the command is a file of a startup folder.
bool startup_on(int i, const wchar_t **command, bool *file) {
    *command = startups[i].command;
    *file = startups[i].source >= 3;
    return startups[i].on;
}

int32_t wb_tasks_startup_set(int32_t i, bool on) {
    BYTE state[12] = { on ? 2 : 3 };
    const Source *s = &sources[startups[i].source];
    if (!on) GetSystemTimeAsFileTime((FILETIME *)(state + 4));
    HKEY key;
    LSTATUS got = RegCreateKeyExW(s->root, s->approved, 0, nullptr, 0, KEY_SET_VALUE, nullptr, &key, nullptr);
    if (!got) { got = RegSetValueExW(key, startups[i].name, 0, REG_BINARY, state, sizeof state); RegCloseKey(key); }
    return !got ? 0 : got == ERROR_ACCESS_DENIED ? 1 : 2;
}

// ---------------------------------------------------------------- services

static ENUM_SERVICE_STATUS_PROCESSW *listed;
static DWORD listed_count;

int32_t wb_tasks_services(void) {
    free(listed);
    listed = list_services(&listed_count);
    return (int32_t)listed_count;
}

// Display name, name, process, state (SERVICE_STOPPED 1 ...), start type (2 automatic, 3 manual, 4 disabled, 5 delayed); separated by tabs.
size_t wb_tasks_service(int32_t i, uint8_t *out, size_t cap) {
    wchar_t key[400], line[800];
    DWORD start = 0, late = 0, size = sizeof start;
    swprintf(key, 400, L"SYSTEM\\CurrentControlSet\\Services\\%.256ls", listed[i].lpServiceName);
    RegGetValueW(HKEY_LOCAL_MACHINE, key, L"Start", RRF_RT_REG_DWORD, nullptr, &start, &size);
    size = sizeof late;
    RegGetValueW(HKEY_LOCAL_MACHINE, key, L"DelayedAutostart", RRF_RT_REG_DWORD, nullptr, &late, &size);
    SERVICE_STATUS_PROCESS *s = &listed[i].ServiceStatusProcess;
    swprintf(line, 800, L"%.256ls\t%.256ls\t%lu\t%lu\t%lu", listed[i].lpDisplayName, listed[i].lpServiceName, s->dwProcessId, s->dwCurrentState, start == 2 && late ? 5 : start);
    return narrow(line, out, cap);
}

int32_t wb_tasks_service_set(const uint8_t *name, size_t len, bool run) {
    wchar_t n[257];
    SERVICE_STATUS s;
    widen(name, len, n, 257);
    SC_HANDLE all = OpenSCManagerW(nullptr, nullptr, SC_MANAGER_CONNECT), one = all ? OpenServiceW(all, n, run ? SERVICE_START : SERVICE_STOP) : nullptr;
    bool done = one && (run ? StartServiceW(one, 0, nullptr) : ControlService(one, SERVICE_CONTROL_STOP, &s));
    int code = done ? 0 : refusal();
    if (one) CloseServiceHandle(one);
    if (all) CloseServiceHandle(all);
    return code;
}

// ---------------------------------------------------------------- the window

bool wb_tasks_ask(const uint8_t *text, size_t len) {
    wchar_t t[1024];
    widen(text, len, t, 1024);
    return MessageBoxW(window, t, L"Task Manager", MB_YESNO | MB_ICONWARNING | MB_DEFBUTTON2) == IDYES;
}

// Windows' own "Run" window.
void wb_tasks_run(void) {
    void (WINAPI *run)(HWND, HICON, LPCWSTR, LPCWSTR, LPCWSTR, UINT) =
        (void (WINAPI *)(HWND, HICON, LPCWSTR, LPCWSTR, LPCWSTR, UINT))(void *)GetProcAddress(GetModuleHandleW(L"shell32.dll"), MAKEINTRESOURCEA(61));
    if (run) run(window, nullptr, nullptr, nullptr, nullptr, 0);
}

void wb_tasks_properties(const uint8_t *path, size_t len) {
    wchar_t t[MAX_PATH];
    widen(path, len, t, MAX_PATH);
    SHObjectProperties(window, SHOP_FILEPATH, t, nullptr);
}

// True when this program runs as administrator. With `parameters`, Windows asks the user for that; the new window replaces this one.
bool as_admin(const wchar_t *parameters) {
    HANDLE token;
    TOKEN_ELEVATION e = { 0 };
    DWORD size;
    if (OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &token)) {
        GetTokenInformation(token, TokenElevation, &e, sizeof e, &size);
        CloseHandle(token);
    }
    if (!parameters || e.TokenIsElevated) return e.TokenIsElevated;
    wchar_t self[MAX_PATH];
    GetModuleFileNameW(nullptr, self, MAX_PATH);
    SHELLEXECUTEINFOW run = { .cbSize = sizeof run, .hwnd = window, .lpVerb = L"runas", .lpFile = self, .lpParameters = parameters, .nShow = SW_SHOWNORMAL };
    if (ShellExecuteExW(&run)) PostMessageW(window, WM_CLOSE, 0, 0);
    return false;
}

bool wb_tasks_admin(bool go) { return as_admin(go ? L"--tasks again" : nullptr); }

static bool before(MSG *m) {
    if (m->message != WM_KEYDOWN && m->message != WM_SYSKEYDOWN) return false;
    int key = (int)m->wParam, held = (GetKeyState(VK_CONTROL) < 0 ? CONTROL : 0) | (GetKeyState(VK_SHIFT) < 0 ? SHIFT : 0) | (GetKeyState(VK_MENU) < 0 ? ALT : 0);
    bool page = held & CONTROL && key == VK_TAB, find = held == CONTROL && key == 'F';
    bool list = !held && ((key >= VK_PRIOR && key <= VK_DOWN) || key == VK_DELETE || key == VK_ESCAPE || key == VK_APPS);
    if (!page && !find && (!list || field_has_keys())) return false;
    emit(EV_KEY, PANEL, key, 0, held);
    return true;
}

static bool message(UINT m, WPARAM wp, LPARAM lp) {
    if (m == READY) { emit(EV_READY, PANEL, 0, 0, 0); return true; }
    if (m == WM_COMMAND && HIWORD(wp) == EN_CHANGE && (HWND)lp == fields[0]) { emit(EV_TEXT, PANEL, 0, 0, 0); return true; }
    if (m == WM_LBUTTONDOWN || m == WM_RBUTTONDOWN) SetFocus(window);
    return false;
}

// Down goes from the filter to the list.
static bool field_message(int, UINT m, WPARAM wp) {
    if (m != WM_KEYDOWN || wp != VK_DOWN) return false;
    SetFocus(window);
    emit(EV_KEY, PANEL, VK_DOWN, 0, 0);
    return true;
}

// See frame_make. False: a window is open already and comes to the front instead, unless `again`.
bool wb_tasks_start(const BarInfo *at, bool again) {
    HWND open = again ? nullptr : FindWindowW(TASKS_CLASS, nullptr);
    if (open) {
        if (IsIconic(open)) ShowWindowAsync(open, SW_RESTORE);
        SetForegroundWindow(open);
        return false;
    }
    CloseHandle(CreateThread(nullptr, 0, read_always, nullptr, 0, nullptr)); // reads while the window is made
    dark_menus();
    frame_make(&(Frame){ TASKS_CLASS, L"Hall.Tasks", SIID_APPLICATION, 1000, 740, 460, 320, before, message, field_message }, at);
    SendMessageW(fields[0], EM_SETCUEBANNER, TRUE, (LPARAM)L"Filter");
    if (atomic_load(&waiting)) PostMessageW(window, READY, 0, 0);
    return true;
}

void wb_tasks_open(bool full) {
    frame_open(full);
    SetFocus(window);
}
