/* Jig Rack -- the battery jig's thread, and Logitech HID++ 2.0 over a receiver (or a cable), read-only.
 * Copyright (C) 2026 Jon Raiford. GPL-3.0-or-later; see LICENSE.
 *
 * With the battery jig on, one thread keeps every Logitech HID++ channel open (each receiver, and each mouse or
 * keyboard on a cable) and tracks every mouse and keyboard on them that reports a battery level, plus the Bluetooth
 * mice and keyboards Windows reports a level for (bluetooth.c). The tray shows the lowest; its menu lists them all.
 *
 * Logitech: UNIFIED_BATTERY (0x1004), falling back to BATTERY_STATUS (0x1000) and BATTERY_VOLTAGE (0x1001). A device
 * announces battery changes itself, and the receiver announces a device connecting or dropping, so the thread mostly
 * waits on a pending read per channel. A check (one 20-byte request and reply) runs every 5 s per device as a
 * backstop, every 30 s for one that's asleep. The channels are looked for again every 15 s (2 s after one drops
 * out), a receiver plugged in is searched slot by slot, a slot that announces a device connecting is searched then,
 * and every 3 minutes every slot without a device is searched again (one asleep when searched is found later;
 * sooner while a receiver has nothing found on it: after 30 s, 1, 2, then every 3 minutes).
 * Bluetooth: Windows gives no change notification for the level, so it's reread once a minute.
 * A device that's not connected (asleep, off, its receiver dropped out) stays listed with its last reading but
 * doesn't count for the meter; after 10 minutes of that it leaves the list, until a scan finds it answering again.
 * A Bluetooth device leaves when Windows no longer lists it. With none connected, the tray shows Jig Rack's icon.
 */
#include "jigrack.h"
#include <setupapi.h>
#include <hidsdi.h>
#include <hidpi.h>
#include <stdlib.h>
#pragma comment(lib, "setupapi.lib")
#pragma comment(lib, "hid.lib")

#define CHECK_MS    5000        /* backstop check; changes normally arrive as events */
#define ASLEEP_MS   30000       /* check of a device that didn't answer last time */
#define CHANNELS_MS 15000       /* look for receivers and cables plugged in or out */
#define SCAN_MS     180000      /* search every slot without a device: one missed (asleep when searched) is found */
#define EMPTY_FIRST_MS 30000    /* ...sooner while a receiver has nothing found: 30 s, then doubling up to SCAN_MS */
#define DROP_MS     600000      /* not connected this long: off the list (a scan finds it again once it answers) */
#define BT_POLL_MS  60000       /* Bluetooth: Windows gives no change notification; the level moves slowly */
#define SW_MONITOR  0x0A        /* HID++ software IDs: who sent a request */
#define SW_SEARCH   0x0B
#define MAX_CHANS   8

typedef void (*ReportFn)(const BYTE *r);

/* ---------------------------------------------------------------- HID channels -------------------------------- */

typedef struct { wchar_t path[512]; WORD pid; } Channel;

static BOOL is_long_channel(HANDLE h)
{
    PHIDP_PREPARSED_DATA pp = NULL;
    HIDP_CAPS caps;
    BOOL ok = HidD_GetPreparsedData(h, &pp) && HidP_GetCaps(pp, &caps) == HIDP_STATUS_SUCCESS &&
              caps.UsagePage == 0xFF00 && caps.InputReportByteLength == 20;
    if (pp) HidD_FreePreparsedData(pp);
    return ok;
}

static HANDLE open_path(const wchar_t *path)
{
    HANDLE h = CreateFileW(path, GENERIC_READ | GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL,
                           OPEN_EXISTING, FILE_FLAG_OVERLAPPED, NULL);
    if (h == INVALID_HANDLE_VALUE) return NULL;
    if (!is_long_channel(h)) { CloseHandle(h); return NULL; }
    return h;
}

