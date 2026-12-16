/* isolate_focus.exe tray|osd  - isolates which part of WheelLock's startup
 * could move keyboard focus: a bare NIM_ADD tray icon, or an OSD window shown
 * exactly like WheelLock shows it (TOPMOST|TOOLWINDOW|LAYERED|TRANSPARENT|
 * NOACTIVATE + SetWindowPos(SWP_NOACTIVATE|SWP_SHOWWINDOW)). Runs 4 s. */
#ifndef UNICODE
#define UNICODE
#endif
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <shellapi.h>

int WINAPI wWinMain(HINSTANCE inst, HINSTANCE p, PWSTR cmd, int show)
{
    (void)p; (void)show;
    WNDCLASSW wc = {0};
    wc.lpfnWndProc = DefWindowProcW; wc.hInstance = inst; wc.lpszClassName = L"IsoFocus";
    RegisterClassW(&wc);
    if (lstrcmpiW(cmd, L"tray") == 0) {
        HWND h = CreateWindowExW(WS_EX_TOOLWINDOW, L"IsoFocus", L"iso", WS_POPUP, 0, 0, 0, 0, NULL, NULL, inst, NULL);
        NOTIFYICONDATAW nid = {0};
        nid.cbSize = sizeof(nid); nid.hWnd = h; nid.uID = 1; nid.uFlags = NIF_ICON | NIF_TIP;
        nid.hIcon = LoadIconW(NULL, MAKEINTRESOURCEW(32512));
        lstrcpyW(nid.szTip, L"iso");
        Shell_NotifyIconW(NIM_ADD, &nid);
        MSG m; DWORD end = GetTickCount() + 4000;
        while (GetTickCount() < end) { while (PeekMessageW(&m, NULL, 0, 0, PM_REMOVE)) DispatchMessageW(&m); Sleep(20); }
        Shell_NotifyIconW(NIM_DELETE, &nid);
    } else {
        HWND o = CreateWindowExW(WS_EX_TOPMOST | WS_EX_TOOLWINDOW | WS_EX_LAYERED | WS_EX_TRANSPARENT | WS_EX_NOACTIVATE,
                                 L"IsoFocus", L"", WS_POPUP, 0, 0, 10, 10, NULL, NULL, inst, NULL);
        SetLayeredWindowAttributes(o, 0, 235, LWA_ALPHA);
        SetWindowPos(o, HWND_TOPMOST, 400, 300, 200, 40, SWP_NOACTIVATE | SWP_SHOWWINDOW);
        MSG m; DWORD end = GetTickCount() + 4000;
        while (GetTickCount() < end) { while (PeekMessageW(&m, NULL, 0, 0, PM_REMOVE)) DispatchMessageW(&m); Sleep(20); }
    }
    return 0;
}
