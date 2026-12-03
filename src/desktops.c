/* Jig Rack -- virtual desktops: an app on all of them, and moving a window to another.
 * Copyright (C) 2026 Jon Raiford. GPL-3.0-or-later; see LICENSE.
 *
 * Task View's "Show windows from this app on all desktops", for the Workspace's apps; and the tray's "Move window to
 * desktop": click a window, then choose a desktop, or show it on all of them. Windows has no documented way
 * to do this: it's Explorer's own IVirtualDesktopPinnedApps, reached through the immersive shell, with the app named
 * by its app ID (AUMID), which Explorer's view of one of the app's windows gives. Those interfaces have been the same
 * from Windows 10 to 11 (checked on 26300); if a future Windows changes them, the calls fail and the log says so,
 * and nothing else is affected. Explorer itself remembers the setting for the app. */
#define COBJMACROS
#include "jigrack.h"
#include <servprov.h>
#include <shobjidl.h>
#include <objectarray.h>
#include <winstring.h>
#include <dwmapi.h>
#pragma comment(lib, "ole32.lib")
#pragma comment(lib, "runtimeobject.lib")
#pragma comment(lib, "dwmapi.lib")

static const CLSID CLSID_ImmersiveShell = { 0xC2F03A33, 0x21F5, 0x47FA, { 0xB4, 0xBB, 0x15, 0x63, 0x62, 0xA2, 0xF2, 0x39 } };
static const GUID SID_PinnedApps = { 0xB5A399E7, 0x1C87, 0x46B8, { 0x88, 0xE9, 0xFC, 0x57, 0x47, 0xB1, 0x71, 0xBD } };
static const IID IID_PinnedApps = { 0x4CE81583, 0x1E4C, 0x4632, { 0xA6, 0x21, 0x07, 0xA5, 0x35, 0x43, 0x14, 0x8F } };
static const IID IID_ViewCollection = { 0x1841C6D7, 0x4F9D, 0x42C0, { 0xAF, 0x41, 0x87, 0x47, 0x53, 0x8F, 0x10, 0xE5 } };
/* The desktops themselves: these two change between Windows builds (these are 24H2's, checked on 26300). */
static const GUID SID_DesktopManager = { 0xC5E0CDCA, 0x7B6E, 0x41B2, { 0x9F, 0xC4, 0xD9, 0x39, 0x75, 0xCC, 0x46, 0x7B } };
static const IID IID_DesktopManager = { 0x53F5CA0B, 0x158F, 0x4124, { 0x90, 0x0C, 0x05, 0x71, 0x58, 0x06, 0x0B, 0x27 } };
static const IID IID_Desktop = { 0x3F07F4BE, 0xB107, 0x441A, { 0xAF, 0x0F, 0x39, 0xD8, 0x25, 0x29, 0x07, 0x2C } };

/* The undocumented interfaces, by their vtable slots (0-2 are IUnknown's). */
typedef HRESULT (STDMETHODCALLTYPE *IsAppIdPinnedFn)(void *, LPCWSTR, BOOL *);   /* IVirtualDesktopPinnedApps 3 */
typedef HRESULT (STDMETHODCALLTYPE *AppIdFn)(void *, LPCWSTR);                  /* 4 PinAppID, 5 UnpinAppID */
typedef HRESULT (STDMETHODCALLTYPE *GetViewForHwndFn)(void *, HWND, void **);   /* IApplicationViewCollection 6 */
typedef HRESULT (STDMETHODCALLTYPE *GetAppUserModelIdFn)(void *, LPWSTR *);     /* IApplicationView 17 */
#define SLOT(p, i) ((*(void ***)(p))[i])
#define RELEASE(p) ((ULONG (STDMETHODCALLTYPE *)(void *))SLOT(p, 2))(p)

