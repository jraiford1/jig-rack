/* Jig Rack -- the Downloads jig.
 * Copyright (C) 2026 Jon Raiford. GPL-3.0-or-later; see LICENSE.
 *
 * A Downloads button on the taskbar of every monitor (or just the main one), like the Downloads stack in a Mac's
 * Dock: click it and a panel pops up above it with the newest files in the Downloads folder. Click a file to open
 * it, drag it out to copy or move it, or right-click it for Explorer's full menu (with "Show in folder" on top).
 *
 * Windows puts a window's taskbar button on the taskbar of the monitor the window is on, so each monitor gets one
 * small window of its own: invisible and click-through while it's just the button, and the panel itself when the button is clicked. All of them carry
 * their own AppUserModelID, so they group as "Downloads" with its own icon, apart from Jig Rack's other windows. */
#define COBJMACROS
#include "jigrack.h"
#include "gdip.h"
#include <shlobj.h>
#include <shobjidl.h>
#include <shlwapi.h>
#include <propsys.h>
#include <dwmapi.h>
#include <windowsx.h>
#include <uxtheme.h>
#include <shellscalingapi.h>
#pragma comment(lib, "ole32.lib")
#pragma comment(lib, "uxtheme.lib")
#pragma comment(lib, "shcore.lib")
#pragma comment(lib, "uuid.lib")
#pragma comment(lib, "shlwapi.lib")
#pragma comment(lib, "dwmapi.lib")

#define DL_APPID L"JonRaiford.JigRack.Downloads"
#define DL_DEFAULT_ICON L"%SystemRoot%\\system32\\imageres.dll,-184"     /* Windows' own Downloads folder icon */

/* The taskbar's AppUserModel properties (propkey.h), here so no GUIDs need defining. */
static const PROPERTYKEY PK_APPID = { { 0x9F4C2855, 0x9F79, 0x4B39, { 0xA8, 0xD0, 0xE1, 0xD4, 0x2D, 0xE1, 0xD5, 0xF3 } }, 5 };
static const PROPERTYKEY PK_PREVENT_PINNING = { { 0x9F4C2855, 0x9F79, 0x4B39, { 0xA8, 0xD0, 0xE1, 0xD4, 0x2D, 0xE1, 0xD5, 0xF3 } }, 9 };

/* ---------------------------------------------------------------- the folder and its newest items -------------- */

void downloads_folder(wchar_t *out, int cch)
{
    if (g_set.dlFolder[0]) { wcscpy_s(out, cch, g_set.dlFolder); return; }
    PWSTR p = NULL;
    out[0] = 0;
    if (SUCCEEDED(SHGetKnownFolderPath(&FOLDERID_Downloads, 0, NULL, &p))) wcscpy_s(out, cch, p);
    CoTaskMemFree(p);
}

static BOOL skip_name(const WIN32_FIND_DATAW *fd)
{
    static const wchar_t *partial[] = { L".crdownload", L".part", L".partial", L".download", L".tmp", L".opdownload" };
    if (fd->dwFileAttributes & (FILE_ATTRIBUTE_HIDDEN | FILE_ATTRIBUTE_SYSTEM)) return TRUE;
    if (!wcscmp(fd->cFileName, L".") || !wcscmp(fd->cFileName, L"..")) return TRUE;
    if (!_wcsicmp(fd->cFileName, L"desktop.ini") || !wcsncmp(fd->cFileName, L"~$", 2)) return TRUE;
    const wchar_t *ext = PathFindExtensionW(fd->cFileName);
    for (int i = 0; i < (int)ARRAYSIZE(partial); i++) if (!_wcsicmp(ext, partial[i])) return TRUE;  /* still downloading */
    return FALSE;
}

/* a and b in ascending order: oldest, A, smallest first; by kind, folders then by type (then each by name). */
static int compare(const DlItem *a, const DlItem *b, int sort)
{
    int c = 0;
    if (sort == DL_SORT_KIND) {
        c = a->dir != b->dir ? (a->dir ? -1 : 1) : _wcsicmp(PathFindExtensionW(a->name), PathFindExtensionW(b->name));
    } else if (sort == DL_SORT_SIZE) {
        c = a->dir != b->dir ? (a->dir ? -1 : 1) : a->size < b->size ? -1 : a->size > b->size;   /* folders count as 0 */
    } else if (sort == DL_SORT_ADDED || sort == DL_SORT_MODIFIED) {
        c = CompareFileTime(sort == DL_SORT_MODIFIED ? &a->modified : &a->added, sort == DL_SORT_MODIFIED ? &b->modified : &b->added);
    }
    return c ? c : StrCmpLogicalW(a->name, b->name);
}

/* a comes before b in this sort and direction? */
static BOOL before(const DlItem *a, const DlItem *b, int sort, BOOL descending)
{
    int c = compare(a, b, sort);
    return descending ? c > 0 : c < 0;
}

/* The usual direction for a sort, used when it's chosen: newest and largest first; names and kinds A to Z. */
BOOL downloads_default_descending(int sort)
{
    return sort != DL_SORT_NAME && sort != DL_SORT_KIND;
}

const wchar_t *downloads_order_label(int sort, BOOL descending)
{
    switch (sort) {
    case DL_SORT_NAME: case DL_SORT_KIND: return descending ? L"Z to A" : L"A to Z";
    case DL_SORT_SIZE: return descending ? L"Largest first" : L"Smallest first";
    default: return descending ? L"Newest first" : L"Oldest first";
    }
}

/* The first max items of the folder in this sort and direction (files and folders; never hidden or partial
   downloads): the sort decides both which items there are and their order. */
int downloads_collect(const wchar_t *folder, int sort, BOOL descending, DlItem *out, int max)
{
    wchar_t pattern[MAX_PATH + 4];
    swprintf_s(pattern, ARRAYSIZE(pattern), L"%s\\*", folder);
    WIN32_FIND_DATAW fd;
    HANDLE f = FindFirstFileExW(pattern, FindExInfoBasic, &fd, FindExSearchNameMatch, NULL, FIND_FIRST_EX_LARGE_FETCH);
    if (f == INVALID_HANDLE_VALUE) return 0;
    int n = 0;
    do {
        if (skip_name(&fd)) continue;
        DlItem it;
        wcscpy_s(it.name, MAX_PATH, fd.cFileName);
        it.added = fd.ftCreationTime;
        it.modified = fd.ftLastWriteTime;
        it.dir = (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) != 0;
        it.size = ((ULONGLONG)fd.nFileSizeHigh << 32) | fd.nFileSizeLow;
        int at = n;                                                       /* insertion into the top max */
        while (at > 0 && before(&it, &out[at - 1], sort, descending)) at--;
        if (at >= max) continue;
        int last = n < max ? n : max - 1;
        MoveMemory(&out[at + 1], &out[at], (last - at) * sizeof *out);
        out[at] = it;
        if (n < max) n++;
    } while (FindNextFileW(f, &fd));
    FindClose(f);
    return n;
}

/* "Just now", "5 min ago", "3 hr ago", "Yesterday", "4 days ago", "Nov 3", "Nov 3, 2025". */
void downloads_when(FILETIME ft, FILETIME now, wchar_t *out, int cch)
{
    ULARGE_INTEGER a = { ft.dwLowDateTime, ft.dwHighDateTime }, b = { now.dwLowDateTime, now.dwHighDateTime };
    LONGLONG secs = b.QuadPart > a.QuadPart ? (LONGLONG)((b.QuadPart - a.QuadPart) / 10000000ULL) : 0;
    if (secs < 60) { wcscpy_s(out, cch, L"Just now"); return; }
    if (secs < 3600) { swprintf_s(out, cch, L"%d min ago", (int)(secs / 60)); return; }
    FILETIME lf, ln;
    SYSTEMTIME t, n;
    FileTimeToLocalFileTime(&ft, &lf);
    FileTimeToLocalFileTime(&now, &ln);
    FileTimeToSystemTime(&lf, &t);
    FileTimeToSystemTime(&ln, &n);
    /* whole calendar days between the two local dates */
    SYSTEMTIME d0 = { t.wYear, t.wMonth, 0, t.wDay }, d1 = { n.wYear, n.wMonth, 0, n.wDay };
    FILETIME f0, f1;
    SystemTimeToFileTime(&d0, &f0);
    SystemTimeToFileTime(&d1, &f1);
    ULARGE_INTEGER u0 = { f0.dwLowDateTime, f0.dwHighDateTime }, u1 = { f1.dwLowDateTime, f1.dwHighDateTime };
    int days = u1.QuadPart > u0.QuadPart ? (int)((u1.QuadPart - u0.QuadPart) / (86400ULL * 10000000ULL)) : 0;
    static const wchar_t *mon[] = { L"Jan", L"Feb", L"Mar", L"Apr", L"May", L"Jun", L"Jul", L"Aug", L"Sep", L"Oct", L"Nov", L"Dec" };
    if (days == 0) swprintf_s(out, cch, L"%d hr ago", (int)(secs / 3600));
    else if (days == 1) wcscpy_s(out, cch, L"Yesterday");
    else if (days < 7) swprintf_s(out, cch, L"%d days ago", days);
    else if (t.wYear == n.wYear) swprintf_s(out, cch, L"%s %d", mon[t.wMonth - 1], t.wDay);
    else swprintf_s(out, cch, L"%s %d, %d", mon[t.wMonth - 1], t.wDay, t.wYear);
}

