// Two tray icons that Explorer shows in Windows, for while there is none: Bluetooth, and removing a device safely.
#include "host.h"
#include <cfgmgr32.h>
#include <process.h>
#include <shellapi.h>
#include <winioctl.h>

enum { TOUCHED = WM_APP + 7, BLUETOOTH = 1, EJECT, MOST = 16, SETTLED = 700 /* ms */ };

typedef struct { DEVINST node; wchar_t name[200], letters[60]; } Device;

static Device devices[MOST];
static int device_count;
static bool showing[EJECT + 1];
static UINT_PTR wait_timer;

// ---------------------------------------------------------------- what can be removed

// A device that says it can be pulled out at any time needs no goodbye. One that had it stays listed until it is pulled out.
static bool wants_goodbye(const wchar_t *id, ULONG abilities, ULONG status, ULONG problem) {
    if (!_wcsnicmp(id, L"ROOT\\", 5)) return false; // only software: removing OpenZFS would take its disks away
    return abilities & CM_DEVCAP_REMOVABLE && !(abilities & CM_DEVCAP_SURPRISEREMOVALOK) && !(status & DN_HAS_PROBLEM && problem == CM_PROB_HELD_FOR_EJECT);
}

static bool removable(DEVINST node) {
    ULONG abilities = 0, size = sizeof abilities, status = 0, problem = 0;
    wchar_t id[MAX_DEVICE_ID_LEN];
    return CM_Get_Device_IDW(node, id, MAX_DEVICE_ID_LEN, 0) == CR_SUCCESS
        && CM_Get_DevNode_Registry_PropertyW(node, CM_DRP_CAPABILITIES, nullptr, &abilities, &size, 0) == CR_SUCCESS
        && CM_Get_DevNode_Status(&status, &problem, node, 0) == CR_SUCCESS && wants_goodbye(id, abilities, status, problem);
}

// The device to remove so that `node` may be pulled out: the one nearest to the computer. 0: none.
static DEVINST outermost(DEVINST node) {
    DEVINST found = 0;
    for (CONFIGRET ok = CR_SUCCESS; ok == CR_SUCCESS; ok = CM_Get_Parent(&node, node, 0)) if (removable(node)) found = node;
    return found;
}

static Device *listed(DEVINST node) {
    for (int i = 0; i < device_count; i++) if (devices[i].node == node) return &devices[i];
    if (device_count == MOST) return nullptr;
    devices[device_count] = (Device){ .node = node };
    return &devices[device_count++];
}

static void name_of(DEVINST node, wchar_t *out, ULONG cap) {
    ULONG size = cap * sizeof *out;
    if (CM_Get_DevNode_Registry_PropertyW(node, CM_DRP_FRIENDLYNAME, nullptr, out, &size, 0) == CR_SUCCESS) return;
    size = cap * sizeof *out;
    if (CM_Get_DevNode_Registry_PropertyW(node, CM_DRP_DEVICEDESC, nullptr, out, &size, 0) != CR_SUCCESS) wcscpy(out, L"Device");
}

// The number Windows gives a drive, for a disk and for the letters on it alike.
static int drive_number(const wchar_t *path) {
    STORAGE_DEVICE_NUMBER n = { .DeviceNumber = (DWORD)-1 };
    DWORD got;
    HANDLE h = CreateFileW(path, 0, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING, 0, nullptr);
    if (h == INVALID_HANDLE_VALUE) return -1;
    if (!DeviceIoControl(h, IOCTL_STORAGE_GET_DEVICE_NUMBER, nullptr, 0, &n, sizeof n, &got, nullptr) || n.DeviceType != FILE_DEVICE_DISK) n.DeviceNumber = (DWORD)-1;
    CloseHandle(h);
    return (int)n.DeviceNumber;
}

