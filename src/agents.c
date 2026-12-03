/* Jig Rack -- agent desktops: keep each LabWare image's windows on the virtual desktop of the terminal whose
 * Claude Code agent is driving it, so an agent working on desktop 2 doesn't pop windows up on desktop 1.
 * Copyright (C) 2026 Jon Raiford. GPL-3.0-or-later; see LICENSE.
 *
 * Two halves:
 *   - Pairing: "JigRack.exe --pair" runs as a Claude Code PreToolUse hook on the aiapi tools. It reads the hook's
 *     JSON from stdin, works out which image the call is for (the tool's client or port argument, else AIAPI_CLIENT
 *     or AIAPI_PORT, else the only running image) and which terminal window that claude session runs in (attached to
 *     claude's console: Windows Terminal owns its pseudo-console window; a classic console is its own window), writes
 *     both to %LOCALAPPDATA%\Jig Rack\agents.ini and tells the running copy. The most recent session to use an image
 *     owns it. It never blocks or fails the tool call: no output, exit code 0.
 *   - Following, in the running copy: the images come from AIApi's registry (%LOCALAPPDATA%\LabWare\AIApi\<pid>.json)
 *     and the pairings, and are remembered while their process lives (AIApi drops its entry while its listener is
 *     down). A window of a paired image that shows up, or sits, on a desktop other than its terminal's is moved there.
 *     A WinEvent hook catches new windows at once; a timer (only while an image has a live terminal) catches a
 *     terminal moved to another desktop.
 */
#define COBJMACROS
#include "jigrack.h"
#include <shobjidl.h>
#include <shlobj.h>
#include <tlhelp32.h>
#include <stdlib.h>
#pragma comment(lib, "ole32.lib")
#pragma comment(lib, "shell32.lib")

#define AGENTS_TICK_MS 500

static HWND g_owner;
static HWINEVENTHOOK g_hook;
static AgentImage g_imgs[MAX_AGENT_IMAGES];
static int g_nimg;
static DWORD g_lastScan;
static int g_liveTerms;                       /* paired terminals still open */
static HWND g_gaveUp[64];                     /* windows Explorer wouldn't move: not tried again */
static int g_ngaveUp;
static IVirtualDesktopManager *g_vdm;

/* ---------------------------------------------------------------- small JSON reading ------------------------- */
/* Just enough for the hook's input and AIApi's registry files: the value of "key" (a string or a number) after
   *from. Keys inside string values are skipped because they're preceded by a backslash. */
static const char *json_find(const char *json, const char *key)
{
    char pat[64];
    sprintf_s(pat, sizeof pat, "\"%s\"", key);
    for (const char *p = strstr(json, pat); p; p = strstr(p + 1, pat)) {
        if (p > json && p[-1] == '\\') continue;
        const char *q = p + strlen(pat);
        while (*q == ' ' || *q == '\t' || *q == '\r' || *q == '\n') q++;
        if (*q != ':') continue;
        q++;
        while (*q == ' ' || *q == '\t' || *q == '\r' || *q == '\n') q++;
        return q;
    }
    return NULL;
}

BOOL agents_json_str(const char *json, const char *key, wchar_t *out, int cch)
{
    out[0] = 0;
    const char *v = json_find(json, key);
    if (!v) return FALSE;
    char buf[512];
    int n = 0;
    if (*v == '"') {
        for (v++; *v && *v != '"' && n < (int)sizeof buf - 1; v++) {
            if (*v == '\\' && v[1]) v++;
            buf[n++] = *v;
        }
    } else {                                                  /* a number given where a name was expected */
        while ((*v == '-' || (*v >= '0' && *v <= '9')) && n < (int)sizeof buf - 1) buf[n++] = *v++;
    }
    buf[n] = 0;
    if (!n || !strcmp(buf, "null")) return FALSE;
    MultiByteToWideChar(CP_UTF8, 0, buf, -1, out, cch);
    return TRUE;
}

long agents_json_num(const char *json, const char *key, long dflt)
{
    const char *v = json_find(json, key);
    if (!v) return dflt;
    if (*v == '"') v++;                                       /* "1236" */
    if (*v != '-' && (*v < '0' || *v > '9')) return dflt;
    return strtol(v, NULL, 10);
}