/* Every Logitech HID++ long-report channel present (vendor 046D, usage page 0xFF00, 20-byte reports). */
static int find_channels(Channel *out, int max)
{
    GUID g;
    HidD_GetHidGuid(&g);
    HDEVINFO set = SetupDiGetClassDevsW(&g, NULL, NULL, DIGCF_PRESENT | DIGCF_DEVICEINTERFACE);
    if (set == INVALID_HANDLE_VALUE) return 0;
    int n = 0;
    SP_DEVICE_INTERFACE_DATA d;
    for (DWORD i = 0; n < max; i++) {
        d.cbSize = sizeof d;
        if (!SetupDiEnumDeviceInterfaces(set, NULL, &g, i, &d)) break;
        DWORD need = 0;
        SetupDiGetDeviceInterfaceDetailW(set, &d, NULL, 0, &need, NULL);
        PSP_DEVICE_INTERFACE_DETAIL_DATA_W det = (PSP_DEVICE_INTERFACE_DETAIL_DATA_W)HeapAlloc(GetProcessHeap(), 0, need);
        if (!det) continue;
        det->cbSize = sizeof(SP_DEVICE_INTERFACE_DETAIL_DATA_W);
        if (SetupDiGetDeviceInterfaceDetailW(set, &d, det, need, NULL, NULL)) {
            wchar_t low[512];
            wcsncpy_s(low, 512, det->DevicePath, _TRUNCATE);
            _wcslwr_s(low, 512);
            const wchar_t *pid = wcsstr(low, L"pid_");
            if (wcsstr(low, L"vid_046d") && pid) {
                HANDLE h = open_path(det->DevicePath);
                if (h) {
                    CloseHandle(h);
                    wcsncpy_s(out[n].path, 512, det->DevicePath, _TRUNCATE);
                    out[n].pid = (WORD)wcstoul(pid + 4, NULL, 16);
                    n++;
                }
            }
        }
        HeapFree(GetProcessHeap(), 0, det);
    }
    SetupDiDestroyDeviceInfoList(set);
    return n;
}

/* One overlapped 20-byte read or write with a timeout. Returns bytes transferred, or -1. */
static int hid_io(HANDLE h, BYTE *buf, BOOL write, DWORD timeout)
{
    OVERLAPPED ov = {0};
    ov.hEvent = CreateEventW(NULL, TRUE, FALSE, NULL);
    DWORD n = 0;
    if (write) WriteFile(h, buf, 20, &n, &ov); else ReadFile(h, buf, 20, &n, &ov);
    int result = -1;
    if (WaitForSingleObject(ov.hEvent, timeout) == WAIT_OBJECT_0) {
        if (GetOverlappedResult(h, &ov, &n, FALSE)) result = (int)n;
    } else {
        CancelIo(h);
        GetOverlappedResult(h, &ov, &n, TRUE);
    }
    CloseHandle(ov.hEvent);
    return result;
}

/* Send a HID++ 2.0 long request and wait up to `wait` ms for its reply (or its error). 1 on success.
   Other reports that arrive meanwhile go to `other` (battery events, connection notices), if given. */
static int hidpp_call(HANDLE h, BYTE sw, BYTE dev, BYTE feat, BYTE func, const BYTE *params, int np, BYTE *reply,
                      DWORD wait, ReportFn other)
{
    BYTE req[20] = {0};
    BYTE tag = (BYTE)((func << 4) | sw);
    req[0] = 0x11; req[1] = dev; req[2] = feat; req[3] = tag;
    for (int i = 0; i < np && i < 16; i++) req[4 + i] = params[i];
    if (hid_io(h, req, TRUE, 1500) < 0) return 0;
    ULONGLONG end = GetTickCount64() + wait;
    for (;;) {
        ULONGLONG now = GetTickCount64();
        if (now >= end) return 0;
        BYTE r[20] = {0};
        if (hid_io(h, r, FALSE, (DWORD)(end - now)) < 4) return 0;
        if (r[0] == 0x11 && r[1] == dev && r[2] == feat && r[3] == tag) { memcpy(reply, r, 20); return 1; }
        if (r[1] == dev && r[3] == feat && r[4] == tag &&                     /* our request, refused */
            ((r[0] == 0x11 && r[2] == 0xFF) || (r[0] == 0x10 && r[2] == 0x8F))) return 0;
        if (other) other(r);
    }
}

