/*
 * Smart451-Probe v0.2 -- Stage 2/4 hardware / OEM capability probe for the RoadRover TT4X0BD unit.
 * Windows CE 6.0, ARMV4I, 800x480. Built with CeGCC (tools/build.sh).
 *
 * Rules (docs/PLATFORM_ANALYSIS.md §5):
 *  - Read-only toward the device. The only writes go to the TF card:
 *      <exe dir>\probe_<tick>.log  and  \Storage Card\Smart451-OS\analysis\oem\ (copies of OEM files).
 *  - No IOCTLs, no writes to COM ports, no SetCommState/SetCommTimeouts, no registry writes.
 *  - COM8: (raw GPS, used by the shell / navigation) is never opened. GPS is read through
 *    GPSID (gpsapi.dll) and its shared multiplexer port COM1: only.
 *  - Every result printed is what the API returned. Nothing is simulated.
 *
 * UI: full-screen list of probes. Tap a row = run that probe. "Run All" runs all in order.
 * Each probe runs in its own thread with a timeout, so the UI never blocks. "Exit" always works.
 *
 * Log format (one block per probe run):
 *   @begin item=<name> t=<ms since start>
 *   ...detail lines...
 *   @end item=<name> status=<OK|FAIL|TIMEOUT|UNAVAILABLE> ms=<duration> note="<summary>"
 */
#include <windows.h>
#include <mmsystem.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* ------------------------------------------------------------------ logging */
static CRITICAL_SECTION g_cs;
static FILE *g_log;
static char g_lb[32768];
static int g_ln;
static DWORD g_t0;

static void lflush(void) {
    if (g_log && g_ln) { fwrite(g_lb, 1, g_ln, g_log); fflush(g_log); }
    g_ln = 0;
}
static void L(const char *fmt, ...) {
    va_list ap; int n;
    EnterCriticalSection(&g_cs);
    if (g_log) {
        if (g_ln > (int)sizeof g_lb - 2048) lflush();
        va_start(ap, fmt);
        n = _vsnprintf(g_lb + g_ln, sizeof g_lb - g_ln - 1, fmt, ap);
        va_end(ap);
        if (n > 0) g_ln += n;
    }
    LeaveCriticalSection(&g_cs);
}
static const char *U8(const WCHAR *w) {          /* UTF-16 -> UTF-8, ring of 4 buffers */
    static char buf[4][600]; static int k;
    char *b = buf[k++ & 3];
    if (!w) return "(null)";
    if (WideCharToMultiByte(CP_UTF8, 0, w, -1, b, 600, NULL, NULL) <= 0) b[0] = 0;
    return b;
}
static void LF(void) { EnterCriticalSection(&g_cs); lflush(); LeaveCriticalSection(&g_cs); }
static DWORD now(void) { return GetTickCount() - g_t0; }

/* ------------------------------------------------------------------ items */
typedef int (*PROBE)(char *note);      /* returns status index, fills note (<=120 chars) */
enum { ST_PENDING, ST_RUNNING, ST_OK, ST_FAIL, ST_TIMEOUT, ST_UNAVAIL };
static const char *ST_NAME[] = { "PENDING", "RUNNING", "OK", "FAIL", "TIMEOUT", "UNAVAILABLE" };
static const WCHAR *ST_W[] = { L"-", L"running", L"OK", L"FAIL", L"TIMEOUT", L"N/A" };

typedef struct { const WCHAR *label; const char *name; PROBE fn; DWORD timeout; int st; DWORD ms;
                 char note[128]; } ITEM;

static HWND g_wnd;
static volatile int g_busy, g_quit;
static WCHAR g_dir[MAX_PATH];        /* exe directory */
static HFONT g_font, g_big;

/* forward */
static int p_system(char *), p_shell(char *), p_files(char *), p_registry(char *), p_gps(char *),
           p_display(char *), p_audio(char *), p_btfm(char *), p_usb(char *), p_oemcopy(char *),
           p_touch(char *), p_switch(char *), p_capture(char *);

static ITEM g_items[] = {
    { L"System (CPU / RAM / processes / modules)", "System",   p_system,   20000 },
    { L"OEM Shell windows",                        "Shell",    p_shell,     8000 },
    { L"Internal storage tree",                    "Files",    p_files,    40000 },
    { L"Registry (targeted, read-only)",           "Registry", p_registry, 40000 },
    { L"GPS (GPSID + COM1 read-only)",             "GPS",      p_gps,      20000 },
    { L"Display / GDI speed",                      "Display",  p_display,  15000 },
    { L"Audio (caps + short tone)",                "Audio",    p_audio,    10000 },
    { L"Bluetooth / FM (read-only)",               "BTFM",     p_btfm,      8000 },
    { L"USB storage",                              "USB",      p_usb,      15000 },
    { L"Copy OEM files to TF card",                "OemCopy",  p_oemcopy, 180000 },
    { L"Touch test (tap the 5 targets)",           "Touch",    p_touch,    25000 },
    { L"Shell switch (hide 10 s, come back)",      "Switch",   p_switch,   25000 },
    { L"Capture OEM page (hide 12 s, screenshot)", "Capture",  p_capture,  40000 },
};
#define NITEMS (int)(sizeof g_items / sizeof g_items[0])

#define WM_REPAINT (WM_APP + 1)
static void repaint(void) { if (g_wnd) PostMessage(g_wnd, WM_REPAINT, 0, 0); }

/* ------------------------------------------------------------------ small helpers */
typedef HANDLE (WINAPI *SNAP)(DWORD, DWORD);
typedef BOOL (WINAPI *WALK)(HANDLE, void *);
typedef BOOL (WINAPI *CLOSESNAP)(HANDLE);
typedef struct { DWORD dwSize, cntUsage, th32ProcessID, th32DefaultHeapID, th32ModuleID, cntThreads,
                 th32ParentProcessID; LONG pcPriClassBase; DWORD dwFlags; WCHAR szExeFile[MAX_PATH];
                 DWORD th32MemoryBase, th32AccessKey; } PE32X;
typedef struct { DWORD dwSize, th32ModuleID, th32ProcessID, GlblcntUsage, ProccntUsage; BYTE *modBaseAddr;
                 DWORD modBaseSize; HMODULE hModule; WCHAR szModule[256]; WCHAR szExePath[MAX_PATH];
                 DWORD dwFlags; } ME32X;
static SNAP t_snap; static WALK t_pf, t_pn, t_mf, t_mn; static CLOSESNAP t_close;

static int load_toolhelp(void) {
    HMODULE th;
    if (t_snap) return 1;
    th = LoadLibrary(L"toolhelp.dll");
    if (!th) return 0;
    t_snap = (SNAP)GetProcAddress(th, L"CreateToolhelp32Snapshot");
    t_pf = (WALK)GetProcAddress(th, L"Process32First"); t_pn = (WALK)GetProcAddress(th, L"Process32Next");
    t_mf = (WALK)GetProcAddress(th, L"Module32First");  t_mn = (WALK)GetProcAddress(th, L"Module32Next");
    t_close = (CLOSESNAP)GetProcAddress(th, L"CloseToolhelp32Snapshot");
    return t_snap && t_pf && t_pn;
}

