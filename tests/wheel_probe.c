/* Test-only Windows program: a full-screen window that logs every mouse/key
 * event it receives, so the integration test can see exactly what apps see.
 *   wheel_probe.exe <logfile> [menu]
 * With "menu", a right-click opens a standard popup menu (like Explorer). */
#ifndef UNICODE
#define UNICODE
#endif
#define _UNICODE
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <shellapi.h>
#include <stdio.h>

static FILE *g_log;
static int g_menu_mode;

static void logf_(const char *fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    fprintf(g_log, "%lu ", (unsigned long)GetTickCount());
    vfprintf(g_log, fmt, ap);
    fputc('\n', g_log);
    fflush(g_log);
    va_end(ap);
}

static LRESULT CALLBACK proc(HWND h, UINT m, WPARAM wp, LPARAM lp)
{
    switch (m) {
    case WM_MOUSEWHEEL:  logf_("WHEEL %d", (short)HIWORD(wp)); return 0;
    case WM_MOUSEHWHEEL: logf_("HWHEEL %d", (short)HIWORD(wp)); return 0;
    case WM_RBUTTONDOWN: logf_("RDOWN"); return 0;
    case WM_RBUTTONUP:   logf_("RUP"); break;              /* let DefWindowProc raise WM_CONTEXTMENU */
    case WM_RBUTTONDBLCLK: logf_("RDBL"); return 0;
    case WM_LBUTTONDOWN: logf_("LDOWN"); return 0;
    case WM_LBUTTONUP:   logf_("LUP"); return 0;
    case WM_MBUTTONDOWN: logf_("MDOWN"); return 0;
    case WM_MBUTTONUP:   logf_("MUP"); return 0;
    case WM_KEYDOWN:     logf_("KEYDOWN %u", (unsigned)wp); return 0;
    case WM_CONTEXTMENU:
        logf_("CONTEXTMENU");
        if (g_menu_mode) {
            HMENU pm = CreatePopupMenu();
            AppendMenuW(pm, MF_STRING, 1, L"Item one");
            AppendMenuW(pm, MF_STRING, 2, L"Item two");
            POINT pt; GetCursorPos(&pt);
            logf_("MENU_OPEN");
            int r = TrackPopupMenu(pm, TPM_RETURNCMD | TPM_RIGHTBUTTON, pt.x, pt.y, 0, h, NULL);
            logf_("MENU_CLOSED %d", r);
            DestroyMenu(pm);
        }
        return 0;
    case WM_DESTROY: PostQuitMessage(0); return 0;
    }
    return DefWindowProcW(h, m, wp, lp);
}

int WINAPI wWinMain(HINSTANCE inst, HINSTANCE p, PWSTR cmd, int show)
{
    (void)p; (void)show;
    int argc; LPWSTR *argv = CommandLineToArgvW(GetCommandLineW(), &argc);
    if (argc < 2) return 2;
    g_log = _wfopen(argv[1], L"w");
    if (!g_log) return 3;
    g_menu_mode = (argc > 2 && lstrcmpiW(argv[2], L"menu") == 0);
    (void)cmd;

    WNDCLASSW wc = {0};
    wc.lpfnWndProc = proc; wc.hInstance = inst; wc.lpszClassName = L"WheelProbe";
    wc.hbrBackground = (HBRUSH)GetStockObject(WHITE_BRUSH);
    wc.hCursor = LoadCursorW(NULL, MAKEINTRESOURCEW(32512));
    RegisterClassW(&wc);
    HWND h = CreateWindowW(L"WheelProbe", L"WheelProbe", WS_POPUP | WS_VISIBLE,
                           0, 0, GetSystemMetrics(SM_CXSCREEN), GetSystemMetrics(SM_CYSCREEN),
                           NULL, NULL, inst, NULL);
    SetForegroundWindow(h); SetFocus(h);
    logf_("READY");
    MSG msg;
    while (GetMessageW(&msg, NULL, 0, 0) > 0) { TranslateMessage(&msg); DispatchMessageW(&msg); }
    fclose(g_log);
    return 0;
}
