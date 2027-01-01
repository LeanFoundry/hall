# For emit.sh and test.sh, inside Linux: sets BLOOD to the compiler, the installed one if it has this version.
# Otherwise it asks, and downloads nothing by itself. BLOOD_CHOICE=port or download answers without a terminal.
VERSION=0.0.30
SUM=634709a5df3dcea0b6922ad6d48c426cfe92987f1457c4a13e678ab4915cf1ab
if [ -z "${BLOOD:-}" ]; then
    set -eu
    here=${here:-$(cd "$(dirname "$0")/.." && pwd)}
    home=$HOME/.hall/blood-$VERSION
    releases=https://github.com/anomalyco/blood/releases/download
    mine= other=
    for BLOOD in "$(command -v blood || true)" "$HOME/.local/bin/blood" "$home/blood"; do
        found=$("$BLOOD" --version 2>/dev/null | cut -d' ' -f2) || true
        [ "$found" = "$VERSION" ] && break
        if [ -n "$found" ] && [ -z "$mine" ]; then mine=$BLOOD other=$found; fi
        BLOOD=
    done
    if [ -z "$BLOOD" ]; then
        newer=
        if [ -n "$other" ] && [ "$(printf '%s\n' "$VERSION" "$other" | sort -V | tail -1)" = "$other" ]; then newer=1; fi
        {
            echo "Hall is made for Blood $VERSION. Installed: ${other:-none}."
            [ -z "$newer" ] || echo "  port      move Hall to Blood $other, and build with the installed one"
            echo "  download  fetch Blood $VERSION into ~/.hall (130 MB), beside the installed one"
        } >&2
        if [ -z "${BLOOD_CHOICE:-}" ] && [ -t 0 ]; then
            printf 'Which one? Anything else stops: ' >&2
            read -r BLOOD_CHOICE || true
        fi
        case ${BLOOD_CHOICE:-}$newer in
        port1)
            sum=$(curl -fsSL "$releases/v$other/SHA256SUMS.txt" | grep " blood-$other-linux-x86_64.tar.gz\$" | cut -d' ' -f1)
            [ ${#sum} = 64 ] || { echo "No checksum for Blood $other: nothing changed." >&2; exit 1; }
            sed -i "s/^VERSION=.*/VERSION=$other/; s/^SUM=.*/SUM=$sum/" "$here/tools/blood.sh"
            BLOOD=$mine
            echo "tools/blood.sh now names Blood $other. Run every test before you commit it." >&2
            ;;
        download | download1)
            BLOOD=$home/blood
            name=blood-$VERSION-linux-x86_64.tar.gz
            mkdir -p "$home"
            curl -fsSL -o "$home/$name" "$releases/v$VERSION/$name"
            echo "$SUM  $home/$name" | sha256sum -c -
            tar -xzf "$home/$name" -C "$home"
            rm "$home/$name"
            ;;
        *)
            echo "Stopped, nothing was downloaded. To answer: BLOOD_CHOICE=... sh tools/blood.sh in Linux." >&2
            exit 1
            ;;
        esac
    fi
fi