static int file_exists(const WCHAR *p) { return GetFileAttributes(p) != 0xFFFFFFFF; }

static void dump_reg(HKEY root, const char *rootname, const WCHAR *path, int depth) {
    HKEY k; DWORD i; WCHAR name[256], vname[256]; BYTE data[600]; LONG rc;
    rc = RegOpenKeyEx(root, path, 0, 0, &k);
    if (rc != ERROR_SUCCESS) { L("[%s\\%s] (open rc=%ld)\n", rootname, U8(path), rc); return; }
    L("[%s\\%s]\n", rootname, U8(path));
    for (i = 0; i < 400; i++) {
        DWORD nl = 256, dl = sizeof data - 2, type;
        if (RegEnumValue(k, i, vname, &nl, NULL, &type, data, &dl) != ERROR_SUCCESS) break;
        data[dl] = 0; data[dl + 1] = 0;
        if (type == REG_SZ || type == REG_EXPAND_SZ) L("  %s = \"%s\"\n", U8(vname), U8((WCHAR *)data));
        else if (type == REG_DWORD) L("  %s = dword:0x%08lx\n", U8(vname), *(DWORD *)data);
        else if (type == REG_MULTI_SZ) {
            WCHAR *s = (WCHAR *)data; L("  %s = multi:", U8(vname));
            while (*s && (BYTE *)s < data + dl) { L(" \"%s\"", U8(s)); s += wcslen(s) + 1; }
            L("\n");
        } else {
            DWORD j; L("  %s = hex(%lu):", U8(vname), type);
            for (j = 0; j < dl && j < 64; j++) L("%02x", data[j]);
            L(dl > 64 ? "...(%lu bytes)\n" : "\n", dl);
        }
    }
    if (depth > 0) for (i = 0; i < 400; i++) {
        DWORD nl = 256; WCHAR sub[520];
        if (RegEnumKeyEx(k, i, name, &nl, NULL, NULL, NULL, NULL) != ERROR_SUCCESS) break;
        _snwprintf(sub, 520, L"%s\\%s", path, name); sub[519] = 0;
        dump_reg(root, rootname, sub, depth - 1);
    }
    RegCloseKey(k);
}

/* recursive directory walk; cb returns nothing; limited depth and count */
typedef void (*WALKCB)(const WCHAR *path, const WIN32_FIND_DATA *fd, void *ctx);
static int walk(const WCHAR *dir, int depth, int *budget, WALKCB cb, void *ctx) {
    WIN32_FIND_DATA fd; HANDLE h; WCHAR pat[MAX_PATH], full[MAX_PATH];
    _snwprintf(pat, MAX_PATH, L"%s\\*", dir); pat[MAX_PATH - 1] = 0;
    h = FindFirstFile(pat, &fd);
    if (h == INVALID_HANDLE_VALUE) { L("  (cannot list %s err=%lu)\n", U8(dir), GetLastError()); return 0; }
    do {
        if (g_quit || --*budget < 0) break;
        _snwprintf(full, MAX_PATH, L"%s\\%s", dir, fd.cFileName); full[MAX_PATH - 1] = 0;
        cb(full, &fd, ctx);
        if ((fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) && depth > 0)
            walk(full, depth - 1, budget, cb, ctx);
    } while (FindNextFile(h, &fd));
    FindClose(h);
    return 1;
}

/* ------------------------------------------------------------------ probes */
static int p_system(char *note) {
    OSVERSIONINFO v; SYSTEM_INFO si; MEMORYSTATUS ms; DWORD t, i, idle0, idle1, t1;
    volatile DWORD acc = 0; typedef DWORD (WINAPI *GIT)(void);
    GIT gi = (GIT)GetProcAddress(GetModuleHandle(L"coredll.dll"), L"GetIdleTime");
    HANDLE h; PE32X pe; int nproc = 0;

    v.dwOSVersionInfoSize = sizeof v; GetVersionEx(&v);
    L("os=%lu.%lu build=%lu platform=%lu\n", v.dwMajorVersion, v.dwMinorVersion, v.dwBuildNumber, v.dwPlatformId);
    GetSystemInfo(&si);
    L("cpu arch=%u type=%lu level=%u rev=0x%04x n=%lu page=%lu minapp=%p maxapp=%p\n", si.wProcessorArchitecture,
      si.dwProcessorType, si.wProcessorLevel, si.wProcessorRevision, si.dwNumberOfProcessors, si.dwPageSize,
      si.lpMinimumApplicationAddress, si.lpMaximumApplicationAddress);
    ms.dwLength = sizeof ms; GlobalMemoryStatus(&ms);
    L("mem load=%lu%% phys=%lu avail=%lu virt=%lu availvirt=%lu\n", ms.dwMemoryLoad, ms.dwTotalPhys,
      ms.dwAvailPhys, ms.dwTotalVirtual, ms.dwAvailVirtual);
    /* CPU load over 1 s, from the kernel idle counter */
    if (gi) {
        idle0 = gi(); t = GetTickCount(); Sleep(1000); idle1 = gi(); t1 = GetTickCount();
        L("cpu_idle_ms=%lu of %lu ms -> load=%lu%%\n", idle1 - idle0, t1 - t,
          t1 > t ? 100 - (idle1 - idle0) * 100 / (t1 - t) : 0);
    } else L("GetIdleTime not exported\n");
    /* integer loop benchmark: 20M add/xor iterations */
    t = GetTickCount();
    for (i = 0; i < 20000000; i++) acc += i ^ (acc >> 3);
    t1 = GetTickCount() - t;
    L("bench_int_20M_ms=%lu (acc=%lu)\n", t1, acc);
    if (!load_toolhelp()) { L("toolhelp.dll unavailable err=%lu\n", GetLastError());
        sprintf(note, "CE %lu.%lu, %lu KB free, toolhelp missing", v.dwMajorVersion, v.dwMinorVersion,
                ms.dwAvailPhys / 1024); return ST_OK; }
    h = t_snap(2, 0); pe.dwSize = sizeof pe;
    if (h != INVALID_HANDLE_VALUE && t_pf(h, &pe)) do {
        HANDLE hm; ME32X me; int nm = 0;
        nproc++;
        L("proc pid=0x%08lx parent=0x%08lx threads=%lu base=0x%08lx exe=%s\n", pe.th32ProcessID,
          pe.th32ParentProcessID, pe.cntThreads, pe.th32MemoryBase, U8(pe.szExeFile));
        if (t_mf && t_mn) {
            hm = t_snap(8, pe.th32ProcessID); me.dwSize = sizeof me;
            if (hm != INVALID_HANDLE_VALUE) {
                if (t_mf(hm, &me)) do {
                    L("  mod base=%p size=%lu path=%s\n", me.modBaseAddr, me.modBaseSize, U8(me.szExePath));
                    nm++;
                } while (nm < 200 && t_mn(hm, &me));
                if (t_close) t_close(hm);
            } else L("  modules: snapshot err=%lu\n", GetLastError());
        }
    } while (t_pn(h, &pe));
    if (h != INVALID_HANDLE_VALUE && t_close) t_close(h);
    sprintf(note, "CE %lu.%lu b%lu, free %lu KB, bench %lu ms, %d procs", v.dwMajorVersion, v.dwMinorVersion,
            v.dwBuildNumber, ms.dwAvailPhys / 1024, t1, nproc);
    return ST_OK;
}

