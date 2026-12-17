/* agent_probe.exe <logfile> [none|menu|custom|slowmenu]
 * Independent test window (written by the test agent, not the app author).
 * Logs every mouse/key/focus message it receives, plus a low-level keyboard
 * hook that records every keystroke in the system (so an injected Esc is seen
 * even while a modal menu loop owns the keyboard) together with the modifier
 * state at that moment.
 *   none     : right-click does nothing special
 *   menu     : WM_CONTEXTMENU opens a standard TrackPopupMenu (like Explorer)
 *   custom   : WM_CONTEXTMENU opens a custom popup *window* (like Chrome/Electron
 *              menus, which are not Win32 menus)
 *   slowmenu : like menu but waits 300 ms first (slow shell extensions)
 *   stubborn : like menu, but the owner window swallows WM_CANCELMODE (forces Esc fallback)
 *   timermenu <ms> : menu opens <ms> after WM_CONTEXTMENU via a timer (input keeps flowing)
 *   busymenu <ms> : like menu, but the owner thread sleeps <ms> in the first WM_ENTERIDLE
 *              (app briefly busy while its menu is open)
 *   busytimer <ms> : like menu; <ms> after the menu opens the owner thread becomes busy
 *              for 400 ms (so a WM_CANCELMODE posted meanwhile waits in the queue)
 *   xaml     : WM_CONTEXTMENU opens a popup window of class "Xaml_WindowedPopupClass"
 *              (stands in for the Windows 11 Explorer menu; Esc closes it)
 *   leftmenu : right-click does nothing; a LEFT click in the top 100 px opens a menu
 *              (like clicking a menu bar)
 * Window class has CS_DBLCLKS so we also see whether the system itself would
 * have produced WM_RBUTTONDBLCLK / WM_LBUTTONDBLCLK. */
#ifndef UNICODE
#define UNICODE
#endif
#define _UNICODE
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <shellapi.h>
#include <stdio.h>

static FILE *g_log;
static int g_mode; /* 0 none, 1 menu, 2 custom, 3 slowmenu, 4 stubborn, 5 timermenu, 6 leftmenu */
static UINT g_delay = 300;
static int g_idle_slept;
static HWND g_main, g_popup;
static HHOOK g_kbd;

#define GET_Y_LPARAM_(lp) ((int)(short)HIWORD(lp))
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

static LRESULT CALLBACK kbd_hook(int code, WPARAM wp, LPARAM lp)
{
    if (code == HC_ACTION) {
        const KBDLLHOOKSTRUCT *k = (const KBDLLHOOKSTRUCT *)lp;
        int down = (wp == WM_KEYDOWN || wp == WM_SYSKEYDOWN);
        logf_("LLKEY vk=%lu %s inj=%d ctrl=%d shift=%d alt=%d",
              (unsigned long)k->vkCode, down ? "down" : "up",
              (k->flags & LLKHF_INJECTED) ? 1 : 0,
              (GetAsyncKeyState(VK_CONTROL) & 0x8000) ? 1 : 0,
              (GetAsyncKeyState(VK_SHIFT) & 0x8000) ? 1 : 0,
              (GetAsyncKeyState(VK_MENU) & 0x8000) ? 1 : 0);
    }
    return CallNextHookEx(NULL, code, wp, lp);
}

static LRESULT CALLBACK popup_proc(HWND h, UINT m, WPARAM wp, LPARAM lp)
{
    switch (m) {
    case WM_KEYDOWN:
        logf_("POPUP_KEYDOWN %u", (unsigned)wp);
        if (wp == VK_ESCAPE) { logf_("POPUP_CLOSED_BY_ESC"); DestroyWindow(h); }
        return 0;
    case WM_DESTROY: g_popup = NULL; return 0;
    }
    return DefWindowProcW(h, m, wp, lp);
}

static void open_std_menu(HWND h)
{
    HMENU pm = CreatePopupMenu();
    AppendMenuW(pm, MF_STRING, 1, L"Item one");
    AppendMenuW(pm, MF_STRING, 2, L"Item two");
    POINT pt; GetCursorPos(&pt);
    logf_("MENU_OPEN");
    int r = TrackPopupMenu(pm, TPM_RETURNCMD | TPM_RIGHTBUTTON, pt.x, pt.y, 0, h, NULL);
    logf_("MENU_CLOSED %d", r);
    DestroyMenu(pm);
}

