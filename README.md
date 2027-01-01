# WinBlood

A slim Windows 11 taskbar and search window written in [Blood](https://github.com/anomalyco/blood), with a thin C layer for the Windows calls. Its ideas and its tray rules come from WinRust's topbar, the search window's from its rust-search (`licenses/WinRust-MIT.txt`).

| Command | What it does |
| --- | --- |
| `winblood` | Preview above the taskbar in use. Changes nothing else. |
| `winblood --live` | Takes the place of the Windows taskbar. A guard process puts it back when the bar ends. |
| `winblood --search show` | Opens the search window. The bar starts it in the background. |
| `winblood --quit` | Closes the bar and the search window. |

Right-click an empty part of the bar for its height (24 to 56 px), the tray icons to keep on it, and Quit. Settings are in `%APPDATA%\WinBlood\bar.txt`.

## Search

Alt+Space opens one window for apps, files, folders and sums such as `(2+3)*4`. Another program that holds Alt+Space keeps it until it ends; the bar's right-click menu opens the window too.

| Key | What it does |
| --- | --- |
| Enter | Opens the result, or copies a sum's result |
| Ctrl+Enter | Shows the file in its folder |
| Ctrl+Shift+Enter | Opens it as administrator; Windows asks first |

It lists the names on all fixed drives at start, without administrator rights, and follows changes. Names only, not contents. What you opened before stands higher; `%APPDATA%\WinBlood\search.txt` keeps the last 200.

## Build

Needs Blood 0.0.29 in WSL at `~/.winblood/blood-0.0.29`, `libLLVM-21.so` and Python 3 in the same distro, and MinGW GCC on the Windows `PATH`.

```sh
tools/build.sh                # build/winblood.exe, from Git Bash
wsl -d docker sh tools/test.sh   # tests of core/
tools/dry.sh                  # build/dry.exe: clicks are only logged; see bar/native/test
build/index_test.exe FOLDER   # the file index, checked in an empty folder
```

`core/` decides sizes, layout, grouping and settings. `bar/*.blood` is the event loop and drawing. `bar/native/` talks to Windows.
