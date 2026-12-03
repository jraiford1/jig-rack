/* Jig Rack -- desktop tidy: file what piles up on the desktop into a few folders on it, now and then or on demand,
 * with an undo.
 * Copyright (C) 2026 Jon Raiford. GPL-3.0-or-later; see LICENSE.
 *
 *   Builds\<module>   named like a LabWare module or build: M0766-..., P0697_..., T0085... (and .war files in Builds)
 *   Installers        .exe .msi .msix
 *   Documents         .pdf .docx .doc .txt .csv .xlsx .xls .md .rtf
 *   Presentations     .pptx .ppt
 *   Images & Video    .png .jpg .jpeg .gif .bmp .svg .webp .mp4 .mov .webm .avi
 *   Logs              .log
 *   Other             everything else
 *
 * Shortcuts, the folders themselves, hidden and system files, partial downloads and anything changed in the last 10
 * minutes are left where they are. Each item is renamed into its folder (the same volume, so a OneDrive file that's
 * only in the cloud stays that way), with " (2)" added if the name is taken. Each move is written to
 * %LOCALAPPDATA%\Jig Rack\tidy-moves.txt as it happens, so "Undo last tidy" can put a run back even if it was cut off.
 * It runs on a worker thread: on a synced desktop a move can take seconds.
 */
#include "jigrack.h"
#include <shlobj.h>
#include <process.h>
#pragma comment(lib, "shell32.lib")
#pragma comment(lib, "ole32.lib")

#define TIDY_GRACE_MIN 10

static const wchar_t *FOLDERS[] = { L"Builds", L"Installers", L"Documents", L"Presentations", L"Images & Video", L"Logs", L"Other" };
static const struct { const wchar_t *folder, *exts; } KINDS[] = {
    { L"Builds",         L".war;" },
    { L"Installers",     L".exe;.msi;.msix;" },
    { L"Documents",      L".pdf;.docx;.doc;.txt;.csv;.xlsx;.xls;.md;.rtf;" },
    { L"Presentations",  L".pptx;.ppt;" },
    { L"Images & Video", L".png;.jpg;.jpeg;.gif;.bmp;.svg;.webp;.mp4;.mov;.webm;.avi;" },
    { L"Logs",           L".log;" },
};
static const wchar_t *KEEP = L".lnk;.url;.ini;";
static const wchar_t *PARTIAL = L".crdownload;.part;.partial;.tmp;.download;.opdownload;";

static wchar_t g_movesFile[MAX_PATH];
static volatile LONG g_busy;

void tidy_use_moves_file(const wchar_t *path) { wcsncpy_s(g_movesFile, MAX_PATH, path, _TRUNCATE); }
static const wchar_t *moves_file(void)
{
    if (!g_movesFile[0]) {
        PWSTR base = NULL;
        if (SHGetKnownFolderPath(&FOLDERID_LocalAppData, 0, NULL, &base) == S_OK) {
            swprintf_s(g_movesFile, MAX_PATH, L"%s\\Jig Rack\\tidy-moves.txt", base);
            CoTaskMemFree(base);
        }
    }
    return g_movesFile;
}

void tidy_desktop_folder(wchar_t *out, int cch)
{
    PWSTR p = NULL;
    out[0] = 0;
    if (SHGetKnownFolderPath(&FOLDERID_Desktop, 0, NULL, &p) == S_OK) { wcsncpy_s(out, cch, p, _TRUNCATE); CoTaskMemFree(p); }
}

/* ".pdf" in ".pdf;.docx;" */
static BOOL in_list(const wchar_t *ext, const wchar_t *list)
{
    if (!ext || !*ext) return FALSE;
    wchar_t k[40];
    swprintf_s(k, ARRAYSIZE(k), L"%s;", ext);
    _wcslwr_s(k, ARRAYSIZE(k));
    return wcsstr(list, k) != NULL;
}

