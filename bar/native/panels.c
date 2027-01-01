// What the panels over the bar show and change: speakers and the volume of each program, Wi-Fi, and Windows' notifications.
// Each list is read when its panel opens and let go when it closes.
#define INITGUID
#include "host.h"
#include <audiopolicy.h>
#include <endpointvolume.h>
#include <functiondiscoverykeys_devpkey.h>
#include <iphlpapi.h>
#include <knownfolders.h>
#include <mmdeviceapi.h>
#include <propkey.h>
#include <roapi.h>
#include <shellapi.h>
#include <shlobj.h>
#include <shlwapi.h>
#include <windows.ui.notifications.h>
#include <winstring.h>
#include <wlanapi.h>

// Not in MinGW's headers.
static const GUID IID_INotificationActivationCallback = { 0x53e31837, 0x6600, 0x4a81, { 0x93, 0x95, 0x75, 0xcf, 0xfe, 0x74, 0x6f, 0x94 } };
typedef struct Callback {
    struct {
        HRESULT (STDMETHODCALLTYPE *QueryInterface)(struct Callback *, const GUID *, void **);
        ULONG (STDMETHODCALLTYPE *AddRef)(struct Callback *), (STDMETHODCALLTYPE *Release)(struct Callback *);
        HRESULT (STDMETHODCALLTYPE *Activate)(struct Callback *, const wchar_t *id, const wchar_t *words, const void *fields, ULONG count);
    } *lpVtbl;
} Callback;

typedef struct { int32_t kind, value, flags; int64_t icon; } Row;
typedef struct {
    Row row;
    wchar_t name[200], id[300];          // what is shown, and what Windows calls it
    wchar_t *text;                       // a notification's XML
    wchar_t tag[130], group[130];
    ISimpleAudioVolume *volume[8];       // all sessions of a program
    int volumes;
    GUID adapter;
    int auth, cipher;
} Item;

enum { SOUND, NETWORK, NOTES, MAX_ITEMS = 64 };
enum { SPEAKER = 0, PROGRAM = 1, CABLE = 0, WIRELESS = 1, ADAPTER = 2 };

static Item *items;
static int count, shown = -1;

static void clear(void) {
    for (int i = 0; i < count; i++) {
        for (int k = 0; k < items[i].volumes; k++) ISimpleAudioVolume_Release(items[i].volume[k]);
        free(items[i].text);
    }
    count = 0;
}

static Item *add(int kind) {
    if (!items && !(items = calloc(MAX_ITEMS, sizeof *items))) ExitProcess(3);
    if (count == MAX_ITEMS) return nullptr;
    items[count] = (Item){ .row.kind = kind };
    return &items[count++];
}

// ---------------------------------------------------------------- sound

static IMMDeviceEnumerator *devices(void) {
    IMMDeviceEnumerator *all = nullptr;
    CoCreateInstance(&CLSID_MMDeviceEnumerator, nullptr, CLSCTX_ALL, &IID_IMMDeviceEnumerator, (void **)&all);
    return all;
}

static void list_speakers(IMMDeviceEnumerator *all, const wchar_t *chosen) {
    IMMDeviceCollection *list = nullptr;
    UINT n = 0;
    if (FAILED(IMMDeviceEnumerator_EnumAudioEndpoints(all, eRender, DEVICE_STATE_ACTIVE, &list))) return;
    IMMDeviceCollection_GetCount(list, &n);
    for (UINT i = 0; i < n; i++) {
        IMMDevice *one = nullptr;
        IPropertyStore *facts = nullptr;
        wchar_t *id = nullptr;
        PROPVARIANT name = { 0 };
        Item *item;
        if (FAILED(IMMDeviceCollection_Item(list, i, &one))) continue;
        IMMDevice_GetId(one, &id);
        if (id && SUCCEEDED(IMMDevice_OpenPropertyStore(one, STGM_READ, &facts)) && (item = add(SPEAKER))) {
            IPropertyStore_GetValue(facts, &PKEY_Device_FriendlyName, &name);
            lstrcpynW(item->name, name.vt == VT_LPWSTR ? name.pwszVal : L"Speaker", 200);
            lstrcpynW(item->id, id, 300);
            item->row.flags = !wcscmp(id, chosen);
            PropVariantClear(&name);
        }
        if (facts) IPropertyStore_Release(facts);
        CoTaskMemFree(id);
        IMMDevice_Release(one);
    }
    IMMDeviceCollection_Release(list);
}