static int g_nwin;
static BOOL child_cb(HWND h, LPARAM depth) {
    WCHAR cls[96], txt[96]; RECT r;
    cls[0] = txt[0] = 0; GetClassName(h, cls, 96); GetWindowText(h, txt, 96); GetWindowRect(h, &r);
    L("    %*schild hwnd=%p id=%ld vis=%d cls=%s text=\"%s\" rect=%ld,%ld,%ld,%ld\n", (int)depth * 2, "", h,
      GetWindowLong(h, GWL_ID), IsWindowVisible(h) ? 1 : 0, U8(cls), U8(txt), r.left, r.top, r.right, r.bottom);
    return TRUE;
}
/* CE 6 has no EnumChildWindows: walk GW_CHILD / GW_HWNDNEXT, 3 levels, 300 windows max. */
static void walk_children(HWND parent, int depth, int *budget) {
    HWND c = GetWindow(parent, GW_CHILD);
    while (c && --*budget > 0) {
        child_cb(c, depth);
        if (depth < 3) walk_children(c, depth + 1, budget);
        c = GetWindow(c, GW_HWNDNEXT);
    }
}
static BOOL CALLBACK top_cb(HWND h, LPARAM l) {
    WCHAR cls[96], txt[96]; RECT r; DWORD pid = 0;
    cls[0] = txt[0] = 0; GetClassName(h, cls, 96); GetWindowText(h, txt, 96); GetWindowRect(h, &r);
    GetWindowThreadProcessId(h, &pid);
    L("top hwnd=%p pid=0x%08lx vis=%d style=0x%08lx ex=0x%08lx cls=%s title=\"%s\" rect=%ld,%ld,%ld,%ld\n", h, pid,
      IsWindowVisible(h) ? 1 : 0, GetWindowLong(h, GWL_STYLE), GetWindowLong(h, GWL_EXSTYLE), U8(cls), U8(txt),
      r.left, r.top, r.right, r.bottom);
    if (h != g_wnd) { int b = 300; walk_children(h, 1, &b); }
    g_nwin++;
    return TRUE;
}
static int p_shell(char *note) {
    HWND mgr = FindWindow(L"Roadrover Manager", NULL), fg = GetForegroundWindow();
    WCHAR cls[96] = L"";
    g_nwin = 0;
    if (fg) GetClassName(fg, cls, 96);
    L("foreground hwnd=%p cls=%s\n", fg, U8(cls));
    L("FindWindow(\"Roadrover Manager\")=%p\n", mgr);
    EnumWindows(top_cb, 0);
    sprintf(note, "%d top windows, Roadrover Manager %s", g_nwin, mgr ? "found" : "NOT found");
    return mgr ? ST_OK : ST_FAIL;
}

typedef struct { int files, dirs; DWORD bytes; } TREE;
static void tree_cb(const WCHAR *p, const WIN32_FIND_DATA *fd, void *ctx) {
    TREE *t = (TREE *)ctx; SYSTEMTIME st; FileTimeToSystemTime(&fd->ftLastWriteTime, &st);
    if (fd->dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) { t->dirs++; L("D %s\n", U8(p)); }
    else { t->files++; t->bytes += fd->nFileSizeLow;
        L("F %10lu %04u-%02u-%02u %02u:%02u attr=0x%lx %s\n", fd->nFileSizeLow, st.wYear, st.wMonth, st.wDay,
          st.wHour, st.wMinute, fd->dwFileAttributes, U8(p)); }
}
static const WCHAR *ROOTS[] = { L"\\StaticStore", L"\\NAND FLASH", L"\\Program Files", L"\\My Documents",
                                L"\\Temp", L"\\Windows\\\x684c\x9762", L"\\Windows\\\x7a0b\x5e8f", NULL };
static int p_files(char *note) {
    TREE t = { 0, 0, 0 }; int i, budget = 6000;
    for (i = 0; ROOTS[i]; i++) { L("== %s\n", U8(ROOTS[i])); walk(ROOTS[i], 6, &budget, tree_cb, &t); }
    L("manager_candidates:");
    {   static const WCHAR *c[] = { L"\\StaticStore\\Manager.exe", L"\\Windows\\Manager.exe",
                                    L"\\NAND FLASH\\Manager.exe", NULL };
        for (i = 0; c[i]; i++) L(" %s=%d", U8(c[i]), file_exists(c[i]));
        L("\n"); }
    sprintf(note, "%d files, %d dirs, %lu KB%s", t.files, t.dirs, t.bytes / 1024, budget < 0 ? " (capped)" : "");
    return ST_OK;
}

static int p_registry(char *note) {
    static const WCHAR *bi[] = { L"GPS", L"Radio", L"KEY", L"PMO", L"WAVPROXY", L"DSP", L"USBOTG1", L"VGD",
        L"Serial0", L"Serial1", L"Serial2", L"Serial3", L"Serial4", L"Serial5", L"SPI0", L"SPI1",
        L"I2C1", L"I2C2", L"FlashDrv", L"SDIOStandardHC", NULL };
    int i; WCHAR p[128];
    dump_reg(HKEY_LOCAL_MACHINE, "HKLM", L"init", 0);
    dump_reg(HKEY_LOCAL_MACHINE, "HKLM", L"Software", 3);
    dump_reg(HKEY_CURRENT_USER, "HKCU", L"Software", 3);
    dump_reg(HKEY_CURRENT_USER, "HKCU", L"ControlPanel", 2);
    dump_reg(HKEY_LOCAL_MACHINE, "HKLM", L"System\\CurrentControlSet\\GPS Intermediate Driver", 3);
    for (i = 0; bi[i]; i++) { _snwprintf(p, 128, L"Drivers\\BuiltIn\\%s", bi[i]); dump_reg(HKEY_LOCAL_MACHINE, "HKLM", p, 1); }
    dump_reg(HKEY_LOCAL_MACHINE, "HKLM", L"Drivers\\USB", 3);
    dump_reg(HKEY_LOCAL_MACHINE, "HKLM", L"Drivers\\USBOTG", 2);
    dump_reg(HKEY_LOCAL_MACHINE, "HKLM", L"Drivers\\Display", 2);
    dump_reg(HKEY_LOCAL_MACHINE, "HKLM", L"Drivers\\Touch", 1);
    dump_reg(HKEY_LOCAL_MACHINE, "HKLM", L"System\\StorageManager\\AutoLoad", 2);
    dump_reg(HKEY_LOCAL_MACHINE, "HKLM", L"System\\StorageManager\\Profiles\\USBHDProfile", 1);
    dump_reg(HKEY_LOCAL_MACHINE, "HKLM", L"Audio", 2);
    dump_reg(HKEY_LOCAL_MACHINE, "HKLM", L"Comm", 1);
    dump_reg(HKEY_LOCAL_MACHINE, "HKLM", L"Services", 1);
    strcpy(note, "dumped (see log)");
    return ST_OK;
}