/* Where an item goes, relative to the desktop ("Builds\M0766", "Documents"); FALSE if it stays. */
BOOL tidy_destination(const wchar_t *name, BOOL dir, wchar_t *out, int cch)
{
    out[0] = 0;
    for (int i = 0; i < (int)ARRAYSIZE(FOLDERS); i++) if (!_wcsicmp(name, FOLDERS[i])) return FALSE;
    const wchar_t *ext = dir ? NULL : wcsrchr(name, L'.');
    if (ext && (in_list(ext, KEEP) || in_list(ext, PARTIAL))) return FALSE;
    wchar_t c = towupper(name[0]);
    if ((c == L'M' || c == L'P' || c == L'T') && iswdigit(name[1]) && iswdigit(name[2]) && iswdigit(name[3]) && iswdigit(name[4])) {
        swprintf_s(out, cch, L"Builds\\%c%.4s", c, name + 1);
        return TRUE;
    }
    if (ext)
        for (int i = 0; i < (int)ARRAYSIZE(KINDS); i++)
            if (in_list(ext, KINDS[i].exts)) { wcscpy_s(out, cch, KINDS[i].folder); return TRUE; }
    wcscpy_s(out, cch, L"Other");
    return TRUE;
}

/* "name (2).ext" if "name.ext" is taken. */
static void free_name(const wchar_t *dir, const wchar_t *name, BOOL isDir, wchar_t *out, int cch)
{
    swprintf_s(out, cch, L"%s\\%s", dir, name);
    if (GetFileAttributesW(out) == INVALID_FILE_ATTRIBUTES) return;
    wchar_t base[MAX_PATH];
    wcscpy_s(base, MAX_PATH, name);
    const wchar_t *dot = isDir ? NULL : wcsrchr(name, L'.');
    if (dot && dot != name) base[dot - name] = 0; else dot = L"";
    for (int i = 2; i < 1000; i++) {
        swprintf_s(out, cch, L"%s\\%s (%d)%s", dir, base, i, dot);
        if (GetFileAttributesW(out) == INVALID_FILE_ATTRIBUTES) return;
    }
}

