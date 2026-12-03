/*
 * Jig Rack -- a rack of small, purpose-built Windows tools ("jigs") in one notification-area app.
 *   - Mouse battery jig (mouse.c): battery level and charging state of a Logitech wireless mouse, without G HUB.
 *   - Hot corner jig (hotcorner.c): rest the cursor in a screen corner to lock the PC, sleep, show the desktop...
 *   - Eject media jig (media.c): safely remove a USB drive or memory card from the tray menu.
 *   - Downloads jig (downloads.c): a Downloads button on each monitor's taskbar with the newest downloads.
 *   - Workspace jig (workspace.c): one click starts the standard apps and puts their windows in place.
 *   - Off-screen rescue (rescue.c): a tray command moves windows whose title bar is out of reach back onto a monitor.
 *   - Agent desktops (agents.c): a LabWare image's windows stay on the desktop of the agent terminal driving it.
 *   - Desktop tidy (tidy.c): files loose desktop items into a few folders on it, hourly or from the tray, with undo.
 * Right-click the tray icon for Settings (settingswnd.c), saved in %APPDATA%\Jig Rack\settings.ini (settings.c).
 *
 * Copyright (C) 2026 Jon Raiford
 * This program is free software: you can redistribute it and/or modify it under the terms of the GNU General
 * Public License as published by the Free Software Foundation, either version 3 of the License, or (at your
 * option) any later version. It is distributed WITHOUT ANY WARRANTY; see the LICENSE file for details.
 *
 * Build: build.cmd (needs the Visual Studio C++ tools). Libraries come in via #pragma comment(lib, ...).
 */
#include "jigrack.h"
#include "resource.h"
#include "version.h"
#include <locale.h>
#pragma comment(lib, "user32.lib")
#pragma comment(lib, "gdi32.lib")
#pragma comment(lib, "shell32.lib")
#pragma comment(lib, "advapi32.lib")
#pragma comment(lib, "comctl32.lib")

#define ID_SETTINGS  1
#define ID_EXIT      2
#define ID_EJECT_ALL 3
#define ID_WORKSPACE 4
#define ID_RESCUE    5
#define ID_DESKTOP   6
#define ID_TIDY      7
#define ID_UNTIDY    8
#define ID_EJECT     100                           /* + the drive's index in the menu's list */

/* ---------------------------------------------------------------- log ----------------------------------------- */
/* What the app saw (settings, receiver, device, events, state changes, corners, actions), next to the exe.
   Recreated at each start; only changes are written, so it stays tiny. Long lines are cut, never fatal. */
HANDLE g_log = INVALID_HANDLE_VALUE;

void trace(const char *fmt, ...)
{
    if (g_log == INVALID_HANDLE_VALUE) return;
    char line[1024];
    SYSTEMTIME t;
    GetLocalTime(&t);
    int n = sprintf_s(line, sizeof line, "%02d:%02d:%02d.%03d ", t.wHour, t.wMinute, t.wSecond, t.wMilliseconds);
    va_list ap;
    va_start(ap, fmt);
    int m = _vsnprintf_s(line + n, sizeof line - n - 2, _TRUNCATE, fmt, ap);
    va_end(ap);
    n += m >= 0 ? m : (int)strlen(line + n);
    line[n++] = '\r'; line[n++] = '\n';
    DWORD w;
    WriteFile(g_log, line, n, &w, NULL);
}