static void size_text(ULONGLONG b, wchar_t *out, int cch)
{
    if (b < 1000) swprintf_s(out, cch, L"%llu bytes", b);
    else if (b < 1000000) swprintf_s(out, cch, L"%.0f KB", b / 1e3);
    else if (b < 1000000000) swprintf_s(out, cch, L"%.1f MB", b / 1e6);
    else swprintf_s(out, cch, L"%.1f GB", b / 1e9);
}

#define DL_BAD_CHARS L"\\/:*?\"<>|"
#define DL_BAD_CHARS_TEXT L"A file name can't contain any of the following characters:\r\n\\ / : * ? \" < > |"

/* As Explorer takes a new name: spaces trimmed from both ends and dots from the end (Windows drops those). */
int downloads_rename_check(const wchar_t *oldName, const wchar_t *typed, BOOL dir, wchar_t *out, int cch)
{
    while (*typed == L' ') typed++;
    wcsncpy_s(out, cch, typed, _TRUNCATE);
    size_t n = wcslen(out);
    while (n && (out[n - 1] == L' ' || out[n - 1] == L'.')) out[--n] = 0;
    if (!n || !wcscmp(out, oldName)) return DL_RN_SAME;
    for (const wchar_t *p = out; *p; p++) if (*p < 32 || wcschr(DL_BAD_CHARS, *p)) return DL_RN_BADCHAR;
    if (!dir && _wcsicmp(PathFindExtensionW(out), PathFindExtensionW(oldName))) return DL_RN_EXTENSION;
    return DL_RN_OK;
}

/* ---------------------------------------------------------------- the icon ------------------------------------ */

/* The icon in use: the one chosen on the Downloads tab, or Windows' Downloads icon. path is expanded. */
void downloads_icon_location(wchar_t *path, int cch, int *index)
{
    wchar_t raw[MAX_PATH + 16];
    wcscpy_s(raw, ARRAYSIZE(raw), g_set.dlIcon[0] ? g_set.dlIcon : DL_DEFAULT_ICON);
    *index = 0;
    wchar_t *comma = wcsrchr(raw, L',');
    if (comma) { *index = _wtoi(comma + 1); *comma = 0; }
    ExpandEnvironmentStringsW(raw, path, cch);
}

HICON downloads_load_icon(int size)
{
    wchar_t path[MAX_PATH];
    int index;
    downloads_icon_location(path, MAX_PATH, &index);
    HICON big = NULL;
    if (SHDefExtractIconW(path, index, 0, &big, NULL, MAKELONG(size, size)) != S_OK || !big) {
        ExpandEnvironmentStringsW(L"%SystemRoot%\\system32\\imageres.dll", path, MAX_PATH);   /* the chosen file is gone */
        SHDefExtractIconW(path, -184, 0, &big, NULL, MAKELONG(size, size));
    }
    return big;
}

/* ---------------------------------------------------------------- the buttons and the panel -------------------- */

enum { ID_LIST = 10 };
#define DL_SHOWN_MAX 100

typedef struct {
    HWND hwnd;
    HMONITOR mon;
    HICON big, little;
} Button;

static HINSTANCE g_inst;
static Button g_buttons[16];
static int g_nbuttons;
static HWND g_open;                     /* the button whose panel is showing; NULL = none */
static HWND g_list, g_title, g_empty;
static HFONT g_font, g_titleFont;
static DlItem g_items[DL_SHOWN_MAX];
static int g_nitems;
static wchar_t g_folder[MAX_PATH];
static BOOL g_dragging;
static BOOL g_busy;                     /* a file's menu or its command is running: don't close under it */
static IContextMenu2 *g_cm2;            /* Explorer's menu while it's up, for the items it draws itself */
static IContextMenu3 *g_cm3;
static HWND g_closedBy;                 /* the button whose panel just closed by losing the focus, and when */
static ULONGLONG g_closedAt;
static HWND g_previous;                 /* the window that had the focus before the panel opened */
#define WM_DL_RENAME (WM_APP + 40)      /* a name was typed: rename it (posted, after the list's editor is gone) */
#define WM_DL_SELECT (WM_APP + 41)      /* the editor is up: select the name without its extension */
static BOOL g_wantEdit;                 /* we started the name editor (Rename, F2); the list never starts it itself */
static wchar_t g_editText[MAX_PATH];    /* text to put in the editor ("" = the item's name) */
static wchar_t g_renameFrom[MAX_PATH * 2], g_renameOld[MAX_PATH], g_renameTyped[MAX_PATH];
static BOOL g_renameDir;

static void set_window_props(HWND w, BOOL set)
{
    IPropertyStore *ps = NULL;
    if (FAILED(SHGetPropertyStoreForWindow(w, &IID_IPropertyStore, (void **)&ps))) return;
    PROPVARIANT v;
    PropVariantInit(&v);
    if (set) { v.vt = VT_BOOL; v.boolVal = VARIANT_TRUE; }
    IPropertyStore_SetValue(ps, &PK_PREVENT_PINNING, &v);
    if (set) { v.vt = VT_LPWSTR; v.pwszVal = (LPWSTR)DL_APPID; }
    IPropertyStore_SetValue(ps, &PK_APPID, &v);
    IPropertyStore_Release(ps);
}

/* The 1-pixel, invisible, click-through button window, in the bottom-right corner of its monitor's work area. */
static void collapse_place(HWND w, HMONITOR mon)
{
    MONITORINFO mi = { sizeof mi };
    GetMonitorInfoW(mon, &mi);
    SetWindowLongPtrW(w, GWL_EXSTYLE, GetWindowLongPtrW(w, GWL_EXSTYLE) | WS_EX_LAYERED | WS_EX_TRANSPARENT);
    SetLayeredWindowAttributes(w, 0, 0, LWA_ALPHA);
    SetWindowPos(w, NULL, mi.rcWork.right - 1, mi.rcWork.bottom - 1, 1, 1,
                 SWP_NOZORDER | SWP_NOACTIVATE | SWP_FRAMECHANGED | SWP_SHOWWINDOW);
}

static Button *button_of(HWND w)
{
    for (int i = 0; i < g_nbuttons; i++) if (g_buttons[i].hwnd == w) return &g_buttons[i];
    return NULL;
}

static LRESULT CALLBACK list_proc(HWND h, UINT msg, WPARAM wp, LPARAM lp, UINT_PTR id, DWORD_PTR ref);
static HMONITOR click_monitor(void);

static void panel_close(void)
{
    HWND w = g_open;
    if (!w) return;
    g_open = NULL;
    if (g_list) DestroyWindow(g_list);
    if (g_title) DestroyWindow(g_title);
    if (g_empty) DestroyWindow(g_empty);
    g_list = g_title = g_empty = NULL;
    if (g_font) DeleteObject(g_font);
    if (g_titleFont) DeleteObject(g_titleFont);
    g_font = g_titleFont = NULL;
    Button *b = button_of(w);
    if (b) collapse_place(w, b->mon);
}

static void item_path(int i, wchar_t *out, int cch)
{
    swprintf_s(out, cch, L"%s\\%s", g_folder, g_items[i].name);
}

static void fill_items(void);

static void fill_list(UINT dpi, int width)
{
    SHFILEINFOW sfi;
    HIMAGELIST sys = (HIMAGELIST)SHGetFileInfoW(L"C:\\", 0, &sfi, sizeof sfi, SHGFI_SYSICONINDEX | SHGFI_LARGEICON);
    ListView_SetImageList(g_list, sys, LVSIL_NORMAL);
    ListView_SetView(g_list, LV_VIEW_TILE);
    LVTILEVIEWINFO tvi = { sizeof tvi };
    tvi.dwMask = LVTVIM_TILESIZE | LVTVIM_COLUMNS;
    tvi.dwFlags = LVTVIF_FIXEDWIDTH;
    tvi.sizeTile.cx = width - MulDiv(12, dpi, 96) - GetSystemMetricsForDpi(SM_CXVSCROLL, dpi) - MulDiv(4, dpi, 96);
    tvi.cLines = 1;
    ListView_SetTileViewInfo(g_list, &tvi);
    LVCOLUMNW col = { LVCF_WIDTH, 0, 200 };
    ListView_InsertColumn(g_list, 0, &col);
    ListView_InsertColumn(g_list, 1, &col);
    fill_items();
}

