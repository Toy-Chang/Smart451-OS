/* Smart451-OS main.c -- window, page manager, input and the five pages.
 *
 * Layout (800x480): status bar 0..44 | content 44..404 | bottom navigation 404..480 (6 x 133 px).
 * Event loop: one GUI thread. GPS and media run on worker threads and post WM_S451_*.
 * A 1 s timer drives the clock, system sampling, trip time and the perf log.
 * Single instance: a second start (NAVI pressed again) only brings the first one back. */
#include "s451.h"
#include <stdio.h>

WCHAR g_base[MAX_PATH], g_data[MAX_PATH];

enum { PG_DASH, PG_TRIP, PG_MEDIA, PG_APPS, PG_SET, PG_COUNT };
enum {  /* touch target ids */
    ID_NAV0 = 1, ID_HOME = ID_NAV0 + PG_COUNT,
    ID_TRIP_RESET = 20,
    ID_M_REFRESH = 30, ID_M_UP, ID_M_DOWN, ID_M_PREV, ID_M_TOGGLE, ID_M_NEXT, ID_M_STOP, ID_M_ROW0 = 40,
    ID_A_OEM = 60, ID_A_NAVI, ID_A_BT, ID_A_PROBE, ID_A_TONE, ID_A_EXIT, ID_A_RADIO,
    ID_S_NIGHT = 80, ID_S_TOP, ID_S_TONE, ID_S_EXIT,
    ID_SRC0 = 90,                         /* 3 source tabs */
    ID_OB0 = 100                          /* + OB_* */
};

static HWND g_wnd, g_mgr;
static HDC g_mem; static HBITMAP g_bmp, g_bmp_old;
static HDC g_mem2; static HBITMAP g_bmp2, g_bmp2_old;
static int g_page = PG_DASH, g_night, g_top, g_hidden;
static int g_list_top;                 /* media list scroll */
static int g_src;                      /* media page source: 0 local, 1 BT, 2 FM */
static DWORD g_confirm_id, g_confirm_until;
static WCHAR g_toast[96]; static DWORD g_toast_until;
static GpsState G; static SysInfo S; static MediaState M; static Trip TR;
static DWORD g_last_perf, g_start;

/* ------------------------------------------------------------------ helpers */
static void toast(const WCHAR *s) { wcsncpy(g_toast, s, 95); g_toast[95] = 0; g_toast_until = GetTickCount() + 3000; }
static int confirm(int id) {           /* two-tap confirmation for destructive / experimental actions */
    if (g_confirm_id == (DWORD)id && GetTickCount() < g_confirm_until) { g_confirm_id = 0; return 1; }
    g_confirm_id = id; g_confirm_until = GetTickCount() + 3000; return 0;
}
static int confirming(int id) { return g_confirm_id == (DWORD)id && GetTickCount() < g_confirm_until; }
static void fmt_dec1(WCHAR *o, int n, long v10) { _snwprintf(o, n, L"%ld.%ld", v10 / 10, (v10 < 0 ? -v10 : v10) % 10); }
static void fmt_hms(WCHAR *o, int n, DWORD s) {
    if (s >= 3600) _snwprintf(o, n, L"%lu:%02lu:%02lu", s / 3600, (s / 60) % 60, s % 60);
    else _snwprintf(o, n, L"%lu:%02lu", s / 60, s % 60);
}
static const WCHAR *cardinal(int h) {
    static const WCHAR *d[8] = { L"北", L"东北", L"东", L"东南", L"南", L"西南", L"西", L"西北" };
    return d[((h + 22) % 360) / 45];
}

static void settings_load(void) {
    WCHAR p[MAX_PATH]; FILE *f; int a = 0, b = 0;
    _snwprintf(p, MAX_PATH, L"%s\\settings.txt", g_data);
    if ((f = _wfopen(p, L"r")) != NULL) { if (fscanf(f, "night=%d\ntopmost=%d", &a, &b) >= 1) { g_night = a; g_top = b; } fclose(f); }
}
static void settings_save(void) {
    WCHAR p[MAX_PATH]; FILE *f;
    _snwprintf(p, MAX_PATH, L"%s\\settings.txt", g_data);
    if ((f = _wfopen(p, L"w")) != NULL) { fprintf(f, "night=%d\ntopmost=%d\n", g_night, g_top); fclose(f); }
}

static HWND find_mgr(void) { return FindWindow(L"Roadrover Manager", NULL); }

static int launch(const WCHAR *exe) {
    PROCESS_INFORMATION pi; BOOL ok;
    if (GetFileAttributes(exe) == 0xFFFFFFFF) { s_log("launch missing %s", u8(exe)); return 0; }
    ok = CreateProcess(exe, NULL, NULL, NULL, FALSE, 0, NULL, NULL, NULL, &pi);
    s_log("launch %s ok=%d err=%lu", u8(exe), ok, ok ? 0 : GetLastError());
    if (ok) { CloseHandle(pi.hThread); CloseHandle(pi.hProcess); }
    return ok;
}