/* GPS_POSITION from gpsapi.h (GPS_VERSION_1); laid out explicitly, 344 bytes. */
typedef struct {
    DWORD dwVersion, dwSize, dwValidFields, dwFlags; SYSTEMTIME stUTCTime;
    double dblLatitude, dblLongitude; float flSpeed, flHeading; double dblMagneticVariation;
    float flAltitudeWRTSeaLevel, flAltitudeWRTEllipsoid; int FixQuality, FixType, SelectionType;
    float flPDOP, flHDOP, flVDOP; DWORD dwSatelliteCount, rgdwSatellitesUsedPRNs[12], dwSatellitesInView,
    rgdwSatellitesInViewPRNs[12]; int rgElev[12], rgAzim[12], rgSNR[12];
} GPSPOS;
typedef HANDLE (WINAPI *GOPEN)(HANDLE, HANDLE, const WCHAR *, DWORD);
typedef DWORD (WINAPI *GGETPOS)(HANDLE, GPSPOS *, DWORD, DWORD);
typedef DWORD (WINAPI *GCLOSE)(HANDLE);

static int p_gps(char *note) {
    HMODULE g = LoadLibrary(L"gpsapi.dll"); int got = 0, nmea = 0, rmc = 0, gga = 0; DWORD t;
    L("sizeof(GPSPOS)=%u\n", (unsigned)sizeof(GPSPOS));
    if (g) {
        GOPEN op = (GOPEN)GetProcAddress(g, L"GPSOpenDevice");
        GGETPOS gp = (GGETPOS)GetProcAddress(g, L"GPSGetPosition");
        GCLOSE cl = (GCLOSE)GetProcAddress(g, L"GPSCloseDevice");
        HANDLE h = op ? op(NULL, NULL, NULL, 0) : NULL;
        L("gpsapi: open=%p (err=%lu) getpos=%p\n", h, h ? 0 : GetLastError(), gp);
        if (h && gp) {
            int i;
            for (i = 0; i < 6 && !g_quit; i++) {
                GPSPOS p; DWORD rc;
                memset(&p, 0, sizeof p); p.dwVersion = 1; p.dwSize = sizeof p;
                rc = gp(h, &p, 3000, 0);
                L("pos[%d] rc=%lu valid=0x%04lx utc=%04u-%02u-%02u %02u:%02u:%02u lat=%.6f lon=%.6f "
                  "speed_kn=%.2f head=%.1f alt=%.1f fixq=%d fixt=%d sats=%lu inview=%lu hdop=%.1f\n", i, rc,
                  p.dwValidFields, p.stUTCTime.wYear, p.stUTCTime.wMonth, p.stUTCTime.wDay, p.stUTCTime.wHour,
                  p.stUTCTime.wMinute, p.stUTCTime.wSecond, p.dblLatitude, p.dblLongitude, p.flSpeed,
                  p.flHeading, p.flAltitudeWRTSeaLevel, p.FixQuality, p.FixType, p.dwSatelliteCount,
                  p.dwSatellitesInView, p.flHDOP);
                if (rc == 0 && (p.dwValidFields & 0x3) == 0x3) got++;
                Sleep(1000);
            }
            if (cl) cl(h);
        }
    } else L("gpsapi.dll load failed err=%lu\n", GetLastError());

    /* Raw NMEA from the GPSID multiplexer port, read-only, no comm settings touched. */
    {
        HANDLE c = CreateFile(L"COM1:", GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_EXISTING, 0, NULL);
        L("COM1: open=%p err=%lu\n", c, c == INVALID_HANDLE_VALUE ? GetLastError() : 0);
        if (c != INVALID_HANDLE_VALUE) {
            char buf[257]; DWORD n, total = 0; COMMTIMEOUTS ct;
            if (GetCommTimeouts(c, &ct)) L("COM1 timeouts(read-only view): ri=%lu rtm=%lu rtc=%lu\n",
                ct.ReadIntervalTimeout, ct.ReadTotalTimeoutMultiplier, ct.ReadTotalTimeoutConstant);
            t = GetTickCount();
            while (GetTickCount() - t < 4000 && !g_quit) {
                n = 0;
                if (!ReadFile(c, buf, 256, &n, NULL)) { L("ReadFile err=%lu\n", GetLastError()); break; }
                if (!n) { Sleep(100); continue; }
                buf[n] = 0; total += n;
                { char *s = buf; while ((s = strchr(s, '$')) != NULL) { nmea++;
                    if (!strncmp(s + 3, "RMC", 3)) rmc++;
                    if (!strncmp(s + 3, "GGA", 3)) gga++;
                    s++; } }
                if (total <= 3000) L("nmea: %s", buf);
            }
            L("\nCOM1 bytes=%lu sentences=%d RMC=%d GGA=%d\n", total, nmea, rmc, gga);
            CloseHandle(c);
        }
    }
    sprintf(note, "GPSID fixes %d/6, COM1 NMEA %d (RMC %d)", got, nmea, rmc);
    return (got || nmea) ? ST_OK : ST_FAIL;
}

static int p_display(char *note) {
    HDC dc = GetDC(g_wnd), mem; HBITMAP bm, old; RECT r; int i, cx, cy; DWORD t, tf, tb, tt;
    HBRUSH b1 = CreateSolidBrush(RGB(20, 24, 32)), b2 = CreateSolidBrush(RGB(40, 48, 64));
    GetClientRect(g_wnd, &r); cx = r.right; cy = r.bottom;
    L("caps: w=%d h=%d bpp=%d planes=%d hres_mm=%d vres_mm=%d rastercaps=0x%x\n", GetDeviceCaps(dc, HORZRES),
      GetDeviceCaps(dc, VERTRES), GetDeviceCaps(dc, BITSPIXEL), GetDeviceCaps(dc, PLANES),
      GetDeviceCaps(dc, HORZSIZE), GetDeviceCaps(dc, VERTSIZE), GetDeviceCaps(dc, RASTERCAPS));
    t = GetTickCount(); for (i = 0; i < 60; i++) FillRect(dc, &r, (i & 1) ? b1 : b2); tf = GetTickCount() - t;
    mem = CreateCompatibleDC(dc); bm = CreateCompatibleBitmap(dc, cx, cy); old = (HBITMAP)SelectObject(mem, bm);
    FillRect(mem, &r, b2);
    t = GetTickCount(); for (i = 0; i < 60; i++) BitBlt(dc, 0, 0, cx, cy, mem, 0, 0, SRCCOPY); tb = GetTickCount() - t;
    SetBkMode(dc, TRANSPARENT); SetTextColor(dc, RGB(230, 230, 230));
    t = GetTickCount();
    for (i = 0; i < 300; i++) { RECT tr = { (i * 37) % (cx - 200), (i * 23) % (cy - 30), cx, cy };
        DrawText(dc, L"Smart451-OS 120 km/h", -1, &tr, DT_LEFT | DT_SINGLELINE); }
    tt = GetTickCount() - t;
    SelectObject(mem, old); DeleteObject(bm); DeleteDC(mem); DeleteObject(b1); DeleteObject(b2); ReleaseDC(g_wnd, dc);
    L("fillrect_full x60 ms=%lu (%.1f fps)\nbitblt_full x60 ms=%lu (%.1f fps)\ndrawtext x300 ms=%lu\n",
      tf, tf ? 60000.0 / tf : 0.0, tb, tb ? 60000.0 / tb : 0.0, tt);
    sprintf(note, "%dx%d, fill %.0f fps, blit %.0f fps, text %lu ms/300", cx, cy, tf ? 60000.0 / tf : 0.0,
            tb ? 60000.0 / tb : 0.0, tt);
    repaint();
    return ST_OK;
}

