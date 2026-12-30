#!/usr/bin/env python3
"""Starts the game for a player on Linux: what tools/start_game.ps1 is on Windows, without its questions about saves from RPCS3.

    python3 tools/start_linux.py [--fullscreen] [--wayland] [--prepare-shaders] [--keep-environment] [--check]

    --fullscreen        this time in fullscreen (else as F2 > Display says)
    --wayland           never start again through X11 when there is no window on Wayland
    --prepare-shaders   do not play: make the shaders for this PC's graphics card now
    --keep-environment  leave the PS3_... variables of the caller in place (they are taken out otherwise)
    --check             say what would be started, with which variables, and start nothing

The player's own files (the XDG folders, when they are set):
    ~/.config/infamous-port        settings.ini (the menu, F2), input.toml (the controls)
    ~/.local/share/infamous-port   gamedata (saves and trophies, laid out as on the console), saves-backup (the newest 20), logs
    ~/.cache/infamous-port         made for this PC's graphics card; can be deleted, it is made again
Installed by RecompLauncher all of them lie in the port's folder instead: in recompdata, the launcher's RECOMPLAUNCHER_DATA. And a start that
fails ends with one of recomplauncher.json's "exit_codes".
"""
import argparse
import hashlib
import json
import os
import re
import shutil
import subprocess
import sys
import threading
import time

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
RESTART = 0x52455354 & 0xFF         # the game's exit status when its menu asks for a new start (cellSysutil.h); Linux keeps the low byte
UPDATE = 0x55504454                 # ... and for the update. Its low byte is the same: see wants_update
OURS = re.compile(r"^(PS3_|PS3RECOMP_|PAD_|GCM_|RSX_|SPU_|SPURS_|PPU_|LLVM_PROFILE_)")
NO_WINDOW, WINDOW, ON_WAYLAND = "window disabled, continuing headless", "window swapchain ", "SDL video driver 'wayland'"


class Stop(Exception):
    """What went wrong, in words for the player. code: what it is, for RecompLauncher"""
    def __init__(self, text, code=82):
        super().__init__(text)
        self.code = code


def folders(env=os.environ, root=ROOT):
    """(settings, data, cache)"""
    own = env.get("RECOMPLAUNCHER_DATA") or os.path.join(root, "recompdata")
    return (own,) * 3 if env.get("RECOMPLAUNCHER_DATA") or os.path.isdir(own) else home_folders(env)


def home_folders(env=os.environ):
    """A relative path in an XDG variable does not count, as its rules say."""
    home = env.get("HOME") or os.path.expanduser("~")
    return tuple(os.path.join(env[k] if os.path.isabs(env.get(k) or "") else os.path.join(home, *d), "infamous-port")
                 for k, d in (("XDG_CONFIG_HOME", (".config",)), ("XDG_DATA_HOME", (".local", "share")), ("XDG_CACHE_HOME", (".cache",))))


def bad_archive(ps3_game, title):
    """"" or what is wrong with the game's large files"""
    for a in title["archives"]:
        p = os.path.join(ps3_game, "USRDIR", *a["path"].split("/"))
        if not os.path.isfile(p):           # (the names of the disc's files are capitals or not as they are here: Linux sees a difference)
            return f"A file of the game is missing: {p}"
        with open(p, "rb") as f:
            if f.read(4) != b"PSAR":
                return f"This file of the game is still encrypted or damaged: {p}\nA decrypted copy of the disc is needed."
        if os.path.getsize(p) != a["bytes"]:
            return f"This file of the game is not whole: {p}\nIt has {os.path.getsize(p)} bytes instead of {a['bytes']}."
    return ""