static BYTE feature_index(HANDLE h, BYTE sw, BYTE dev, WORD feat, DWORD wait, ReportFn other)
{
    BYTE p[2] = { (BYTE)(feat >> 8), (BYTE)(feat & 0xFF) }, r[20];
    return hidpp_call(h, sw, dev, 0x00, 0, p, 2, r, wait, other) ? r[4] : 0;
}

static int volt_to_pct(int mv)
{
    static const int t[][2] = { {4186,100},{4067,90},{3989,80},{3922,70},{3859,60},{3808,50},
                                {3770,40},{3734,30},{3684,20},{3621,10},{3500,5} };
    for (int i = 0; i < (int)(sizeof t / sizeof t[0]); i++) if (mv >= t[i][0]) return t[i][1];
    return 0;
}

/* Battery features, in the order tried. The query reply and the feature's change event share one layout. */
static const WORD FEAT[4] = { 0, 0x1004 /* UNIFIED_BATTERY */, 0x1000 /* BATTERY_STATUS */, 0x1001 /* BATTERY_VOLTAGE */ };
static const BYTE FUNC[4] = { 0, 1, 0, 0 };

static void parse(BYTE kind, const BYTE *r, Battery *b)
{
    ZeroMemory(b, sizeof *b);
    b->ok = 1;
    if (kind == 1) {
        static const wchar_t *s[] = { L"discharging", L"charging", L"charging (slow)", L"full", L"charging error" };
        b->percent = r[4]; b->charging = (r[6] == 1 || r[6] == 2);
        wcscpy_s(b->state, 32, r[6] < 5 ? s[r[6]] : L"unknown");
    } else if (kind == 2) {
        static const wchar_t *s[] = { L"discharging", L"charging", L"almost full", L"full", L"charging (slow)",
                                      L"invalid battery", L"thermal error" };
        b->percent = r[4]; b->charging = (r[6] == 1 || r[6] == 2 || r[6] == 4);
        wcscpy_s(b->state, 32, r[6] < 7 ? s[r[6]] : L"unknown");
    } else {
        b->approx = 1; b->percent = volt_to_pct((r[4] << 8) | r[5]); b->charging = (r[6] & 0x80) != 0;
        wcscpy_s(b->state, 32, b->charging ? L"charging" : L"discharging");
    }
}

/* HID++ DEVICE_NAME (0x0005): the name the device reports, and its type. */
static BOOL device_name(HANDLE h, BYTE sw, BYTE dev, wchar_t *out, int cch, int *type, ReportFn other)
{
    BYTE r[20];
    *type = -1;
    out[0] = 0;
    BYTE fi = feature_index(h, sw, dev, 0x0005, 1000, other);
    if (!fi || !hidpp_call(h, sw, dev, fi, 0, NULL, 0, r, 1000, other)) return FALSE;
    int len = r[4];
    char name[64];
    int got = 0;
    while (got < len && got < 63) {
        BYTE p = (BYTE)got;
        if (!hidpp_call(h, sw, dev, fi, 1, &p, 1, r, 1000, other)) break;
        int before = got;
        for (int k = 4; k < 20 && got < len && got < 63; k++) name[got++] = (char)r[k];
        if (got == before) break;
    }
    name[got] = 0;
    MultiByteToWideChar(CP_UTF8, 0, name, -1, out, cch);
    if (hidpp_call(h, sw, dev, fi, 2, NULL, 0, r, 1000, other)) *type = r[4];
    return out[0] != 0;
}

/* A HID++ device type as a battery jig kind: keyboards and number pads; mice, trackpads and trackballs (and a
   device that doesn't say). -1 for anything else (a presenter, a headset...). */
