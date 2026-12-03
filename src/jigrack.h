/* Jig Rack -- shared declarations.
 * Copyright (C) 2026 Jon Raiford. GPL-3.0-or-later; see LICENSE. */
#pragma once
#include <windows.h>
#include <shellapi.h>
#include <commctrl.h>
#include <wchar.h>
#include <stdio.h>
#include <stdarg.h>

#define APP_NAME L"Jig Rack"

/* Messages */
#define WM_TRAY     (WM_APP + 1)     /* tray icon callback */
#define WM_RESULT   (WM_APP + 2)     /* monitor thread -> tray window: lp = Battery* (HeapAlloc'd) */
#define WM_DEVICES  (WM_APP + 3)     /* device search -> settings window: lp = DeviceList* (HeapAlloc'd) */
#define WM_EJECTED  (WM_APP + 4)     /* eject worker -> tray window: lp = EjectResult* (HeapAlloc'd) */

/* ---------------------------------------------------------------- log (main.c) -------------------------------- */
void trace(const char *fmt, ...);
extern HANDLE g_log;

/* ---------------------------------------------------------------- settings (settings.c) ----------------------- */
enum { MOUSE_NONE, MOUSE_LOGITECH, MOUSE_TYPES };
enum { CORNER_TL, CORNER_TR, CORNER_BL, CORNER_BR, CORNERS };
enum { WHERE_WORKSPACE, WHERE_ANY, WHERE_MONITOR };
enum { ACT_LOCK, ACT_SLEEP, ACT_SCREENS_OFF, ACT_SHOW_DESKTOP, ACT_TASK_VIEW, ACT_RUN, ACTIONS };
#define MAX_RULES 16

typedef struct {
    int corner;                 /* CORNER_* */
    int where;                  /* WHERE_* */
    int action;                 /* ACT_* */
    int delayMs;                /* how long the cursor rests in the corner before the action */
    int countdown;              /* show the on-screen countdown */
    int warnLow;                /* while dwelling, warn if the mouse battery is low */
    wchar_t monitor[256];       /* WHERE_MONITOR: the monitor's device path (stable across docking) */
    wchar_t monitorName[64];    /* its friendly name, for showing it while it isn't connected */
    wchar_t command[512];       /* ACT_RUN */
} Rule;

#define MAX_APPS 16
enum { POS_MAXIMIZED, POS_LEFT, POS_RIGHT, POS_TOP, POS_BOTTOM, POS_LEFT_THIRD, POS_MIDDLE_THIRD, POS_RIGHT_THIRD,
       POS_CUSTOM, POSITIONS };
typedef struct {                /* one of the workspace's apps */
    int id;                     /* stable: what a monitor setup's places refer to */
    wchar_t name[64];           /* "Google Chrome" */
    wchar_t command[MAX_PATH + 64]; /* what to start: a program, or shell:AppsFolder\<app ID> for a Store app */
    wchar_t args[256];
    wchar_t match[MAX_PATH];    /* the program file its windows belong to (to find it when it's open) */
    wchar_t title[64];          /* only a window whose title contains this; "" = any */
    BOOL allDesktops;           /* show its windows on all virtual desktops (off: left as Windows has it) */
} App;

#define MAX_LAYOUTS 8
#define MAX_LAYOUT_MONS 8
typedef struct {                /* a monitor of a saved monitor setup */
    wchar_t path[256];          /* device path */
    wchar_t name[64];
    RECT r, work;               /* its place in the desktop, and its work area, as it was saved */
} LayoutMon;
typedef struct {                /* where an app goes in a monitor setup */
    int app;                    /* App.id */
    int mon;                    /* index into the setup's monitors */
    int pos;                    /* POS_* */
    int x, y, w, h;             /* POS_CUSTOM: % of the monitor's work area */
} Place;
typedef struct {                /* a saved monitor setup ("2026-11-24-1") and where each app goes on it */
    wchar_t name[64];
    int nmon;
    LayoutMon mons[MAX_LAYOUT_MONS];
    int nplace;
    Place places[MAX_APPS];
} Layout;

