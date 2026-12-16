/* Smart451-OS media.c -- local music through DirectShow on a worker thread.
 * Stage 2 Confirmed: quartz.dll, VisualOn MP3/WMA/AAC filters and waveOut exist and waveOut plays.
 * DirectShow playback of an mp3 from Smart451-OS\music was verified on the unit with v0.3.1 / v0.3.2
 * (docs/TEST_REPORT.md). wma / wav and USB sources are not tested.
 * ole32.dll is loaded at run time so the exe keeps importing coredll.dll only. */
#include "s451.h"
#include <stdio.h>

#ifndef EC_COMPLETE
#define EC_COMPLETE 0x01
#endif

static const GUID G_CLSID_FilterGraph = { 0xe436ebb3, 0x524f, 0x11ce, { 0x9f, 0x53, 0x00, 0x20, 0xaf, 0x0b, 0xa7, 0x70 } };
static const GUID G_IID_IGraphBuilder = { 0x56a868a9, 0x0ad4, 0x11ce, { 0xb0, 0x3a, 0x00, 0x20, 0xaf, 0x0b, 0xa7, 0x70 } };
static const GUID G_IID_IMediaControl = { 0x56a868b1, 0x0ad4, 0x11ce, { 0xb0, 0x3a, 0x00, 0x20, 0xaf, 0x0b, 0xa7, 0x70 } };
static const GUID G_IID_IMediaEvent   = { 0x56a868b6, 0x0ad4, 0x11ce, { 0xb0, 0x3a, 0x00, 0x20, 0xaf, 0x0b, 0xa7, 0x70 } };
static const GUID G_IID_IMediaSeeking = { 0x36b73880, 0xc2c8, 0x11cf, { 0x8b, 0x46, 0x00, 0x80, 0x5f, 0x6c, 0xef, 0x60 } };

/* Minimal DirectShow vtables (the CeGCC strmif.h is incomplete). Slot order follows the
 * Windows SDK strmif.h / control.h; only the methods used here are typed. */
typedef void *SLOT;
typedef struct { SLOT QueryInterface, AddRef; ULONG (STDMETHODCALLTYPE *Release)(void *); } UNKV;
typedef struct IGraphBuilder { struct {
    HRESULT (STDMETHODCALLTYPE *QueryInterface)(struct IGraphBuilder *, REFIID, void **);
    SLOT AddRef; ULONG (STDMETHODCALLTYPE *Release)(struct IGraphBuilder *);
    SLOT AddFilter, RemoveFilter, EnumFilters, FindFilterByName, ConnectDirect, Reconnect, Disconnect,
         SetDefaultSyncSource, Connect, Render;
    HRESULT (STDMETHODCALLTYPE *RenderFile)(struct IGraphBuilder *, LPCWSTR, LPCWSTR);
} *lpVtbl; } IGraphBuilder;
typedef struct IMediaControl { struct {
    SLOT QueryInterface, AddRef; ULONG (STDMETHODCALLTYPE *Release)(struct IMediaControl *);
    SLOT GetTypeInfoCount, GetTypeInfo, GetIDsOfNames, Invoke;
    HRESULT (STDMETHODCALLTYPE *Run)(struct IMediaControl *);
    HRESULT (STDMETHODCALLTYPE *Pause)(struct IMediaControl *);
    HRESULT (STDMETHODCALLTYPE *Stop)(struct IMediaControl *);
} *lpVtbl; } IMediaControl;
typedef struct IMediaEvent { struct {
    SLOT QueryInterface, AddRef; ULONG (STDMETHODCALLTYPE *Release)(struct IMediaEvent *);
    SLOT GetTypeInfoCount, GetTypeInfo, GetIDsOfNames, Invoke, GetEventHandle;
    HRESULT (STDMETHODCALLTYPE *GetEvent)(struct IMediaEvent *, long *, LONG_PTR *, LONG_PTR *, long);
    SLOT WaitForCompletion, CancelDefaultHandling, RestoreDefaultHandling;
    HRESULT (STDMETHODCALLTYPE *FreeEventParams)(struct IMediaEvent *, long, LONG_PTR, LONG_PTR);
} *lpVtbl; } IMediaEvent;
typedef struct IMediaSeeking { struct {
    SLOT QueryInterface, AddRef; ULONG (STDMETHODCALLTYPE *Release)(struct IMediaSeeking *);
    SLOT GetCapabilities, CheckCapabilities, IsFormatSupported, QueryPreferredFormat, GetTimeFormat,
         IsUsingTimeFormat, SetTimeFormat;
    HRESULT (STDMETHODCALLTYPE *GetDuration)(struct IMediaSeeking *, LONGLONG *);
    SLOT GetStopPosition;
    HRESULT (STDMETHODCALLTYPE *GetCurrentPosition)(struct IMediaSeeking *, LONGLONG *);
} *lpVtbl; } IMediaSeeking;

