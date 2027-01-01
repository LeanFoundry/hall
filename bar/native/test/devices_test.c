// The icons for Bluetooth and for removing a device, in Hall's own tray on a desktop that nobody sees. Removes nothing.
#include "../devices.c"

static int failed, checks;
static void check(bool ok, const char *what) { checks++; if (!ok) { failed++; printf("FAILED %s\n", what); } }

int32_t wb_tray(void);
size_t wb_tray_text(int64_t id, int32_t field, uint8_t *out, size_t cap);
typedef struct { int64_t id, icon; } IconInfo;
void wb_tray_icon(int32_t i, IconInfo *out);

int main(void) {
    enum { USB_STICK = CM_DEVCAP_REMOVABLE | CM_DEVCAP_UNIQUEID, MOUSE = CM_DEVCAP_REMOVABLE | CM_DEVCAP_SURPRISEREMOVALOK };
    check(wants_goodbye(L"USB\\VID_0781&PID_5581\\4C53", USB_STICK, DN_STARTED, 0), "a USB drive");
    check(!wants_goodbye(L"USB\\VID_046D&PID_C52B\\5", MOUSE, DN_STARTED, 0), "a mouse may go at any time");
    check(!wants_goodbye(L"SCSI\\DISK\\4", CM_DEVCAP_UNIQUEID, DN_STARTED, 0), "a disk inside the computer");
    check(!wants_goodbye(L"USB\\VID_0781&PID_5581\\4C53", USB_STICK, DN_HAS_PROBLEM, CM_PROB_HELD_FOR_EJECT), "one that only waits to be unplugged");

    check(!wants_goodbye(L"ROOT\\SYSTEM\\0001", USB_STICK, DN_STARTED, 0), "a driver without a device, such as OpenZFS");

    HDESK own = CreateDesktopW(L"HallDevicesTest", nullptr, nullptr, 0, GENERIC_ALL, nullptr);
    check(own && SetThreadDesktop(own), "a desktop of its own");
    listener = CreateWindowW(L"STATIC", L"", WS_POPUP, 0, 0, 0, 0, nullptr, nullptr, nullptr, nullptr);
    alone = false;
    devices_start();
    check(!showing[BLUETOOTH] && !showing[EJECT], "no icons of our own beside Explorer");
    alone = true;
    tray_start();
    LARGE_INTEGER f, a, b;
    QueryPerformanceFrequency(&f);
    QueryPerformanceCounter(&a);
    devices_start();
    QueryPerformanceCounter(&b);
    bool radio = has_bluetooth();
    int here = device_count;
    printf("Bluetooth: %d, devices to remove: %d, looked in %lld ms\n", radio, here, (b.QuadPart - a.QuadPart) * 1000 / f.QuadPart);
    for (int i = 0; i < device_count; i++) check(devices[i].name[0], "a device has a name");
    check(wb_tray() == radio + (here > 0), "an icon for each that is there");
    for (int i = 0; i < wb_tray(); i++) {
        IconInfo icon;
        uint8_t name[200];
        wb_tray_icon(i, &icon);
        check(icon.icon, "it has a picture");
        size_t n = wb_tray_text(icon.id, 1, name, sizeof name);
        check((n == 9 && !memcmp(name, "Bluetooth", 9)) || (n == 22 && !memcmp(name, "Safely remove a device", 22)), "the settings can tell them apart");
    }

    device_count = 2;
    devices[0] = (Device){ 1, L"SanDisk Ultra", L"E:, F:" };
    devices[1] = (Device){ 2, L"Card reader", L"" };
    uint8_t lines[2000];
    size_t n = eject_lines(lines, sizeof lines);
    const char want[] = "Remove SanDisk Ultra (E:, F:)\nRemove Card reader";
    check(n == sizeof want - 1 && !memcmp(lines, want, n), "the menu");
    show(BLUETOOTH, false, L"", L"");
    show(EJECT, false, L"", L"");
    check(wb_tray() == 0, "gone again");
    tray_stop();
    printf("%d checks, %d failed\n", checks, failed);
    return failed != 0;
}
