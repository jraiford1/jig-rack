/* Jig Rack -- the Tray icons jig.
 * Copyright (C) 2026 Jon Raiford. GPL-3.0-or-later; see LICENSE.
 *
 * Windows 11 hides a new app's tray icon behind the ^ until it's turned on in Settings, so a program can run
 * unnoticed. Two switches, each on its own:
 *   - Show new apps' tray icons: an icon Windows hasn't been told about is turned on.
 *   - Security alert: Windows Security's own shield is shown only while Windows Security reports a problem
 *     (antivirus, firewall, updates...), and hidden while all is well. Jig Rack draws no icon of its own.
 * To hide an icon, turn it off in Windows' own Other system tray icons (with Hidden icon menu off it's gone);
 * Jig Rack leaves those choices alone.
 *
 * Windows keeps one record per tray icon in HKCU\Control Panel\NotifyIconSettings\<id>: ExecutablePath and
 * IsPromoted (1 shown, 0 hidden; missing: not decided, so hidden). Explorer watches those records and applies a
 * change at once; Windows' Settings page does nothing more than write them. Jig Rack never deletes a record.
 *
 * What it watches: the records (Windows' registry change notification, so a new app's icon is set as soon as
 * Explorer writes its record) and Windows Security's status (its own change notification, and once a minute besides,
 * since a status Windows reports wrongly at sign-in may never be followed by a change notice). */
#include "jigrack.h"
#include <shlwapi.h>
#include <wscapi.h>
#pragma comment(lib, "shlwapi.lib")
#pragma comment(lib, "advapi32.lib")
#pragma comment(lib, "wscapi.lib")

#define ICONS_KEY L"Control Panel\\NotifyIconSettings"
#define SHIELD_EXE L"SecurityHealthSystray.exe"

/* ---------------------------------------------------------------- the rules ----------------------------------- */

static BOOL is_shield(const wchar_t *exePath)
{
    return !_wcsicmp(PathFindFileNameW(exePath), SHIELD_EXE);
}

int trayicons_want(const wchar_t *exePath, int current, BOOL showNew, BOOL security, BOOL problem)
{
    if (security && is_shield(exePath)) return current == (problem != 0) ? -1 : problem != 0;
    return showNew && current < 0 ? 1 : -1;                         /* only undecided ones: Windows' choices stay */
}

/* Every record: calls fn with the record's key open for reading and writing. */
typedef void (*RecordFn)(HKEY k, const wchar_t *exe, int current, void *ctx);

static void each_record(RecordFn fn, void *ctx)
{
    HKEY root;
    if (RegOpenKeyExW(HKEY_CURRENT_USER, ICONS_KEY, 0, KEY_READ, &root)) return;
    wchar_t name[64];
    for (DWORD i = 0;; i++) {
        DWORD cch = ARRAYSIZE(name);
        if (RegEnumKeyExW(root, i, name, &cch, NULL, NULL, NULL, NULL)) break;
        HKEY k;
        if (RegOpenKeyExW(root, name, 0, KEY_READ | KEY_SET_VALUE, &k)) continue;
        wchar_t exe[MAX_PATH * 2] = L"";
        DWORD size = sizeof exe, v = 0, vsize = sizeof v;
        RegGetValueW(k, NULL, L"ExecutablePath", RRF_RT_REG_SZ, NULL, exe, &size);
        int current = RegGetValueW(k, NULL, L"IsPromoted", RRF_RT_REG_DWORD, NULL, &v, &vsize) ? -1 : v != 0;
        if (exe[0]) fn(k, exe, current, ctx);
        RegCloseKey(k);
    }
    RegCloseKey(root);
}

static BOOL set_promoted(HKEY k, const wchar_t *exe, DWORD v, BOOL write)
{
    if (write && RegSetValueExW(k, L"IsPromoted", 0, REG_DWORD, (const BYTE *)&v, sizeof v)) return FALSE;
    trace("tray icons: %s %ls (%s)", v ? "show" : "hide", PathFindFileNameW(exe), write ? "set" : "would set");
    return TRUE;
}

static BOOL g_problem;                                              /* Windows Security reported a problem */

typedef struct { BOOL write; int changed; } SweepCtx;

static void sweep_one(HKEY k, const wchar_t *exe, int current, void *p)
{
    SweepCtx *c = p;
    int want = trayicons_want(exe, current, g_set.trayShowNew, g_set.traySecurity, g_problem);
    if (want >= 0 && set_promoted(k, exe, (DWORD)want, c->write)) c->changed++;
}

int trayicons_sweep(BOOL write)
{
    SweepCtx c = { write, 0 };
    if (g_set.trayShowNew || g_set.traySecurity) each_record(sweep_one, &c);
    return c.changed;
}

