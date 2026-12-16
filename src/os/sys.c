/* Smart451-OS sys.c -- log file, system sampling, audio test tone. */
#include "s451.h"
#include <mmsystem.h>
#include <stdio.h>
#include <stdarg.h>

static FILE *s_lf;
static CRITICAL_SECTION s_lcs;
static int s_lcs_ok;

const char *u8(const WCHAR *w) {
    static char buf[4][400]; static int k;
    char *b = buf[k++ & 3];
    if (!w || WideCharToMultiByte(CP_UTF8, 0, w, -1, b, 400, NULL, NULL) <= 0) b[0] = 0;
    return b;
}

/* data\s451.log, rotated to s451.old.log above 256 KB. No GPS positions are ever logged. */
void s_log_open(void) {
    WCHAR p[MAX_PATH], o[MAX_PATH]; HANDLE h; DWORD sz = 0;
    if (!s_lcs_ok) { InitializeCriticalSection(&s_lcs); s_lcs_ok = 1; }
    _snwprintf(p, MAX_PATH, L"%s\\s451.log", g_data);
    _snwprintf(o, MAX_PATH, L"%s\\s451.old.log", g_data);
    h = CreateFile(p, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, 0, NULL);
    if (h != INVALID_HANDLE_VALUE) { sz = GetFileSize(h, NULL); CloseHandle(h); }
    if (sz != 0xFFFFFFFF && sz > 256 * 1024) { DeleteFile(o); MoveFile(p, o); }
    s_lf = _wfopen(p, L"a");
}
void s_log_close(void) {
    if (!s_lcs_ok) return;
    EnterCriticalSection(&s_lcs);
    if (s_lf) { fclose(s_lf); s_lf = NULL; }
    LeaveCriticalSection(&s_lcs);
}
void s_log(const char *fmt, ...) {
    va_list ap; SYSTEMTIME t;
    if (!s_lcs_ok) return;
    EnterCriticalSection(&s_lcs);
    if (s_lf) {
        GetLocalTime(&t);
        fprintf(s_lf, "%04u-%02u-%02u %02u:%02u:%02u t=%lu ", t.wYear, t.wMonth, t.wDay, t.wHour, t.wMinute,
                t.wSecond, GetTickCount());
        va_start(ap, fmt); vfprintf(s_lf, fmt, ap); va_end(ap);
        fputc('\n', s_lf); fflush(s_lf);
    }
    LeaveCriticalSection(&s_lcs);
}

typedef DWORD (WINAPI *GIT)(void);
static GIT s_git;
static DWORD s_idle0, s_t0;
static int s_inited;

void sys_sample(SysInfo *s) {
    MEMORYSTATUS ms; OSVERSIONINFO v; ULARGE_INTEGER fa, tot, fr; DWORD idle, t;
    if (!s_inited) {
        s_git = (GIT)GetProcAddress(GetModuleHandle(L"coredll.dll"), L"GetIdleTime");
        if (s_git) { s_idle0 = s_git(); s_t0 = GetTickCount(); }
        s->cpu = -1; s_inited = 1;
    }
    v.dwOSVersionInfoSize = sizeof v;
    if (GetVersionEx(&v)) { s->ce_major = v.dwMajorVersion; s->ce_minor = v.dwMinorVersion; s->ce_build = v.dwBuildNumber; }
    ms.dwLength = sizeof ms; GlobalMemoryStatus(&ms);
    s->mem_total_kb = ms.dwTotalPhys / 1024; s->mem_free_kb = ms.dwAvailPhys / 1024; s->mem_load = ms.dwMemoryLoad;
    if (s_git) {
        idle = s_git(); t = GetTickCount();
        if (t - s_t0 >= 500) {
            DWORD di = idle - s_idle0, dt = t - s_t0;
            s->cpu = di >= dt ? 0 : (int)(100 - di * 100 / dt);
            s_idle0 = idle; s_t0 = t;
        }
    }
    s->uptime_s = GetTickCount() / 1000;
    if (GetDiskFreeSpaceEx(L"\\Storage Card", &fa, &tot, &fr)) {
        s->tf_free_mb = (DWORD)(fa.QuadPart >> 20); s->tf_total_mb = (DWORD)(tot.QuadPart >> 20);
    }
    s->usb = (GetFileAttributes(L"\\USB Disk") != 0xFFFFFFFF);
    s->usb_free_mb = 0;
    if (s->usb && GetDiskFreeSpaceEx(L"\\USB Disk", &fa, &tot, &fr)) s->usb_free_mb = (DWORD)(fa.QuadPart >> 20);
}

/* ---- test tone: same parameters as Smart451-Probe (Confirmed on the unit) */
static volatile int s_tone = -1;
static DWORD WINAPI tone_thread(LPVOID a) {
    static short pcm[22050 / 2]; WAVEFORMATEX wf; HWAVEOUT ho; WAVEHDR hdr; MMRESULT rc; DWORD t; unsigned i;
    for (i = 0; i < sizeof pcm / 2; i++) { int k = i % 50; pcm[i] = (short)((k < 25 ? k : 50 - k) * 160 - 2000); }
    memset(&wf, 0, sizeof wf); wf.wFormatTag = WAVE_FORMAT_PCM; wf.nChannels = 1; wf.nSamplesPerSec = 22050;
    wf.wBitsPerSample = 16; wf.nBlockAlign = 2; wf.nAvgBytesPerSec = 44100;
    rc = waveOutOpen(&ho, WAVE_MAPPER, &wf, 0, 0, CALLBACK_NULL);
    if (rc != MMSYSERR_NOERROR) { s_log("tone open rc=%u", rc); s_tone = 2; return 0; }
    memset(&hdr, 0, sizeof hdr); hdr.lpData = (LPSTR)pcm; hdr.dwBufferLength = sizeof pcm;
    waveOutPrepareHeader(ho, &hdr, sizeof hdr); waveOutWrite(ho, &hdr, sizeof hdr);
    t = GetTickCount();
    while (!(hdr.dwFlags & WHDR_DONE) && GetTickCount() - t < 3000) Sleep(20);
    s_tone = (hdr.dwFlags & WHDR_DONE) ? 1 : 2;
    waveOutReset(ho); waveOutUnprepareHeader(ho, &hdr, sizeof hdr); waveOutClose(ho);
    s_log("tone result=%d ms=%lu", s_tone, GetTickCount() - t);
    return 0;
}
void sys_tone_async(void) {
    HANDLE h;
    if (s_tone == 0) return;
    s_tone = 0;
    h = CreateThread(NULL, 0, tone_thread, NULL, 0, NULL);
    if (h) CloseHandle(h); else s_tone = 2;
}
int sys_tone_result(void) { return s_tone; }
