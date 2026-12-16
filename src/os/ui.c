/* Smart451-OS ui.c -- design tokens, fonts and GDI primitives (CE 6.0 GDI subset:
 * no MoveTo/LineTo/Arc, so lines are Polyline and arcs are point lists). */
#include "s451.h"
#include <math.h>

#ifndef ANTIALIASED_QUALITY
#define ANTIALIASED_QUALITY 4
#endif
#ifndef GB2312_CHARSET
#define GB2312_CHARSET 134
#endif

Theme T;
HFONT g_f[F_COUNT];
int g_pressed = -1;

/* Day: dark UI with high contrast. Night: lower luminance, amber accent (less glare). */
static const Theme DAY = {
    RGB(16, 18, 24), RGB(8, 9, 12), RGB(30, 34, 44), RGB(48, 54, 70),
    RGB(242, 245, 250), RGB(160, 168, 184), RGB(92, 98, 112),
    RGB(56, 150, 255), RGB(255, 255, 255), RGB(70, 205, 120), RGB(255, 180, 60), RGB(255, 90, 78), RGB(52, 58, 72) };
static const Theme NIGHT = {
    RGB(4, 5, 7), RGB(0, 0, 0), RGB(16, 18, 22), RGB(30, 33, 40),
    RGB(176, 180, 188), RGB(110, 116, 126), RGB(62, 66, 74),
    RGB(196, 120, 30), RGB(20, 12, 4), RGB(84, 150, 96), RGB(190, 130, 46), RGB(190, 74, 64), RGB(34, 38, 46) };

static HFONT mk(const WCHAR *face, int px, int bold, int charset) {
    LOGFONT lf;
    ZeroMemory(&lf, sizeof lf);
    lf.lfHeight = -px; lf.lfWeight = bold ? FW_BOLD : FW_NORMAL;
    lf.lfQuality = ANTIALIASED_QUALITY; lf.lfCharSet = (BYTE)charset;
    wcscpy(lf.lfFaceName, face);
    return CreateFontIndirect(&lf);
}

void ui_init(void) {
    /* Chinese labels: SimSun (\Windows\simsun.ttc, Confirmed on the unit).
       Digits: Arial bold (\Windows\arialbd.ttf, Confirmed). */
    g_f[F_S] = mk(L"SimSun", 18, 0, GB2312_CHARSET);
    g_f[F_M] = mk(L"SimSun", 22, 0, GB2312_CHARSET);
    g_f[F_L] = mk(L"SimSun", 26, 1, GB2312_CHARSET);
    g_f[F_T] = mk(L"Arial", 26, 1, ANSI_CHARSET);
    g_f[F_NUM_M] = mk(L"Arial", 40, 1, ANSI_CHARSET);
    g_f[F_NUM_L] = mk(L"Arial", 64, 1, ANSI_CHARSET);
    g_f[F_NUM_XL] = mk(L"Arial", 168, 1, ANSI_CHARSET);
    T = DAY;
}
void ui_set_theme(int night) { T = night ? NIGHT : DAY; }
void ui_free(void) { int i; for (i = 0; i < F_COUNT; i++) if (g_f[i]) DeleteObject(g_f[i]); }

void ui_fill(HDC dc, int x, int y, int w, int h, COLORREF c) {
    RECT r; HBRUSH b = CreateSolidBrush(c);
    r.left = x; r.top = y; r.right = x + w; r.bottom = y + h;
    FillRect(dc, &r, b); DeleteObject(b);
}

void ui_card(HDC dc, int x, int y, int w, int h, COLORREF c) {
    HBRUSH b = CreateSolidBrush(c), ob; HPEN op;
    ob = (HBRUSH)SelectObject(dc, b); op = (HPEN)SelectObject(dc, GetStockObject(NULL_PEN));
    RoundRect(dc, x, y, x + w + 1, y + h + 1, 16, 16);
    SelectObject(dc, ob); SelectObject(dc, op); DeleteObject(b);
}

void ui_text(HDC dc, int font, COLORREF c, int x, int y, int w, int h, const WCHAR *s, UINT fmt) {
    RECT r; HFONT of = (HFONT)SelectObject(dc, g_f[font]);
    r.left = x; r.top = y; r.right = x + w; r.bottom = y + h;
    SetBkMode(dc, TRANSPARENT); SetTextColor(dc, c);
    DrawText(dc, s, -1, &r, fmt | DT_NOPREFIX);
    SelectObject(dc, of);
}