/* One of Explorer's services: the pinned apps, or the app views. Asked for each time: Explorer may have restarted. */
static void *shell_service(const GUID *sid, const IID *iid)
{
    IServiceProvider *sp = NULL;
    void *out = NULL;
    HRESULT hr = CoCreateInstance(&CLSID_ImmersiveShell, NULL, CLSCTX_LOCAL_SERVER, &IID_IServiceProvider, (void **)&sp);
    if (SUCCEEDED(hr)) {
        hr = IServiceProvider_QueryService(sp, sid, iid, &out);
        IServiceProvider_Release(sp);
    }
    if (FAILED(hr)) { trace("desktops: Explorer's virtual desktop service isn't available (0x%08lx)", hr); out = NULL; }
    return out;
}

BOOL desktops_app_id(HWND w, wchar_t *out, int cch)
{
    out[0] = 0;
    void *views = shell_service(&IID_ViewCollection, &IID_ViewCollection), *view = NULL;
    if (!views) return FALSE;
    HRESULT hr = ((GetViewForHwndFn)SLOT(views, 6))(views, w, &view);
    if (SUCCEEDED(hr) && view) {
        LPWSTR id = NULL;
        hr = ((GetAppUserModelIdFn)SLOT(view, 17))(view, &id);
        if (SUCCEEDED(hr) && id) wcsncpy_s(out, cch, id, _TRUNCATE);
        CoTaskMemFree(id);
        RELEASE(view);
    }
    RELEASE(views);
    if (!out[0]) trace("desktops: no app ID for window %p (0x%08lx)", (void *)w, hr);
    return out[0] != 0;
}

int desktops_app_pinned(const wchar_t *appId)
{
    void *pins = appId[0] ? shell_service(&SID_PinnedApps, &IID_PinnedApps) : NULL;
    if (!pins) return -1;
    BOOL on = FALSE;
    HRESULT hr = ((IsAppIdPinnedFn)SLOT(pins, 3))(pins, appId, &on);
    RELEASE(pins);
    return SUCCEEDED(hr) ? on != 0 : -1;
}

BOOL desktops_pin_app(const wchar_t *appId, BOOL on)
{
    int now = desktops_app_pinned(appId);
    if (now < 0) return FALSE;
    if (now == (on != 0)) return TRUE;
    void *pins = shell_service(&SID_PinnedApps, &IID_PinnedApps);
    if (!pins) return FALSE;
    HRESULT hr = ((AppIdFn)SLOT(pins, on ? 4 : 5))(pins, appId);
    RELEASE(pins);
    trace("desktops: %ls %s all desktops: 0x%08lx", appId, on ? "shown on" : "no longer on", hr);
    return SUCCEEDED(hr);
}

/* ---------------------------------------------------------------- the desktops -------------------------------- */

typedef HRESULT (STDMETHODCALLTYPE *ObjFn)(void *, void **);
typedef HRESULT (STDMETHODCALLTYPE *ViewBoolFn)(void *, void *, BOOL *);
typedef HRESULT (STDMETHODCALLTYPE *ViewFn)(void *, void *);
typedef HRESULT (STDMETHODCALLTYPE *MoveFn)(void *, void *, void *);
typedef HRESULT (STDMETHODCALLTYPE *GetIdFn)(void *, GUID *);
typedef HRESULT (STDMETHODCALLTYPE *GetNameFn)(void *, HSTRING *);
/* IVirtualDesktopManagerInternal: 4 MoveViewToDesktop, 5 CanViewMoveDesktops, 7 GetDesktops.
   IVirtualDesktop: 4 GetId, 5 GetName. IVirtualDesktopPinnedApps: 6 IsViewPinned, 7 PinView, 8 UnpinView. */

BOOL desktops_available(void)
{
    void *m = shell_service(&SID_DesktopManager, &IID_DesktopManager);
    if (m) RELEASE(m);
    return m != NULL;
}