static void add_letters(Device *d, int drive) {
    DWORD there = GetLogicalDrives();
    for (int i = 0; i < 26 && drive >= 0; i++) {
        wchar_t root[] = { (wchar_t)(L'A' + i), L':', L'\\', 0 }, path[] = { L'\\', L'\\', L'.', L'\\', (wchar_t)(L'A' + i), L':', 0 };
        UINT kind = there >> i & 1 ? GetDriveTypeW(root) : 0;
        if ((kind != DRIVE_REMOVABLE && kind != DRIVE_FIXED) || drive_number(path) != drive || wcslen(d->letters) > 50) continue;
        swprintf(d->letters + wcslen(d->letters), 8, L"%ls%c:", d->letters[0] ? L", " : L"", L'A' + i);
    }
}

static wchar_t *list_of(const GUID *kind) {
    ULONG n = 0;
    if (kind ? CM_Get_Device_Interface_List_SizeW(&n, (GUID *)kind, nullptr, CM_GET_DEVICE_INTERFACE_LIST_PRESENT)
             : CM_Get_Device_ID_List_SizeW(&n, nullptr, CM_GETIDLIST_FILTER_PRESENT)) return nullptr;
    wchar_t *all = calloc(n + 1, sizeof *all);
    if (all && (kind ? CM_Get_Device_Interface_ListW((GUID *)kind, nullptr, all, n, CM_GET_DEVICE_INTERFACE_LIST_PRESENT)
                     : CM_Get_Device_ID_ListW(nullptr, all, n, CM_GETIDLIST_FILTER_PRESENT))) *all = 0;
    return all;
}

static void find_devices(void) {
    static const GUID DISKS = { 0x53f56307, 0xb6bf, 0x11d0, { 0x94, 0xf2, 0x00, 0xa0, 0xc9, 0x1e, 0xfb, 0x8b } };
    static const DEVPROPKEY OWNER = { { 0x78c34fc8, 0x104a, 0x4aca, { 0x9e, 0xa4, 0x52, 0x4d, 0x52, 0x99, 0x6e, 0x57 } }, 256 }; // DEVPKEY_Device_InstanceId
    DEVINST node, whole;
    device_count = 0;
    // Disks first: their own name says more than that of the plug they hang on.
    wchar_t *all = list_of(&DISKS);
    for (wchar_t *path = all; path && *path; path += wcslen(path) + 1) {
        wchar_t id[MAX_DEVICE_ID_LEN];
        ULONG size = sizeof id;
        DEVPROPTYPE type;
        if (CM_Get_Device_Interface_PropertyW(path, &OWNER, &type, (BYTE *)id, &size, 0) || CM_Locate_DevNodeW(&node, id, 0)) continue;
        if (!(whole = outermost(node))) continue;
        Device *d = listed(whole);
        if (!d) break;
        if (!d->name[0]) name_of(node, d->name, 200);
        add_letters(d, drive_number(path));
    }
    free(all);
    all = list_of(nullptr);
    for (wchar_t *id = all; id && *id; id += wcslen(id) + 1) {
        if (CM_Locate_DevNodeW(&node, id, 0) || !removable(node) || outermost(node) != node) continue;
        Device *d = listed(node);
        if (!d) break;
        if (!d->name[0]) name_of(node, d->name, 200);
    }
    free(all);
}

static unsigned __stdcall eject(void *of) {
    Device *d = of;
    wchar_t holder[MAX_PATH] = L"", text[600];
    PNP_VETO_TYPE why = PNP_VetoTypeUnknown;
    bool ok = CM_Request_Device_EjectW(d->node, &why, holder, MAX_PATH, 0) == CR_SUCCESS && why == PNP_VetoTypeUnknown;
    swprintf(text, 600, ok ? L"You can unplug %ls now." : L"%ls is still in use. Close the files and windows that are open on it, then try again.", d->name);
    MessageBoxW(nullptr, text, L"Hall", MB_OK | MB_SETFOREGROUND | (ok ? MB_ICONINFORMATION : MB_ICONWARNING));
    free(d);
    return 0;
}