static void fill_items(void)
{
    SHFILEINFOW sfi;
    FILETIME now;
    GetSystemTimeAsFileTime(&now);
    for (int i = 0; i < g_nitems; i++) {
        wchar_t path[MAX_PATH * 2], when[48], size[32], detail[96];
        item_path(i, path, ARRAYSIZE(path));
        SHGetFileInfoW(path, 0, &sfi, sizeof sfi, SHGFI_SYSICONINDEX | SHGFI_LARGEICON);
        LVITEMW it = { LVIF_TEXT | LVIF_IMAGE | LVIF_PARAM };
        it.iItem = i;
        it.pszText = g_items[i].name;
        it.iImage = sfi.iIcon;
        it.lParam = i;
        ListView_InsertItem(g_list, &it);
        downloads_when(g_set.dlSort == DL_SORT_MODIFIED ? g_items[i].modified : g_items[i].added, now, when, 48);
        if (g_items[i].dir) wcscpy_s(size, 32, L"Folder");
        else size_text(g_items[i].size, size, 32);
        swprintf_s(detail, 96, L"%s \x00b7 %s", size, when);
        ListView_SetItemText(g_list, i, 1, detail);
        UINT cols[1] = { 1 };
        int fmts[1] = { LVCFMT_LEFT };
        LVTILEINFO ti = { sizeof ti, i, 1, cols, fmts };
        ListView_SetTileInfo(g_list, &ti);
    }
}

static int shown_count(void)
{
    return g_set.dlCount < 1 ? 1 : g_set.dlCount > DL_SHOWN_MAX ? DL_SHOWN_MAX : g_set.dlCount;
}

static void panel_open(HWND w)
{
    Button *b = button_of(w);
    if (!b) return;
    if (g_open && g_open != w) panel_close();
    g_open = w;
    downloads_folder(g_folder, MAX_PATH);
    g_nitems = downloads_collect(g_folder, g_set.dlSort, g_set.dlDescending, g_items, shown_count());

    HMONITOR mon = click_monitor();                                   /* over the taskbar that was clicked */
    if (!mon) mon = b->mon;
    MONITORINFO mi = { sizeof mi };
    GetMonitorInfoW(mon, &mi);
    UINT dpi = 96, dx, dy;
    if (GetDpiForMonitor(mon, MDT_EFFECTIVE_DPI, &dx, &dy) == S_OK) dpi = dx;
    int margin = MulDiv(12, dpi, 96), pad = MulDiv(12, dpi, 96);
    int width = MulDiv(380, dpi, 96), titleH = MulDiv(40, dpi, 96), footH = MulDiv(10, dpi, 96);   /* just a margin: the folder is in the right-click menu */
    int maxH = (mi.rcWork.bottom - mi.rcWork.top) * 3 / 4;
    int listH = MulDiv(96, dpi, 96);                                  /* for now; fitted to the rows below */

    NONCLIENTMETRICSW ncm = { sizeof ncm };
    SystemParametersInfoForDpi(SPI_GETNONCLIENTMETRICS, sizeof ncm, &ncm, 0, dpi);
    g_font = CreateFontIndirectW(&ncm.lfMessageFont);
    LOGFONTW lf = ncm.lfMessageFont;
    lf.lfHeight = -MulDiv(15, dpi, 72);
    lf.lfWeight = FW_SEMIBOLD;
    g_titleFont = CreateFontIndirectW(&lf);


    const wchar_t *folderName = PathFindFileNameW(g_folder);
    g_title = CreateWindowExW(0, L"STATIC", folderName && *folderName ? folderName : L"Downloads",
                              WS_CHILD | WS_VISIBLE | SS_LEFT | SS_CENTERIMAGE | SS_NOPREFIX,
                              pad, 0, width - 2 * pad, titleH, w, NULL, g_inst, NULL);
    SendMessageW(g_title, WM_SETFONT, (WPARAM)g_titleFont, FALSE);
    if (g_nitems) {
        g_list = CreateWindowExW(0, WC_LISTVIEWW, L"", WS_CHILD | WS_VISIBLE | WS_TABSTOP | LVS_SINGLESEL | LVS_EDITLABELS |
                                 LVS_SHAREIMAGELISTS | LVS_NOCOLUMNHEADER | LVS_SHOWSELALWAYS,
                                 0, titleH, width, listH, w, (HMENU)(INT_PTR)ID_LIST, g_inst, NULL);
        SetWindowTheme(g_list, L"Explorer", NULL);
        SetWindowSubclass(g_list, list_proc, 1, 0);                   /* the whole row responds, not just the name */
        ListView_SetExtendedListViewStyle(g_list, LVS_EX_DOUBLEBUFFER | LVS_EX_ONECLICKACTIVATE | LVS_EX_TRACKSELECT);
        ListView_SetHoverTime(g_list, 1);                             /* select as the mouse moves, not after 400 ms */
        SendMessageW(g_list, WM_SETFONT, (WPARAM)g_font, FALSE);
        fill_list(dpi, width);
        /* Fit the list to its rows (the tile height depends on the fonts and icons), up to 3/4 of the screen. */
        RECT ir;
        POINT p0, p1;
        int pitch = MulDiv(48, dpi, 96);
        if (g_nitems > 1 && ListView_GetItemPosition(g_list, 0, &p0) && ListView_GetItemPosition(g_list, 1, &p1) &&
            p1.y > p0.y) pitch = p1.y - p0.y;
        else if (ListView_GetItemRect(g_list, 0, &ir, LVIR_BOUNDS)) pitch = ir.bottom - ir.top;
        listH = g_nitems * pitch + MulDiv(4, dpi, 96);
        if (titleH + listH + footH > maxH) listH = maxH - titleH - footH;
        MoveWindow(g_list, pad / 2, titleH, width - pad, listH, FALSE);
    } else {
        g_empty = CreateWindowExW(0, L"STATIC", L"Nothing here yet.", WS_CHILD | WS_VISIBLE | SS_CENTER | SS_CENTERIMAGE,
                                  0, titleH, width, listH, w, NULL, g_inst, NULL);
        SendMessageW(g_empty, WM_SETFONT, (WPARAM)g_font, FALSE);
    }

    /* Over the button that was clicked: centred on the cursor when it's on this monitor's taskbar. */
    int height = titleH + listH + footH;
    POINT pt;
    GetCursorPos(&pt);
    BOOL onMon = PtInRect(&mi.rcMonitor, pt);
    int x = onMon ? pt.x - width / 2 : mi.rcWork.left + margin;
    if (x < mi.rcWork.left + margin) x = mi.rcWork.left + margin;
    if (x + width > mi.rcWork.right - margin) x = mi.rcWork.right - margin - width;
    int y = mi.rcWork.top > mi.rcMonitor.top && mi.rcWork.bottom == mi.rcMonitor.bottom
            ? mi.rcWork.top + margin                                  /* taskbar at the top */
            : mi.rcWork.bottom - margin - height;
    SetWindowLongPtrW(w, GWL_EXSTYLE, GetWindowLongPtrW(w, GWL_EXSTYLE) & ~(WS_EX_LAYERED | WS_EX_TRANSPARENT));
    SetWindowPos(w, HWND_TOP, x, y, width, height, SWP_FRAMECHANGED | SWP_SHOWWINDOW);
    DWORD round = 2;                                                  /* DWMWCP_ROUND */
    DwmSetWindowAttribute(w, 33 /* DWMWA_WINDOW_CORNER_PREFERENCE */, &round, sizeof round);
    SetForegroundWindow(w);
    SetFocus(g_list ? g_list : w);
    trace("downloads: panel on monitor %p, %d item(s) from %ls", (void *)mon, g_nitems, g_folder);
}

static void open_item(int i, BOOL showInFolder)
{
    if (i < 0 || i >= g_nitems) return;
    wchar_t path[MAX_PATH * 2];
    item_path(i, path, ARRAYSIZE(path));
    panel_close();
    if (showInFolder) {
        PIDLIST_ABSOLUTE pidl = ILCreateFromPathW(path);
        if (pidl) { SHOpenFolderAndSelectItems(pidl, 0, NULL, 0); ILFree(pidl); }
    } else {
        ShellExecuteW(NULL, NULL, path, NULL, g_folder, SW_SHOWNORMAL);
    }
}

