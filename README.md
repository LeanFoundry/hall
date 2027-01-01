# WinBlood

Light everyday tools for Windows 11: taskbar, search, file manager, Task Manager, disk map and photo viewer. All in one program of about 0.9 MB, written in [Blood](https://github.com/anomalyco/blood) with a thin C layer for the Windows calls.

Pictures, and an honest comparison with Windows and WinRust: [leanfoundry.github.io/winblood](https://leanfoundry.github.io/winblood/)

**Inspired by [WinRust](https://github.com/HuhDept/WinRust)**, which is prettier and does far more. WinBlood is an independent project, written anew; see [NOTICE](NOTICE).

| Files | Settings |
| --- | --- |
| ![The file manager with the Windows folder open](docs/files.png) | ![The settings window with switches for tray icons and bar items](docs/settings.png) |

> **Early version.** WinBlood has run on one PC only, and Blood itself is a pre-alpha. Nobody has audited the code.

## Install

You need Windows 11 on x86-64 with AVX2 (Intel Haswell, AMD Zen or newer).

1. Download `winblood-vX.Y.Z-windows-x64.zip` and `SHA256SUMS` from the [latest release](https://github.com/LeanFoundry/winblood/releases/latest). In PowerShell, compare `(Get-FileHash <file>).Hash` with the line in `SHA256SUMS`.
2. Unpack it to a folder where it can stay, such as `%LOCALAPPDATA%\Programs\WinBlood`.
3. The program is not code-signed. If SmartScreen warns, choose **More info**, then **Run anyway**.
4. Run `winblood.exe` to see the bar above your taskbar, as a preview. Right-click it and quit.
5. Run `winblood.exe --live` to have it take the taskbar's place.
6. In its settings, switch on **Start when I sign in** and **Open folders with WinBlood** if you like them.

WinBlood needs no administrator rights and writes only to your own user account.

### Remove

Switch off **Start when I sign in** and **Open folders with WinBlood** in the settings first. Then run `winblood.exe --quit`, which brings the Windows taskbar back, and in PowerShell:

```powershell
Remove-Item "$env:APPDATA\Microsoft\Windows\Start Menu\Programs\WinBlood *.lnk"
Remove-Item -Recurse HKCU:\Software\Classes\WinBlood.Photo
Remove-Item -Recurse "$env:APPDATA\WinBlood"
```

Last, delete the folder with the program.

## Commands

| Command | What it does |
| --- | --- |
| `winblood` | Preview above the taskbar in use. Changes nothing else. |
| `winblood --live` | Takes the place of the Windows taskbar. A guard process puts it back when the bar ends. |
| `winblood --search show` | Opens the search window. The bar starts it in the background. |
| `winblood --files [FOLDER]` | Opens the file manager. |
| `winblood --tasks` | Opens the Task Manager, which is in the Start menu and the bar's menu too. |
| `winblood --disk [X:]` | Shows what takes the room on a drive. In the Start menu and the bar's menu too. |
| `winblood --photo [FILE]` | Shows a picture and the others of its folder. In the Start menu and under "Open with" too. |
| `winblood --settings` | Tray icons, bar items and height. In the Start menu and the bar's menu too. |
| `winblood --quit` | Closes the bar and the search window. |

## Bar and settings

Right-click an empty part of the bar for the settings and Quit. The settings window chooses the tray icons and the items (network, volume, battery, clock) on the bar, its height (24 to 56 px), starting at sign-in and opening folders; the bar follows at once. `%APPDATA%\WinBlood\bar.txt` keeps the choices, `tray.txt` the programs that have shown a tray icon.

## Search

Alt+Space opens one window for apps, files, folders and sums such as `(2+3)*4`. Another program that holds Alt+Space keeps it until it ends; the bar's right-click menu opens the window too.

| Key | What it does |
| --- | --- |
| Enter | Opens the result, or copies a sum's result |
| Ctrl+Enter | Shows the file in its folder |
| Ctrl+Shift+Enter | Opens it as administrator; Windows asks first |

It lists the names on all fixed drives at start, without administrator rights, and follows changes. Names only, not contents. What you opened before stands higher; `%APPDATA%\WinBlood\search.txt` keeps the last 200.

## Files

"Open folders with WinBlood" in the bar's menu makes Win+E and every opened folder come here, for the current user; clicking it again gives them back to Explorer.

The list is Windows' own, so its menus, dragging, copying, renaming and undo are the usual ones. Around it: tabs, a path to click or type, a filter, drives, Linux (WSL), the network and pinned folders (right-click a folder in the left pane). `%APPDATA%\WinBlood\files.txt` keeps the pins and the window's place.

| Key | What it does |
| --- | --- |
| Ctrl+T, Ctrl+W, Ctrl+Tab | New tab, close tab, next tab |
| Ctrl+Enter or middle click | Opens the folder in a new tab |
| Ctrl+L, Ctrl+F | Type a path, filter by name |
| Alt+Left, Alt+Right, Alt+Up | Back, forward, folder above |

## Task Manager

Processes by app, performance, startup apps, services and details, read once a second. What Windows keeps for administrators, such as ending a service's process, it offers to do after a restart as administrator. Right-click a process for its priority, efficiency mode, suspend, its file and its command line. `%APPDATA%\WinBlood\tasks.txt` keeps the page, the sorting and the window's place.

| Key | What it does |
| --- | --- |
| Tab, Shift+Tab | Next page, page before |
| Ctrl+F | Filter by name |
| Left, Right | Close or open an app's processes |
| Delete | End the task, or switch the startup app or service |

## Disk usage

A map of one folder at a time: the larger a tile, the more room it takes. It reads a drive in seconds without administrator rights, counts what the files take on the disk, and counts a file with several names (hard links) once. Folders that are closed to you are counted below the map, with a button that reads them as administrator. `%APPDATA%\WinBlood\disk.txt` keeps the window's place.

| Key | What it does |
| --- | --- |
| Click | Opens a folder, shows a file in its folder |
| Middle click | Shows a file or folder in the folder it is in |
| Right click, Backspace | Goes back up |
| Tab, Shift+Tab | Next drive, drive before |
| F5 | Reads the drive again |
| Esc | Closes the window |

## Photos

Every picture Windows has a codec for, upright as the camera held it, and moving GIFs. To open pictures with it always: right-click one, "Open with", "Choose another app", WinBlood Photos, "Always". Turning a picture changes the view only, not the file, and printing prints the file. `%APPDATA%\WinBlood\photo.txt` keeps the window's place.

| Key | What it does |
| --- | --- |
| Left, Right, Home, End | Picture before, next, first, last |
| Wheel, +, - | Closer, farther |
| Double click | Actual size, and back to fitted |
| 1, 0 | Actual size, fitted |
| R, Shift+R | Turns right, left |
| F11, F5 | Full screen, slide show |
| Ctrl+C, Ctrl+P, Delete | Copy, print, to the Recycle Bin |

## Build

On Windows you need Git Bash, MinGW GCC 15 on the `PATH`, and WSL with `curl`, clang, lld, Python 3 and `libLLVM-21.so` (`libllvm21` in Ubuntu 26.04). The first build fetches Blood 0.0.29 into `~/.winblood` in WSL.

```sh
tools/build.sh                # build/winblood.exe, from Git Bash
wsl sh tools/test.sh          # tests of core/
tools/dry.sh                  # build/dry.exe: clicks are only logged; see bar/native/test
build/index_test.exe FOLDER   # the file index, checked in an empty folder
build/host_test.exe           # filling boxes, compared with the plain formula
build/photo_test.exe          # reading and drawing pictures, on ones it makes
build/setup_test.exe          # the folder switch and "Open with", on registry keys of its own
```

`core/` decides sizes, layout, grouping and settings. `bar/*.blood` is the event loop and drawing. `bar/native/` talks to Windows.

## License

[Apache License 2.0](LICENSE). [NOTICE](NOTICE) names what comes from WinRust, and `licenses/` has its license. A release also holds the licenses of Blood and of the MinGW-w64 runtime.
