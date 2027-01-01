# WinBlood

A slim Windows 11 taskbar written in [Blood](https://github.com/anomalyco/blood), with a thin C layer for the Windows calls. Its ideas and its tray rules come from WinRust's topbar (`licenses/WinRust-MIT.txt`).

| Command | What it does |
| --- | --- |
| `winblood` | Preview above the taskbar in use. Changes nothing else. |
| `winblood --live` | Takes the place of the Windows taskbar. A guard process puts it back when the bar ends. |
| `winblood --quit` | Closes the bar. |

Right-click an empty part of the bar for its height (24 to 56 px), the tray icons to keep on it, and Quit. Settings are in `%APPDATA%\WinBlood\bar.txt`.

## Build

Needs Blood 0.0.29 in WSL at `~/.winblood/blood-0.0.29`, `libLLVM-21.so` and Python 3 in the same distro, and MinGW GCC on the Windows `PATH`.

```sh
tools/build.sh                # build/winblood.exe, from Git Bash
wsl -d docker sh tools/test.sh   # tests of core/
tools/dry.sh                  # build/dry.exe: clicks are only logged; see bar/native/test
```

`core/` decides sizes, layout, grouping and settings. `bar/*.blood` is the event loop and drawing. `bar/native/` talks to Windows.
