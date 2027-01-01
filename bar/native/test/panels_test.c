// The panels' lists against this PC, a notification that is made and forgotten again without a pop-up, and the profile for a new Wi-Fi network.
#include "../panels.c"
#include <windows.data.xml.dom.h>

static int failed, checks;
static void check(bool right, const char *what) { checks++; if (!right) { failed++; printf("FAILED %s\n", what); } }

typedef __x_ABI_CWindows_CUI_CNotifications_CIToastNotification Toast;
static const wchar_t *const sender = L"{1AC14E77-02E7-4E5D-B744-2EB1AE5198B7}\\WindowsPowerShell\\v1.0\\powershell.exe"; // an entry every Windows has

static bool send_note(const wchar_t *xml, const wchar_t *tag) {
    __x_ABI_CWindows_CData_CXml_CDom_CIXmlDocumentIO *io = nullptr;
    __x_ABI_CWindows_CData_CXml_CDom_CIXmlDocument *document = nullptr;
    __x_ABI_CWindows_CUI_CNotifications_CIToastNotificationFactory *factory = nullptr;
    __x_ABI_CWindows_CUI_CNotifications_CIToastNotificationManagerStatics *manager = nullptr;
    __x_ABI_CWindows_CUI_CNotifications_CIToastNotifier *notifier = nullptr;
    __x_ABI_CWindows_CUI_CNotifications_CIToastNotification2 *quiet = nullptr;
    Toast *toast = nullptr;
    IInspectable *plain = nullptr;
    if (FAILED(RoActivateInstance(string(L"Windows.Data.Xml.Dom.XmlDocument"), &plain))) return false;
    IInspectable_QueryInterface(plain, &IID___x_ABI_CWindows_CData_CXml_CDom_CIXmlDocumentIO, (void **)&io);
    IInspectable_QueryInterface(plain, &IID___x_ABI_CWindows_CData_CXml_CDom_CIXmlDocument, (void **)&document);
    if (FAILED(io->lpVtbl->LoadXml(io, string(xml)))) return false;
    RoGetActivationFactory(string(L"Windows.UI.Notifications.ToastNotification"), &IID___x_ABI_CWindows_CUI_CNotifications_CIToastNotificationFactory, (void **)&factory);
    RoGetActivationFactory(string(L"Windows.UI.Notifications.ToastNotificationManager"), &IID___x_ABI_CWindows_CUI_CNotifications_CIToastNotificationManagerStatics, (void **)&manager);
    if (!factory || !manager || FAILED(factory->lpVtbl->CreateToastNotification(factory, document, &toast))) return false;
    toast->lpVtbl->QueryInterface(toast, &IID___x_ABI_CWindows_CUI_CNotifications_CIToastNotification2, (void **)&quiet);
    if (!quiet) return false;
    quiet->lpVtbl->put_SuppressPopup(quiet, TRUE);
    quiet->lpVtbl->put_Tag(quiet, string(tag));
    quiet->lpVtbl->put_Group(quiet, string(L"hall"));
    return SUCCEEDED(manager->lpVtbl->CreateToastNotifierWithId(manager, string(sender), &notifier)) && SUCCEEDED(notifier->lpVtbl->Show(notifier, toast));
}

static int find(const wchar_t *tag) {
    wb_panels_load(NOTES);
    for (int i = 0; i < count; i++) if (!wcscmp(items[i].tag, tag)) return i;
    return -1;
}

// The colour in the middle of an icon's upper edge, and a number that tells its picture from others.
static void look(const wchar_t *id, uint32_t *edge, uint64_t *sum) {
    ICONINFO info = {};
    uint32_t bits[32 * 32] = {};
    BITMAPINFO how = { { sizeof(BITMAPINFOHEADER), 32, -32, 1, 32, BI_RGB } };
    HDC dc = GetDC(nullptr);
    GetIconInfo(app_icon(id, L"", 32), &info);
    GetDIBits(dc, info.hbmColor, 0, 32, bits, &how, DIB_RGB_COLORS);
    ReleaseDC(nullptr, dc);
    DeleteObject(info.hbmColor);
    DeleteObject(info.hbmMask);
    *edge = bits[16];
    *sum = 0;
    for (int i = 0; i < 32 * 32; i++) *sum = *sum * 31 + bits[i];
}