static LRESULT CALLBACK proc(HWND h, UINT m, WPARAM wp, LPARAM lp)
{
    switch (m) {
    case WM_MOUSEWHEEL:
        logf_("WHEEL %d", (short)HIWORD(wp));
        if (LOWORD(wp) & (MK_CONTROL | MK_SHIFT)) logf_("WHEEL_MK ctrl=%d shift=%d", !!(LOWORD(wp) & MK_CONTROL), !!(LOWORD(wp) & MK_SHIFT));
        return 0;
    case WM_MOUSEHWHEEL: logf_("HWHEEL %d", (short)HIWORD(wp)); return 0;
    case WM_RBUTTONDOWN: logf_("RDOWN"); return 0;
    case WM_RBUTTONUP:   logf_("RUP"); break;   /* DefWindowProc raises WM_CONTEXTMENU */
    case WM_RBUTTONDBLCLK: logf_("RDBL"); return 0;
    case WM_LBUTTONDOWN: logf_("LDOWN"); return 0;
    case WM_LBUTTONUP:
        logf_("LUP");
        if (g_mode == 6 && GET_Y_LPARAM_(lp) < 100) open_std_menu(h);
        return 0;
    case WM_TIMER:
        if (wp == 77) { KillTimer(h, 77); open_std_menu(h); }
        if (wp == 78) { KillTimer(h, 78); logf_("BUSY_START"); Sleep(400); logf_("BUSY_END"); }
        return 0;
    case WM_LBUTTONDBLCLK: logf_("LDBL"); return 0;
    case WM_MBUTTONDOWN: logf_("MDOWN"); return 0;
    case WM_MBUTTONUP:   logf_("MUP"); return 0;
    case WM_XBUTTONDOWN: logf_("XDOWN %u", (unsigned)HIWORD(wp)); return TRUE;
    case WM_XBUTTONUP:   logf_("XUP %u", (unsigned)HIWORD(wp)); return TRUE;
    case WM_KEYDOWN:     logf_("KEYDOWN %u", (unsigned)wp); return 0;
    case WM_SYSKEYDOWN:  logf_("SYSKEYDOWN %u", (unsigned)wp); break;
    case WM_KILLFOCUS:   logf_("KILLFOCUS"); return 0;
    case WM_ACTIVATE:    if (LOWORD(wp) == WA_INACTIVE) logf_("DEACTIVATED"); break;
    case WM_ENTERIDLE:
        if (g_mode == 7 && !g_idle_slept) { g_idle_slept = 1; logf_("BUSY_START"); Sleep(g_delay); logf_("BUSY_END"); }
        return 0;
    case WM_CANCELMODE:  logf_("CANCELMODE"); if (g_mode == 4) return 0; break;
    case WM_CONTEXTMENU:
        logf_("CONTEXTMENU");
        if (g_mode == 7) { g_idle_slept = 0; open_std_menu(h); }
        else if (g_mode == 9) { SetTimer(h, 78, g_delay, NULL); open_std_menu(h); }
        else if (g_mode == 1 || g_mode == 4) open_std_menu(h);
        else if (g_mode == 5) { SetTimer(h, 77, g_delay, NULL); logf_("MENU_SCHEDULED %u", g_delay); }
        else if (g_mode == 3) { Sleep(300); open_std_menu(h); }
        else if ((g_mode == 2 || g_mode == 8) && !g_popup) {
            POINT pt; GetCursorPos(&pt);
            g_popup = CreateWindowExW(WS_EX_TOPMOST | WS_EX_TOOLWINDOW,
                                      g_mode == 8 ? L"Xaml_WindowedPopupClass" : L"AgentPopup", L"AgentPopup",
                                      WS_POPUP | WS_BORDER | WS_VISIBLE, pt.x, pt.y, 160, 80,
                                      h, NULL, GetModuleHandleW(NULL), NULL);
            SetForegroundWindow(g_popup); SetFocus(g_popup);
            logf_("POPUP_OPEN");
        }
        return 0;
    case WM_DESTROY: PostQuitMessage(0); return 0;
    }
    return DefWindowProcW(h, m, wp, lp);
}

int WINAPI wWinMain(HINSTANCE inst, HINSTANCE p, PWSTR cmd, int show)
{
    (void)p; (void)show; (void)cmd;
    int argc; LPWSTR *argv = CommandLineToArgvW(GetCommandLineW(), &argc);
    if (argc < 2) return 2;
    g_log = _wfopen(argv[1], L"w");
    if (!g_log) return 3;
    if (argc > 2) {
        if (!lstrcmpiW(argv[2], L"menu")) g_mode = 1;
        else if (!lstrcmpiW(argv[2], L"custom")) g_mode = 2;
        else if (!lstrcmpiW(argv[2], L"slowmenu")) g_mode = 3;
        else if (!lstrcmpiW(argv[2], L"stubborn")) g_mode = 4;
        else if (!lstrcmpiW(argv[2], L"timermenu")) g_mode = 5;
        else if (!lstrcmpiW(argv[2], L"leftmenu")) g_mode = 6;
        else if (!lstrcmpiW(argv[2], L"busymenu")) g_mode = 7;
        else if (!lstrcmpiW(argv[2], L"xaml")) g_mode = 8;
        else if (!lstrcmpiW(argv[2], L"busytimer")) g_mode = 9;
        if (argc > 3) g_delay = (UINT)_wtoi(argv[3]);
    }
    WNDCLASSW wc = {0};
    wc.style = CS_DBLCLKS;
    wc.lpfnWndProc = proc; wc.hInstance = inst; wc.lpszClassName = L"AgentProbe";
    wc.hbrBackground = (HBRUSH)GetStockObject(WHITE_BRUSH);
    wc.hCursor = LoadCursorW(NULL, MAKEINTRESOURCEW(32512));
    RegisterClassW(&wc);
    WNDCLASSW pc = {0};
    pc.lpfnWndProc = popup_proc; pc.hInstance = inst; pc.lpszClassName = L"AgentPopup";
    pc.hbrBackground = (HBRUSH)GetStockObject(LTGRAY_BRUSH);
    RegisterClassW(&pc);
    pc.lpszClassName = L"Xaml_WindowedPopupClass";
    RegisterClassW(&pc);
    g_main = CreateWindowW(L"AgentProbe", L"AgentProbe", WS_POPUP | WS_VISIBLE,
                           0, 0, GetSystemMetrics(SM_CXSCREEN), GetSystemMetrics(SM_CYSCREEN),
                           NULL, NULL, inst, NULL);
    g_kbd = SetWindowsHookExW(WH_KEYBOARD_LL, kbd_hook, inst, 0);
    SetForegroundWindow(g_main); SetFocus(g_main);
    logf_("READY kbdhook=%d", g_kbd != NULL);
    MSG msg;
    while (GetMessageW(&msg, NULL, 0, 0) > 0) { TranslateMessage(&msg); DispatchMessageW(&msg); }
    if (g_kbd) UnhookWindowsHookEx(g_kbd);
    fclose(g_log);
    return 0;
}
