/*
 * WheelLock - fix a flickering mouse wheel on Windows.
 *
 *   Start WheelLock        -> nothing changes yet, mouse works normally
 *   Double LEFT-click      -> wheel scrolls DOWN only   (left double-clicks
 *   Double LEFT-click      -> wheel scrolls UP only      still work as usual)
 *   While locked, every scroll step has the same size and extra wheel input
 *   inside the "delay" is ignored, so the page never jumps too far or too little.
 *   Tray icon              -> Settings / Normal / Down only / Up only / Exit
 *   Run it again           -> opens Settings ("--quit" stops it silently)
 *
 * Settings (HKCU\Software\WheelLock): trigger button, fixed step on/off,
 * step size in wheel notches ("Standard" = about 4/5 of the screen), delay.
 *
 * Threads:
 *   hook thread - owns the low-level mouse hook and the decision state. It does
 *                 nothing else, so Windows never finds it slow (a slow hook is
 *                 silently removed). It also re-installs the hook every 30 s and
 *                 after resume from sleep, in case Windows dropped it anyway.
 *   step thread - sends the fixed-size scroll steps (SendInput). Separate so a
 *                 busy UI (e.g. Explorer hung, which blocks the tray icon
 *                 update) can never delay or bunch up scrolling.
 *   main thread - tray icon, settings window, on-screen label, closing a
 *                 leftover context menu.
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
#include <commctrl.h>
#include "wheel_logic.h"

#define APP_NAME    L"WheelLock"
#define APP_VERSION L"1.1.0"
#define WND_CLASS   L"WheelLock_MainWindow_v1"
#define OSD_CLASS   L"WheelLock_OSD_v1"
#define SET_CLASS   L"WheelLock_Settings_v1"
#define MUTEX_NAME  L"Local\\WheelLock_SingleInstance_v1"
#define REG_KEY     L"Software\\WheelLock"

#define WM_TRAY         (WM_APP + 1)   /* tray icon -> main window                     */
#define WM_WL_TOGGLED   (WM_APP + 2)   /* hook -> main: wp = mode | 0x100 if swallowed  */
#define WM_WL_SETMODE   (WM_APP + 3)   /* main -> hook: wp = mode                       */
#define WM_WL_REHOOK    (WM_APP + 4)   /* main -> hook                                  */
#define WM_WL_MODESET   (WM_APP + 5)   /* hook -> main: tray/settings choice applied    */
#define WM_WL_CONFIG    (WM_APP + 6)   /* main -> hook: wp = right|fixed<<1, lp = delay */
#define WM_WL_STEP      (WM_APP + 7)   /* hook -> step thread: wp = 1 up, lp = tick     */
#define WM_WL_SHOWSET   (WM_APP + 8)   /* 2nd launch -> main: open settings             */
#define ID_TRAY         1
#define IDM_NORMAL      101
#define IDM_DOWN        102
#define IDM_UP          103
#define IDM_EXIT        104
#define IDM_SETTINGS    105
#define TIMER_OSD_HIDE  1
#define TIMER_MENU_FIX  2
#define IDI_APPICON     1

#define IDC_TRIG_LEFT   201
#define IDC_TRIG_RIGHT  202
#define IDC_FIXED       203
#define IDC_AMOUNT      204
#define IDC_AMOUNT_VAL  205
#define IDC_AMOUNT_HINT 206
#define IDC_STANDARD    207
#define IDC_DELAY       208
#define IDC_DELAY_VAL   209
#define IDC_MODE_N      210
#define IDC_MODE_D      211
#define IDC_MODE_U      212
#define IDC_EXITAPP     213

#define REHOOK_MS       30000   /* re-install hook this often                    */
#define MENU_POLL_MS    50      /* look for a leftover menu this often...        */
#define MENU_POLL_MAX   12      /* ...for about 600 ms after a toggle            */
#define TOGGLE_COOLDOWN 1000    /* ms after a switch during which none can follow */
#define NOTCH_MIN       1
#define NOTCH_MAX       40
#define DELAY_STEP      25      /* delay slider: 0..1500 ms in 25 ms steps       */
#define DELAY_MAX       1500
#define INJECT_TAG      ((ULONG_PTR)0x574C4B31)   /* "WLK1": marks our own steps */
#define STEP_MAX_AGE    500     /* a step that couldn't be sent within this is dropped */

typedef struct {
    DWORD trigger_right;   /* 0 = double LEFT-click switches, 1 = double RIGHT-click */
    DWORD fixed;           /* 1 = every step has the same size                       */
    DWORD notches;         /* step size in wheel notches                             */
    DWORD delay_ms;        /* min time between steps                                 */
} wl_config;

