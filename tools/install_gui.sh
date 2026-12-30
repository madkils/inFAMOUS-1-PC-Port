#!/usr/bin/env bash
# Setup in windows, for Linux and the Steam Deck's Desktop Mode: what "Install inFAMOUS" and "Play inFAMOUS" in the port's folder start (tools/launcher).
#   bash tools/install_gui.sh            the first time: what it does, which copy of the game, a progress window, then Play / Add to Steam.
#                                        Once the game is built: Play, Update when there is a newer version, Add to Steam, Build it again
#   bash tools/install_gui.sh --play     plays at once when the game is built, else the same as above
#   bash tools/install_gui.sh --update   gets the newer version at once
# The windows are zenity's, else kdialog's; without them, or with PORT_NO_WINDOWS=1, the same questions in a terminal.
# The work is done by tools/setup.sh --prepare (tools/recomplauncher.py, its lines and exit codes: recomplauncher.json), the plain way is ./setup.sh.
# What was said in a progress window is in work/logs/window.log, Setup's own log is work/logs/setup.log.
set -u
title="inFAMOUS for PC"

# ---------------------------------------------------------------- windows

marked() { local t="${1//&/&amp;}"; t="${t//</&lt;}"; printf '%s' "${t//>/&gt;}"; }     # zenity reads its text as markup
msg() {   # msg info|error <text>
    case $ui in
        zenity) zenity "--$1" --title="$title" --width=560 --text="$(marked "$2")" ;;
        kdialog) if [ "$1" = error ]; then kdialog --title "$title" --error "$2"; else kdialog --title "$title" --msgbox "$2"; fi ;;
        *) printf '\n%s\n' "$2" ;;
    esac 2>/dev/null
}
ask() {   # ask <text> <yes> <no>: 0 = yes
    local r
    case $ui in
        zenity) zenity --question --title="$title" --width=560 --text="$(marked "$1")" --ok-label="$2" --cancel-label="$3" 2>/dev/null ;;
        kdialog) kdialog --title "$title" --yesno "$1" --yes-label "$2" --no-label "$3" 2>/dev/null ;;
        *) printf '\n%s\n' "$1"; read -r -p "$2? [y/n] " r; [[ "$r" = [yY]* ]] ;;
    esac
}
menu() {   # menu <text> <word> <label> [<word> <label> ...]: prints the word that was chosen; the first one is marked. Nothing = cancelled
    local text="$1" z=() k=() words=() n=0 r mark=TRUE; shift
    while [ $# -ge 2 ]; do
        z+=("$mark" "$1" "$2"); k+=("$1" "$2" "$([ $mark = TRUE ] && echo on || echo off)"); words+=("$1"); n=$((n + 1)); mark=FALSE
        [ $ui != tty ] || r="${r:-}  $n. $2"$'\n'
        shift 2
    done
    case $ui in
        zenity) zenity --list --radiolist --title="$title" --text="$(marked "$text")" --width=700 --height=$((260 + 40 * n)) \
                    --column="" --column=word --column="" --hide-column=2 --print-column=2 --hide-header "${z[@]}" 2>/dev/null ;;
        kdialog) kdialog --title "$title" --radiolist "$text" "${k[@]}" 2>/dev/null ;;
        *) printf '\n%s\n\n%s' "$text" "$r" >&2; read -r -p "1 to $n, or nothing to leave: " r
           [[ "$r" =~ ^[1-9]$ ]] && [ "$r" -le $n ] && echo "${words[r - 1]}" ;;
    esac
}
pick() {   # pick folder|"<name> | <patterns>" <text>: prints the folder or file that was chosen. Nothing = cancelled
    local from="$HOME" d
    for d in "$HOME/Emulation/roms/ps3" /run/media/*/Emulation/roms/ps3 /run/media/*/*/Emulation/roms/ps3; do [ ! -d "$d" ] || { from="$d"; break; }; done
    case $ui in
        zenity) if [ "$1" = folder ]; then zenity --file-selection --directory --title="$2" --filename="$from/"
                else zenity --file-selection --title="$2" --filename="$from/" --file-filter="$1" --file-filter="All files | *"; fi ;;
        kdialog) if [ "$1" = folder ]; then kdialog --title "$2" --getexistingdirectory "$from"
                 else kdialog --title "$2" --getopenfilename "$from" "${1#* | }|${1%% | *}"; fi ;;
        *) printf '\n%s\n' "$2" >&4; read -r -p "Drag it into this window, or type where it is: " d 2>&4
           d="${d%"${d##*[! ]}"}"
           case "$d" in \'*\' | \"*\") d="${d:1:${#d}-2}" ;; *) d="${d//\\ / }" ;; esac
           printf '%s' "${d/#\~\//$HOME/}" ;;
    esac 4>&2 2>/dev/null
}

