#!/bin/sh
# Builds build/dry.exe, build/tray_client.exe, build/setup_test.exe, build/tasks_test.exe, build/disk_test.exe, build/photo_test.exe, build/panels_test.exe, build/desktop_test.exe, build/session_test.exe, build/tray_test.exe, build/keys_test.exe, build/snip_test.exe, build/clips_test.exe, build/media_test.exe, build/devices_test.exe, build/tune_test.exe, build/search_test.exe, build/index_test.exe and build/host_test.exe (see bar/native/test) from the objects of tools/build.sh.
set -eu
cd "$(dirname "$0")/.."
n=bar/native
flags="-std=c23 -O2 -Wall -Wextra -Wno-missing-field-initializers"
rm -f build/dry.o build/dry_*.o build/*_test.exe # so that a failed step cannot pass with an old file
gcc $flags -DTrackMouseEvent=dry_track -c $n/host.c -o build/dry_host.o &
gcc $flags -DSendNotifyMessageW=dry_broadcast '-DHOST_CLASS=L"HallTestTray"' -c $n/tray.c -o build/dry_tray.o &
gcc $flags -DSetForegroundWindow=dry_front -DSetFocus=dry_focus -DRegisterHotKey=dry_hotkey -DSetWindowsHookExW=dry_hook '-DSEARCH_CLASS=L"HallTestSearch"' -c $n/search.c -o build/dry_search.o &
gcc $flags -DSetForegroundWindow=dry_front -DGetForegroundWindow=dry_foreground -DSetFocus=dry_focus -DShowWindow=dry_show -c $n/frame.c -o build/dry_frame.o &
gcc $flags -DSetForegroundWindow=dry_front -DGetForegroundWindow=dry_foreground -DSetFocus=dry_focus -DShowWindow=dry_show '-DFILES_CLASS=L"HallTestFiles"' -c $n/files.c -o build/dry_files.o &
gcc $flags -DSetForegroundWindow=dry_front -DSetFocus=dry_focus '-DTASKS_CLASS=L"HallTestTasks"' -c $n/tasks.c -o build/dry_tasks.o &
gcc $flags -DSetForegroundWindow=dry_front -DSetFocus=dry_focus '-DDISK_CLASS=L"HallTestDisk"' -c $n/disk.c -o build/dry_disk.o &
gcc $flags -DSetForegroundWindow=dry_front -DSetFocus=dry_focus '-DPHOTO_CLASS=L"HallTestPhoto"' -c $n/photo.c -o build/dry_photo.o &
gcc $flags -DSetForegroundWindow=dry_front -DSetFocus=dry_focus '-DSETTINGS_CLASS=L"HallTestSettings"' -c $n/settings.c -o build/dry_settings.o &
gcc $flags -DSetForegroundWindow=dry_front -DSetFocus=dry_focus '-DTUNE_CLASS=L"HallTestTune"' -c $n/tune.c -o build/dry_tune.o &
gcc $flags -DSetForegroundWindow=dry_front -DSetFocus=dry_focus -c $n/panels.c -o build/dry_panels.o &
gcc $flags -DSetFocus=dry_focus '-DDESKTOP_CLASS=L"HallTestDesktop"' -c $n/desktop.c -o build/dry_desktop.o &
gcc $flags -DSetForegroundWindow=dry_front -DGetForegroundWindow=dry_foreground -DSetFocus=dry_focus -DRegisterHotKey=dry_hotkey -DGetAsyncKeyState=dry_alt -c $n/keys.c -o build/dry_keys.o &
gcc $flags -c $n/test/dry.c -o build/dry.o &
wait
wrap=
for s in wb_act wb_launch wb_win_key wb_window_move wb_next_language wb_media wb_panels_news wb_type wb_clips_on wb_clips wb_clip wb_clip_paste wb_clips_clear wb_foreground wb_power wb_set_volume wb_toggle_mute wb_autostart wb_folders wb_shell_entry wb_shell_now wb_shell_ask wb_shell_begin wb_shell_run wb_shell_wait wb_shell_end wb_setup_ask wb_setup start_entries wb_guard wb_menu wb_search wb_search_quit wb_open wb_copy wb_files_window wb_tasks_act wb_tasks_startup_set wb_tasks_service_set wb_tasks_ask wb_tasks_run wb_tasks_properties wb_tasks_admin wb_disk_admin wb_photo_do wb_photo_full wb_settings_changed wb_tune_service_set wb_tune_effect wb_tune_plan wb_tune_space_set wb_tune_shield_set wb_tune_rule_set wb_tune_ask wb_tune_admin wb_tune_searches wb_panels_do wb_panels_load wb_panels_row wb_panels_text wb_battery_left wb_status wb_panels_join wb_panels_open explorer_taskbar hide_explorer_taskbar reserve_strips restore_taskbar; do wrap="$wrap -Wl,--wrap=$s"; done
libs="-lsynchronization -lbcrypt -lws2_32 -lgdi32 -luser32 -lshell32 -lole32 -loleaut32 -ldwmapi -lshcore -lversion -liphlpapi -lpropsys -lshlwapi -luxtheme -luuid -lpdh -ldxgi -lntdll -lwindowscodecs -lpowrprof -lsecur32 -lruntimeobject -lcomctl32 -lcfgmgr32 -lwtsapi32"
gcc -static -mwindows -o build/dry.exe build/obj/*.obj build/dry_host.o build/windows.o build/dry_tray.o build/shell.o build/index.o build/dry_search.o build/dry_frame.o build/dry_files.o build/dry_tasks.o build/dry_disk.o build/dry_photo.o build/dry_settings.o build/dry_tune.o build/setup.o build/dry_panels.o build/dry_desktop.o build/session.o build/dry_keys.o build/snip.o build/clips.o build/media.o build/devices.o build/dry.o build/res.o tools/compat.ld \
    $wrap -Wl,--gc-sections -Wl,--stack,8388608 $libs 2>&1 | grep -v drectve || true
gcc $flags -static -o build/tray_client.exe $n/test/tray_client.c -luser32 &
gcc $flags -static -o build/setup_test.exe $n/test/setup_test.c -lole32 -lshell32 -lshlwapi -luuid &
gcc $flags -static -o build/tasks_test.exe $n/test/tasks_test.c -lpdh -ldxgi -lntdll -liphlpapi -ldwmapi -lshell32 -lole32 -ladvapi32 -luuid &
gcc $flags -static -o build/panels_test.exe $n/test/panels_test.c build/host.o build/windows.o build/tray.o build/shell.o build/index.o build/search.o build/frame.o build/files.o build/tasks.o build/disk.o build/photo.o build/settings.o build/setup.o build/tune.o build/desktop.o build/session.o build/keys.o build/snip.o build/clips.o build/media.o build/devices.o $libs &
gcc $flags -static -o build/desktop_test.exe $n/test/desktop_test.c build/host.o build/windows.o build/tray.o build/shell.o build/index.o build/search.o build/frame.o build/files.o build/tasks.o build/disk.o build/photo.o build/settings.o build/setup.o build/tune.o build/panels.o build/session.o build/keys.o build/snip.o build/clips.o build/media.o build/devices.o $libs &
gcc $flags -static -o build/session_test.exe $n/test/session_test.c build/host.o build/windows.o build/tray.o build/shell.o build/index.o build/search.o build/frame.o build/files.o build/tasks.o build/disk.o build/photo.o build/settings.o build/setup.o build/tune.o build/panels.o build/desktop.o build/keys.o build/snip.o build/clips.o build/media.o build/devices.o $libs &
gcc $flags -static -o build/tray_test.exe $n/test/tray_test.c build/host.o build/windows.o build/shell.o build/index.o build/search.o build/frame.o build/files.o build/tasks.o build/disk.o build/photo.o build/settings.o build/setup.o build/tune.o build/panels.o build/desktop.o build/session.o build/keys.o build/snip.o build/clips.o build/media.o build/devices.o $libs &
gcc $flags -static -o build/keys_test.exe $n/test/keys_test.c build/windows.o build/tray.o build/shell.o build/index.o build/search.o build/frame.o build/files.o build/tasks.o build/disk.o build/photo.o build/settings.o build/setup.o build/tune.o build/panels.o build/desktop.o build/session.o build/snip.o build/clips.o build/media.o build/devices.o $libs &
gcc $flags -static -o build/snip_test.exe $n/test/snip_test.c -lgdi32 -luser32 -lole32 -lshell32 -lwindowscodecs -luuid &
gcc $flags -static -o build/clips_test.exe $n/test/clips_test.c build/host.o build/windows.o build/tray.o build/shell.o build/index.o build/search.o build/frame.o build/files.o build/tasks.o build/disk.o build/photo.o build/settings.o build/setup.o build/tune.o build/panels.o build/desktop.o build/session.o build/keys.o build/snip.o build/media.o build/devices.o $libs &
gcc $flags -static -o build/media_test.exe $n/test/media_test.c -lole32 -lruntimeobject -luuid &
gcc $flags -static -o build/devices_test.exe $n/test/devices_test.c build/host.o build/windows.o build/tray.o build/shell.o build/index.o build/search.o build/frame.o build/files.o build/tasks.o build/disk.o build/photo.o build/settings.o build/setup.o build/tune.o build/panels.o build/desktop.o build/session.o build/keys.o build/snip.o build/clips.o build/media.o $libs &
gcc $flags -static -o build/tune_test.exe $n/test/tune_test.c build/host.o build/windows.o build/tray.o build/shell.o build/index.o build/search.o build/frame.o build/files.o build/tasks.o build/disk.o build/photo.o build/settings.o build/setup.o build/panels.o build/desktop.o build/session.o build/keys.o build/snip.o build/clips.o build/media.o build/devices.o $libs &
gcc $flags -static -o build/search_test.exe $n/test/search_test.c build/host.o build/windows.o build/tray.o build/shell.o build/index.o build/frame.o build/files.o build/tasks.o build/disk.o build/photo.o build/settings.o build/setup.o build/tune.o build/panels.o build/desktop.o build/session.o build/keys.o build/snip.o build/clips.o build/media.o build/devices.o $libs &
gcc $flags -static -o build/disk_test.exe $n/test/disk_test.c &
gcc $flags -static -municode -o build/photo_test.exe $n/test/photo_test.c -lwindowscodecs -lole32 -lshell32 -lshlwapi -lgdi32 -luuid &
gcc $flags -static -municode -o build/index_test.exe $n/test/index_test.c $n/index.c &
gcc $flags -static -ffunction-sections -Wl,--gc-sections -o build/host_test.exe $n/test/host_test.c build/windows.o build/tray.o build/shell.o build/index.o build/search.o build/frame.o build/files.o build/tasks.o build/disk.o build/photo.o build/settings.o build/setup.o build/tune.o build/panels.o build/desktop.o build/session.o build/keys.o build/snip.o build/clips.o build/media.o build/devices.o $libs &
wait