/* Hide and hand the screen to the OEM shell (Stage 2 "Switch": Confirmed). */
static void go_oem(const char *why) {
    media_cmd(MC_PAUSE, 0);            /* do not mix local music into FM / BT audio */
    trip_save(1);
    g_mgr = find_mgr();
    ShowWindow(g_wnd, SW_HIDE); g_hidden = 1;
    if (g_mgr) SetForegroundWindow(g_mgr);
    s_log("hide to oem (%s) mgr=%p", why, g_mgr);
}
static void come_back(void) {
    ShowWindow(g_wnd, SW_SHOW); SetForegroundWindow(g_wnd); g_hidden = 0;
    InvalidateRect(g_wnd, NULL, FALSE);
    s_log("show (re-entry)");
}

/* ------------------------------------------------------------------ status bar + nav */
static void draw_status(HDC dc) {
    SYSTEMTIME t; WCHAR w[64]; COLORREF gc; const WCHAR *gt;
    static const WCHAR *wd[7] = { L"日", L"一", L"二", L"三", L"四", L"五", L"六" };
    ui_fill(dc, 0, 0, SCR_W, BAR_H, T.bar);
    GetLocalTime(&t);
    _snwprintf(w, 64, L"%02u:%02u", t.wHour, t.wMinute);
    ui_text(dc, F_T, T.text, 16, 0, 100, BAR_H, w, DT_LEFT | DT_VCENTER | DT_SINGLELINE);
    _snwprintf(w, 64, L"%u月%u日 周%s", t.wMonth, t.wDay, wd[t.wDayOfWeek % 7]);
    ui_text(dc, F_S, T.sub, 104, 0, 200, BAR_H, w, DT_LEFT | DT_VCENTER | DT_SINGLELINE);
    if (!G.dev) { gc = T.bad; gt = L"GPS 无设备"; }
    else if (!G.fix) { gc = T.warn; gt = L"GPS 搜星中"; }
    else { gc = T.ok; gt = G.fix3d ? L"GPS 3D" : L"GPS 2D"; }
    if (G.fix) _snwprintf(w, 64, L"%s · %d星", gt, G.sats); else wcscpy(w, gt);
    ui_card(dc, 470, 8, 150, 28, T.card);
    ui_fill(dc, 482, 18, 8, 8, gc);
    ui_text(dc, F_S, T.text, 496, 8, 120, 28, w, DT_LEFT | DT_VCENTER | DT_SINGLELINE);
    if (S.usb) { ui_card(dc, 630, 8, 64, 28, T.card); ui_text(dc, F_S, T.text, 630, 8, 64, 28, L"USB", DT_CENTER | DT_VCENTER | DT_SINGLELINE); }
    if (S.cpu >= 0) _snwprintf(w, 64, L"%d%%", S.cpu); else wcscpy(w, L"--");
    ui_text(dc, F_S, T.dim, 700, 0, 88, BAR_H, w, DT_RIGHT | DT_VCENTER | DT_SINGLELINE);
}

static void draw_nav(HDC dc) {
    static const WCHAR *lab[PG_COUNT + 1] = { L"仪表", L"行程", L"音乐", L"应用", L"设置", L"原车" };
    static const int ic[PG_COUNT + 1] = { IC_DASH, IC_TRIP, IC_MUSIC, IC_APPS, IC_SET, IC_HOME };
    int i, w = SCR_W / (PG_COUNT + 1);
    ui_fill(dc, 0, NAV_Y, SCR_W, NAV_H, T.bar);
    for (i = 0; i <= PG_COUNT; i++) {
        int id = i < PG_COUNT ? ID_NAV0 + i : ID_HOME, x = i * w, act = i == g_page;
        COLORREF c = act ? T.accent : (i == PG_COUNT ? T.text : T.sub);
        if (g_pressed == id) ui_card(dc, x + 6, NAV_Y + 6, w - 12, NAV_H - 12, T.card_hi);
        if (act) ui_fill(dc, x + w / 2 - 24, NAV_Y, 48, 4, T.accent);
        ui_icon(dc, ic[i], x + w / 2, NAV_Y + 28, 13, c);
        ui_text(dc, F_S, c, x, NAV_Y + 46, w, 24, lab[i], DT_CENTER | DT_SINGLELINE);
        hit_add(id, x, NAV_Y, w, NAV_H);
    }
}

/* ------------------------------------------------------------------ pages */
static void label_value(HDC dc, int x, int y, int w, const WCHAR *l, const WCHAR *v, COLORREF vc) {
    ui_text(dc, F_S, T.sub, x, y, w, 24, l, DT_LEFT | DT_SINGLELINE);
    ui_text(dc, F_NUM_M, vc, x, y + 22, w, 48, v, DT_LEFT | DT_SINGLELINE);
}