int main(void) {
    wchar_t profile[1600];
    setvbuf(stdout, nullptr, _IONBF, 0);
    CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);

    check(wlan_profile(L"A&B <1>", DOT11_AUTH_ALGO_RSNA_PSK, L"pass<word>", profile, 1600) && wcsstr(profile, L"<name>A&amp;B &lt;1&gt;</name>") && wcsstr(profile, L">pass&lt;word&gt;<")
        && wcsstr(profile, L">WPA2PSK<"), "profile with a password");
    check(wlan_profile(L"Cafe", DOT11_AUTH_ALGO_80211_OPEN, L"", profile, 1600) && wcsstr(profile, L">open<") && !wcsstr(profile, L"sharedKey"), "profile of an open network");
    check(!wlan_profile(L"Home", DOT11_AUTH_ALGO_RSNA_PSK, L"short", profile, 1600), "a password that is too short");
    check(!wlan_profile(L"Work", DOT11_AUTH_ALGO_RSNA, L"long enough", profile, 1600), "a network of a company");

    int speakers = 0, chosen = 0;
    wb_panels_load(SOUND);
    for (int i = 0; i < count; i++) {
        if (items[i].row.kind == SPEAKER) { speakers++; chosen += items[i].row.flags; }
        else check(items[i].volumes > 0 && items[i].row.value >= 0 && items[i].row.value <= 100 && items[i].name[0], "a program's sound");
    }
    check(speakers ? chosen == 1 : !chosen, "one speaker is the chosen one");
    printf("%d speakers, %d programs with sound\n", speakers, count - speakers);

    int adapters = 0, networks = 0;
    wb_panels_load(NETWORK);
    for (int i = 0; i < count; i++) {
        adapters += items[i].row.kind == ADAPTER;
        if (items[i].row.kind != WIRELESS) continue;
        networks++;
        check(adapters && items[i].name[0] && items[i].row.value <= 100, "a network after its adapter");
        for (int k = 0; k < i; k++) check(items[k].row.kind != WIRELESS || wcscmp(items[k].name, items[i].name), "each network once");
    }
    check(wb_panels_join(-1, nullptr, 0) == 2, "no network to join");
    printf("%d adapters, %d networks, Wi-Fi state %d\n", adapters, networks, wb_panels_wifi());

    // Windows' own senders have no entry in Start, only a picture they registered.
    uint32_t edge;
    uint64_t none, settings, update;
    look(L"Hall.Test.Nobody", &edge, &none);
    look(L"Windows.SystemToast.LowDisk", &edge, &settings);
    check(settings != none && !(edge >> 24), "the picture a sender registered");
    look(L"Windows.SystemToast.WindowsUpdate.MoNotification", &edge, &update);
    check(update != none && update != settings && edge == 0xFF0067C0, "a white picture is on a plate");
    // Which of these there are depends on the Windows: a server has no Wi-Fi.
    int inside = 0, shown = 0;
    HKEY senders;
    wchar_t id[256];
    if (!RegOpenKeyExW(HKEY_LOCAL_MACHINE, L"Software\\Classes\\AppUserModelId", 0, KEY_READ, &senders)) {
        for (DWORD i = 0, n = 256; !RegEnumKeyExW(senders, i, id, &n, nullptr, nullptr, nullptr, nullptr); i++, n = 256) {
            wchar_t file[600] = L"";
            DWORD bytes = sizeof file;
            uint64_t picture;
            if (RegGetValueW(senders, id, L"IconUri", RRF_RT_REG_SZ, nullptr, file, &bytes) || wcsncmp(file, L"ms-resource:", 12)) continue;
            look(id, &edge, &picture);
            inside++;
            shown += picture != none;
        }
        RegCloseKey(senders);
    }
    printf("%d of %d pictures inside Windows' resources\n", shown, inside);
    check(!inside || shown, "a picture inside Windows' resources");

    wchar_t named[200];
    name_of(L"Windows.SystemToast.LowDisk", named, 200);
    check(named[0] && named[0] != L'@' && wcsncmp(named, L"Windows.SystemToast", 19), "the name that Windows keeps in a program's resources");
    name_of(L"Hall.Test.Nobody", named, 200);
    check(!wcscmp(named, L"Hall.Test.Nobody"), "a sender without a name keeps its id");

    check(!wb_panels_news(), "no pop-ups of our own beside Explorer");
    alone = true;
    wb_panels_news();
    if (send_note(L"<toast launch='x'><visual><binding template='ToastGeneric'><text>Hall test</text></binding></visual></toast>", L"one")) {
        bool news = false;
        int at = -1;
        for (int i = 0; i < 50 && at < 0; i++) { Sleep(100); at = find(L"one"); }
        check(at >= 0, "a notification is listed");
        if (at >= 0) {
            check(!wcscmp(items[at].id, sender) && wcsstr(items[at].text, L"<text>Hall test</text>") && items[at].name[0] != L'{' && items[at].row.value < 60, "what it says and who sent it");
            int64_t before = newest;
            news = wb_panels_news();
            check(newest > before, "news is noticed");
            check(!wb_panels_news(), "news is told once");
            printf("a pop-up would show: %d\n", news);
            wb_panels_do(at, 3, 0);
            for (int i = 0; i < 50 && at >= 0; i++) { Sleep(100); at = find(L"one"); }
            check(at < 0, "a forgotten notification is gone");
        }
    } else printf("notifications cannot be sent here\n");

    uint8_t text[400];
    size_t n = wb_calendar(2027, 1, text, sizeof text - 1);
    int lines = 0;
    for (size_t i = 0; i < n; i++) lines += text[i] == '\n';
    check(lines == 8, "calendar words");
    wb_panels_load(-1);
    check(!items && !count, "everything let go");
    printf("%d checks, %d failed\n", checks, failed);
    return failed != 0;
}