/* ---------------------------------------------------------------- files ------------------------------------- */

static void local_path(const wchar_t *rel, wchar_t *out, int cch)
{
    PWSTR base = NULL;
    out[0] = 0;
    if (SHGetKnownFolderPath(&FOLDERID_LocalAppData, 0, NULL, &base) == S_OK) {
        swprintf_s(out, cch, L"%s\\%s", base, rel);
        CoTaskMemFree(base);
    }
}

static wchar_t g_pairsFile[MAX_PATH];
void agents_use_pairs_file(const wchar_t *path) { wcsncpy_s(g_pairsFile, MAX_PATH, path, _TRUNCATE); }
static const wchar_t *pairs_file(void)
{
    if (!g_pairsFile[0]) local_path(L"Jig Rack\\agents.ini", g_pairsFile, MAX_PATH);
    return g_pairsFile;
}

static wchar_t g_registry[MAX_PATH];
void agents_use_registry(const wchar_t *dir) { wcsncpy_s(g_registry, MAX_PATH, dir, _TRUNCATE); }
static const wchar_t *registry_dir(void)
{
    if (!g_registry[0]) {
        wchar_t env[MAX_PATH];
        if (GetEnvironmentVariableW(L"AIAPI_REGISTRY", env, MAX_PATH)) wcscpy_s(g_registry, MAX_PATH, env);
        else local_path(L"LabWare\\AIApi", g_registry, MAX_PATH);
    }
    return g_registry;
}

static char *read_file(const wchar_t *path, DWORD max)
{
    HANDLE h = CreateFileW(path, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, NULL, OPEN_EXISTING, 0, NULL);
    if (h == INVALID_HANDLE_VALUE) return NULL;
    DWORD size = GetFileSize(h, NULL), got = 0;
    char *buf = NULL;
    if (size != INVALID_FILE_SIZE && size < max && (buf = HeapAlloc(GetProcessHeap(), 0, size + 1)) != NULL) {
        if (!ReadFile(h, buf, size, &got, NULL)) got = 0;
        buf[got] = 0;
    }
    CloseHandle(h);
    return buf;
}

/* When the process started, to tell a live image from a later process that got its pid. */
static BOOL process_started(DWORD pid, FILETIME *out)
{
    HANDLE p = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
    if (!p) return FALSE;
    FILETIME c, e, k, u;
    DWORD code = 0;
    BOOL ok = GetProcessTimes(p, &c, &e, &k, &u) && GetExitCodeProcess(p, &code) && code == STILL_ACTIVE;
    CloseHandle(p);
    if (ok) *out = c;
    return ok;
}

/* The running images AIApi lists: client and pid (and port). */
int agents_registry(AgentImage *out, int max)
{
    wchar_t pat[MAX_PATH], file[MAX_PATH];
    swprintf_s(pat, MAX_PATH, L"%s\\*.json", registry_dir());
    WIN32_FIND_DATAW fd;
    HANDLE f = FindFirstFileW(pat, &fd);
    int n = 0;
    if (f == INVALID_HANDLE_VALUE) return 0;
    do {
        swprintf_s(file, MAX_PATH, L"%s\\%s", registry_dir(), fd.cFileName);
        char *json = read_file(file, 64 * 1024);
        if (!json) continue;
        AgentImage a;
        ZeroMemory(&a, sizeof a);
        a.pid = (DWORD)agents_json_num(json, "pid", 0);
        a.port = (int)agents_json_num(json, "port", 0);
        if (agents_json_str(json, "client", a.client, ARRAYSIZE(a.client)) && a.pid && process_started(a.pid, &a.started)
                && n < max)
            out[n++] = a;
        HeapFree(GetProcessHeap(), 0, json);
    } while (FindNextFileW(f, &fd));
    FindClose(f);
    return n;
}

/* ---------------------------------------------------------------- pairing (--pair) -------------------------- */

