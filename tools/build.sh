#!/bin/sh
# Builds build/hall.exe from Git Bash on Windows. Needs WSL (see emit.sh; WSL_DISTRO names one that is not the default) and GCC on PATH.
# Usage: tools/build.sh [c]     with "c", only the C files are compiled again
set -eu
cd "$(dirname "$0")/.."
here=$(pwd -W)
drive=$(printf %.1s "$here" | tr A-Z a-z)
if [ "${1:-}" != c ]; then
    # First alone and without a time limit, since it may ask which compiler to use.
    MSYS_NO_PATHCONV=1 wsl.exe ${WSL_DISTRO:+-d "$WSL_DISTRO"} -- sh "/mnt/$drive${here#?:}/tools/blood.sh"
    MSYS_NO_PATHCONV=1 timeout 110 wsl.exe ${WSL_DISTRO:+-d "$WSL_DISTRO"} -- sh "/mnt/$drive${here#?:}/tools/emit.sh"
fi
mkdir -p build
for f in host windows tray shell index search frame files tasks disk photo settings tune setup panels desktop session keys snip clips media devices; do
    rm -f "build/$f.o" # so that a failed step cannot pass with an old file
    gcc -std=c23 -O2 -Wall -Wextra -Wno-missing-field-initializers -c "bar/native/$f.c" -o "build/$f.o" &
done
wait
windres -I res res/hall.rc -O coff build/res.o
# Link under a new name first: the old program may still be running.
gcc -static -mwindows -s -o build/new.exe build/obj/*.obj build/host.o build/windows.o build/tray.o build/shell.o build/index.o build/search.o build/frame.o build/files.o build/tasks.o build/disk.o build/photo.o build/settings.o build/tune.o build/setup.o build/panels.o build/desktop.o build/session.o build/keys.o build/snip.o build/clips.o build/media.o build/devices.o build/res.o tools/compat.ld \
    -Wl,--gc-sections -Wl,--stack,8388608 -lsynchronization -lbcrypt -lws2_32 -lgdi32 -luser32 -lshell32 -lole32 -loleaut32 \
    -ldwmapi -lshcore -lversion -liphlpapi -lpropsys -lshlwapi -luxtheme -luuid -lpdh -ldxgi -lntdll -lwindowscodecs -lpowrprof -lsecur32 -lruntimeobject -lcomctl32 -lcfgmgr32 -lwtsapi32 2>&1 | grep -v drectve || true
[ -f build/new.exe ] || exit 1
mv -f build/new.exe build/hall.exe || { echo "Hall is running: the new version stays in build/new.exe"; exit 0; }
ls -l build/hall.exe
