# Jig Rack

<img src="docs/jigrack-icon.png" alt="The Jig Rack icon: a pegboard with a wrench and a screwdriver" width="64" align="right">

A rack of small, purpose-built Windows tools ("jigs") in one notification-area app.

In a workshop, a jig is a simple fixture you build for one job so you can do it quickly and the same way every
time. Jig Rack is that idea for the desktop: one small native program (plain C, Win32 and the GDI+ flat API, no
runtime, no installer) that sits in the tray and holds a few single-purpose tools. It's meant to be light: no
background polling it doesn't need, no services, no drivers.

## The jigs

### Battery

Shows the battery levels of your wireless mice and keyboards:

- **Logitech**, without G HUB: every mouse, trackpad, trackball, keyboard or number pad on a Logitech receiver
  (LIGHTSPEED, Unifying, Bolt) or plugged in by its cable, read directly over HID++.
- **Bluetooth**: every paired Bluetooth mouse or keyboard that reports its battery to Windows (the level Settings →
  Bluetooth & devices shows). Headphones, phones and the like are left out.

Turn it on in **Settings → Devices** with **Show the battery levels of mice and keyboards**. There's nothing to
pick: every one found counts, and the tab lists them with their levels. A Logitech device that's asleep doesn't
answer, so it shows up once it wakes (or move it, press a key, and click **Refresh**).

- **The tray icon** shows the connected device with the lowest level, as a small mouse above a horizontal battery
  with the percentage in it (with **Show the lowest battery in place of the Jig Rack icon** ticked). When no mouse
  or keyboard is connected, it's the Jig Rack icon.
- **The tray menu** lists each device with its level at the top; choosing one opens this tab.
- **Hover** for every device's level.

| Colour | Meaning |
|---|---|
| Blue | Charging |
| Red | Low: at or below the **Low battery** level (20% unless you change it) |
| Yellow | 50% or less |
| Green | Above 50% |

A device that disconnects (turned off, asleep, out of range) stays in the menu and the tooltip as "not connected",
with its last level, but no longer counts for the tray icon. After 10 minutes not connected it leaves the list;
every 3 minutes Jig Rack looks for devices again, so it comes back once it answers. A Bluetooth device leaves when
Windows no longer lists it.

**Low battery at or below** (on the same tab) sets what "low" means: the meter turns red there, and hot corner
countdowns can warn you when any device is that low (see below).

One thread does the work while it's on. It keeps every Logitech receiver and cable open, so the devices' own battery
events, and the receiver's notices of a device connecting or dropping, show up at once; a backstop check (one
20-byte request and its reply) runs every 5 s per device, every 30 s for one that's asleep. It looks for receivers
plugged in or out every 15 s, and searches every slot without a device every 3 minutes (sooner while a receiver has nothing found on it: after
30 s, 1 and 2 minutes), and again 3 s after you
unlock the PC, it wakes from sleep, or a USB input device (a receiver, mouse or keyboard) arrives or leaves. Turned
off, it does nothing at all.

For Bluetooth, Windows does the reading: it keeps each paired device's battery level as a device property
(`{104EA319-6EE2-4701-BD47-8DDBF425BBE5} 2`), which Jig Rack reads with the configuration manager once a minute
(Windows sends no notice when it changes). A device counts as a mouse or keyboard when Windows has one of its parts
in its Mouse or Keyboard class. There's no charging state, so the meter's colour follows the level only.

### Hot corners

Rest the cursor in a screen corner and something happens: lock the PC, sleep, turn off the screens, show the
desktop, open Task View, or run a command. There are none until you add one; a new rule starts as resting 5 s in
the **top-right of the workspace** to lock the PC.

Set it up in **Settings → Hot Corners**: a list of rules, with **+** and **-** to add and remove them. Each rule
picks:

- **Corner**: top-left, top-right, bottom-left or bottom-right.
- **Where**: the whole workspace (all monitors together), any monitor, or one particular monitor.
  - "The workspace's top-right" is the top-right corner of the monitor that reaches furthest right (the highest one
    if two tie), so the corners between monitors don't count. The other three work the same way.
  - "Any monitor" is that corner of every monitor.
  - A particular monitor is remembered by its display device path, so it's the same screen after docking or
    rearranging; while it isn't connected the rule does nothing.
