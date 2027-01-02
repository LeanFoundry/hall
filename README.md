# Hall

Light everyday tools for Windows 11: taskbar, Start menu, search, file manager, Task Manager, disk map, photo viewer and desktop. All in one program of 1.1 MB, written in [Blood](https://github.com/anomalyco/blood) with a thin C layer for the Windows calls.

Pictures, and an honest comparison with Windows and WinRust: [leanfoundry.github.io/hall](https://leanfoundry.github.io/hall/)

**Inspired by [WinRust](https://github.com/HuhDept/WinRust)**, which is prettier and does far more. Hall is an independent project, written anew; see [NOTICE](NOTICE).

| Start | Files | Settings |
| --- | --- | --- |
| ![The Start menu with pinned apps and every app by letter](docs/start.png) | ![The file manager with the Windows folder open](docs/files.png) | ![The settings window with switches for tray icons and bar items](docs/settings.png) |

> **Early version.** Blood itself is a pre-alpha, and nobody has audited the code.

## Install

You need Windows 11 on x86-64 with AVX2 (Intel Haswell, AMD Zen or newer).

1. Download `hall-vX.Y.Z-windows-x64.zip` and `SHA256SUMS` from the [latest release](https://github.com/LeanFoundry/hall/releases/latest). In PowerShell, compare `(Get-FileHash <file>).Hash` with the line in `SHA256SUMS`.
2. Unpack it to a folder where it can stay, such as `%LOCALAPPDATA%\Programs\Hall`.
3. The program is not code-signed. If SmartScreen warns, choose **More info**, then **Run anyway**.
4. Run `hall.exe`. Choose **Install or update** to add Hall to the Start menu and to "Open with". A web page then explains each entry.
5. Open **Hall Taskbar** in the Start menu to have Hall take the taskbar's place. To look at it first, run `hall.exe --preview`, and right-click it to quit.
6. In its settings, switch on **Start when I sign in** and **Open folders with Hall** if you like them.

To move Hall, move the folder and choose **Install or update** again: what was switched on then starts from the new place.

Hall needs no administrator rights and writes only to your own user account, except for what you switch in `hall --tune`.

### Remove

1. Switch on again in `hall --tune` what you switched off there.
2. Run `hall.exe` and choose **Uninstall**. Hall closes, the Windows taskbar or Explorer comes back, and Hall's entries in the Start menu, "Open with", the folders and the sign-in go.
3. Delete the folder with the program, and in PowerShell what Hall remembered:

```powershell
Remove-Item -Recurse "$env:APPDATA\Hall"
Remove-Item -Recurse HKLM:\SOFTWARE\Hall    # as administrator, if you used hall --tune
```

## Commands

| Command | What it does |
| --- | --- |
| `hall` | Asks whether to install or uninstall Hall. |
| `hall --preview` | The bar above the taskbar in use. Changes nothing else. |
| `hall --live` | Takes the place of the Windows taskbar. In the Start menu as Hall Taskbar. A guard process puts it back when the bar ends. |
| `hall --search show` | Opens the search window. The bar starts it in the background. |
| `hall --search start` | Opens the Start menu, or closes it. |
| `hall --files [FOLDER]` | Opens the file manager. In the Start menu too. |
| `hall --tasks` | Opens the Task Manager, which is in the Start menu and the bar's menu too. |
| `hall --disk [X:]` | Shows what takes the room on a drive. In the Start menu and the bar's menu too. |
| `hall --photo [FILE]` | Shows a picture and the others of its folder. In the Start menu and under "Open with" too. |
| `hall --desktop` | Shows Hall's desktop in a window, to look at it while Explorer draws the real one. |
| `hall --shell now` | Takes the place of Explorer until you sign out. With `ask` instead of `now` it asks first, as Hall Shell in the Start menu does. |
| `hall --settings` | Tray icons, bar items and height. In the Start menu and the bar's menu too. |
| `hall --tune` | Switches off what slows Windows down. In the Start menu too. |
| `hall --quit` | Closes the bar and the search window. |

## Bar and settings

Right-click an empty part of the bar for Show desktop, the settings and Quit. Show desktop puts all windows away, and brings them back the next time. The settings window chooses the tray icons and the items (network, volume, battery, clock, power button) on the bar, its height (24 to 56 px), starting at sign-in, opening folders and the Windows key; the bar follows at once. `%APPDATA%\Hall\bar.txt` keeps the choices, `tray.txt` the programs that have shown a tray icon.

A click on a symbol opens its panel:

- **Sound**: the volume, the speaker to play through, and a slider for every program that plays. The symbol beside a slider mutes it.
- **Network**: cables with their address, Wi-Fi on and off, and the networks in reach. Hall asks for a password where one is needed; company networks that need more open in Windows' settings.
- **Battery**: what is left, and for how long.
- **Clock**: the month, and the notifications Windows has kept. A click opens one, its cross removes it.

## Start

The Windows key opens it, and so does the logo on the bar. Pinned apps are at the left, every app by letter at the right, your name and the power button at the foot. Typing searches at once, as in the search window; "shut down", "restart", "lock" and "sign out" are found too.

- Right-click an app to pin or unpin it, run it as administrator, show its file or uninstall it. Drag a pin to move it. `%APPDATA%\Hall\start.txt` keeps the pins.
- The arrow keys and Tab move, Enter opens, Esc closes.
- Win+E, Win+L and the other shortcuts stay as they are. While a program that runs as administrator is in front, Windows hides the key from Hall and opens its own Start.
- Switch off **Windows key opens Hall's Start** in the settings to give the key back. If Hall ends, Windows has it back at once.

## Search

Alt+Space opens one window for apps, files, folders and sums such as `(2+3)*4`. Another program that holds Alt+Space keeps it until it ends; the bar's right-click menu opens the window too.

| Key | What it does |
| --- | --- |
| Enter | Opens the result, or copies a sum's result |
| Ctrl+Enter | Shows the file in its folder |
| Ctrl+Shift+Enter | Opens it as administrator; Windows asks first |
| Right click | The same as a menu; for an app also pin and uninstall |

It lists the names on all fixed drives at start, without administrator rights, and follows changes. Names only, not contents. What you opened before stands higher; `%APPDATA%\Hall\search.txt` keeps the last 200.

## Files

"Open folders with Hall" in the bar's menu makes Win+E and every opened folder come here, for the current user; clicking it again gives them back to Explorer.

The list is Windows' own, so its menus, dragging, copying, renaming and undo are the usual ones. Around it: tabs, a path to click or type, a search field, drives, Linux (WSL), the network and pinned folders (right-click a folder in the left pane). `%APPDATA%\Hall\files.txt` keeps the pins and the window's place. Right-click This PC in the left pane for **Manage**, Windows' Computer Management.

The search field narrows the list to the names that contain every word, and shows up to 200 matches from the subfolders below it. Right-click a match to show it in its folder. The subfolders come from the list that [Search](#search) keeps, so they need it running and a folder on a fixed drive; folders behind a link are left out.

| Key | What it does |
| --- | --- |
| Ctrl+T, Ctrl+W, Ctrl+Tab | New tab, close tab, next tab |
| Ctrl+Enter or middle click | Opens the folder in a new tab |
| Ctrl+L, Ctrl+F | Type a path, search by name |
| Alt+Left, Alt+Right, Alt+Up | Back, forward, folder above |

## Task Manager

Processes by app, performance, startup apps, services and details, read once a second. What Windows keeps for administrators, such as ending a service's process, it offers to do after a restart as administrator. Right-click a process for its priority, efficiency mode, suspend, its file and its command line. `%APPDATA%\Hall\tasks.txt` keeps the page, the sorting and the window's place.

| Key | What it does |
| --- | --- |
| Tab, Shift+Tab | Next page, page before |
| Ctrl+F | Filter by name |
| Left, Right | Close or open an app's processes |
| Delete | End the task, or switch the startup app or service |

## Tuning

`hall --tune` has a switch for each thing Windows does; services, Windows' rules, the desktop background, the page file, the Recycle Bin, the power plan and the firewall come back the way they were before. A shield marks what needs an administrator: Windows asks at the click, and the new window does that click.

| Group | Switches |
| --- | --- |
| **Safe to switch off** | Diagnostic data, Health and optimized experiences, Compatibility Assistant, link tracking, offline maps, Delivery Optimization, Data usage, widgets, Edge in the background, transparency, animations. **Switch all off** does all of them at once; when all are off, the button switches them all on. |
| **Power** | The plan High performance. |
| **Disk space** | The page file (swap), hibernation with its Fast Startup, a Recycle Bin of more than 100 MB for each drive, and new restore points. The page file goes or comes at the next restart. |
| **Caution** | Copilot and other AI, the Windows Search window, the desktop background, separate service processes, Windows Search index, SysMain, compatibility inventory, printing, the Edge updater, connected devices, diagnostics, IP Helper, file sharing, game recording. Each row says what stops working. |
| **Danger** | Tamper Protection, Defender's real-time protection, the firewall, automatic updates, memory integrity. Hall asks before it switches one off. |

Defender stays on while Windows' Tamper Protection is on, and no program can switch that off. Its row shows the steps and opens the right page of Windows Security:

1. Scroll down to **Tamper Protection** and switch it off. It needs no restart.
2. Switch **Defender real-time protection** off in Hall.

Four switches set Windows' own rules (policies), which count for everyone on the PC. Edge and Windows' settings then say that an organization manages them.

- **Copilot and other AI**: Copilot, Recall, Click to Do, the assistant in Windows' settings, AI models for apps, AI in Paint and Notepad, the sidebar and the local AI model of Edge, and the services `WSAIFabricSvc` and `AarSvc`. Where there is Recall, its snapshots are deleted for good, so Hall asks first. Edge keeps its sidebar in a profile with a Microsoft account.
- **Windows Search window**: ends `SearchHost` and its WebView2 processes. Win+S and typing in Windows' Start menu stop working; Hall's search does not need them.
- **Edge in the background**: no startup boost, no background apps. Edge takes its `MicrosoftEdgeAutoLaunch` entry out of the sign-in programs itself at the next sign-in.
- **Widgets**: the board, its taskbar button and the lock screen.

An open Edge or Copilot window stays open. **Desktop background** off gives a black desktop; the picture, slide show or Spotlight comes back with it.

**Separate service processes** off puts Windows' services together in fewer `svchost` processes after a restart. In a VM with 4 GB that was 37 processes in place of 65, and 46 MB less. When one service then crashes, the others in its process stop too. A PC with less than 3.5 GB always groups them and has no such row.

**Delivery Optimization** is "Allow downloads from other devices" in Windows' settings, and shows what is chosen there.

Memory integrity changes after a restart. `%APPDATA%\Hall\tune.txt` keeps the window's place, and `HKLM\SOFTWARE\Hall\Tuning` how the services, the rules, the page file and the firewall were.

## Disk usage

A map of one folder at a time: the larger a tile, the more room it takes. It reads a drive in seconds without administrator rights, counts what the files take on the disk, and counts a file with several names (hard links) once. Folders that are closed to you are counted below the map, with a button that reads them as administrator. `%APPDATA%\Hall\disk.txt` keeps the window's place.

| Key | What it does |
| --- | --- |
| Click | Opens a folder, shows a file in its folder |
| Middle click | Shows a file or folder in the folder it is in |
| Right click, Backspace | Goes back up |
| Tab, Shift+Tab | Next drive, drive before |
| F5 | Reads the drive again |
| Esc | Closes the window |

## Photos

Every picture Windows has a codec for, upright as the camera held it, and moving GIFs. To open pictures with it always: right-click one, "Open with", "Choose another app", Hall Photos, "Always". Turning a picture changes the view only, not the file, and printing prints the file. `%APPDATA%\Hall\photo.txt` keeps the window's place.

| Key | What it does |
| --- | --- |
| Left, Right, Home, End | Picture before, next, first, last |
| Wheel, +, - | Closer, farther |
| Double click | Actual size, and back to fitted |
| 1, 0 | Actual size, fitted |
| R, Shift+R | Turns right, left |
| F11, F5 | Full screen, slide show |
| Ctrl+C, Ctrl+P, Delete | Copy, print, to the Recycle Bin |

## Desktop

Hall can draw the desktop as well: the picture you chose in Windows for each screen, and Windows' own list of icons with its menus. While Explorer runs, `hall --desktop` shows it in a window.

- The icons start where Explorer has them. Hall keeps their places for each set of screens in `%APPDATA%\Hall`.
- Right-click the desktop for the icon size, the order and "Show desktop icons".
- The picture is drawn once at the size of the screen and kept in a temporary file, not in memory.

## Without Explorer

Hall can take the place of Explorer, which draws the taskbar, the desktop and the Start menu in Windows. Two switches in the settings do it:

- **Run without Explorer now** ends Explorer, and with it its folder windows and the windows of Store apps such as Windows' settings. Your other programs stay open. Switched off, Explorer comes back with Hall's bar over it.
- **Replace Explorer from the next sign-in** makes Hall your account's shell. Hall then starts your sign-in programs too, those you switched off in Task Manager left out. Other accounts on the PC keep Explorer. Hall has its own search, so this also switches off the **Windows Search window** and the **Windows Search index** in Hall Tuning, for everyone on the PC. Windows asks for an administrator; after a No they stay on. Switched off, or when Hall is uninstalled, what Hall had switched off comes back.

If a part of Hall fails, Hall starts it again. After the third time in a row Explorer comes back by itself, also for the next sign-in. Quitting Hall brings Explorer back until the next sign-in.

Explorer's shortcuts belong to Hall then:

| Keys | What they do |
| --- | --- |
| Alt+Tab, with Shift | The list of open windows, the last used first. Let Alt go to switch; arrows or a click choose too, Esc cancels |
| Win, Ctrl+Esc | Start |
| Win+S, Win+Q | Search |
| Win+E, Win+R, Win+I | Files, Run, Windows' settings |
| Win+A, Win+N, Win+X | Network, calendar with notifications, the bar's menu |
| Win+1 to 0, with Shift | The buttons on the bar; a new window of that program |
| Win+arrows | Halves and quarters of the screen, full screen, minimize |
| Win+Shift+left or right | To the next screen |
| Win+D, Win+M, Win+Shift+M | Put all windows away, and bring them back |
| Win+P, Win+plus, Win+space | Projector, Magnifier, next keyboard language |
| Win+Shift+S, Print Screen | A picture of a part of the screen, for the clipboard and `Pictures\Screenshots` |
| Win+Print Screen | The same with the whole screen |
| Win+V | The last 25 texts you copied; click one to paste it |
| Win+period | Emoji, in one color |

New notifications show at the lower right for six seconds. The keys for volume, play, next, previous and the calculator work too.

The tray has an icon for Bluetooth (its devices, sending and receiving a file), and one for removing a USB drive safely while one is plugged in. The settings choose whether they are on the bar or behind the arrow.

Hall keeps copied texts only if Windows' clipboard history is on. They stay in memory and are gone when you sign out. Texts that a password manager marks as secret are left out. Another screenshot program that uses Print Screen keeps that key if it starts within a minute of Hall.

**If the screen stays empty**, for example because `hall.exe` was moved: press Ctrl+Alt+Del, choose Task Manager, run `explorer.exe`. To undo the switch without Hall, run this in PowerShell and sign in again:

```powershell
Remove-ItemProperty "HKCU:\Software\Microsoft\Windows NT\CurrentVersion\Winlogon" Shell
```

## Build

On Windows you need Git Bash, MinGW GCC 15 on the `PATH`, and WSL with `curl`, clang, lld, Python 3 and `libLLVM-21.so` (`libllvm21` in Ubuntu 26.04). The build uses the Blood installed in WSL. If that is not the version named in `tools/blood.sh`, it asks: move Hall to your newer version, or download the named one into `~/.hall`. Without a terminal it stops; answer with `wsl env BLOOD_CHOICE=download sh tools/blood.sh`, or `port`.

```sh
tools/build.sh                # build/hall.exe, from Git Bash
wsl sh tools/test.sh          # tests of core/
tools/dry.sh                  # build/dry.exe: clicks are only logged; see bar/native/test
build/index_test.exe FOLDER   # the file index, checked in an empty folder
build/host_test.exe           # filling boxes, compared with the plain formula
build/photo_test.exe          # reading and drawing pictures, on ones it makes
build/panels_test.exe         # the panels' lists and texts
build/desktop_test.exe        # drawing the desktop's picture on two screens
build/setup_test.exe          # installing, removing, the folder switch and "Open with", on registry keys of its own
build/session_test.exe        # the sign-in entry and the sign-in programs, on registry keys of its own
build/tray_test.exe           # the space for other programs' bars
build/keys_test.exe           # Alt+Tab, and placing windows for the shortcuts
build/snip_test.exe           # pictures of the screen
build/clips_test.exe          # the list of copied texts
build/media_test.exe          # the program that plays
build/devices_test.exe        # the icons for Bluetooth and for removing a device
build/tune_test.exe           # switching off and on again, on a service and registry keys of its own; run it as administrator
```

`core/` decides sizes, layout, grouping and settings. `bar/*.blood` is the event loop and drawing. `bar/native/` talks to Windows.

## License

[Apache License 2.0](LICENSE). [NOTICE](NOTICE) names what comes from WinRust, and `licenses/` has its license. A release also holds the licenses of Blood and of the MinGW-w64 runtime.
