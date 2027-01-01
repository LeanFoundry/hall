#!/bin/sh
# Runs in Linux: which compiler tools/blood.sh takes, with a made-up compiler and a made-up curl. Downloads nothing.
set -eu
tools=$(cd "$(dirname "$0")" && pwd)
t=$(mktemp -d)
trap 'rm -rf "$t"' EXIT
mkdir -p "$t/bin" "$t/hall/tools"
cat > "$t/bin/curl" <<'E'
#!/bin/sh
echo "$*" >> "$CALLS"
case "$*" in *SHA256SUMS.txt) printf '%064d  blood-9.0.0-linux-x86_64.tar.gz\n' 7 ;; *) exit 22 ;; esac
E
chmod +x "$t/bin/curl"
version=$(sed -n 's/^VERSION=//p' "$tools/blood.sh")
failed=0
# try NAME INSTALLED CHOICE EXIT CALLS VERSION: the version installed, the answer; then the exit code, the calls of curl, the version named afterwards
try() {
    rm -rf "$t/home" "$t/calls"
    mkdir -p "$t/home/.local/bin"
    : > "$t/calls"
    cp "$tools/blood.sh" "$t/hall/tools/"
    if [ -n "$2" ]; then
        printf '#!/bin/sh\necho "blood %s (#0)"\n' "$2" > "$t/home/.local/bin/blood"
        chmod +x "$t/home/.local/bin/blood"
    fi
    code=0
    env -u BLOOD HOME="$t/home" PATH="$t/bin:/usr/bin:/bin" CALLS="$t/calls" BLOOD_CHOICE="$3" sh "$t/hall/tools/blood.sh" > "$t/out" 2>&1 < /dev/null || code=$?
    got="$code $(wc -l < "$t/calls") $(sed -n 's/^VERSION=//p' "$t/hall/tools/blood.sh")"
    if [ "$got" != "$4 $5 $6" ]; then failed=1; echo "FAILED $1: $got"; cat "$t/out"; fi
}
try "the same version" "$version" "" 0 0 "$version"
try "a newer one, no answer" 9.0.0 "" 1 0 "$version"
try "an older one, no answer" 0.0.1 "" 1 0 "$version"
try "none, no answer" "" "" 1 0 "$version"
try "port to a newer one" 9.0.0 port 0 1 9.0.0
try "no port to an older one" 0.0.1 port 1 0 "$version"
try "download" 9.0.0 download 22 1 "$version"
[ $failed = 0 ] && echo "blood.sh: 7 cases passed"
exit $failed