static HINSTANCE g_inst;
static HWND      g_hwnd;
static HWND      g_osd;
static HWND      g_set;               /* settings window, NULL when closed */
static HICON     g_icons[3];
static HFONT     g_font;              /* on-screen label */
static HFONT     g_ui_font;           /* settings window */
static int       g_dpi = 96;
static UINT      g_msg_taskbar_created;
static wchar_t   g_osd_text[160];
static COLORREF  g_osd_bg = RGB(51, 65, 85);
static HANDLE    g_log = INVALID_HANDLE_VALUE;   /* only if WHEELLOCK_LOG is set */
static wl_config g_cfg;

/* hook thread only */
static HHOOK     g_hook;
static wl_state  g_state;
static int       g_hook_trigger_right;
/* shared */
static DWORD          g_hook_tid;
static HANDLE         g_hook_thread;
static DWORD          g_step_tid;
static HANDLE         g_step_thread;
static volatile LONG  g_notches = 6; /* step size, written by main, read by step thread */
static volatile LONG  g_press_seq;   /* +1 for every button press we let through */
/* main thread only */
static wl_mode   g_mode = WL_NORMAL; /* copy of the mode, for display */
static HANDLE    g_mutex;
static int       g_menu_polls;
static LONG      g_menu_seq;
static DWORD     g_cancel_tick;

#define S(v) MulDiv((v), g_dpi, 96)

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

/* ------------------------------------------------------------- settings */

/* Chrome/Edge scroll 100 px (CSS) per notch at the default 3 lines/notch. */
static UINT wheel_lines(void)
{
    UINT lines = 3;
    if (!SystemParametersInfoW(SPI_GETWHEELSCROLLLINES, 0, &lines, 0) || lines == 0) lines = 3;
    return lines;
}

static int screen_css_height(void)
{
    int h = GetSystemMetrics(SM_CYSCREEN);
    return MulDiv(h, 96, g_dpi > 0 ? g_dpi : 96);
}

/* notches needed for about 4/5 of the screen height in a browser */
static int standard_notches(void)
{
    UINT lines = wheel_lines();
    if (lines == WHEEL_PAGESCROLL) return 1;                /* 1 notch = 1 page */
    int px_per_notch = (int)(100 * lines / 3);              /* CSS px           */
    if (px_per_notch < 1) px_per_notch = 1;
    int n = (screen_css_height() * 4 / 5 + px_per_notch / 2) / px_per_notch;
    if (n < NOTCH_MIN) n = NOTCH_MIN;
    if (n > NOTCH_MAX) n = NOTCH_MAX;
    return n;
}

static int screen_percent(int notches)
{
    UINT lines = wheel_lines();
    if (lines == WHEEL_PAGESCROLL) return notches * 100;
    int px = notches * (int)(100 * lines / 3);
    int h = screen_css_height();
    return h > 0 ? (px * 100 + h / 2) / h : 0;
}

static void config_defaults(wl_config *c)
{
    c->trigger_right = 0;          /* user asked for double LEFT-click */
    c->fixed = 1;
    c->notches = (DWORD)standard_notches();
    c->delay_ms = 250;
}

static DWORD reg_get(HKEY k, const wchar_t *name, DWORD def)
{
    DWORD v = 0, type = 0, size = sizeof(v);
    if (RegQueryValueExW(k, name, NULL, &type, (BYTE *)&v, &size) == ERROR_SUCCESS &&
        type == REG_DWORD && size == sizeof(v))
        return v;
    return def;
}

/* returns FALSE if nothing was saved yet (first run) */
static BOOL config_load(wl_config *c)
{
    config_defaults(c);
    HKEY k;
    if (RegOpenKeyExW(HKEY_CURRENT_USER, REG_KEY, 0, KEY_READ, &k) != ERROR_SUCCESS)
        return FALSE;
    c->trigger_right = reg_get(k, L"TriggerRight", c->trigger_right) ? 1 : 0;
    c->fixed         = reg_get(k, L"FixedStep", c->fixed) ? 1 : 0;
    c->notches       = reg_get(k, L"StepNotches", c->notches);
    c->delay_ms      = reg_get(k, L"DelayMs", c->delay_ms);
    RegCloseKey(k);
    if (c->notches < NOTCH_MIN) c->notches = NOTCH_MIN;
    if (c->notches > NOTCH_MAX) c->notches = NOTCH_MAX;
    if (c->delay_ms > DELAY_MAX) c->delay_ms = DELAY_MAX;
    c->delay_ms = (c->delay_ms + DELAY_STEP / 2) / DELAY_STEP * DELAY_STEP;
    return TRUE;
}