static int kind_of(int type)
{
    if (type == 0 || type == 2) return DEV_KEYBOARD;
    if (type < 0 || type == 3 || type == 4 || type == 5) return DEV_MOUSE;
    return -1;
}

/* What's in one slot (1-6 on a receiver, 0xFF on a cable): a mouse or keyboard reporting a battery level, with its
   name, where it is, the battery feature found and the reading. FALSE if there's none there (or none answering). */
typedef struct { DeviceStatus s; BYTE featIdx, featKind; } Probe;

static BOOL probe_slot(HANDLE h, BYTE sw, BYTE dev, WORD pid, const wchar_t *product, Probe *out, ReportFn other)
{
    BYTE r[20];
    ZeroMemory(out, sizeof *out);
    if (!hidpp_call(h, sw, dev, 0x00, 1, NULL, 0, r, 1000, other) || r[4] < 2) return FALSE;   /* HID++ 2.0? */
    int type;
    device_name(h, sw, dev, out->s.name, 64, &type, other);
    if (!out->s.name[0]) swprintf_s(out->s.name, 64, L"Logitech device %d", dev);
    if (dev == 0xFF) wcscpy_s(out->s.via, 64, L"cable");
    else swprintf_s(out->s.via, 64, L"%s, slot %d", product[0] ? product : L"receiver", dev);
    swprintf_s(out->s.key, ARRAYSIZE(out->s.key), L"logi:%04X:%d", pid, dev);
    int kind = kind_of(type);
    for (BYTE k = 1; k <= 3 && kind >= 0; k++) {
        BYTE fi = feature_index(h, sw, dev, FEAT[k], 1000, other);
        if (fi && hidpp_call(h, sw, dev, fi, FUNC[k], NULL, 0, r, 1000, other)) {
            parse(k, r, &out->s.b);
            out->s.kind = kind;
            out->featIdx = fi;
            out->featKind = k;
            trace("logitech: %04X slot %d \"%ls\" type %d: %d%% %ls", pid, dev, out->s.name, type, out->s.b.percent,
                  out->s.b.state);
            return TRUE;
        }
    }
    trace("logitech: %04X slot %d \"%ls\" type %d: %s", pid, dev, out->s.name, type,
          kind < 0 ? "not a mouse or keyboard" : "no battery level");
    return FALSE;
}

static const BYTE SLOTS[] = { 1, 2, 3, 4, 5, 6, 0xFF };

/* --devices: every Logitech mouse and keyboard reporting a level, on this thread (never the battery thread's). */
int logi_list_devices(Devices *out)
{
    ZeroMemory(out, sizeof *out);
    Channel ch[MAX_CHANS];
    int n = find_channels(ch, MAX_CHANS);
    for (int c = 0; c < n; c++) {
        HANDLE h = open_path(ch[c].path);
        if (!h) continue;
        wchar_t product[64] = L"";
        HidD_GetProductString(h, product, sizeof product);
        for (int k = 0; k < (int)sizeof SLOTS && out->count < MAX_DEVICES; k++) {
            Probe p;
            if (probe_slot(h, SW_SEARCH, SLOTS[k], ch[c].pid, product, &p, NULL)) out->d[out->count++] = p.s;
        }
        CloseHandle(h);
    }
    return out->count;
}

/* ---------------------------------------------------------------- the battery thread -------------------------- */

typedef struct {
    wchar_t path[512];
    WORD pid;
    wchar_t product[64];
    HANDLE h, ev;
    OVERLAPPED ov;
    BYTE buf[20];
    BOOL reading;
    BYTE look[8];               /* slots (index into SLOTS) to search: plugged in, or a device connected there */
} Chan;

#define CHAN_BT       (-1)      /* Dev.chan of a Bluetooth device */
#define CHAN_DETACHED (-2)      /* of a Logitech device whose receiver (or cable) dropped out */

