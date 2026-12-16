/*
 * Smart451-Diag -- read-only system inspector for the Smart 451 WinCE head unit.
 * Stage 1 / PoC 2. v0.1 ran on the unit 2026-12-16 but was cut off by the shell (no window).
 * v0.2: full-screen window first, progress text, top-level window list, NAND listing.
 *
 * It only reads: OS/CPU/memory/display info, storage roots, registry keys under
 * HKLM\Drivers and a few others, the process/module list, \Windows file names,
 * and coredll.dll's export table (to map import ordinals to names).
 * It writes one text file: <exe dir>\diag_<tick>.txt. No registry/file writes elsewhere.
 *
 * Build: tools/build.sh (CeGCC / arm-mingw32ce, same flags for all four programs).
 */
#include <windows.h>
#include <mmsystem.h>
#include <stdio.h>

static FILE *g_out;

static void P(const char *fmt, ...) {
    va_list ap; va_start(ap, fmt); vfprintf(g_out, fmt, ap); va_end(ap); fflush(g_out);
}
static void PW(const WCHAR *w) {           /* UTF-16 -> UTF-8 line fragment */
    char buf[1024];
    int n = WideCharToMultiByte(CP_UTF8, 0, w, -1, buf, sizeof buf, NULL, NULL);
    if (n > 0) { fputs(buf, g_out); fflush(g_out); }
}

static void sec(const char *t) { P("\n===== %s =====\n", t); }

static void dump_os(void) {
    OSVERSIONINFO v; SYSTEM_INFO si; MEMORYSTATUS ms; HDC dc;
    sec("OS");
    v.dwOSVersionInfoSize = sizeof v;
    if (GetVersionEx(&v)) {
        P("Version %lu.%lu build %lu platform %lu csd=", v.dwMajorVersion, v.dwMinorVersion,
          v.dwBuildNumber, v.dwPlatformId);
        PW(v.szCSDVersion); P("\n");
    }
    sec("CPU");
    GetSystemInfo(&si);
    P("ProcessorArchitecture=%u Type=%lu Level=%u Revision=0x%04x NumCPU=%lu PageSize=%lu\n",
      si.wProcessorArchitecture, si.dwProcessorType, si.wProcessorLevel, si.wProcessorRevision,
      si.dwNumberOfProcessors, si.dwPageSize);
    sec("MEMORY");
    ms.dwLength = sizeof ms; GlobalMemoryStatus(&ms);
    P("Load=%lu%% TotalPhys=%lu AvailPhys=%lu TotalVirtual=%lu AvailVirtual=%lu\n",
      ms.dwMemoryLoad, ms.dwTotalPhys, ms.dwAvailPhys, ms.dwTotalVirtual, ms.dwAvailVirtual);
    sec("DISPLAY");
    dc = GetDC(NULL);
    P("Screen=%dx%d BitsPixel=%d Planes=%d\n", GetSystemMetrics(SM_CXSCREEN),
      GetSystemMetrics(SM_CYSCREEN), GetDeviceCaps(dc, BITSPIXEL), GetDeviceCaps(dc, PLANES));
    ReleaseDC(NULL, dc);
}

static void list_dir(const WCHAR *pattern, int max) {
    WIN32_FIND_DATA fd; HANDLE h = FindFirstFile(pattern, &fd); int n = 0;
    if (h == INVALID_HANDLE_VALUE) { P("  (cannot list, err=%lu)\n", GetLastError()); return; }
    do {
        P("  %c %10lu ", (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) ? 'D' : '-', fd.nFileSizeLow);
        PW(fd.cFileName); P("\n");
    } while (++n < max && FindNextFile(h, &fd));
    FindClose(h);
}

static void dump_storage(void) {
    sec("ROOT (storage mount points)");
    list_dir(L"\\*", 200);
    sec("\\Windows (names only)");
    list_dir(L"\\Windows\\*", 2000);
}

