#!/usr/bin/env bash
# inFAMOUS on Linux in a terminal, one script for everything. (With windows: double-click "Install inFAMOUS", or bash tools/install_gui.sh)
#   ./setup.sh                 the first time, and after an update: builds the game (it asks for your copy of it), then plays; else just plays
#   ./setup.sh --setup [...]   builds, or repairs, and does not play. All options: tools/setup.sh --help
#   ./setup.sh --play [...]    plays. All options: tools/play.sh --help
#   ./setup.sh --update        gets the newest version from GitHub and builds the game with it
#   ./setup.sh --report        puts the logs into one zip, without names and folders of this PC, for a report on GitHub. It sends nothing
# (./setup.sh --prepare is RecompLauncher's: tools/recomplauncher.py)
root="$(cd "$(dirname "$(readlink -f "$0")")" && pwd)"
case "${1:-}" in
    --play) shift; exec bash "$root/tools/play.sh" "$@" ;;
    --setup) shift; exec bash "$root/tools/setup.sh" "$@" ;;
    --update) PORT_NO_WINDOWS=1 exec bash "$root/tools/install_gui.sh" --update ;;
    --prepare) exec bash "$root/tools/setup.sh" "$@" ;;
    --report) shift; py="$root/tools-cache/python/bin/python3"; "$py" -I -c "" 2>/dev/null || py=python3; exec "$py" -I "$root/tools/report_linux.py" "$@" ;;
    --check) exec bash "$root/tools/setup.sh" "$@" ;;
    -h | --help) sed -n '2,7s/^# \{0,1\}//p' "$0"; exit 0 ;;
esac
py="$root/tools-cache/python/bin/python3"
if [ $# -gt 0 ] || ! "$py" -I "$root/tools/setup_linux.py" --is-built 2>/dev/null; then bash "$root/tools/setup.sh" "$@" || exit; fi
exec bash "$root/tools/play.sh"