static int p_audio(char *note) {
    UINT n = waveOutGetNumDevs(), ni = waveInGetNumDevs(), i; MMRESULT rc; HWAVEOUT ho; WAVEFORMATEX wf;
    static short pcm[22050 / 2]; WAVEHDR hdr; DWORD t, vol;
    L("waveOut devs=%u waveIn devs=%u\n", n, ni);
    for (i = 0; i < n; i++) { WAVEOUTCAPS c; rc = waveOutGetDevCaps(i, &c, sizeof c);
        L("out[%u] rc=%u name=\"%s\" mid=%u pid=%u formats=0x%lx ch=%u support=0x%lx\n", i, rc, U8(c.szPname),
          c.wMid, c.wPid, c.dwFormats, c.wChannels, c.dwSupport);
        vol = 0; rc = waveOutGetVolume((HWAVEOUT)i, &vol); L("out[%u] volume rc=%u vol=0x%08lx\n", i, rc, vol); }
    for (i = 0; i < ni; i++) { WAVEINCAPS c; rc = waveInGetDevCaps(i, &c, sizeof c);
        L("in[%u] rc=%u name=\"%s\" formats=0x%lx ch=%u\n", i, rc, U8(c.szPname), c.dwFormats, c.wChannels); }
    /* 0.5 s, ~441 Hz triangle, about 6% full scale, 22.05 kHz mono 16-bit, on WAVE_MAPPER */
    for (i = 0; i < sizeof pcm / 2; i++) { int k = i % 50; pcm[i] = (short)((k < 25 ? k : 50 - k) * 160 - 2000); }
    memset(&wf, 0, sizeof wf); wf.wFormatTag = WAVE_FORMAT_PCM; wf.nChannels = 1; wf.nSamplesPerSec = 22050;
    wf.wBitsPerSample = 16; wf.nBlockAlign = 2; wf.nAvgBytesPerSec = 44100;
    rc = waveOutOpen(&ho, WAVE_MAPPER, &wf, 0, 0, CALLBACK_NULL);
    L("tone waveOutOpen rc=%u\n", rc);
    if (rc != MMSYSERR_NOERROR) { sprintf(note, "%u out / %u in, tone open rc=%u", n, ni, rc); return ST_FAIL; }
    memset(&hdr, 0, sizeof hdr); hdr.lpData = (LPSTR)pcm; hdr.dwBufferLength = sizeof pcm;
    rc = waveOutPrepareHeader(ho, &hdr, sizeof hdr); L("prepare rc=%u\n", rc);
    t = GetTickCount(); rc = waveOutWrite(ho, &hdr, sizeof hdr); L("write rc=%u\n", rc);
    while (!(hdr.dwFlags & WHDR_DONE) && GetTickCount() - t < 3000) Sleep(20);
    L("tone done=%d after %lu ms (expected ~500)\n", (hdr.dwFlags & WHDR_DONE) ? 1 : 0, GetTickCount() - t);
    waveOutReset(ho); waveOutUnprepareHeader(ho, &hdr, sizeof hdr); waveOutClose(ho);
    sprintf(note, "%u out / %u in, tone %s in %lu ms", n, ni, (hdr.dwFlags & WHDR_DONE) ? "played" : "NOT done",
            GetTickCount() - t);
    return (hdr.dwFlags & WHDR_DONE) ? ST_OK : ST_FAIL;
}

static int p_btfm(char *note) {
    static const WCHAR *f[] = { L"\\Windows\\btd.dll", L"\\Windows\\bthutil.dll", L"\\Windows\\btdrt.dll",
        L"\\Windows\\bta2dp.dll", L"\\Windows\\btagsvc.dll", L"\\Windows\\avrcp.dll", L"\\Windows\\radio.dll",
        L"\\Windows\\obexsrvr.dll", NULL };
    int i, bt = 0; HANDLE h;
    for (i = 0; f[i]; i++) { int e = file_exists(f[i]); L("file %s exists=%d\n", U8(f[i]), e); if (e && i < 6) bt++; }
    dump_reg(HKEY_LOCAL_MACHINE, "HKLM", L"Software\\Microsoft\\Bluetooth", 2);
    /* Open RDO1: with access 0 = query-only handle; no IOCTL is sent. */
    h = CreateFile(L"RDO1:", 0, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_EXISTING, 0, NULL);
    L("RDO1: open(access=0)=%p err=%lu\n", h, h == INVALID_HANDLE_VALUE ? GetLastError() : 0);
    if (h != INVALID_HANDLE_VALUE) CloseHandle(h);
    sprintf(note, "MS BT stack files %d/6; RDO1: %s (no control sent)", bt, h != INVALID_HANDLE_VALUE ? "opens" : "no open");
    return bt ? ST_OK : ST_UNAVAIL;
}

static int p_usb(char *note) {
    WIN32_FIND_DATA fd; HANDLE h = FindFirstFile(L"\\*", &fd); int vols = 0, extra = 0;
    static const WCHAR *known[] = { L"Network", L"NAND FLASH", L"StaticStore", L"Storage Card", L"My Documents",
                                    L"Program Files", L"Temp", L"Windows", NULL };
    if (h != INVALID_HANDLE_VALUE) do {
        if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) {
            int i, k = 0; for (i = 0; known[i]; i++) if (!wcscmp(known[i], fd.cFileName)) k = 1;
            vols++; L("root dir=\"%s\" attr=0x%lx known=%d\n", U8(fd.cFileName), fd.dwFileAttributes, k);
            if (!k) { WCHAR p[MAX_PATH]; int b = 200; extra++;
                _snwprintf(p, MAX_PATH, L"\\%s", fd.cFileName); walk(p, 1, &b, tree_cb, &(TREE){0}); }
        }
    } while (FindNextFile(h, &fd));
    if (h != INVALID_HANDLE_VALUE) FindClose(h);
    dump_reg(HKEY_LOCAL_MACHINE, "HKLM", L"Drivers\\Active", 1);
    sprintf(note, "%d root dirs, %d new (USB?) volume(s)", vols, extra);
    return extra ? ST_OK : ST_UNAVAIL;
}