typedef struct {
    int chan;                   /* index into g_ch, CHAN_BT or CHAN_DETACHED */
    WORD pid;                   /* Logitech: its receiver's (or cable's) USB product ID, to find it again */
    BYTE slot, featIdx, featKind;
    ULONGLONG checkAt;          /* Logitech: the next check */
    ULONGLONG lostAt;           /* when it stopped answering (0: connected); off the list DROP_MS later */
    DeviceStatus s;
} Dev;

static HWND g_notify;
static HANDLE g_wake;                       /* auto-reset: switched on or off, Refresh */
static volatile LONG g_on, g_force;

/* Everything below is the thread's own. */
static Chan g_ch[MAX_CHANS];
static int g_nch;
static Dev g_dev[MAX_DEVICES];
static int g_ndev;
static int g_chanNow = -1;                  /* the channel whose reports on_report is seeing */
static Devices g_pub;
static BOOL g_pubSent;

static int slot_number(BYTE slot)
{
    for (int k = 0; k < (int)sizeof SLOTS; k++) if (SLOTS[k] == slot) return k;
    return -1;
}

static Dev *dev_at(int chan, BYTE slot)
{
    for (int i = 0; i < g_ndev; i++) if (g_dev[i].chan == chan && g_dev[i].slot == slot) return &g_dev[i];
    return NULL;
}

static void drop_dev(int i)
{
    trace("battery: %ls is gone", g_dev[i].s.name);
    g_dev[i] = g_dev[--g_ndev];
}

/* Not answering (asleep, off, out of range): not connected; its last reading is kept for the menu. */
static void asleep(Dev *d)
{
    if (!d->s.b.stale) trace("battery: %ls not connected", d->s.name);
    if (!d->lostAt) d->lostAt = GetTickCount64();
    d->s.b.stale = d->s.b.ok;
    wcscpy_s(d->s.b.state, 32, L"not connected");
}

static void on_report(const BYTE *r)
{
    if (g_chanNow < 0) return;
    Dev *d = dev_at(g_chanNow, r[1]);
    if (d && d->featKind && r[0] == 0x11 && r[2] == d->featIdx && (r[3] & 0x0F) == 0) {
        parse(d->featKind, r, &d->s.b);                  /* the device announced a battery change */
        d->checkAt = GetTickCount64() + CHECK_MS;
        d->lostAt = 0;
    } else if (r[0] == 0x10 && r[2] == 0x41) {            /* the receiver: a device connected or dropped */
        BOOL up = !(r[4] & 0x40);
        if (d && up) d->checkAt = GetTickCount64() + 1000;   /* read it once it has settled */
        else if (d) asleep(d);
        else if (up && slot_number(r[1]) >= 0) g_ch[g_chanNow].look[slot_number(r[1])] = 1;   /* a new one: search there */
    }
}

/* A receiver or cable that dropped out (unplugged, or a USB hiccup, as after sleep): its devices are kept as not
   connected (and leave the list DROP_MS later), and are picked up again if it comes back (sync_channels). */
static void close_chan(int c)
{
    for (int i = 0; i < g_ndev; i++)
        if (g_dev[i].chan == c) {
            asleep(&g_dev[i]);
            g_dev[i].chan = CHAN_DETACHED;
        }
    for (int i = 0; i < g_ndev; i++) if (g_dev[i].chan == g_nch - 1) g_dev[i].chan = c;   /* the last moves to c */
    trace("battery: %ls (%04X) unplugged", g_ch[c].product, g_ch[c].pid);
    CloseHandle(g_ch[c].h);
    CloseHandle(g_ch[c].ev);
    g_ch[c] = g_ch[--g_nch];
}

static void close_all(void)
{
    while (g_nch) close_chan(g_nch - 1);
    g_ndev = 0;
}

