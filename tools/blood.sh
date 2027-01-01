# For emit.sh and test.sh, inside Linux: sets BLOOD to the compiler, and fetches it the first time.
VERSION=0.0.29
SUM=9b79537d6096747979ea1d63d92a14aacd4a041ab8e1b4c6e8e74329ab421083
if [ -z "${BLOOD:-}" ]; then
    home=$HOME/.winblood/blood-$VERSION
    BLOOD=$home/blood
    if [ ! -x "$BLOOD" ]; then
        name=blood-$VERSION-linux-x86_64.tar.gz
        mkdir -p "$home"
        curl -fsSL -o "$home/$name" "https://github.com/anomalyco/blood/releases/download/v$VERSION/$name"
        echo "$SUM  $home/$name" | sha256sum -c -
        tar -xzf "$home/$name" -C "$home"
        rm "$home/$name"
    fi
fi