/* Security alert turned off: Windows Security's shield back on. */
static void shield_on(HKEY k, const wchar_t *exe, int current, void *p)
{
    (void)p;
    if (current != 1 && is_shield(exe)) set_promoted(k, exe, 1, TRUE);
}

void trayicons_shield_back(void)
{
    each_record(shield_on, NULL);
}

/* ---------------------------------------------------------------- watching ------------------------------------ */

static HWND g_notify;
static HANDLE g_stop, g_thread;
static HANDLE g_wsc;

static DWORD WINAPI watch_thread(void *unused)
{
    (void)unused;
    HKEY k;
    if (RegOpenKeyExW(HKEY_CURRENT_USER, ICONS_KEY, 0, KEY_NOTIFY, &k)) return 0;
    HANDLE ev = CreateEventW(NULL, FALSE, FALSE, NULL);
    for (;;) {
        if (RegNotifyChangeKeyValue(k, TRUE, REG_NOTIFY_CHANGE_NAME | REG_NOTIFY_CHANGE_LAST_SET, ev, TRUE)) break;
        HANDLE hs[2] = { ev, g_stop };
        if (WaitForMultipleObjects(2, hs, FALSE, INFINITE) != WAIT_OBJECT_0) break;
        Sleep(250);                                                   /* a burst of writes: once for all of them */
        PostMessageW(g_notify, WM_TRAYICONS, 0, 0);
    }
    CloseHandle(ev);
    RegCloseKey(k);
    return 0;
}

static DWORD WINAPI security_changed(LPVOID unused)
{
    (void)unused;
    PostMessageW(g_notify, WM_SECURITY, 0, 0);
    return 0;
}

void trayicons_start(HWND notify)
{
    g_notify = notify;
    if (!g_stop) g_stop = CreateEventW(NULL, TRUE, FALSE, NULL);
    if (!g_thread) g_thread = CreateThread(NULL, 0, watch_thread, NULL, 0, NULL);
    if (!g_wsc) {
        HRESULT hr = WscRegisterForChanges(NULL, &g_wsc, security_changed, NULL);
        if (FAILED(hr)) { trace("tray icons: Windows Security's change notification: 0x%08lx", hr); g_wsc = NULL; }
    }
}

void trayicons_stop(void)
{
    if (g_stop) SetEvent(g_stop);
    if (g_thread) { WaitForSingleObject(g_thread, 2000); CloseHandle(g_thread); g_thread = NULL; }
    if (g_wsc) { WscUnRegisterChanges(g_wsc); g_wsc = NULL; }
}

/* ---------------------------------------------------------------- Windows Security ---------------------------- */

BOOL trayicons_security_problem(wchar_t *what, int cch)
{
    static const struct { DWORD p; const wchar_t *name; } ps[] = {
        { WSC_SECURITY_PROVIDER_ANTIVIRUS, L"antivirus" }, { WSC_SECURITY_PROVIDER_FIREWALL, L"firewall" },
        { WSC_SECURITY_PROVIDER_AUTOUPDATE_SETTINGS, L"updates" }, { WSC_SECURITY_PROVIDER_ANTISPYWARE, L"spyware protection" },
        { WSC_SECURITY_PROVIDER_INTERNET_SETTINGS, L"internet settings" },
        { WSC_SECURITY_PROVIDER_USER_ACCOUNT_CONTROL, L"User Account Control" }, { WSC_SECURITY_PROVIDER_SERVICE, L"Security Center" },
    };
    what[0] = 0;
    for (int i = 0; i < (int)ARRAYSIZE(ps); i++) {
        WSC_SECURITY_PROVIDER_HEALTH h = WSC_SECURITY_PROVIDER_HEALTH_GOOD;
        if (FAILED(WscGetSecurityProviderHealth(ps[i].p, &h))) continue;
        if (h != WSC_SECURITY_PROVIDER_HEALTH_POOR && h != WSC_SECURITY_PROVIDER_HEALTH_SNOOZE) continue;
        if (what[0]) wcscat_s(what, cch, L", ");
        wcscat_s(what, cch, ps[i].name);
    }
    return what[0] != 0;
}

/* The shield shown while Windows Security reports a problem, hidden while all is well. Logged when that changes. */
void security_refresh(void)
{
    static wchar_t last[160] = L"-";                                 /* "-": not checked yet */
    wchar_t what[160] = L"";
    if (!g_set.traySecurity) { g_problem = FALSE; wcscpy_s(last, ARRAYSIZE(last), L"-"); return; }
    g_problem = trayicons_security_problem(what, ARRAYSIZE(what));
    if (wcscmp(what, last)) {
        if (g_problem) trace("security: Windows Security: %ls need%s attention; its shield shown", what, wcschr(what, L',') ? "" : "s");
        else trace("security: all well; Windows Security's shield hidden");
        wcscpy_s(last, ARRAYSIZE(last), what);
    }
    trayicons_sweep(TRUE);
}