static void dump_reg(HKEY root, const WCHAR *path, int depth) {
    HKEY k; DWORD i; WCHAR name[256], vname[256]; BYTE data[512];
    if (RegOpenKeyEx(root, path, 0, 0, &k) != ERROR_SUCCESS) { P("[missing] "); PW(path); P("\n"); return; }
    P("["); PW(path); P("]\n");
    for (i = 0;; i++) {                       /* values */
        DWORD nl = 256, dl = sizeof data - 2, type;
        if (RegEnumValue(k, i, vname, &nl, NULL, &type, data, &dl) != ERROR_SUCCESS) break;
        P("  "); PW(vname); P(" = ");
        if (type == REG_SZ || type == REG_EXPAND_SZ) { data[dl] = 0; data[dl + 1] = 0; PW((WCHAR *)data); }
        else if (type == REG_DWORD) P("0x%08lx", *(DWORD *)data);
        else P("(type %lu, %lu bytes)", type, dl);
        P("\n");
    }
    if (depth > 0) for (i = 0;; i++) {        /* subkeys */
        DWORD nl = 256; WCHAR sub[600];
        if (RegEnumKeyEx(k, i, name, &nl, NULL, NULL, NULL, NULL) != ERROR_SUCCESS) break;
        _snwprintf(sub, 600, L"%s\\%s", path, name);
        dump_reg(root, sub, depth - 1);
    }
    RegCloseKey(k);
}

static void dump_registry(void) {
    sec("REGISTRY (read-only)");
    dump_reg(HKEY_LOCAL_MACHINE, L"Drivers\\Active", 1);      /* loaded drivers: USB/HCD/serial/audio */
    dump_reg(HKEY_LOCAL_MACHINE, L"Drivers\\BuiltIn", 1);
    dump_reg(HKEY_LOCAL_MACHINE, L"Drivers\\USB", 3);
    dump_reg(HKEY_LOCAL_MACHINE, L"Comm", 2);                 /* network adapters (NDIS) */
    dump_reg(HKEY_LOCAL_MACHINE, L"Ident", 0);
    dump_reg(HKEY_LOCAL_MACHINE, L"Platform", 0);
    dump_reg(HKEY_LOCAL_MACHINE, L"init", 0);                 /* boot launch order (shell) */
    dump_reg(HKEY_LOCAL_MACHINE, L"System\\StorageManager\\Profiles", 1);
}

/* Toolhelp loaded dynamically to avoid an import-lib dependency. */
typedef struct { DWORD dwSize, cntUsage, th32ProcessID, th32DefaultHeapID, th32ModuleID, cntThreads,
                 th32ParentProcessID; LONG pcPriClassBase; DWORD dwFlags; WCHAR szExeFile[MAX_PATH];
                 DWORD th32MemoryBase, th32AccessKey; } PE32X;
typedef HANDLE (WINAPI *SNAP)(DWORD, DWORD);
typedef BOOL (WINAPI *PWALK)(HANDLE, PE32X *);

static void dump_procs(void) {
    HMODULE th = LoadLibrary(L"toolhelp.dll"); SNAP snap; PWALK first, next; HANDLE h; PE32X pe;
    sec("PROCESSES");
    if (!th) { P("toolhelp.dll not available (err=%lu)\n", GetLastError()); return; }
    snap = (SNAP)GetProcAddress(th, L"CreateToolhelp32Snapshot");
    first = (PWALK)GetProcAddress(th, L"Process32First");
    next = (PWALK)GetProcAddress(th, L"Process32Next");
    if (!snap || !first || !next) { P("toolhelp exports missing\n"); return; }
    h = snap(2 /* TH32CS_SNAPPROCESS */, 0);
    pe.dwSize = sizeof pe;
    if (h != INVALID_HANDLE_VALUE && first(h, &pe)) do {
        P("  pid=0x%08lx threads=%lu ", pe.th32ProcessID, pe.cntThreads); PW(pe.szExeFile); P("\n");
    } while (next(h, &pe));
    {
        typedef BOOL (WINAPI *CLOSE)(HANDLE);
        CLOSE cl = (CLOSE)GetProcAddress(th, L"CloseToolhelp32Snapshot");
        if (cl && h != INVALID_HANDLE_VALUE) cl(h);
    }
}