// ---------------------------------------------------------------- the icons

static bool has_bluetooth(void) {
    static const GUID RADIO = { 0x0850302a, 0xb344, 0x4fda, { 0x9b, 0xe9, 0x90, 0x57, 0x6b, 0x8d, 0x46, 0xf0 } };
    wchar_t *all = list_of(&RADIO);
    bool any = all && *all;
    free(all);
    return any;
}

static void show(UINT id, bool want, const wchar_t *file, const wchar_t *tip) {
    if (showing[id] == want) return;
    NOTIFYICONDATAW n = { .cbSize = sizeof n, .hWnd = listener, .uID = id, .uFlags = NIF_MESSAGE | NIF_ICON | NIF_TIP, .uCallbackMessage = TOUCHED };
    wchar_t path[MAX_PATH];
    GetSystemDirectoryW(path, MAX_PATH);
    wcscat(path, file);
    wcscpy(n.szTip, tip);
    if (want) PrivateExtractIconsW(path, 0, 32, 32, &n.hIcon, nullptr, 1, 0);
    if (Shell_NotifyIconW(want ? NIM_ADD : NIM_DELETE, &n)) showing[id] = want;
    if (n.hIcon) DestroyIcon(n.hIcon);
}

static void look(void) {
    find_devices();
    show(BLUETOOTH, has_bluetooth(), L"\\fsquirt.exe", L"Bluetooth");
    show(EJECT, device_count, L"\\hotplug.dll", L"Safely remove a device");
}

static void CALLBACK look_later(HWND, UINT, UINT_PTR timer, DWORD) {
    KillTimer(nullptr, timer);
    wait_timer = 0;
    look();
}

void devices_start(void) { if (alone) look(); }

// The lines of the menu for removing, one for each device.
static size_t eject_lines(uint8_t *out, size_t cap) {
    wchar_t all[MOST * 280] = L"";
    for (int i = 0; i < device_count; i++) {
        Device *d = &devices[i];
        swprintf(all + wcslen(all), 280, d->letters[0] ? L"%lsRemove %ls (%ls)" : L"%lsRemove %ls", i ? L"\n" : L"", d->name, d->letters);
    }
    return narrow(all, out, cap);
}

int32_t wb_menu(int32_t x, int32_t y, const uint8_t *text, size_t len);

static void touched(UINT id) {
    uint8_t lines[MOST * 600];
    POINT p;
    GetCursorPos(&p);
    if (id == BLUETOOTH) {
        static const char menu[] = "Bluetooth devices\nSend or receive a file";
        int pick = wb_menu(p.x, p.y, (const uint8_t *)menu, sizeof menu - 1);
        if (pick == 0) ShellExecuteW(nullptr, nullptr, L"ms-settings:bluetooth", nullptr, nullptr, SW_SHOWNORMAL);
        if (pick == 1) ShellExecuteW(nullptr, nullptr, L"fsquirt.exe", nullptr, nullptr, SW_SHOWNORMAL);
        return;
    }
    find_devices();
    if (!device_count) { look(); return; }
    int pick = wb_menu(p.x, p.y, lines, eject_lines(lines, sizeof lines));
    Device *d = pick >= 0 && pick < device_count ? malloc(sizeof *d) : nullptr;
    if (!d) return;
    *d = devices[pick];
    HANDLE t = (HANDLE)_beginthreadex(nullptr, 0, eject, d, 0, nullptr); // it can take seconds
    if (t) CloseHandle(t); else free(d);
}

bool devices_message(UINT m, WPARAM wp, LPARAM lp) {
    if (!alone) return false;
    if (m == WM_DEVICECHANGE) { // one device brings several of these
        wait_timer = SetTimer(nullptr, wait_timer, SETTLED, look_later);
        return true;
    }
    if (m != TOUCHED) return false;
    if (lp == WM_LBUTTONUP || lp == WM_RBUTTONUP) touched((UINT)wp);
    return true;
}