def check_files(root, build, title):
    """Everything the game needs, or Stop with what is missing"""
    again = "Run ./setup.sh in the port's folder."
    exe = os.path.join(build, "InfamousRecomp")
    if not os.path.isfile(exe):
        raise Stop(f"The game is not built yet: there is no {exe}\n{again}", 80)
    if not any(os.path.isfile(os.path.join(build, n)) for n in ("libInfamousGame.so", "libInfamousGame_v2.so")):
        raise Stop(f"A part of the game is missing: {os.path.join(build, 'libInfamousGame.so')}\n{again}", 80)
    elf = os.path.join(root, "eboot", "EBOOT.elf")
    if not os.path.isfile(elf):
        raise Stop(f"The game's own program is missing: {elf}\n{again}", 80)
    with open(elf, "rb") as f:
        if hashlib.sha256(f.read()).hexdigest() != title["eboot_elf_sha256"]:
            raise Stop(f"{elf} is not the one of {title['name']}, {title['edition']} ({title['title_id']}). The game was built for that copy: start Setup again.", 72)
    disc = os.path.join(root, "game", "disc")
    if os.path.islink(disc) and not os.path.isdir(disc):
        raise Stop(f"Your copy of the game is not where it was: {os.readlink(disc)}\nIs it on a drive or card that is not there now? Put it in, then start again. If it was moved: "
                   "./setup.sh --setup --game <its new folder>", 80)
    why = bad_archive(os.path.join(disc, "PS3_GAME"), title)
    if why:
        raise Stop(why, 80)
    return exe, elf


def backup_saves(saves, backups, keep=20):
    """A copy of the saves before a start that finds them changed. Returns its folder or None."""
    dirs = sorted(d.name for d in os.scandir(saves) if d.is_dir(follow_symlinks=False)) if os.path.isdir(saves) else []
    files = [(d, f.name, f.stat()) for d in dirs for f in sorted(os.scandir(os.path.join(saves, d)), key=lambda f: f.name) if f.is_file(follow_symlinks=False)]
    if not files:
        return None
    what = "\n".join(f"{d}/{n} {s.st_size} {s.st_mtime_ns}" for d, n, s in files)
    os.makedirs(backups, exist_ok=True)
    old = sorted((d for d in os.listdir(backups) if re.fullmatch(r"20\d\d[01]\d[0-3]\d-[0-2]\d[0-5]\d[0-5]\d", d)), reverse=True)
    if old:
        try:
            with open(os.path.join(backups, old[0], "files.txt"), encoding="utf-8") as f:
                if f.read() == what:
                    return None
        except OSError:
            pass
    at = max([time.time()] + [time.mktime(time.strptime(d, "%Y%m%d-%H%M%S")) + 1 for d in old[:1]])       # (always the newest name)
    while os.path.exists(to := os.path.join(backups, time.strftime("%Y%m%d-%H%M%S", time.localtime(at)))):
        at += 1
    try:
        for d, n, _ in files:
            os.makedirs(os.path.join(to, d), exist_ok=True)
            shutil.copy2(os.path.join(saves, d, n), os.path.join(to, d, n))
        with open(os.path.join(to, "files.txt"), "w", encoding="utf-8", newline="\n") as f:      # last: a copy that was cut off is made again
            f.write(what)
    except OSError:
        shutil.rmtree(to, True)
        raise
    for d in old[keep - 1:]:
        shutil.rmtree(os.path.join(backups, d), True)
    return to


def variables(root, settings, data, cache, fullscreen=False):
    """The same as start_game.ps1's $vars. Everything else is the program's built-in default."""
    v = {
        "PS3_VFS_ROOT": os.path.join(root, "game", "disc"),
        "PS3_HDD0_ROOT": os.path.join(root, "game", "dev_hdd0"),
        "PS3_GAMEDATA_ROOT": os.path.join(data, "gamedata"),
        "PS3_OVERLAY_INI": os.path.join(settings, "settings.ini"),
        "PS3_INPUT_MAP": os.path.join(settings, "input.toml"),
        "PS3RECOMP_VK_SHADER_CACHE": os.path.join(cache, "shader_cache"),
        "PS3_ARABIC_DIR": os.path.join(cache, "arabic"),
        "PS3_TITLE": "inFAMOUS",
        "PS3RECOMP_VK_WINDOW": "1",
        "PS3RECOMP_VK_GUEST_PROGRAMS": "1",
        "PS3_VERBOSE": "0",
        "PS3_LAUNCHER_RESTART": "1",
    }
    flash = os.path.join(root, "game", "dev_flash")
    if os.path.isdir(os.path.join(flash, "sys", "external")):
        v["PS3_DEV_FLASH"] = flash
    if fullscreen:
        v["PS3RECOMP_VK_FULLSCREEN"] = "1"
    return v


