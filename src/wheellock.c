/*
 * WheelLock - lock the mouse wheel to one direction with a double right-click.
 *
 * For mice whose scroll wheel "flickers" (sends random up events while you
 * scroll down, or the other way round).
 *
 *   Start WheelLock      -> nothing changes yet, mouse works normally
 *   Double right-click   -> wheel scrolls DOWN only
 *   Double right-click   -> wheel scrolls UP only   (and so on, toggling)
 *   Tray icon menu       -> Normal / Down only / Up only / Exit
 *   Run it again         -> asks if you want to stop it ("--quit" stops silently)
 *
 * Only the mouse wheel is filtered. Clicks, movement, side buttons and the
 * keyboard are never touched (except the 2nd click of a double right-click,
 * which is consumed so apps don't get a second right-click).
 *
 * Threads:
 *   hook thread - owns the low-level mouse hook and the decision state. It does
 *                 nothing else, so Windows never finds it slow (a slow hook is
 *                 silently removed). It also re-installs the hook every 30 s and
 *                 after resume from sleep, in case Windows dropped it anyway.
 *   main thread - tray icon, on-screen label, closing a leftover context menu.
 *
 * Build: see build.sh (MinGW-w64).
 */
#ifndef UNICODE
#define UNICODE
#endif
#ifndef _UNICODE
#define _UNICODE
#endif
#define WIN32_LEAN_AND_MEAN
#ifndef _WIN32_WINNT
#define _WIN32_WINNT 0x0601
#endif
#include <windows.h>
#include <shellapi.h>
#include "wheel_logic.h"

#define APP_NAME    L"WheelLock"
#define WND_CLASS   L"WheelLock_MainWindow_v1"
#define OSD_CLASS   L"WheelLock_OSD_v1"
#define MUTEX_NAME  L"Local\\WheelLock_SingleInstance_v1"

#define WM_TRAY         (WM_APP + 1)   /* tray icon -> main window            */
#define WM_WL_TOGGLED   (WM_APP + 2)   /* hook thread -> main, wParam = mode  */
#define WM_WL_SETMODE   (WM_APP + 3)   /* main -> hook thread, wParam = mode  */
#define WM_WL_REHOOK    (WM_APP + 4)   /* main -> hook thread                 */
#define WM_WL_MODESET   (WM_APP + 5)   /* hook thread -> main: menu change applied */
#define ID_TRAY         1
#define IDM_NORMAL      101
#define IDM_DOWN        102
#define IDM_UP          103
#define IDM_EXIT        104
#define TIMER_OSD_HIDE  1
#define TIMER_MENU_FIX  2
#define IDI_APPICON     1

#define REHOOK_MS       30000   /* re-install hook this often                  */
#define MENU_POLL_MS    50      /* look for a leftover menu this often...      */
#define MENU_POLL_MAX   12      /* ...for about 600 ms after a toggle          */

static HINSTANCE g_inst;
static HWND      g_hwnd;
static HWND      g_osd;
static HICON     g_icons[3];
static HFONT     g_font;
static UINT      g_msg_taskbar_created;
static wchar_t   g_osd_text[160];
static COLORREF  g_osd_bg = RGB(51, 65, 85);
static HANDLE    g_log = INVALID_HANDLE_VALUE;   /* only if WHEELLOCK_LOG is set */

/* hook thread only */
static HHOOK     g_hook;
static wl_state  g_state;
/* shared */
static DWORD          g_hook_tid;
static HANDLE         g_hook_thread;
static volatile LONG  g_press_seq;   /* +1 for every button press we let through */
/* main thread only */
static wl_mode   g_mode = WL_NORMAL; /* copy of the mode, for display */
static HANDLE    g_mutex;            /* single-instance lock */
static int       g_menu_polls;
static LONG      g_menu_seq;
static DWORD     g_cancel_tick;