void ui_line(HDC dc, int x0, int y0, int x1, int y1, COLORREF c, int width) {
    POINT p[2]; HPEN pen = CreatePen(PS_SOLID, width, c), op = (HPEN)SelectObject(dc, pen);
    p[0].x = x0; p[0].y = y0; p[1].x = x1; p[1].y = y1;
    Polyline(dc, p, 2);
    SelectObject(dc, op); DeleteObject(pen);
}

static void poly(HDC dc, const POINT *p, int n, COLORREF c, int filled, int width) {
    HPEN pen = CreatePen(PS_SOLID, width, c), op = (HPEN)SelectObject(dc, pen);
    if (filled) {
        HBRUSH b = CreateSolidBrush(c), ob = (HBRUSH)SelectObject(dc, b);
        Polygon(dc, p, n); SelectObject(dc, ob); DeleteObject(b);
    } else Polyline(dc, p, n);
    SelectObject(dc, op); DeleteObject(pen);
}
static void circle(HDC dc, int cx, int cy, int r, COLORREF c, int filled, int width) {
    HPEN pen = CreatePen(PS_SOLID, width, c), op = (HPEN)SelectObject(dc, pen);
    HBRUSH b = filled ? CreateSolidBrush(c) : NULL;
    HBRUSH ob = (HBRUSH)SelectObject(dc, filled ? (HGDIOBJ)b : GetStockObject(NULL_BRUSH));
    Ellipse(dc, cx - r, cy - r, cx + r + 1, cy + r + 1);
    SelectObject(dc, ob); SelectObject(dc, op); DeleteObject(pen); if (b) DeleteObject(b);
}
static void box(HDC dc, int x, int y, int w, int h, COLORREF c) { ui_fill(dc, x, y, w, h, c); }

void ui_bar(HDC dc, int x, int y, int w, int h, int permille, COLORREF fg) {
    if (permille < 0) permille = 0;
    if (permille > 1000) permille = 1000;
    ui_card(dc, x, y, w, h, T.line);
    if (permille) ui_card(dc, x, y, w * permille / 1000, h, fg);
}