def handheld(env):
    """A Steam Deck, or Steam's Game Mode on another PC: one window fills the screen there. A default only, the menu's choice counts more."""
    if env.get("XDG_CURRENT_DESKTOP", "").lower() == "gamescope" or env.get("SteamGamepadUI") == "1":
        return True
    try:
        with open("/sys/devices/virtual/dmi/id/board_vendor", encoding="ascii", errors="replace") as f:
            return f.read().strip() == "Valve"
    except OSError:
        return False


def take_lock(data):
    """The open file that says "the game is running" for as long as this process lives, or None: it is running already"""
    import fcntl
    lock = open(os.path.join(data, "running.lock"), "w")
    try:
        fcntl.flock(lock, fcntl.LOCK_EX | fcntl.LOCK_NB)
        return lock
    except OSError:
        lock.close()
        return None


def is_running(data=None):
    data = data or folders()[1]
    if not os.path.isdir(data):
        return False
    lock = take_lock(data)
    if lock:
        lock.close()
    return not lock


def tell(text):
    """On the terminal, and in a window when the game was started from the desktop's menu or from Steam"""
    print(text, file=sys.stderr)
    if sys.stderr.isatty() or os.environ.get("RECOMPLAUNCHER") == "1" or not (os.environ.get("DISPLAY") or os.environ.get("WAYLAND_DISPLAY")) or os.environ.get("PORT_NO_WINDOWS"):
        return
    for cmd in (["zenity", "--error", "--no-markup", "--width=560", "--title=inFAMOUS", "--text=" + text], ["kdialog", "--title", "inFAMOUS", "--error", text]):
        if shutil.which(cmd[0]):
            subprocess.run(cmd, stderr=subprocess.DEVNULL)
            return


def without_dri3(env):
    """An X screen without DRI3: a remote desktop, a virtual screen, one without the graphics driver. Mesa's drivers cannot put a picture there the
    fast way and say so, and the game would take the processor for its graphics card. (Seen on a PC with a Radeon.)"""
    if env.get("WAYLAND_DISPLAY") or not env.get("DISPLAY"):
        return False
    import ctypes
    try:
        x = ctypes.CDLL("libX11.so.6")
        x.XOpenDisplay.restype = ctypes.c_void_p
        x.XOpenDisplay.argtypes = [ctypes.c_char_p]
        d = x.XOpenDisplay(env["DISPLAY"].encode())
        if not d:
            return False
        a, b, c = ctypes.c_int(), ctypes.c_int(), ctypes.c_int()
        there = x.XQueryExtension(ctypes.c_void_p(d), b"DRI3", ctypes.byref(a), ctypes.byref(b), ctypes.byref(c))
        x.XCloseDisplay(ctypes.c_void_p(d))
        return not there
    except (OSError, AttributeError):
        return False


def environment(base, ours, keep=False):
    env = {k: v for k, v in base.items() if keep or not OURS.match(k)}
    env.update(ours)
    # The game library's per-thread variables need more room than the C library sets aside; without this the program sees it and starts
    # itself a second time (engine/runtime/module/ps3_module_host.c)
    tun = env.get("GLIBC_TUNABLES", "")
    if "glibc.rtld.optional_static_tls=" not in tun:
        env["GLIBC_TUNABLES"] = (tun + ":" if tun else "") + "glibc.rtld.optional_static_tls=1048576"
    if "MESA_VK_WSI_DEBUG" not in env and without_dri3(env):
        env["MESA_VK_WSI_DEBUG"] = "sw"             # copies each picture through memory: slower, but the graphics card draws it
    return env


