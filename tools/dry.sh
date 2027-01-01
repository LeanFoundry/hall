#!/bin/sh
# Builds build/dry.exe and build/tray_client.exe (see bar/native/test) from the objects of tools/build.sh.
set -eu
cd "$(dirname "$0")/.."
n=bar/native
flags="-std=c23 -O2 -Wall -Wextra -Wno-missing-field-initializers"
gcc $flags -DTrackMouseEvent=dry_track -c $n/host.c -o build/dry_host.o
gcc $flags -DSendNotifyMessageW=dry_broadcast '-DHOST_CLASS=L"WinBloodTestTray"' -c $n/tray.c -o build/dry_tray.o
gcc $flags -c $n/test/dry.c -o build/dry.o
wrap=
for s in wb_act wb_launch wb_win_key wb_set_volume wb_toggle_mute wb_autostart wb_menu explorer_taskbar hide_explorer_taskbar reserve_strips restore_taskbar; do wrap="$wrap -Wl,--wrap=$s"; done
libs="-lsynchronization -lbcrypt -lws2_32 -lgdi32 -luser32 -lshell32 -lole32 -loleaut32 -ldwmapi -lshcore -lversion -liphlpapi -lpropsys -luuid"
gcc -static -mwindows -o build/dry.exe build/obj/*.obj build/dry_host.o build/windows.o build/dry_tray.o build/shell.o build/dry.o build/res.o tools/compat.ld \
    $wrap -Wl,--gc-sections -Wl,--stack,8388608 $libs 2>&1 | grep -v drectve || true
gcc $flags -static -o build/tray_client.exe $n/test/tray_client.c -luser32