static void config_save(const wl_config *c)
{
    HKEY k;
    if (RegCreateKeyExW(HKEY_CURRENT_USER, REG_KEY, 0, NULL, 0, KEY_WRITE, NULL, &k, NULL) != ERROR_SUCCESS)
        return;
    RegSetValueExW(k, L"TriggerRight", 0, REG_DWORD, (const BYTE *)&c->trigger_right, sizeof(DWORD));
    RegSetValueExW(k, L"FixedStep",    0, REG_DWORD, (const BYTE *)&c->fixed,         sizeof(DWORD));
    RegSetValueExW(k, L"StepNotches",  0, REG_DWORD, (const BYTE *)&c->notches,       sizeof(DWORD));
    RegSetValueExW(k, L"DelayMs",      0, REG_DWORD, (const BYTE *)&c->delay_ms,      sizeof(DWORD));
    RegCloseKey(k);
}

static void config_push(void)
{
    InterlockedExchange(&g_notches, (LONG)g_cfg.notches);
    PostThreadMessageW(g_hook_tid, WM_WL_CONFIG,
                       (WPARAM)(g_cfg.trigger_right | (g_cfg.fixed << 1)), (LPARAM)g_cfg.delay_ms);
}

/* ------------------------------------------------------- hook (own thread) */

static LRESULT CALLBACK mouse_hook(int code, WPARAM wp, LPARAM lp)
{
    if (code == HC_ACTION) {
        const MSLLHOOKSTRUCT *m = (const MSLLHOOKSTRUCT *)lp;
        uint32_t t = m->time ? (uint32_t)m->time : (uint32_t)GetTickCount();
        switch (wp) {
        case WM_LBUTTONDOWN:
        case WM_RBUTTONDOWN:
            if ((wp == WM_RBUTTONDOWN) == (g_hook_trigger_right != 0)) {
                wl_result r = wl_on_tdown(&g_state, t, m->pt.x, m->pt.y);
                if (r == WL_BLOCK_TOGGLED) {
                    /* lParam = click count before this toggle, so the main
                     * thread can tell if the user clicks again afterwards */
                    PostMessageW(g_hwnd, WM_WL_TOGGLED, (WPARAM)g_state.mode | 0x100, (LPARAM)g_press_seq);
                    return 1;                   /* swallow 2nd right press */
                }
                if (r == WL_PASS_TOGGLED)
                    PostMessageW(g_hwnd, WM_WL_TOGGLED, (WPARAM)g_state.mode, (LPARAM)g_press_seq);
            } else {
                wl_on_other_button(&g_state);   /* R, L, R is not a double */
            }
            InterlockedIncrement(&g_press_seq);
            break;
        case WM_LBUTTONUP:
        case WM_RBUTTONUP:
            if ((wp == WM_RBUTTONUP) == (g_hook_trigger_right != 0) &&
                wl_on_tup(&g_state) == WL_BLOCK)
                return 1;                       /* swallow its release */
            break;
        case WM_MBUTTONDOWN:
        case WM_XBUTTONDOWN:
            wl_on_other_button(&g_state);
            InterlockedIncrement(&g_press_seq);
            break;
        case WM_MOUSEWHEEL: {
            if (m->dwExtraInfo == INJECT_TAG) break;     /* our own fixed step */
            /* Ctrl/Shift/Alt + wheel (zoom, sideways scroll, ...) is left alone */
            if ((GetAsyncKeyState(VK_CONTROL) | GetAsyncKeyState(VK_SHIFT) |
                 GetAsyncKeyState(VK_MENU)) & 0x8000) break;
            int delta = (short)HIWORD(m->mouseData);
            wl_result r = wl_on_wheel_t(&g_state, delta, t);
            if (r == WL_BLOCK) return 1;                 /* wrong way / too soon */
            if (r == WL_BLOCK_STEP) {
                PostThreadMessageW(g_step_tid, WM_WL_STEP, delta > 0 ? 1 : 0, (LPARAM)GetTickCount());
                return 1;                                /* replaced by a fixed step */
            }
            break;
        }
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
        case WM_WL_CONFIG:
            g_hook_trigger_right = (int)(msg.wParam & 1);
            wl_configure(&g_state, g_hook_trigger_right, (int)((msg.wParam >> 1) & 1),
                         (uint32_t)msg.lParam);
            break;
        default:
            break;
        }
    }
    if (tmr) KillTimer(NULL, tmr);
    if (g_hook) { UnhookWindowsHookEx(g_hook); g_hook = NULL; }
    return 0;
}