def no_window(said):
    """What the log says so far: True = no window on Wayland, False = all is well or it is another matter, None = not known yet"""
    if NO_WINDOW in said:
        return ON_WAYLAND in said
    return False if WINDOW in said else None


def watch(p, log, found):
    """The first 90 s: a game without a window has sound and nothing to close, so it is ended here and started through X11"""
    for _ in range(90):
        time.sleep(1)
        if p.poll() is not None:
            return
        with open(log, encoding="utf-8", errors="replace") as f:
            r = no_window(f.read(4 << 20))
        if r is not None:
            if r:
                found.append(1)
                p.terminate()
                try:
                    p.wait(5)
                except subprocess.TimeoutExpired:
                    p.kill()
            return


def wants_update(log):
    """The game's last words tell "update" and "again" apart (cellSysutil.c, ps3_host_exit_status)"""
    with open(log, "rb") as f:
        f.seek(max(0, os.path.getsize(log) - (64 << 10)))
        return b"[update] exit 0x55504454" in f.read()


def play(cmd, env, cwd, logs, x11_too):
    log, runs = os.path.join(logs, "game.log"), 0
    while True:
        if os.path.isfile(log):
            os.replace(log, os.path.join(logs, "game-before.log"))
        found, runs = [], runs + 1
        with open(log, "wb") as err, open(os.path.join(logs, "game-out.log"), "wb") as out:
            p = subprocess.Popen(cmd, env=env, cwd=cwd, stdin=subprocess.DEVNULL, stdout=out, stderr=err)
            w = threading.Thread(target=watch, args=(p, log, found), daemon=True) if x11_too else None
            if w:
                w.start()
            while True:
                try:
                    code = p.wait()
                    break
                except KeyboardInterrupt:       # Ctrl+C in the terminal goes to the game, too: wait for its end
                    continue
            if w:
                w.join(7)
        if found:
            print("No window on Wayland: once more through X11. SDL_VIDEODRIVER=x11 starts it that way at once.")
            env, x11_too = dict(env, SDL_VIDEODRIVER="x11"), False
        elif code == RESTART and wants_update(log):
            return UPDATE
        elif code == RESTART and runs < 50:
            print("The game asked for a new start.")
        else:
            return code


def take_back():
    """An update that was cut off has left files of two versions here: the one from before comes back, and this script begins again"""
    before = os.path.join(ROOT, "work", "update", "before")
    if os.path.isfile(os.path.join(before, "going.txt")):
        code = subprocess.run([sys.executable, "-I", os.path.join(before, "update_port.py"), "--root", ROOT, "--undo"]).returncode
        if code:
            raise Stop("An update is at work in this folder. The game can be started when it has ended." if code == 69 else
                       "An update was cut off, and the version from before it could not be put back. Is the drive full? Make room, then start again.", 69 if code == 69 else 79)
        os.execv(sys.executable, [sys.executable, "-I"] + sys.argv)


def look_for_updates(check, settings):
    """Beside the game, which does not wait for it (tools/update_check.py; F2 > Updates shows the answer)"""
    for f in ("status.txt", "check-now"):           # of the last time
        try:
            os.remove(os.path.join(ROOT, "work", "update", f))
        except OSError:
            pass
    try:
        with open(os.path.join(settings, "settings.ini"), encoding="utf-8", errors="replace") as f:
            may_ask = not re.search(r"^\s*PS3_UPDATE_CHECK\s*=\s*0\s*$", f.read(), re.M)
    except OSError:
        may_ask = True
    threading.Thread(target=check.watch, args=(ROOT, may_ask), daemon=True).start()


