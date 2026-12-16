/* agent_llmon.exe <logfile> - passive WH_MOUSE_LL monitor (passes everything).
 * Hooks are called newest-first, so if this is started BEFORE WheelLock it is
 * called AFTER WheelLock and logs only the events WheelLock let through. */
#ifndef UNICODE
#define UNICODE
#endif
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <shellapi.h>
#include <stdio.h>

static FILE *g_log;

static LRESULT CALLBACK hook(int code, WPARAM wp, LPARAM lp)
{
    if (code == HC_ACTION && wp != WM_MOUSEMOVE) {
        const MSLLHOOKSTRUCT *m = (const MSLLHOOKSTRUCT *)lp;
        const char *n = wp == WM_RBUTTONDOWN ? "RDOWN" : wp == WM_RBUTTONUP ? "RUP" :
                        wp == WM_LBUTTONDOWN ? "LDOWN" : wp == WM_LBUTTONUP ? "LUP" :
                        wp == WM_MOUSEWHEEL ? "WHEEL" : wp == WM_MOUSEHWHEEL ? "HWHEEL" : "OTHER";
        fprintf(g_log, "%lu LL %s t=%lu pt=%ld,%ld inj=%d\n", (unsigned long)GetTickCount(), n,
                (unsigned long)m->time, m->pt.x, m->pt.y, (m->flags & LLMHF_INJECTED) ? 1 : 0);
        fflush(g_log);
    }
    return CallNextHookEx(NULL, code, wp, lp);
}

int WINAPI wWinMain(HINSTANCE inst, HINSTANCE p, PWSTR cmd, int show)
{
    (void)p; (void)show; (void)cmd;
    int argc; LPWSTR *argv = CommandLineToArgvW(GetCommandLineW(), &argc);
    if (argc < 2) return 2;
    g_log = _wfopen(argv[1], L"w");
    if (!g_log) return 3;
    HHOOK h = SetWindowsHookExW(WH_MOUSE_LL, hook, inst, 0);
    fprintf(g_log, "%lu READY hook=%d\n", (unsigned long)GetTickCount(), h != NULL); fflush(g_log);
    MSG msg;
    while (GetMessageW(&msg, NULL, 0, 0) > 0) DispatchMessageW(&msg);
    return 0;
}
