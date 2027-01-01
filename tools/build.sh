#!/bin/sh
# Builds build/winblood.exe from Git Bash on Windows. Needs the Blood compiler in WSL (see emit.sh) and GCC on PATH.
# Usage: tools/build.sh [c]     with "c", only the C files are compiled again
set -eu
cd "$(dirname "$0")/.."
here=$(pwd -W)
drive=$(printf %.1s "$here" | tr A-Z a-z)
distro=${WSL_DISTRO:-docker}
if [ "${1:-}" != c ]; then
    MSYS_NO_PATHCONV=1 timeout 110 wsl.exe -d "$distro" -- sh "/mnt/$drive${here#?:}/tools/emit.sh"
fi
mkdir -p build
for f in host windows tray shell; do
    gcc -std=c23 -O2 -Wall -Wextra -Wno-missing-field-initializers -c "bar/native/$f.c" -o "build/$f.o" &
done
wait
windres -J res -O coff build/obj/blood0.res build/res.o
# Link under a new name first: the old program may still be running.
gcc -static -mwindows -s -o build/new.exe build/obj/*.obj build/host.o build/windows.o build/tray.o build/shell.o build/res.o tools/compat.ld \
    -Wl,--gc-sections -Wl,--stack,8388608 -lsynchronization -lbcrypt -lws2_32 -lgdi32 -luser32 -lshell32 -lole32 -loleaut32 \
    -ldwmapi -lshcore -lversion -liphlpapi -lpropsys -luuid 2>&1 | grep -v drectve || true
mv -f build/new.exe build/winblood.exe
ls -l build/winblood.exe