typedef struct {
    int mouseType;              /* MOUSE_* */
    WORD productId;             /* Logitech: USB product ID of the receiver (or wired mouse) the mouse is on; 0 = none */
    int deviceIndex;            /* its HID++ device index there: 1..6 on a receiver, 255 wired */
    wchar_t deviceName[64];     /* for display */
    int showMeter;              /* tray shows the battery meter instead of the Jig Rack icon */
    int lowPercent;             /* "low battery": at or below this the meter is red and hot corners can warn */
    int ruleCount;
    Rule rules[MAX_RULES];
    int dlButton;               /* Downloads: a button on the taskbar */
    int dlAllMonitors;          /* on every monitor's taskbar, not just the main one */
    wchar_t dlIcon[MAX_PATH + 16];  /* "path,index" (a negative index is a resource ID); "" = Windows' Downloads icon */
    wchar_t dlFolder[MAX_PATH]; /* "" = the Downloads folder */
    int dlCount;                /* how many of the newest items the panel shows */
    int dlSort;                 /* DL_SORT_* */
    int trayShowNew;            /* Tray icons: turn on icons Windows hasn't been told about */
    int traySecurity;           /* Windows Security's shield off; Jig Rack's alert icon while there's a problem */
    int appCount;               /* the workspace */
    App apps[MAX_APPS];
    int nextAppId;
    int layoutCount;
    Layout layouts[MAX_LAYOUTS];
    int agentsOn;               /* Agents: keep each LabWare image's windows on its agent terminal's desktop */
    int tidyOn;                 /* Desktop: file loose desktop items into folders every tidyHours hours */
    int tidyHours;
} Settings;
enum { DL_SORT_ADDED, DL_SORT_MODIFIED, DL_SORT_NAME, DL_SORT_KIND, DL_SORTS };
#define WM_DL_COMMAND (WM_APP + 5)       /* "--downloads <command>" (from the jump list) -> running copy: wp = DL_CMD_* */
enum { DL_CMD_SORT_ADDED, DL_CMD_SORT_MODIFIED, DL_CMD_SORT_NAME, DL_CMD_SORT_KIND, DL_CMD_OPEN, DL_CMD_SETTINGS, DL_CMDS };

extern Settings g_set;
BOOL mouse_chosen(const Settings *s);           /* a mouse is picked */
void settings_defaults(Settings *s);
void settings_load(Settings *s);
BOOL settings_save(const Settings *s);
void settings_use_file(const wchar_t *path);    /* --settings <file>: use this file instead (tests, diagnostics) */
const wchar_t *settings_file(void);
void rule_defaults(Rule *r);
const wchar_t *corner_label(int corner);        /* "Top-right" */
const wchar_t *action_label(int action);        /* "Lock the PC" */
void rule_describe(const Rule *r, wchar_t *out, int cch);

/* ---------------------------------------------------------------- mouse battery (mouse.c) -------------------- */
typedef struct {
    int ok;                     /* 1 if the mouse answered (now or earlier: see stale) */
    int percent;
    int charging;
    int approx;                 /* percent estimated from voltage */
    int stale;                  /* mouse not answering now; percent is the last reading */
    wchar_t state[32];
} Battery;

extern Battery g_battery;                       /* main.c: the last reading of the chosen mouse */
BOOL mouse_battery_low(void);                   /* chosen, not charging, last reading <= g_set.lowPercent */

typedef struct {
    WORD productId;
    BYTE index;
    int type;                   /* HID++ device type: 3 mouse, 4 trackpad, 5 trackball; -1 unknown */
    int percent;                /* -1 if no reading */
    wchar_t name[64];
    wchar_t via[64];            /* "USB Receiver" (product string of the receiver), or "cable" */
} FoundDevice;

typedef struct { int count; FoundDevice d[24]; } DeviceList;

void mouse_start(HWND notify);                  /* start the monitor thread; results arrive as WM_RESULT */
void mouse_apply(void);                         /* g_set's mouse choice changed */
void mouse_refresh(void);                       /* read the battery now */
void mouse_search(HWND reply);                  /* find Logitech devices on a worker thread; replies WM_DEVICES */
int  mouse_list_devices(DeviceList *out);       /* the same search, on the calling thread */

/* ---------------------------------------------------------------- icons (icons.c) ---------------------------- */
HICON icon_meter(const Battery *b);             /* the battery meter for the tray */
HICON icon_app(int size);                       /* the Jig Rack icon; size 0 = tray size */
void icons_write_previews(const wchar_t *dir);
BOOL icons_write_ico(const wchar_t *path);
ULONG_PTR icons_startup(void);