/* --- copy OEM files for offline static analysis on the Mac --- */
typedef struct { WCHAR dst[MAX_PATH]; DWORD bytes; int ok, fail; } COPYCTX;
static void copy_one(COPYCTX *c, const WCHAR *src, DWORD size) {
    WCHAR d[MAX_PATH], *q; const WCHAR *s = src; BOOL r; DWORD t = GetTickCount();
    if (c->bytes + size > 80u * 1024 * 1024) { L("skip(cap) %s\n", U8(src)); return; }
    _snwprintf(d, MAX_PATH, L"%s\\", c->dst); q = d + wcslen(d);
    while (*s == L'\\') s++;
    while (*s && q < d + MAX_PATH - 1) { *q++ = (*s == L'\\' || *s == L' ') ? L'_' : *s; s++; }
    *q = 0;
    r = CopyFile(src, d, FALSE);
    L("copy %s rc=%d err=%lu size=%lu ms=%lu\n", U8(src), r ? 1 : 0, r ? 0 : GetLastError(), size, GetTickCount() - t);
    if (r) { c->ok++; c->bytes += size; } else c->fail++;
}
static void copy_cb(const WCHAR *p, const WIN32_FIND_DATA *fd, void *ctx) {
    static const WCHAR *ext[] = { L".exe", L".dll", L".ini", L".txt", L".cfg", L".xml", L".reg", L".hv",
                                  L".lst", L".cpl", L".dat", L".bin", L".inf", NULL };
    const WCHAR *e = wcsrchr(fd->cFileName, L'.'); int i;
    if ((fd->dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) || !e || fd->nFileSizeLow > 8u * 1024 * 1024) return;
    for (i = 0; ext[i]; i++) if (!_wcsicmp(e, ext[i])) { copy_one((COPYCTX *)ctx, p, fd->nFileSizeLow); return; }
}
static int p_oemcopy(char *note) {
    static const WCHAR *win[] = { L"Start.exe", L"GpsMC.exe", L"servicesStart.exe", L"radio.dll", L"key.dll",
        L"PMO.dll", L"SystemInfo.exe", L"UsbClientSwitch.exe", L"usblingo.dll", L"gps.dll", L"wav_proxy.dll",
        L"wavedev.dll", L"dsp.dll", L"VideoProcessNew.dll", L"shell.exe", L"atlasserial.dll", L"vgd.dll",
        L"default.hv", L"user.hv", L"boot.hv", L"initdb.ini", L"ceconfig.h", L"initobj.dat", NULL };
    COPYCTX c; int i, b = 3000; WCHAR p[MAX_PATH];
    memset(&c, 0, sizeof c);
    wcscpy(c.dst, L"\\Storage Card\\Smart451-OS\\analysis\\oem");
    CreateDirectory(L"\\Storage Card\\Smart451-OS\\analysis", NULL);
    CreateDirectory(c.dst, NULL);
    L("dest=%s exists=%d\n", U8(c.dst), file_exists(c.dst));
    for (i = 0; win[i]; i++) { WIN32_FIND_DATA fd; HANDLE h; _snwprintf(p, MAX_PATH, L"\\Windows\\%s", win[i]);
        h = FindFirstFile(p, &fd);
        if (h == INVALID_HANDLE_VALUE) { L("missing %s\n", U8(p)); continue; }
        FindClose(h); copy_one(&c, p, fd.nFileSizeLow); }
    walk(L"\\StaticStore", 6, &b, copy_cb, &c);
    walk(L"\\NAND FLASH", 3, &b, copy_cb, &c);
    sprintf(note, "copied %d, failed %d, %lu KB", c.ok, c.fail, c.bytes / 1024);
    return c.ok ? ST_OK : ST_FAIL;
}

/* --- touch test: UI thread records events while g_touch is on --- */
static volatile int g_touch, g_hit, g_down, g_move, g_up;
static volatile DWORD g_tfirst, g_tlast;
static const POINT TGT[5] = { { 60, 60 }, { 740, 60 }, { 400, 240 }, { 60, 420 }, { 740, 420 } };
static int p_touch(char *note) {
    DWORD t; g_hit = g_down = g_move = g_up = 0; g_tfirst = g_tlast = 0;
    L("targets: (60,60) (740,60) (400,240) (60,420) (740,420); then drag a finger for move rate\n");
    g_touch = 1; repaint();
    t = GetTickCount();
    while (GetTickCount() - t < 20000 && g_hit < 5 && !g_quit) Sleep(50);
    Sleep(g_hit >= 5 ? 3000 : 0);    /* 3 s extra for the drag measurement */
    g_touch = 0; repaint();
    L("summary hits=%d down=%d move=%d up=%d move_span_ms=%lu move_rate_hz=%.1f\n", g_hit, g_down, g_move, g_up,
      g_tlast - g_tfirst, (g_tlast > g_tfirst) ? g_move * 1000.0 / (g_tlast - g_tfirst) : 0.0);
    sprintf(note, "hit %d/5, %d moves, %.0f Hz", g_hit, g_move,
            (g_tlast > g_tfirst) ? g_move * 1000.0 / (g_tlast - g_tfirst) : 0.0);
    return g_hit >= 5 ? ST_OK : ST_FAIL;
}
static void touch_event(UINT m, int x, int y) {
    DWORD t = now(); int i;
    if (m == WM_LBUTTONDOWN) g_down++; else if (m == WM_LBUTTONUP) g_up++;
    else { g_move++; if (!g_tfirst) g_tfirst = GetTickCount(); g_tlast = GetTickCount(); }
    if (m != WM_MOUSEMOVE || g_move <= 30) L("ev t=%lu %s x=%d y=%d\n", t,
        m == WM_LBUTTONDOWN ? "down" : m == WM_LBUTTONUP ? "up" : "move", x, y);
    if (m == WM_LBUTTONDOWN && g_hit < 5) {
        i = g_hit;
        L("target%d err_x=%d err_y=%d\n", i, x - TGT[i].x, y - TGT[i].y);
        if (abs(x - TGT[i].x) < 70 && abs(y - TGT[i].y) < 70) { g_hit++; repaint(); }
    }
}

/* --- shell switch: hide ourselves, let the OEM shell come forward, come back --- */
static int p_switch(char *note) {
    HWND mgr = FindWindow(L"Roadrover Manager", NULL); int i, back = 0;
    L("hide start; mgr=%p (if the log ends here, the process was ended while hidden)\n", mgr);
    LF();
    ShowWindow(g_wnd, SW_HIDE);
    if (mgr) SetForegroundWindow(mgr);
    for (i = 0; i < 10 && !g_quit; i++) {
        HWND fg = GetForegroundWindow(); WCHAR cls[96] = L""; if (fg) GetClassName(fg, cls, 96);
        L("t+%ds foreground=%p cls=%s\n", i, fg, U8(cls)); LF(); Sleep(1000);
    }
    ShowWindow(g_wnd, SW_SHOW); back = SetForegroundWindow(g_wnd) ? 1 : 0;
    L("restore SetForegroundWindow=%d fg_is_us=%d\n", back, GetForegroundWindow() == g_wnd);
    repaint();
    sprintf(note, "hidden 10 s, survived, back on top=%d", GetForegroundWindow() == g_wnd);
    return ST_OK;
}