/* ------------------------------------------------ fixed-size scroll steps */

static void inject_step(int up)
{
    INPUT in[NOTCH_MAX];
    int n = (int)g_notches;
    if (n < NOTCH_MIN) n = NOTCH_MIN;
    if (n > NOTCH_MAX) n = NOTCH_MAX;
    ZeroMemory(in, sizeof(in));
    for (int i = 0; i < n; i++) {
        in[i].type = INPUT_MOUSE;
        in[i].mi.dwFlags = MOUSEEVENTF_WHEEL;
        in[i].mi.mouseData = up ? (DWORD)WHEEL_DELTA : (DWORD)(-WHEEL_DELTA);
        in[i].mi.dwExtraInfo = INJECT_TAG;
    }
    SendInput((UINT)n, in, sizeof(INPUT));
}

static DWORD WINAPI step_thread_proc(LPVOID arg)
{
    MSG msg;
    PeekMessageW(&msg, NULL, WM_USER, WM_USER, PM_NOREMOVE);   /* create queue */
    SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_HIGHEST);
    SetEvent((HANDLE)arg);
    while (GetMessageW(&msg, NULL, 0, 0) > 0) {
        if (msg.message != WM_WL_STEP) continue;
        if (GetTickCount() - (DWORD)msg.lParam > STEP_MAX_AGE) {   /* never a late burst */
            dbg("step dropped: too late");
            continue;
        }
        inject_step((int)msg.wParam);
    }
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
    lstrcatW(nid.szTip, g_cfg.trigger_right ? L"\nDouble right-click to switch"
                                            : L"\nDouble left-click to switch");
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
/* Only used with the RIGHT-click trigger: its 1st click may open a menu. */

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

/* For ~600 ms after a right-click switch, look for a real menu on the
 * foreground window and close it with WM_CANCELMODE (no keystroke). Stops at
 * once if the user presses any mouse button again. Returns TRUE to keep going. */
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

/* ------------------------------------------------------- settings window */

static HWND ctl(HWND parent, const wchar_t *cls, const wchar_t *text, DWORD style,
                int x, int y, int w, int h, int id)
{
    HWND c = CreateWindowExW(0, cls, text, WS_CHILD | WS_VISIBLE | style,
                             S(x), S(y), S(w), S(h), parent, (HMENU)(INT_PTR)id, g_inst, NULL);
    if (c) SendMessageW(c, WM_SETFONT, (WPARAM)g_ui_font, FALSE);
    return c;
}

static void settings_update_labels(void)
{
    if (!g_set) return;
    wchar_t buf[128];
    wsprintfW(buf, L"%u notch%s", (unsigned)g_cfg.notches, g_cfg.notches == 1 ? L"" : L"es");
    SetDlgItemTextW(g_set, IDC_AMOUNT_VAL, buf);
    if (wheel_lines() == WHEEL_PAGESCROLL)
        wsprintfW(buf, L"= %u page(s) per step (Windows is set to scroll a page per notch)",
                  (unsigned)g_cfg.notches);
    else
        wsprintfW(buf, L"\x2248 %d%% of the screen per step in Chrome/Edge (other apps vary)",
                  screen_percent((int)g_cfg.notches));
    SetDlgItemTextW(g_set, IDC_AMOUNT_HINT, buf);
    if (g_cfg.delay_ms == 0) lstrcpyW(buf, L"off");
    else wsprintfW(buf, L"%u ms", (unsigned)g_cfg.delay_ms);
    SetDlgItemTextW(g_set, IDC_DELAY_VAL, buf);
    BOOL fixed = g_cfg.fixed != 0;
    EnableWindow(GetDlgItem(g_set, IDC_AMOUNT), fixed);
    EnableWindow(GetDlgItem(g_set, IDC_AMOUNT_VAL), fixed);
    EnableWindow(GetDlgItem(g_set, IDC_AMOUNT_HINT), fixed);
    EnableWindow(GetDlgItem(g_set, IDC_STANDARD), fixed);
}

static void settings_sync(void)
{
    if (!g_set) return;
    CheckRadioButton(g_set, IDC_TRIG_LEFT, IDC_TRIG_RIGHT,
                     g_cfg.trigger_right ? IDC_TRIG_RIGHT : IDC_TRIG_LEFT);
    CheckDlgButton(g_set, IDC_FIXED, g_cfg.fixed ? BST_CHECKED : BST_UNCHECKED);
    SendDlgItemMessageW(g_set, IDC_AMOUNT, TBM_SETPOS, TRUE, (LPARAM)g_cfg.notches);
    SendDlgItemMessageW(g_set, IDC_DELAY, TBM_SETPOS, TRUE, (LPARAM)(g_cfg.delay_ms / DELAY_STEP));
    CheckRadioButton(g_set, IDC_MODE_N, IDC_MODE_U,
                     g_mode == WL_DOWN_ONLY ? IDC_MODE_D : g_mode == WL_UP_ONLY ? IDC_MODE_U : IDC_MODE_N);
    settings_update_labels();
}