static void page_dash(HDC dc) {
    WCHAR w[64], v[32]; int x = 16, y = 56, ok_speed = G.fix && G.has_speed;
    /* speed */
    ui_card(dc, x, y, 420, 336, T.card);
    ui_text(dc, F_M, T.sub, x + 20, y + 14, 200, 28, L"车速", DT_LEFT | DT_SINGLELINE);
    if (ok_speed) _snwprintf(w, 64, L"%d", (G.kmh10 + 5) / 10); else wcscpy(w, L"--");
    ui_text(dc, F_NUM_XL, ok_speed ? T.text : T.dim, x, y + 40, 420, 180, w, DT_CENTER | DT_SINGLELINE);
    ui_text(dc, F_T, T.sub, x, y + 214, 420, 32, L"km/h", DT_CENTER | DT_SINGLELINE);
    if (ok_speed) ui_bar(dc, x + 30, y + 262, 360, 10, (G.kmh10 / 10) * 1000 / 160, T.accent);
    else ui_text(dc, F_M, T.warn, x, y + 254, 420, 28, G.dev ? L"无 GPS 定位，车速不可用" : L"GPS 设备未打开", DT_CENTER | DT_SINGLELINE);
    if (ok_speed) { _snwprintf(w, 64, L"最高 %d km/h", (TR.max_kmh10 + 5) / 10);
        ui_text(dc, F_S, T.dim, x, y + 290, 420, 24, w, DT_CENTER | DT_SINGLELINE); }
    /* heading */
    x = 452;
    ui_card(dc, x, y, 332, 104, T.card);
    {   int hv = G.fix && G.has_head && G.kmh10 >= 30;
        ui_compass(dc, x + 58, y + 52, 38, G.head, hv);
        ui_text(dc, F_S, T.sub, x + 112, y + 12, 200, 24, L"方向", DT_LEFT | DT_SINGLELINE);
        if (hv) { _snwprintf(w, 64, L"%s %d°", cardinal(G.head), G.head); ui_text(dc, F_L, T.text, x + 112, y + 42, 210, 40, w, DT_LEFT | DT_SINGLELINE); }
        else ui_text(dc, F_S, T.dim, x + 112, y + 48, 210, 40, G.fix ? L"低于 3 km/h 无方向" : L"无定位", DT_LEFT | DT_SINGLELINE); }
    /* altitude */
    y += 116; ui_card(dc, x, y, 332, 104, T.card);
    if (G.has_alt) _snwprintf(w, 64, L"%d m", G.alt); else wcscpy(w, L"--");
    label_value(dc, x + 20, y + 12, 300, L"海拔", w, G.has_alt ? T.text : T.dim);
    /* trip */
    y += 116; ui_card(dc, x, y, 332, 104, T.card);
    fmt_dec1(v, 32, (long)(TR.dist_m / 100)); _snwprintf(w, 64, L"%s km", v);
    label_value(dc, x + 20, y + 12, 300, L"本次行程", w, T.text);
}

static void stat_card(HDC dc, int x, int y, const WCHAR *l, const WCHAR *v, const WCHAR *unit, COLORREF vc) {
    ui_card(dc, x, y, 248, 160, T.card);
    ui_text(dc, F_M, T.sub, x + 18, y + 14, 220, 28, l, DT_LEFT | DT_SINGLELINE);
    ui_text(dc, F_NUM_L, vc, x + 14, y + 46, 230, 72, v, DT_LEFT | DT_SINGLELINE);
    ui_text(dc, F_M, T.dim, x + 18, y + 120, 220, 28, unit, DT_LEFT | DT_SINGLELINE);
}
static void page_trip(HDC dc) {
    WCHAR v[32]; long avg10 = TR.moving_s ? (long)((double)TR.dist_m * 36.0 / TR.moving_s) : -1;
    fmt_dec1(v, 32, (long)(TR.dist_m / 100));            stat_card(dc, 16, 56, L"里程", v, L"km", T.text);
    if (avg10 >= 0) fmt_dec1(v, 32, avg10); else wcscpy(v, L"--");
                                                          stat_card(dc, 276, 56, L"平均速度（行驶中）", v, L"km/h", avg10 >= 0 ? T.text : T.dim);
    if (TR.max_kmh10) fmt_dec1(v, 32, TR.max_kmh10);
    else wcscpy(v, L"--");
                                                          stat_card(dc, 536, 56, L"最高速度", v, L"km/h", TR.max_kmh10 ? T.text : T.dim);
    fmt_hms(v, 32, TR.moving_s);                          stat_card(dc, 16, 228, L"行驶时间", v, L"速度 ≥ 3 km/h", T.text);
    fmt_hms(v, 32, TR.total_s);                           stat_card(dc, 276, 228, L"总时长", v, L"程序运行期间", T.text);
    ui_button(dc, ID_TRIP_RESET, 536, 228, 248, 160, confirming(ID_TRIP_RESET) ? L"再点一次确认" : L"重置行程", IC_REFRESH,
              confirming(ID_TRIP_RESET) ? BS_DANGER : BS_NORMAL);
}

