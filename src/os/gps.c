/* Smart451-OS gps.c -- GPSID (gpsapi.dll) reader on its own thread.
 * Confirmed in Stage 2: GPSOpenDevice/GPSGetPosition work, 1 Hz, 3D fix, valid=0x3ffff.
 * Read-only: COM8: (raw GPS used by the shell/navigation) is never opened. */
#include "s451.h"

/* gpsapi.h GPS_VERSION_1 layout (344 bytes, matched on the unit in Stage 2) */
typedef struct {
    DWORD dwVersion, dwSize, dwValidFields, dwFlags; SYSTEMTIME stUTCTime;
    double dblLatitude, dblLongitude; float flSpeed, flHeading; double dblMagneticVariation;
    float flAltitudeWRTSeaLevel, flAltitudeWRTEllipsoid; int FixQuality, FixType, SelectionType;
    float flPDOP, flHDOP, flVDOP; DWORD dwSatelliteCount, rgdwSatellitesUsedPRNs[12], dwSatellitesInView,
    rgdwSatellitesInViewPRNs[12]; int rgElev[12], rgAzim[12], rgSNR[12];
} GPSPOS;
#define V_UTC   0x0001
#define V_LAT   0x0002
#define V_LON   0x0004
#define V_SPEED 0x0008
#define V_HEAD  0x0010
#define V_ALT   0x0040
#define V_HDOP  0x0200
#define V_SATS  0x0800
#define V_VIEW  0x2000

typedef HANDLE (WINAPI *GOPEN)(HANDLE, HANDLE, const WCHAR *, DWORD);
typedef DWORD (WINAPI *GGETPOS)(HANDLE, GPSPOS *, DWORD, DWORD);
typedef DWORD (WINAPI *GCLOSE)(HANDLE);

static CRITICAL_SECTION s_cs;
static GpsState s_g;
static HANDLE s_th;
static volatile int s_quit;
static HWND s_notify;

static DWORD WINAPI gps_thread(LPVOID a) {
    HMODULE lib = LoadLibrary(L"gpsapi.dll");
    GOPEN op = lib ? (GOPEN)GetProcAddress(lib, L"GPSOpenDevice") : NULL;
    GGETPOS gp = lib ? (GGETPOS)GetProcAddress(lib, L"GPSGetPosition") : NULL;
    GCLOSE cl = lib ? (GCLOSE)GetProcAddress(lib, L"GPSCloseDevice") : NULL;
    HANDLE h = NULL; SYSTEMTIME last; int same = 0;
    memset(&last, 0, sizeof last);
    s_log("gps lib=%p open=%p getpos=%p", lib, op, gp);
    while (!s_quit) {
        GPSPOS p; DWORD rc; GpsState g;
        if (!h) {
            h = op ? op(NULL, NULL, NULL, 0) : NULL;
            EnterCriticalSection(&s_cs);
            s_g.dev = h != NULL; s_g.err = h ? 0 : GetLastError();
            LeaveCriticalSection(&s_cs);
            if (!h) { PostMessage(s_notify, WM_S451_GPS, 0, 0); Sleep(5000); continue; }
            s_log("gps device opened");
        }
        memset(&p, 0, sizeof p); p.dwVersion = 1; p.dwSize = sizeof p;
        rc = gp(h, &p, 2000, 0);
        EnterCriticalSection(&s_cs);
        g = s_g;
        g.samples++;
        g.fix = rc == 0 && (p.dwValidFields & (V_LAT | V_LON)) == (V_LAT | V_LON) && p.FixQuality >= 1 && p.FixType >= 1;
        /* GPSID may keep returning the last fix: if the UTC second stops moving for 3 samples, treat as lost. */
        if (g.fix && (p.dwValidFields & V_UTC)) {
            if (p.stUTCTime.wSecond == last.wSecond && p.stUTCTime.wMinute == last.wMinute) same++; else same = 0;
            last = p.stUTCTime;
            if (same >= 3) g.fix = 0;
        }
        g.fix3d = g.fix && p.FixType >= 2;
        g.lat = g.fix ? p.dblLatitude : 0; g.lon = g.fix ? p.dblLongitude : 0;
        g.has_speed = g.fix && (p.dwValidFields & V_SPEED);
        g.kmh10 = g.has_speed ? (int)(p.flSpeed * 18.52f + 0.5f) : 0;          /* knots -> km/h x10 */
        g.has_head = g.fix && (p.dwValidFields & V_HEAD);
        g.head = g.has_head ? ((int)(p.flHeading + 0.5f)) % 360 : 0;
        g.has_alt = g.fix3d && (p.dwValidFields & V_ALT);
        g.alt = g.has_alt ? (int)(p.flAltitudeWRTSeaLevel + (p.flAltitudeWRTSeaLevel >= 0 ? 0.5f : -0.5f)) : 0;
        g.sats = (p.dwValidFields & V_SATS) ? (int)p.dwSatelliteCount : 0;
        g.inview = (p.dwValidFields & V_VIEW) ? (int)p.dwSatellitesInView : 0;
        g.hdop10 = (p.dwValidFields & V_HDOP) ? (int)(p.flHDOP * 10 + 0.5f) : 0;
        g.utc = p.stUTCTime;
        if (g.fix) g.fixes++;
        s_g = g;
        LeaveCriticalSection(&s_cs);
        PostMessage(s_notify, WM_S451_GPS, 0, 0);
        Sleep(1000);
    }
    if (h && cl) cl(h);
    if (lib) FreeLibrary(lib);
    return 0;
}

void gps_start(HWND notify) {
    InitializeCriticalSection(&s_cs);
    memset(&s_g, 0, sizeof s_g);
    s_notify = notify;
    s_th = CreateThread(NULL, 0, gps_thread, NULL, 0, NULL);
}
void gps_stop(void) {
    s_quit = 1;
    if (s_th) { WaitForSingleObject(s_th, 4000); CloseHandle(s_th); s_th = NULL; }
}
void gps_get(GpsState *g) { EnterCriticalSection(&s_cs); *g = s_g; LeaveCriticalSection(&s_cs); }
