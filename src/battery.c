/* Jig Rack -- the battery jig's tray side: which device the meter shows, the menu's lines, the tooltip and when a hot
 * corner warns. The devices themselves are found and read by the battery thread (mouse.c, bluetooth.c).
 * Copyright (C) 2026 Jon Raiford. GPL-3.0-or-later; see LICENSE. */
#include "jigrack.h"

/* The meter shows the connected device with the lowest level. One that's not connected (asleep, off, out of range)
   doesn't count, so with none connected the tray shows the Jig Rack icon. */
int battery_lowest(const Devices *d)
{
    int best = -1;
    for (int i = 0; i < d->count; i++)
        if (d->d[i].b.ok && !d->d[i].b.stale && (best < 0 || d->d[i].b.percent < d->d[best].b.percent)) best = i;
    return best;
}

/* Worth a warning: the jig is on and a device that isn't charging reads at or below the "low battery" level. The
   lowest such level, or -1. */
int battery_low(const Devices *d)
{
    if (!g_set.batteryOn) return -1;
    int low = -1;
    for (int i = 0; i < d->count; i++) {
        const Battery *b = &d->d[i].b;
        if (b->ok && !b->charging && b->percent <= g_set.lowPercent && (low < 0 || b->percent < low)) low = b->percent;
    }
    return low;
}

/* The level as words: "79%", "~40%", "79% charging", "not connected (40% last)". */
static void level_text(const Battery *b, wchar_t *out, int cch)
{
    if (!b->ok) { wcscpy_s(out, cch, L"no reading"); return; }
    if (b->stale) { swprintf_s(out, cch, L"not connected (%s%d%% last)", b->approx ? L"~" : L"", b->percent); return; }
    swprintf_s(out, cch, L"%s%d%%%s", b->approx ? L"~" : L"", b->percent, b->charging ? L" charging" : L"");
}

/* A menu line: the name (with & doubled, so it isn't taken as a shortcut), a tab, then the level (right-aligned). */
void battery_label(const DeviceStatus *d, wchar_t *out, int cch)
{
    int k = 0;
    for (const wchar_t *p = d->name; *p && k < cch - 2; p++) {
        if (*p == L'&') out[k++] = L'&';
        out[k++] = *p;
    }
    out[k] = 0;
    wchar_t level[48];
    level_text(&d->b, level, ARRAYSIZE(level));
    wcscat_s(out, cch, L"\t");
    wcscat_s(out, cch, level);
}

/* A line per device, cut to fit the tray's 128 characters (no "Jig Rack" heading: the levels are what you hover for). */
void battery_tooltip(const Devices *d, wchar_t *out, int cch)
{
    out[0] = 0;
    if (!d->count) { wcsncpy_s(out, cch, L"No mouse or keyboard found", _TRUNCATE); return; }
    for (int i = 0; i < d->count; i++) {
        wchar_t level[48], line[96];
        level_text(&d->d[i].b, level, ARRAYSIZE(level));
        swprintf_s(line, ARRAYSIZE(line), L"%s%.30s %s", i ? L"\n" : L"", d->d[i].name, level);
        if (wcslen(out) + wcslen(line) >= (size_t)cch) break;
        wcscat_s(out, cch, line);
    }
}