- **Action**, and for "Run a command" the command (a program with its arguments, a document or a URL).
- **Delay**: how long the cursor has to rest there, in seconds (decimals are fine).
- **Show the countdown**: a white, black-outlined countdown next to the corner, from 0.5 s in. It's a layered,
  click-through window that never takes focus.
- **Warn if a battery is low** (part of the countdown, so only with it on): a red line with the countdown says
  "Battery 12% — charge it" when a mouse or keyboard is at or below the Devices tab's low level and isn't
  charging (the last reading counts, even while it sleeps). Handy on the corner you use to lock the PC
  before walking away.

Two rules can share a corner (say, show the desktop after 1 s and lock after 5 s); each fires at its own time.

- The cursor counts as "in the corner" within 3 px of it. The position is polled every 100 ms with
  `GetCursorPos` (which also works over elevated windows), and only while there's at least one rule. Corners are
  recalculated when the display layout changes, and every 5 s as a backstop.
- A click cancels (so a window's close button in that corner still works). After an action or a cancel, the cursor
  has to leave the corner before that rule can fire again, so coming back from the lock screen doesn't lock again.

### Eject media

Safely remove a USB drive, an external USB disk or a memory card without hunting for the "Safely Remove Hardware"
icon. Right-click the tray icon: each drive that can be removed is right there in the menu, for example
**Eject E: BACKUP — Samsung PSSD T7 (1.0 TB)**, so it's one click, with **Eject all disks** when there's more than
one. With nothing to eject the menu is just Settings and Exit. A notification says when it's safe to unplug, or, for
each disk that couldn't be ejected, why: usually a program with a file open on it, named when Windows says which
(for example "F: SanDisk Ultra: in use by notepad.exe"). The other disks are still ejected.

- The list is what "Safely Remove Hardware" offers, plus a card in a built-in reader. It comes from Windows' device
  list, not the drive letters, so a disk with no letter (formatted for a Mac, say: **Eject Samsung PSSD T7
  (2.0 TB)**) and an empty drive that can be unplugged (a USB floppy drive) are listed too. A disk with several drive
  letters is one entry, since ejecting it removes them all. The Windows drive and internal disks are never listed,
  and nor is an empty built-in card reader.
- Ejecting asks Windows to remove the device, just as "Safely Remove Hardware" does, so Windows makes sure nothing
  has a file open and flushes the drive first. A card in a built-in reader is dismounted and its media ejected,
  leaving the reader. It runs in the background and retries for a moment if a file was only just closed.
- The list is read each time the menu opens; there's nothing running in between.
- The program holding a disk comes from the System event log, where Windows records each program that stops an
  eject (Kernel-PnP event 225). The log has the full path and process id. A card in a built-in reader can't say
  which program; its notification just says a file is open.

### Downloads

Like the Downloads stack in a Mac's Dock: a Downloads button on the taskbar of every monitor (Windows' own
Downloads icon unless you pick another, with no label, so it takes about as much room as a pinned icon).

- **Click it** and a panel pops up above it with the folder's items (the first ones by your sort), each with its icon, size and how
  long ago it arrived ("5 min ago", "Yesterday", "Nov 3"). Click one to open it, drag it out to copy or move it
  anywhere (Explorer, the desktop, an email), or right-click it for Explorer's full menu (Open with, Send to, Copy,
  Delete, Rename, Properties and the rest; Shift for the extra items) with **Show in folder** on top. **Rename** (or
  F2 on the selected item) edits the name right in the list, as in Explorer: the name is selected without its
  extension, Enter keeps it, Esc cancels, and changing the extension asks first. Click
  the button again, press Esc or click anywhere else to close it.
- **Right-click it** for the stack's menu: **Sort by** Date Created, Date Modified, Name, Size or Kind, the direction
  ("Newest first" or "Oldest first", "A to Z" or "Z to A"...; the current ones are ticked), **Open Downloads** and
  **Downloads settings…**, above Windows' own "Close window".
- Files still downloading (`.crdownload`, `.part` and the like), hidden files and `desktop.ini` are left out.