/* ---------------------------------------------------------------- hot corners (hotcorner.c) ------------------- */
typedef struct {
    RECT r;
    wchar_t path[256];          /* device path: identifies the monitor */
    wchar_t name[64];           /* friendly name ("LG HDR 4K"), or "Built-in display" */
    wchar_t gdi[32];            /* \\.\DISPLAY2 */
} MonitorDesc;

#define TIMER_CORNER 2
#define TIMER_WORKSPACE 3
#define TIMER_WEEKDAY 4
#define TIMER_AGENTS 5
#define TIMER_AGENTS_SOON 6
#define TIMER_TIDY 7
void weekday_text(const SYSTEMTIME *t, wchar_t *out, int cch);   /* main.c: "WED", the user's short day name */

/* ---------------------------------------------------------------- tray icons (trayicons.c) -------------------- */
#define WM_TRAYICONS (WM_APP + 50)      /* the tray icon records changed */
#define WM_SECURITY  (WM_APP + 51)      /* Windows Security's status changed */
int  trayicons_want(const wchar_t *exePath, int current, BOOL showNew, BOOL security);   /* -1 leave it, 0 hide, 1 show */
int  trayicons_sweep(BOOL write);                    /* set the records (or count what it would); how many */
void trayicons_shield_back(void);                    /* Security alert off: Windows Security's shield on again */
void trayicons_start(HWND notify);                   /* watch the records and Windows Security */
void trayicons_stop(void);
BOOL trayicons_security_problem(wchar_t *what, int cch);   /* "antivirus, firewall"; FALSE when all is well */
void security_refresh(HWND hwnd, BOOL readd);        /* main.c: the alert icon, shown only while there's a problem */
HWND tray_window(void);                              /* main.c: Jig Rack's tray window */
HICON icon_weekday(const wchar_t *text);             /* icons.c: the weekday tray icon */
int  monitors_list(MonitorDesc *out, int max);
void hotcorner_init(HINSTANCE inst, HWND owner);
void hotcorner_apply(void);                     /* g_set's rules changed, or the monitors did */
void hotcorner_tick(void);
void hotcorner_layout_changed(void);
int  hotcorner_selftest(void);                  /* returns the number of failures */
void hotcorner_demo_countdown(void);
void hotcorner_write_previews(const wchar_t *dir);   /* --preview: the countdown overlay, with and without the warning */

/* ---------------------------------------------------------------- tray + settings window -------------------- */
void tray_refresh(void);                        /* main.c: redraw the tray icon from g_set and the last reading */
void settings_window_open(HINSTANCE inst);      /* settingswnd.c */
void tray_notify(BOOL ok, const wchar_t *title, const wchar_t *text);   /* main.c: a notification from the tray icon */
void settings_window_open_page(HINSTANCE inst, int page);   /* 0 Mouse, 1 Hot Corners, 2 Downloads */
void settings_window_refresh(void);             /* settings changed elsewhere (the jump list): show them */
HWND settings_window(void);
int  settings_window_snapshots(HINSTANCE inst, const wchar_t *dir);   /* --snap-settings: PNG of each tab */

/* ---------------------------------------------------------------- eject media (media.c) ----------------------- */
#define MAX_DRIVES 26
typedef struct {
    DWORD devType, devNum;      /* the disk (STORAGE_DEVICE_NUMBER) */
    DWORD letterMask;           /* bit 0 = A: */
    int removable;              /* removable media (a stick or card) rather than a USB disk */
    int floppy;                 /* a floppy drive: numbered apart from the disks */
    ULONGLONG bytes;            /* total size of its volumes */
    wchar_t letters[80];        /* "E:" or "E:, F:" */
    wchar_t volume[64];         /* the volume label, when there's one volume */
    wchar_t product[100];       /* "Samsung PSSD T7" */
    wchar_t label[200];         /* menu text */
    wchar_t instance[200];      /* the disk's device instance id, to find it again when ejecting */
} Drive;
typedef struct { int ok; wchar_t title[64]; wchar_t text[256]; } EjectResult;
int media_list(Drive *out, int max);                 /* the drives that can be safely removed */
void media_label(Drive *d);                          /* fills d->label from the rest */
BOOL media_eject(const Drive *d, wchar_t *why, int cch);
void media_report(const Drive *d, const BOOL *ok, wchar_t (*why)[200], int n, EjectResult *r);  /* the notification */
void media_program_name(const wchar_t *path, wchar_t *out, int cch);   /* "\Device\...\notepad.exe" -> "notepad.exe" */
BOOL media_eject_async(HWND notify, const Drive *list, int n);  /* FALSE if one is already running */

