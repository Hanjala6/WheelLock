/* agent_tool.exe - console helper for the agent's adversarial tests.
 *   info                 WheelLock window/pid, OSD visibility, foreground class,
 *                        GDI/USER objects, handle count, working set
 *   tray <rup|lup>       post the tray callback (as if the tray icon was clicked)
 *   cmd <id>             post WM_COMMAND id to WheelLock (101 normal,102 down,103 up,104 exit)
 *   taskbar              send "TaskbarCreated" to WheelLock (Explorer restart)
 *   swap <0|1>           SwapMouseButton
 *   keystate             async state of L/R/M buttons, Ctrl/Shift/Alt, Esc
 *   send <op> ...        SendInput sequence. ops:
 *                          wheel:<delta>  hwheel:<delta>
 *                          rd:<x>,<y>,<time>  ru:<time>  (time 0 = system time)
 *                          ld  lu  sleep:<ms>
 */
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <psapi.h>
#include <commctrl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define WND_CLASS L"WheelLock_MainWindow_v1"
#define OSD_CLASS L"WheelLock_OSD_v1"

static void mouse_abs(INPUT *in, int x, int y)
{
    int sw = GetSystemMetrics(SM_CXSCREEN), sh = GetSystemMetrics(SM_CYSCREEN);
    in->type = INPUT_MOUSE;
    in->mi.dx = MulDiv(x, 65535, sw - 1);
    in->mi.dy = MulDiv(y, 65535, sh - 1);
    in->mi.dwFlags = MOUSEEVENTF_MOVE | MOUSEEVENTF_ABSOLUTE;
}

static int do_send(int argc, char **argv)
{
    for (int i = 0; i < argc; i++) {
        INPUT in[2]; ZeroMemory(in, sizeof(in));
        int n = 1;
        const char *a = argv[i];
        if (!strncmp(a, "wheel:", 6)) {
            in[0].type = INPUT_MOUSE; in[0].mi.dwFlags = MOUSEEVENTF_WHEEL;
            in[0].mi.mouseData = (DWORD)atoi(a + 6);
        } else if (!strncmp(a, "hwheel:", 7)) {
            in[0].type = INPUT_MOUSE; in[0].mi.dwFlags = MOUSEEVENTF_HWHEEL;
            in[0].mi.mouseData = (DWORD)atoi(a + 7);
        } else if (!strncmp(a, "rd:", 3)) {
            int x, y; unsigned long t;
            if (sscanf(a + 3, "%d,%d,%lu", &x, &y, &t) != 3) return 2;
            if (x < 0) {   /* x<0: press at the current cursor position */
                in[0].type = INPUT_MOUSE; in[0].mi.dwFlags = MOUSEEVENTF_RIGHTDOWN; in[0].mi.time = (DWORD)t;
            } else {
                mouse_abs(&in[0], x, y);
                in[1].type = INPUT_MOUSE; in[1].mi.dwFlags = MOUSEEVENTF_RIGHTDOWN; in[1].mi.time = (DWORD)t;
                n = 2;
            }
        } else if (!strncmp(a, "ru:", 3)) {
            in[0].type = INPUT_MOUSE; in[0].mi.dwFlags = MOUSEEVENTF_RIGHTUP;
            in[0].mi.time = (DWORD)strtoul(a + 3, NULL, 10);
        } else if (!strncmp(a, "ld:", 3) || !strncmp(a, "lu:", 3)) {   /* ld:x,y,t (x<0: here)  lu:t */
            int x = -1, y = -1; unsigned long t = 0;
            if (a[1] == 'd') { if (sscanf(a + 3, "%d,%d,%lu", &x, &y, &t) != 3) return 2; }
            else t = strtoul(a + 3, NULL, 10);
            int k = 0;
            if (x >= 0) { mouse_abs(&in[0], x, y); k = 1; n = 2; }
            in[k].type = INPUT_MOUSE;
            in[k].mi.dwFlags = a[1] == 'd' ? MOUSEEVENTF_LEFTDOWN : MOUSEEVENTF_LEFTUP;
            in[k].mi.time = (DWORD)t;
        } else if (!strncmp(a, "wheelt:", 7)) {                          /* wheelt:delta,time */
            int d; unsigned long t;
            if (sscanf(a + 7, "%d,%lu", &d, &t) != 2) return 2;
            in[0].type = INPUT_MOUSE; in[0].mi.dwFlags = MOUSEEVENTF_WHEEL;
            in[0].mi.mouseData = (DWORD)d; in[0].mi.time = (DWORD)t;
        } else if (!strcmp(a, "ld")) {
            in[0].type = INPUT_MOUSE; in[0].mi.dwFlags = MOUSEEVENTF_LEFTDOWN;
        } else if (!strcmp(a, "lu")) {
            in[0].type = INPUT_MOUSE; in[0].mi.dwFlags = MOUSEEVENTF_LEFTUP;
        } else if (!strncmp(a, "sleep:", 6)) {
            Sleep((DWORD)atoi(a + 6)); continue;
        } else { fprintf(stderr, "bad op %s\n", a); return 2; }
        UINT sent = SendInput((UINT)n, in, sizeof(INPUT));
        if (sent != (UINT)n) { printf("SendInput failed op=%s err=%lu\n", a, GetLastError()); return 1; }
        Sleep(15);
    }
    printf("sent\n");
    return 0;
}