static void drag_item(HWND w, int i)
{
    wchar_t path[MAX_PATH * 2];
    item_path(i, path, ARRAYSIZE(path));
    IShellItem *si = NULL;
    if (FAILED(SHCreateItemFromParsingName(path, NULL, &IID_IShellItem, (void **)&si))) return;
    IDataObject *obj = NULL;
    if (SUCCEEDED(IShellItem_BindToHandler(si, NULL, &BHID_DataObject, &IID_IDataObject, (void **)&obj))) {
        DWORD effect = 0;
        g_dragging = TRUE;
        SHDoDragDrop(w, obj, NULL, DROPEFFECT_COPY | DROPEFFECT_MOVE | DROPEFFECT_LINK, &effect);
        g_dragging = FALSE;
        IDataObject_Release(obj);
        trace("downloads: dragged %ls (effect %lu)", g_items[i].name, effect);
    }
    IShellItem_Release(si);
    if (GetForegroundWindow() != w) panel_close();
}

/* Is the cursor on the taskbar of this button's monitor (in the monitor, outside its work area)? */
/* The monitor whose taskbar the cursor is on (in the monitor, outside its work area), or NULL. One button can be on
   several taskbars (when Windows shows every app on every taskbar), so this, not the button's own monitor, says
   where the click was. */
static HMONITOR click_monitor(void)
{
    POINT pt;
    if (!GetCursorPos(&pt)) return NULL;
    HMONITOR mon = MonitorFromPoint(pt, MONITOR_DEFAULTTONULL);
    MONITORINFO mi = { sizeof mi };
    if (!mon || !GetMonitorInfoW(mon, &mi)) return NULL;
    return PtInRect(&mi.rcMonitor, pt) && !PtInRect(&mi.rcWork, pt) ? mon : NULL;
}

/* Was it a click on a taskbar? */
static BOOL from_taskbar(HWND w)
{
    return button_of(w) && click_monitor();
}

/* Closed from the keyboard (Esc): the focus goes back to the window that had it, not to an invisible button. */
static void panel_dismiss(void)
{
    HWND w = g_open;
    panel_close();
    HWND to = g_previous && IsWindow(g_previous) && IsWindowVisible(g_previous) ? g_previous : NULL;
    /* Usually Windows doesn't say (the taskbar had the focus): the next real window down, as Windows would pick. */
    for (HWND n = w ? GetWindow(w, GW_HWNDNEXT) : NULL; !to && n; n = GetWindow(n, GW_HWNDNEXT)) {
        wchar_t cls[32];
        DWORD cloaked = 0;
        LONG_PTR ex = GetWindowLongPtrW(n, GWL_EXSTYLE);
        GetClassNameW(n, cls, 32);
        DwmGetWindowAttribute(n, DWMWA_CLOAKED, &cloaked, sizeof cloaked);
        if (IsWindowVisible(n) && !IsIconic(n) && !cloaked && !(ex & WS_EX_TOOLWINDOW) &&
            (!GetWindow(n, GW_OWNER) || (ex & WS_EX_APPWINDOW)) && wcscmp(cls, L"JigRackDownloads") &&
            wcscmp(cls, L"Shell_TrayWnd") && wcscmp(cls, L"Shell_SecondaryTrayWnd") && GetWindowTextLengthW(n) > 0)
            to = n;
    }
    if (to) SetForegroundWindow(to);
}

/* ---------------------------------------------------------------- renaming, as in Explorer -------------------- */

/* The name editor, over the item's name (Rename on its menu, or F2). text: what to start with; NULL = its name. */
static void rename_start(int i, const wchar_t *text)
{
    if (!g_list || i < 0 || i >= g_nitems) return;
    wcscpy_s(g_editText, MAX_PATH, text ? text : L"");
    ListView_SetItemState(g_list, -1, 0, LVIS_SELECTED | LVIS_FOCUSED);
    ListView_SetItemState(g_list, i, LVIS_SELECTED | LVIS_FOCUSED, LVIS_SELECTED | LVIS_FOCUSED);
    ListView_EnsureVisible(g_list, i, FALSE);
    SetFocus(g_list);
    g_wantEdit = TRUE;
    ListView_EditLabel(g_list, i);
    g_wantEdit = FALSE;
}

/* The editor refuses the characters a name can't have, with Explorer's balloon. */
static LRESULT CALLBACK edit_proc(HWND h, UINT msg, WPARAM wp, LPARAM lp, UINT_PTR id, DWORD_PTR ref)
{
    (void)id; (void)ref;
    if (msg == WM_CHAR && wp >= 32 && wcschr(DL_BAD_CHARS, (wchar_t)wp)) {
        EDITBALLOONTIP tip = { sizeof tip, L"", DL_BAD_CHARS_TEXT, TTI_NONE };
        Edit_ShowBalloonTip(h, &tip);
        MessageBeep(MB_OK);
        return 0;
    }
    if (msg == WM_NCDESTROY) RemoveWindowSubclass(h, edit_proc, 2);
    return DefSubclassProc(h, msg, wp, lp);
}

/* The list again after a rename (the order may change), with the renamed item selected. */
static void refresh_list(const wchar_t *select)
{
    if (!g_list) return;
    g_nitems = downloads_collect(g_folder, g_set.dlSort, g_set.dlDescending, g_items, shown_count());
    ListView_DeleteAllItems(g_list);
    fill_items();
    for (int i = 0; i < g_nitems; i++)
        if (!_wcsicmp(g_items[i].name, select)) {
            ListView_SetItemState(g_list, i, LVIS_SELECTED | LVIS_FOCUSED, LVIS_SELECTED | LVIS_FOCUSED);
            ListView_EnsureVisible(g_list, i, FALSE);
            break;
        }
}

static int item_named(const wchar_t *name)
{
    for (int i = 0; i < g_nitems; i++) if (!_wcsicmp(g_items[i].name, name)) return i;
    return -1;
}

/* A name was typed (g_renameFrom, g_renameTyped). Checked as Explorer does, then renamed by Windows (so Ctrl+Z in
   Explorer undoes it, and a file in use gets Windows' own "File In Use" message). A message that sends the user
   back to the name reopens the editor with what they typed. */
static void rename_finish(HWND w)
{
    wchar_t name[MAX_PATH], to[MAX_PATH * 2], msg[MAX_PATH + 96];
    int check = downloads_rename_check(g_renameOld, g_renameTyped, g_renameDir, name, MAX_PATH);
    if (check == DL_RN_SAME) return;
    g_busy = TRUE;                                                    /* the messages take the focus: stay open */
    BOOL again = FALSE, done = FALSE;
    swprintf_s(to, ARRAYSIZE(to), L"%s\\%s", g_folder, name);
    if (check == DL_RN_BADCHAR) {
        MessageBoxW(w, DL_BAD_CHARS_TEXT, L"Rename", MB_OK | MB_ICONWARNING);
        again = TRUE;
    } else if (_wcsicmp(name, g_renameOld) && GetFileAttributesW(to) != INVALID_FILE_ATTRIBUTES) {
        swprintf_s(msg, ARRAYSIZE(msg), L"There's already an item named \"%s\" in this folder.", name);
        MessageBoxW(w, msg, L"Rename", MB_OK | MB_ICONWARNING);
        again = TRUE;
    } else if (check == DL_RN_EXTENSION &&
               MessageBoxW(w, L"If you change a file name extension, the file might become unusable.\r\n\r\n"
                              L"Are you sure you want to change it?", L"Rename", MB_YESNO | MB_ICONWARNING) != IDYES) {
        again = TRUE;
    } else {
        IFileOperation *op = NULL;
        IShellItem *si = NULL;
        HRESULT hr = CoCreateInstance(&CLSID_FileOperation, NULL, CLSCTX_ALL, &IID_IFileOperation, (void **)&op);
        if (SUCCEEDED(hr)) hr = SHCreateItemFromParsingName(g_renameFrom, NULL, &IID_IShellItem, (void **)&si);
        if (SUCCEEDED(hr)) {
            IFileOperation_SetOwnerWindow(op, w);
            IFileOperation_SetOperationFlags(op, FOF_ALLOWUNDO | FOFX_ADDUNDORECORD);
            hr = IFileOperation_RenameItem(op, si, name, NULL);
            if (SUCCEEDED(hr)) hr = IFileOperation_PerformOperations(op);
            BOOL aborted = FALSE;
            IFileOperation_GetAnyOperationsAborted(op, &aborted);
            done = SUCCEEDED(hr) && !aborted && GetFileAttributesW(to) != INVALID_FILE_ATTRIBUTES;
            trace("downloads: rename %ls -> %ls: 0x%08lx%s", g_renameOld, name, hr, aborted ? ", cancelled" : done ? "" : ", not renamed");
        } else {
            trace("downloads: rename %ls: can't start (0x%08lx)", g_renameOld, hr);
        }
        if (si) IShellItem_Release(si);
        if (op) IFileOperation_Release(op);
    }
    g_busy = FALSE;
    if (!g_list) return;
    if (GetForegroundWindow() != w) SetForegroundWindow(w);
    if (done) refresh_list(name);
    else if (again) rename_start(item_named(g_renameOld), g_renameTyped);
}

