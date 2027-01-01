// The media keys while there is no Explorer: they go to the program that Windows counts as the one playing.
#include "host.h"
#include <process.h>
#include <asyncinfo.h>
#include <roapi.h>
#include <winstring.h>

// The headers of GCC do not have these interfaces. Places in them count from 0; the first 6 belong to every WinRT object.
static const GUID MANAGERS = { 0x2050c4ee, 0x11a0, 0x57de, { 0xae, 0xd7, 0xc9, 0x7c, 0x70, 0x33, 0x82, 0x45 } };
static const GUID WAITING = { 0x00000036, 0, 0, { 0xC0, 0, 0, 0, 0, 0, 0, 0x46 } }; // IAsyncInfo
enum { REQUEST = 6, RESULTS = 8, CURRENT = 6, APP = 6, STOP = 12, NEXT = 16, PREVIOUS = 17, TOGGLE = 20 };

typedef HRESULT (STDMETHODCALLTYPE *Get)(void *self, void *out);

static HRESULT get(void *object, int place, void *out) { return ((Get)(*(void ***)object)[place])(object, out); }

static void let_go(void *object) { if (object) IUnknown_Release((IUnknown *)object); }

// Waits for what Windows does elsewhere. Not for the bar's own thread.
static bool done(void *operation) {
    IAsyncInfo *info = nullptr;
    AsyncStatus status = Started;
    if (FAILED(IUnknown_QueryInterface((IUnknown *)operation, &WAITING, (void **)&info))) return false;
    for (int i = 0; i < 100 && SUCCEEDED(IAsyncInfo_get_Status(info, &status)) && status == Started; i++) Sleep(20);
    IAsyncInfo_Release(info);
    return status == Completed;
}

// What plays now, or played last. False when Windows does not tell; `session` is null when there is nothing.
static bool playing(void **session) {
    HSTRING name = nullptr;
    void *managers = nullptr, *asked = nullptr, *manager = nullptr;
    const wchar_t *class = L"Windows.Media.Control.GlobalSystemMediaTransportControlsSessionManager";
    *session = nullptr;
    WindowsCreateString(class, (UINT32)wcslen(class), &name);
    bool ok = SUCCEEDED(RoGetActivationFactory(name, &MANAGERS, &managers)) && SUCCEEDED(get(managers, REQUEST, &asked)) && asked && done(asked)
        && SUCCEEDED(get(asked, RESULTS, &manager)) && manager;
    if (ok) get(manager, CURRENT, session);
    let_go(manager);
    let_go(asked);
    let_go(managers);
    WindowsDeleteString(name);
    return ok;
}

static unsigned __stdcall tell(void *place) {
    void *session, *asked = nullptr;
    RoInitialize(RO_INIT_MULTITHREADED);
    playing(&session);
    if (session && SUCCEEDED(get(session, (int)(intptr_t)place, &asked)) && asked) done(asked);
    let_go(asked);
    let_go(session);
    RoUninitialize();
    return 0;
}

// `key`: as Windows numbers them in WM_APPCOMMAND.
void wb_media(int32_t key) {
    int place = key == APPCOMMAND_MEDIA_PLAY_PAUSE ? TOGGLE : key == APPCOMMAND_MEDIA_NEXTTRACK ? NEXT : key == APPCOMMAND_MEDIA_PREVIOUSTRACK ? PREVIOUS
        : key == APPCOMMAND_MEDIA_STOP ? STOP : 0;
    if (!place) return;
    HANDLE t = (HANDLE)_beginthreadex(nullptr, 0, tell, (void *)(intptr_t)place, 0, nullptr);
    if (t) CloseHandle(t);
}