static BOOL CALLBACK list_set(HWND h, LPARAM lp)
{
    wchar_t cls[64]; GetClassNameW(h, cls, 64);
    if (!lstrcmpW(cls, L"WheelLock_Settings_v1")) {
        printf("  hwnd=%p visible=%d enabled=%d\n", (void *)h, IsWindowVisible(h), IsWindowEnabled(h));
        (*(int *)lp)++;
    }
    return TRUE;
}

int main(int argc, char **argv)
{
    if (argc < 2) return 2;
    HWND wl = FindWindowW(WND_CLASS, NULL);
    if (!strcmp(argv[1], "info")) {
        DWORD pid = 0;
        if (wl) GetWindowThreadProcessId(wl, &pid);
        HWND osd = FindWindowW(OSD_CLASS, NULL);
        HWND fg = GetForegroundWindow();
        wchar_t cls[128] = L""; if (fg) GetClassNameW(fg, cls, 128);
        HWND menu = FindWindowW(L"#32768", NULL);
        printf("wl=%d pid=%lu osd_visible=%d menu_visible=%d fg_class=%ls", wl != NULL, (unsigned long)pid,
               osd ? IsWindowVisible(osd) : -1, menu ? IsWindowVisible(menu) : 0, cls);
        if (pid) {
            HANDLE p = OpenProcess(PROCESS_QUERY_INFORMATION | PROCESS_VM_READ, FALSE, pid);
            if (p) {
                DWORD hc = 0; GetProcessHandleCount(p, &hc);
                PROCESS_MEMORY_COUNTERS pmc; ZeroMemory(&pmc, sizeof(pmc));
                K32GetProcessMemoryInfo(p, &pmc, sizeof(pmc));
                printf(" gdi=%lu user=%lu handles=%lu ws_kb=%lu",
                       (unsigned long)GetGuiResources(p, GR_GDIOBJECTS),
                       (unsigned long)GetGuiResources(p, GR_USEROBJECTS),
                       (unsigned long)hc, (unsigned long)(pmc.WorkingSetSize / 1024));
                CloseHandle(p);
            }
        }
        if (menu && IsWindowVisible(menu)) {
            RECT r; GetWindowRect(menu, &r);
            printf(" menu_rect=%ld,%ld,%ld,%ld", r.left, r.top, r.right, r.bottom);
        }
        printf("\n");
        return 0;
    }
    if (!strcmp(argv[1], "tray") && argc > 2) {
        if (!wl) { printf("no wheellock\n"); return 1; }
        UINT m = !strcmp(argv[2], "lup") ? WM_LBUTTONUP : WM_RBUTTONUP;
        PostMessageW(wl, WM_APP + 1, 1, m);
        printf("posted\n"); return 0;
    }
    if (!strcmp(argv[1], "cmd") && argc > 2) {
        if (!wl) { printf("no wheellock\n"); return 1; }
        PostMessageW(wl, WM_COMMAND, (WPARAM)atoi(argv[2]), 0);
        printf("posted\n"); return 0;
    }
    if (!strcmp(argv[1], "taskbar")) {
        if (!wl) { printf("no wheellock\n"); return 1; }
        UINT tc = RegisterWindowMessageW(L"TaskbarCreated");
        DWORD_PTR r = 0;
        LRESULT ok = SendMessageTimeoutW(wl, tc, 0, 0, SMTO_ABORTIFHUNG, 3000, &r);
        printf("taskbarcreated sent ok=%d\n", ok != 0); return 0;
    }
    if (!strcmp(argv[1], "swap") && argc > 2) {
        BOOL was = SwapMouseButton(atoi(argv[2]));
        printf("swap=%d (was %d) metric=%d\n", atoi(argv[2]), was, GetSystemMetrics(SM_SWAPBUTTON));
        return 0;
    }
    if (!strcmp(argv[1], "keystate")) {
        printf("L=%d R=%d M=%d ctrl=%d shift=%d alt=%d esc=%d\n",
               !!(GetAsyncKeyState(VK_LBUTTON) & 0x8000), !!(GetAsyncKeyState(VK_RBUTTON) & 0x8000),
               !!(GetAsyncKeyState(VK_MBUTTON) & 0x8000), !!(GetAsyncKeyState(VK_CONTROL) & 0x8000),
               !!(GetAsyncKeyState(VK_SHIFT) & 0x8000), !!(GetAsyncKeyState(VK_MENU) & 0x8000),
               !!(GetAsyncKeyState(VK_ESCAPE) & 0x8000));
        return 0;
    }
    if (!strcmp(argv[1], "cancelmode")) {   /* candidate fix: cancel the fg thread's menu without keys */
        HWND fg = GetForegroundWindow();
        GUITHREADINFO gti; ZeroMemory(&gti, sizeof(gti)); gti.cbSize = sizeof(gti);
        BOOL got = fg && GetGUIThreadInfo(GetWindowThreadProcessId(fg, NULL), &gti);
        printf("gti=%d flags=0x%lx owner=%p\n", got, (unsigned long)gti.flags, (void *)gti.hwndMenuOwner);
        if (got && gti.hwndMenuOwner) PostMessageW(gti.hwndMenuOwner, WM_CANCELMODE, 0, 0);
        return 0;
    }
    if (!strcmp(argv[1], "setlist")) { int c = 0; EnumWindows(list_set, (LPARAM)&c); printf("settings_windows=%d\n", c); return 0; }
    if (!strcmp(argv[1], "settings")) {   /* dump the settings window */
        HWND sw = FindWindowW(L"WheelLock_Settings_v1", NULL);
        if (!sw) { printf("settings=none\n"); return 0; }
        GUITHREADINFO gti; ZeroMemory(&gti, sizeof(gti)); gti.cbSize = sizeof(gti);
        GetGUIThreadInfo(GetWindowThreadProcessId(sw, NULL), &gti);
        HWND fg = GetForegroundWindow();
        RECT wr; GetWindowRect(sw, &wr);
        printf("settings=1 visible=%d iconic=%d fg=%d focus_id=%d rect=%ld,%ld,%ld,%ld\n", IsWindowVisible(sw), IsIconic(sw),
               fg == sw, gti.hwndFocus ? GetDlgCtrlID(gti.hwndFocus) : -1, wr.left, wr.top, wr.right, wr.bottom);
        for (int id = 1; id <= 213; id++) {
            if (id > 2 && id < 201) continue;              /* 1 = IDOK, 2 = IDCANCEL (Close) */
            HWND c = GetDlgItem(sw, id);
            if (!c) continue;
            wchar_t cls[64]; GetClassNameW(c, cls, 64);
            wchar_t txt[256] = L""; DWORD_PTR r = 0;
            SendMessageTimeoutW(c, WM_GETTEXT, 256, (LPARAM)txt, SMTO_ABORTIFHUNG, 1000, &r);
            RECT cr; GetWindowRect(c, &cr);
            long val = -1;
            if (!lstrcmpiW(cls, L"msctls_trackbar32")) SendMessageTimeoutW(c, TBM_GETPOS, 0, 0, SMTO_ABORTIFHUNG, 1000, (PDWORD_PTR)&val);
            else if (!lstrcmpiW(cls, L"Button")) SendMessageTimeoutW(c, BM_GETCHECK, 0, 0, SMTO_ABORTIFHUNG, 1000, (PDWORD_PTR)&val);
            char u8[768]; WideCharToMultiByte(CP_UTF8, 0, txt, -1, u8, sizeof(u8), NULL, NULL);
            printf("id=%d cls=%ls en=%d val=%ld cx=%ld cy=%ld text=%s\n", id, cls, IsWindowEnabled(c), val,
                   (cr.left + cr.right) / 2, (cr.top + cr.bottom) / 2, u8);
        }
        return 0;
    }
    if (!strcmp(argv[1], "send")) return do_send(argc - 2, argv + 2);
    fprintf(stderr, "unknown command\n");
    return 2;
}