/* Optional diagnostics: set environment variable WHEELLOCK_LOG=C:\path\file.txt */
static void dbg(const char *text)
{
    if (g_log == INVALID_HANDLE_VALUE) return;
    char line[256];
    int n = wsprintfA(line, "%lu %s\r\n", (unsigned long)GetTickCount(), text);
    DWORD wr;
    WriteFile(g_log, line, (DWORD)n, &wr, NULL);
}

static const wchar_t *mode_label(wl_mode m)
{
    switch (m) {
    case WL_DOWN_ONLY: return L"\x25BC  Scroll: DOWN only";
    case WL_UP_ONLY:   return L"\x25B2  Scroll: UP only";
    default:           return L"\x2195  Scroll: normal (both ways)";
    }
}

static COLORREF mode_color(wl_mode m)
{
    switch (m) {
    case WL_DOWN_ONLY: return RGB(21, 128, 61);   /* green */
    case WL_UP_ONLY:   return RGB(29, 78, 216);   /* blue  */
    default:           return RGB(51, 65, 85);    /* slate */
    }
}

/* ------------------------------------------------------- hook (own thread) */

static LRESULT CALLBACK mouse_hook(int code, WPARAM wp, LPARAM lp)
{
    if (code == HC_ACTION) {
        const MSLLHOOKSTRUCT *m = (const MSLLHOOKSTRUCT *)lp;
        uint32_t t = m->time ? (uint32_t)m->time : (uint32_t)GetTickCount();
        switch (wp) {
        case WM_RBUTTONDOWN:
            if (wl_on_rdown(&g_state, t, m->pt.x, m->pt.y) == WL_BLOCK_TOGGLED) {
                /* lParam = click count *before* this toggle, so the main thread
                 * can tell if the user clicks again afterwards */
                PostMessageW(g_hwnd, WM_WL_TOGGLED, (WPARAM)g_state.mode, (LPARAM)g_press_seq);
                return 1;                       /* swallow 2nd press */
            }
            InterlockedIncrement(&g_press_seq);
            break;
        case WM_RBUTTONUP:
            if (wl_on_rup(&g_state) == WL_BLOCK)
                return 1;                       /* swallow its release */
            break;
        case WM_LBUTTONDOWN:
        case WM_MBUTTONDOWN:
        case WM_XBUTTONDOWN:
            wl_on_other_button(&g_state);       /* R, L, R is not a double */
            InterlockedIncrement(&g_press_seq);
            break;
        case WM_MOUSEWHEEL:
            if (wl_on_wheel(&g_state, (short)HIWORD(m->mouseData)) == WL_BLOCK)
                return 1;                       /* drop wrong-way scroll */
            break;
        default:
            break;
        }
    }
    return CallNextHookEx(NULL, code, wp, lp);
}

/* Runs on the hook thread between messages, so no hook call can interleave. */
static void rehook(void)
{
    if (g_hook) UnhookWindowsHookEx(g_hook);
    g_hook = SetWindowsHookExW(WH_MOUSE_LL, mouse_hook, g_inst, 0);
    if (!g_hook) dbg("rehook FAILED (will retry)");
}

typedef struct { HANDLE ready; BOOL ok; } hook_start;

static DWORD WINAPI hook_thread_proc(LPVOID arg)
{
    hook_start *hs = (hook_start *)arg;
    MSG msg;
    PeekMessageW(&msg, NULL, WM_USER, WM_USER, PM_NOREMOVE);   /* create queue */
    SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_TIME_CRITICAL);
    g_hook = SetWindowsHookExW(WH_MOUSE_LL, mouse_hook, g_inst, 0);
    BOOL ok = (g_hook != NULL);
    hs->ok = ok;
    SetEvent(hs->ready);                  /* hs must not be touched after this */
    if (!ok) return 1;

    UINT_PTR tmr = SetTimer(NULL, 0, REHOOK_MS, NULL);
    while (GetMessageW(&msg, NULL, 0, 0) > 0) {
        switch (msg.message) {
        case WM_TIMER:
        case WM_WL_REHOOK:
            rehook();
            break;
        case WM_WL_SETMODE:
            wl_set_mode(&g_state, (wl_mode)msg.wParam);
            PostMessageW(g_hwnd, WM_WL_MODESET, msg.wParam, 0);   /* confirm */
            break;
        default:
            break;
        }
    }
    if (tmr) KillTimer(NULL, tmr);
    if (g_hook) { UnhookWindowsHookEx(g_hook); g_hook = NULL; }
    return 0;
}