// A program has one slider for all its sounds. Windows names those of its own "system sounds".
static void add_session(IAudioSessionControl2 *session) {
    AudioSessionState state = AudioSessionStateExpired;
    ISimpleAudioVolume *volume = nullptr;
    wchar_t path[MAX_PATH] = L"";
    DWORD pid = 0;
    IAudioSessionControl2_GetState(session, &state);
    if (state == AudioSessionStateExpired) return;
    bool windows_own = IAudioSessionControl2_IsSystemSoundsSession(session) == S_OK;
    IAudioSessionControl2_GetProcessId(session, &pid);
    if (!windows_own) process_path(pid, path, MAX_PATH);
    if (!windows_own && !path[0]) return;
    if (FAILED(IAudioSessionControl2_QueryInterface(session, &IID_ISimpleAudioVolume, (void **)&volume))) return;
    Item *item = nullptr;
    for (int i = 0; i < count; i++) if (items[i].row.kind == PROGRAM && !wcsicmp(items[i].id, path)) item = &items[i];
    if (!item && (item = add(PROGRAM))) {
        float level = 0;
        BOOL muted = FALSE;
        ISimpleAudioVolume_GetMasterVolume(volume, &level);
        ISimpleAudioVolume_GetMute(volume, &muted);
        item->row.value = (int32_t)(level * 100 + 0.5f);
        item->row.flags = muted != 0;
        lstrcpynW(item->id, path, 300);
        if (windows_own) wcscpy(item->name, L"System sounds");
        else {
            describe(path, item->name, 200);
            item->row.icon = (int64_t)(intptr_t)app_icon(path, path, 32);
        }
    }
    if (item && item->volumes < 8) item->volume[item->volumes++] = volume;
    else ISimpleAudioVolume_Release(volume);
}

static void list_sound(void) {
    IMMDeviceEnumerator *all = devices();
    IMMDevice *device = nullptr;
    IAudioSessionManager2 *manager = nullptr;
    IAudioSessionEnumerator *list = nullptr;
    wchar_t *id = nullptr;
    int n = 0;
    if (!all) return;
    if (SUCCEEDED(IMMDeviceEnumerator_GetDefaultAudioEndpoint(all, eRender, eMultimedia, &device))) IMMDevice_GetId(device, &id);
    list_speakers(all, id ? id : L"");
    if (device && SUCCEEDED(IMMDevice_Activate(device, &IID_IAudioSessionManager2, CLSCTX_ALL, nullptr, (void **)&manager))
        && SUCCEEDED(IAudioSessionManager2_GetSessionEnumerator(manager, &list))) {
        IAudioSessionEnumerator_GetCount(list, &n);
        for (int i = 0; i < n; i++) {
            IAudioSessionControl *one = nullptr;
            IAudioSessionControl2 *session = nullptr;
            if (FAILED(IAudioSessionEnumerator_GetSession(list, i, &one))) continue;
            if (SUCCEEDED(IAudioSessionControl_QueryInterface(one, &IID_IAudioSessionControl2, (void **)&session))) {
                add_session(session);
                IAudioSessionControl2_Release(session);
            }
            IAudioSessionControl_Release(one);
        }
        IAudioSessionEnumerator_Release(list);
    }
    if (manager) IAudioSessionManager2_Release(manager);
    if (device) IMMDevice_Release(device);
    CoTaskMemFree(id);
    IMMDeviceEnumerator_Release(all);
}

// Windows has no public call for this; its own Settings uses the same one.
static void choose_speaker(const wchar_t *id) {
    static const GUID class = { 0x870af99c, 0x171d, 0x4f9e, { 0xaf, 0x0d, 0xe6, 0x3d, 0xf4, 0x0c, 0x2b, 0xc9 } };
    static const GUID face = { 0xf8679f50, 0x850a, 0x41cf, { 0x9c, 0x72, 0x43, 0x0f, 0x29, 0x02, 0x90, 0xc8 } };
    typedef struct Policy { struct { HRESULT (STDMETHODCALLTYPE *slot[14])(struct Policy *, const wchar_t *, ERole); } *table; } Policy;
    Policy *policy = nullptr;
    if (FAILED(CoCreateInstance(&class, nullptr, CLSCTX_ALL, &face, (void **)&policy))) return;
    for (ERole role = eConsole; role <= eCommunications; role++) policy->table->slot[13](policy, id, role);
    IUnknown_Release((IUnknown *)policy);
    forget_speaker();
}

// ---------------------------------------------------------------- network

// Loaded when the panel first opens, as every part of Hall would carry it otherwise.
#define WLAN(X) X(WlanOpenHandle) X(WlanEnumInterfaces) X(WlanGetAvailableNetworkList) X(WlanQueryInterface) X(WlanScan) X(WlanConnect) \
    X(WlanDisconnect) X(WlanSetProfile) X(WlanDeleteProfile) X(WlanSetInterface) X(WlanFreeMemory) X(WlanRegisterNotification)
#define X(name) static typeof(&name) p##name;
WLAN(X)
#undef X

static HANDLE wlan;
static int hidden_names;          // Windows keeps the names of networks back until location is allowed
static volatile LONG joining;     // 1 while a network is joined, 2 when that failed
static wchar_t made_profile[40];  // written by Hall for a password that is not yet proven
static GUID made_for;