/* Which image a tool call is for: its client or port argument, else AIAPI_CLIENT or AIAPI_PORT, else the only one
   running. Empty if it can't tell. */
void agents_resolve(const char *hookJson, const AgentImage *imgs, int n, wchar_t *client, int cch, DWORD *pid)
{
    client[0] = 0;
    *pid = 0;
    const char *in = hookJson ? json_find(hookJson, "tool_input") : NULL;
    wchar_t v[128];
    long port = 0;
    if (in && agents_json_str(in, "client", v, ARRAYSIZE(v))) wcscpy_s(client, cch, v);
    else if (in && (port = agents_json_num(in, "port", 0)) > 0) ;
    else if (GetEnvironmentVariableW(L"AIAPI_CLIENT", v, ARRAYSIZE(v)) && v[0]) wcscpy_s(client, cch, v);
    else if (GetEnvironmentVariableW(L"AIAPI_PORT", v, ARRAYSIZE(v)) && v[0]) port = wcstol(v, NULL, 10);
    else if (n == 1) wcscpy_s(client, cch, imgs[0].client);
    for (int i = 0; i < n; i++) {
        if (port && imgs[i].port == port) wcscpy_s(client, cch, imgs[i].client);
        if (client[0] && !_wcsicmp(imgs[i].client, client)) { *pid = imgs[i].pid; break; }
    }
}

/* The nearest claude.exe above this process. */
static DWORD claude_ancestor(void)
{
    wchar_t test[32];
    if (GetEnvironmentVariableW(L"JIGRACK_TEST_CLAUDE_PID", test, 32)) return wcstoul(test, NULL, 10);   /* tests only */
    HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    if (snap == INVALID_HANDLE_VALUE) return 0;
    static PROCESSENTRY32W all[2048];
    int n = 0;
    PROCESSENTRY32W e = { sizeof e };
    if (Process32FirstW(snap, &e)) do { if (n < 2048) all[n++] = e; } while (Process32NextW(snap, &e));
    CloseHandle(snap);
    DWORD pid = GetCurrentProcessId();
    for (int hop = 0; hop < 16; hop++) {
        DWORD parent = 0;
        for (int i = 0; i < n; i++) if (all[i].th32ProcessID == pid) { parent = all[i].th32ParentProcessID; break; }
        if (!parent) return 0;
        pid = parent;
        for (int i = 0; i < n; i++)
            if (all[i].th32ProcessID == pid && !_wcsicmp(all[i].szExeFile, L"claude.exe")) return pid;
    }
    return 0;
}

/* The window of the terminal claude runs in: Windows Terminal owns the hidden pseudo-console window; a classic
   console window is the terminal itself. NULL for a session with no terminal (the Claude desktop app). */
static HWND terminal_of(DWORD claudePid)
{
    FreeConsole();
    if (!AttachConsole(claudePid)) return NULL;
    HWND con = GetConsoleWindow();
    FreeConsole();
    if (!con) return NULL;
    HWND owner = GetWindow(con, GW_OWNER);
    if (owner) return owner;
    return IsWindowVisible(con) ? con : NULL;
}