/* ----------------------------------------------------------- tray icons */

static void draw_glyph(HDC dc, wl_mode mode, int sz)
{
#define P(X, Y) { MulDiv((X), sz, 16), MulDiv((Y), sz, 16) }
    if (mode == WL_DOWN_ONLY) {
        POINT pts[7] = { P(6,3), P(10,3), P(10,8), P(13,8), P(8,13), P(3,8), P(6,8) };
        Polygon(dc, pts, 7);
    } else if (mode == WL_UP_ONLY) {
        POINT pts[7] = { P(6,13), P(10,13), P(10,8), P(13,8), P(8,3), P(3,8), P(6,8) };
        Polygon(dc, pts, 7);
    } else {
        POINT up[3] = { P(4,7), P(12,7), P(8,3) };
        POINT dn[3] = { P(4,9), P(12,9), P(8,13) };
        Polygon(dc, up, 3);
        Polygon(dc, dn, 3);
    }
#undef P
}

static HICON make_icon(wl_mode mode)
{
    int sz = GetSystemMetrics(SM_CXSMICON);
    if (sz < 16) sz = 16;
    HDC screen = GetDC(NULL);
    HDC dc = CreateCompatibleDC(screen);
    HBITMAP color = CreateCompatibleBitmap(screen, sz, sz);
    HBITMAP mask  = CreateBitmap(sz, sz, 1, 1, NULL);
    RECT r = { 0, 0, sz, sz };

    COLORREF bg = mode_color(mode);
    HBRUSH bgb = CreateSolidBrush(bg);
    HPEN   bgp = CreatePen(PS_SOLID, 1, bg);

    /* colour image: black outside the circle (XOR -> transparent) */
    HGDIOBJ ob = SelectObject(dc, color);
    FillRect(dc, &r, (HBRUSH)GetStockObject(BLACK_BRUSH));
    HGDIOBJ obr = SelectObject(dc, bgb);
    HGDIOBJ op  = SelectObject(dc, bgp);
    Ellipse(dc, 0, 0, sz, sz);
    SelectObject(dc, GetStockObject(WHITE_BRUSH));
    SelectObject(dc, GetStockObject(WHITE_PEN));
    draw_glyph(dc, mode, sz);

    /* AND mask: white = transparent, black = opaque */
    SelectObject(dc, mask);
    FillRect(dc, &r, (HBRUSH)GetStockObject(WHITE_BRUSH));
    SelectObject(dc, GetStockObject(BLACK_BRUSH));
    SelectObject(dc, GetStockObject(BLACK_PEN));
    Ellipse(dc, 0, 0, sz, sz);

    SelectObject(dc, obr);
    SelectObject(dc, op);
    SelectObject(dc, ob);

    ICONINFO ii;
    ZeroMemory(&ii, sizeof(ii));
    ii.fIcon = TRUE;
    ii.hbmMask = mask;
    ii.hbmColor = color;
    HICON icon = CreateIconIndirect(&ii);

    DeleteObject(bgb);
    DeleteObject(bgp);
    DeleteObject(color);
    DeleteObject(mask);
    DeleteDC(dc);
    ReleaseDC(NULL, screen);
    return icon;
}