typedef HRESULT (WINAPI *PCOINIT)(LPVOID, DWORD);
typedef HRESULT (WINAPI *PCOCREATE)(REFCLSID, LPUNKNOWN, DWORD, REFIID, LPVOID *);
typedef void (WINAPI *PCOUNINIT)(void);

#define MEDIA_MAX 200
static WCHAR (*s_files)[MAX_PATH];        /* heap, MEDIA_MAX entries */
static CRITICAL_SECTION s_cs;
static MediaState s_m;
static HANDLE s_th, s_ready;
static DWORD s_tid;
static HWND s_notify;
static volatile int s_quit;

static IGraphBuilder *g_gb;
static IMediaControl *g_mc;
static IMediaEvent *g_me;
static IMediaSeeking *g_ms;
static PCOCREATE p_create;

static void notify(void) { PostMessage(s_notify, WM_S451_MEDIA, 0, 0); }
static void set_state(int st, long hr) {
    EnterCriticalSection(&s_cs); s_m.state = st; s_m.hr = hr; LeaveCriticalSection(&s_cs); notify();
}

static void release(void) {
    if (g_mc) { g_mc->lpVtbl->Stop(g_mc); g_mc->lpVtbl->Release(g_mc); g_mc = NULL; }
    if (g_me) { g_me->lpVtbl->Release(g_me); g_me = NULL; }
    if (g_ms) { g_ms->lpVtbl->Release(g_ms); g_ms = NULL; }
    if (g_gb) { g_gb->lpVtbl->Release(g_gb); g_gb = NULL; }
}

static int is_audio(const WCHAR *n) {
    const WCHAR *e = wcsrchr(n, L'.');
    if (n[0] == L'.' && n[1] == L'_') return 0;   /* macOS "._name" metadata file, not audio (v0.3.1 car test) */
    return e && (!_wcsicmp(e, L".mp3") || !_wcsicmp(e, L".wma") || !_wcsicmp(e, L".wav"));
}
static void scan_dir(const WCHAR *dir, int depth, int *n) {
    WIN32_FIND_DATA fd; HANDLE h; WCHAR pat[MAX_PATH], full[MAX_PATH];
    _snwprintf(pat, MAX_PATH, L"%s\\*", dir);
    h = FindFirstFile(pat, &fd);
    if (h == INVALID_HANDLE_VALUE) return;
    do {
        if (*n >= MEDIA_MAX) break;
        _snwprintf(full, MAX_PATH, L"%s\\%s", dir, fd.cFileName);
        if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) { if (depth > 0) scan_dir(full, depth - 1, n); }
        else if (is_audio(fd.cFileName)) { wcsncpy(s_files[*n], full, MAX_PATH - 1); s_files[*n][MAX_PATH - 1] = 0; (*n)++; }
    } while (FindNextFile(h, &fd));
    FindClose(h);
}
static void do_scan(void) {
    WCHAR mus[MAX_PATH]; int n = 0;
    EnterCriticalSection(&s_cs); s_m.scanning = 1; LeaveCriticalSection(&s_cs); notify();
    _snwprintf(mus, MAX_PATH, L"%s\\music", g_base);
    EnterCriticalSection(&s_cs);
    scan_dir(mus, 2, &n);                 /* TF card: Smart451-OS\music (never the card root) */
    scan_dir(L"\\USB Disk", 2, &n);       /* USB stick, read-only listing */
    s_m.count = n; s_m.scanning = 0;
    if (s_m.cur >= n) s_m.cur = 0;
    LeaveCriticalSection(&s_cs);
    s_log("media scan count=%d", n);
    notify();
}