static void open_log(const wchar_t *path)
{
    g_log = CreateFileW(path, GENERIC_WRITE, FILE_SHARE_READ, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
}

/* ---------------------------------------------------------------- tray icon ------------------------------------ */

static HINSTANCE g_inst;
static NOTIFYICONDATAW g_nid;
static HICON g_icon;
static UINT g_taskbarCreated;
Battery g_battery = { 0, 0, 0, 0, 0, L"reading\x2026" };   /* the last reading from the monitor thread */

/* The battery meter when a mouse is chosen and "show the meter" is on; the Jig Rack icon otherwise. */
void tray_refresh(void)
{
    if (!g_nid.cbSize) return;
    BOOL chosen = mouse_chosen(&g_set);
    HICON icon = chosen && g_set.showMeter ? icon_meter(&g_battery) : icon_app(0);
    wchar_t tip[128];
    const Battery *b = &g_battery;
    if (!chosen) wcscpy_s(tip, 128, APP_NAME);
    else if (b->ok && b->stale)
        swprintf_s(tip, 128, L"%s\nMouse battery %s%d%% (last reading; %s)", APP_NAME, b->approx ? L"~" : L"", b->percent, b->state);
    else if (b->ok)
        swprintf_s(tip, 128, L"%s\nMouse battery %s%d%% - %s", APP_NAME, b->approx ? L"~" : L"", b->percent, b->state);
    else
        swprintf_s(tip, 128, L"%s\nMouse battery: %s", APP_NAME, b->state);
    g_nid.hIcon = icon;
    wcscpy_s(g_nid.szTip, ARRAYSIZE(g_nid.szTip), tip);
    Shell_NotifyIconW(NIM_MODIFY, &g_nid);
    if (g_icon) DestroyIcon(g_icon);
    g_icon = icon;
}

/* ---------------------------------------------------------------- the weekday icon ----------------------------- */
/* A second tray icon showing the day of the week ("WED"), with the full date as its tooltip. It changes at midnight:
   a timer set for then (at most an hour ahead, so a daylight saving change or a sleep can't leave it a day behind),
   and again on waking, a clock change or a theme change. */

static NOTIFYICONDATAW g_day;
static HICON g_dayIcon;

/* "WED": the user's own short day name, in capitals. */
void weekday_text(const SYSTEMTIME *t, wchar_t *out, int cch)
{
    if (!GetDateFormatEx(LOCALE_NAME_USER_DEFAULT, 0, t, L"ddd", out, cch, NULL)) wcscpy_s(out, cch, L"?");
    CharUpperBuffW(out, (DWORD)wcslen(out));
}

static void weekday_refresh(HWND hwnd)
{
    if (!g_day.cbSize) return;
    SYSTEMTIME t;
    GetLocalTime(&t);
    wchar_t day[16], tip[128];
    weekday_text(&t, day, ARRAYSIZE(day));
    if (!GetDateFormatEx(LOCALE_NAME_USER_DEFAULT, DATE_LONGDATE, &t, NULL, tip, ARRAYSIZE(tip), NULL)) wcscpy_s(tip, 128, day);
    HICON icon = icon_weekday(day);
    g_day.hIcon = icon;
    wcscpy_s(g_day.szTip, ARRAYSIZE(g_day.szTip), tip);
    Shell_NotifyIconW(NIM_MODIFY, &g_day);
    if (g_dayIcon) DestroyIcon(g_dayIcon);
    g_dayIcon = icon;
    LONGLONG left = (24LL * 3600 - (t.wHour * 3600 + t.wMinute * 60 + t.wSecond)) * 1000 - t.wMilliseconds + 500;
    SetTimer(hwnd, TIMER_WEEKDAY, (UINT)(left < 3600000 ? left : 3600000), NULL);
}

static void add_weekday(HWND hwnd)
{
    ZeroMemory(&g_day, sizeof g_day);
    g_day.cbSize = sizeof g_day;
    g_day.hWnd = hwnd;
    g_day.uID = 2;
    g_day.uFlags = NIF_ICON | NIF_TIP | NIF_MESSAGE;
    g_day.uCallbackMessage = WM_TRAY;
    g_day.hIcon = g_dayIcon ? g_dayIcon : icon_app(0);
    Shell_NotifyIconW(NIM_ADD, &g_day);
    weekday_refresh(hwnd);
}

/* ---------------------------------------------------------------- the security alert icon --------------------- */
/* With "Security alert" on, Windows Security's shield is kept off the taskbar, and this warning icon is there only
   while Windows Security reports a problem; its tooltip says what, and a click opens Windows Security. */

static NOTIFYICONDATAW g_alert;
static BOOL g_alertShown;

void security_refresh(HWND hwnd, BOOL readd)
{
    wchar_t what[160], tip[128];
    BOOL problem = g_set.traySecurity && trayicons_security_problem(what, ARRAYSIZE(what));
    if (readd) g_alertShown = FALSE;                                  /* Explorer restarted: the icon is gone */
    if (!problem) {
        if (g_alertShown) { Shell_NotifyIconW(NIM_DELETE, &g_alert); g_alertShown = FALSE; trace("security: all well"); }
        return;
    }
    swprintf_s(tip, ARRAYSIZE(tip), L"Windows Security: %s need%s attention", what, wcschr(what, L',') ? L"" : L"s");
    ZeroMemory(&g_alert, sizeof g_alert);
    g_alert.cbSize = sizeof g_alert;
    g_alert.hWnd = hwnd;
    g_alert.uID = 3;
    g_alert.uFlags = NIF_ICON | NIF_TIP | NIF_MESSAGE;
    g_alert.uCallbackMessage = WM_TRAY;
    SHSTOCKICONINFO si = { sizeof si };
    if (SUCCEEDED(SHGetStockIconInfo(SIID_WARNING, SHGSI_ICON | SHGSI_SMALLICON, &si))) g_alert.hIcon = si.hIcon;
    wcscpy_s(g_alert.szTip, ARRAYSIZE(g_alert.szTip), tip);
    Shell_NotifyIconW(g_alertShown ? NIM_MODIFY : NIM_ADD, &g_alert);
    if (si.hIcon) DestroyIcon(si.hIcon);
    if (!g_alertShown) trace("security: %ls", tip);
    g_alertShown = TRUE;
}

static void add_tray(HWND hwnd)
{
    ZeroMemory(&g_nid, sizeof g_nid);
    g_nid.cbSize = sizeof g_nid;
    g_nid.hWnd = hwnd;
    g_nid.uID = 1;
    g_nid.uFlags = NIF_ICON | NIF_TIP | NIF_MESSAGE;
    g_nid.uCallbackMessage = WM_TRAY;
    if (!g_icon) g_icon = icon_app(0);
    g_nid.hIcon = g_icon;
    wcscpy_s(g_nid.szTip, ARRAYSIZE(g_nid.szTip), APP_NAME);
    Shell_NotifyIconW(NIM_ADD, &g_nid);
    tray_refresh();
    add_weekday(hwnd);
    security_refresh(hwnd, TRUE);
}

HWND tray_window(void)
{
    return g_nid.hWnd;
}

/* A notification from the tray icon (an eject's result, apps that didn't open). */
void tray_notify(BOOL ok, const wchar_t *title, const wchar_t *text)
{
    if (!g_nid.cbSize) return;
    NOTIFYICONDATAW n = g_nid;
    n.uFlags = NIF_INFO;
    n.dwInfoFlags = ok ? NIIF_INFO : NIIF_WARNING;
    wcscpy_s(n.szInfoTitle, ARRAYSIZE(n.szInfoTitle), title);
    wcsncpy_s(n.szInfo, ARRAYSIZE(n.szInfo), text, _TRUNCATE);
    Shell_NotifyIconW(NIM_MODIFY, &n);
}

static void tray_menu(HWND hwnd)
{
    POINT pt;
    GetCursorPos(&pt);
    static Drive drives[MAX_DRIVES];
    int nd = media_list(drives, MAX_DRIVES);
    HMENU m = CreatePopupMenu();
    if (g_set.appCount) {
        AppendMenuW(m, MF_STRING, ID_WORKSPACE, L"&Launch workspace");
        AppendMenuW(m, MF_SEPARATOR, 0, NULL);
    }                                               /* the drives right in the menu: one click to eject */
    AppendMenuW(m, MF_STRING, ID_RESCUE, L"&Rescue off-screen windows");
    if (desktops_available()) AppendMenuW(m, MF_STRING, ID_DESKTOP, L"&Move window to desktop");
    AppendMenuW(m, MF_STRING, ID_TIDY, L"&Tidy the desktop");
    wchar_t run[32];
    if (tidy_can_undo(run, 32)) AppendMenuW(m, MF_STRING, ID_UNTIDY, L"&Undo last tidy");
    AppendMenuW(m, MF_SEPARATOR, 0, NULL);
    for (int i = 0; i < nd; i++) AppendMenuW(m, MF_STRING, ID_EJECT + i, drives[i].label);
    if (nd > 1) AppendMenuW(m, MF_STRING, ID_EJECT_ALL, L"Eject &all disks");
    if (nd) AppendMenuW(m, MF_SEPARATOR, 0, NULL);
    AppendMenuW(m, MF_STRING, ID_SETTINGS, L"&Settings\x2026");
    AppendMenuW(m, MF_SEPARATOR, 0, NULL);
    AppendMenuW(m, MF_STRING, ID_EXIT, L"E&xit");
    SetMenuDefaultItem(m, ID_SETTINGS, FALSE);
    SetForegroundWindow(hwnd);
    int cmd = TrackPopupMenu(m, TPM_RETURNCMD | TPM_RIGHTBUTTON, pt.x, pt.y, 0, hwnd, NULL);
    DestroyMenu(m);
    if (cmd == ID_WORKSPACE) workspace_launch(hwnd);
    else if (cmd == ID_RESCUE) rescue_now();
    else if (cmd == ID_DESKTOP) desktops_pick(g_inst, hwnd);
    else if (cmd == ID_TIDY || cmd == ID_UNTIDY) {
        if (!tidy_async(hwnd, cmd == ID_TIDY ? TIDY_NOW : TIDY_UNDO))
            tray_notify(FALSE, L"Still tidying", L"Wait for the desktop tidy that's running to finish.");
    }
    else if (cmd == ID_SETTINGS) settings_window_open(g_inst);
    else if (cmd == ID_EXIT) DestroyWindow(hwnd);
    else if (cmd == ID_EJECT_ALL || (cmd >= ID_EJECT && cmd < ID_EJECT + nd)) {
        const Drive *list = cmd == ID_EJECT_ALL ? drives : &drives[cmd - ID_EJECT];
        int n = cmd == ID_EJECT_ALL ? nd : 1;
        for (int i = 0; i < n; i++) trace("eject %ls (%ls)", list[i].letters, list[i].product);
        if (!media_eject_async(hwnd, list, n)) tray_notify(FALSE, L"Still ejecting", L"Wait for the last eject to finish.");
    }
}

static LRESULT CALLBACK wndproc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp)
{
    if (msg == g_taskbarCreated && g_taskbarCreated) {      /* Explorer restarted */
        add_tray(hwnd);
        downloads_apply();
        return 0;
    }
    switch (msg) {
    case WM_CREATE:
        add_tray(hwnd);
        hotcorner_init(g_inst, hwnd);
        hotcorner_apply();
        mouse_start(hwnd);
        downloads_init(g_inst);
        downloads_apply();
        trayicons_sweep(TRUE);
        trayicons_start(hwnd);
        security_refresh(hwnd, FALSE);
        agents_init(hwnd);
        agents_apply();
        tidy_apply(hwnd, TRUE);
        return 0;
    case WM_TIDIED: {
        TidyResult *r = (TidyResult *)lp;
        tidy_report(r);
        HeapFree(GetProcessHeap(), 0, r);
        if (settings_window()) settings_window_refresh();     /* the undo button */
        return 0;
    }
    case WM_AGENTS:                                         /* "--pair": an agent terminal took an image */
        agents_apply();
        if (settings_window()) settings_window_refresh();
        return 0;
    case WM_TRAYICONS:                                     /* a record changed: a new app's icon, say */
        trayicons_sweep(TRUE);
        return 0;
    case WM_SECURITY:
        security_refresh(hwnd, FALSE);
        return 0;
    case WM_RESULT: {
        Battery *b = (Battery *)lp;
        g_battery = *b;
        HeapFree(GetProcessHeap(), 0, b);
        tray_refresh();
        return 0;
    }
    case WM_DL_COMMAND:                                     /* from a jump list entry, via a second copy */
        downloads_command((int)wp);
        return 0;
    case WM_EJECTED: {
        EjectResult *r = (EjectResult *)lp;
        trace("eject: %ls - %ls", r->title, r->text);
        tray_notify(r->ok, r->title, r->text);
        HeapFree(GetProcessHeap(), 0, r);
        return 0;
    }
    case WM_TRAY:
        if (wp == 3 && (LOWORD(lp) == WM_LBUTTONUP || LOWORD(lp) == NIN_SELECT || LOWORD(lp) == NIN_KEYSELECT)) {
            ShellExecuteW(NULL, NULL, L"windowsdefender:", NULL, NULL, SW_SHOWNORMAL);   /* the alert: Windows Security */
            return 0;
        }
        switch (LOWORD(lp)) {
        case WM_LBUTTONDBLCLK: settings_window_open(g_inst); break;
        case WM_RBUTTONUP: case WM_CONTEXTMENU: tray_menu(hwnd); break;
        }
        return 0;
    case WM_TIMER:
        if (wp == TIMER_CORNER) hotcorner_tick();
        else if (wp == TIMER_WORKSPACE) workspace_tick();
        else if (wp == TIMER_WEEKDAY) weekday_refresh(hwnd);
        else if (wp == TIMER_AGENTS) agents_tick();
        else if (wp == TIMER_AGENTS_SOON) agents_soon();
        else if (wp == TIMER_TIDY) tidy_tick(hwnd);
        return 0;
    case WM_TIMECHANGE:                                     /* the clock or the time zone changed */
        weekday_refresh(hwnd);
        break;
    case WM_POWERBROADCAST:                                 /* awake again: it may be another day */
        if (wp == PBT_APMRESUMEAUTOMATIC || wp == PBT_APMRESUMESUSPEND) weekday_refresh(hwnd);
        break;
    case WM_SETTINGCHANGE:                                  /* the taskbar's settings (which taskbars show apps) */
        if (lp && !wcscmp((const wchar_t *)lp, L"TraySettings")) downloads_apply();
        if (lp && (!wcscmp((const wchar_t *)lp, L"ImmersiveColorSet") || !wcscmp((const wchar_t *)lp, L"intl")))
            weekday_refresh(hwnd);                          /* light or dark taskbar; the language of day names */
        break;
    case WM_DISPLAYCHANGE:                                  /* monitor added, removed or rearranged */
        hotcorner_layout_changed();
        downloads_apply();
        if (settings_window()) PostMessageW(settings_window(), WM_DISPLAYCHANGE, wp, lp);
        break;
    case WM_DESTROY:
        KillTimer(hwnd, TIMER_CORNER);
        if (settings_window()) DestroyWindow(settings_window());
        Shell_NotifyIconW(NIM_DELETE, &g_nid);
        Shell_NotifyIconW(NIM_DELETE, &g_day);
        if (g_alertShown) Shell_NotifyIconW(NIM_DELETE, &g_alert);
        trayicons_stop();
        agents_stop();
        KillTimer(hwnd, TIMER_TIDY);
        KillTimer(hwnd, TIMER_WEEKDAY);
        if (g_icon) DestroyIcon(g_icon);
        if (g_dayIcon) DestroyIcon(g_dayIcon);
        PostQuitMessage(0);
        return 0;
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}

/* ---------------------------------------------------------------- start ---------------------------------------- */

static const wchar_t *arg_after(int argc, LPWSTR *argv, const wchar_t *flag)
{
    for (int i = 1; i + 1 < argc; i++) if (wcscmp(argv[i], flag) == 0) return argv[i + 1];
    return NULL;
}

static BOOL has_arg(int argc, LPWSTR *argv, const wchar_t *flag)
{
    for (int i = 1; i < argc; i++) if (wcscmp(argv[i], flag) == 0) return TRUE;
    return FALSE;
}

int WINAPI wWinMain(HINSTANCE inst, HINSTANCE prev, PWSTR cmd, int show_cmd)
{
    (void)prev; (void)cmd; (void)show_cmd;
    g_inst = inst;
    setlocale(LC_CTYPE, ".UTF8");       /* the log's %ls: any character (a window title's emoji), not just the code page's */
    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);   /* real sizes, not scaled */
    INITCOMMONCONTROLSEX icc = { sizeof icc, ICC_TAB_CLASSES | ICC_STANDARD_CLASSES };
    InitCommonControlsEx(&icc);
    int argc = 0;
    LPWSTR *argv = CommandLineToArgvW(GetCommandLineW(), &argc);
    const wchar_t *v;
    if (argv && (v = arg_after(argc, argv, L"--settings")) != NULL) settings_use_file(v);
    if (argv && has_arg(argc, argv, L"--pair")) {          /* the Claude Code hook: quick, silent, never fails */
        CoInitializeEx(NULL, COINIT_APARTMENTTHREADED);
        return agents_pair_main();
    }

    /* Diagnostics: each runs alongside the tray app and exits. */
    if (argv && (v = arg_after(argc, argv, L"--selftest")) != NULL) {
        open_log(v);
        int fails = hotcorner_selftest();
        CloseHandle(g_log);
        return fails ? 2 : 0;
    }
    if (argv && (v = arg_after(argc, argv, L"--devices")) != NULL) {
        open_log(v);
        DeviceList l;
        trace("found %d Logitech mouse/mice", mouse_list_devices(&l));
        CloseHandle(g_log);
        return 0;
    }
    if (argv && (v = arg_after(argc, argv, L"--offscreen")) != NULL) {   /* what the rescue would move */
        open_log(v);
        settings_load(&g_set);
        rescue_report();
        CloseHandle(g_log);
        return 0;
    }
    if (argv && (v = arg_after(argc, argv, L"--media")) != NULL) {
        open_log(v);
        Drive d[MAX_DRIVES];
        int n = media_list(d, MAX_DRIVES);
        trace("found %d removable drive(s)", n);
        for (int i = 0; i < n; i++)
            trace("  %s %lu: [%ls] %ls, %llu bytes%s  %ls", d[i].floppy ? "floppy" : "disk", d[i].devNum, d[i].letters,
                  d[i].product, d[i].bytes, d[i].removable ? ", removable media" : "", d[i].instance);   /* the label's dash isn't ASCII */
        CloseHandle(g_log);
        return 0;
    }
    if (argv && (v = arg_after(argc, argv, L"--desktops")) != NULL) {   /* the desktops and the active window; moves nothing */
        open_log(v);
        CoInitializeEx(NULL, COINIT_APARTMENTTHREADED);
        GUID ids[DESKTOPS_MAX];
        wchar_t names[DESKTOPS_MAX][64], g[40], label[120];
        int n = desktops_list(ids, names, DESKTOPS_MAX);
        trace("%d desktop(s)", n);
        for (int i = 0; i < n; i++) {
            StringFromGUID2(&ids[i], g, 40);
            desktops_menu_label(i + 1, names[i], label, 120);
            trace("  %ls  %ls", label, g);
        }
        HWND w = GetForegroundWindow();
        DesktopState s;
        desktops_window_state(w, &s);
        StringFromGUID2(&s.desktop, g, 40);
        trace("active window %p: desktop %ls, can move %d, window on all %d, app on all %d (%ls)", (void *)w, g, s.canMove,
              s.windowPinned, s.appPinned, s.appId);
        CloseHandle(g_log);
        return 0;
    }
    if (argv && (v = arg_after(argc, argv, L"--agents")) != NULL) {   /* the images and their terminals; moves nothing */
        open_log(v);
        CoInitializeEx(NULL, COINIT_APARTMENTTHREADED);
        AgentImage a[MAX_AGENT_IMAGES];
        int n = agents_list(a, MAX_AGENT_IMAGES);
        trace("%d LabWare image(s)", n);
        for (int i = 0; i < n; i++) {
            wchar_t d[300];
            agents_describe(&a[i], d, ARRAYSIZE(d));
            trace("  %ls", d);
        }
        CloseHandle(g_log);
        return 0;
    }
    if (argv && (v = arg_after(argc, argv, L"--tidy")) != NULL) {   /* what a desktop tidy would file; moves nothing */
        open_log(v);
        CoInitializeEx(NULL, COINIT_APARTMENTTHREADED);
        TidyResult r;
        tidy_run(NULL, TRUE, &r);
        CloseHandle(g_log);
        return 0;
    }
    if (argv && (v = arg_after(argc, argv, L"--tray")) != NULL) {   /* what the Tray icons jig would set; sets nothing */
        open_log(v);
        settings_load(&g_set);
        if (!g_set.trayShowNew && !g_set.traySecurity) { trace("tray icons: all off in settings; checking as if Show new were on"); g_set.trayShowNew = 1; }
        trace("tray icons: %d record(s) would change", trayicons_sweep(FALSE));
        CloseHandle(g_log);
        return 0;
    }
    if (argv && (v = arg_after(argc, argv, L"--downloads")) != NULL) {   /* a Downloads jump list entry */
        int c = downloads_command_id(v);
        HWND w = FindWindowW(L"JigRackTrayWindow", NULL);
        if (c < 0 || !w) return 1;
        DWORD pid = 0;
        GetWindowThreadProcessId(w, &pid);
        AllowSetForegroundWindow(pid);                      /* so it can bring up Explorer or Settings */
        PostMessageW(w, WM_DL_COMMAND, (WPARAM)c, 0);
        return 0;
    }
    if (argv && has_arg(argc, argv, L"--exit")) {          /* close the running copy cleanly (for upgrades) */
        HWND w = FindWindowW(L"JigRackTrayWindow", NULL);
        if (!w) return 0;
        DWORD pid = 0;
        GetWindowThreadProcessId(w, &pid);
        HANDLE p = OpenProcess(SYNCHRONIZE, FALSE, pid);
        PostMessageW(w, WM_CLOSE, 0, 0);
        DWORD r = p ? WaitForSingleObject(p, 10000) : WAIT_FAILED;
        if (p) CloseHandle(p);
        return r == WAIT_OBJECT_0 ? 0 : 1;
    }
    if (!icons_startup()) return 1;
    if (argv && has_arg(argc, argv, L"--demo-countdown")) {
        settings_load(&g_set);
        hotcorner_init(inst, NULL);
        hotcorner_demo_countdown();
        return 0;
    }
    if (argv && (v = arg_after(argc, argv, L"--preview")) != NULL) {
        icons_write_previews(v);
        hotcorner_write_previews(v);
        downloads_write_preview(v);
        return 0;
    }
    if (argv && (v = arg_after(argc, argv, L"--write-ico")) != NULL) return icons_write_ico(v) ? 0 : 1;
    if (argv && (v = arg_after(argc, argv, L"--snap-settings")) != NULL) {
        wchar_t log[MAX_PATH];
        swprintf_s(log, MAX_PATH, L"%s\\snap.log", v);
        open_log(log);
        settings_load(&g_set);
        int r = settings_window_snapshots(inst, v);
        CloseHandle(g_log);
        return r;
    }

    HANDLE mutex = CreateMutexW(NULL, TRUE, L"Local\\JigRack");
    if (GetLastError() == ERROR_ALREADY_EXISTS) return 0;
    wchar_t logpath[MAX_PATH];
    DWORD len = GetModuleFileNameW(NULL, logpath, MAX_PATH);
    while (len && logpath[len - 1] != L'\\') len--;
    logpath[len] = 0;
    wcscat_s(logpath, MAX_PATH, L"jigrack.log");
    open_log(logpath);
    trace("Jig Rack " JR_VERSION_STR " started");
    OleInitialize(NULL);                                    /* the Downloads panel: drag and drop, shell items */
    settings_load(&g_set);
    g_taskbarCreated = RegisterWindowMessageW(L"TaskbarCreated");
    WNDCLASSW wc = {0};
    wc.lpfnWndProc = wndproc;
    wc.hInstance = inst;
    wc.lpszClassName = L"JigRackTrayWindow";
    RegisterClassW(&wc);
    /* A hidden top-level tool window, not a message-only one: only top-level windows receive the TaskbarCreated
       broadcast, which is how the icon comes back after Explorer restarts. Never shown, not on the taskbar. */
    HWND hwnd = CreateWindowExW(WS_EX_TOOLWINDOW, wc.lpszClassName, APP_NAME, WS_POPUP, 0, 0, 0, 0,
                                NULL, NULL, inst, NULL);
    if (!hwnd) return 1;
    MSG m;
    while (GetMessageW(&m, NULL, 0, 0) > 0) {
        HWND dlg = settings_window();
        if (dlg && IsDialogMessageW(dlg, &m)) continue;
        if (downloads_is_message(&m)) continue;
        TranslateMessage(&m);
        DispatchMessageW(&m);
    }
    if (mutex) { ReleaseMutex(mutex); CloseHandle(mutex); }
    return 0;
}
