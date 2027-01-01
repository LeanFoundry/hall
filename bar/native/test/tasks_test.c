// Task Manager's readings and actions, on a process started here and a registry key of its own.
#include "../host.h"
#define RUN L"Software\\WinBloodTest\\Run"
#define APPROVED L"Software\\WinBloodTest\\Approved\\"
#include "../tasks.c"

// What tasks.c uses from the other files.
HWND window, fields[2];
void describe(const wchar_t *exe, wchar_t *out, int cap) { lstrcpynW(out, exe, cap); }
HICON app_icon(const wchar_t *, const wchar_t *, int) { return nullptr; }
void dark_menus(void) {}
void frame_make(const Frame *, const BarInfo *) {}
void frame_open(bool) {}
bool field_has_keys(void) { return false; }
void emit(int, int, int, int, int64_t) {}
void widen(const uint8_t *from, size_t len, wchar_t *to, int cap) { to[MultiByteToWideChar(CP_UTF8, 0, (const char *)from, (int)len, to, cap - 1)] = 0; }
size_t narrow(const wchar_t *from, uint8_t *to, size_t cap) {
    int n = (int)wcslen(from);
    return n ? (size_t)WideCharToMultiByte(CP_UTF8, 0, from, n, (char *)to, (int)cap, nullptr, nullptr) : 0;
}

static int failed, checks;
static void check(bool ok, const char *what) { checks++; if (!ok) { failed++; printf("FAILED %s\n", what); } }

static ProcInfo *read_one(DWORD pid) {
    for (int i = 0; i < 40; i++) {
        if (wb_tasks_take()) for (int k = 0; k < shown->count; k++) if (shown->procs[k].pid == (int)pid) return &shown->procs[k];
        Sleep(100);
    }
    return nullptr;
}

static int startup_called(const char *name) {
    uint8_t line[6000];
    int n = wb_tasks_startups();
    for (int i = 0; i < n; i++) { line[wb_tasks_startup(i, line, sizeof line - 1)] = 0; if (!strncmp((char *)line, name, strlen(name))) return i; }
    return -1;
}

int main(int argc, char **) {
    if (argc > 1) { for (ULONGLONG end = GetTickCount64() + 30000; GetTickCount64() < end;) {} return 0; } // the process to act on: busy, and gone after 30 s

    wchar_t self[MAX_PATH], line[MAX_PATH + 20];
    STARTUPINFOW start = { .cb = sizeof start };
    PROCESS_INFORMATION child;
    GetModuleFileNameW(nullptr, self, MAX_PATH);
    swprintf(line, MAX_PATH + 20, L"\"%ls\" busy", self);
    if (!CreateProcessW(nullptr, line, nullptr, nullptr, FALSE, CREATE_NO_WINDOW | NORMAL_PRIORITY_CLASS, nullptr, nullptr, &start, &child)) { printf("no child\n"); return 1; }
    CreateThread(nullptr, 0, read_always, nullptr, 0, nullptr);
    Sleep(2500);
    wb_tasks_take();
    ProcInfo *p = read_one(child.dwProcessId);
    check(p, "the process is listed");
    if (!p) { TerminateProcess(child.hProcess, 1); return 1; }
    int64_t started = p->started;
    int one_core = 1000 / cpus;
    check(p->cpu > one_core / 2 && p->cpu <= one_core + one_core / 4, "a busy loop uses one processor");
    check(p->parent == (int)GetCurrentProcessId(), "its parent");
    Texts *t = shown->texts[p - shown->procs];
    check(!_wcsicmp(t->path, self), "its path, which Windows gives by device");
    check(!wcscmp(t->command, line), "its command line");
    check(t->user[0], "its user");
    ProcInfo *me = read_one(GetCurrentProcessId());
    check(me && !wcscmp(shown->texts[me - shown->procs]->user, t->user), "the same user as this one's");
    check(me && !_wcsicmp(shown->texts[me - shown->procs]->path, self) && !wcscmp(shown->texts[me - shown->procs]->name, t->name), "a file that runs twice has one name");
    check(shown->devices >= 3 && shown->cores == cpus, "devices and processors");

    int pid = (int)child.dwProcessId;
    check(wb_tasks_act(pid, started + 1, 0) == 2, "another process with its number is left alone");
    check(WaitForSingleObject(child.hProcess, 200) == WAIT_TIMEOUT, "and still runs");
    check((wb_tasks_state(pid, started) & 15) == 3, "normal priority at first");
    check(!wb_tasks_act(pid, started, 14) && GetPriorityClass(child.hProcess) == BELOW_NORMAL_PRIORITY_CLASS, "below normal");
    check(!wb_tasks_act(pid, started, 3) && wb_tasks_state(pid, started) == (16 | 5), "efficiency mode on");
    check(!wb_tasks_act(pid, started, 4) && wb_tasks_state(pid, started) == 3, "efficiency mode off");
    check(!wb_tasks_act(pid, started, 1), "suspend");
    Sleep(1200);
    wb_tasks_take();
    p = read_one(child.dwProcessId);
    check(p && p->flags & SUSPENDED, "it is shown as suspended");
    check(!wb_tasks_act(pid, started, 2), "resume");
    Sleep(1200);
    wb_tasks_take();
    p = read_one(child.dwProcessId);
    check(p && !(p->flags & SUSPENDED), "it runs again");
    check(!wb_tasks_act(pid, started, 0) && WaitForSingleObject(child.hProcess, 2000) == WAIT_OBJECT_0, "end");
    check(wb_tasks_act(pid, started, 0) == 2, "ending it twice fails");

    RegDeleteTreeW(HKEY_CURRENT_USER, L"Software\\WinBloodTest");
    RegSetKeyValueW(HKEY_CURRENT_USER, RUN, L"Winblood test", REG_SZ, L"x.exe", 12);
    int i = startup_called("Winblood test\t1\t0\tx.exe");
    check(i >= 0, "a startup app without a state is on");
    check(i >= 0 && !wb_tasks_startup_set(i, false) && startup_called("Winblood test\t0") >= 0, "switched off");
    check(i >= 0 && !wb_tasks_startup_set(i, true) && startup_called("Winblood test\t1") >= 0, "switched on");
    RegDeleteTreeW(HKEY_CURRENT_USER, L"Software\\WinBloodTest");

    int n = wb_tasks_services(), running = 0;
    for (int k = 0; k < n; k++) running += listed[k].ServiceStatusProcess.dwCurrentState == SERVICE_RUNNING;
    check(n > 50 && running > 10, "services");
    printf("%d checks, %d failed\n", checks, failed);
    return failed != 0;
}