/* Search the slots marked in a channel's look[]. */
static void search_chan(int c)
{
    int searched = 0, found = 0;
    ULONGLONG t0 = GetTickCount64();
    for (int k = 0; k < (int)sizeof SLOTS; k++) {
        if (!g_ch[c].look[k]) continue;
        g_ch[c].look[k] = 0;
        if (dev_at(c, SLOTS[k]) || g_ndev >= MAX_DEVICES) continue;
        Probe p;
        g_chanNow = c;
        searched++;
        if (probe_slot(g_ch[c].h, SW_MONITOR, SLOTS[k], g_ch[c].pid, g_ch[c].product, &p, on_report)) {
            found++;
            Dev *d = &g_dev[g_ndev++];
            ZeroMemory(d, sizeof *d);
            d->chan = c;
            d->pid = g_ch[c].pid;
            d->slot = SLOTS[k];
            d->featIdx = p.featIdx;
            d->featKind = p.featKind;
            d->s = p.s;
            d->checkAt = GetTickCount64() + CHECK_MS;
        }
        g_chanNow = -1;
    }
    if (searched)
        trace("battery: searched %d slot(s) on %ls (%04X) in %llu ms: %d found", searched, g_ch[c].product, g_ch[c].pid,
              GetTickCount64() - t0, found);
}

/* A receiver or cable with nothing found on it yet (asleep, or it didn't answer the first time). */
static BOOL any_empty_chan(void)
{
    for (int c = 0; c < g_nch; c++) {
        BOOL any = FALSE;
        for (int i = 0; i < g_ndev; i++) if (g_dev[i].chan == c) any = TRUE;
        if (!any) return TRUE;
    }
    return FALSE;
}

/* Receivers and cables: open the new ones (and search all their slots), close the ones gone. With `all`, search
   every empty slot of the open ones too (Refresh: a device turned on since). */
static void sync_channels(BOOL all)
{
    Channel found[MAX_CHANS];
    int n = find_channels(found, MAX_CHANS);
    for (int c = g_nch - 1; c >= 0; c--) {
        BOOL there = FALSE;
        for (int i = 0; i < n; i++) if (!wcscmp(found[i].path, g_ch[c].path)) there = TRUE;
        if (!there) close_chan(c);
    }
    for (int i = 0; i < n && g_nch < MAX_CHANS; i++) {
        BOOL open = FALSE;
        for (int c = 0; c < g_nch; c++) if (!wcscmp(found[i].path, g_ch[c].path)) open = TRUE;
        if (open) continue;
        HANDLE h = open_path(found[i].path);
        if (!h) continue;
        Chan *c = &g_ch[g_nch++];
        ZeroMemory(c, sizeof *c);
        wcscpy_s(c->path, 512, found[i].path);
        c->pid = found[i].pid;
        c->h = h;
        c->ev = CreateEventW(NULL, TRUE, FALSE, NULL);
        HidD_GetProductString(h, c->product, sizeof c->product);
        if (!c->product[0]) wcscpy_s(c->product, 64, L"receiver");
        memset(c->look, 1, sizeof SLOTS);
        trace("battery: %ls (%04X) opened", c->product, c->pid);
        for (int k = 0; k < g_ndev; k++) {               /* back after dropping out: its devices are still known */
            Dev *d = &g_dev[k];
            if (d->chan != CHAN_DETACHED || d->pid != c->pid) continue;
            d->chan = g_nch - 1;
            d->checkAt = 0;                              /* read it now */
            if (slot_number(d->slot) >= 0) c->look[slot_number(d->slot)] = 0;
            trace("battery: %ls back on its receiver", d->s.name);
        }
    }
    if (all) for (int c = 0; c < g_nch; c++) memset(g_ch[c].look, 1, sizeof SLOTS);
    for (int c = 0; c < g_nch; c++) search_chan(c);
}

