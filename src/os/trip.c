/* Smart451-OS trip.c -- trip statistics from GPS fixes.
 * Stored on the TF card: data\trip.txt with four numbers only (distance, moving time, total time,
 * max speed). No coordinates or tracks are written. Called only from the UI thread. */
#include "s451.h"
#include <math.h>
#include <stdio.h>

#define MOVE_KMH10   30      /* >= 3 km/h counts as moving; below that GPS drift dominates */
#define MAX_HDOP10   50      /* ignore points with HDOP > 5.0 */
#define MAX_JUMP_MS  70      /* > 70 m/s (252 km/h) between fixes = bad point */

static Trip s_t;
static int s_dirty, s_have_prev;
static double s_plat, s_plon;
static DWORD s_ptick, s_last_save;

static void path(WCHAR *p) { _snwprintf(p, MAX_PATH, L"%s\\trip.txt", g_data); }

void trip_load(void) {
    WCHAR p[MAX_PATH]; FILE *f; unsigned long a = 0, b = 0, c = 0; int d = 0;
    path(p);
    f = _wfopen(p, L"r");
    memset(&s_t, 0, sizeof s_t);
    if (f) {
        if (fscanf(f, "dist_m=%lu\nmoving_s=%lu\ntotal_s=%lu\nmax_kmh10=%d", &a, &b, &c, &d) == 4) {
            s_t.dist_m = a; s_t.moving_s = b; s_t.total_s = c; s_t.max_kmh10 = d;
        }
        fclose(f);
    }
    s_log("trip load dist_m=%lu moving_s=%lu total_s=%lu", s_t.dist_m, s_t.moving_s, s_t.total_s);
    s_last_save = GetTickCount();
}

void trip_save(int force) {
    WCHAR p[MAX_PATH]; FILE *f;
    if (!s_dirty && !force) return;
    if (!force && GetTickCount() - s_last_save < 60000) return;   /* at most once a minute: TF card wear */
    path(p);
    f = _wfopen(p, L"w");
    if (f) {
        fprintf(f, "dist_m=%lu\nmoving_s=%lu\ntotal_s=%lu\nmax_kmh10=%d\n", s_t.dist_m, s_t.moving_s, s_t.total_s, s_t.max_kmh10);
        fclose(f);
    }
    s_dirty = 0; s_last_save = GetTickCount();
}

static double dist_m(double la1, double lo1, double la2, double lo2) {
    const double R = 6371000.0, k = 3.14159265358979 / 180.0;
    double dla = (la2 - la1) * k, dlo = (lo2 - lo1) * k;
    double a = sin(dla / 2) * sin(dla / 2) + cos(la1 * k) * cos(la2 * k) * sin(dlo / 2) * sin(dlo / 2);
    return 2 * R * atan2(sqrt(a), sqrt(1 - a));
}

static double s_frac;   /* sub-metre remainder */

void trip_on_gps(const GpsState *g) {
    DWORD now = GetTickCount();
    if (!g->fix || (g->hdop10 && g->hdop10 > MAX_HDOP10)) { s_have_prev = 0; return; }
    if (g->has_speed && g->kmh10 > s_t.max_kmh10) { s_t.max_kmh10 = g->kmh10; s_dirty = 1; }
    if (s_have_prev) {
        DWORD dt = now - s_ptick;
        if (dt >= 500 && dt <= 5000 && g->has_speed && g->kmh10 >= MOVE_KMH10) {
            double d = dist_m(s_plat, s_plon, g->lat, g->lon);
            if (d / (dt / 1000.0) <= MAX_JUMP_MS) {
                d += s_frac; s_t.dist_m += (DWORD)d; s_frac = d - (DWORD)d;
                s_t.moving_s += (dt + 500) / 1000; s_dirty = 1;
            }
        }
    }
    s_plat = g->lat; s_plon = g->lon; s_ptick = now; s_have_prev = 1;
}

void trip_on_second(void) { s_t.total_s++; s_dirty = 1; }
void trip_reset(void) { memset(&s_t, 0, sizeof s_t); s_frac = 0; s_have_prev = 0; s_dirty = 1; trip_save(1); s_log("trip reset"); }
void trip_get(Trip *t) { *t = s_t; }