/* Explorer's full right-click menu for a file (Open with, Send to, Copy, Delete, Rename, Properties...), with "Show
   in folder" on top. The panel closes after a command, and stays open if the menu is dismissed or for Rename. */
static void item_menu(HWND w, int i, POINT pt)
{
    wchar_t path[MAX_PATH * 2];
    item_path(i, path, ARRAYSIZE(path));
    IShellItem *si = NULL;
    IContextMenu *cm = NULL;
    if (FAILED(SHCreateItemFromParsingName(path, NULL, &IID_IShellItem, (void **)&si))) return;
    if (FAILED(IShellItem_BindToHandler(si, NULL, &BHID_SFUIObject, &IID_IContextMenu, (void **)&cm))) {
        IShellItem_Release(si);
        return;
    }
    enum { SHOW_IN_FOLDER = 1, FIRST = 100, LAST = 0x7FFF };
    HMENU m = CreatePopupMenu();
    AppendMenuW(m, MF_STRING, SHOW_IN_FOLDER, L"Show in &folder");
    AppendMenuW(m, MF_SEPARATOR, 0, NULL);
    UINT flags = CMF_NORMAL | CMF_CANRENAME |                         /* Rename: done here (rename_start) */
                 (GetKeyState(VK_SHIFT) < 0 ? CMF_EXTENDEDVERBS : 0);  /* Shift: the extra verbs */
    IContextMenu_QueryContextMenu(cm, m, 2, FIRST, LAST, flags);
    IContextMenu_QueryInterface(cm, &IID_IContextMenu3, (void **)&g_cm3);
    if (!g_cm3) IContextMenu_QueryInterface(cm, &IID_IContextMenu2, (void **)&g_cm2);
    g_busy = TRUE;
    int cmd = TrackPopupMenuEx(m, TPM_RETURNCMD | TPM_RIGHTBUTTON, pt.x, pt.y, w, NULL);
    if (g_cm3) { IContextMenu3_Release(g_cm3); g_cm3 = NULL; }
    if (g_cm2) { IContextMenu2_Release(g_cm2); g_cm2 = NULL; }
    BOOL rename = FALSE;
    if (cmd >= FIRST) {
        wchar_t verb[64] = L"";
        IContextMenu_GetCommandString(cm, cmd - FIRST, GCS_VERBW, NULL, (LPSTR)verb, 64);
        rename = !_wcsicmp(verb, L"rename");               /* Explorer's own needs its folder window to edit in */
        if (rename) trace("downloads: rename on %ls", g_items[i].name);
    }
    if (cmd >= FIRST && !rename) {
        CMINVOKECOMMANDINFOEX ici = { sizeof ici };
        ici.fMask = CMIC_MASK_UNICODE | CMIC_MASK_PTINVOKE | CMIC_MASK_ASYNCOK |
                    (GetKeyState(VK_CONTROL) < 0 ? CMIC_MASK_CONTROL_DOWN : 0) |
                    (GetKeyState(VK_SHIFT) < 0 ? CMIC_MASK_SHIFT_DOWN : 0);
        ici.hwnd = w;
        ici.lpVerb = MAKEINTRESOURCEA(cmd - FIRST);
        ici.lpVerbW = MAKEINTRESOURCEW(cmd - FIRST);
        ici.lpDirectoryW = g_folder;
        ici.nShow = SW_SHOWNORMAL;
        ici.ptInvoke = pt;
        wchar_t verb[64] = L"";
        IContextMenu_GetCommandString(cm, cmd - FIRST, GCS_VERBW, NULL, (LPSTR)verb, 64);
        HRESULT hr = IContextMenu_InvokeCommand(cm, (CMINVOKECOMMANDINFO *)&ici);
        trace("downloads: %ls on %ls -> 0x%08lx", verb[0] ? verb : L"(menu item)", g_items[i].name, hr);
    }
    g_busy = FALSE;
    DestroyMenu(m);
    IContextMenu_Release(cm);
    IShellItem_Release(si);
    if (cmd == SHOW_IN_FOLDER) open_item(i, TRUE);
    else if (rename && GetForegroundWindow() == w) rename_start(i, NULL);
    else if (cmd || GetForegroundWindow() != w) panel_close();
}

/* The row under a point (list client coordinates), anywhere across it. In tile view the list itself only counts
   the icon and the name as the item, so the empty right side of a row would do nothing. */
static int row_at(POINT pt)
{
    RECT client, r;
    GetClientRect(g_list, &client);
    if (pt.x < client.left || pt.x >= client.right) return -1;
    int n = ListView_GetItemCount(g_list);
    for (int i = 0; i < n; i++)
        if (ListView_GetItemRect(g_list, i, &r, LVIR_BOUNDS) && pt.y >= r.top && pt.y < r.bottom) return i;
    return -1;
}

/* Mouse on a row but off its icon and name: hovering and right-clicking are passed on as if over the icon; a
   left click opens the file, or drags it if the mouse moves with the button down. */
static LRESULT CALLBACK list_proc(HWND h, UINT msg, WPARAM wp, LPARAM lp, UINT_PTR id, DWORD_PTR ref)
{
    (void)id; (void)ref;
    switch (msg) {
    case WM_MOUSEMOVE: case WM_MOUSEHOVER: case WM_RBUTTONDOWN: case WM_RBUTTONUP:
    case WM_LBUTTONDOWN: case WM_LBUTTONUP: case WM_LBUTTONDBLCLK: {
        POINT pt = { GET_X_LPARAM(lp), GET_Y_LPARAM(lp) };
        LVHITTESTINFO hit = { 0 };
        hit.pt = pt;
        if (ListView_HitTest(h, &hit) >= 0) break;                    /* on the icon or the name: as usual */
        int i = row_at(pt);
        if (i < 0) break;
        if (msg == WM_LBUTTONDOWN) {
            ListView_SetItemState(h, -1, 0, LVIS_SELECTED | LVIS_FOCUSED);
            ListView_SetItemState(h, i, LVIS_SELECTED | LVIS_FOCUSED, LVIS_SELECTED | LVIS_FOCUSED);
            POINT sp = pt;
            ClientToScreen(h, &sp);
            if (DragDetect(h, sp)) drag_item(GetParent(h), i);
            else open_item(i, FALSE);
            return 0;
        }
        if (msg == WM_LBUTTONUP || msg == WM_LBUTTONDBLCLK) return 0;
        RECT ir;
        if (ListView_GetItemRect(h, i, &ir, LVIR_ICON)) lp = MAKELPARAM((ir.left + ir.right) / 2, pt.y);
        break;
    }
    case WM_NCDESTROY:
        RemoveWindowSubclass(h, list_proc, 1);
        break;
    }
    return DefSubclassProc(h, msg, wp, lp);
}

static void button_clicked(HWND w, const char *how)
{
    BOOL justClosed = g_closedBy == w && GetTickCount64() - g_closedAt < 500;
    trace("downloads: button %s (list %s%s)", how, g_open == w ? "open" : "closed", justClosed ? ", just closed" : "");
    if (g_open == w) panel_close();
    else if (!justClosed && from_taskbar(w)) panel_open(w);
}

/* The hover preview: the folder's name and its newest few items, like a small copy of the panel. (Without it the
   taskbar shows a blank picture of the invisible button window.) Drawn with GDI on white, then made opaque. */
