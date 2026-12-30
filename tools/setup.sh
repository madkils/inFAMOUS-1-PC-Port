#!/usr/bin/env bash
# Builds the game on Linux from the player's own copy of it. The same on every distribution: nothing is installed, no password is asked,
# everything that is needed is downloaded into this folder (tools/fetch_linux.py). This part only gets Python; the rest is
# tools/setup_linux.py, whose options these are:
#   --game <folder or file>  the folder with PS3_GAME in it, a disc image (.iso), or the folder or .pkg of a copy from the PlayStation Store (--disc is the same)
#   --disc-key <file>        the key of an encrypted disc image (.dkey, .key or .ird) or the license of a copy from the PlayStation Store (.rap); found by itself beside the game
#   --link-game              do not copy the game: game/disc becomes a link to it, and it must stay where it is
#   --copy-game              copy it, also when it was a link before
#   --check                  only look at this PC and the game
#   --yes                    no questions: the game that is found is used
#   --no-shaders             do not make the shaders; the game's first start does it at its title screen
#   --no-menu                no entry in the desktop's menu
#   --jobs <n>               how many compilers at once
# With --prepare as the first of them it is RecompLauncher's setup step: tools/recomplauncher.py instead, and "exit_codes" of recomplauncher.json.
set -u
words=("$@")
root="$(cd "$(dirname "$(readlink -f "$0")")/.." && pwd)"
cache="$root/tools-cache"
what=setup_linux.py
[ "${1:-}" != --prepare ] || { what=recomplauncher.py; shift; }
stop() { code=$1; shift; printf '%s\n' "" "$@" >&2; [ $what = recomplauncher.py ] || code=1; exit "$code"; }

case "${1:-}" in -h | --help) sed -n '2,/^set -u/p' "$0" | sed -e '$d' -e 's/^# \{0,1\}//'; exit 0 ;; esac
[ "$(uname -s) $(uname -m)" = "Linux x86_64" ] || stop 77 "The port needs a 64-bit Linux on an Intel or AMD processor. This is $(uname -s) $(uname -m)."
[ "$(id -u)" != 0 ] || stop 77 "Start Setup as yourself, not as root: nothing is installed."
grep -qw sse4_2 /proc/cpuinfo || stop 77 "The processor of this PC is too old for the game: it needs SSE4.2 (Intel from 2009, AMD from 2011 on)."
mkdir -p "$cache/downloads" 2>/dev/null && [ -w "$cache" ] || stop 78 "Setup cannot write into $root" "Move the port to a folder of your own, for example ~/Games/inFAMOUS"

# Python by its hash, a build that runs everywhere (github.com/astral-sh/python-build-standalone, 35 MB)
label="CPython 3.14.10"
file="cpython-3.14.10+20261026-x86_64-unknown-linux-gnu-install_only_stripped.tar.gz"
sha=4d3c16c59ed0802a3d1d34d8bce504b15ceeaff39d62dadecc6a9fa803412aed
url="https://github.com/astral-sh/python-build-standalone/releases/download/20261026/${file//+/%2B}"
py="$cache/python/bin/python3"
right() { [ -f "$1" ] && [ "$(sha256sum "$1" | cut -c1-64)" = "$sha" ]; }
if [ "$(cat "$cache/python/.ready" 2>/dev/null)" != "$label" ] || ! "$py" -I -c "" 2>/dev/null; then
    tgz="$cache/downloads/$file"
    if ! right "$tgz"; then
        if [ $what = recomplauncher.py ]; then echo "progress 0 Getting Python (35 MB)"; else echo "  downloading Python (35 MB)"; fi
        if command -v curl >/dev/null 2>&1; then curl -fL -sS --proto '=https' --proto-redir '=https' --retry 3 --connect-timeout 30 -A port-setup -o "$tgz.part" "$url"
        elif command -v wget >/dev/null 2>&1; then wget -q --tries=3 --timeout=60 -U port-setup -O "$tgz.part" "$url"
        else stop 77 "Setup needs curl or wget for its first download. Every distribution has them: install one of the two."; fi
        right "$tgz.part" || { rm -f "$tgz.part"; stop 74 "Python could not be downloaded from github.com, or what arrived is not the file this port knows." "Check the internet connection and start again."; }
        mv -f "$tgz.part" "$tgz"
    fi
    rm -rf "$cache/python" "$cache/python.unpack"
    mkdir -p "$cache/python.unpack" && tar -xzf "$tgz" -C "$cache/python.unpack" && mv "$cache/python.unpack/python" "$cache/python" ||
        stop 73 "Unpacking Python failed. Is the drive full?"
    rm -rf "$cache/python.unpack"
    "$py" -I -c "import ssl, lzma, compression.zstd" 2>/dev/null ||
        stop 78 "Programs cannot be started from this folder: $root" "It may be on a drive that forbids it (mounted with noexec, or a drive of Windows). Move the port to your home folder."
    echo "$label" >"$cache/python/.ready"
    rm -f "$tgz"
fi
# An update that was cut off has left files of two versions here: the one from before comes back, and this script begins again. (69: the update is at
# work, and it is the one that calls here)
if [ -e "$root/work/update/before/going.txt" ]; then
    "$py" -I "$root/work/update/before/update_port.py" --root "$root" --undo
    case $? in
        0) exec bash "$root/tools/setup.sh" ${words[@]+"${words[@]}"} ;;
        69) ;;
        *) stop 79 "An update was cut off, and the version from before it could not be put back. Is the drive full? Make room, then start again." ;;
    esac
fi
exec "$py" -I "$root/tools/$what" "$@"