static void tray_set(DWORD op)
{
    NOTIFYICONDATAW nid;
    ZeroMemory(&nid, sizeof(nid));
    nid.cbSize = sizeof(nid);
    nid.hWnd = g_hwnd;
    nid.uID = ID_TRAY;
    nid.uFlags = NIF_ICON | NIF_TIP | NIF_MESSAGE;
    nid.uCallbackMessage = WM_TRAY;
    nid.hIcon = g_icons[g_mode];
    lstrcpynW(nid.szTip, L"WheelLock - ", ARRAYSIZE(nid.szTip));
    lstrcatW(nid.szTip, g_mode == WL_DOWN_ONLY ? L"DOWN only" :
                        g_mode == WL_UP_ONLY   ? L"UP only"   :
                                                 L"normal");
    lstrcatW(nid.szTip, L"\nDouble right-click to switch");
    if (!Shell_NotifyIconW(op, &nid) && op == NIM_MODIFY)
        Shell_NotifyIconW(NIM_ADD, &nid);
}

static void tray_remove(void)
{
    NOTIFYICONDATAW nid;
    ZeroMemory(&nid, sizeof(nid));
    nid.cbSize = sizeof(nid);
    nid.hWnd = g_hwnd;
    nid.uID = ID_TRAY;
    Shell_NotifyIconW(NIM_DELETE, &nid);
}

/* --------------------------------------------------- on-screen indicator */

static void osd_show(const wchar_t *text, COLORREF bg, UINT ms)
{
    if (!g_osd) return;
    lstrcpynW(g_osd_text, text, ARRAYSIZE(g_osd_text));
    g_osd_bg = bg;

    HDC dc = GetDC(g_osd);
    HGDIOBJ of = SelectObject(dc, g_font);
    RECT tr = { 0, 0, 0, 0 };
    DrawTextW(dc, g_osd_text, -1, &tr, DT_CALCRECT | DT_SINGLELINE | DT_NOPREFIX);
    SelectObject(dc, of);
    ReleaseDC(g_osd, dc);

    int padx = (tr.bottom - tr.top);            /* scales with DPI */
    int pady = (tr.bottom - tr.top) / 2;
    int w = (tr.right - tr.left) + 2 * padx;
    int h = (tr.bottom - tr.top) + 2 * pady;

    POINT pt;
    GetCursorPos(&pt);
    int x = pt.x + 18, y = pt.y + 22;
    MONITORINFO mi;
    mi.cbSize = sizeof(mi);
    if (GetMonitorInfoW(MonitorFromPoint(pt, MONITOR_DEFAULTTONEAREST), &mi)) {
        if (x + w > mi.rcWork.right)  x = pt.x - w - 8;
        if (y + h > mi.rcWork.bottom) y = pt.y - h - 8;
        if (x < mi.rcWork.left) x = mi.rcWork.left;
        if (y < mi.rcWork.top)  y = mi.rcWork.top;
    }

    SetWindowRgn(g_osd, CreateRoundRectRgn(0, 0, w + 1, h + 1, h / 2, h / 2), FALSE);
    SetWindowPos(g_osd, HWND_TOPMOST, x, y, w, h,
                 SWP_NOACTIVATE | SWP_SHOWWINDOW);
    InvalidateRect(g_osd, NULL, TRUE);
    UpdateWindow(g_osd);
    SetTimer(g_hwnd, TIMER_OSD_HIDE, ms, NULL);
}