static HBITMAP preview_bitmap(int maxW, int maxH)
{
    int W = maxW, H = maxH;
    if (W <= 0 || H <= 0) return NULL;
    if (H > W) H = W;                                                  /* landscape-ish */
    BITMAPINFO bi = { { sizeof bi.bmiHeader, W, -H, 1, 32, BI_RGB } };
    void *bits = NULL;
    HDC dc = CreateCompatibleDC(NULL);
    HBITMAP bmp = CreateDIBSection(dc, &bi, DIB_RGB_COLORS, &bits, NULL, 0);
    if (!bmp) { DeleteDC(dc); return NULL; }
    HGDIOBJ oldBmp = SelectObject(dc, bmp);
    RECT all = { 0, 0, W, H };
    FillRect(dc, &all, GetSysColorBrush(COLOR_WINDOW));
    int line = H / 7 < 14 ? 14 : H / 7, pad = line / 3, icon = line - 4;
    HFONT title = CreateFontW(-(line * 3 / 4), 0, 0, 0, FW_SEMIBOLD, 0, 0, 0, DEFAULT_CHARSET, 0, 0, CLEARTYPE_QUALITY, 0, L"Segoe UI");
    HFONT body = CreateFontW(-(line * 3 / 5), 0, 0, 0, FW_NORMAL, 0, 0, 0, DEFAULT_CHARSET, 0, 0, CLEARTYPE_QUALITY, 0, L"Segoe UI");
    SetBkMode(dc, TRANSPARENT);
    SetTextColor(dc, GetSysColor(COLOR_WINDOWTEXT));
    wchar_t folder[MAX_PATH];
    downloads_folder(folder, MAX_PATH);
    const wchar_t *name = PathFindFileNameW(folder);
    HGDIOBJ oldFont = SelectObject(dc, title);
    RECT r = { pad, pad / 2, W - pad, pad / 2 + line };
    DrawTextW(dc, name && *name ? name : L"Downloads", -1, &r, DT_SINGLELINE | DT_VCENTER | DT_END_ELLIPSIS | DT_NOPREFIX);
    SelectObject(dc, body);
    DlItem items[6];
    int rows = (H - r.bottom) / line, n = downloads_collect(folder, g_set.dlSort, g_set.dlDescending, items, rows < 6 ? rows : 6);
    if (!n) {
        RECT e = { pad, r.bottom, W - pad, r.bottom + line };
        SetTextColor(dc, GetSysColor(COLOR_GRAYTEXT));
        DrawTextW(dc, L"Nothing here yet.", -1, &e, DT_SINGLELINE | DT_VCENTER | DT_NOPREFIX);
    }
    for (int i = 0; i < n; i++) {
        int y = r.bottom + i * line;
        wchar_t path[MAX_PATH * 2];
        swprintf_s(path, ARRAYSIZE(path), L"%s\\%s", folder, items[i].name);
        SHFILEINFOW sfi = { 0 };
        if (SHGetFileInfoW(path, 0, &sfi, sizeof sfi, SHGFI_ICON | SHGFI_SMALLICON) && sfi.hIcon) {
            DrawIconEx(dc, pad, y + (line - icon) / 2, sfi.hIcon, icon, icon, 0, NULL, DI_NORMAL);
            DestroyIcon(sfi.hIcon);
        }
        RECT t = { pad + icon + pad / 2, y, W - pad, y + line };
        DrawTextW(dc, items[i].name, -1, &t, DT_SINGLELINE | DT_VCENTER | DT_END_ELLIPSIS | DT_NOPREFIX);
    }
    GdiFlush();
    for (int i = 0; i < W * H; i++) ((BYTE *)bits)[i * 4 + 3] = 255;   /* all opaque: GDI leaves alpha at 0 */
    SelectObject(dc, oldFont);
    SelectObject(dc, oldBmp);
    DeleteObject(title);
    DeleteObject(body);
    DeleteDC(dc);
    return bmp;
}

static void preview_send(HWND w, int maxW, int maxH)
{
    HBITMAP bmp = preview_bitmap(maxW, maxH);
    if (!bmp) return;
    DwmSetIconicThumbnail(w, bmp, 0);
    DeleteObject(bmp);
}

/* --preview: the hover preview as a PNG, at a typical size. */
void downloads_write_preview(const wchar_t *dir)
{
    static const CLSID png = { 0x557cf406, 0x1a04, 0x11d3, { 0x9a, 0x73, 0x00, 0x00, 0xf8, 0x1e, 0xf3, 0x2e } };
    HBITMAP bmp = preview_bitmap(MulDiv(200, GetDpiForSystem(), 96), MulDiv(140, GetDpiForSystem(), 96));
    if (!bmp) return;
    GpBitmap *gb = NULL;
    GdipCreateBitmapFromHBITMAP(bmp, NULL, &gb);
    wchar_t path[MAX_PATH];
    swprintf_s(path, MAX_PATH, L"%s\\downloads-hover-preview.png", dir);
    if (gb) { GdipSaveImageToFile(gb, path, &png, NULL); GdipDisposeImage(gb); }
    DeleteObject(bmp);
}

#define TIMER_ALL_DESKTOPS 2                                    /* put the button window on every desktop */

static LRESULT CALLBACK button_proc(HWND w, UINT msg, WPARAM wp, LPARAM lp)
{
    switch (msg) {
    case WM_ACTIVATE:
        if (LOWORD(wp) != WA_INACTIVE) {
            /* Only a click on this monitor's taskbar opens it: Windows also hands the focus to these windows when
               another one closes. And clicking the button while its panel is open first takes the focus away
               (closing it), then activates the button again: that's a "close", not a reopen. */
            if (!g_open && from_taskbar(w) && !(g_closedBy == w && GetTickCount64() - g_closedAt < 500)) {
                g_previous = (HWND)lp;
                panel_open(w);
            }
        } else if (g_open == w && !g_dragging && !g_busy) {
            panel_close();
            g_closedBy = w;
            g_closedAt = GetTickCount64();
        }
        return 0;
    case WM_SYSCOMMAND:
        /* A click on the button while this window has the focus comes as "minimize": with the list open that's
           "close it"; with it closed (the focus stays here after a file is opened or a command is used) it's
           "open it". Unless the click itself just closed it (focus to the taskbar first, then this). */
        if ((wp & 0xFFF0) == SC_MINIMIZE) {
            button_clicked(w, "minimize");
            return 0;
        }
        if ((wp & 0xFFF0) == SC_RESTORE) { if (!g_open) panel_open(w); return 0; }
        break;
    case WM_SIZE:
        if (wp == SIZE_MINIMIZED) {                                   /* minimized some other way: undo it, same idea */
            ShowWindow(w, SW_SHOWNOACTIVATE);
            Button *b = button_of(w);
            if (b && g_open != w) collapse_place(w, b->mon);
            button_clicked(w, "minimized");
            return 0;
        }
        break;
    case WM_COMMAND:
        if (LOWORD(wp) == IDCANCEL) { panel_dismiss(); return 0; }
        if (LOWORD(wp) == IDOK && g_list && GetFocus() == g_list) {      /* Enter on a file */
            open_item(ListView_GetNextItem(g_list, -1, LVNI_SELECTED), FALSE);
            return 0;
        }
        break;
    case WM_NOTIFY: {
        NMHDR *n = (NMHDR *)lp;
        if (n->idFrom != ID_LIST) break;
        if (n->code == LVN_ITEMACTIVATE) open_item(((NMITEMACTIVATE *)lp)->iItem, FALSE);
        else if (n->code == LVN_BEGINDRAG) drag_item(w, ((NMLISTVIEW *)lp)->iItem);
        else if (n->code == LVN_KEYDOWN && ((NMLVKEYDOWN *)lp)->wVKey == VK_ESCAPE) panel_dismiss();
        else if (n->code == LVN_KEYDOWN && ((NMLVKEYDOWN *)lp)->wVKey == VK_F2)
            rename_start(ListView_GetNextItem(g_list, -1, LVNI_SELECTED), NULL);
        else if (n->code == LVN_BEGINLABELEDIT) {
            if (!g_wantEdit) return TRUE;                             /* only Rename and F2 start it, not a click */
            HWND e = ListView_GetEditControl(g_list);
            if (e) {
                if (g_editText[0]) SetWindowTextW(e, g_editText);
                SendMessageW(e, EM_LIMITTEXT, MAX_PATH - 1, 0);
                SetWindowSubclass(e, edit_proc, 2, 0);
                PostMessageW(w, WM_DL_SELECT, ((NMLVDISPINFOW *)lp)->item.iItem, 0);
            }
            return FALSE;
        } else if (n->code == LVN_ENDLABELEDIT) {
            NMLVDISPINFOW *d = (NMLVDISPINFOW *)lp;
            int i = d->item.iItem;
            if (d->item.pszText && i >= 0 && i < g_nitems) {          /* NULL: Esc */
                item_path(i, g_renameFrom, ARRAYSIZE(g_renameFrom));
                wcscpy_s(g_renameOld, MAX_PATH, g_items[i].name);
                wcsncpy_s(g_renameTyped, MAX_PATH, d->item.pszText, _TRUNCATE);
                g_renameDir = g_items[i].dir;
                PostMessageW(w, WM_DL_RENAME, 0, 0);
            }
            return FALSE;                                             /* the list is refilled after the rename */
        }
        return 0;
    }
    case WM_DL_SELECT: {                                              /* the name without its extension, as Explorer */
        HWND e = g_list ? ListView_GetEditControl(g_list) : NULL;
        if (e) {
            wchar_t text[MAX_PATH];
            GetWindowTextW(e, text, MAX_PATH);
            const wchar_t *dot = wcsrchr(text, L'.');
            int end = (int)wcslen(text);
            if ((int)wp >= 0 && (int)wp < g_nitems && !g_items[(int)wp].dir && dot && dot > text) end = (int)(dot - text);
            SendMessageW(e, EM_SETSEL, 0, end);
        }
        return 0;
    }
    case WM_DL_RENAME:
        rename_finish(w);
        return 0;
    case WM_CONTEXTMENU:                                              /* right-click or the menu key on a file */
        if (g_list && (HWND)wp == g_list) {
            POINT pt = { GET_X_LPARAM(lp), GET_Y_LPARAM(lp) };
            int i = -1;
            if (lp == -1) {                                           /* from the keyboard: the selected file */
                RECT r;
                i = ListView_GetNextItem(g_list, -1, LVNI_SELECTED);
                if (i >= 0 && ListView_GetItemRect(g_list, i, &r, LVIR_LABEL)) {
                    pt.x = r.left; pt.y = r.bottom;
                    ClientToScreen(g_list, &pt);
                }
            } else {
                LVHITTESTINFO hit = { 0 };
                hit.pt = pt;
                ScreenToClient(g_list, &hit.pt);
                i = ListView_HitTest(g_list, &hit);
                if (i < 0) i = row_at(hit.pt);
            }
            if (i >= 0) item_menu(w, i, pt);
            return 0;
        }
        break;
    case WM_INITMENUPOPUP: case WM_DRAWITEM: case WM_MEASUREITEM: case WM_MENUCHAR:
        /* Explorer's menu draws some of its own items (Open with, Send to, icons) */
        if (g_cm3) {
            LRESULT r = 0;
            if (SUCCEEDED(IContextMenu3_HandleMenuMsg2(g_cm3, msg, wp, lp, &r))) return r;
        } else if (g_cm2 && msg != WM_MENUCHAR) {
            if (SUCCEEDED(IContextMenu2_HandleMenuMsg(g_cm2, msg, wp, lp))) return msg == WM_INITMENUPOPUP ? 0 : TRUE;
        }
        break;
    case WM_KEYDOWN:
        if (wp == VK_ESCAPE) { panel_dismiss(); return 0; }
        break;
    case WM_CTLCOLORSTATIC:
        SetBkColor((HDC)wp, GetSysColor(COLOR_WINDOW));
        SetTextColor((HDC)wp, GetSysColor(COLOR_WINDOWTEXT));
        return (LRESULT)GetSysColorBrush(COLOR_WINDOW);
    case WM_DWMSENDICONICTHUMBNAIL:                                   /* the taskbar's hover preview */
        preview_send(w, HIWORD(lp), LOWORD(lp));
        return 0;
    case WM_TIMER:
        if (wp == 1) DwmInvalidateIconicBitmaps(w);
        else if (wp == TIMER_ALL_DESKTOPS) {
            /* On every virtual desktop, so the button is on each desktop's taskbar, not just the one Jig Rack started
               on. Only this window, for as long as it lives: no setting of Windows' is changed. Explorer needs a
               moment to know a new window, so this tries again for a few seconds. */
            UINT_PTR tries = (UINT_PTR)GetPropW(w, L"JigRackPinTries") + 1;
            SetPropW(w, L"JigRackPinTries", (HANDLE)tries);
            if (desktops_pin_window(w, TRUE) || tries >= 10) {
                KillTimer(w, TIMER_ALL_DESKTOPS);
                RemovePropW(w, L"JigRackPinTries");
            }
        }
        return 0;
    case WM_CLOSE:
        panel_close();
        return 0;                                                     /* the button stays */
    case WM_DESTROY:
        set_window_props(w, FALSE);
        return 0;
    }
    return DefWindowProcW(w, msg, wp, lp);
}