# ---------------------------------------------------------------- the progress window

bar_open() {
    case $ui in
        zenity) coproc BAR { exec zenity --progress --title="$title" --width=640 --text="$1" 2>/dev/null; } 2>/dev/null
                bar="${BAR_PID:-}"; exec 5>&"${BAR[1]:-2}" ;;                   # (both are gone when it ended at once)
        kdialog) read -r -a bar <<<"$(kdialog --title "$title" --progressbar "$1" 100 2>/dev/null)"
                 "$qdbus" "${bar[@]}" showCancelButton true >/dev/null 2>&1
                 [ "$("$qdbus" "${bar[@]}" wasCancelled 2>/dev/null)" = false ] || bar=() ;;      # it cannot be asked: it works without the button
        *) printf '\n%s\n' "$1" ;;
    esac
}
bar_set() {   # bar_set <0 to 99> <text>. (100 would end zenity's)
    local t
    case $ui in
        zenity) t="$(marked "$2")"; printf '%s\n# %s\n' "$1" "${t//$'\n'/\\n}" >&5 ;;
        kdialog) "$qdbus" "${bar[@]}" Set "" value "$1"; "$qdbus" "${bar[@]}" setLabelText "$2" ;;
    esac >/dev/null 2>&1
}
bar_cancelled() {
    case $ui in
        zenity) ! kill -0 "$bar" 2>/dev/null ;;
        kdialog) [ ${#bar[@]} != 0 ] && [ "$("$qdbus" "${bar[@]}" wasCancelled 2>/dev/null)" != false ] ;;      # (a closed window does not answer)
        *) false ;;
    esac
}
bar_close() {
    case $ui in
        zenity) exec 5>&-; kill "$bar" 2>/dev/null; wait "$bar" 2>/dev/null ;;
        kdialog) "$qdbus" "${bar[@]}" close >/dev/null 2>&1 ;;
        *) echo ;;
    esac
}

run() {   # run <text> <command ...>: the command's "progress <0..1> <text>" lines in the window. Its exit code; 130 = the player stopped it
    local text="$1" percent=0 line part="" shown="" alive=1 stopped="" code wide from=$SECONDS awake=(); shift
    wide="$(tput cols 2>/dev/null)" || wide=80
    # an idle PC, and a Steam Deck on its battery, would go to sleep in the middle of it
    systemd-inhibit --what=idle:sleep true </dev/null >/dev/null 2>&1 && awake=(systemd-inhibit --what=idle:sleep --who="$title" --why="Setup is at work")
    : >"$log"                                   # (here, not by the command: else its old lines are read once more)
    set -m                                      # the command gets a process group of its own, which can be ended as a whole
    ${awake[@]+"${awake[@]}"} "$@" >>"$log" 2>&1 </dev/null &
    local pid=$!
    set +m
    trap 'stopped=yes' INT TERM HUP
    trap : PIPE
    bar_open "$text"
    exec 3<"$log"
    while [ -n "$alive" ]; do
        kill -0 "$pid" 2>/dev/null || alive=""
        while IFS= read -r line <&3; do
            line="$part$line" part=""
            [[ "$line" =~ ^progress\ ([01])(\.([0-9]+))?\ (.+)$ ]] || continue
            text="${BASH_REMATCH[4]}" percent="${BASH_REMATCH[3]}00"
            [ "${BASH_REMATCH[1]}" = 0 ] && percent=$((10#${percent:0:2})) || percent=99
        done
        part+="$line"
        if [ $ui = tty ]; then
            [ "$text" = "$shown" ] || printf '\r\033[K%3d %%  %s' "$percent" "${text:0:wide - 8}"
            shown="$text"
        else bar_set "$percent" "$text"$'\n'"$(((SECONDS - from) / 60)) min so far"; fi
        if [ -n "$alive" ] && bar_cancelled; then
            if ask "Stop? What is done so far stays, and the next start goes on from there." "Stop" "Go on"; then stopped=yes; else bar_open "$text"; fi
        fi
        if [ -n "$stopped" ]; then
            kill -TERM -- "-$pid"
            for _ in 1 2 3 4 5 6; do kill -0 "$pid" && sleep 0.5; done
            kill -KILL -- "-$pid"
            break
        fi 2>/dev/null
        [ -z "$alive" ] || sleep 0.5
    done
    exec 3<&-
    bar_close
    wait "$pid" 2>/dev/null; code=$?
    trap - INT TERM HUP PIPE
    [ -z "$stopped" ] || code=130
    return $code
}
why() {   # what the last command stopped for: its own sentence, else its last lines
    local w; w="$(sed -n 's/^progress [0-9.]* Stopped: //p' "$log" | tail -n 1)"
    [ -n "$w" ] && echo "$w" || grep -v '^progress ' "$log" | grep . | tail -n 3
}
failed() {   # failed <exit code>: nothing to say when the player stopped it
    [ "$1" = 130 ] || msg error "$(why)

What is done so far stays: the next start goes on from there.
The log is work/logs/setup.log in the port's folder. For a report on GitHub, ./setup.sh --report
puts the logs into one file, without your name and folders."
}

# ---------------------------------------------------------------- the game and its build

prepare() { run "$1" bash "$here/tools/setup.sh" --prepare --own-folders "${@:2}"; }

choose_game() {
    local what=file
    [ $ui = tty ] || what="$(menu "Your own copy of inFAMOUS for the PlayStation 3. What is it?" \
        folder "A folder: the disc's files (PS3_GAME is in it), or the game from the PlayStation Store" \
        file "A file: a disc image (.iso), or a package (.pkg) with its license (.rap) beside it")"
    case "$what" in
        folder) game="$(pick folder "The folder with your copy of inFAMOUS")" ;;
        file) game="$(pick "Disc image or package | *.iso *.ISO *.pkg *.PKG" "Your copy of inFAMOUS")" ;;
        *) return 1 ;;
    esac
    [ -n "$game" ] || return 1
    key=""
    how_to_use
}
how_to_use() {   # a folder of the disc can also stay where it is
    link=""
    [ -f "$game/PS3_GAME/PARAM.SFO" ] || return 0
    case "$(menu "Your copy of the game is in $game" \
        copy "Copy it into the port's folder: 6 GB more, and your copy is not needed afterwards" \
        link "Use it from where it is: it has to stay there, also when it is on a card or another drive")" in
        copy) ;; link) link=yes ;; *) return 1 ;;
    esac
}
choose_key() { key="$(pick "Key or license | *.dkey *.ird *.key *.rap *.DKEY *.IRD *.KEY *.RAP" "The file that belongs to your copy: .dkey or .ird, or .rap")"; [ -n "$key" ]; }