/* Bluetooth: Windows' readings now; new devices join, ones gone leave. */
static void sync_bluetooth(void)
{
    Devices bt;
    bt_list_devices(&bt);
    for (int i = g_ndev - 1; i >= 0; i--) {
        if (g_dev[i].chan != CHAN_BT) continue;
        BOOL there = FALSE;
        for (int k = 0; k < bt.count; k++) if (!wcscmp(bt.d[k].key, g_dev[i].s.key)) there = TRUE;
        if (!there) drop_dev(i);
    }
    for (int k = 0; k < bt.count; k++) {
        Dev *d = NULL;
        for (int i = 0; i < g_ndev; i++) if (g_dev[i].chan == CHAN_BT && !wcscmp(g_dev[i].s.key, bt.d[k].key)) d = &g_dev[i];
        if (!d && g_ndev < MAX_DEVICES) {
            d = &g_dev[g_ndev++];
            ZeroMemory(d, sizeof *d);
            d->chan = CHAN_BT;
            trace("battery: Bluetooth \"%ls\" %d%%", bt.d[k].name, bt.d[k].b.percent);
        }
        if (d) d->s = bt.d[k];
    }
}

/* The periodic check of one Logitech device: one request and one reply. */
static void check(Dev *d)
{
    BYTE r[20];
    g_chanNow = d->chan;
    BOOL ok = d->featKind && hidpp_call(g_ch[d->chan].h, SW_MONITOR, d->slot, d->featIdx, FUNC[d->featKind], NULL, 0, r,
                                        2000, on_report);
    g_chanNow = -1;
    if (ok) {
        if (d->s.b.stale) trace("battery: %ls answering again", d->s.name);
        parse(d->featKind, r, &d->s.b);
        d->checkAt = GetTickCount64() + CHECK_MS;
        d->lostAt = 0;
    } else {
        asleep(d);
        d->checkAt = GetTickCount64() + ASLEEP_MS;
    }
}

/* Mice first, then keyboards, each by name: the order of the menu. */
static int CDECL by_kind_name(const void *a, const void *b)
{
    const DeviceStatus *x = a, *y = b;
    return x->kind != y->kind ? x->kind - y->kind : _wcsicmp(x->name, y->name);
}

/* Send the list to the tray window, only when it differs from the last one sent. */
static void publish(void)
{
    Devices *now = (Devices *)HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, sizeof *now);
    if (!now) return;
    for (int i = 0; i < g_ndev; i++) now->d[now->count++] = g_dev[i].s;
    qsort(now->d, now->count, sizeof now->d[0], by_kind_name);
    if (g_pubSent && !memcmp(now, &g_pub, sizeof *now)) { HeapFree(GetProcessHeap(), 0, now); return; }
    g_pub = *now;
    g_pubSent = TRUE;
    if (!PostMessageW(g_notify, WM_RESULT, 0, (LPARAM)now)) HeapFree(GetProcessHeap(), 0, now);
}