/* Which monitors get a button window, so that each taskbar has exactly one Downloads button. Windows shows a
   window's button on the taskbars its multi-monitor setting says: every taskbar (its default), the main one plus
   the one where the window is, or only where it is. More than one of these windows on a taskbar would be combined
   into one button that, clicked, shows their blank thumbnails instead of the list. */
int downloads_button_plan(int monitors, DWORD taskbarOnAll, DWORD mode, BOOL allMonitors)
{
    if (monitors < 2 || !taskbarOnAll || !allMonitors) return DL_PLAN_MAIN;
    if (mode == 0) return DL_PLAN_MAIN;     /* every taskbar shows every app: one window is on all of them */
    if (mode == 1) return DL_PLAN_OTHERS;   /* the main taskbar shows them all; each other one its own */
    return DL_PLAN_EACH;                    /* only where the window is */
}

static BOOL CALLBACK add_monitor(HMONITOR mon, HDC dc, LPRECT r, LPARAM lp)
{
    (void)dc; (void)r;
    if (g_nbuttons >= (int)ARRAYSIZE(g_buttons)) return FALSE;
    MONITORINFO mi = { sizeof mi };
    GetMonitorInfoW(mon, &mi);
    BOOL main = (mi.dwFlags & MONITORINFOF_PRIMARY) != 0;
    if ((lp == DL_PLAN_MAIN && !main) || (lp == DL_PLAN_OTHERS && main)) return TRUE;
    Button *b = &g_buttons[g_nbuttons];
    ZeroMemory(b, sizeof *b);
    b->mon = mon;
    /* An app window, so it gets a taskbar button (Windows 11 ignores ITaskbarList tabs for tool windows).
       WS_MINIMIZEBOX lets the taskbar "minimize" it when the button is clicked again, which closes the panel. */
    b->hwnd = CreateWindowExW(WS_EX_APPWINDOW | WS_EX_LAYERED | WS_EX_TRANSPARENT, L"JigRackDownloads", L"\x200B", /* an invisible title: the taskbar shows just the icon (it skips untitled windows) */
                              WS_POPUP | WS_MINIMIZEBOX | WS_SYSMENU, mi.rcWork.right - 1, mi.rcWork.bottom - 1, 1, 1,
                              NULL, NULL, g_inst, NULL);
    if (!b->hwnd) return TRUE;
    set_window_props(b->hwnd, TRUE);
    BOOL on = TRUE;
    /* Hovering over the button shows a preview: ours (preview_send), not a picture of this invisible window. */
    DwmSetWindowAttribute(b->hwnd, DWMWA_FORCE_ICONIC_REPRESENTATION, &on, sizeof on);
    DwmSetWindowAttribute(b->hwnd, DWMWA_HAS_ICONIC_BITMAP, &on, sizeof on);
    DwmSetWindowAttribute(b->hwnd, DWMWA_DISALLOW_PEEK, &on, sizeof on);
    SetTimer(b->hwnd, 1, 30000, NULL);                               /* the preview catches up with new downloads */
    if (g_set.dlAllDesktops && desktops_available()) SetTimer(b->hwnd, TIMER_ALL_DESKTOPS, 500, NULL);
    UINT dx = 96, dy;
    GetDpiForMonitor(mon, MDT_EFFECTIVE_DPI, &dx, &dy);
    b->big = downloads_load_icon(GetSystemMetricsForDpi(SM_CXICON, dx));
    b->little = downloads_load_icon(GetSystemMetricsForDpi(SM_CXSMICON, dx));
    SendMessageW(b->hwnd, WM_SETICON, ICON_BIG, (LPARAM)b->big);
    SendMessageW(b->hwnd, WM_SETICON, ICON_SMALL, (LPARAM)b->little);
    collapse_place(b->hwnd, mon);
    g_nbuttons++;
    return TRUE;
}

static void buttons_destroy(void)
{
    panel_close();
    for (int i = 0; i < g_nbuttons; i++) {
        DestroyWindow(g_buttons[i].hwnd);
        if (g_buttons[i].big) DestroyIcon(g_buttons[i].big);
        if (g_buttons[i].little) DestroyIcon(g_buttons[i].little);
    }
    g_nbuttons = 0;
}

void downloads_init(HINSTANCE inst)
{
    g_inst = inst;
    WNDCLASSW wc = {0};
    wc.lpfnWndProc = button_proc;
    wc.hInstance = inst;
    wc.hCursor = LoadCursorW(NULL, IDC_ARROW);
    wc.hbrBackground = (HBRUSH)(COLOR_WINDOW + 1);
    wc.lpszClassName = L"JigRackDownloads";
    RegisterClassW(&wc);
}

/* (Re)make the buttons for the current settings and monitors: at start, after a settings change, when the
   monitors change and when Explorer restarts. */
void downloads_apply(void)
{
    buttons_destroy();
    if (!g_set.dlButton) { downloads_jumplist(); return; }
    DWORD on = 1, mode = 0, size = sizeof(DWORD);                     /* Windows' defaults when they aren't set */
    const wchar_t *key = L"Software\\Microsoft\\Windows\\CurrentVersion\\Explorer\\Advanced";
    RegGetValueW(HKEY_CURRENT_USER, key, L"MMTaskbarEnabled", RRF_RT_REG_DWORD, NULL, &on, &size);
    size = sizeof(DWORD);
    RegGetValueW(HKEY_CURRENT_USER, key, L"MMTaskbarMode", RRF_RT_REG_DWORD, NULL, &mode, &size);
    int plan = downloads_button_plan(GetSystemMetrics(SM_CMONITORS), on, mode, g_set.dlAllMonitors);
    EnumDisplayMonitors(NULL, NULL, add_monitor, plan);
    static const char *plans[] = { "each monitor", "the main monitor", "each monitor but the main one" };
    trace("downloads: taskbar on all monitors %lu, mode %lu: a button on %s, %d window(s)", on, mode, plans[plan], g_nbuttons);
    downloads_jumplist();
}

