/*
 * Smart451-OS -- shared declarations (version string: S451_VERSION below).
 * Target: Windows CE 6.0 (RoadRover TT4X0BD), ARMV4I, 800x480, built with CeGCC (tools/build.sh).
 * Modules: main.c (window, pages, input), ui.c (theme, drawing), gps.c (GPSID worker),
 *          trip.c (trip statistics), media.c (DirectShow worker), sys.c (log, system info, tone),
 *          oem.c (posts clicks to the OEM shell's Bluetooth / radio windows).
 * Rule: every value on screen comes from a real API; missing data is drawn as "--" plus a reason.
 */
#ifndef S451_H
#define S451_H
#include <windows.h>

#define S451_VERSION L"0.3.2"
#define SCR_W 800
#define SCR_H 480
#define BAR_H 44                 /* status bar */
#define NAV_Y 404                /* bottom navigation bar */
#define NAV_H 76

#define WM_S451_GPS   (WM_APP + 10)  /* gps.c -> UI: new sample */
#define WM_S451_MEDIA (WM_APP + 11)  /* media.c -> UI: state changed */
#define WM_S451_SHOW  (WM_APP + 12)  /* second instance -> first: come back to front */

extern WCHAR g_base[MAX_PATH];   /* ...\Smart451-OS            */
extern WCHAR g_data[MAX_PATH];   /* ...\Smart451-OS\data       */

/* ---------------- sys.c */
void s_log_open(void);
void s_log_close(void);
void s_log(const char *fmt, ...);
const char *u8(const WCHAR *w);
typedef struct {
    DWORD ce_major, ce_minor, ce_build;
    DWORD mem_total_kb, mem_free_kb, mem_load;
    int cpu;                     /* % busy over the last sample, -1 = unknown */
    DWORD uptime_s;
    DWORD tf_free_mb, tf_total_mb;
    int usb;                     /* 1 = "\USB Disk" mounted */
    DWORD usb_free_mb;
} SysInfo;
void sys_sample(SysInfo *s);     /* UI thread, 1 Hz, cheap */
void sys_tone_async(void);       /* 0.5 s test tone on WAVE_MAPPER, own thread */
int sys_tone_result(void);       /* -1 never run, 0 running, 1 done, 2 failed */

/* ---------------- gps.c */
typedef struct {
    int dev;                     /* 1 = GPSID opened */
    DWORD err;                   /* last open error */
    int fix, fix3d;
    double lat, lon;             /* kept in RAM only, never written to disk */
    int has_speed; int kmh10;    /* km/h x10 */
    int has_head;  int head;     /* degrees */
    int has_alt;   int alt;      /* metres */
    int sats, inview, hdop10;
    SYSTEMTIME utc;
    DWORD samples, fixes;
} GpsState;
void gps_start(HWND notify);
void gps_stop(void);
void gps_get(GpsState *g);

/* ---------------- trip.c (statistics only, no positions are stored) */
typedef struct { DWORD dist_m; DWORD moving_s, total_s; int max_kmh10; } Trip;
void trip_load(void);
void trip_save(int force);
void trip_on_gps(const GpsState *g);
void trip_on_second(void);
void trip_reset(void);
void trip_get(Trip *t);

/* ---------------- media.c */
enum { MS_IDLE, MS_LOADING, MS_PLAYING, MS_PAUSED, MS_ERROR, MS_UNAVAIL };
enum { MC_SCAN = 1, MC_PLAY, MC_TOGGLE, MC_STOPPLAY, MC_NEXT, MC_PREV, MC_PAUSE };
typedef struct { int state, count, cur, scanning; long hr; DWORD pos_s, dur_s; } MediaState;
void media_start(HWND notify);
void media_stop(void);
void media_cmd(int cmd, int arg);
void media_get(MediaState *m);
int media_name(int i, WCHAR *out, int n);

/* ---------------- oem.c (press the shell's own buttons; docs/PLATFORM_ANALYSIS.md §7) */
enum { OB_BT_PREV, OB_BT_PLAY, OB_BT_NEXT, OB_FM_STEP_DN, OB_FM_STEP_UP, OB_FM_SEEK_DN, OB_FM_SEEK_UP, OB_FM_SCAN,
       OB_FM_P1, OB_FM_P2, OB_FM_P3, OB_FM_P4, OB_FM_P5, OB_FM_P6, OB_FM_P7, OB_FM_P8,
       OB_FM_FM1, OB_FM_FM2, OB_FM_FM3, OB_FM_FM4, OB_FM_AM, OB_COUNT };
enum { OP_BT, OP_FM };
HWND oem_window(int page);
int oem_press(HWND self, int button);   /* 1 sent, -1 shell window missing */

/* ---------------- ui.c */
typedef struct { COLORREF bg, bar, card, card_hi, text, sub, dim, accent, accent_txt, ok, warn, bad, line; } Theme;
extern Theme T;
enum { F_S, F_M, F_L, F_T, F_NUM_M, F_NUM_L, F_NUM_XL, F_COUNT };
extern HFONT g_f[F_COUNT];
extern int g_pressed;
enum { BS_NORMAL, BS_ACCENT, BS_DANGER, BS_DISABLED };
enum { IC_DASH, IC_TRIP, IC_MUSIC, IC_APPS, IC_SET, IC_HOME, IC_PLAY, IC_PAUSE, IC_STOP, IC_NEXT,
       IC_PREV, IC_UP, IC_DOWN, IC_NAVI, IC_BT, IC_PROBE, IC_EXIT, IC_REFRESH };
void ui_init(void);
void ui_set_theme(int night);
void ui_free(void);
void ui_fill(HDC dc, int x, int y, int w, int h, COLORREF c);
void ui_card(HDC dc, int x, int y, int w, int h, COLORREF c);
void ui_text(HDC dc, int font, COLORREF c, int x, int y, int w, int h, const WCHAR *s, UINT fmt);
void ui_line(HDC dc, int x0, int y0, int x1, int y1, COLORREF c, int width);
void ui_bar(HDC dc, int x, int y, int w, int h, int permille, COLORREF fg);
void ui_icon(HDC dc, int kind, int cx, int cy, int r, COLORREF c);
void ui_compass(HDC dc, int cx, int cy, int r, int head, int valid);
void hit_clear(void);
void hit_add(int id, int x, int y, int w, int h);
int hit_find(int x, int y);
void ui_button(HDC dc, int id, int x, int y, int w, int h, const WCHAR *label, int icon, int style);

#endif