static void do_play(int idx) {
    HRESULT hr; WCHAR f[MAX_PATH];
    release();
    EnterCriticalSection(&s_cs);
    if (idx < 0 || idx >= s_m.count) { LeaveCriticalSection(&s_cs); return; }
    s_m.cur = idx; s_m.pos_s = s_m.dur_s = 0; wcscpy(f, s_files[idx]);
    LeaveCriticalSection(&s_cs);
    if (!p_create) { set_state(MS_UNAVAIL, E_NOINTERFACE); return; }
    set_state(MS_LOADING, 0);
    hr = p_create(&G_CLSID_FilterGraph, NULL, CLSCTX_INPROC_SERVER, &G_IID_IGraphBuilder, (void **)&g_gb);
    if (FAILED(hr)) { s_log("media CoCreateInstance(FilterGraph) hr=0x%08lx", hr); set_state(MS_UNAVAIL, hr); return; }
    g_gb->lpVtbl->QueryInterface(g_gb, &G_IID_IMediaControl, (void **)&g_mc);
    g_gb->lpVtbl->QueryInterface(g_gb, &G_IID_IMediaEvent, (void **)&g_me);
    g_gb->lpVtbl->QueryInterface(g_gb, &G_IID_IMediaSeeking, (void **)&g_ms);
    hr = g_gb->lpVtbl->RenderFile(g_gb, f, NULL);
    s_log("media RenderFile hr=0x%08lx file=%s", hr, u8(f));
    if (FAILED(hr) || !g_mc) { release(); set_state(MS_ERROR, hr); return; }
    hr = g_mc->lpVtbl->Run(g_mc);
    if (FAILED(hr)) { s_log("media Run hr=0x%08lx", hr); release(); set_state(MS_ERROR, hr); return; }
    if (g_ms) { LONGLONG d = 0; if (SUCCEEDED(g_ms->lpVtbl->GetDuration(g_ms, &d)))
        { EnterCriticalSection(&s_cs); s_m.dur_s = (DWORD)(d / 10000000); LeaveCriticalSection(&s_cs); } }
    set_state(MS_PLAYING, hr);
}

static void step(int d) {
    int n, c;
    EnterCriticalSection(&s_cs); n = s_m.count; c = s_m.cur; LeaveCriticalSection(&s_cs);
    if (n > 0) do_play((c + d + n) % n);
}

static void handle(UINT cmd, int arg) {
    int st; EnterCriticalSection(&s_cs); st = s_m.state; LeaveCriticalSection(&s_cs);
    switch (cmd) {
    case MC_SCAN: do_scan(); break;
    case MC_PLAY: do_play(arg); break;
    case MC_TOGGLE:
        if (st == MS_PLAYING && g_mc) { g_mc->lpVtbl->Pause(g_mc); set_state(MS_PAUSED, 0); }
        else if (st == MS_PAUSED && g_mc) { g_mc->lpVtbl->Run(g_mc); set_state(MS_PLAYING, 0); }
        else { int c; EnterCriticalSection(&s_cs); c = s_m.cur; LeaveCriticalSection(&s_cs); do_play(c); }
        break;
    case MC_PAUSE: if (st == MS_PLAYING && g_mc) { g_mc->lpVtbl->Pause(g_mc); set_state(MS_PAUSED, 0); } break;
    case MC_STOPPLAY: release(); set_state(MS_IDLE, 0); break;
    case MC_NEXT: step(1); break;
    case MC_PREV: step(-1); break;
    }
}