static LRESULT CALLBACK osd_proc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp)
{
    switch (msg) {
    case WM_NCHITTEST:    return HTTRANSPARENT;
    case WM_MOUSEACTIVATE:return MA_NOACTIVATE;
    case WM_ERASEBKGND:   return 1;
    case WM_PAINT: {
        PAINTSTRUCT ps;
        HDC dc = BeginPaint(hwnd, &ps);
        RECT r;
        GetClientRect(hwnd, &r);
        HBRUSH b = CreateSolidBrush(g_osd_bg);
        FillRect(dc, &r, b);
        DeleteObject(b);
        SetBkMode(dc, TRANSPARENT);
        SetTextColor(dc, RGB(255, 255, 255));
        HGDIOBJ of = SelectObject(dc, g_font);
        DrawTextW(dc, g_osd_text, -1, &r, DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);
        SelectObject(dc, of);
        EndPaint(hwnd, &ps);
        return 0;
    }
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}

/* ------------------------------------------- leftover context-menu fixer */

static BOOL modifier_held(void)
{
    static const int keys[] = { VK_SHIFT, VK_CONTROL, VK_MENU, VK_LWIN, VK_RWIN };
    for (unsigned i = 0; i < ARRAYSIZE(keys); i++)
        if (GetAsyncKeyState(keys[i]) & 0x8000) return TRUE;
    return FALSE;
}

static void send_escape_if_safe(void)
{
    if (modifier_held()) {               /* Ctrl+Esc = Start menu, Alt+Esc ... */
        dbg("menu-fix: modifier held, no Esc");
        return;
    }
    INPUT in[2];
    ZeroMemory(in, sizeof(in));
    in[0].type = INPUT_KEYBOARD;
    in[0].ki.wVk = VK_ESCAPE;
    in[1] = in[0];
    in[1].ki.dwFlags = KEYEVENTF_KEYUP;
    SendInput(2, in, sizeof(INPUT));
    dbg("menu-fix: Esc sent");
}

/* After a double right-click the 1st click may have opened a context menu.
 * For ~600 ms we look for a real menu on the foreground window and close it:
 * first politely with WM_CANCELMODE (no keystroke), then Esc only if needed.
 * We stop at once if the user presses any mouse button again.
 * Returns TRUE to keep polling. */
static BOOL menu_fix_step(void)
{
    char buf[160];
    if (g_press_seq != g_menu_seq) { dbg("menu-fix: new click, stop"); return FALSE; }
    if (++g_menu_polls > MENU_POLL_MAX) return FALSE;

    HWND fg = GetForegroundWindow();
    if (!fg) return TRUE;
    GUITHREADINFO gti;
    ZeroMemory(&gti, sizeof(gti));
    gti.cbSize = sizeof(gti);
    BOOL in_menu = GetGUIThreadInfo(GetWindowThreadProcessId(fg, NULL), &gti) &&
                   (gti.flags & (GUI_POPUPMENUMODE | GUI_INMENUMODE));

    if (in_menu) {
        if (!g_cancel_tick) {
            HWND owner = gti.hwndMenuOwner ? gti.hwndMenuOwner : fg;
            PostMessageW(owner, WM_CANCELMODE, 0, 0);
            g_cancel_tick = GetTickCount();
            if (!g_cancel_tick) g_cancel_tick = 1;
            wsprintfA(buf, "menu-fix: menu open (flags=0x%lx), WM_CANCELMODE posted",
                      (unsigned long)gti.flags);
            dbg(buf);
            return TRUE;
        }
        /* Cancel already queued. Never follow up with Esc here: if the app is
         * just busy, it would handle the cancel first and then get a stray Esc. */
        return TRUE;
    }
    if (g_cancel_tick) { dbg("menu-fix: menu closed"); return FALSE; }

    /* Windows 11 Explorer uses a XAML popup (foreground) instead of a classic
     * menu; Esc goes to that popup itself. */
    wchar_t cls[64];
    if (GetClassNameW(fg, cls, ARRAYSIZE(cls)) &&
        lstrcmpW(cls, L"Xaml_WindowedPopupClass") == 0) {
        send_escape_if_safe();
        return FALSE;
    }
    return TRUE;
}

/* ------------------------------------------------------------ main window */

/* Tray menu choice: the hook thread applies it and confirms with
 * WM_WL_MODESET, so what we display is always what is really filtering. */
static void apply_mode(wl_mode m)
{
    PostThreadMessageW(g_hook_tid, WM_WL_SETMODE, (WPARAM)m, 0);
}

static void show_tray_menu(HWND hwnd)
{
    POINT pt;
    GetCursorPos(&pt);
    HMENU m = CreatePopupMenu();
    if (!m) return;
    wl_mode cur = g_mode;
    AppendMenuW(m, MF_STRING | MF_GRAYED, 0, mode_label(cur));
    AppendMenuW(m, MF_SEPARATOR, 0, NULL);
    AppendMenuW(m, MF_STRING | (cur == WL_NORMAL    ? MF_CHECKED : 0), IDM_NORMAL, L"Normal scrolling (both ways)");
    AppendMenuW(m, MF_STRING | (cur == WL_DOWN_ONLY ? MF_CHECKED : 0), IDM_DOWN,   L"Down only");
    AppendMenuW(m, MF_STRING | (cur == WL_UP_ONLY   ? MF_CHECKED : 0), IDM_UP,     L"Up only");
    AppendMenuW(m, MF_SEPARATOR, 0, NULL);
    AppendMenuW(m, MF_STRING, IDM_EXIT, L"Exit WheelLock");
    SetForegroundWindow(hwnd);
    TrackPopupMenu(m, TPM_RIGHTBUTTON | TPM_BOTTOMALIGN | TPM_RIGHTALIGN, pt.x, pt.y, 0, hwnd, NULL);
    PostMessageW(hwnd, WM_NULL, 0, 0);
    DestroyMenu(m);
}

static LRESULT CALLBACK main_proc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp)
{
    if (msg == g_msg_taskbar_created && msg != 0) {   /* Explorer restarted */
        tray_set(NIM_ADD);
        return 0;
    }
    switch (msg) {
    case WM_WL_TOGGLED:
        g_menu_seq = (LONG)lp;           /* snapshot first, from the hook itself */
        g_menu_polls = 0;
        g_cancel_tick = 0;
        g_mode = (wl_mode)wp;
        dbg(g_mode == WL_DOWN_ONLY ? "toggle: DOWN only" : "toggle: UP only");
        tray_set(NIM_MODIFY);
        osd_show(mode_label(g_mode), mode_color(g_mode), 1300);
        SetTimer(hwnd, TIMER_MENU_FIX, MENU_POLL_MS, NULL);
        return 0;
    case WM_WL_MODESET:                  /* tray-menu choice, now in effect */
        g_mode = (wl_mode)wp;
        tray_set(NIM_MODIFY);
        osd_show(mode_label(g_mode), mode_color(g_mode), 1300);
        return 0;
    case WM_TIMER:
        if (wp == TIMER_OSD_HIDE) {
            KillTimer(hwnd, wp);
            ShowWindow(g_osd, SW_HIDE);
        } else if (wp == TIMER_MENU_FIX) {
            if (!menu_fix_step()) KillTimer(hwnd, wp);
        }
        return 0;
    case WM_POWERBROADCAST:
        if (wp == PBT_APMRESUMEAUTOMATIC || wp == PBT_APMRESUMESUSPEND)
            PostThreadMessageW(g_hook_tid, WM_WL_REHOOK, 0, 0);
        return TRUE;
    case WM_TRAY:
        if (LOWORD(lp) == WM_RBUTTONUP || LOWORD(lp) == WM_CONTEXTMENU)
            show_tray_menu(hwnd);
        else if (LOWORD(lp) == WM_LBUTTONUP)
            osd_show(mode_label(g_mode), mode_color(g_mode), 1300);
        return 0;
    case WM_COMMAND:
        switch (LOWORD(wp)) {
        case IDM_NORMAL: apply_mode(WL_NORMAL);          break;
        case IDM_DOWN:   apply_mode(WL_DOWN_ONLY);       break;
        case IDM_UP:     apply_mode(WL_UP_ONLY);         break;
        case IDM_EXIT:   DestroyWindow(hwnd);            break;
        }
        return 0;
    case WM_DESTROY:
        /* release the single-instance lock first, so a relaunch right after
         * Exit starts normally instead of finding this dying copy */
        if (g_mutex) { CloseHandle(g_mutex); g_mutex = NULL; }
        if (g_hook_thread) {
            PostThreadMessageW(g_hook_tid, WM_QUIT, 0, 0);
            WaitForSingleObject(g_hook_thread, 2000);
            CloseHandle(g_hook_thread);
            g_hook_thread = NULL;
        }
        tray_remove();
        PostQuitMessage(0);
        return 0;
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}

/* ------------------------------------------------------------------ main */

static BOOL has_arg(const wchar_t *want)
{
    int argc = 0;
    BOOL found = FALSE;
    LPWSTR *argv = CommandLineToArgvW(GetCommandLineW(), &argc);
    if (!argv) return FALSE;
    for (int i = 1; i < argc; i++) {
        const wchar_t *a = argv[i];
        while (*a == L'-' || *a == L'/') a++;
        if (lstrcmpiW(a, want) == 0) found = TRUE;
    }
    LocalFree(argv);
    return found;
}

static void stop_running_instance(HWND other)
{
    DWORD pid = 0;
    GetWindowThreadProcessId(other, &pid);
    HANDLE proc = pid ? OpenProcess(SYNCHRONIZE, FALSE, pid) : NULL;
    PostMessageW(other, WM_CLOSE, 0, 0);
    if (proc) {
        WaitForSingleObject(proc, 5000);
        CloseHandle(proc);
    }
}

int WINAPI wWinMain(HINSTANCE inst, HINSTANCE prev, PWSTR cmd, int show)
{
    (void)prev; (void)cmd; (void)show;
    g_inst = inst;
    BOOL quit = has_arg(L"quit") || has_arg(L"stop");

    /* Single instance. If another copy is starting up or just exiting, wait a
     * moment (up to 3 s) until it either shows its window or is gone. */
    HANDLE mutex = NULL;
    BOOL primary = FALSE;
    for (int i = 0; i < 30 && !primary; i++) {
        mutex = CreateMutexW(NULL, FALSE, MUTEX_NAME);
        if (!mutex || GetLastError() != ERROR_ALREADY_EXISTS) { primary = TRUE; break; }
        CloseHandle(mutex);
        mutex = NULL;
        HWND other = FindWindowW(WND_CLASS, NULL);
        if (other) {
            if (quit) {
                stop_running_instance(other);
            } else if (MessageBoxW(NULL,
                       L"WheelLock is already running (see the tray icon).\n\nStop it now?",
                       APP_NAME, MB_YESNO | MB_ICONQUESTION | MB_TOPMOST | MB_SETFOREGROUND) == IDYES) {
                other = FindWindowW(WND_CLASS, NULL);
                if (other) stop_running_instance(other);
            }
            return 0;
        }
        Sleep(100);
    }
    if (!primary || quit) {          /* nothing to stop / couldn't get the lock */
        if (mutex) CloseHandle(mutex);
        return 0;
    }
    g_mutex = mutex;

    SetProcessDPIAware();

    wchar_t logpath[MAX_PATH];
    DWORD loglen = GetEnvironmentVariableW(L"WHEELLOCK_LOG", logpath, MAX_PATH);
    if (loglen > 0 && loglen < MAX_PATH) {
        g_log = CreateFileW(logpath, FILE_APPEND_DATA, FILE_SHARE_READ | FILE_SHARE_WRITE,
                            NULL, OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
        dbg("start");
    }

    UINT dbl = GetDoubleClickTime();
    int cx = GetSystemMetrics(SM_CXDOUBLECLK);
    int cy = GetSystemMetrics(SM_CYDOUBLECLK);
    if (cx < 8) cx = 8;             /* a little forgiving for shaky hands */
    if (cy < 8) cy = 8;
    wl_init(&g_state, dbl ? dbl : 500, cx, cy);

    HDC sdc = GetDC(NULL);
    int dpi = GetDeviceCaps(sdc, LOGPIXELSY);
    ReleaseDC(NULL, sdc);
    g_font = CreateFontW(-MulDiv(11, dpi, 72), 0, 0, 0, FW_SEMIBOLD, FALSE, FALSE, FALSE,
                         DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
                         CLEARTYPE_QUALITY, DEFAULT_PITCH | FF_SWISS, L"Segoe UI");

    for (int i = 0; i < 3; i++) g_icons[i] = make_icon((wl_mode)i);

    WNDCLASSEXW wc;
    ZeroMemory(&wc, sizeof(wc));
    wc.cbSize = sizeof(wc);
    wc.lpfnWndProc = main_proc;
    wc.hInstance = inst;
    wc.lpszClassName = WND_CLASS;
    wc.hIcon = LoadIconW(inst, MAKEINTRESOURCEW(IDI_APPICON));
    RegisterClassExW(&wc);

    WNDCLASSEXW oc;
    ZeroMemory(&oc, sizeof(oc));
    oc.cbSize = sizeof(oc);
    oc.lpfnWndProc = osd_proc;
    oc.hInstance = inst;
    oc.lpszClassName = OSD_CLASS;
    oc.hCursor = LoadCursorW(NULL, MAKEINTRESOURCEW(32512));
    RegisterClassExW(&oc);

    g_msg_taskbar_created = RegisterWindowMessageW(L"TaskbarCreated");

    /* hidden top-level window (never shown): receives tray + timer messages */
    g_hwnd = CreateWindowExW(WS_EX_TOOLWINDOW, WND_CLASS, APP_NAME, WS_POPUP,
                             0, 0, 0, 0, NULL, NULL, inst, NULL);
    g_osd = CreateWindowExW(WS_EX_TOPMOST | WS_EX_TOOLWINDOW | WS_EX_LAYERED |
                            WS_EX_TRANSPARENT | WS_EX_NOACTIVATE,
                            OSD_CLASS, L"", WS_POPUP, 0, 0, 10, 10, NULL, NULL, inst, NULL);
    if (!g_hwnd) {
        MessageBoxW(NULL, L"Could not create the WheelLock window.", APP_NAME, MB_ICONERROR);
        return 1;
    }
    if (g_osd) SetLayeredWindowAttributes(g_osd, 0, 235, LWA_ALPHA);
    /* let Explorer's "TaskbarCreated" through even if we run as administrator */
    if (g_msg_taskbar_created)
        ChangeWindowMessageFilterEx(g_hwnd, g_msg_taskbar_created, MSGFLT_ALLOW, NULL);

    hook_start hs;
    hs.ok = FALSE;
    hs.ready = CreateEventW(NULL, TRUE, FALSE, NULL);
    g_hook_thread = hs.ready ? CreateThread(NULL, 0, hook_thread_proc, &hs, 0, &g_hook_tid) : NULL;
    if (g_hook_thread) {             /* hs lives on this stack: wait until the */
        HANDLE w[2] = { hs.ready, g_hook_thread };   /* thread is done with it  */
        WaitForMultipleObjects(2, w, FALSE, INFINITE);
    }
    if (hs.ready) CloseHandle(hs.ready);
    if (!g_hook_thread || !hs.ok) {
        MessageBoxW(NULL, L"Could not start the mouse hook. WheelLock will close.",
                    APP_NAME, MB_ICONERROR);
        DestroyWindow(g_hwnd);
        return 1;
    }

    tray_set(NIM_ADD);
    osd_show(L"WheelLock is ON \x2014 double right-click to lock scrolling",
             mode_color(WL_NORMAL), 2500);

    MSG msg;
    while (GetMessageW(&msg, NULL, 0, 0) > 0) {
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }

    for (int i = 0; i < 3; i++) if (g_icons[i]) DestroyIcon(g_icons[i]);
    if (g_font) DeleteObject(g_font);
    if (g_mutex) CloseHandle(g_mutex);
    return 0;
}
