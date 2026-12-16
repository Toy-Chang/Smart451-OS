/*
 * HelloWinCE -- Stage 1 / PoC 1. Smallest full-screen GUI test for the Smart 451 head unit.
 * Shows screen size and OS version; tap anywhere to exit back to the OEM shell.
 * Writes nothing. Uses only coredll.
 */
#include <windows.h>

static WCHAR g_line[160];

static LRESULT CALLBACK WndProc(HWND h, UINT m, WPARAM w, LPARAM l) {
    switch (m) {
    case WM_PAINT: {
        PAINTSTRUCT ps; RECT r; HDC dc = BeginPaint(h, &ps);
        HBRUSH bg = CreateSolidBrush(RGB(16, 18, 24));
        GetClientRect(h, &r); FillRect(dc, &r, bg); DeleteObject(bg);
        SetBkMode(dc, TRANSPARENT); SetTextColor(dc, RGB(230, 235, 245));
        DrawText(dc, L"Smart451-OS  Hello WinCE", -1, &r, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
        r.top += 60;
        SetTextColor(dc, RGB(120, 200, 255));
        DrawText(dc, g_line, -1, &r, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
        r.top += 60;
        SetTextColor(dc, RGB(150, 150, 160));
        DrawText(dc, L"Tap to exit", -1, &r, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
        EndPaint(h, &ps);
        return 0;
    }
    case WM_LBUTTONUP: DestroyWindow(h); return 0;
    case WM_DESTROY: PostQuitMessage(0); return 0;
    }
    return DefWindowProc(h, m, w, l);
}

int WINAPI WinMain(HINSTANCE hi, HINSTANCE hp, LPWSTR cmd, int show) {
    WNDCLASS wc; MSG msg; HWND h; OSVERSIONINFO v;
    int cx = GetSystemMetrics(SM_CXSCREEN), cy = GetSystemMetrics(SM_CYSCREEN);
    v.dwOSVersionInfoSize = sizeof v; GetVersionEx(&v);
    wsprintf(g_line, L"Screen %dx%d   CE %lu.%lu build %lu", cx, cy,
             v.dwMajorVersion, v.dwMinorVersion, v.dwBuildNumber);
    ZeroMemory(&wc, sizeof wc);
    wc.lpfnWndProc = WndProc; wc.hInstance = hi; wc.lpszClassName = L"Smart451Hello";
    RegisterClass(&wc);
    h = CreateWindowEx(WS_EX_TOPMOST, wc.lpszClassName, L"Smart451-OS", WS_POPUP | WS_VISIBLE,
                       0, 0, cx, cy, NULL, NULL, hi, NULL);
    if (!h) return 1;
    SetForegroundWindow(h);
    while (GetMessage(&msg, NULL, 0, 0)) { TranslateMessage(&msg); DispatchMessage(&msg); }
    return 0;
}