BOOL downloads_is_message(MSG *m)
{
    if (g_list && ListView_GetEditControl(g_list)) return FALSE;      /* naming an item: Enter and Esc are the editor's */
    return g_open && IsDialogMessageW(g_open, m);
}

/* ---------------------------------------------------------------- the right-click menu (jump list) ------------ */
/* Right-clicking a taskbar button shows its jump list, so that's where the Mac stack's menu goes: Sort by (the
   current one ticked), Open Downloads and Settings. Each entry runs "JigRack.exe --downloads <command>", which
   hands the command to the running copy (downloads_command) and exits. */

const wchar_t *DL_SORT_LABELS[DL_SORTS] = { L"Date Created", L"Date Modified", L"Name", L"Kind", L"Size" };
static const wchar_t *COMMANDS[DL_CMDS] = { L"sort-added", L"sort-modified", L"sort-name", L"sort-kind", L"sort-size",
                                            L"descending", L"ascending", L"open", L"settings" };

int downloads_command_id(const wchar_t *name)
{
    for (int i = 0; i < DL_CMDS; i++) if (!wcscmp(name, COMMANDS[i])) return i;
    return -1;
}
static const PROPERTYKEY PK_TITLE = { { 0xF29F85E0, 0x4FF9, 0x1068, { 0xAB, 0x91, 0x08, 0x00, 0x2B, 0x27, 0xB3, 0xD9 } }, 2 };

static IShellLinkW *jump_link(const wchar_t *title, const wchar_t *command, const wchar_t *iconPath, int iconIndex)
{
    IShellLinkW *l = NULL;
    if (FAILED(CoCreateInstance(&CLSID_ShellLink, NULL, CLSCTX_INPROC_SERVER, &IID_IShellLinkW, (void **)&l))) return NULL;
    wchar_t exe[MAX_PATH], args[64];
    GetModuleFileNameW(NULL, exe, MAX_PATH);
    swprintf_s(args, 64, L"--downloads %s", command);
    IShellLinkW_SetPath(l, exe);
    IShellLinkW_SetArguments(l, args);
    IShellLinkW_SetDescription(l, title);
    if (iconPath) IShellLinkW_SetIconLocation(l, iconPath, iconIndex);
    IPropertyStore *ps = NULL;
    if (SUCCEEDED(IShellLinkW_QueryInterface(l, &IID_IPropertyStore, (void **)&ps))) {
        PROPVARIANT v;
        PropVariantInit(&v);
        v.vt = VT_LPWSTR;
        v.pwszVal = (LPWSTR)title;
        IPropertyStore_SetValue(ps, &PK_TITLE, &v);
        IPropertyStore_Commit(ps);
        IPropertyStore_Release(ps);
    }
    return l;
}

/* A separator line in the jump list's tasks. */
static IShellLinkW *jump_separator(void)
{
    static const PROPERTYKEY PK_SEPARATOR = { { 0x9F4C2855, 0x9F79, 0x4B39, { 0xA8, 0xD0, 0xE1, 0xD4, 0x2D, 0xE1, 0xD5, 0xF3 } }, 6 };
    IShellLinkW *l = NULL;
    if (FAILED(CoCreateInstance(&CLSID_ShellLink, NULL, CLSCTX_INPROC_SERVER, &IID_IShellLinkW, (void **)&l))) return NULL;
    IPropertyStore *ps = NULL;
    if (SUCCEEDED(IShellLinkW_QueryInterface(l, &IID_IPropertyStore, (void **)&ps))) {
        PROPVARIANT v;
        PropVariantInit(&v);
        v.vt = VT_BOOL;
        v.boolVal = VARIANT_TRUE;
        IPropertyStore_SetValue(ps, &PK_SEPARATOR, &v);
        IPropertyStore_Commit(ps);
        IPropertyStore_Release(ps);
    }
    return l;
}

static void collect(IObjectCollection *c, IShellLinkW *l)
{
    if (!l) return;
    IObjectCollection_AddObject(c, (IUnknown *)l);
    IShellLinkW_Release(l);
}

void downloads_jumplist(void)
{
    ICustomDestinationList *dl = NULL;
    if (FAILED(CoCreateInstance(&CLSID_DestinationList, NULL, CLSCTX_INPROC_SERVER, &IID_ICustomDestinationList, (void **)&dl)))
        return;
    ICustomDestinationList_SetAppID(dl, DL_APPID);
    if (!g_set.dlButton) {
        ICustomDestinationList_DeleteList(dl, DL_APPID);
        ICustomDestinationList_Release(dl);
        return;
    }
    UINT slots = 0;
    IObjectArray *removed = NULL;
    if (SUCCEEDED(ICustomDestinationList_BeginList(dl, &slots, &IID_IObjectArray, (void **)&removed))) {
        wchar_t iconPath[MAX_PATH], exe[MAX_PATH];
        int iconIndex;
        downloads_icon_location(iconPath, MAX_PATH, &iconIndex);
        GetModuleFileNameW(NULL, exe, MAX_PATH);
        /* All in the Tasks section: a custom category ("Sort by") is refused (E_ACCESSDENIED) when Windows' "show
           recently opened items" is off, and tasks always show. Sort first, a separator, then the folder. */
        IObjectCollection *tasks = NULL;
        CoCreateInstance(&CLSID_EnumerableObjectCollection, NULL, CLSCTX_INPROC_SERVER, &IID_IObjectCollection, (void **)&tasks);
        HRESULT hr = E_FAIL;
        if (tasks) {
            static const int order[DL_SORTS] = { DL_SORT_ADDED, DL_SORT_MODIFIED, DL_SORT_NAME, DL_SORT_SIZE, DL_SORT_KIND };
            wchar_t title[64];
            for (int k = 0; k < DL_SORTS; k++) {
                int i = order[k];
                swprintf_s(title, 64, L"%sSort by %s", i == g_set.dlSort ? L"\x2713 " : L"\x2003 ", DL_SORT_LABELS[i]);
                collect(tasks, jump_link(title, COMMANDS[DL_CMD_SORT_ADDED + i], NULL, 0));
            }
            collect(tasks, jump_separator());
            for (int d = 1; d >= 0; d--) {                                /* "Newest first", "Oldest first" */
                swprintf_s(title, 64, L"%s%s", !d == !g_set.dlDescending ? L"\x2713 " : L"\x2003 ", downloads_order_label(g_set.dlSort, d));
                collect(tasks, jump_link(title, COMMANDS[d ? DL_CMD_DESCENDING : DL_CMD_ASCENDING], NULL, 0));
            }
            collect(tasks, jump_separator());
            wchar_t open[MAX_PATH + 8], folder[MAX_PATH];
            downloads_folder(folder, MAX_PATH);
            const wchar_t *name = PathFindFileNameW(folder);
            swprintf_s(open, ARRAYSIZE(open), L"Open %s", name && *name ? name : L"Downloads");
            collect(tasks, jump_link(open, COMMANDS[DL_CMD_OPEN], iconPath, iconIndex));
            collect(tasks, jump_link(L"Downloads settings\x2026", COMMANDS[DL_CMD_SETTINGS], exe, 0));
            hr = ICustomDestinationList_AddUserTasks(dl, (IObjectArray *)tasks);
            IObjectCollection_Release(tasks);
        }
        HRESULT commit = ICustomDestinationList_CommitList(dl);
        trace("downloads: jump list (sort %ls): tasks 0x%08lx, commit 0x%08lx", DL_SORT_LABELS[g_set.dlSort], hr, commit);
        if (removed) IObjectArray_Release(removed);
    }
    ICustomDestinationList_Release(dl);
}

void downloads_command(int cmd)
{
    if (cmd < 0 || cmd >= DL_CMDS) return;
    trace("downloads: command %ls", COMMANDS[cmd]);
    if (cmd <= DL_CMD_ASCENDING) {
        if (cmd <= DL_CMD_SORT_SIZE) {
            g_set.dlSort = cmd - DL_CMD_SORT_ADDED;
            g_set.dlDescending = downloads_default_descending(g_set.dlSort);
        } else {
            g_set.dlDescending = cmd == DL_CMD_DESCENDING;
        }
        settings_save(&g_set);
        downloads_jumplist();
        settings_window_refresh();
    } else if (cmd == DL_CMD_OPEN) {
        wchar_t folder[MAX_PATH];
        downloads_folder(folder, MAX_PATH);
        ShellExecuteW(NULL, NULL, folder, NULL, NULL, SW_SHOWNORMAL);
    } else if (cmd == DL_CMD_SETTINGS) {
        settings_window_open_page(g_inst, 2);
    }
}