/* "&2  Project Alpha": the menu text for desktop n (from 1); "Desktop n" when it has no name. */
void desktops_menu_label(int n, const wchar_t *name, wchar_t *out, int cch)
{
    wchar_t plain[80];
    if (name && name[0]) wcsncpy_s(plain, ARRAYSIZE(plain), name, _TRUNCATE);
    else swprintf_s(plain, ARRAYSIZE(plain), L"Desktop %d", n);
    int k = n < 10 ? swprintf_s(out, cch, L"&%d  ", n) : 0;
    for (const wchar_t *p = plain; *p && k < cch - 2; p++) {
        if (*p == L'&') out[k++] = L'&';
        out[k++] = *p;
    }
    out[k] = 0;
}

/* The desktops in Task View's order: their ids and names. The count, or -1. */
int desktops_list(GUID *ids, wchar_t (*names)[64], int max)
{
    void *m = shell_service(&SID_DesktopManager, &IID_DesktopManager);
    if (!m) return -1;
    IObjectArray *arr = NULL;
    UINT n = 0;
    HRESULT hr = ((ObjFn)SLOT(m, 7))(m, (void **)&arr);
    if (SUCCEEDED(hr) && arr) IObjectArray_GetCount(arr, &n);
    int got = 0;
    for (UINT i = 0; i < n && got < max; i++) {
        void *d = NULL;
        if (FAILED(IObjectArray_GetAt(arr, i, &IID_Desktop, &d)) || !d) continue;
        HSTRING h = NULL;
        ((GetIdFn)SLOT(d, 4))(d, &ids[got]);
        names[got][0] = 0;
        if (SUCCEEDED(((GetNameFn)SLOT(d, 5))(d, &h)) && h) {
            wcsncpy_s(names[got], 64, WindowsGetStringRawBuffer(h, NULL), _TRUNCATE);
            WindowsDeleteString(h);
        }
        RELEASE(d);
        got++;
    }
    if (arr) IObjectArray_Release(arr);
    RELEASE(m);
    if (FAILED(hr)) trace("desktops: can't list the desktops (0x%08lx)", hr);
    return SUCCEEDED(hr) ? got : -1;
}

static void *view_of(HWND w)
{
    void *views = shell_service(&IID_ViewCollection, &IID_ViewCollection), *view = NULL;
    if (!views) return NULL;
    HRESULT hr = ((GetViewForHwndFn)SLOT(views, 6))(views, w, &view);
    RELEASE(views);
    if (FAILED(hr)) { trace("desktops: Explorer has no view of window %p (0x%08lx)", (void *)w, hr); view = NULL; }
    return view;
}

void desktops_window_state(HWND w, DesktopState *s)
{
    ZeroMemory(s, sizeof *s);
    IVirtualDesktopManager *vdm = NULL;                               /* the documented part: which desktop it's on */
    if (SUCCEEDED(CoCreateInstance(&CLSID_VirtualDesktopManager, NULL, CLSCTX_ALL, &IID_IVirtualDesktopManager, (void **)&vdm))) {
        IVirtualDesktopManager_GetWindowDesktopId(vdm, w, &s->desktop);
        IVirtualDesktopManager_Release(vdm);
    }
    void *view = view_of(w);
    void *pins = view ? shell_service(&SID_PinnedApps, &IID_PinnedApps) : NULL;
    void *m = view ? shell_service(&SID_DesktopManager, &IID_DesktopManager) : NULL;
    BOOL b = FALSE;
    if (m && SUCCEEDED(((ViewBoolFn)SLOT(m, 5))(m, view, &b))) s->canMove = b != 0;
    b = FALSE;
    if (pins && SUCCEEDED(((ViewBoolFn)SLOT(pins, 6))(pins, view, &b))) s->windowPinned = b != 0;
    if (view && desktops_app_id(w, s->appId, ARRAYSIZE(s->appId))) s->appPinned = desktops_app_pinned(s->appId) == 1;
    if (m) RELEASE(m);
    if (pins) RELEASE(pins);
    if (view) RELEASE(view);
}