static void page_local(HDC dc) {
    WCHAR w[128], n[96]; int i, rows = 4, lx = 16, ly = 104, lw = 432;
    static const WCHAR *stn[] = { L"已停止", L"加载中…", L"正在播放", L"已暂停", L"播放失败", L"DirectShow 不可用" };
    ui_card(dc, lx, ly, lw + 76, 288, T.card);
    if (M.scanning) ui_text(dc, F_M, T.sub, lx, ly, lw, 288, L"正在扫描…", DT_CENTER | DT_VCENTER | DT_SINGLELINE);
    else if (!M.count) {
        ui_text(dc, F_M, T.sub, lx + 20, ly + 80, lw - 20, 30, L"未找到音乐文件", DT_LEFT | DT_SINGLELINE);
        ui_text(dc, F_S, T.dim, lx + 20, ly + 120, lw - 20, 80, L"把 mp3 / wma / wav 放到 TF 卡\nSmart451-OS\\music\\ 或 U 盘，再点 刷新", DT_LEFT);
    } else {
        if (g_list_top > M.count - rows) g_list_top = M.count - rows;
        if (g_list_top < 0) g_list_top = 0;
        for (i = 0; i < rows && g_list_top + i < M.count; i++) {
            int idx = g_list_top + i, ry = ly + 8 + i * 64, cur = idx == M.cur && M.state != MS_IDLE;
            if (g_pressed == ID_M_ROW0 + i || cur) ui_card(dc, lx + 8, ry, lw - 8, 58, cur ? T.card_hi : T.line);
            media_name(idx, n, 96);
            _snwprintf(w, 128, L"%d. %s", idx + 1, n);
            ui_text(dc, F_M, cur ? T.accent : T.text, lx + 20, ry, lw - 30, 58, w, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);
            hit_add(ID_M_ROW0 + i, lx + 8, ry, lw - 8, 58);
        }
    }
    ui_button(dc, ID_M_UP, lx + lw + 8, ly + 8, 60, 132, L"", IC_UP, g_list_top > 0 ? BS_NORMAL : BS_DISABLED);
    ui_button(dc, ID_M_DOWN, lx + lw + 8, ly + 148, 60, 132, L"", IC_DOWN, g_list_top + rows < M.count ? BS_NORMAL : BS_DISABLED);
    /* now playing */
    lx = 540; lw = 244;
    ui_card(dc, lx, ly, lw, 100, T.card);
    if (M.count && M.state != MS_IDLE) media_name(M.cur, n, 96); else wcscpy(n, L"--");
    ui_text(dc, F_M, T.text, lx + 14, ly + 8, lw - 28, 26, n, DT_LEFT | DT_SINGLELINE | DT_END_ELLIPSIS);
    if (M.state == MS_ERROR || M.state == MS_UNAVAIL) _snwprintf(w, 128, L"%s 0x%08lx", stn[M.state], (unsigned long)M.hr);
    else wcscpy(w, stn[M.state < 6 ? M.state : 0]);
    ui_text(dc, F_S, M.state >= MS_ERROR ? T.bad : T.sub, lx + 14, ly + 36, lw - 28, 24, w, DT_LEFT | DT_SINGLELINE);
    if (M.dur_s) { WCHAR a[16], b[16]; fmt_hms(a, 16, M.pos_s); fmt_hms(b, 16, M.dur_s); _snwprintf(w, 128, L"%s / %s", a, b); }
    else wcscpy(w, L"");
    ui_text(dc, F_S, T.dim, lx + 14, ly + 58, lw - 28, 24, w, DT_LEFT | DT_SINGLELINE);
    ui_bar(dc, lx + 14, ly + 84, lw - 28, 8, M.dur_s ? (int)(M.pos_s * 1000 / M.dur_s) : 0, T.accent);
    ui_button(dc, ID_M_PREV, lx, ly + 108, 118, 84, L"上一首", IC_PREV, M.count ? BS_NORMAL : BS_DISABLED);
    ui_button(dc, ID_M_NEXT, lx + 126, ly + 108, 118, 84, L"下一首", IC_NEXT, M.count ? BS_NORMAL : BS_DISABLED);
    ui_button(dc, ID_M_TOGGLE, lx, ly + 200, 118, 84, M.state == MS_PLAYING ? L"暂停" : L"播放",
              M.state == MS_PLAYING ? IC_PAUSE : IC_PLAY, M.count ? BS_ACCENT : BS_DISABLED);
    ui_button(dc, M.count ? ID_M_STOP : ID_M_REFRESH, lx + 126, ly + 200, 118, 84, M.count ? L"停止" : L"刷新",
              M.count ? IC_STOP : IC_REFRESH, BS_NORMAL);
}

