#!/bin/sh
# Runs inside WSL: turns the Blood code into Windows object files in build/obj.
set -eu
here=$(cd "$(dirname "$0")/.." && pwd)
BLOOD=${BLOOD:-$HOME/.winblood/blood-0.0.29/blood}
work=$HOME/.winblood/work
rm -rf "$work/src" "$work/ir" "$work/obj"
mkdir -p "$work/src" "$work/obj"
cp -r "$here/workspace.blood" "$here/core" "$here/bar" "$work/src/"
cd "$work/src"
BLOOD_DB=$work/db timeout 100 "$BLOOD" build bar.main --emit-ir --target x86_64-pc-windows-msvc -o "$work/ir"
python3 -I "$here/tools/irc.py" "$work/ir" "$work/obj"
rm -rf "$here/build/obj"
mkdir -p "$here/build/obj"
cp "$work/obj"/*.obj "$work/ir/blood0.res" "$here/build/obj/"
