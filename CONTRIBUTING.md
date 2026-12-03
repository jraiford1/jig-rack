# Contributing to Jig Rack

Thanks for helping. Jig Rack is a small personal tool, and these are the things a pull request is reviewed against.
If something here gets in the way of what you want to build, open an issue and ask.

## Every feature can be turned on and off

- New functionality has its own switch in Settings, and it starts **off**. A missing settings key means off.
- Installing or updating Jig Rack changes nothing on anyone's PC: no new tray icons or taskbar buttons, nothing
  acting on their files or windows on a timer, no Windows settings changed, until they turn that feature on.
- Turning a feature off stops it completely (its timers, hooks and watchers), and puts back any Windows setting
  it changed.
- Options inside a feature (how often, which folders) belong to it and can have sensible defaults once it's on.
- A tray menu command that does nothing until it's chosen can be in the menu without a switch.

## Only the person changes the settings

Jig Rack saves settings only when the person changes one: in the Settings window, or with a choice that is itself a
setting, such as picking a sort in the Downloads jump list. A feature never saves settings on its own. For example,
moving a window that Workspace placed doesn't change the Workspace layout.

## Be gentle with the PC

- Use what Windows tells you (registry change notifications, WinEvents, Security Center callbacks) rather than
  polling. If a feature has to poll, say why in the pull request.
- Never delete the person's files or Windows' records. Anything that moves or renames files can be undone.
- If a feature moves, renames or changes things, add a command-line option that writes to a log what it would do,
  without doing it (like `--offscreen <log file>`), so it can be checked safely on a real PC.
- A control does what its label says, to the thing the person picked, and nothing else.

## Code

- Native C with Win32 and the Windows SDK. A new library or runtime may be fine, but the pull request has to say why
  it's needed, and it's discussed before the pull request is accepted. Match the style of the file you're in.
- `build.cmd` builds with no new warnings, and `JigRack.exe --selftest <log file>` reports `0 failure(s)`. New logic
  comes with self-tests.
- New files carry the same GPL-3.0-or-later notice as the others.
- The feature gets a section in `README.md`.

## Pull requests

- One feature per pull request, branched from the current `main`. If `main` moves on, rebase before asking for a
  review.
- Bump the version to the next one after `main`'s, in `src\version.h` and `src\jigrack.manifest` together. If another
  pull request takes that number first, renumber when you rebase.
- Say what it does, how, and how you tested it: what you tried on a real PC, and what you couldn't test.
- Jon tries each pull request on his own PC before it's merged.