Set it up in **Settings → Downloads**: turn the button on, **On all monitors** (otherwise only the main one),
**On all virtual desktops** (on unless you untick it; otherwise the button is only on the desktop that was showing
when Jig Rack started, as with any window), the icon (**Change icon…** picks one from any `.ico`, `.exe` or `.dll`; **Default** goes back to Windows' Downloads
icon), the folder (any folder, not just Downloads), and **Show** [20] **items**, **Sorted by** [Date Created]
[Newest first]. The sort decides both which items you get and their order: Date Created (when the file arrived; a
file moved in from the same drive keeps its old date), Date Modified, Name, Size (folders count as nothing) or Kind
(folders, then by type), each either way. Choosing a sort sets its usual direction: newest and largest first, names
and kinds A to Z.

How it works: Jig Rack keeps tiny, invisible, click-through windows whose taskbar buttons are the Downloads button,
and one becomes the panel when clicked. How many depends on Windows' "show my taskbar apps on" setting, so that each
taskbar has exactly one button: all taskbars (the Windows default): one window, which shows on every taskbar; the
main taskbar and the one where the window is open: one per other monitor; only where it's open: one per monitor. The
panel opens over the taskbar that was clicked. Hovering shows a preview with the first few items. The windows have their
own taskbar identity (AppUserModelID), so they never group with anything else, can't be pinned, and have their own
right-click menu (a jump list, whose entries run `JigRack.exe --downloads <command>`, which passes the command to the
running copy). The folder is read only when the panel opens.

### Workspace

One click starts your standard apps and puts each window where you want it: right-click the tray icon and choose
**Launch workspace**. An app that's already open isn't started again; its window is just moved into place.

Where the apps go depends on the monitors you have connected, so it's kept per **monitor setup**: how many
monitors, their sizes and where they sit (turning one to portrait makes a different setup). Launch workspace uses
the saved setup that matches the monitors connected now; if none does, it starts the apps without placing them
and says so.

Set it up in **Settings → Workspace**:

- **Apps** (left), started in this order: **+** adds one, from a window that's open now (its program, or the app
  ID for a Store app such as the new Outlook or Teams; it's also placed where that window is) or from a program
  file; **-** removes it; **Up** and **Down** reorder. Below: the selected app's **Program**, **Arguments**,
  **Title contains** (to pick one of its windows, for example one Chrome window of several) and **Show on all
  virtual desktops**: every window of the app shows on every desktop, as Task View's "Show windows from this app
  on all desktops" does (Windows remembers it for the app, so it applies to all of the app's windows even with
  Title contains). Ticking or clearing it takes effect at once if the app is open, otherwise (ticking) at the next
  launch. It's a setting like the others: it changes only when you change it, whatever is set in Task View or with
  Move window to desktop. A launch puts an app with the box ticked on all desktops and leaves the others as they
  are. (Windows has no documented way to do this; Jig Rack
  uses Explorer's own, and if a future Windows changes it the log says so and nothing else is affected.)
- **Monitor setup** (right): **Add current** saves the monitors you have now, named with the date and a number
  (`2026-11-24-1`; change it under **Name**). **Remove** deletes the chosen one. The one matching your monitors
  is marked "(these monitors)".
- The picture shows the chosen setup's monitors, to scale, with each placed app's icon in the middle of where it
  goes. **Drag an app** from the list onto a monitor and it snaps: on a landscape monitor the top band gives the
  left half, maximized or the right half, and lower down the left, middle or right third; on a portrait monitor,
  the top half, maximized or the bottom half. Drag a placed app to move it. **Right-click** it for every
  position, **Where its window is now** (its exact place, kept in % of the monitor), or **Remove from this
  setup**. Apps not placed in a setup are marked "(not placed)" and are just started.

Each started app's window is waited for (up to a minute) and placed as soon as it shows, then once more a moment
later, after the app has restored its own last position and adapted to the monitor's scaling. The window's
visible edge lines up with the target (Windows' invisible resize borders are allowed for). A window of an app
running as administrator can't be moved by Jig Rack; the log says so. If an app doesn't open in time, a
notification says which.

### Off-screen rescue

A window sometimes ends up with its title bar off every monitor (after docking or undocking, or a change of monitor
layout), so it can't be dragged back. Right-click the tray icon and choose **Rescue off-screen windows**: each such
window is moved onto the nearest monitor, the same size unless it's bigger than the monitor, as close to where it
was as fits. A notification says how many it moved. It runs only when you choose it; nothing watches your windows
in the background.

A title bar counts as out of reach with less than 50 px of it on a monitor (more on scaled monitors), or behind a
taskbar. What counts: windows a person uses (titled app windows, or dialogs with a title bar); not tool windows,
windows on another virtual desktop, maximized ones or Jig Rack's own. For a minimized window, the place it will be
restored to is checked and fixed, and it stays minimized. A window of an app running as administrator can't be
moved; the log says so.

### Move window to desktop

Right-click the tray icon and choose **Move window to desktop**. The cursor becomes a crosshair and the window under
it is outlined in blue; click the one to move (Esc or a right-click cancels). A menu then lists every virtual desktop
by name, as Task View does (an unnamed one is "Desktop 1" and so on; the window's own desktop is checked), and
**Show on all desktops**, ticked when the window is on all of them: choose it to switch that on or off. Choose a
desktop and the window goes there (off all desktops, if it was on them); you stay where you are. Hold **Shift** as
you choose the desktop to go there with it: Windows switches to that desktop and the window is in front. (Shift
does nothing on **Show on all desktops**.)

It changes only the window you picked, and never your settings. To put every window of an app on all desktops,
use the app's box on the Workspace tab. If the picked window's app is on all desktops as a whole (that box, or Task
View), moving it or unticking **Show on all desktops** takes that one window out: the app's other open windows stay
on all desktops as they are, but the app as a whole no longer is, so windows it opens later aren't, until the next
**Launch workspace** puts it back.

Like the Workspace's all-desktops setting, this uses Explorer's own interfaces, which Windows doesn't document and
which change between Windows builds (these are 24H2's, checked on build 26300). If Jig Rack can't reach them, the
item isn't in the menu.

### Tray icons

Windows 11 hides a new app's tray icon behind the ^ until you turn it on, so a program can run without you
noticing it. **Settings → Tray Icons** has two switches for that (plus the weekday icon's, below), each on its own and
off until you turn it on; every change shows at once:

- **Show new apps' tray icons**: an icon Windows hasn't been told about is turned on as soon as it appears. Icons
  you've turned on or off yourself in Windows' Other system tray icons stay as you set them, so that's where you
  hide one.
- **Security alert**: Windows Security's own shield is on the taskbar only while Windows Security reports a problem
  (antivirus, firewall, updates...), and hidden while all is well. Jig Rack checks again every minute as well as
  when Windows says the status changed.

To have the icons you hide gone completely rather than behind the ^, turn off **Hidden icon menu** in Windows'
taskbar settings.

Under the hood: each icon is a record in `HKCU\Control Panel\NotifyIconSettings`, whose `IsPromoted` value is 1
(shown), 0 (hidden) or missing (not decided, so hidden); Explorer applies a change at once, and Windows' own
Settings page does nothing more than write it. Jig Rack sets that value and never deletes a record. It watches the
records with Windows' registry change notification, and Windows Security with its own change notification and a
check once a minute (a status Windows reports wrongly at sign-in may never be followed by a change notice).

### Weekday

Turn on **Show the day of the week** on **Settings → Tray Icons** (it's off until you do) and a second tray icon
shows the day of the week (**WED**, in your language's short form), white on a dark taskbar
and dark on a light one; its tooltip is the full date. It changes at midnight, and after the PC wakes or the clock
is changed. Windows puts a new tray icon in the hidden overflow at first: to keep it beside the clock, turn it on
under Settings → Personalization → Taskbar → Other system tray icons (it's listed as Jig Rack), then drag it next to
the clock if you like. It shows on the main taskbar only, as all tray icons do. Its right-click menu is Jig Rack's.

## Tray menu and settings

The tray icon is the Jig Rack icon (a workshop pegboard with a wrench and a screwdriver), or the battery
meter of the lowest mouse or keyboard if you've turned that on. Right-click it for the battery jig's devices and
their levels (when it's on), **Launch workspace** (once there are apps on the Workspace tab), **Rescue off-screen windows**, **Move window to desktop**,
**Eject** (one item per removable drive), **Jig Rack Settings…** and **Exit** (double-clicking the icon opens Settings too).

**Settings** opens a window with a tab for each jig; its bottom-left corner shows the version and the commit it
was built from (for example "Jig Rack 2.0.0.70 (1a2b3c4)"; see *Versions* below). Every change is saved and takes effect at once; there's
nothing to apply and no restart. The settings live in `%APPDATA%\Jig Rack\settings.ini` (UTF-16, written by the
window). With no settings file nothing is set up: no mouse is chosen, there are no hot corners, no Downloads button
and no workspace apps.

Only one copy runs at a time. If Explorer restarts, the icon comes back on its own.

## Build

You need Visual Studio (2022 or later) with the **Desktop development with C++** workload.

```bat
build.cmd
```

`build.cmd` finds Visual Studio with `vswhere`, sets up the x64 tools (`vcvars64.bat`), compiles the resources
(version, icon, manifest, the Settings dialogs) and `src\*.c`, and writes `build\JigRack.exe`. The libraries are
linked through `#pragma comment(lib, ...)` in the source, so there's no project file. The app draws its own icon:
if `src\jigrack.ico` is missing, `build.cmd` builds once without it, has the exe write it (`--write-ico`), and
builds again.

### Versions

A version is the release, then the build number: **2.0.0.70** is a build of release 2.0.0, from the 70th commit on
its branch. `build.cmd` counts the commits with git, and the Settings window and the log also show the commit's ID,
with "with changes" when the build includes edits that aren't committed. A build made outside a git checkout is
numbered 0 and shows no ID.

The release (`2.0.0`) is in `src\version.h` and `src\jigrack.manifest`, and changes only when a release is made:
one commit raises it, and that commit is tagged `v<release>`. Pull requests leave it alone.

| Source | What's in it |
|---|---|
| `src\main.c` | Start-up, the tray icon and menu, the log, the command-line diagnostics |
| `src\settings.c` | Reading and writing `settings.ini` |
| `src\settingswnd.c` | The Settings window |
| `src\mouse.c` | The battery jig's thread, and Logitech HID++ |
| `src\bluetooth.c` | Bluetooth mice and keyboards' battery levels from Windows |
| `src\battery.c` | The battery jig's tray side: the lowest device, the menu lines, the tooltip, the warning |
| `src\hotcorner.c` | The hot corner jig, its countdown and its self-test |
| `src\media.c` | The eject media jig |
| `src\downloads.c` | The Downloads jig: the taskbar buttons, the panel and the right-click menu |
| `src\workspace.c` | The Workspace jig: starting the apps and placing their windows |
| `src\desktops.c` | Virtual desktops: an app on all of them, and Move window to desktop (Explorer's own, undocumented interfaces) |
| `src\trayicons.c` | The Tray icons jig: Windows' show/hide record for each tray icon, and Windows Security's status |
| `src\rescue.c` | The off-screen rescue |
| `src\version.h` | The release number (also in `src\jigrack.manifest`); the build number comes from `build.cmd` |
| `src\icons.c` | The tray icons (GDI+), previews and the `.ico` |

## Install

1. Copy `build\JigRack.exe` to `%LOCALAPPDATA%\Programs\Jig Rack\JigRack.exe`.
2. To start it at sign-in, put a shortcut to it in your Startup folder
   (`%APPDATA%\Microsoft\Windows\Start Menu\Programs\Startup`).
3. Start it. Windows may put a new tray icon in the `^` overflow; drag it onto the taskbar to keep it visible.

To upgrade, run `build\JigRack.exe --exit` (it closes the running copy cleanly), copy the new exe over the old one
and start it. Settings are kept.

To uninstall, exit it from the tray menu and delete the exe, the shortcut, `%APPDATA%\Jig Rack` and (if 1.0 ever
ran) `HKCU\Software\JigRack`.

## Diagnostics

| Command | What it does |
|---|---|
| `JigRack.exe --selftest <log file>` | Runs the hot corner rules on scripted cursor timelines against your real monitor layout, a settings-file round trip, the eject menu's text, the Downloads panel's choice and order of items (in a scratch folder) and where each Workspace position puts a window, where a drop snaps and which saved monitor setup matches, when a title bar is out of reach and where a lost window goes, and writes the results to the log. Never acts. Expect `0 failure(s)`. |
| `JigRack.exe --preview <folder>` | Writes the tray icons and the countdown overlay (with and without the battery warning) as PNGs and exits. |
| `JigRack.exe --demo-countdown` | Shows the countdown at the first rule's corner, without any action. |
| `JigRack.exe --snap-settings <folder>` | Opens the Settings window off-screen and saves each tab as a PNG. |
| `JigRack.exe --devices <log file>` | Lists the Logitech mice and keyboards (receiver, slot, name, type, battery) and the Bluetooth mice and keyboards reporting a battery level, in the log. |
| `JigRack.exe --media <log file>` | Lists the drives the tray menu would offer to eject, in the log. Never ejects. |
| `JigRack.exe --tray <log file>` | Lists the tray icon records the Tray icons jig would change, in the log. Changes nothing. |
| `JigRack.exe --desktops <log file>` | Lists the virtual desktops and the active window's desktop and all-desktops state, in the log. Moves nothing. |
| `JigRack.exe --downloads <command>` | What the Downloads button's right-click menu runs: `sort-added` (date created), `sort-modified`, `sort-name`, `sort-size`, `sort-kind`, `descending`, `ascending`, `open` or `settings`, passed to the running copy. |
| `JigRack.exe --offscreen <log file>` | Lists the windows the rescue would move, and where to, in the log. Moves nothing. |
| `JigRack.exe --exit` | Closes the running copy cleanly. |
| `JigRack.exe --write-ico <file>` | Writes the Jig Rack icon as a multi-size `.ico`. |
| `--settings <file>` | With any of the above (or none): use that settings file instead of the one in `%APPDATA%`. |

These run alongside a running copy. The running app writes `jigrack.log` next to the exe: the settings it loaded,
the receiver being opened or lost, the device and battery feature found, battery events and state changes, each hot
corner's position, and each action or cancel.

`tools\logi_battery.py` is a separate Python reader for the same battery query, handy for checking the mouse
outside the app (standard library only, through `ctypes`).

## Logitech HID++ notes

The battery jig talks to the receiver directly, read-only, with Logitech's HID++ 2.0 protocol:

- The receiver (`046D:C547` here) exposes several HID interfaces. Jig Rack uses the vendor collection on usage
  page **`0xFF00`** whose input reports are 20 bytes: HID++ **long reports** (report ID `0x11`).
- A request is `11 <device> <feature index> <function<<4 | software id> <params…>`, and the reply echoes the
  first four bytes. An error comes back as feature index `0xFF` (HID++ 2.0) or a short report `10 … 8F`
  (HID++ 1.0).
- The device's feature table is looked up through the root feature (`0x0000`). Jig Rack uses the first one the
  mouse supports, in this order:
  1. **UNIFIED_BATTERY `0x1004`** — percentage and charging state (newer mice).
  2. **BATTERY_STATUS `0x1000`** — percentage and charging state (older mice).
  3. **BATTERY_VOLTAGE `0x1001`** — voltage only; the percentage is estimated and the tooltip shows it with `~`.
- The list of mice comes from pinging each slot (1–6) on each receiver, and `0xFF` for a mouse on its cable, then
  asking **DEVICE_NAME `0x0005`** for its name and type; only mice, trackballs and touchpads with a battery feature
  are listed. The search uses its own HID++ software ID, so its replies are never mistaken for the monitor's.
- The mouse also sends battery events on its own (function 0 of the battery feature), and the receiver sends a
  connection notification (`10 <device> 41 …`) when the mouse connects or drops; both are handled as they arrive.

## Contributing

Pull requests are welcome; [CONTRIBUTING.md](CONTRIBUTING.md) says what they're reviewed against. In short: every
feature has a switch and starts off.

## Licence

Copyright (C) 2026 Jon Raiford.

Jig Rack is free software: you can redistribute it and/or modify it under the terms of the GNU General Public
License as published by the Free Software Foundation, either version 3 of the License, or (at your option) any
later version (**GPL-3.0-or-later**). See [LICENSE](LICENSE).