int agents_pair_main(void)
{
    char *json = NULL;
    HANDLE in = GetStdHandle(STD_INPUT_HANDLE);
    if (in && in != INVALID_HANDLE_VALUE) {
        DWORD cap = 1 << 20, len = 0, got;
        json = HeapAlloc(GetProcessHeap(), 0, cap + 1);
        while (json && len < cap && ReadFile(in, json + len, cap - len, &got, NULL) && got) len += got;
        if (json) json[len] = 0;
    }
    AgentImage imgs[MAX_AGENT_IMAGES];
    int n = agents_registry(imgs, MAX_AGENT_IMAGES);
    wchar_t client[64];
    DWORD imagePid = 0;
    agents_resolve(json, imgs, n, client, ARRAYSIZE(client), &imagePid);
    if (json) HeapFree(GetProcessHeap(), 0, json);
    if (!client[0]) return 0;
    DWORD claude = claude_ancestor();
    HWND term = claude ? terminal_of(claude) : NULL;
    if (!term) return 0;

    wchar_t v[32], old[32];
    swprintf_s(v, 32, L"%llu", (unsigned long long)(ULONG_PTR)term);
    GetPrivateProfileStringW(client, L"Terminal", L"", old, 32, pairs_file());
    wchar_t dir[MAX_PATH];
    wcscpy_s(dir, MAX_PATH, pairs_file());
    wchar_t *slash = wcsrchr(dir, L'\\');
    if (slash) { *slash = 0; SHCreateDirectoryExW(NULL, dir, NULL); }
    WritePrivateProfileStringW(client, L"Terminal", v, pairs_file());
    swprintf_s(v, 32, L"%lu", claude);
    WritePrivateProfileStringW(client, L"Claude", v, pairs_file());
    if (imagePid) { swprintf_s(v, 32, L"%lu", imagePid); WritePrivateProfileStringW(client, L"ImagePid", v, pairs_file()); }
    WritePrivateProfileStringW(NULL, NULL, NULL, pairs_file());
    if (wcscmp(old, v)) {                                     /* tell the running copy (a no-op if it isn't running) */
        HWND w = FindWindowW(L"JigRackTrayWindow", NULL);
        if (w) PostMessageW(w, WM_AGENTS, 0, 0);
    }
    return 0;
}

/* ---------------------------------------------------------------- following -------------------------------- */

static AgentImage *image_by_client(const wchar_t *client)
{
    for (int i = 0; i < g_nimg; i++) if (!_wcsicmp(g_imgs[i].client, client)) return &g_imgs[i];
    return NULL;
}

static AgentImage *remember(const wchar_t *client, DWORD pid)
{
    FILETIME started;
    if (!pid || !process_started(pid, &started)) return NULL;
    AgentImage *a = image_by_client(client);
    if (!a) {
        if (g_nimg >= MAX_AGENT_IMAGES) return NULL;
        a = &g_imgs[g_nimg++];
        ZeroMemory(a, sizeof *a);
        wcsncpy_s(a->client, ARRAYSIZE(a->client), client, _TRUNCATE);
    }
    if (a->pid != pid) trace("agents: image %ls is pid %lu", client, pid);
    a->pid = pid;
    a->started = started;
    return a;
}

/* The images and their terminals, again: from AIApi's registry, the pairings, and what's still alive. */
void agents_scan(void)
{
    g_lastScan = GetTickCount();
    AgentImage reg[MAX_AGENT_IMAGES];
    int n = agents_registry(reg, MAX_AGENT_IMAGES);
    for (int i = 0; i < n; i++) { AgentImage *a = remember(reg[i].client, reg[i].pid); if (a) a->port = reg[i].port; }

    wchar_t names[4096];
    DWORD len = GetPrivateProfileSectionNamesW(names, ARRAYSIZE(names), pairs_file());
    HWND before[MAX_AGENT_IMAGES];
    for (int i = 0; i < g_nimg; i++) { before[i] = g_imgs[i].term; g_imgs[i].term = NULL; }
    for (int i = g_nimg; i < MAX_AGENT_IMAGES; i++) before[i] = NULL;
    for (const wchar_t *s = names; len && *s; s += wcslen(s) + 1) {
        wchar_t v[32];
        GetPrivateProfileStringW(s, L"Terminal", L"", v, 32, pairs_file());
        HWND term = (HWND)(ULONG_PTR)_wcstoui64(v, NULL, 10);
        AgentImage *a = image_by_client(s);
        if (!a) a = remember(s, GetPrivateProfileIntW(s, L"ImagePid", 0, pairs_file()));
        if (!a) continue;
        if (term && IsWindow(term)) {
            wchar_t title[80];
            GetWindowTextW(term, title, ARRAYSIZE(title));
            if (before[a - g_imgs] != term) trace("agents: %ls follows terminal %p \"%ls\"", s, (void *)term, title);
            a->term = term;
            a->claude = GetPrivateProfileIntW(s, L"Claude", 0, pairs_file());
        }
    }
    g_liveTerms = 0;                                          /* a terminal open, even if its image isn't (yet) */
    for (const wchar_t *s = names; len && *s; s += wcslen(s) + 1) {
        wchar_t v[32];
        GetPrivateProfileStringW(s, L"Terminal", L"", v, 32, pairs_file());
        HWND term = (HWND)(ULONG_PTR)_wcstoui64(v, NULL, 10);
        if (term && IsWindow(term)) g_liveTerms++;
    }
    for (int i = 0; i < g_nimg; ) {                          /* gone, or the pid belongs to another process now */
        FILETIME now;
        if (process_started(g_imgs[i].pid, &now) && !CompareFileTime(&now, &g_imgs[i].started)) { i++; continue; }
        trace("agents: image %ls (pid %lu) has exited", g_imgs[i].client, g_imgs[i].pid);
        g_imgs[i] = g_imgs[--g_nimg];
    }
}

