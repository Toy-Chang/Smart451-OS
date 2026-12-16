/* Smart451-OS oem.c -- "remote control" of the RoadRover shell's own on-screen buttons.
 *
 * Bluetooth music and FM cannot be driven directly (docs/PLATFORM_ANALYSIS.md §6): the BT stack
 * and the radio driver are private to \StaticStore\I9\Manager.exe. Instead Smart451-OS posts a
 * WM_LBUTTONDOWN/UP pair to the shell window at the position of the shell's own button,
 * so the shell does the real work and its screen is not brought to the front.
 * Button positions come from the 800x480 screenshots taken by Smart451-Probe v0.2
 * (not published, docs/PLATFORM_ANALYSIS.md §7). Verified on the car with v0.3.0 (docs/TEST_REPORT.md).
 * v0.3.0 also had a synthetic-touch method (mouse_event); it switched the screen to the
 * OEM page and was removed in v0.3.1. */
#include "s451.h"

typedef struct { const WCHAR *title; int x, y; const char *name; } OemBtn;

/* Window titles are exact, including the trailing space of "RADIO ". */
#define W_BT    L"CIS Bluetooth"
#define W_RADIO L"RADIO "

static const OemBtn BTN[OB_COUNT] = {
    /* Bluetooth page (cap_152069_0): music box at left */
    { W_BT, 66, 361, "bt_prev" }, { W_BT, 168, 361, "bt_playpause" }, { W_BT, 269, 361, "bt_next" },
    /* Radio page (cap_63981_0) */
    { W_RADIO, 55, 105, "fm_step_down" }, { W_RADIO, 735, 105, "fm_step_up" },
    { W_RADIO, 398, 378, "fm_seek_down" }, { W_RADIO, 553, 378, "fm_seek_up" }, { W_RADIO, 708, 378, "fm_autoscan" },
    { W_RADIO, 111, 225, "fm_p1" }, { W_RADIO, 306, 225, "fm_p2" }, { W_RADIO, 500, 225, "fm_p3" }, { W_RADIO, 690, 225, "fm_p4" },
    { W_RADIO, 111, 295, "fm_p5" }, { W_RADIO, 306, 295, "fm_p6" }, { W_RADIO, 500, 295, "fm_p7" }, { W_RADIO, 690, 295, "fm_p8" },
    { W_RADIO, 80, 448, "fm_band_fm1" }, { W_RADIO, 240, 448, "fm_band_fm2" }, { W_RADIO, 400, 448, "fm_band_fm3" },
    { W_RADIO, 560, 448, "fm_band_fm4" }, { W_RADIO, 720, 448, "fm_band_am" },
};

HWND oem_window(int page) { return FindWindow(L"CISWnd", page == OP_BT ? W_BT : W_RADIO); }

int oem_press(HWND self, int b) {
    const OemBtn *k; HWND w; POINT pt; BOOL r1, r2; LPARAM lp;
    (void)self;
    if (b < 0 || b >= OB_COUNT) return 0;
    k = &BTN[b];
    w = FindWindow(L"CISWnd", k->title);
    if (!w) { s_log("oem %s: window \"%s\" missing", k->name, u8(k->title)); return -1; }
    pt.x = k->x; pt.y = k->y; ScreenToClient(w, &pt);     /* the windows are 0,0,800,480: no change expected */
    lp = MAKELPARAM(pt.x, pt.y);
    r1 = PostMessage(w, WM_LBUTTONDOWN, MK_LBUTTON, lp);
    r2 = PostMessage(w, WM_LBUTTONUP, 0, lp);
    s_log("oem %s method=post hwnd=%p client=%ld,%ld r=%d/%d", k->name, w, pt.x, pt.y, r1, r2);
    return 1;
}