BOOL desktops_pin_window(HWND w, BOOL on)
{
    void *view = view_of(w), *pins = view ? shell_service(&SID_PinnedApps, &IID_PinnedApps) : NULL;
    HRESULT hr = E_FAIL;
    if (pins) hr = ((ViewFn)SLOT(pins, on ? 7 : 8))(pins, view);
    if (pins) RELEASE(pins);
    if (view) RELEASE(view);
    trace("desktops: window %p %s all desktops: 0x%08lx", (void *)w, on ? "shown on" : "no longer on", hr);
    return SUCCEEDED(hr);
}

BOOL desktops_move_window(HWND w, const GUID *to)
{
    void *view = view_of(w), *m = view ? shell_service(&SID_DesktopManager, &IID_DesktopManager) : NULL;
    HRESULT hr = E_FAIL;
    IObjectArray *arr = NULL;
    if (m && SUCCEEDED(((ObjFn)SLOT(m, 7))(m, (void **)&arr)) && arr) {
        UINT n = 0;
        IObjectArray_GetCount(arr, &n);
        for (UINT i = 0; i < n; i++) {
            void *d = NULL;
            GUID id;
            if (FAILED(IObjectArray_GetAt(arr, i, &IID_Desktop, &d)) || !d) continue;
            if (SUCCEEDED(((GetIdFn)SLOT(d, 4))(d, &id)) && IsEqualGUID(&id, to)) hr = ((MoveFn)SLOT(m, 4))(m, view, d);
            RELEASE(d);
        }
        IObjectArray_Release(arr);
    }
    if (m) RELEASE(m);
    if (view) RELEASE(view);
    trace("desktops: moved window %p to another desktop: 0x%08lx", (void *)w, hr);
    return SUCCEEDED(hr);
}

/* The desktop being shown now. */
static BOOL current_desktop(GUID *out)
{
    void *m = shell_service(&SID_DesktopManager, &IID_DesktopManager), *d = NULL;
    HRESULT hr = m ? ((ObjFn)SLOT(m, 6))(m, &d) : E_FAIL;
    if (SUCCEEDED(hr) && d) { hr = ((GetIdFn)SLOT(d, 4))(d, out); RELEASE(d); }
    if (m) RELEASE(m);
    return SUCCEEDED(hr) && d;
}

/* Show another desktop, as Ctrl+Win+arrow does (IVirtualDesktopManagerInternal 9, SwitchDesktop). */
static BOOL switch_desktop(const GUID *to)
{
    void *m = shell_service(&SID_DesktopManager, &IID_DesktopManager);
    HRESULT hr = E_FAIL;
    IObjectArray *arr = NULL;
    if (m && SUCCEEDED(((ObjFn)SLOT(m, 7))(m, (void **)&arr)) && arr) {
        UINT n = 0;
        IObjectArray_GetCount(arr, &n);
        for (UINT i = 0; i < n; i++) {
            void *d = NULL;
            GUID id;
            if (FAILED(IObjectArray_GetAt(arr, i, &IID_Desktop, &d)) || !d) continue;
            if (SUCCEEDED(((GetIdFn)SLOT(d, 4))(d, &id)) && IsEqualGUID(&id, to)) hr = ((ViewFn)SLOT(m, 9))(m, d);
            RELEASE(d);
        }
        IObjectArray_Release(arr);
    }
    if (m) RELEASE(m);
    trace("desktops: switched to another desktop: 0x%08lx", hr);
    return SUCCEEDED(hr);
}

/* Taking one window of an app that's on all desktops as a whole out of that: Windows can't exempt one window, so the
   app's setting is ended and each of its other open windows is put on all desktops by itself, leaving them as they
   were. (A Workspace launch sets the whole app again.) */
typedef struct { HWND keep; wchar_t path[MAX_PATH]; HWND found[64]; int n; } SiblingCtx;

static BOOL exe_of(HWND w, wchar_t *out, DWORD cch)
{
    DWORD pid = 0;
    GetWindowThreadProcessId(w, &pid);
    HANDLE p = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
    BOOL ok = p && QueryFullProcessImageNameW(p, 0, out, &cch);
    if (p) CloseHandle(p);
    return ok;
}