/* Walk coredll's in-memory export table: maps ordinals used by NaviOne/NaviAdaptor to names. */
static void dump_coredll_exports(void) {
    BYTE *b = (BYTE *)GetModuleHandle(L"coredll.dll");
    IMAGE_DOS_HEADER *d; IMAGE_NT_HEADERS *nt; IMAGE_EXPORT_DIRECTORY *e; DWORD i, *names, *funcs; WORD *ords;
    sec("COREDLL EXPORTS (ordinal name)");
    if (!b) { P("GetModuleHandle failed\n"); return; }
    /* No SEH in CeGCC: guard every pointer with IsBadReadPtr instead. ROM (XIP) modules may
       not keep a normal PE header in memory; then this section reports that and stops. */
    d = (IMAGE_DOS_HEADER *)b;
    if (IsBadReadPtr(d, sizeof *d) || d->e_magic != IMAGE_DOS_SIGNATURE) { P("no MZ header in memory\n"); return; }
    nt = (IMAGE_NT_HEADERS *)(b + d->e_lfanew);
    if (IsBadReadPtr(nt, sizeof *nt) || nt->Signature != IMAGE_NT_SIGNATURE) { P("no PE header in memory\n"); return; }
    e = (IMAGE_EXPORT_DIRECTORY *)(b + nt->OptionalHeader.DataDirectory[0].VirtualAddress);
    if (IsBadReadPtr(e, sizeof *e)) { P("export directory not readable\n"); return; }
    names = (DWORD *)(b + e->AddressOfNames); ords = (WORD *)(b + e->AddressOfNameOrdinals);
    funcs = (DWORD *)(b + e->AddressOfFunctions);
    P("base=%p NumberOfFunctions=%lu NumberOfNames=%lu OrdinalBase=%lu\n", b, e->NumberOfFunctions,
      e->NumberOfNames, e->Base);
    if (IsBadReadPtr(names, 4 * e->NumberOfNames) || IsBadReadPtr(ords, 2 * e->NumberOfNames)) return;
    for (i = 0; i < e->NumberOfNames; i++) {
        char *n = (char *)(b + names[i]);
        if (!IsBadReadPtr(n, 1)) P("%lu %s\n", e->Base + ords[i], n);
    }
    (void)funcs;
}

static void dump_audio(void) {
    sec("AUDIO");
    P("waveOutGetNumDevs=%u waveInGetNumDevs=%u\n", waveOutGetNumDevs(), waveInGetNumDevs());
}

static void copy_text_file(const WCHAR *path) {       /* SYSINFO.TXT is read by NaviOne.exe */
    HANDLE h = CreateFile(path, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, 0, NULL);
    char buf[2048]; DWORD n = 0;
    P("["); PW(path); P("] ");
    if (h == INVALID_HANDLE_VALUE) { P("not found (err=%lu)\n", GetLastError()); return; }
    ReadFile(h, buf, sizeof buf - 1, &n, NULL); CloseHandle(h);
    P("%lu bytes (hex): ", n); { DWORD i; for (i = 0; i < n && i < 256; i++) P("%02x", (BYTE)buf[i]); }
    P("\n");
}

/* ---- v0.2: top-level windows (OEM shell protocol) and NAND listing ---- */
static BOOL CALLBACK enum_win(HWND h, LPARAM l) {
    WCHAR cls[128], title[128]; DWORD pid = 0;
    cls[0] = title[0] = 0;
    GetClassName(h, cls, 128); GetWindowText(h, title, 128);
    GetWindowThreadProcessId(h, &pid);
    P("  hwnd=%p pid=0x%08lx vis=%d class=", h, pid, IsWindowVisible(h) ? 1 : 0);
    PW(cls); P(" title="); PW(title); P("\n");
    return TRUE;
}
static void dump_windows(void) { sec("TOP-LEVEL WINDOWS"); EnumWindows(enum_win, 0); }

static void dump_nand(void) {
    sec("NAND FLASH");
    list_dir(L"\\NAND FLASH\\*", 200);
    P("-- \\NAND FLASH\\Program\n"); list_dir(L"\\NAND FLASH\\Program\\*", 500);
    P("-- \\Windows\\Startup\n");    list_dir(L"\\Windows\\Startup\\*", 100);
    P("-- \\Windows\\桌面\n");        list_dir(L"\\Windows\\\x684c\x9762\\*", 100);
}

/* ---- v0.2 UI: the OEM shell ended v0.1 runs that had no window (see docs/TEST_REPORT.md §2).
   So the window comes first, and messages are pumped between sections. ---- */
static HWND g_wnd;
static WCHAR g_status[200] = L"Starting...";
static WCHAR g_outpath[MAX_PATH];
static int g_done;
static DWORD g_t0;