/* ---------------------------------------------------------------- Downloads (downloads.c) --------------------- */
typedef struct {
    wchar_t name[MAX_PATH];
    FILETIME added, modified;   /* created in the folder; last written */
    ULONGLONG size;
    BOOL dir;
} DlItem;
void downloads_init(HINSTANCE inst);
void downloads_apply(void);                          /* (re)make the taskbar buttons */
BOOL downloads_is_message(MSG *m);                   /* keyboard for the open panel */
void downloads_folder(wchar_t *out, int cch);        /* the folder in use */
void downloads_icon_location(wchar_t *path, int cch, int *index);
HICON downloads_load_icon(int size);
int downloads_collect(const wchar_t *folder, int sort, DlItem *out, int max);
void downloads_when(FILETIME ft, FILETIME now, wchar_t *out, int cch);
void downloads_jumplist(void);                       /* the button's right-click menu */
enum { DL_PLAN_EACH, DL_PLAN_MAIN, DL_PLAN_OTHERS };
int  downloads_button_plan(int monitors, DWORD taskbarOnAll, DWORD mode, BOOL allMonitors);
void downloads_write_preview(const wchar_t *dir);         /* --preview: the taskbar hover preview */
void downloads_command(int cmd);                     /* DL_CMD_*, in the running copy */
int downloads_command_id(const wchar_t *name);       /* "sort-name" -> DL_CMD_SORT_NAME; -1 if unknown */
/* A typed new name for an item, trimmed into out: unchanged (or empty), fine, a changed extension (ask first), or
   a character Windows doesn't allow in a name. */
enum { DL_RN_SAME, DL_RN_OK, DL_RN_EXTENSION, DL_RN_BADCHAR };
int downloads_rename_check(const wchar_t *oldName, const wchar_t *typed, BOOL dir, wchar_t *out, int cch);
extern const wchar_t *DL_SORT_LABELS[DL_SORTS];

/* ---------------------------------------------------------------- Workspace (workspace.c) --------------------- */
extern const wchar_t *POSITION_LABELS[POSITIONS];
void workspace_launch(HWND owner);                   /* start the apps and place their windows */
void workspace_tick(void);                           /* TIMER_WORKSPACE */
void workspace_target(const RECT *work, int pos, int x, int y, int w, int h, RECT *out);
int  workspace_snap(const RECT *mon, POINT p);       /* the position a drop at p in a monitor snaps to */
int  workspace_current_monitors(LayoutMon *out, int max);
int  workspace_find_layout(const LayoutMon *cur, int n);   /* the saved setup with these monitors; -1 */
int  workspace_current_layout(void);                 /* the saved setup matching the monitors now; -1 */
void workspace_capture_layout(Layout *l);            /* the monitors now, named "2026-11-24-1" */
Place *workspace_place_of(Layout *l, int appId);     /* NULL if the app has no place in it */
void workspace_set_place(Layout *l, const Place *p);
void workspace_unplace(Layout *l, int appId);
void workspace_remove_app(int index);                /* from the list and from every setup */
HWND workspace_find(const App *a);                   /* the app's open window, or NULL */
int  workspace_open_windows(HWND *out, int max);     /* open app windows, for "add from an open window" */
void workspace_app_from_window(HWND w, App *a);
void workspace_app_from_file(const wchar_t *path, App *a);
BOOL workspace_place_from_window(HWND w, const Layout *l, Place *p);   /* where it is now, on l's monitors */
HBITMAP workspace_app_icon(const App *a, int size);  /* 32-bit premultiplied, or NULL */
void workspace_apply_desktops(const App *a);         /* its "all desktops" box was edited: on or off now, if open */