/* Simple line icons, drawn inside a square of radius r around (cx, cy). */
void ui_icon(HDC dc, int k, int cx, int cy, int r, COLORREF c) {
    POINT p[16]; int i, s = r / 3 > 1 ? r / 3 : 2;
    switch (k) {
    case IC_DASH:                                     /* speedometer: arc + needle */
        for (i = 0; i <= 12; i++) { double a = 3.14159 * (1.0 + i / 12.0);
            p[i].x = cx + (int)(r * cos(a)); p[i].y = cy + r / 3 + (int)(r * sin(a)); }
        poly(dc, p, 13, c, 0, 3);
        ui_line(dc, cx, cy + r / 3, cx + r / 2, cy - r / 3, c, 3);
        circle(dc, cx, cy + r / 3, 3, c, 1, 1); break;
    case IC_TRIP:                                     /* route with two stops */
        p[0].x = cx - r; p[0].y = cy + r / 2; p[1].x = cx - r / 3; p[1].y = cy - r / 3;
        p[2].x = cx + r / 3; p[2].y = cy + r / 3; p[3].x = cx + r; p[3].y = cy - r / 2;
        poly(dc, p, 4, c, 0, 3);
        circle(dc, p[0].x, p[0].y, 4, c, 1, 1); circle(dc, p[3].x, p[3].y, 5, c, 0, 2); break;
    case IC_MUSIC:                                    /* two beamed notes */
        circle(dc, cx - r / 2, cy + r / 2, s + 1, c, 1, 1); circle(dc, cx + r / 2, cy + r / 3, s + 1, c, 1, 1);
        ui_line(dc, cx - r / 2 + s, cy + r / 2, cx - r / 2 + s, cy - r / 2, c, 3);
        ui_line(dc, cx + r / 2 + s, cy + r / 3, cx + r / 2 + s, cy - 2 * r / 3, c, 3);
        ui_line(dc, cx - r / 2 + s, cy - r / 2, cx + r / 2 + s, cy - 2 * r / 3, c, 4); break;
    case IC_APPS:                                     /* 2x2 tiles */
        box(dc, cx - r, cy - r, r - 3, r - 3, c); box(dc, cx + 3, cy - r, r - 3, r - 3, c);
        box(dc, cx - r, cy + 3, r - 3, r - 3, c); box(dc, cx + 3, cy + 3, r - 3, r - 3, c); break;
    case IC_SET:                                      /* gear: ring + 8 teeth */
        for (i = 0; i < 8; i++) { double a = i * 3.14159 / 4;
            ui_line(dc, cx + (int)(r * 0.55 * cos(a)), cy + (int)(r * 0.55 * sin(a)),
                    cx + (int)(r * cos(a)), cy + (int)(r * sin(a)), c, 4); }
        circle(dc, cx, cy, r * 6 / 10, c, 0, 3); circle(dc, cx, cy, r / 4, c, 0, 2); break;
    case IC_HOME:                                     /* house */
        p[0].x = cx - r; p[0].y = cy; p[1].x = cx; p[1].y = cy - r; p[2].x = cx + r; p[2].y = cy;
        poly(dc, p, 3, c, 0, 3);
        p[0].x = cx - 2 * r / 3; p[0].y = cy - r / 6; p[1].x = cx - 2 * r / 3; p[1].y = cy + r;
        p[2].x = cx + 2 * r / 3; p[2].y = cy + r; p[3].x = cx + 2 * r / 3; p[3].y = cy - r / 6;
        poly(dc, p, 4, c, 0, 3); break;
    case IC_PLAY:
        p[0].x = cx - r / 2; p[0].y = cy - r; p[1].x = cx + r; p[1].y = cy; p[2].x = cx - r / 2; p[2].y = cy + r;
        poly(dc, p, 3, c, 1, 1); break;
    case IC_PAUSE:
        box(dc, cx - r * 2 / 3, cy - r, r / 2, 2 * r, c); box(dc, cx + r / 6, cy - r, r / 2, 2 * r, c); break;
    case IC_STOP:
        box(dc, cx - r * 3 / 4, cy - r * 3 / 4, r * 3 / 2, r * 3 / 2, c); break;
    case IC_NEXT: case IC_PREV: {
        int d = k == IC_NEXT ? 1 : -1;
        p[0].x = cx - d * r; p[0].y = cy - r; p[1].x = cx + d * r / 2; p[1].y = cy; p[2].x = cx - d * r; p[2].y = cy + r;
        poly(dc, p, 3, c, 1, 1);
        box(dc, d > 0 ? cx + r / 2 : cx - r / 2 - r / 3, cy - r, r / 3, 2 * r, c); break; }
    case IC_UP: case IC_DOWN: {
        int d = k == IC_UP ? -1 : 1;
        p[0].x = cx - r; p[0].y = cy - d * r / 2; p[1].x = cx; p[1].y = cy + d * r / 2; p[2].x = cx + r; p[2].y = cy - d * r / 2;
        poly(dc, p, 3, c, 0, 4); break; }
    case IC_NAVI:                                     /* arrow head */
        p[0].x = cx; p[0].y = cy - r; p[1].x = cx + r * 3 / 4; p[1].y = cy + r;
        p[2].x = cx; p[2].y = cy + r / 2; p[3].x = cx - r * 3 / 4; p[3].y = cy + r;
        poly(dc, p, 4, c, 1, 1); break;
    case IC_BT:                                       /* bluetooth rune */
        p[0].x = cx - r / 2; p[0].y = cy - r / 2; p[1].x = cx + r / 2; p[1].y = cy + r / 2;
        p[2].x = cx; p[2].y = cy + r; p[3].x = cx; p[3].y = cy - r;
        p[4].x = cx + r / 2; p[4].y = cy - r / 2; p[5].x = cx - r / 2; p[5].y = cy + r / 2;
        poly(dc, p, 6, c, 0, 3); break;
    case IC_PROBE:                                    /* pulse line */
        p[0].x = cx - r; p[0].y = cy; p[1].x = cx - r / 3; p[1].y = cy; p[2].x = cx - r / 6; p[2].y = cy - r;
        p[3].x = cx + r / 6; p[3].y = cy + r; p[4].x = cx + r / 3; p[4].y = cy; p[5].x = cx + r; p[5].y = cy;
        poly(dc, p, 6, c, 0, 3); break;
    case IC_EXIT:                                     /* power symbol */
        for (i = 0; i <= 10; i++) { double a = -3.14159 / 2 + 0.6 + i * (2 * 3.14159 - 1.2) / 10;
            p[i].x = cx + (int)(r * cos(a)); p[i].y = cy + (int)(r * sin(a)); }
        poly(dc, p, 11, c, 0, 3); ui_line(dc, cx, cy - r - 2, cx, cy, c, 3); break;
    case IC_REFRESH:
        for (i = 0; i <= 10; i++) { double a = 0.4 + i * 4.8 / 10;
            p[i].x = cx + (int)(r * cos(a)); p[i].y = cy + (int)(r * sin(a)); }
        poly(dc, p, 11, c, 0, 3);
        p[0].x = p[10].x - 6; p[0].y = p[10].y - 6; p[1] = p[10]; p[2].x = p[10].x + 7; p[2].y = p[10].y - 3;
        poly(dc, p, 3, c, 0, 3); break;
    }
}

