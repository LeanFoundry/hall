# For emit.sh and test.sh, inside Linux: sets BLOOD to the compiler. An installed one serves if it has this version; otherwise the first time fetches it.
VERSION=0.0.30
SUM=634709a5df3dcea0b6922ad6d48c426cfe92987f1457c4a13e678ab4915cf1ab
if [ -z "${BLOOD:-}" ]; then
    home=$HOME/.hall/blood-$VERSION
    for BLOOD in "$(command -v blood || true)" "$HOME/.local/bin/blood" "$home/blood"; do
        case $("$BLOOD" --version 2>/dev/null) in "blood $VERSION "*) break ;; esac
        BLOOD=
    done
    if [ -z "$BLOOD" ]; then
        BLOOD=$home/blood
        name=blood-$VERSION-linux-x86_64.tar.gz
        mkdir -p "$home"
        curl -fsSL -o "$home/$name" "https://github.com/anomalyco/blood/releases/download/v$VERSION/$name"
        echo "$SUM  $home/$name" | sha256sum -c -
        tar -xzf "$home/$name" -C "$home"
        rm "$home/$name"
    fi
fi