static BOOL CALLBACK sibling_enum(HWND w, LPARAM lp)
{
    SiblingCtx *c = (SiblingCtx *)lp;
    wchar_t path[MAX_PATH];
    if (w == c->keep || c->n >= (int)ARRAYSIZE(c->found) || !IsWindowVisible(w) || GetWindow(w, GW_OWNER) ||
        !GetWindowTextLengthW(w)) return TRUE;
    if (exe_of(w, path, MAX_PATH) && !_wcsicmp(path, c->path)) c->found[c->n++] = w;
    return TRUE;
}

static BOOL leave_app_setting(HWND w, const wchar_t *appId)
{
    SiblingCtx c = { w, L"", { 0 }, 0 };
    exe_of(w, c.path, MAX_PATH);
    if (c.path[0]) EnumWindows(sibling_enum, (LPARAM)&c);
    int kept = 0;
    for (int i = 0; i < c.n; i++) {
        wchar_t id[130];
        if (desktops_app_id(c.found[i], id, ARRAYSIZE(id)) && !wcscmp(id, appId) && desktops_pin_window(c.found[i], TRUE)) kept++;
    }
    trace("desktops: %ls: %d other window(s) kept on all desktops one by one; the app's own setting ends", appId, kept);
    return desktops_pin_app(appId, FALSE);
}

/* ---------------------------------------------------------------- picking a window ---------------------------- */

/* "Move window to desktop": a see-through cover over every screen with a crosshair; the window under the mouse is
   outlined; a click picks it (Esc or a right-click cancels), then a menu lists the desktops. Nothing watches other
   windows: the cover is Jig Rack's own window, there only while picking. */

static HWND g_cover, g_frame, g_owner, g_hover;

static BOOL shell_class(HWND w)
{
    static const wchar_t *skip[] = { L"Progman", L"WorkerW", L"Shell_TrayWnd", L"Shell_SecondaryTrayWnd",
                                     L"NotifyIconOverflowWindow", L"TopLevelWindowForOverflowXamlIsland" };
    wchar_t cls[64];
    GetClassNameW(w, cls, 64);
    for (int i = 0; i < (int)ARRAYSIZE(skip); i++) if (!wcscmp(cls, skip[i])) return TRUE;
    return FALSE;
}

typedef struct { POINT pt; HWND found; } PickCtx;

static BOOL CALLBACK pick_enum(HWND w, LPARAM lp)
{
    PickCtx *c = (PickCtx *)lp;
    DWORD pid = 0, cloaked = 0;
    GetWindowThreadProcessId(w, &pid);
    if (pid == GetCurrentProcessId() || !IsWindowVisible(w) || IsIconic(w)) return TRUE;
    DwmGetWindowAttribute(w, DWMWA_CLOAKED, &cloaked, sizeof cloaked);
    RECT r;
    if (cloaked || FAILED(DwmGetWindowAttribute(w, DWMWA_EXTENDED_FRAME_BOUNDS, &r, sizeof r)) || !PtInRect(&r, c->pt))
        return TRUE;
    if (shell_class(w)) { c->found = NULL; return FALSE; }               /* the taskbar or the desktop: nothing */
    HWND root = GetAncestor(w, GA_ROOTOWNER);                            /* a dialog: its main window */
    if (root && root != w && IsWindowVisible(root) && !shell_class(root)) w = root;
    c->found = w;
    return FALSE;
}

static HWND window_at(POINT pt)
{
    PickCtx c = { pt, NULL };
    EnumWindows(pick_enum, (LPARAM)&c);
    return c.found;
}

/* The outline: a ring-shaped window over the window's visible frame. */
static void outline(HWND w)
{
    if (w == g_hover) return;
    g_hover = w;
    RECT r;
    if (!w || FAILED(DwmGetWindowAttribute(w, DWMWA_EXTENDED_FRAME_BOUNDS, &r, sizeof r))) { ShowWindow(g_frame, SW_HIDE); return; }
    int t = MulDiv(4, GetDpiForWindow(g_cover), 96), W = r.right - r.left, H = r.bottom - r.top;
    HRGN ring = CreateRectRgn(0, 0, W, H), hole = CreateRectRgn(t, t, W - t, H - t);
    CombineRgn(ring, ring, hole, RGN_DIFF);
    DeleteObject(hole);
    SetWindowPos(g_frame, HWND_TOPMOST, r.left, r.top, W, H, SWP_NOACTIVATE | SWP_SHOWWINDOW);
    SetWindowRgn(g_frame, ring, TRUE);                                   /* the window owns the region now */
}