static BOOL window_desktop(HWND w, GUID *out)
{
    if (!g_vdm && FAILED(CoCreateInstance(&CLSID_VirtualDesktopManager, NULL, CLSCTX_ALL, &IID_IVirtualDesktopManager,
                                          (void **)&g_vdm))) { g_vdm = NULL; return FALSE; }
    HRESULT hr = IVirtualDesktopManager_GetWindowDesktopId(g_vdm, w, out);
    if (hr == RPC_E_DISCONNECTED || hr == RPC_S_SERVER_UNAVAILABLE) {   /* Explorer restarted */
        IVirtualDesktopManager_Release(g_vdm);
        g_vdm = NULL;
    }
    return SUCCEEDED(hr) && !IsEqualGUID(out, &GUID_NULL);
}

typedef struct { DWORD pid; HWND found[64]; int n; } WinCtx;
static BOOL CALLBACK windows_of(HWND w, LPARAM lp)
{
    WinCtx *c = (WinCtx *)lp;
    DWORD pid = 0;
    GetWindowThreadProcessId(w, &pid);
    if (pid == c->pid && IsWindowVisible(w) && c->n < 64) c->found[c->n++] = w;
    return TRUE;
}

static BOOL gave_up(HWND w)
{
    for (int i = 0; i < g_ngaveUp; i++) if (g_gaveUp[i] == w) return TRUE;
    return FALSE;
}

/* Move every window of each paired image that isn't on its terminal's desktop. */
void agents_tick(void)
{
    if (!g_set.agentsOn) return;
    if (GetTickCount() - g_lastScan > 5000) agents_scan();
    for (int i = 0; i < g_nimg; i++) {
        AgentImage *a = &g_imgs[i];
        GUID target, d;
        if (!a->term || !IsWindow(a->term) || !window_desktop(a->term, &target)) continue;
        WinCtx c = { a->pid };
        EnumWindows(windows_of, (LPARAM)&c);
        for (int k = 0; k < c.n; k++) {
            HWND w = c.found[k];
            if (gave_up(w) || !window_desktop(w, &d) || IsEqualGUID(&d, &target)) continue;
            wchar_t title[120];
            GetWindowTextW(w, title, ARRAYSIZE(title));
            if (desktops_move_window(w, &target)) trace("agents: %ls: moved \"%ls\" to its terminal's desktop", a->client, title);
            else if (g_ngaveUp < (int)ARRAYSIZE(g_gaveUp)) {
                trace("agents: %ls: can't move \"%ls\"; leaving it", a->client, title);
                g_gaveUp[g_ngaveUp++] = w;
            }
        }
    }
    if (g_ngaveUp == (int)ARRAYSIZE(g_gaveUp)) g_ngaveUp = 0;          /* old handles: start over */
    if (!g_liveTerms) KillTimer(g_owner, TIMER_AGENTS);                /* back on at the next pairing */
}

/* TIMER_AGENTS_SOON: a window just showed. */
void agents_soon(void)
{
    KillTimer(g_owner, TIMER_AGENTS_SOON);
    if (GetTickCount() - g_lastScan > 1000) agents_scan();
    agents_tick();
}