def start_update():
    """The menu asked for it when the game quit. This process becomes the update: nothing of these files is needed any more"""
    gui = os.path.join(ROOT, "tools", "install_gui.sh")
    cmd = ["bash", gui, "--update"] if os.path.isfile(gui) else [sys.executable, "-I", os.path.join(ROOT, "tools", "update_port.py"), "--console"]
    print("The update starts.", flush=True)
    os.execvp(cmd[0], cmd)


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    for o in ("fullscreen", "wayland", "prepare-shaders", "keep-environment", "check"):
        ap.add_argument("--" + o, action="store_true")
    a = ap.parse_args()
    if os.name == "nt" and not a.check:
        raise Stop("This one is for Linux. On Windows: Play inFAMOUS.cmd")
    if not a.prepare_shaders and not a.check:       # (the update itself calls with --prepare-shaders: it is at work)
        take_back()
    sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
    import update_check
    copy = os.path.join(ROOT, "work", "edition", "copy.json")        # what Setup wrote about the player's copy (tools/game_copy.py), or it is the American disc
    with open(copy if os.path.isfile(copy) else os.path.join(ROOT, "titles", "BCUS98119.json"), encoding="utf-8") as f:
        title = json.load(f)
    build = os.environ.get("PORT_BUILD") or os.path.join(ROOT, "work", "port", "build")
    settings, data, cache = folders()
    ours = variables(ROOT, settings, data, cache, a.fullscreen or os.environ.get("RECOMPLAUNCHER_MODE") == "bigpicture")
    if handheld(os.environ):
        ours["PS3_OVERLAY_DEFAULTS"] = "PS3RECOMP_VK_FULLSCREEN=1"
    updates_by = update_check.updates_by(ROOT)      # RecompLauncher's folder, a checkout: somebody else sees to new versions
    ours.update({"PS3_UPDATE_BY": updates_by} if updates_by else {"PS3_UPDATE_DIR": os.path.join(ROOT, "work", "update"), "PS3_LAUNCHER_UPDATE": "1"})
    env = environment(os.environ, ours, a.keep_environment)
    if a.check:
        print("\n".join(f"{k}={env[k]}" for k in sorted(ours) + ["GLIBC_TUNABLES"]))
    exe, elf = check_files(ROOT, build, title)
    if a.check:
        print(exe, elf)
        return 0
    logs, saves = os.path.join(data, "logs"), os.path.join(data, "gamedata", "dev_hdd0", "home", "00000001", "savedata")
    for d in (settings, logs, saves, ours["PS3RECOMP_VK_SHADER_CACHE"],
              os.path.join(ROOT, "game", "dev_hdd0", "game", title["title_id"], "USRDIR")):     # (the last: on a PS3 the system makes it)
        os.makedirs(d, exist_ok=True)
    lock = take_lock(data)
    if not lock:
        raise Stop("The game is running already.", 69)
    if a.prepare_shaders:
        with open(os.path.join(logs, "shaders.log"), "wb") as err:
            return subprocess.run([exe, "--prepare-shaders", elf], env=env, cwd=data, stderr=err).returncode
    try:
        backup_saves(saves, os.path.join(data, "saves-backup"))
    except OSError as e:
        print(f"No new backup of your saves this time: {e}")
    if not updates_by:
        look_for_updates(update_check, settings)
    print("Starting inFAMOUS. F2 opens the PC settings, F1 the frame counter, Alt+Enter is fullscreen.")
    code = play([exe, elf], env, data, logs, not a.wayland and "SDL_VIDEODRIVER" not in env and bool(env.get("WAYLAND_DISPLAY") and env.get("DISPLAY")))
    if code == UPDATE:
        lock.close()
        start_update()
    if code:
        raise Stop(f"The game stopped with {'signal ' + str(-code) if code < 0 else 'status ' + str(code)}. What it wrote is in {logs}\nTo report it: ./setup.sh --report in the port's folder puts the logs into one file.",
                   81 if code < 0 else 77 if code == 4 else 82)
    return 0


if __name__ == "__main__":
    try:
        sys.exit(main())
    except Stop as e:
        tell(str(e))
        sys.exit(e.code if os.environ.get("RECOMPLAUNCHER") == "1" else 1)