build() {   # 0 = the game is built. Asks again for what Setup cannot use
    local code
    while :; do
        prepare "Getting ready" ${game:+"--game=$game"} ${key:+"--disc-key=$key"} ${link:+--link-game}; code=$?
        case $code in
            0) return 0 ;;
            71 | 72) msg error "$(why)"; choose_game || return 1 ;;
            84) msg info "$(why)"; choose_key || return 1 ;;
            *) failed $code; return 1 ;;
        esac
    done
}
install() {
    local code
    ask "This builds inFAMOUS for this PC from your own copy of the game, in this folder:
$here

It takes 10 minutes on a fast PC, up to an hour or more on a slow one. It downloads about 2 GB and needs
about 13 GB of free space while it works, 8 GB afterwards. Nothing is installed in the system, no password
is asked for, and your copy of the game stays as it is." "Install" "Cancel" || return 1
    prepare "Looking at this PC and for your game" --check; code=$?
    game="$(sed -n 's/^found on this PC: //p' "$log" | tail -n 1)"
    if [ -n "$game" ] && ask "This copy of the game was found on this PC:
$game" "Use it" "Choose another"; then how_to_use || return 1
    elif [ -n "$game" ] || [ $code = 71 ]; then choose_game || return 1
    elif [ $code != 0 ] && [ $code != 72 ] && [ $code != 84 ]; then failed $code; return 1; fi
    build
}
update() {
    run "Getting the new version" "$py" -I "$here/tools/update_port.py"; local code=$?
    [ $code = 0 ] && exec bash "$here/tools/install_gui.sh"         # the new one
    failed $code
}

# ---------------------------------------------------------------- Steam

steam() { "$py" -I "$here/tools/steam_shortcut.py" "$@" 2>/dev/null; }
add_to_steam() {
    local users user="" said code list=() id name
    users="$(steam users)"
    if [ "$(grep -c . <<<"$users")" -gt 1 ]; then
        while IFS=$'\t' read -r id name; do list+=("$id" "$name"); done <<<"$users"
        user="$(menu "This PC has more than one Steam account. Whose library?" "${list[@]}")"
        [ -n "$user" ] || return
    fi
    said="$(steam add --user "$user")"; code=$?
    if [ $code = 3 ]; then
        ask "Steam is running. It writes its list of games when it closes, so the game can only be added while it is closed.

Close Steam for a moment? It starts again by itself, and downloads go on then." "Close Steam" "Not now" || return
        run "Closing Steam and adding the game" "$py" -I "$here/tools/steam_shortcut.py" add --user "$user" --close-steam; code=$?
        [ $code != 130 ] || return
        said="$(<"$log")"
    fi
    said="$(tail -n 1 <<<"$said")"
    case $code in 0 | 4) msg info "$said" ;; *) msg error "${said:-It could not be added to Steam.}" ;; esac
}