static void oem_status(HDC dc, int page, const WCHAR *ready, const WCHAR *missing) {
    HWND w = oem_window(page);
    ui_card(dc, 16, 104, 768, 40, T.card);
    ui_fill(dc, 30, 120, 8, 8, w ? T.ok : T.warn);
    ui_text(dc, F_S, w ? T.text : T.warn, 48, 104, 720, 40, w ? ready : missing, DT_LEFT | DT_VCENTER | DT_SINGLELINE);
}
static void page_bt(HDC dc) {
    int st = oem_window(OP_BT) ? BS_NORMAL : BS_DISABLED;
    oem_status(dc, OP_BT, L"原车蓝牙页已就绪：按钮由原车执行", L"原车蓝牙页还未打开：先点「打开原车蓝牙」");
    ui_button(dc, ID_OB0 + OB_BT_PREV, 16, 156, 248, 150, L"上一首", IC_PREV, st);
    ui_button(dc, ID_OB0 + OB_BT_PLAY, 276, 156, 248, 150, L"播放 / 暂停", IC_PLAY, st == BS_DISABLED ? st : BS_ACCENT);
    ui_button(dc, ID_OB0 + OB_BT_NEXT, 536, 156, 248, 150, L"下一首", IC_NEXT, st);
    ui_button(dc, ID_A_BT, 16, 318, 384, 76, L"打开原车蓝牙", IC_BT, BS_NORMAL);
    ui_text(dc, F_S, T.dim, 412, 318, 372, 76, L"歌名由原车显示，本页读不到", DT_LEFT | DT_VCENTER | DT_SINGLELINE);
}
static void page_fm(HDC dc) {
    int i, st = oem_window(OP_FM) ? BS_NORMAL : BS_DISABLED; WCHAR w[8];
    static const WCHAR *band[5] = { L"FM1", L"FM2", L"FM3", L"FM4", L"AM" };
    oem_status(dc, OP_FM, L"原车收音机页已打开：频率看原车界面", L"收音机页只在打开时存在：先点「打开原车收音机」");
    ui_button(dc, ID_OB0 + OB_FM_SEEK_DN, 16, 152, 184, 76, L"向下搜", IC_PREV, st);
    ui_button(dc, ID_OB0 + OB_FM_STEP_DN, 208, 152, 184, 76, L"频率 -", IC_DOWN, st);
    ui_button(dc, ID_OB0 + OB_FM_STEP_UP, 400, 152, 184, 76, L"频率 +", IC_UP, st);
    ui_button(dc, ID_OB0 + OB_FM_SEEK_UP, 592, 152, 192, 76, L"向上搜", IC_NEXT, st);
    for (i = 0; i < 8; i++) { _snwprintf(w, 8, L"%d", i + 1);
        ui_button(dc, ID_OB0 + OB_FM_P1 + i, 16 + i * 96, 236, 88, 72, w, -1, st); }
    for (i = 0; i < 5; i++) ui_button(dc, ID_OB0 + OB_FM_FM1 + i, 16 + i * 104, 316, 96, 76, band[i], -1, st);
    ui_button(dc, ID_A_RADIO, 540, 316, 244, 76, L"打开原车收音机", IC_HOME, BS_NORMAL);
}
static void page_media(HDC dc) {
    static const WCHAR *src[3] = { L"本地音乐", L"蓝牙音乐", L"FM 收音机" };
    int i;
    for (i = 0; i < 3; i++) ui_button(dc, ID_SRC0 + i, 16 + i * 258, 52, 250, 44, src[i], -1, i == g_src ? BS_ACCENT : BS_NORMAL);
    if (g_src == 0) page_local(dc);
    else if (g_src == 1) page_bt(dc);
    else page_fm(dc);
}

static void page_apps(HDC dc) {
    ui_button(dc, ID_A_OEM, 16, 56, 248, 160, L"原车主界面", IC_HOME, BS_ACCENT);
    ui_button(dc, ID_A_NAVI, 276, 56, 248, 160, L"凯立德导航", IC_NAVI, BS_NORMAL);
    ui_button(dc, ID_A_BT, 536, 56, 248, 160, confirming(ID_A_BT) ? L"再点一次打开" : L"原车蓝牙页", IC_BT,
              confirming(ID_A_BT) ? BS_DANGER : BS_NORMAL);
    ui_button(dc, ID_A_PROBE, 16, 228, 248, 160, L"硬件检测 Probe", IC_PROBE, BS_NORMAL);
    ui_button(dc, ID_A_TONE, 276, 228, 248, 160, L"音频测试", IC_MUSIC, BS_NORMAL);
    ui_button(dc, ID_A_EXIT, 536, 228, 248, 160, confirming(ID_A_EXIT) ? L"再点一次退出" : L"退出 Smart451-OS", IC_EXIT,
              confirming(ID_A_EXIT) ? BS_DANGER : BS_NORMAL);
}