static void pick_end(void)
{
    HWND c = g_cover, f = g_frame;
    g_cover = g_frame = g_hover = NULL;
    if (c) DestroyWindow(c);
    if (f) DestroyWindow(f);
}

/* The menu for the picked window: its title, the desktops (its own checked), and all desktops on or off. */
static void desktop_menu(HWND w, POINT pt)
{
    GUID ids[DESKTOPS_MAX];
    wchar_t names[DESKTOPS_MAX][64], title[80], t[120];
    int n = desktops_list(ids, names, DESKTOPS_MAX);
    if (n < 0) { tray_notify(FALSE, L"Move window to desktop", L"Windows didn't list its desktops."); return; }
    DesktopState s;
    desktops_window_state(w, &s);
    /* Only this window is changed here, never a setting. If its app is on all desktops as a whole (the Workspace's
       box, or Task View), this window leaves that: the app's other open windows stay as they are (leave_app_setting),
       and a Workspace launch sets the whole app again. */
    BOOL pinned = s.windowPinned || s.appPinned;
    enum { ALL = 1, DESK = 100 };
    HMENU m = CreatePopupMenu();
    GetWindowTextW(w, title, 60);
    if (wcslen(title) >= 59) wcscat_s(title, ARRAYSIZE(title), L"\x2026");
    for (wchar_t *c = title; *c; c++) if (*c == L'&') *c = L'+';
    AppendMenuW(m, MF_STRING | MF_GRAYED, 0, title[0] ? title : L"(untitled window)");
    AppendMenuW(m, MF_SEPARATOR, 0, NULL);
    for (int i = 0; i < n; i++) {
        desktops_menu_label(i + 1, names[i], t, ARRAYSIZE(t));
        BOOL here = !pinned && IsEqualGUID(&ids[i], &s.desktop);
        AppendMenuW(m, MF_STRING | (here ? MF_CHECKED | MF_GRAYED : 0) | (s.canMove ? 0 : MF_GRAYED), DESK + i, t);
    }
    AppendMenuW(m, MF_SEPARATOR, 0, NULL);
    AppendMenuW(m, MF_STRING | (pinned ? MF_CHECKED : 0), ALL, L"Show on &all desktops");
    SetForegroundWindow(g_owner);
    int cmd = TrackPopupMenu(m, TPM_RETURNCMD | TPM_RIGHTBUTTON, pt.x, pt.y, 0, g_owner, NULL);
    BOOL follow = GetKeyState(VK_SHIFT) < 0;                          /* Shift held as the desktop was chosen */
    DestroyMenu(m);
    PostMessageW(g_owner, WM_NULL, 0, 0);
    wchar_t why[160] = L"";
    GUID to;
    BOOL move = FALSE;
    if (cmd == ALL && !pinned) {
        if (!desktops_pin_window(w, TRUE)) wcscpy_s(why, ARRAYSIZE(why), L"Windows didn't put it on all desktops.");
    } else if (cmd == ALL) {                                          /* ticked: off all desktops, onto this one */
        move = current_desktop(&to);
        if (!move) wcscpy_s(why, ARRAYSIZE(why), L"Windows didn't say which desktop is showing.");
    } else if (cmd >= DESK && cmd < DESK + n) {
        to = ids[cmd - DESK];
        move = TRUE;
    }
    if (move) {
        if (s.appPinned) leave_app_setting(w, s.appId);
        if (pinned) desktops_pin_window(w, FALSE);
        if (!desktops_move_window(w, &to)) wcscpy_s(why, ARRAYSIZE(why), L"Windows didn't move it.");
        else if (follow && cmd >= DESK) {                             /* Shift+click: go with it (not for all desktops) */
            if (switch_desktop(&to)) SetForegroundWindow(w);
            else wcscpy_s(why, ARRAYSIZE(why), L"Moved it, but Windows didn't switch to that desktop.");
        }
    }
    if (why[0]) tray_notify(FALSE, L"Move window to desktop", why);
}