static void CALLBACK wlan_news(WLAN_NOTIFICATION_DATA *n, void *) {
    if (n->NotificationSource != WLAN_NOTIFICATION_SOURCE_ACM || !joining || n->dwDataSize < sizeof(WLAN_CONNECTION_NOTIFICATION_DATA)) return;
    const WLAN_CONNECTION_NOTIFICATION_DATA *d = n->pData;
    if (n->NotificationCode == wlan_notification_acm_connection_complete) joining = d->wlanReasonCode == WLAN_REASON_CODE_SUCCESS ? 0 : 2;
    else if (n->NotificationCode == wlan_notification_acm_connection_attempt_fail) joining = 2;
}

static bool wlan_ready(void) {
    static bool tried;
    DWORD version;
    if (tried) return wlan != nullptr;
    tried = true;
    HMODULE dll = LoadLibraryExW(L"wlanapi.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
    if (!dll) return false;
#define X(name) if (!(p##name = (typeof(&name))(void *)GetProcAddress(dll, #name))) return false;
    WLAN(X)
#undef X
    if (pWlanOpenHandle(2, nullptr, &version, &wlan)) { wlan = nullptr; return false; }
    pWlanRegisterNotification(wlan, WLAN_NOTIFICATION_SOURCE_ACM, TRUE, wlan_news, nullptr, nullptr, nullptr);
    return true;
}

static void list_adapter(const GUID *adapter) {
    DWORD size = 0;
    WLAN_RADIO_STATE *radio = nullptr;
    WLAN_AVAILABLE_NETWORK_LIST *list = nullptr;
    bool on = true;
    if (!pWlanQueryInterface(wlan, adapter, wlan_intf_opcode_radio_state, nullptr, &size, (void **)&radio, nullptr)) {
        on = radio->dwNumberOfPhys && radio->PhyRadioState[0].dot11SoftwareRadioState == dot11_radio_state_on
            && radio->PhyRadioState[0].dot11HardwareRadioState == dot11_radio_state_on;
        pWlanFreeMemory(radio);
    }
    Item *item = add(ADAPTER);
    if (!item) return;
    item->row.flags = on;
    item->adapter = *adapter;
    if (!on) return;
    DWORD got = pWlanGetAvailableNetworkList(wlan, adapter, 0, nullptr, &list);
    hidden_names = got == ERROR_ACCESS_DENIED;
    for (DWORD i = 0; !got && i < list->dwNumberOfItems; i++) {
        const WLAN_AVAILABLE_NETWORK *n = &list->Network[i];
        wchar_t name[40];
        int chars = MultiByteToWideChar(CP_UTF8, 0, (const char *)n->dot11Ssid.ucSSID, (int)n->dot11Ssid.uSSIDLength, name, 39);
        name[chars] = 0;
        if (!chars) continue;
        // A network that is known is listed a second time under its profile.
        int at = 0;
        while (at < count && (items[at].row.kind != WIRELESS || wcscmp(items[at].name, name))) at++;
        if (at == count) { if (!(item = add(WIRELESS))) break; }
        else item = &items[at];
        wcscpy(item->name, name);
        item->adapter = *adapter;
        item->auth = n->dot11DefaultAuthAlgorithm;
        item->cipher = n->dot11DefaultCipherAlgorithm;
        item->row.value = (int32_t)n->wlanSignalQuality;
        if (n->dwFlags & WLAN_AVAILABLE_NETWORK_CONNECTED) item->row.flags |= 1;
        if (n->bSecurityEnabled) item->row.flags |= 2;
        if (n->dwFlags & WLAN_AVAILABLE_NETWORK_HAS_PROFILE) { item->row.flags |= 4; lstrcpynW(item->id, n->strProfileName, 300); }
    }
    if (!got) pWlanFreeMemory(list);
}

// Cables that carry an address, and a network's own name for them.
static void list_cables(void) {
    ULONG size = 32768;
    IP_ADAPTER_ADDRESSES *all = malloc(size);
    if (!all) ExitProcess(3);
    if (GetAdaptersAddresses(AF_INET, GAA_FLAG_SKIP_ANYCAST | GAA_FLAG_SKIP_MULTICAST | GAA_FLAG_SKIP_DNS_SERVER | GAA_FLAG_INCLUDE_GATEWAYS, nullptr, all, &size) == NO_ERROR) {
        for (IP_ADAPTER_ADDRESSES *a = all; a; a = a->Next) {
            if (a->OperStatus != IfOperStatusUp || a->IfType == IF_TYPE_SOFTWARE_LOOPBACK || a->IfType == IF_TYPE_IEEE80211 || !a->FirstGatewayAddress || !a->FirstUnicastAddress) continue;
            Item *item = add(CABLE);
            if (!item) break;
            const uint8_t *b = (const uint8_t *)&((const struct sockaddr_in *)a->FirstUnicastAddress->Address.lpSockaddr)->sin_addr;
            lstrcpynW(item->name, a->FriendlyName, 200);
            swprintf(item->id, 300, L"%d.%d.%d.%d", b[0], b[1], b[2], b[3]);
        }
    }
    free(all);
}

static int stronger(const void *a, const void *b) {
    const Row *x = &((const Item *)a)->row, *y = &((const Item *)b)->row;
    int ours = (y->flags & 1) - (x->flags & 1);
    return ours ? ours : y->value - x->value;
}

static void list_network(void) {
    WLAN_INTERFACE_INFO_LIST *list = nullptr;
    list_cables();
    hidden_names = 0;
    if (!wlan_ready() || pWlanEnumInterfaces(wlan, nullptr, &list)) return;
    for (DWORD i = 0; i < list->dwNumberOfItems; i++) {
        list_adapter(&list->InterfaceInfo[i].InterfaceGuid);
        int first = count;
        while (first > 0 && items[first - 1].row.kind == WIRELESS) first--;
        qsort(items + first, (size_t)(count - first), sizeof *items, stronger);
    }
    pWlanFreeMemory(list);
}

static void scan(void) {
    for (int i = 0; i < count; i++) if (items[i].row.kind == ADAPTER && items[i].row.flags) pWlanScan(wlan, &items[i].adapter, nullptr, nullptr, nullptr);
}

static size_t escaped(const wchar_t *from, wchar_t *to) {
    size_t n = 0;
    for (; *from; from++) {
        const wchar_t *as = *from == L'&' ? L"&amp;" : *from == L'<' ? L"&lt;" : *from == L'>' ? L"&gt;" : nullptr;
        if (as) { wcscpy(to + n, as); n += wcslen(as); }
        else to[n++] = *from;
    }
    to[n] = 0;
    return n;
}

// False: this kind of network needs more than a password, or the text cannot be one.
bool wlan_profile(const wchar_t *name, int auth, const wchar_t *password, wchar_t *out, size_t cap) {
    wchar_t ssid[40 * 5], key[64 * 5 + 1];
    const wchar_t *how = auth == DOT11_AUTH_ALGO_RSNA_PSK ? L"WPA2PSK" : auth == DOT11_AUTH_ALGO_WPA3_SAE ? L"WPA3SAE" : auth == DOT11_AUTH_ALGO_WPA_PSK ? L"WPAPSK" : nullptr;
    bool open = auth == DOT11_AUTH_ALGO_80211_OPEN;
    size_t length = wcslen(password);
    if (!open && (!how || length < 8 || length > 63)) return false;
    escaped(name, ssid);
    escaped(password, key);
    int n = swprintf(out, cap, L"<?xml version=\"1.0\"?><WLANProfile xmlns=\"http://www.microsoft.com/networking/WLAN/profile/v1\"><name>%ls</name>"
        L"<SSIDConfig><SSID><name>%ls</name></SSID></SSIDConfig><connectionType>ESS</connectionType><connectionMode>auto</connectionMode><MSM><security>"
        L"<authEncryption><authentication>%ls</authentication><encryption>%ls</encryption><useOneX>false</useOneX></authEncryption>",
        ssid, ssid, open ? L"open" : how, open ? L"none" : L"AES");
    if (n < 0) return false;
    int m = open ? swprintf(out + n, cap - (size_t)n, L"</security></MSM></WLANProfile>")
        : swprintf(out + n, cap - (size_t)n, L"<sharedKey><keyType>passPhrase</keyType><protected>false</protected><keyMaterial>%ls</keyMaterial></sharedKey></security></MSM></WLANProfile>", key);
    return m > 0;
}

static void connect_to(const GUID *adapter, const wchar_t *profile) {
    WLAN_CONNECTION_PARAMETERS how = { .wlanConnectionMode = wlan_connection_mode_profile, .strProfile = profile, .dot11BssType = dot11_BSS_type_infrastructure };
    joining = 1;
    if (pWlanConnect(wlan, adapter, &how, nullptr)) joining = 2;
}

// Joins network `i`. 0: started, 1: this password cannot be right, 2: Windows' own settings have to do it.
int32_t wb_panels_join(int32_t i, const uint8_t *password, size_t len) {
    wchar_t text[80], profile[1600];
    DWORD reason = 0;
    if (shown != NETWORK || i < 0 || i >= count || items[i].row.kind != WIRELESS) return 2;
    Item *n = &items[i];
    made_profile[0] = 0;
    if (n->row.flags & 4) { connect_to(&n->adapter, n->id); return 0; }
    widen(password, len < 70 ? len : 70, text, 80);
    if (!wlan_profile(n->name, n->auth, text, profile, 1600)) return n->auth == DOT11_AUTH_ALGO_RSNA_PSK || n->auth == DOT11_AUTH_ALGO_WPA3_SAE || n->auth == DOT11_AUTH_ALGO_WPA_PSK ? 1 : 2;
    DWORD got = pWlanSetProfile(wlan, &n->adapter, 0, profile, nullptr, TRUE, nullptr, &reason);
    SecureZeroMemory(text, sizeof text);
    SecureZeroMemory(profile, sizeof profile);
    if (got) return 1;
    lstrcpynW(made_profile, n->name, 40);
    made_for = n->adapter;
    connect_to(&n->adapter, n->name);
    return 0;
}

// 0 at rest, 1 joining, 2 failed (told once; a password that did not work is forgotten), 3 names are kept back by Windows.
int32_t wb_panels_wifi(void) {
    if (joining == 2) {
        joining = 0;
        if (made_profile[0]) pWlanDeleteProfile(wlan, &made_for, made_profile, nullptr);
        made_profile[0] = 0;
        return 2;
    }
    return joining ? 1 : hidden_names ? 3 : 0;
}

// ---------------------------------------------------------------- notifications

// Windows keeps them in a database of this user, and brings the library to read it.
typedef struct sqlite3 sqlite3;
typedef struct sqlite3_stmt sqlite3_stmt;
static int (*db_open)(const char *, sqlite3 **, int, const char *), (*db_close)(sqlite3 *), (*db_prepare)(sqlite3 *, const char *, int, sqlite3_stmt **, const char **),
    (*db_step)(sqlite3_stmt *), (*db_end)(sqlite3_stmt *), (*db_bytes)(sqlite3_stmt *, int), (*db_wait)(sqlite3 *, int);
static int64_t (*db_number)(sqlite3_stmt *, int);
static const void *(*db_blob)(sqlite3_stmt *, int);
static sqlite3 *db;
enum { DB_READONLY = 1, DB_ROW = 100 };

static bool db_ready(void) {
    static HMODULE dll;
    if (db) return true;
    if (!dll) {
        dll = LoadLibraryExW(L"winsqlite3.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
        if (!dll) return false;
        db_open = (void *)GetProcAddress(dll, "sqlite3_open_v2");
        db_close = (void *)GetProcAddress(dll, "sqlite3_close");
        db_prepare = (void *)GetProcAddress(dll, "sqlite3_prepare_v2");
        db_step = (void *)GetProcAddress(dll, "sqlite3_step");
        db_end = (void *)GetProcAddress(dll, "sqlite3_finalize");
        db_bytes = (void *)GetProcAddress(dll, "sqlite3_column_bytes");
        db_wait = (void *)GetProcAddress(dll, "sqlite3_busy_timeout");
        db_number = (void *)GetProcAddress(dll, "sqlite3_column_int64");
        db_blob = (void *)GetProcAddress(dll, "sqlite3_column_blob");
    }
    if (!db_open || !db_close || !db_prepare || !db_step || !db_end || !db_bytes || !db_wait || !db_number || !db_blob) return false;
    wchar_t *base = nullptr, path[MAX_PATH];
    uint8_t name[MAX_PATH * 3];
    if (FAILED(SHGetKnownFolderPath(&FOLDERID_LocalAppData, 0, nullptr, &base))) return false;
    swprintf(path, MAX_PATH, L"%ls\\Microsoft\\Windows\\Notifications\\wpndatabase.db", base);
    CoTaskMemFree(base);
    name[narrow(path, name, sizeof name - 1)] = 0;
    if (db_open((const char *)name, &db, DB_READONLY, nullptr)) { db_close(db); db = nullptr; return false; }
    db_wait(db, 100);
    return true;
}

static void db_text(sqlite3_stmt *q, int column, wchar_t *out, int cap) {
    const void *from = db_blob(q, column);
    int n = from ? db_bytes(q, column) : 0;
    widen(from, (size_t)n, out, cap);
}

// A program's own name: that of its entry in Start, or the one it registered for its notifications.
static void name_of(const wchar_t *id, wchar_t *out, int cap) {
    wchar_t path[400];
    IShellItem *item = nullptr;
    wchar_t *name = nullptr;
    DWORD size = (DWORD)cap * 2;
    swprintf(path, 400, L"shell:AppsFolder\\%ls", id);
    lstrcpynW(out, id, cap);
    if (SUCCEEDED(SHCreateItemFromParsingName(path, nullptr, &IID_IShellItem, (void **)&item))) {
        if (SUCCEEDED(IShellItem_GetDisplayName(item, SIGDN_NORMALDISPLAY, &name))) lstrcpynW(out, name, cap);
        CoTaskMemFree(name);
        IShellItem_Release(item);
        return;
    }
    swprintf(path, 400, L"Software\\Classes\\AppUserModelId\\%ls", id);
    wchar_t shown_name[200] = L"";
    size = sizeof shown_name;
    if (RegGetValueW(HKEY_CURRENT_USER, path, L"DisplayName", RRF_RT_REG_SZ | RRF_RT_REG_EXPAND_SZ, nullptr, shown_name, &size) && RegGetValueW(HKEY_LOCAL_MACHINE, path, L"DisplayName", RRF_RT_REG_SZ | RRF_RT_REG_EXPAND_SZ, nullptr, shown_name, &size)) return;
    // Windows' own senders name a text in a program's resources: "@file,-number" or "@{file?resource}".
    if (shown_name[0] == L'@' && FAILED(SHLoadIndirectString(shown_name, shown_name, 200, nullptr))) return;
    if (shown_name[0]) lstrcpynW(out, shown_name, cap);
}

static int64_t newest;  // the last notification a pop-up was made for

static void list_notes(void) {
    sqlite3_stmt *q = nullptr;
    FILETIME t;
    GetSystemTimeAsFileTime(&t);
    int64_t now = (int64_t)t.dwHighDateTime << 32 | t.dwLowDateTime;
    if (!db_ready()) return;
    if (db_prepare(db, "select h.PrimaryId, n.Payload, n.ArrivalTime, n.Tag, n.[Group], n.ExpiryTime from Notification n join NotificationHandler h on h.RecordId = n.HandlerId "
        "where n.Type = 'toast' and n.PayloadType = 'Xml' order by n.ArrivalTime desc limit 50", -1, &q, nullptr)) return;
    while (db_step(q) == DB_ROW) {
        int64_t until = db_number(q, 5);
        if (until && until < now) continue;
        Item *item = add(0);
        if (!item) break;
        db_text(q, 0, item->id, 300);
        int n = db_bytes(q, 1);
        item->text = calloc((size_t)n + 1, sizeof *item->text);
        if (!item->text) ExitProcess(3);
        db_text(q, 1, item->text, n + 1);
        item->row.value = (int32_t)max((now - db_number(q, 2)) / 10000000, 0);
        db_text(q, 3, item->tag, 130);
        db_text(q, 4, item->group, 130);
        // Names and icons take longest: a program is asked once.
        Item *same = nullptr;
        for (Item *i = items; i < item; i++) if (!wcscmp(i->id, item->id)) same = i;
        if (same) { wcscpy(item->name, same->name); item->row.icon = same->row.icon; continue; }
        name_of(item->id, item->name, 200);
        item->row.icon = (int64_t)(intptr_t)app_icon(item->id, L"", 32);
    }
    db_end(q);
}

// True when Windows wrote to the list since the last call with this `version`. Costs no read of the file.
static bool written(int64_t *version) {
    sqlite3_stmt *q = nullptr;
    int64_t now = *version;
    if (!db_ready()) return false;
    if (!db_prepare(db, "pragma data_version", -1, &q, nullptr) && db_step(q) == DB_ROW) now = db_number(q, 0);
    db_end(q);
    bool changed = now != *version;
    *version = now;
    return changed;
}

bool wb_panels_changed(void) {
    static int64_t version = -1;
    return written(&version);
}

// True when a notification came since the last call and nothing fills the screen: the time for a pop-up. It is the first of the list that is then loaded.
bool wb_panels_news(void) {
    static int64_t version = -1;
    sqlite3_stmt *q = nullptr;
    int64_t last = newest;
    bool first = version < 0;
    if (!alone) return false; // Explorer shows them
    if (!written(&version)) return false;
    if (!db_prepare(db, "select max(ArrivalTime) from Notification where Type = 'toast'", -1, &q, nullptr) && db_step(q) == DB_ROW) last = db_number(q, 0);
    db_end(q);
    bool came = last > newest && !first;
    if (last > newest) newest = last;
    QUERY_USER_NOTIFICATION_STATE state = QUNS_ACCEPTS_NOTIFICATIONS;
    SHQueryUserNotificationState(&state);
    return came && state != QUNS_BUSY && state != QUNS_RUNNING_D3D_FULL_SCREEN && state != QUNS_PRESENTATION_MODE;
}

typedef __x_ABI_CWindows_CUI_CNotifications_CIToastNotificationHistory History;
typedef __x_ABI_CWindows_CUI_CNotifications_CIToastNotificationManagerStatics2 Manager;

static HSTRING string(const wchar_t *text) {
    HSTRING s = nullptr;
    WindowsCreateString(text, (UINT32)wcslen(text), &s);
    return s;
}

static void forget_note(const Item *n) {
    static History *history;
    if (!history) {
        Manager *manager = nullptr;
        HSTRING class = string(L"Windows.UI.Notifications.ToastNotificationManager");
        if (SUCCEEDED(RoGetActivationFactory(class, &IID___x_ABI_CWindows_CUI_CNotifications_CIToastNotificationManagerStatics2, (void **)&manager))) {
            manager->lpVtbl->get_History(manager, &history);
            manager->lpVtbl->Release(manager);
        }
        WindowsDeleteString(class);
        if (!history) return;
    }
    HSTRING id = string(n->id), tag = string(n->tag), group = string(n->group);
    if (n->tag[0]) history->lpVtbl->RemoveGroupedTagWithId(history, tag, group, id);
    else history->lpVtbl->ClearWithId(history, id); // Windows can only name one that has a tag
    WindowsDeleteString(id);
    WindowsDeleteString(tag);
    WindowsDeleteString(group);
}

// The component a program registered for clicks on its notifications.
static bool answering(const wchar_t *id, CLSID *out) {
    wchar_t key[400], text[64] = L"";
    DWORD size = sizeof text;
    swprintf(key, 400, L"Software\\Classes\\AppUserModelId\\%ls", id);
    if (!RegGetValueW(HKEY_CURRENT_USER, key, L"CustomActivator", RRF_RT_REG_SZ, nullptr, text, &size)) return SUCCEEDED(CLSIDFromString(text, out));
    size = sizeof text;
    if (!RegGetValueW(HKEY_LOCAL_MACHINE, key, L"CustomActivator", RRF_RT_REG_SZ, nullptr, text, &size)) return SUCCEEDED(CLSIDFromString(text, out));
    IShellItem2 *item = nullptr;
    swprintf(key, 400, L"shell:AppsFolder\\%ls", id);
    if (FAILED(SHCreateItemFromParsingName(key, nullptr, &IID_IShellItem2, (void **)&item))) return false;
    bool found = SUCCEEDED(IShellItem2_GetCLSID(item, &PKEY_AppUserModel_ToastActivatorCLSID, out));
    IShellItem2_Release(item);
    return found;
}

// Opens what notification `i` stands for: an address, or its program with the words it asked for.
void wb_panels_open(int32_t i, const uint8_t *launch, size_t len, bool link) {
    wchar_t words[2048], path[400];
    CLSID class;
    Callback *program = nullptr;
    if (shown != NOTES || i < 0 || i >= count) return;
    const Item *n = &items[i];
    widen(launch, len < 2000 ? len : 2000, words, 2048);
    if (link) {
        ShellExecuteW(nullptr, nullptr, words, nullptr, nullptr, SW_SHOWNORMAL);
    } else if (answering(n->id, &class) && SUCCEEDED(CoCreateInstance(&class, nullptr, CLSCTX_LOCAL_SERVER, &IID_INotificationActivationCallback, (void **)&program))) {
        CoAllowSetForegroundWindow((IUnknown *)program, nullptr);
        program->lpVtbl->Activate(program, n->id, words, nullptr, 0);
        program->lpVtbl->Release(program);
    } else {
        swprintf(path, 400, L"shell:AppsFolder\\%ls", n->id);
        ShellExecuteW(nullptr, nullptr, path, nullptr, nullptr, SW_SHOWNORMAL);
    }
    forget_note(n);
}

// ---------------------------------------------------------------- what Blood calls

// `what`: 0 sound, 1 network, 2 notifications, -1 lets everything go.
int32_t wb_panels_load(int32_t what) {
    bool first = what != shown;
    clear();
    shown = what;
    if (what == SOUND) list_sound();
    else if (what == NETWORK) { list_network(); if (first) scan(); }
    else if (what == NOTES) list_notes();
    else { free(items); items = nullptr; }
    return count;
}

void wb_panels_row(int32_t i, Row *out) { *out = items[i].row; }

// `field`: 0 name, 1 id, 2 the whole notification.
size_t wb_panels_text(int32_t i, int32_t field, uint8_t *out, size_t cap) {
    return narrow(field == 2 ? items[i].text ? items[i].text : L"" : field ? items[i].id : items[i].name, out, cap);
}

// `what`: 0 the row's own click, 1 mute on or off, 2 volume `value`, 3 forget.
void wb_panels_do(int32_t i, int32_t what, int32_t value) {
    if (i < 0 || i >= count) return;
    Item *n = &items[i];
    if (shown == SOUND && n->row.kind == SPEAKER) choose_speaker(n->id);
    else if (shown == SOUND) {
        if (what == 1) n->row.flags ^= 1;
        else if (what == 2) { n->row.value = value; if (value) n->row.flags = 0; }
        for (int k = 0; k < n->volumes; k++) {
            if (what == 2) ISimpleAudioVolume_SetMasterVolume(n->volume[k], (float)value / 100, nullptr);
            ISimpleAudioVolume_SetMute(n->volume[k], n->row.flags & 1, nullptr);
        }
    } else if (shown == NETWORK && n->row.kind == ADAPTER) {
        WLAN_PHY_RADIO_STATE state = { .dot11SoftwareRadioState = n->row.flags ? dot11_radio_state_off : dot11_radio_state_on };
        pWlanSetInterface(wlan, &n->adapter, wlan_intf_opcode_radio_state, sizeof state, &state, nullptr);
    } else if (shown == NETWORK && n->row.kind == WIRELESS && n->row.flags & 1) pWlanDisconnect(wlan, &n->adapter, nullptr);
    else if (shown == NOTES && what == 3) forget_note(n);
}

// Seconds the battery will last. -1: Windows does not know.
int64_t wb_battery_left(void) {
    SYSTEM_POWER_STATUS p;
    return GetSystemPowerStatus(&p) && p.BatteryLifeTime != (DWORD)-1 ? (int64_t)p.BatteryLifeTime : -1;
}

// "year month day first-day-of-the-week", the month's name, and the names of the seven days from Monday, a line each. Month 0 is this one.
size_t wb_calendar(int32_t year, int32_t month, uint8_t *out, size_t cap) {
    SYSTEMTIME now, of;
    DWORD first = 0;
    wchar_t text[400], name[100] = L"", day[16];
    GetLocalTime(&now);
    of = (SYSTEMTIME){ .wYear = (WORD)(month ? year : now.wYear), .wMonth = (WORD)(month ? month : now.wMonth), .wDay = 1 };
    GetLocaleInfoEx(LOCALE_NAME_USER_DEFAULT, LOCALE_IFIRSTDAYOFWEEK | LOCALE_RETURN_NUMBER, (wchar_t *)&first, sizeof first / 2);
    GetDateFormatEx(LOCALE_NAME_USER_DEFAULT, 0, &of, L"MMMM yyyy", name, 100, nullptr);
    int n = swprintf(text, 400, L"%d %d %d %d\n%ls", now.wYear, now.wMonth, now.wDay, (int)first, name);
    for (LCTYPE i = 0; i < 7; i++) {
        day[0] = 0;
        GetLocaleInfoEx(LOCALE_NAME_USER_DEFAULT, LOCALE_SSHORTESTDAYNAME1 + i, day, 16);
        n += swprintf(text + n, 400 - (size_t)n, L"\n%ls", day);
    }
    return narrow(text, out, cap);
}

// ---------------------------------------------------------------- the password

static HWND password;
static WNDPROC password_edit;
static HFONT password_font;
static HBRUSH password_back;
static COLORREF password_colors[2];

static LRESULT CALLBACK password_proc(HWND h, UINT m, WPARAM wp, LPARAM lp) {
    if (m == WM_KEYDOWN && (wp == VK_RETURN || wp == VK_ESCAPE)) { emit(EV_KEY, PANEL, (int)wp, 0, 0); return 0; }
    if (m == WM_CHAR && (wp == '\r' || wp == 27)) return 0;
    return CallWindowProcW(password_edit, h, m, wp, lp);
}

LRESULT password_color(HDC dc) {
    SetTextColor(dc, password_colors[0]);
    SetBkColor(dc, password_colors[1]);
    return (LRESULT)password_back;
}

// Shows the field at its place and takes the keyboard; a width of 0 puts it away.
void wb_panels_field(int32_t x, int32_t y, int32_t w, int32_t h, int32_t size, uint32_t color, uint32_t back) {
    HWND panel = surfaces[PANEL].hwnd;
    if (!w) {
        if (password) DestroyWindow(password);
        password = nullptr;
        return;
    }
    password_colors[0] = gdi(color);
    password_colors[1] = gdi(back);
    if (password_back) DeleteObject(password_back);
    password_back = CreateSolidBrush(password_colors[1]);
    bool fresh = !password;
    if (fresh) {
        password = CreateWindowExW(0, L"EDIT", nullptr, WS_CHILD | WS_VISIBLE | ES_AUTOHSCROLL | ES_PASSWORD, 0, 0, 0, 0, panel, nullptr, GetModuleHandleW(nullptr), nullptr);
        password_edit = (WNDPROC)SetWindowLongPtrW(password, GWLP_WNDPROC, (LONG_PTR)password_proc);
        SendMessageW(password, EM_SETLIMITTEXT, 63, 0);
    }
    if (password_font) DeleteObject(password_font);
    password_font = CreateFontW(-size, 0, 0, 0, FW_NORMAL, 0, 0, 0, DEFAULT_CHARSET, 0, 0, CLEARTYPE_QUALITY, 0, L"Segoe UI");
    SendMessageW(password, WM_SETFONT, (WPARAM)password_font, FALSE);
    SetWindowPos(password, HWND_TOP, x, y, w, h, SWP_NOACTIVATE);
    if (fresh) { SetForegroundWindow(panel); SetFocus(password); }
}

size_t wb_panels_password(uint8_t *out, size_t cap) {
    wchar_t text[80] = L"";
    if (password) GetWindowTextW(password, text, 80);
    size_t n = narrow(text, out, cap);
    SecureZeroMemory(text, sizeof text);
    return n;
}
