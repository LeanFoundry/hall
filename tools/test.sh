#!/bin/sh
# Runs inside WSL: tests the pure core. Usage: test.sh [filter]
set -eu
here=$(cd "$(dirname "$0")/.." && pwd)
BLOOD=${BLOOD:-$HOME/.winblood/blood-0.0.29/blood}
work=$HOME/.winblood/work
rm -rf "$work/src"
mkdir -p "$work/src"
cp -r "$here/workspace.blood" "$here/core" "$here/bar" "$work/src/"
cd "$work/src"
BLOOD_DB=$work/db-test timeout 100 "$BLOOD" test "${1:-core}"