static DWORD WINAPI media_thread(LPVOID a) {
    HMODULE ole = LoadLibrary(L"ole32.dll"); PCOINIT pinit; PCOUNINIT puninit; MSG m; DWORD last = 0;
    PeekMessage(&m, NULL, 0, 0, PM_NOREMOVE);           /* create the queue before signalling */
    SetEvent(s_ready);
    pinit = ole ? (PCOINIT)GetProcAddress(ole, L"CoInitializeEx") : NULL;
    puninit = ole ? (PCOUNINIT)GetProcAddress(ole, L"CoUninitialize") : NULL;
    p_create = ole ? (PCOCREATE)GetProcAddress(ole, L"CoCreateInstance") : NULL;
    if (pinit) pinit(NULL, 0 /* COINIT_MULTITHREADED */);
    s_log("media ole32=%p coinit=%p cocreate=%p", ole, pinit, p_create);
    do_scan();
    while (!s_quit) {
        while (PeekMessage(&m, NULL, 0, 0, PM_REMOVE)) handle(m.message - WM_APP, (int)m.wParam);
        if (g_me) {
            long code; LONG_PTR p1, p2;
            while (g_me && g_me->lpVtbl->GetEvent(g_me, &code, &p1, &p2, 0) == S_OK) {
                g_me->lpVtbl->FreeEventParams(g_me, code, p1, p2);
                if (code == EC_COMPLETE) { s_log("media complete"); step(1); break; }
            }
        }
        if (g_ms && GetTickCount() - last >= 1000) {
            LONGLONG p = 0;
            last = GetTickCount();
            if (SUCCEEDED(g_ms->lpVtbl->GetCurrentPosition(g_ms, &p))) {
                EnterCriticalSection(&s_cs); s_m.pos_s = (DWORD)(p / 10000000); LeaveCriticalSection(&s_cs); notify();
            }
        }
        Sleep(200);
    }
    release();
    if (puninit) puninit();
    return 0;
}

void media_start(HWND notify_wnd) {
    InitializeCriticalSection(&s_cs);
    memset(&s_m, 0, sizeof s_m);
    s_files = (WCHAR (*)[MAX_PATH])LocalAlloc(LPTR, sizeof(WCHAR) * MAX_PATH * MEDIA_MAX);   /* ~104 KB */
    s_notify = notify_wnd;
    s_ready = CreateEvent(NULL, TRUE, FALSE, NULL);
    s_th = s_files ? CreateThread(NULL, 0, media_thread, NULL, 0, &s_tid) : NULL;
    if (s_th) WaitForSingleObject(s_ready, 2000); else s_m.state = MS_UNAVAIL;
}
void media_stop(void) {
    s_quit = 1;
    if (s_th) { WaitForSingleObject(s_th, 3000); CloseHandle(s_th); s_th = NULL; }
}
void media_cmd(int cmd, int arg) { if (s_tid) PostThreadMessage(s_tid, WM_APP + cmd, (WPARAM)arg, 0); }
void media_get(MediaState *m) { EnterCriticalSection(&s_cs); *m = s_m; LeaveCriticalSection(&s_cs); }
int media_name(int i, WCHAR *out, int n) {
    const WCHAR *s;
    EnterCriticalSection(&s_cs);
    if (i < 0 || i >= s_m.count) { LeaveCriticalSection(&s_cs); out[0] = 0; return 0; }
    s = wcsrchr(s_files[i], L'\\'); s = s ? s + 1 : s_files[i];
    wcsncpy(out, s, n - 1); out[n - 1] = 0;
    LeaveCriticalSection(&s_cs);
    return 1;
}