# ---------------------------------------------------------------- what to do

is_there() { [ -x "$here/work/port/build/InfamousRecomp" ]; }
is_current() { is_there && "$py" -I "$here/tools/setup_linux.py" --is-built >/dev/null 2>&1; }      # (a look at sizes and times, as ./setup.sh does it)
newer() {   # the newer version's name, nothing when there is none or nobody answers. (The file: engine/libs/video/vk_overlay_update_status.h)
    local ask=(); [ -f "$here/tools/update_check.py" ] || return
    grep -qs "^PS3_UPDATE_CHECK=0" "${XDG_CONFIG_HOME:-$HOME/.config}/infamous-port/settings.ini" && ask=(--no-ask)      # (F2: "Check automatically" is off)
    timeout 8 "$py" -I "$here/tools/update_check.py" "${ask[@]}" >/dev/null 2>&1
    grep -qx "state=available" "$here/work/update/status.txt" 2>/dev/null && sed -n 's/^latest=//p' "$here/work/update/status.txt" | head -n 1
}
play() { exec bash "$here/tools/play.sh" "$@"; }

home() {   # home <first line>
    local head="$1" items new
    new="$(newer)"
    while :; do
        items=(play "Play")
        is_current || { head="The files of the port in this folder are newer than the game that was built with them."; items=(rebuild "Build the game with them" play "Play the older one"); }
        [ -z "$new" ] || items+=(update "Update to $new")
        [ -z "$(steam users)" ] || items+=(steam "Add to Steam, also for the Steam Deck's Game Mode")
        [ "${items[0]}" = rebuild ] || items+=(rebuild "Build it again, when something is broken")
        case "$(menu "$head

To play later, double-click \"Play inFAMOUS\" in this folder, or look for it in the menu of your desktop:
$here
In the game, F2 opens the menu for the PC." "${items[@]}")" in
            play) play ;;
            update) update ;;
            steam) add_to_steam ;;
            rebuild) rm -f "$here/work/launcher-built-with.txt"; game="" key="" link=""         # (that file says: nothing to do)
                     build && head="The game is ready." ;;
            *) exit 0 ;;
        esac
    done
}

main() {
    here="$(cd "$(dirname "$(readlink -f "$0")")/.." && pwd)" && cd "$here" || exit 1
    log="$here/work/logs/window.log" game="" key="" link="" bar="" qdbus="" ui=tty
    py="$here/tools-cache/python/bin/python3"; "$py" -I -c "" 2>/dev/null || py=python3
    chmod +x "Install inFAMOUS" "Play inFAMOUS" setup.sh tools/play.sh 2>/dev/null        # (some programs unpack a zip without its marks)
    if [ "${1:-}" = --play ]; then
        shift
        ! is_current || play "$@"
    fi
    if [ -n "${DISPLAY:-}${WAYLAND_DISPLAY:-}" ] && [ -z "${PORT_NO_WINDOWS:-}" ]; then
        qdbus="$(command -v qdbus6 || command -v qdbus-qt6 || command -v qdbus || command -v qdbus-qt5)"
        if command -v zenity; then ui=zenity
        elif command -v kdialog && [ -n "$qdbus" ]; then ui=kdialog; fi >/dev/null
        if [ $ui = tty ] && [ ! -t 0 ]; then        # a double-click, and neither is there: a terminal window
            local hold='bash "$0" "$@"; read -r -p "Press Enter to close this window. "' t
            for t in "konsole -e" "ptyxis --" "kgx --" "gnome-terminal --" "xfce4-terminal -x" "mate-terminal -x" "tilix --" "x-terminal-emulator -e" "alacritty -e" kitty foot "xterm -e"; do
                ! command -v "${t%% *}" >/dev/null || exec $t bash -c "$hold" "$here/tools/install_gui.sh" "$@"
            done
        fi
    fi
    if ! mkdir -p work/logs 2>/dev/null || ! : >>"$log"; then
        msg error "The port cannot write into its folder: $here
Move it to a folder of your own, for example ~/Games/inFAMOUS."
        exit 1
    fi 2>/dev/null
    if [ "${1:-}" = --update ]; then update; exit 1; fi
    if is_there; then home "The game is ready to play."
    elif install; then home "The game is ready."
    else exit 1; fi
}
main "$@"; exit             # (one line, read before anything runs: an update replaces this file while it works)