/* --- v0.2: OEM page capture. Hide, let the user open an OEM page (FM, BT music, ...),
   then record the window tree and a 24-bit screenshot. Reads only; sends nothing to the shell. --- */
static int save_bmp(const WCHAR *path, int w, int h) {
    BITMAPINFO bi; void *bits = NULL; HBITMAP dib; HDC scr, mem; FILE *f; BITMAPFILEHEADER fh; int ok = 0;
    DWORD sz = (DWORD)((w * 3 + 3) & ~3) * h;
    ZeroMemory(&bi, sizeof bi);
    bi.bmiHeader.biSize = sizeof bi.bmiHeader; bi.bmiHeader.biWidth = w; bi.bmiHeader.biHeight = h;
    bi.bmiHeader.biPlanes = 1; bi.bmiHeader.biBitCount = 24; bi.bmiHeader.biCompression = BI_RGB;
    scr = GetDC(NULL); mem = CreateCompatibleDC(scr);
    dib = CreateDIBSection(scr, &bi, DIB_RGB_COLORS, &bits, NULL, 0);
    if (dib && bits) {
        HGDIOBJ old = SelectObject(mem, dib);
        BitBlt(mem, 0, 0, w, h, scr, 0, 0, SRCCOPY);
        SelectObject(mem, old);
        f = _wfopen(path, L"wb");
        if (f) {
            memset(&fh, 0, sizeof fh); fh.bfType = 0x4D42; fh.bfOffBits = sizeof fh + sizeof bi.bmiHeader;
            fh.bfSize = fh.bfOffBits + sz;
            fwrite(&fh, sizeof fh, 1, f); fwrite(&bi.bmiHeader, sizeof bi.bmiHeader, 1, f); fwrite(bits, 1, sz, f);
            fclose(f); ok = 1;
        }
    }
    L("bmp %s dib=%p ok=%d err=%lu\n", U8(path), dib, ok, ok ? 0 : GetLastError());
    if (dib) DeleteObject(dib);
    DeleteDC(mem); ReleaseDC(NULL, scr);
    return ok;
}
static int p_capture(char *note) {
    HWND fg; WCHAR cls[96] = L"", txt[96] = L"", dir[MAX_PATH], path[MAX_PATH]; int i, shots = 0;
    _snwprintf(dir, MAX_PATH, L"%s\\..\\analysis\\capture", g_dir);
    CreateDirectory(dir, NULL);
    L("capture: hide 12 s; open the OEM page now (FM / BT music)\n"); LF();
    ShowWindow(g_wnd, SW_HIDE);
    for (i = 0; i < 12 && !g_quit; i++) Sleep(1000);
    fg = GetForegroundWindow();
    if (fg) { GetClassName(fg, cls, 96); GetWindowText(fg, txt, 96); }
    L("foreground hwnd=%p cls=%s title=\"%s\"\n", fg, U8(cls), U8(txt));
    g_nwin = 0; EnumWindows(top_cb, 0);
    for (i = 0; i < 2; i++) {
        _snwprintf(path, MAX_PATH, L"%s\\cap_%lu_%d.bmp", dir, g_t0 + now(), i);
        shots += save_bmp(path, GetSystemMetrics(SM_CXSCREEN), GetSystemMetrics(SM_CYSCREEN));
        Sleep(1500);
    }
    ShowWindow(g_wnd, SW_SHOW); SetForegroundWindow(g_wnd); repaint();
    sprintf(note, "fg=%s \"%s\", %d screenshot(s)", U8(cls), U8(txt), shots);
    return shots ? ST_OK : ST_FAIL;
}

/* ------------------------------------------------------------------ runner */
typedef struct { int idx; int st; } RUNARG;
static DWORD WINAPI probe_thread(LPVOID a) {
    RUNARG *r = (RUNARG *)a; r->st = g_items[r->idx].fn(g_items[r->idx].note); return 0;
}
static void run_one(int i) {
    ITEM *it = &g_items[i]; HANDLE th; DWORD t = GetTickCount(), w; RUNARG *ra = (RUNARG *)malloc(sizeof *ra);
    it->st = ST_RUNNING; it->note[0] = 0; it->ms = 0; repaint();
    L("\n@begin item=%s t=%lu\n", it->name, now());
    ra->idx = i; ra->st = ST_FAIL;
    th = CreateThread(NULL, 0, probe_thread, ra, 0, NULL);
    if (!th) { it->st = ST_FAIL; sprintf(it->note, "CreateThread err=%lu", GetLastError()); }
    else {
        w = WaitForSingleObject(th, it->timeout);
        if (w == WAIT_TIMEOUT) { it->st = ST_TIMEOUT; sprintf(it->note, "no result in %lu ms (thread left running)", it->timeout); }
        else { it->st = ra->st; free(ra); }    /* on timeout ra stays owned by the thread */
        CloseHandle(th);
    }
    it->ms = GetTickCount() - t;
    L("@end item=%s status=%s ms=%lu note=\"%s\"\n", it->name, ST_NAME[it->st], it->ms, it->note);
    LF();
    repaint();
}
static volatile int g_runall_from = -1;
static DWORD WINAPI runner(LPVOID a) {
    int i = (int)a;
    if (i < 0) { for (i = 0; i < NITEMS && !g_quit; i++) run_one(i); L("\n@runall done t=%lu\n", now()); }
    else run_one(i);
    LF();
    g_busy = 0; repaint();
    return 0;
}
static void start(int which) {
    HANDLE h;
    if (g_busy) return;
    g_busy = 1;
    h = CreateThread(NULL, 0, runner, (LPVOID)which, 0, NULL);
    if (h) CloseHandle(h); else g_busy = 0;
}

