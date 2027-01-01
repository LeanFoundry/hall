#!/bin/sh
# Builds build/dry.exe, build/tray_client.exe, build/setup_test.exe and build/index_test.exe (see bar/native/test) from the objects of tools/build.sh.
set -eu
cd "$(dirname "$0")/.."
n=bar/native
flags="-std=c23 -O2 -Wall -Wextra -Wno-missing-field-initializers"
rm -f build/dry.o build/dry_*.o build/*_test.exe # so that a failed step cannot pass with an old file
gcc $flags -DTrackMouseEvent=dry_track -c $n/host.c -o build/dry_host.o &
gcc $flags -DSendNotifyMessageW=dry_broadcast '-DHOST_CLASS=L"WinBloodTestTray"' -c $n/tray.c -o build/dry_tray.o &
gcc $flags -DSetForegroundWindow=dry_front -DSetFocus=dry_focus -DRegisterHotKey=dry_hotkey '-DSEARCH_CLASS=L"WinBloodTestSearch"' -c $n/search.c -o build/dry_search.o &
gcc $flags -DSetForegroundWindow=dry_front -DGetForegroundWindow=dry_foreground -DSetFocus=dry_focus -DShowWindow=dry_show -c $n/frame.c -o build/dry_frame.o &
gcc $flags -DSetForegroundWindow=dry_front -DGetForegroundWindow=dry_foreground -DSetFocus=dry_focus -DShowWindow=dry_show '-DFILES_CLASS=L"WinBloodTestFiles"' -c $n/files.c -o build/dry_files.o &
gcc $flags -c $n/test/dry.c -o build/dry.o &
wait
wrap=
for s in wb_act wb_launch wb_win_key wb_set_volume wb_toggle_mute wb_autostart wb_folders wb_menu wb_search wb_search_quit wb_open wb_copy wb_files_window explorer_taskbar hide_explorer_taskbar reserve_strips restore_taskbar; do wrap="$wrap -Wl,--wrap=$s"; done
libs="-lsynchronization -lbcrypt -lws2_32 -lgdi32 -luser32 -lshell32 -lole32 -loleaut32 -ldwmapi -lshcore -lversion -liphlpapi -lpropsys -lshlwapi -luxtheme -luuid"
gcc -static -mwindows -o build/dry.exe build/obj/*.obj build/dry_host.o build/windows.o build/dry_tray.o build/shell.o build/index.o build/dry_search.o build/dry_frame.o build/dry_files.o build/setup.o build/dry.o build/res.o tools/compat.ld \
    $wrap -Wl,--gc-sections -Wl,--stack,8388608 $libs 2>&1 | grep -v drectve || true
gcc $flags -static -o build/tray_client.exe $n/test/tray_client.c -luser32 &
gcc $flags -static -o build/setup_test.exe $n/test/setup_test.c -lole32 -lshell32 -lshlwapi -luuid &
gcc $flags -static -municode -o build/index_test.exe $n/test/index_test.c $n/index.c &
wait