static void kv(HDC dc, int x, int y, const WCHAR *k, const WCHAR *v, COLORREF vc) {
    ui_text(dc, F_S, T.sub, x, y, 120, 26, k, DT_LEFT | DT_SINGLELINE);
    ui_text(dc, F_S, vc, x + 120, y, 340, 26, v, DT_LEFT | DT_SINGLELINE | DT_END_ELLIPSIS);
}
static void page_set(HDC dc) {
    WCHAR w[96], a[16]; int x = 32, y = 70, dy = 33; const WCHAR *tr;
    ui_card(dc, 16, 56, 476, 336, T.card);
    _snwprintf(w, 96, L"Windows CE %lu.%lu build %lu", S.ce_major, S.ce_minor, S.ce_build);        kv(dc, x, y, L"系统", w, T.text); y += dy;
    _snwprintf(w, 96, L"可用 %lu MB / 共 %lu MB（%lu%%）", S.mem_free_kb / 1024, S.mem_total_kb / 1024, S.mem_load);
    kv(dc, x, y, L"内存", w, S.mem_free_kb < 16384 ? T.warn : T.text); y += dy;
    if (S.cpu >= 0) _snwprintf(w, 96, L"%d%%", S.cpu); else wcscpy(w, L"不可用");                   kv(dc, x, y, L"CPU 占用", w, T.text); y += dy;
    fmt_hms(a, 16, S.uptime_s); _snwprintf(w, 96, L"开机 %s，本程序 %lu 分钟", a, (GetTickCount() - g_start) / 60000);
    kv(dc, x, y, L"运行时间", w, T.text); y += dy;
    _snwprintf(w, 96, L"剩余 %lu MB / 共 %lu MB", S.tf_free_mb, S.tf_total_mb);                    kv(dc, x, y, L"TF 卡", w, T.text); y += dy;
    if (S.usb) _snwprintf(w, 96, L"已连接 \\USB Disk，剩余 %lu MB", S.usb_free_mb); else wcscpy(w, L"未检测到");
    kv(dc, x, y, L"USB 存储", w, S.usb ? T.ok : T.dim); y += dy;
    if (!G.dev) _snwprintf(w, 96, L"设备未打开（err=%lu）", G.err);
    else if (!G.fix) _snwprintf(w, 96, L"无定位，可见 %d 星", G.inview);
    else { fmt_dec1(a, 16, G.hdop10); _snwprintf(w, 96, L"%s，%d/%d 星，HDOP %s", G.fix3d ? L"3D" : L"2D", G.sats, G.inview, a); }
    kv(dc, x, y, L"GPS", w, G.fix ? T.ok : T.warn); y += dy;
    _snwprintf(w, 96, L"%lu / %lu 次有效", G.fixes, G.samples);                                    kv(dc, x, y, L"GPS 采样", w, T.text); y += dy;
    tr = sys_tone_result() == 1 ? L"已播放" : sys_tone_result() == 2 ? L"失败" : sys_tone_result() == 0 ? L"播放中" : L"未测试";
    kv(dc, x, y, L"音频测试", tr, T.text); y += dy;
    kv(dc, x, y, L"版本", L"Smart451-OS " S451_VERSION L"（Stage 3）", T.sub);
    ui_button(dc, ID_S_NIGHT, 508, 56, 276, 76, g_night ? L"夜间模式：开" : L"夜间模式：关", -1, g_night ? BS_ACCENT : BS_NORMAL);
    ui_button(dc, ID_S_TOP, 508, 142, 276, 76, g_top ? L"窗口置顶：开" : L"窗口置顶：关", -1, g_top ? BS_ACCENT : BS_NORMAL);
    ui_button(dc, ID_S_TONE, 508, 228, 276, 76, L"播放测试音", -1, BS_NORMAL);
    ui_button(dc, ID_S_EXIT, 508, 314, 276, 78, confirming(ID_S_EXIT) ? L"再点一次退出" : L"退出 Smart451-OS", -1,
              confirming(ID_S_EXIT) ? BS_DANGER : BS_NORMAL);
}

