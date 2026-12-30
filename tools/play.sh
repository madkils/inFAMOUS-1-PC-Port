#!/usr/bin/env bash
# Starts the game on Linux. What it does and its options: tools/start_linux.py. (For Steam: "Add a Non-Steam Game", this file.)
here="$(cd "$(dirname "$(readlink -f "$0")")" && pwd)"
py="$here/../tools-cache/python/bin/python3"      # Setup's own, else the system's
"$py" -I -c "" 2>/dev/null || py=python3
exec "$py" -I "$here/start_linux.py" "$@"