static void pump(void) {
    MSG m;
    while (PeekMessage(&m, NULL, 0, 0, PM_REMOVE)) { TranslateMessage(&m); DispatchMessage(&m); }
}
static void step(const WCHAR *name) {
    _snwprintf(g_status, 200, L"%s  (%lu ms)", name, GetTickCount() - g_t0);
    P("\n[t=%lu ms] step: ", GetTickCount() - g_t0); PW(name); P("\n");
    InvalidateRect(g_wnd, NULL, TRUE); UpdateWindow(g_wnd); pump();
}

static void run_all(void) {
    P("Smart451-Diag v0.2 (read-only)\n");
    step(L"OS / CPU / memory / display"); dump_os();
    step(L"Audio");                       dump_audio();
    step(L"Processes");                   dump_procs();
    step(L"Windows");                     dump_windows();
    step(L"Storage");                     dump_storage();
    step(L"NAND");                        dump_nand();
    step(L"Files");                       copy_text_file(L"\\Windows\\SYSINFO.TXT");
    step(L"Registry");                    dump_registry();
    step(L"coredll exports");             dump_coredll_exports();
    P("\n[t=%lu ms] END\n", GetTickCount() - g_t0);
    fclose(g_out); g_out = NULL;
    _snwprintf(g_status, 200, L"Done. Tap to exit. %s", g_outpath);
    g_done = 1; InvalidateRect(g_wnd, NULL, TRUE);
}

static LRESULT CALLBACK WndProc(HWND h, UINT m, WPARAM w, LPARAM l) {
    switch (m) {
    case WM_PAINT: {
        PAINTSTRUCT ps; RECT r; HDC dc = BeginPaint(h, &ps);
        HBRUSH bg = CreateSolidBrush(RGB(16, 18, 24));
        GetClientRect(h, &r); FillRect(dc, &r, bg); DeleteObject(bg);
        SetBkMode(dc, TRANSPARENT); SetTextColor(dc, RGB(230, 235, 245));
        r.bottom = r.bottom / 2;
        DrawText(dc, L"Smart451-Diag v0.2 (read-only)", -1, &r, DT_CENTER | DT_BOTTOM | DT_SINGLELINE);
        GetClientRect(h, &r); r.top = r.bottom / 2 + 20;
        SetTextColor(dc, g_done ? RGB(120, 220, 140) : RGB(120, 200, 255));
        DrawText(dc, g_status, -1, &r, DT_CENTER | DT_TOP | DT_WORDBREAK);
        EndPaint(h, &ps); return 0;
    }
    case WM_APP: run_all(); return 0;
    case WM_LBUTTONUP: if (g_done) DestroyWindow(h); return 0;
    case WM_DESTROY: PostQuitMessage(0); return 0;
    }
    return DefWindowProc(h, m, w, l);
}

int WINAPI WinMain(HINSTANCE hi, HINSTANCE hp, LPWSTR cmd, int show) {
    WCHAR dir[MAX_PATH], *slash; WNDCLASS wc; MSG msg;
    int cx = GetSystemMetrics(SM_CXSCREEN), cy = GetSystemMetrics(SM_CYSCREEN);
    g_t0 = GetTickCount();
    ZeroMemory(&wc, sizeof wc);
    wc.lpfnWndProc = WndProc; wc.hInstance = hi; wc.lpszClassName = L"Smart451Diag";
    RegisterClass(&wc);
    g_wnd = CreateWindowEx(WS_EX_TOPMOST, wc.lpszClassName, L"Smart451-Diag", WS_POPUP | WS_VISIBLE,
                           0, 0, cx, cy, NULL, NULL, hi, NULL);
    if (!g_wnd) return 1;
    SetForegroundWindow(g_wnd); UpdateWindow(g_wnd);
    GetModuleFileName(NULL, dir, MAX_PATH);
    slash = wcsrchr(dir, L'\\'); if (slash) *slash = 0;
    _snwprintf(g_outpath, MAX_PATH, L"%s\\diag_%lu.txt", dir, g_t0);
    g_out = _wfopen(g_outpath, L"w");
    if (!g_out) { _snwprintf(g_status, 200, L"Cannot create %s", g_outpath); g_done = 1; }
    else PostMessage(g_wnd, WM_APP, 0, 0);
    while (GetMessage(&msg, NULL, 0, 0)) { TranslateMessage(&msg); DispatchMessage(&msg); }
    if (g_out) fclose(g_out);   /* exited early: keep what was written */
    return 0;
}