static void draw_page(HDC dc, int pg) {
    ui_fill(dc, 0, BAR_H, SCR_W, NAV_Y - BAR_H, T.bg);
    switch (pg) {
    case PG_DASH: page_dash(dc); break; case PG_TRIP: page_trip(dc); break; case PG_MEDIA: page_media(dc); break;
    case PG_APPS: page_apps(dc); break; case PG_SET: page_set(dc); break;
    }
}
static void render(HDC dc, int pg) {
    hit_clear();
    draw_status(dc);
    draw_page(dc, pg);
    draw_nav(dc);
    if (GetTickCount() < g_toast_until) {
        ui_card(dc, 200, NAV_Y - 60, 400, 48, T.card_hi);
        ui_text(dc, F_M, T.text, 200, NAV_Y - 60, 400, 48, g_toast, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
    }
}

static void repaint(void) { if (!g_hidden) InvalidateRect(g_wnd, NULL, FALSE); }

/* Page change with a short slide (5 frames, about 80 ms); only the content area moves. */
static void set_page(int pg) {
    HDC dc; int k, dir, ch = NAV_Y - BAR_H;
    if (pg == g_page) return;
    dir = pg > g_page ? 1 : -1;
    render(g_mem2, pg);                       /* new frame into buffer 2 (also registers hit targets) */
    dc = GetDC(g_wnd);
    BitBlt(dc, 0, 0, SCR_W, BAR_H, g_mem2, 0, 0, SRCCOPY);
    BitBlt(dc, 0, NAV_Y, SCR_W, NAV_H, g_mem2, 0, NAV_Y, SRCCOPY);
    for (k = 1; k <= 5; k++) {
        int off = SCR_W * k * k / 25;           /* ease-out */
        if (dir > 0) { BitBlt(dc, 0, BAR_H, SCR_W - off, ch, g_mem, off, BAR_H, SRCCOPY);
                       BitBlt(dc, SCR_W - off, BAR_H, off, ch, g_mem2, 0, BAR_H, SRCCOPY); }
        else         { BitBlt(dc, off, BAR_H, SCR_W - off, ch, g_mem, 0, BAR_H, SRCCOPY);
                       BitBlt(dc, 0, BAR_H, off, ch, g_mem2, SCR_W - off, BAR_H, SRCCOPY); }
        Sleep(12);
    }
    ReleaseDC(g_wnd, dc);
    BitBlt(g_mem, 0, 0, SCR_W, SCR_H, g_mem2, 0, 0, SRCCOPY);
    g_page = pg;
    if (pg == PG_MEDIA && !M.count && !M.scanning) media_cmd(MC_SCAN, 0);
    ValidateRect(g_wnd, NULL);
}

/* ------------------------------------------------------------------ actions */
static void action(int id) {
    if (id >= ID_NAV0 && id < ID_NAV0 + PG_COUNT) { set_page(id - ID_NAV0); return; }
    switch (id) {
    case ID_HOME: case ID_A_OEM: go_oem("button"); break;
    case ID_TRIP_RESET: if (confirm(id)) { trip_reset(); toast(L"行程已重置"); } break;
    case ID_M_REFRESH: media_cmd(MC_SCAN, 0); break;
    case ID_SRC0: case ID_SRC0 + 1: case ID_SRC0 + 2: g_src = id - ID_SRC0;
        if (g_src) media_cmd(MC_PAUSE, 0);     /* local music never plays over BT / FM */
        break;
    case ID_A_RADIO: go_oem("open radio"); toast(L"请按原车 RADIO 键"); break;
    case ID_M_UP: g_list_top -= 4; break;
    case ID_M_DOWN: g_list_top += 4; break;
    case ID_M_PREV: media_cmd(MC_PREV, 0); break;
    case ID_M_NEXT: media_cmd(MC_NEXT, 0); break;
    case ID_M_TOGGLE: media_cmd(MC_TOGGLE, 0); break;
    case ID_M_STOP: media_cmd(MC_STOPPLAY, 0); break;
    case ID_A_NAVI:
        if (launch(L"\\Storage Card\\NaviOne\\NaviOne.exe")) { media_cmd(MC_PAUSE, 0); ShowWindow(g_wnd, SW_HIDE); g_hidden = 1; }
        else toast(L"未找到 NaviOne.exe");
        break;
    case ID_A_BT:
        if (confirm(id)) {   /* experimental: bring the shell's existing "CIS Bluetooth" window forward */
            HWND bt = FindWindow(L"CISWnd", L"CIS Bluetooth");
            s_log("exp bt window=%p", bt);
            if (bt) { media_cmd(MC_PAUSE, 0); ShowWindow(g_wnd, SW_HIDE); g_hidden = 1;
                      ShowWindow(bt, SW_SHOW); SetForegroundWindow(bt); }
            else {   /* the shell creates "CIS Bluetooth" only after its BT page was opened once (v0.2 car test) */
                toast(L"原车蓝牙页还未创建：已切回原车，请先进一次蓝牙");
                go_oem("bt window missing");
            }
        }
        break;
    case ID_A_PROBE: { WCHAR p[MAX_PATH]; _snwprintf(p, MAX_PATH, L"%s\\build\\Smart451-Probe.exe", g_base);
        if (!launch(p)) toast(L"未找到 Smart451-Probe.exe");
        break; }
    case ID_A_TONE: case ID_S_TONE: sys_tone_async(); toast(L"播放测试音"); break;
    case ID_A_EXIT: case ID_S_EXIT: if (confirm(id)) DestroyWindow(g_wnd); break;
    case ID_S_NIGHT: g_night = !g_night; ui_set_theme(g_night); settings_save(); break;
    case ID_S_TOP: g_top = !g_top; SetWindowPos(g_wnd, g_top ? HWND_TOPMOST : HWND_NOTOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE);
        settings_save(); break;
    default:
        if (id >= ID_M_ROW0 && id < ID_M_ROW0 + 4) media_cmd(MC_PLAY, g_list_top + id - ID_M_ROW0);
        else if (id >= ID_OB0 && id < ID_OB0 + OB_COUNT) {
            int r = oem_press(g_wnd, id - ID_OB0);
            toast(r > 0 ? L"已发送给原车" : L"原车页面未打开");
        }
        break;
    }
    repaint();
}

static LRESULT CALLBACK WndProc(HWND h, UINT m, WPARAM w, LPARAM l) {
    int x = (short)LOWORD(l), y = (short)HIWORD(l);
    switch (m) {
    case WM_PAINT: { PAINTSTRUCT ps; HDC dc = BeginPaint(h, &ps);
        render(g_mem, g_page); BitBlt(dc, 0, 0, SCR_W, SCR_H, g_mem, 0, 0, SRCCOPY);
        EndPaint(h, &ps); return 0; }
    case WM_ERASEBKGND: return 1;
    case WM_LBUTTONDOWN: g_pressed = hit_find(x, y); if (g_pressed >= 0) { repaint(); UpdateWindow(h); } return 0;
    case WM_LBUTTONUP: { int id = hit_find(x, y), p = g_pressed; g_pressed = -1;
        if (id >= 0 && id == p) action(id); else repaint(); return 0; }
    case WM_TIMER: {
        DWORD now = GetTickCount();
        sys_sample(&S); trip_on_second(); trip_save(0); trip_get(&TR);
        if (now - g_last_perf >= 60000) {
            g_last_perf = now;
            s_log("perf up_min=%lu free_kb=%lu load=%lu cpu=%d gps_dev=%d fix=%d fixes=%lu/%lu media=%d hidden=%d page=%d",
                  (now - g_start) / 60000, S.mem_free_kb, S.mem_load, S.cpu, G.dev, G.fix, G.fixes, G.samples, M.state, g_hidden, g_page);
        }
        repaint(); return 0; }
    case WM_S451_GPS: gps_get(&G); trip_on_gps(&G); trip_get(&TR); if (g_page == PG_DASH || g_page == PG_SET) repaint(); return 0;
    case WM_S451_MEDIA: media_get(&M); if (g_page == PG_MEDIA && g_src == 0) repaint(); return 0;
    case WM_S451_SHOW: come_back(); return 0;
    case WM_DESTROY: PostQuitMessage(0); return 0;
    }
    return DefWindowProc(h, m, w, l);
}

/* ------------------------------------------------------------------ entry */
static void init_paths(void) {
    WCHAR *s; int n;
    GetModuleFileName(NULL, g_base, MAX_PATH);
    s = wcsrchr(g_base, L'\\'); if (s) *s = 0;                     /* exe dir */
    n = wcslen(g_base);
    if (n > 6 && !_wcsicmp(g_base + n - 6, L"\\build")) g_base[n - 6] = 0;
    _snwprintf(g_data, MAX_PATH, L"%s\\data", g_base);
    CreateDirectory(g_data, NULL);
}

int WINAPI WinMain(HINSTANCE hi, HINSTANCE hp, LPWSTR cmd, int show) {
    WNDCLASS wc; MSG msg; HDC dc; HANDLE mx;
    mx = CreateMutex(NULL, FALSE, L"Smart451-OS.single");
    if (mx && GetLastError() == ERROR_ALREADY_EXISTS) {        /* NAVI pressed while we run hidden */
        HWND other = FindWindow(L"Smart451OS", NULL);
        if (other) { PostMessage(other, WM_S451_SHOW, 0, 0); SetForegroundWindow(other); }
        return 0;
    }
    g_start = g_last_perf = GetTickCount();
    init_paths();
    s_log_open();
    s_log("start Smart451-OS %s base=%s", u8(S451_VERSION), u8(g_base));
    settings_load();
    ui_init(); ui_set_theme(g_night);
    trip_load(); trip_get(&TR);
    sys_sample(&S);

    ZeroMemory(&wc, sizeof wc);
    wc.lpfnWndProc = WndProc; wc.hInstance = hi; wc.lpszClassName = L"Smart451OS";
    RegisterClass(&wc);
    /* Window first (Stage 1: the shell ended a navigation process that had no window).
       Not topmost by default, so shell pop-ups such as incoming calls stay visible. */
    g_wnd = CreateWindowEx(g_top ? WS_EX_TOPMOST : 0, wc.lpszClassName, L"Smart451-OS", WS_POPUP | WS_VISIBLE,
                           0, 0, SCR_W, SCR_H, NULL, NULL, hi, NULL);
    if (!g_wnd) { s_log("CreateWindow failed err=%lu", GetLastError()); s_log_close(); return 1; }
    dc = GetDC(g_wnd);
    g_mem = CreateCompatibleDC(dc); g_bmp = CreateCompatibleBitmap(dc, SCR_W, SCR_H); g_bmp_old = (HBITMAP)SelectObject(g_mem, g_bmp);
    g_mem2 = CreateCompatibleDC(dc); g_bmp2 = CreateCompatibleBitmap(dc, SCR_W, SCR_H); g_bmp2_old = (HBITMAP)SelectObject(g_mem2, g_bmp2);
    ReleaseDC(g_wnd, dc);
    SetForegroundWindow(g_wnd); UpdateWindow(g_wnd);

    gps_start(g_wnd);
    media_start(g_wnd);
    SetTimer(g_wnd, 1, 1000, NULL);
    s_log("ui ready in %lu ms", GetTickCount() - g_start);

    while (GetMessage(&msg, NULL, 0, 0)) { TranslateMessage(&msg); DispatchMessage(&msg); }

    s_log("exit requested");
    KillTimer(g_wnd, 1);
    trip_save(1);
    media_stop();
    gps_stop();
    SelectObject(g_mem, g_bmp_old); DeleteObject(g_bmp); DeleteDC(g_mem);
    SelectObject(g_mem2, g_bmp2_old); DeleteObject(g_bmp2); DeleteDC(g_mem2);
    ui_free();
    g_mgr = find_mgr(); if (g_mgr) SetForegroundWindow(g_mgr);
    s_log("exit done");
    s_log_close();
    if (mx) CloseHandle(mx);
    return 0;
}