static LRESULT CALLBACK cover_proc(HWND h, UINT msg, WPARAM wp, LPARAM lp)
{
    POINT pt;
    switch (msg) {
    case WM_SETCURSOR:
        SetCursor(LoadCursorW(NULL, IDC_CROSS));
        return TRUE;
    case WM_MOUSEMOVE:
        GetCursorPos(&pt);
        outline(window_at(pt));
        return 0;
    case WM_LBUTTONDOWN: {
        GetCursorPos(&pt);
        HWND w = window_at(pt);
        pick_end();
        trace("desktops: picked window %p", (void *)w);
        if (w) desktop_menu(w, pt);
        return 0;
    }
    case WM_RBUTTONDOWN:
        pick_end();
        return 0;
    case WM_KEYDOWN:
        if (wp == VK_ESCAPE) pick_end();
        return 0;
    case WM_ACTIVATE:                                                 /* Alt+Tab or the Start menu: give up */
        if (LOWORD(wp) == WA_INACTIVE && g_cover == h) PostMessageW(h, WM_CLOSE, 0, 0);
        return 0;
    case WM_CLOSE:
        if (g_cover == h) pick_end();
        return 0;
    }
    return DefWindowProcW(h, msg, wp, lp);
}

static LRESULT CALLBACK frame_proc(HWND h, UINT msg, WPARAM wp, LPARAM lp)
{
    if (msg == WM_NCHITTEST) return HTTRANSPARENT;
    return DefWindowProcW(h, msg, wp, lp);
}

void desktops_pick(HINSTANCE inst, HWND owner)
{
    static BOOL registered;
    if (!registered) {
        WNDCLASSW wc = { 0 };
        wc.hInstance = inst;
        wc.lpfnWndProc = cover_proc;
        wc.lpszClassName = L"JigRackPickCover";
        wc.hbrBackground = (HBRUSH)GetStockObject(BLACK_BRUSH);
        RegisterClassW(&wc);
        wc.lpfnWndProc = frame_proc;
        wc.lpszClassName = L"JigRackPickFrame";
        wc.hbrBackground = CreateSolidBrush(RGB(0, 120, 212));          /* Windows' blue */
        RegisterClassW(&wc);
        registered = TRUE;
    }
    pick_end();
    g_owner = owner;
    int x = GetSystemMetrics(SM_XVIRTUALSCREEN), y = GetSystemMetrics(SM_YVIRTUALSCREEN);
    int W = GetSystemMetrics(SM_CXVIRTUALSCREEN), H = GetSystemMetrics(SM_CYVIRTUALSCREEN);
    g_frame = CreateWindowExW(WS_EX_TOPMOST | WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE | WS_EX_TRANSPARENT, L"JigRackPickFrame",
                              L"", WS_POPUP, 0, 0, 1, 1, NULL, NULL, inst, NULL);
    g_cover = CreateWindowExW(WS_EX_TOPMOST | WS_EX_TOOLWINDOW | WS_EX_LAYERED, L"JigRackPickCover", L"Move window to desktop",
                              WS_POPUP, x, y, W, H, NULL, NULL, inst, NULL);
    if (!g_cover || !g_frame) { pick_end(); return; }
    SetLayeredWindowAttributes(g_cover, 0, 1, LWA_ALPHA);              /* see-through, but it gets the clicks */
    ShowWindow(g_cover, SW_SHOW);
    SetForegroundWindow(g_cover);
    SetFocus(g_cover);
    POINT pt;
    GetCursorPos(&pt);
    outline(window_at(pt));
    trace("desktops: picking a window to move");
}