/* ------------------------------------------------------------------ UI */
#define ROW_Y0 44
#define ROW_H 27
#define BTN_Y 400
static COLORREF st_color(int s) {
    switch (s) { case ST_OK: return RGB(110, 220, 130); case ST_FAIL: return RGB(255, 110, 100);
    case ST_TIMEOUT: return RGB(255, 190, 80); case ST_UNAVAIL: return RGB(150, 150, 160);
    case ST_RUNNING: return RGB(120, 200, 255); default: return RGB(110, 110, 120); }
}
static void paint(HDC dc) {
    RECT r, c; int i; HBRUSH bg = CreateSolidBrush(RGB(14, 16, 22)), card = CreateSolidBrush(RGB(30, 34, 44));
    WCHAR w[200];
    GetClientRect(g_wnd, &c); FillRect(dc, &c, bg);
    SetBkMode(dc, TRANSPARENT);
    if (g_touch) {
        SelectObject(dc, g_big); SetTextColor(dc, RGB(230, 235, 245));
        _snwprintf(w, 200, L"Touch test: tap target %d of 5, then drag a finger", g_hit < 5 ? g_hit + 1 : 5);
        DrawText(dc, w, -1, &c, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
        for (i = 0; i < 5; i++) { RECT t = { TGT[i].x - 30, TGT[i].y - 30, TGT[i].x + 30, TGT[i].y + 30 };
            HBRUSH b = CreateSolidBrush(i < g_hit ? RGB(60, 160, 90) : i == g_hit ? RGB(60, 140, 230) : RGB(60, 64, 76));
            FillRect(dc, &t, b); DeleteObject(b); }
        DeleteObject(bg); DeleteObject(card); return;
    }
    SelectObject(dc, g_big); SetTextColor(dc, RGB(230, 235, 245));
    r = c; r.left = 16; r.top = 6; r.bottom = 40;
    DrawText(dc, L"Smart451-Probe v0.2   (read-only, tap a row to run one)", -1, &r, DT_LEFT | DT_VCENTER | DT_SINGLELINE);
    SelectObject(dc, g_font);
    for (i = 0; i < NITEMS; i++) {
        ITEM *it = &g_items[i]; RECT rr = { 8, ROW_Y0 + i * ROW_H, c.right - 8, ROW_Y0 + i * ROW_H + ROW_H - 3 };
        FillRect(dc, &rr, card);
        rr.left += 10; SetTextColor(dc, RGB(220, 224, 232));
        DrawText(dc, it->label, -1, &rr, DT_LEFT | DT_VCENTER | DT_SINGLELINE);
        rr.left = 340; SetTextColor(dc, st_color(it->st));
        DrawText(dc, ST_W[it->st], -1, &rr, DT_LEFT | DT_VCENTER | DT_SINGLELINE);
        rr.left = 420; SetTextColor(dc, RGB(170, 176, 190));
        MultiByteToWideChar(CP_UTF8, 0, it->note, -1, w, 200);
        if (it->ms) { int n = wcslen(w); _snwprintf(w + n, 200 - n, L"  [%lu ms]", it->ms); }
        DrawText(dc, w, -1, &rr, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);
    }
    {   RECT b1 = { 8, BTN_Y + 8, c.right / 2 - 4, c.bottom - 8 }, b2 = { c.right / 2 + 4, BTN_Y + 8, c.right - 8, c.bottom - 8 };
        HBRUSH bb = CreateSolidBrush(g_busy ? RGB(50, 54, 64) : RGB(36, 90, 160)), be = CreateSolidBrush(RGB(120, 40, 40));
        FillRect(dc, &b1, bb); FillRect(dc, &b2, be); DeleteObject(bb); DeleteObject(be);
        SelectObject(dc, g_big); SetTextColor(dc, RGB(240, 240, 245));
        DrawText(dc, g_busy ? L"Running..." : L"Run All", -1, &b1, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
        DrawText(dc, L"Exit", -1, &b2, DT_CENTER | DT_VCENTER | DT_SINGLELINE); }
    DeleteObject(bg); DeleteObject(card);
}

static LRESULT CALLBACK WndProc(HWND h, UINT m, WPARAM w, LPARAM l) {
    int x = (short)LOWORD(l), y = (short)HIWORD(l);
    switch (m) {
    case WM_PAINT: { PAINTSTRUCT ps; HDC dc = BeginPaint(h, &ps);
        /* double buffer to avoid flicker */
        RECT c; HDC mem; HBITMAP bm, old; GetClientRect(h, &c);
        mem = CreateCompatibleDC(dc); bm = CreateCompatibleBitmap(dc, c.right, c.bottom); old = (HBITMAP)SelectObject(mem, bm);
        paint(mem); BitBlt(dc, 0, 0, c.right, c.bottom, mem, 0, 0, SRCCOPY);
        SelectObject(mem, old); DeleteObject(bm); DeleteDC(mem);
        EndPaint(h, &ps); return 0; }
    case WM_ERASEBKGND: return 1;
    case WM_REPAINT: InvalidateRect(h, NULL, FALSE); return 0;
    case WM_LBUTTONDOWN: case WM_MOUSEMOVE: case WM_LBUTTONUP:
        if (g_touch) { touch_event(m, x, y); return 0; }
        if (m != WM_LBUTTONUP) return 0;
        if (y >= BTN_Y) {
            RECT c; GetClientRect(h, &c);
            if (x > c.right / 2) { g_quit = 1; DestroyWindow(h); }
            else start(-1);
        } else if (y >= ROW_Y0 && y < ROW_Y0 + NITEMS * ROW_H) start((y - ROW_Y0) / ROW_H);
        return 0;
    case WM_DESTROY: PostQuitMessage(0); return 0;
    }
    return DefWindowProc(h, m, w, l);
}

int WINAPI WinMain(HINSTANCE hi, HINSTANCE hp, LPWSTR cmd, int show) {
    WNDCLASS wc; MSG msg; WCHAR path[MAX_PATH], *s; LOGFONT lf;
    int cx = GetSystemMetrics(SM_CXSCREEN), cy = GetSystemMetrics(SM_CYSCREEN);
    g_t0 = GetTickCount();
    InitializeCriticalSection(&g_cs);
    ZeroMemory(&lf, sizeof lf); lf.lfHeight = 18; lf.lfWeight = FW_NORMAL; wcscpy(lf.lfFaceName, L"Tahoma");
    g_font = CreateFontIndirect(&lf); lf.lfHeight = 24; lf.lfWeight = FW_BOLD; g_big = CreateFontIndirect(&lf);
    ZeroMemory(&wc, sizeof wc);
    wc.lpfnWndProc = WndProc; wc.hInstance = hi; wc.lpszClassName = L"Smart451Probe";
    RegisterClass(&wc);
    /* Window first: v0.1 Diag showed the shell ends navigation processes that have no window. */
    g_wnd = CreateWindowEx(WS_EX_TOPMOST, wc.lpszClassName, L"Smart451-Probe", WS_POPUP | WS_VISIBLE,
                           0, 0, cx, cy, NULL, NULL, hi, NULL);
    if (!g_wnd) return 1;
    SetForegroundWindow(g_wnd); UpdateWindow(g_wnd);
    GetModuleFileName(NULL, g_dir, MAX_PATH); s = wcsrchr(g_dir, L'\\'); if (s) *s = 0;
    _snwprintf(path, MAX_PATH, L"%s\\probe_%lu.log", g_dir, g_t0);
    g_log = _wfopen(path, L"w");
    L("# Smart451-Probe v0.2 log=%s screen=%dx%d tick0=%lu\n", U8(path), cx, cy, g_t0);
    LF();
    while (GetMessage(&msg, NULL, 0, 0)) { TranslateMessage(&msg); DispatchMessage(&msg); }
    g_quit = 1;
    EnterCriticalSection(&g_cs);
    L("\n@exit t=%lu\n", now()); lflush();
    if (g_log) { fclose(g_log); g_log = NULL; }
    LeaveCriticalSection(&g_cs);
    return 0;
}