static DWORD WINAPI battery_thread(LPVOID unused)
{
    (void)unused;
    ULONGLONG chansAt = 0, btAt = 0, scanAt = 0;
    ULONGLONG emptyWait = EMPTY_FIRST_MS;               /* the next search of a receiver with nothing found: 30 s, 1, 2, 3 min */
    BOOL wasOn = FALSE;
    for (;;) {
        BOOL on = g_on != 0, force = InterlockedExchange(&g_force, 0) != 0;
        if (!on) {
            if (wasOn) trace("battery: off");
            wasOn = FALSE;
            close_all();
            publish();
            WaitForSingleObject(g_wake, INFINITE);       /* nothing to do until it's switched on */
            continue;
        }
        if (!wasOn) { trace("battery: on"); force = TRUE; }
        wasOn = TRUE;
        ULONGLONG now = GetTickCount64();
        BOOL scan = force || now >= scanAt;                           /* every slot without a device, now and then */
        if (force) emptyWait = EMPTY_FIRST_MS;
        if (scan || now >= chansAt) {
            sync_channels(scan);
            chansAt = GetTickCount64() + CHANNELS_MS;
            if (any_empty_chan()) {                                   /* nothing found on a receiver: try again soon */
                if (scan || GetTickCount64() + emptyWait < scanAt) {
                    scanAt = GetTickCount64() + emptyWait;
                    if (scan) emptyWait = emptyWait * 2 < SCAN_MS ? emptyWait * 2 : SCAN_MS;
                }
            } else {
                if (scan) scanAt = GetTickCount64() + SCAN_MS;
                emptyWait = EMPTY_FIRST_MS;
            }
        }
        if (force || now >= btAt) { sync_bluetooth(); btAt = GetTickCount64() + BT_POLL_MS; }
        for (int c = 0; c < g_nch; c++) search_chan(c);                   /* slots where a device just connected */
        for (int i = 0; i < g_ndev; i++)
            if (g_dev[i].chan >= 0 && GetTickCount64() >= g_dev[i].checkAt) check(&g_dev[i]);
        for (int i = g_ndev - 1; i >= 0; i--)                              /* not connected for a while: off the list */
            if (g_dev[i].chan != CHAN_BT && g_dev[i].lostAt && GetTickCount64() - g_dev[i].lostAt >= DROP_MS) drop_dev(i);
        publish();

        /* Idle: one pending read per channel; wake for a report, a switch or Refresh, or the next thing due. */
        ULONGLONG next = chansAt < btAt ? chansAt : btAt;
        if (scanAt < next) next = scanAt;
        for (int i = 0; i < g_ndev; i++) {
            if (g_dev[i].chan >= 0 && g_dev[i].checkAt < next) next = g_dev[i].checkAt;
            if (g_dev[i].chan != CHAN_BT && g_dev[i].lostAt && g_dev[i].lostAt + DROP_MS < next) next = g_dev[i].lostAt + DROP_MS;
        }
        HANDLE ws[MAX_CHANS + 1];
        int nw = 0;
        for (int c = 0; c < g_nch; c++) {
            Chan *ch = &g_ch[c];
            ZeroMemory(&ch->ov, sizeof ch->ov);
            ch->ov.hEvent = ch->ev;
            ResetEvent(ch->ev);
            DWORD n = 0;
            ch->reading = ReadFile(ch->h, ch->buf, 20, &n, &ch->ov) || GetLastError() == ERROR_IO_PENDING;
            ws[nw++] = ch->ev;
        }
        ws[nw++] = g_wake;
        now = GetTickCount64();
        WaitForMultipleObjects(nw, ws, FALSE, next > now ? (DWORD)(next - now) : 0);
        for (int c = g_nch - 1; c >= 0; c--) {           /* finish every read: take what arrived, cancel the rest */
            Chan *ch = &g_ch[c];
            DWORD n = 0;
            if (!ch->reading) { close_chan(c); chansAt = GetTickCount64() + 2000; continue; }
            if (WaitForSingleObject(ch->ev, 0) != WAIT_OBJECT_0) CancelIo(ch->h);
            if (GetOverlappedResult(ch->h, &ch->ov, &n, TRUE)) {
                if (n >= 4) { g_chanNow = c; on_report(ch->buf); g_chanNow = -1; }
            } else if (GetLastError() != ERROR_OPERATION_ABORTED) {
                close_chan(c);                            /* unplugged, or a USB hiccup: look again soon */
                chansAt = GetTickCount64() + 2000;
            }
        }
    }
}

void battery_apply(void)
{
    if (!g_wake) return;                    /* not started (diagnostic modes) */
    InterlockedExchange(&g_on, g_set.batteryOn ? 1 : 0);
    SetEvent(g_wake);
}

void battery_refresh(void)
{
    InterlockedExchange(&g_force, 1);
    if (g_wake) SetEvent(g_wake);
}

void battery_start(HWND notify)
{
    g_notify = notify;
    g_wake = CreateEventW(NULL, FALSE, FALSE, NULL);
    battery_apply();
    HANDLE t = CreateThread(NULL, 0, battery_thread, NULL, 0, NULL);
    if (t) CloseHandle(t);
}