/* A window was shown: if it's an image's, look at once (Explorer needs a moment to know the window). */
static void CALLBACK on_show(HWINEVENTHOOK hook, DWORD ev, HWND w, LONG obj, LONG child, DWORD thread, DWORD time)
{
    (void)hook; (void)ev; (void)child; (void)thread; (void)time;
    if (obj != OBJID_WINDOW || !w || GetAncestor(w, GA_ROOT) != w) return;
    if (!g_liveTerms) return;
    DWORD pid = 0;
    GetWindowThreadProcessId(w, &pid);
    BOOL known = FALSE;
    for (int i = 0; i < g_nimg; i++) if (g_imgs[i].pid == pid) known = TRUE;
    /* A known image's window, or maybe a restarted image's first one (its registry entry may be new). */
    if (known || GetTickCount() - g_lastScan > 1000) SetTimer(g_owner, TIMER_AGENTS_SOON, 150, NULL);
}

void agents_init(HWND owner)
{
    g_owner = owner;
}

/* g_set.agentsOn changed, or a pairing did. */
void agents_apply(void)
{
    BOOL on = g_set.agentsOn;
    if (on) agents_scan();
    BOOL any = g_liveTerms > 0;
    if (on && !g_hook) g_hook = SetWinEventHook(EVENT_OBJECT_SHOW, EVENT_OBJECT_SHOW, NULL, on_show, 0, 0,
                                                WINEVENT_OUTOFCONTEXT | WINEVENT_SKIPOWNPROCESS);
    if (!on && g_hook) { UnhookWinEvent(g_hook); g_hook = NULL; }
    if (on && any) { SetTimer(g_owner, TIMER_AGENTS, AGENTS_TICK_MS, NULL); agents_tick(); }
    else KillTimer(g_owner, TIMER_AGENTS);
}

void agents_stop(void)
{
    if (g_hook) { UnhookWinEvent(g_hook); g_hook = NULL; }
    KillTimer(g_owner, TIMER_AGENTS);
    if (g_vdm) { IVirtualDesktopManager_Release(g_vdm); g_vdm = NULL; }
}

int agents_list(AgentImage *out, int max)
{
    if (!g_owner) agents_scan();                              /* diagnostics: nothing has scanned yet */
    int n = g_nimg < max ? g_nimg : max;
    memcpy(out, g_imgs, n * sizeof *out);
    return n;
}

/* "BaseLabWare8 (pid 33716): its terminal "W123 work item" is on Desktop 2" */
void agents_describe(const AgentImage *a, wchar_t *out, int cch)
{
    if (!a->term) { swprintf_s(out, cch, L"%s (pid %lu): no agent terminal yet", a->client, a->pid); return; }
    wchar_t title[80], where[80] = L"another desktop";
    GetWindowTextW(a->term, title, ARRAYSIZE(title));
    GUID d, ids[DESKTOPS_MAX];
    wchar_t names[DESKTOPS_MAX][64];
    if (window_desktop(a->term, &d)) {
        int n = desktops_list(ids, names, DESKTOPS_MAX);
        for (int i = 0; i < n; i++)
            if (IsEqualGUID(&ids[i], &d)) {
                if (names[i][0]) wcscpy_s(where, ARRAYSIZE(where), names[i]);
                else swprintf_s(where, ARRAYSIZE(where), L"Desktop %d", i + 1);
            }
    }
    swprintf_s(out, cch, L"%s (pid %lu): with \"%s\" on %s", a->client, a->pid, title, where);
}

/* The hook entry for Claude Code's settings.json, pointing at this exe. */
void agents_hook_json(wchar_t *out, int cch)
{
    wchar_t exe[MAX_PATH];
    GetModuleFileNameW(NULL, exe, MAX_PATH);
    for (wchar_t *p = exe; *p; p++) if (*p == L'\\') *p = L'/';
    swprintf_s(out, cch,
        L"\"hooks\": {\r\n  \"PreToolUse\": [\r\n    {\r\n      \"matcher\": \"mcp__.*aiapi.*\",\r\n"
        L"      \"hooks\": [ { \"type\": \"command\", \"command\": \"\\\"%s\\\" --pair\", \"timeout\": 5 } ]\r\n"
        L"    }\r\n  ]\r\n}", exe);
}