static void config_changed(void)
{
    config_save(&g_cfg);
    config_push();
    tray_set(NIM_MODIFY);
    settings_update_labels();
}

static void apply_mode(wl_mode m)
{
    /* the hook thread applies it and confirms with WM_WL_MODESET, so what we
     * display is always what is really filtering */
    PostThreadMessageW(g_hook_tid, WM_WL_SETMODE, (WPARAM)m, 0);
}

static LRESULT CALLBACK settings_proc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp)
{
    switch (msg) {
    case WM_CREATE: {
        g_set = hwnd;
        const DWORD grp = WS_GROUP | WS_TABSTOP;
        ctl(hwnd, L"BUTTON", L"Switch scroll mode with", BS_GROUPBOX, 12, 8, 456, 76, 0);
        ctl(hwnd, L"BUTTON", L"Double LEFT-click   (your double-clicks still work as usual)",
            BS_AUTORADIOBUTTON | grp, 26, 30, 430, 22, IDC_TRIG_LEFT);
        ctl(hwnd, L"BUTTON", L"Double RIGHT-click   (the 2nd right-click is used up)",
            BS_AUTORADIOBUTTON, 26, 54, 430, 22, IDC_TRIG_RIGHT);

        ctl(hwnd, L"BUTTON", L"Scrolling while locked (Down only / Up only)", BS_GROUPBOX, 12, 92, 456, 214, 0);
        ctl(hwnd, L"BUTTON", L"Fixed scroll amount \x2014 every step is exactly the same size",
            BS_AUTOCHECKBOX | grp, 26, 114, 430, 22, IDC_FIXED);
        ctl(hwnd, L"STATIC", L"Amount per step:", SS_LEFT, 26, 148, 120, 20, 0);
        HWND a = ctl(hwnd, TRACKBAR_CLASSW, L"", TBS_HORZ | TBS_AUTOTICKS | grp, 146, 142, 218, 30, IDC_AMOUNT);
        SendMessageW(a, TBM_SETRANGE, TRUE, MAKELPARAM(NOTCH_MIN, NOTCH_MAX));
        SendMessageW(a, TBM_SETTICFREQ, 5, 0);
        SendMessageW(a, TBM_SETPAGESIZE, 0, 5);
        ctl(hwnd, L"STATIC", L"", SS_LEFT, 370, 148, 92, 20, IDC_AMOUNT_VAL);
        ctl(hwnd, L"STATIC", L"", SS_LEFT, 26, 176, 436, 20, IDC_AMOUNT_HINT);
        ctl(hwnd, L"BUTTON", L"Standard  (\x2248 4/5 of the screen)", BS_PUSHBUTTON | grp,
            26, 200, 220, 28, IDC_STANDARD);
        ctl(hwnd, L"STATIC", L"Delay between steps:", SS_LEFT, 26, 246, 120, 20, 0);
        HWND d = ctl(hwnd, TRACKBAR_CLASSW, L"", TBS_HORZ | TBS_AUTOTICKS | grp, 146, 240, 218, 30, IDC_DELAY);
        SendMessageW(d, TBM_SETRANGE, TRUE, MAKELPARAM(0, DELAY_MAX / DELAY_STEP));
        SendMessageW(d, TBM_SETTICFREQ, 4, 0);
        SendMessageW(d, TBM_SETPAGESIZE, 0, 4);
        ctl(hwnd, L"STATIC", L"", SS_LEFT, 370, 246, 92, 20, IDC_DELAY_VAL);
        ctl(hwnd, L"STATIC", L"Extra wheel input inside the delay is ignored, so one roll = one step.",
            SS_LEFT, 26, 276, 436, 20, 0);

        ctl(hwnd, L"BUTTON", L"Mode now", BS_GROUPBOX, 12, 314, 456, 54, 0);
        ctl(hwnd, L"BUTTON", L"Normal", BS_AUTORADIOBUTTON | grp, 26, 336, 120, 22, IDC_MODE_N);
        ctl(hwnd, L"BUTTON", L"\x25BC Down only", BS_AUTORADIOBUTTON, 160, 336, 140, 22, IDC_MODE_D);
        ctl(hwnd, L"BUTTON", L"\x25B2 Up only", BS_AUTORADIOBUTTON, 314, 336, 140, 22, IDC_MODE_U);

        ctl(hwnd, L"BUTTON", L"Exit WheelLock", BS_PUSHBUTTON | grp, 12, 380, 140, 30, IDC_EXITAPP);
        ctl(hwnd, L"BUTTON", L"Close", BS_DEFPUSHBUTTON | WS_TABSTOP, 368, 380, 100, 30, IDCANCEL);
        settings_sync();
        return 0;
    }
    case WM_CTLCOLORSTATIC:          /* plain window-coloured background */
        SetBkColor((HDC)wp, GetSysColor(COLOR_WINDOW));
        return (LRESULT)GetSysColorBrush(COLOR_WINDOW);
    case WM_HSCROLL: {
        HWND tb = (HWND)lp;
        int pos = (int)SendMessageW(tb, TBM_GETPOS, 0, 0);
        int id = GetDlgCtrlID(tb);
        if (id == IDC_AMOUNT && (DWORD)pos != g_cfg.notches) {
            g_cfg.notches = (DWORD)pos;
            config_changed();
        } else if (id == IDC_DELAY && (DWORD)(pos * DELAY_STEP) != g_cfg.delay_ms) {
            g_cfg.delay_ms = (DWORD)(pos * DELAY_STEP);
            config_changed();
        }
        return 0;
    }
    case WM_COMMAND:
        switch (LOWORD(wp)) {
        case IDC_TRIG_LEFT:  g_cfg.trigger_right = 0; config_changed(); break;
        case IDC_TRIG_RIGHT: g_cfg.trigger_right = 1; config_changed(); break;
        case IDC_FIXED:
            g_cfg.fixed = IsDlgButtonChecked(hwnd, IDC_FIXED) == BST_CHECKED;
            config_changed();
            break;
        case IDC_STANDARD:
            g_cfg.notches = (DWORD)standard_notches();
            SendDlgItemMessageW(hwnd, IDC_AMOUNT, TBM_SETPOS, TRUE, (LPARAM)g_cfg.notches);
            config_changed();
            break;
        case IDC_MODE_N: apply_mode(WL_NORMAL);    break;
        case IDC_MODE_D: apply_mode(WL_DOWN_ONLY); break;
        case IDC_MODE_U: apply_mode(WL_UP_ONLY);   break;
        case IDC_EXITAPP: DestroyWindow(g_hwnd);   break;
        case IDOK:
        case IDCANCEL:   DestroyWindow(hwnd);      break;
        }
        return 0;
    case WM_CLOSE:
        DestroyWindow(hwnd);
        return 0;
    case WM_DESTROY:
        g_set = NULL;
        return 0;
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}

static void settings_open(void)
{
    if (g_set) {
        ShowWindow(g_set, SW_RESTORE);
        SetForegroundWindow(g_set);
        return;
    }
    RECT r = { 0, 0, S(480), S(422) };
    DWORD style = WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU | WS_MINIMIZEBOX;
    AdjustWindowRectEx(&r, style, FALSE, 0);
    int w = r.right - r.left, h = r.bottom - r.top;
    POINT pt;
    GetCursorPos(&pt);
    MONITORINFO mi;
    mi.cbSize = sizeof(mi);
    int x = 100, y = 100;
    if (GetMonitorInfoW(MonitorFromPoint(pt, MONITOR_DEFAULTTONEAREST), &mi)) {
        x = mi.rcWork.left + (mi.rcWork.right - mi.rcWork.left - w) / 2;
        y = mi.rcWork.top + (mi.rcWork.bottom - mi.rcWork.top - h) / 2;
    }
    HWND s = CreateWindowExW(0, SET_CLASS, L"WheelLock settings", style,
                             x, y, w, h, NULL, NULL, g_inst, NULL);
    if (!s) return;
    ShowWindow(s, SW_SHOW);
    SetForegroundWindow(s);
}

/* ------------------------------------------------------------ main window */

static void show_tray_menu(HWND hwnd)
{
    POINT pt;
    GetCursorPos(&pt);
    HMENU m = CreatePopupMenu();
    if (!m) return;
    wl_mode cur = g_mode;
    AppendMenuW(m, MF_STRING | MF_GRAYED, 0, mode_label(cur));
    AppendMenuW(m, MF_SEPARATOR, 0, NULL);
    AppendMenuW(m, MF_STRING, IDM_SETTINGS, L"Settings\x2026");
    AppendMenuW(m, MF_SEPARATOR, 0, NULL);
    AppendMenuW(m, MF_STRING | (cur == WL_NORMAL    ? MF_CHECKED : 0), IDM_NORMAL, L"Normal scrolling (both ways)");
    AppendMenuW(m, MF_STRING | (cur == WL_DOWN_ONLY ? MF_CHECKED : 0), IDM_DOWN,   L"Down only");
    AppendMenuW(m, MF_STRING | (cur == WL_UP_ONLY   ? MF_CHECKED : 0), IDM_UP,     L"Up only");
    AppendMenuW(m, MF_SEPARATOR, 0, NULL);
    AppendMenuW(m, MF_STRING, IDM_EXIT, L"Exit WheelLock");
    SetMenuDefaultItem(m, IDM_SETTINGS, FALSE);
    SetForegroundWindow(hwnd);
    TrackPopupMenu(m, TPM_RIGHTBUTTON | TPM_BOTTOMALIGN | TPM_RIGHTALIGN, pt.x, pt.y, 0, hwnd, NULL);
    PostMessageW(hwnd, WM_NULL, 0, 0);
    DestroyMenu(m);
}

static void show_mode(void)
{
    tray_set(NIM_MODIFY);
    osd_show(mode_label(g_mode), mode_color(g_mode), 1300);
    if (g_set)
        CheckRadioButton(g_set, IDC_MODE_N, IDC_MODE_U,
                         g_mode == WL_DOWN_ONLY ? IDC_MODE_D : g_mode == WL_UP_ONLY ? IDC_MODE_U : IDC_MODE_N);
}

static LRESULT CALLBACK main_proc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp)
{
    if (msg == g_msg_taskbar_created && msg != 0) {   /* Explorer restarted */
        tray_set(NIM_ADD);
        return 0;
    }
    switch (msg) {
    case WM_WL_TOGGLED:
        g_mode = (wl_mode)(wp & 0xFF);
        dbg(g_mode == WL_DOWN_ONLY ? "toggle: DOWN only" : "toggle: UP only");
        if (wp & 0x100) {                /* right-click switch: watch for a menu */
            g_menu_seq = (LONG)lp;
            g_menu_polls = 0;
            g_cancel_tick = 0;
            SetTimer(hwnd, TIMER_MENU_FIX, MENU_POLL_MS, NULL);
        }
        show_mode();
        return 0;
    case WM_WL_MODESET:                  /* tray/settings choice, now in effect */
        g_mode = (wl_mode)wp;
        show_mode();
        return 0;
    case WM_WL_SHOWSET:
        settings_open();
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
    case WM_SETTINGCHANGE:               /* wheel-lines or DPI may have changed */
        settings_update_labels();
        return 0;
    case WM_TRAY:
        if (LOWORD(lp) == WM_RBUTTONUP || LOWORD(lp) == WM_CONTEXTMENU)
            show_tray_menu(hwnd);
        else if (LOWORD(lp) == WM_LBUTTONUP)
            settings_open();
        return 0;
    case WM_COMMAND:
        switch (LOWORD(wp)) {
        case IDM_SETTINGS: settings_open();           break;
        case IDM_NORMAL:   apply_mode(WL_NORMAL);     break;
        case IDM_DOWN:     apply_mode(WL_DOWN_ONLY);  break;
        case IDM_UP:       apply_mode(WL_UP_ONLY);    break;
        case IDM_EXIT:     DestroyWindow(hwnd);       break;
        }
        return 0;
    case WM_DESTROY:
        /* release the single-instance lock first, so a relaunch right after
         * Exit starts normally instead of finding this dying copy */
        if (g_mutex) { CloseHandle(g_mutex); g_mutex = NULL; }
        if (g_set) DestroyWindow(g_set);
        if (g_hook_thread) {
            PostThreadMessageW(g_hook_tid, WM_QUIT, 0, 0);
            WaitForSingleObject(g_hook_thread, 2000);
            CloseHandle(g_hook_thread);
            g_hook_thread = NULL;
        }
        if (g_step_thread) {
            PostThreadMessageW(g_step_tid, WM_QUIT, 0, 0);
            WaitForSingleObject(g_step_thread, 2000);
            CloseHandle(g_step_thread);
            g_step_thread = NULL;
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
     * moment (up to 3 s) until it either shows its window or is gone.
     * Running it again opens the running copy's settings window. */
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
            } else {
                DWORD pid = 0;
                GetWindowThreadProcessId(other, &pid);
                if (pid) AllowSetForegroundWindow(pid);   /* let it come to the front */
                PostMessageW(other, WM_WL_SHOWSET, 0, 0);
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
    {
        HDC sdc = GetDC(NULL);
        g_dpi = GetDeviceCaps(sdc, LOGPIXELSY);
        ReleaseDC(NULL, sdc);
        if (g_dpi <= 0) g_dpi = 96;
    }

    wchar_t logpath[MAX_PATH];
    DWORD loglen = GetEnvironmentVariableW(L"WHEELLOCK_LOG", logpath, MAX_PATH);
    if (loglen > 0 && loglen < MAX_PATH) {
        g_log = CreateFileW(logpath, FILE_APPEND_DATA, FILE_SHARE_READ | FILE_SHARE_WRITE,
                            NULL, OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
        dbg("start");
    }

    INITCOMMONCONTROLSEX icc;
    icc.dwSize = sizeof(icc);
    icc.dwICC = ICC_BAR_CLASSES | ICC_STANDARD_CLASSES;
    InitCommonControlsEx(&icc);

    BOOL first_run = !config_load(&g_cfg);
    if (first_run) config_save(&g_cfg);

    UINT dbl = GetDoubleClickTime();
    int cx = GetSystemMetrics(SM_CXDOUBLECLK);
    int cy = GetSystemMetrics(SM_CYDOUBLECLK);
    if (cx < 8) cx = 8;             /* a little forgiving for shaky hands */
    if (cy < 8) cy = 8;
    wl_init(&g_state, dbl ? dbl : 500, cx, cy);
    g_state.toggle_cooldown = TOGGLE_COOLDOWN;
    g_hook_trigger_right = (int)g_cfg.trigger_right;
    wl_configure(&g_state, (int)g_cfg.trigger_right, (int)g_cfg.fixed, g_cfg.delay_ms);

    g_font = CreateFontW(-MulDiv(11, g_dpi, 72), 0, 0, 0, FW_SEMIBOLD, FALSE, FALSE, FALSE,
                         DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
                         CLEARTYPE_QUALITY, DEFAULT_PITCH | FF_SWISS, L"Segoe UI");
    NONCLIENTMETRICSW ncm;
    ZeroMemory(&ncm, sizeof(ncm));
    ncm.cbSize = sizeof(ncm);
    if (SystemParametersInfoW(SPI_GETNONCLIENTMETRICS, sizeof(ncm), &ncm, 0))
        g_ui_font = CreateFontIndirectW(&ncm.lfMessageFont);
    if (!g_ui_font) g_ui_font = (HFONT)GetStockObject(DEFAULT_GUI_FONT);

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

    WNDCLASSEXW sc;
    ZeroMemory(&sc, sizeof(sc));
    sc.cbSize = sizeof(sc);
    sc.lpfnWndProc = settings_proc;
    sc.hInstance = inst;
    sc.lpszClassName = SET_CLASS;
    sc.hCursor = LoadCursorW(NULL, MAKEINTRESOURCEW(32512));
    sc.hbrBackground = GetSysColorBrush(COLOR_WINDOW);
    sc.hIcon = LoadIconW(inst, MAKEINTRESOURCEW(IDI_APPICON));
    sc.hIconSm = g_icons[WL_DOWN_ONLY];
    RegisterClassExW(&sc);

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

    g_notches = (LONG)g_cfg.notches;
    HANDLE step_ready = CreateEventW(NULL, TRUE, FALSE, NULL);
    g_step_thread = step_ready ? CreateThread(NULL, 0, step_thread_proc, step_ready, 0, &g_step_tid) : NULL;
    if (g_step_thread) {
        HANDLE w[2] = { step_ready, g_step_thread };
        WaitForMultipleObjects(2, w, FALSE, INFINITE);
    }
    if (step_ready) CloseHandle(step_ready);
    if (!g_step_thread) {
        MessageBoxW(NULL, L"Could not start WheelLock. It will close.", APP_NAME, MB_ICONERROR);
        DestroyWindow(g_hwnd);
        return 1;
    }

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
    osd_show(g_cfg.trigger_right ? L"WheelLock is ON \x2014 double right-click to lock scrolling"
                                 : L"WheelLock is ON \x2014 double left-click to lock scrolling",
             mode_color(WL_NORMAL), 2500);
    if (first_run) settings_open();

    MSG msg;
    while (GetMessageW(&msg, NULL, 0, 0) > 0) {
        if (g_set && IsDialogMessageW(g_set, &msg)) continue;   /* Tab / Esc */
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }

    for (int i = 0; i < 3; i++) if (g_icons[i]) DestroyIcon(g_icons[i]);
    if (g_font) DeleteObject(g_font);
    if (g_ui_font && g_ui_font != (HFONT)GetStockObject(DEFAULT_GUI_FONT)) DeleteObject(g_ui_font);
    if (g_mutex) CloseHandle(g_mutex);
    return 0;
}