/* Compass rose with a needle at `head` degrees (0 = north). */
void ui_compass(HDC dc, int cx, int cy, int r, int head, int valid) {
    POINT p[4]; double a = (head - 90) * 3.14159 / 180.0, b;
    circle(dc, cx, cy, r, T.line, 0, 3);
    ui_text(dc, F_S, T.sub, cx - 10, cy - r + 3, 20, 20, L"N", DT_CENTER | DT_SINGLELINE);
    if (!valid) { ui_text(dc, F_T, T.dim, cx - r, cy - 14, 2 * r, 28, L"--", DT_CENTER | DT_SINGLELINE); return; }
    b = a + 3.14159 / 2;
    p[0].x = cx + (int)(r * 0.8 * cos(a)); p[0].y = cy + (int)(r * 0.8 * sin(a));
    p[1].x = cx + (int)(r * 0.22 * cos(b)); p[1].y = cy + (int)(r * 0.22 * sin(b));
    p[2].x = cx - (int)(r * 0.35 * cos(a)); p[2].y = cy - (int)(r * 0.35 * sin(a));
    p[3].x = cx - (int)(r * 0.22 * cos(b)); p[3].y = cy - (int)(r * 0.22 * sin(b));
    poly(dc, p, 4, T.accent, 1, 1);
}

/* ---- hit testing: each frame registers its touch targets while drawing */
#define HIT_MAX 64
static struct { int id; RECT r; } s_hit[HIT_MAX];
static int s_nhit;
void hit_clear(void) { s_nhit = 0; }
void hit_add(int id, int x, int y, int w, int h) {
    if (s_nhit >= HIT_MAX) return;
    s_hit[s_nhit].id = id; s_hit[s_nhit].r.left = x; s_hit[s_nhit].r.top = y;
    s_hit[s_nhit].r.right = x + w; s_hit[s_nhit].r.bottom = y + h; s_nhit++;
}
int hit_find(int x, int y) {
    int i;
    for (i = s_nhit - 1; i >= 0; i--)
        if (x >= s_hit[i].r.left && x < s_hit[i].r.right && y >= s_hit[i].r.top && y < s_hit[i].r.bottom)
            return s_hit[i].id;
    return -1;
}

/* Button: rounded card, optional icon above the label; pressed state = lighter fill. */
void ui_button(HDC dc, int id, int x, int y, int w, int h, const WCHAR *label, int icon, int style) {
    COLORREF bg = T.card, fg = T.text;
    int pressed = (g_pressed == id && style != BS_DISABLED);
    if (style == BS_ACCENT) { bg = T.accent; fg = T.accent_txt; }
    else if (style == BS_DANGER) { bg = RGB(GetRValue(T.bad) / 2, GetGValue(T.bad) / 3, GetBValue(T.bad) / 3); }
    else if (style == BS_DISABLED) { fg = T.dim; }
    if (pressed) bg = T.card_hi;
    ui_card(dc, x, y, w, h, bg);
    if (icon >= 0 && h >= 64) {
        ui_icon(dc, icon, x + w / 2, y + h / 2 - 12, 13, fg);
        ui_text(dc, F_M, fg, x, y + h / 2 + 8, w, 26, label, DT_CENTER | DT_SINGLELINE);
    } else if (icon >= 0) {
        ui_icon(dc, icon, x + 30, y + h / 2, 11, fg);
        ui_text(dc, F_M, fg, x + 52, y, w - 56, h, label, DT_LEFT | DT_VCENTER | DT_SINGLELINE);
    } else ui_text(dc, F_M, fg, x, y, w, h, label, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
    if (style != BS_DISABLED) hit_add(id, x, y, w, h);
}