/* ---------------------------------------------------------------- virtual desktops (desktops.c) --------------- */
BOOL desktops_app_id(HWND w, wchar_t *out, int cch); /* the app ID Explorer knows the window's app by */
int  desktops_app_pinned(const wchar_t *appId);      /* on all desktops: 1, 0, or -1 if Windows won't say */
BOOL desktops_pin_app(const wchar_t *appId, BOOL on);
#define DESKTOPS_MAX 30
typedef struct {
    GUID desktop;               /* the desktop it's on (a pinned window reports one of its own) */
    BOOL canMove, windowPinned, appPinned;
    wchar_t appId[130];
} DesktopState;
BOOL desktops_available(void);                       /* can Jig Rack reach Windows' desktops on this build? */
int  desktops_list(GUID *ids, wchar_t (*names)[64], int max);   /* in Task View's order; -1 if it can't */
void desktops_menu_label(int n, const wchar_t *name, wchar_t *out, int cch);   /* "&2  LT LL287CJ", "&1  Desktop 1" */
void desktops_window_state(HWND w, DesktopState *s);
BOOL desktops_pin_window(HWND w, BOOL on);           /* this window only, on all desktops or not */
BOOL desktops_move_window(HWND w, const GUID *to);
void desktops_pick(HINSTANCE inst, HWND owner);      /* the tray's "Move window to desktop": click one, choose */

/* ---------------------------------------------------------------- agent desktops (agents.c) ------------------ */
#define WM_AGENTS (WM_APP + 60)         /* "--pair" -> running copy: a pairing changed */
#define MAX_AGENT_IMAGES 16
typedef struct {                        /* a LabWare image, and the agent terminal driving it */
    wchar_t client[64];                 /* its GEM client name ("BaseLabWare8") */
    DWORD pid;
    FILETIME started;                   /* the process's start, so a reused pid isn't mistaken for it */
    int port;
    HWND term;                          /* the terminal window; NULL until an agent has used the image */
    DWORD claude;                       /* the claude process in it */
} AgentImage;
int  agents_pair_main(void);            /* "--pair": the Claude Code hook; always 0 */
void agents_init(HWND owner);
void agents_apply(void);                /* g_set.agentsOn changed, or a pairing did */
void agents_tick(void);                 /* TIMER_AGENTS */
void agents_soon(void);                 /* TIMER_AGENTS_SOON */
void agents_scan(void);
void agents_stop(void);
int  agents_list(AgentImage *out, int max);
void agents_describe(const AgentImage *a, wchar_t *out, int cch);
void agents_hook_json(wchar_t *out, int cch);   /* the hook entry for Claude Code's settings.json */
int  agents_registry(AgentImage *out, int max); /* the images AIApi lists */
void agents_resolve(const char *hookJson, const AgentImage *imgs, int n, wchar_t *client, int cch, DWORD *pid);
BOOL agents_json_str(const char *json, const char *key, wchar_t *out, int cch);
long agents_json_num(const char *json, const char *key, long dflt);
void agents_use_registry(const wchar_t *dir);   /* tests */
void agents_use_pairs_file(const wchar_t *path);

/* ---------------------------------------------------------------- desktop tidy (tidy.c) ----------------------- */
#define WM_TIDIED (WM_APP + 61)         /* tidy worker -> tray window: lp = TidyResult* (HeapAlloc'd) */
enum { TIDY_AUTO, TIDY_NOW, TIDY_UNDO };
typedef struct { int what, moved, failed, recent, kept; } TidyResult;
BOOL tidy_destination(const wchar_t *name, BOOL dir, wchar_t *out, int cch);   /* "Builds\M0766"; FALSE: it stays */
void tidy_run(const wchar_t *folder, BOOL dry, TidyResult *r);   /* folder NULL = the desktop */
void tidy_undo(TidyResult *r);                       /* put back the last run */
BOOL tidy_can_undo(wchar_t *run, int cch);           /* the last run's time, if there's one to undo */
BOOL tidy_async(HWND notify, int what);              /* TIDY_*, on a worker thread; FALSE if one's running */
void tidy_report(const TidyResult *r);               /* its notification */
void tidy_apply(HWND owner, BOOL starting);          /* (re)schedule */
void tidy_tick(HWND owner);                          /* TIMER_TIDY */
void tidy_desktop_folder(wchar_t *out, int cch);
void tidy_use_moves_file(const wchar_t *path);       /* tests */

/* ---------------------------------------------------------------- off-screen rescue (rescue.c) --------------- */
int  rescue_now(void);                               /* the tray command: move every off-screen window back */
void rescue_report(void);                            /* --offscreen: list them in the log, move nothing */
BOOL rescue_reachable(const RECT *band, const RECT *works, int n, int minWidth);
void rescue_target(const RECT *frame, const RECT *work, RECT *out);