static void log_move(const wchar_t *run, const wchar_t *from, const wchar_t *to)
{
    wchar_t dir[MAX_PATH];
    wcscpy_s(dir, MAX_PATH, moves_file());
    wchar_t *slash = wcsrchr(dir, L'\\');
    if (slash) { *slash = 0; SHCreateDirectoryExW(NULL, dir, NULL); }
    HANDLE h = CreateFileW(moves_file(), FILE_APPEND_DATA, FILE_SHARE_READ, NULL, OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
    if (h == INVALID_HANDLE_VALUE) return;
    wchar_t line[3 * MAX_PATH + 8];
    swprintf_s(line, ARRAYSIZE(line), L"%s\t%s\t%s\r\n", run, from, to);
    char u[4 * ARRAYSIZE(line)];
    int n = WideCharToMultiByte(CP_UTF8, 0, line, -1, u, sizeof u, NULL, NULL);
    DWORD w;
    if (n > 1) WriteFile(h, u, n - 1, &w, NULL);
    CloseHandle(h);
}

/* File the loose items in folder (the desktop unless given). dry: only count and trace what would move. */
void tidy_run(const wchar_t *folder, BOOL dry, TidyResult *r)
{
    ZeroMemory(r, sizeof *r);
    wchar_t desk[MAX_PATH], pat[MAX_PATH], from[MAX_PATH], destDir[MAX_PATH], to[MAX_PATH], rel[MAX_PATH], run[32];
    if (folder) wcscpy_s(desk, MAX_PATH, folder); else tidy_desktop_folder(desk, MAX_PATH);
    if (!desk[0]) return;
    SYSTEMTIME st;
    GetLocalTime(&st);
    swprintf_s(run, 32, L"%04d-%02d-%02d %02d:%02d:%02d", st.wYear, st.wMonth, st.wDay, st.wHour, st.wMinute, st.wSecond);
    FILETIME now, cutoff;
    GetSystemTimeAsFileTime(&now);
    ULARGE_INTEGER c = { now.dwLowDateTime, now.dwHighDateTime };
    c.QuadPart -= (ULONGLONG)TIDY_GRACE_MIN * 60 * 10000000;
    cutoff.dwLowDateTime = c.LowPart; cutoff.dwHighDateTime = c.HighPart;

    swprintf_s(pat, MAX_PATH, L"%s\\*", desk);
    WIN32_FIND_DATAW fd;
    HANDLE f = FindFirstFileExW(pat, FindExInfoBasic, &fd, FindExSearchNameMatch, NULL, 0);
    if (f == INVALID_HANDLE_VALUE) return;
    do {
        if (!wcscmp(fd.cFileName, L".") || !wcscmp(fd.cFileName, L"..")) continue;
        if (fd.dwFileAttributes & (FILE_ATTRIBUTE_HIDDEN | FILE_ATTRIBUTE_SYSTEM)) continue;
        BOOL isDir = (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) != 0;
        if (!tidy_destination(fd.cFileName, isDir, rel, MAX_PATH)) { r->kept++; continue; }
        if (CompareFileTime(&fd.ftLastWriteTime, &cutoff) > 0) { r->recent++; continue; }
        swprintf_s(from, MAX_PATH, L"%s\\%s", desk, fd.cFileName);
        swprintf_s(destDir, MAX_PATH, L"%s\\%s", desk, rel);
        if (dry) { trace("tidy: would file %ls in %ls", fd.cFileName, rel); r->moved++; continue; }
        SHCreateDirectoryExW(NULL, destDir, NULL);
        free_name(destDir, fd.cFileName, isDir, to, MAX_PATH);
        if (MoveFileExW(from, to, 0)) {
            log_move(run, from, to);
            r->moved++;
        } else {
            trace("tidy: couldn't file %ls (%lu); trying again next time", fd.cFileName, GetLastError());
            r->failed++;
        }
    } while (FindNextFileW(f, &fd));
    FindClose(f);
    trace("tidy: %s %d item(s) in %ls (%d failed, %d too recent, %d left where they are)", dry ? "would file" : "filed",
          r->moved, desk, r->failed, r->recent, r->kept);
}

/* Read the moves file as UTF-16. NULL if there's none. */
static wchar_t *read_moves(void)
{
    HANDLE h = CreateFileW(moves_file(), GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, 0, NULL);
    if (h == INVALID_HANDLE_VALUE) return NULL;
    DWORD size = GetFileSize(h, NULL), got = 0;
    char *u = size && size < (16u << 20) ? HeapAlloc(GetProcessHeap(), 0, size + 1) : NULL;
    wchar_t *w = NULL;
    if (u && ReadFile(h, u, size, &got, NULL)) {
        u[got] = 0;
        int n = MultiByteToWideChar(CP_UTF8, 0, u, -1, NULL, 0);
        w = HeapAlloc(GetProcessHeap(), 0, n * sizeof(wchar_t));
        if (w) MultiByteToWideChar(CP_UTF8, 0, u, -1, w, n);
    }
    if (u) HeapFree(GetProcessHeap(), 0, u);
    CloseHandle(h);
    return w;
}

/* The last run's id, or FALSE if there's nothing to undo. */
BOOL tidy_can_undo(wchar_t *run, int cch)
{
    wchar_t *all = read_moves();
    if (!all) return FALSE;
    BOOL found = FALSE;
    for (wchar_t *line = all, *next; *line; line = next) {
        next = wcschr(line, L'\n');
        next = next ? next + 1 : line + wcslen(line);
        wchar_t *tab = wcschr(line, L'\t');
        if (tab && tab < next) { wcsncpy_s(run, cch, line, tab - line); found = TRUE; }
    }
    HeapFree(GetProcessHeap(), 0, all);
    return found;
}

/* Put back what the last run moved (items still where it put them, whose old place is free), and forget it. */
void tidy_undo(TidyResult *r)
{
    ZeroMemory(r, sizeof *r);
    wchar_t run[32];
    if (!tidy_can_undo(run, 32)) return;
    wchar_t *all = read_moves();
    if (!all) return;
    size_t len = wcslen(all);
    wchar_t *keep = HeapAlloc(GetProcessHeap(), 0, (len + 1) * sizeof(wchar_t));
    if (!keep) { HeapFree(GetProcessHeap(), 0, all); return; }
    keep[0] = 0;
    for (wchar_t *line = all, *next; *line; line = next) {
        next = wcschr(line, L'\n');
        if (next) *next++ = 0; else next = line + wcslen(line);
        wchar_t *cr = wcschr(line, L'\r');
        if (cr) *cr = 0;
        wchar_t *t1 = wcschr(line, L'\t'), *t2 = t1 ? wcschr(t1 + 1, L'\t') : NULL;
        if (!t2) continue;
        *t1 = 0; *t2 = 0;
        if (wcscmp(line, run)) { *t1 = L'\t'; *t2 = L'\t'; wcscat_s(keep, len + 1, line); wcscat_s(keep, len + 1, L"\r\n"); continue; }
        const wchar_t *from = t1 + 1, *to = t2 + 1;
        if (GetFileAttributesW(to) != INVALID_FILE_ATTRIBUTES && GetFileAttributesW(from) == INVALID_FILE_ATTRIBUTES &&
            MoveFileExW(to, from, 0)) r->moved++;
        else { trace("tidy: couldn't put back %ls", to); r->failed++; }
    }
    HANDLE h = CreateFileW(moves_file(), GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
    if (h != INVALID_HANDLE_VALUE) {
        int n = WideCharToMultiByte(CP_UTF8, 0, keep, -1, NULL, 0, NULL, NULL);
        char *u = HeapAlloc(GetProcessHeap(), 0, n);
        DWORD w;
        if (u && WideCharToMultiByte(CP_UTF8, 0, keep, -1, u, n, NULL, NULL) > 1) WriteFile(h, u, n - 1, &w, NULL);
        if (u) HeapFree(GetProcessHeap(), 0, u);
        CloseHandle(h);
    }
    HeapFree(GetProcessHeap(), 0, keep);
    HeapFree(GetProcessHeap(), 0, all);
    trace("tidy: put back %d item(s) from the run at %ls (%d couldn't be)", r->moved, run, r->failed);
}

/* ---------------------------------------------------------------- in the background -------------------------- */

typedef struct { HWND notify; int what; } TidyJob;

static unsigned __stdcall worker(void *p)
{
    TidyJob job = *(TidyJob *)p;
    HeapFree(GetProcessHeap(), 0, p);
    CoInitializeEx(NULL, COINIT_APARTMENTTHREADED);
    TidyResult *r = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, sizeof *r);
    if (r) {
        if (job.what == TIDY_UNDO) tidy_undo(r); else tidy_run(NULL, FALSE, r);
        r->what = job.what;
        if (!PostMessageW(job.notify, WM_TIDIED, 0, (LPARAM)r)) HeapFree(GetProcessHeap(), 0, r);
    }
    CoUninitialize();
    InterlockedExchange(&g_busy, 0);
    return 0;
}

/* TIDY_AUTO, TIDY_NOW or TIDY_UNDO, on a worker thread; the result comes back as WM_TIDIED. FALSE if one's running. */
BOOL tidy_async(HWND notify, int what)
{
    if (InterlockedCompareExchange(&g_busy, 1, 0)) return FALSE;
    TidyJob *job = HeapAlloc(GetProcessHeap(), 0, sizeof *job);
    if (!job) { InterlockedExchange(&g_busy, 0); return FALSE; }
    job->notify = notify;
    job->what = what;
    HANDLE t = (HANDLE)_beginthreadex(NULL, 0, worker, job, 0, NULL);
    if (!t) { HeapFree(GetProcessHeap(), 0, job); InterlockedExchange(&g_busy, 0); return FALSE; }
    CloseHandle(t);
    return TRUE;
}

/* The notification for a result (none for a scheduled run). */
void tidy_report(const TidyResult *r)
{
    wchar_t text[160];
    if (r->what == TIDY_AUTO) return;
    if (r->what == TIDY_UNDO) {
        swprintf_s(text, ARRAYSIZE(text), r->failed ? L"Put back %d item(s); %d couldn't be (moved or replaced since)."
                                                     : L"Put back %d item(s).", r->moved, r->failed);
        tray_notify(!r->failed, L"Desktop tidy undone", text);
        return;
    }
    if (!r->moved && !r->failed) swprintf_s(text, ARRAYSIZE(text), L"Nothing to file%s.", r->recent ? L" (items changed in the last 10 minutes wait)" : L"");
    else swprintf_s(text, ARRAYSIZE(text), r->failed ? L"Filed %d item(s); %d in use, tried again next time." : L"Filed %d item(s).",
                    r->moved, r->failed);
    tray_notify(!r->failed, L"Desktop tidied", text);
}

/* g_set's tidy settings changed: the next scheduled run 5 minutes from now (at start), or a full interval. */
void tidy_apply(HWND owner, BOOL starting)
{
    if (!g_set.tidyOn) { KillTimer(owner, TIMER_TIDY); return; }
    UINT ms = starting ? 5 * 60 * 1000 : (UINT)g_set.tidyHours * 3600 * 1000;
    SetTimer(owner, TIMER_TIDY, ms, NULL);
}

void tidy_tick(HWND owner)
{
    SetTimer(owner, TIMER_TIDY, (UINT)g_set.tidyHours * 3600 * 1000, NULL);
    if (g_set.tidyOn) tidy_async(owner, TIDY_AUTO);
}
