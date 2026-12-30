"""Adds the game to the player's Steam library (a "non-Steam game"), only when they ask for it. Linux and Windows.

    python -I tools/steam_shortcut.py users                        one line for every Steam account on this PC: <id> TAB <name>, the last one used first
    python -I tools/steam_shortcut.py add [--user <id>] [--close-steam] [--exe <program>] [--steam <Steam's folder>]
        --user          without it the account that was used last
        --close-steam   closes Steam when it runs, and starts it again afterwards
        --exe           what Steam starts; without it tools/play.sh, on Windows "Play inFAMOUS.cmd"

Exit status of add: 0 = added, 3 = Steam is running and has to be closed first, 4 = this folder's game is in the library already, 1 = something else.
The last line it writes is for the player.

The library is the player's, so:
- Entries are only ever added. A shortcuts.vdf that this script cannot write back byte for byte is not touched.
- Steam keeps the file in memory and writes it when it closes: nothing is written while it runs.
- The file is copied to shortcuts.vdf.bak-<time> first, and the new one keeps its permissions: another tool that many Steam Decks have empties a
  shortcuts.vdf that is not marked as Steam marks it (rwxr-xr-x), and with it the whole list.
- Pictures are made on this PC from the player's own copy of the game, never over one that is there.
"""
import argparse
import os
import shutil
import struct
import subprocess
import sys
import time
import zlib

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
WINDOWS = os.name == "nt"
NAME = "inFAMOUS (PC port)"
QUIET = dict(stdin=subprocess.DEVNULL, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)


class Stop(Exception):
    def __init__(self, text, code=1):
        super().__init__(text)
        self.code = code


# ---------------------------------------------------------------- Steam

def steam_folder(given=""):
    places = [given]
    if not given and WINDOWS:
        import winreg
        try:
            with winreg.OpenKey(winreg.HKEY_CURRENT_USER, r"Software\Valve\Steam") as k:
                places = [winreg.QueryValueEx(k, "SteamPath")[0]]
        except OSError:
            pass
    elif not given:
        places = [os.path.expanduser(p) for p in ("~/.local/share/Steam", "~/.steam/steam")]
    return next((os.path.realpath(p) for p in places if p and os.path.isdir(os.path.join(p, "userdata"))), "")


def running():
    if WINDOWS:
        p = subprocess.run(["tasklist", "/FI", "IMAGENAME eq steam.exe", "/FO", "CSV", "/NH"], capture_output=True, stdin=subprocess.DEVNULL)
        return b"steam.exe" in p.stdout.lower()
    for pid in filter(str.isdigit, os.listdir("/proc")):
        try:
            with open(f"/proc/{pid}/comm", encoding="utf-8", errors="replace") as f:
                if f.read().strip() == "steam":
                    return True
        except OSError:
            pass
    return False


def steam(root, *args):
    subprocess.Popen([os.path.join(root, "steam.exe") if WINDOWS else "steam", *args], start_new_session=True, **QUIET)


def close_steam(root):
    steam(root, "-shutdown")
    for _ in range(90):
        time.sleep(1)
        if not running():
            return
    raise Stop("Steam did not close. Close it yourself, then try again.", 3)


def users(root):
    """[(id, name)], the account that was used last first. The names and times are in loginusers.vdf, under the long form of the id"""
    known, one = {}, {}
    try:
        with open(os.path.join(root, "config", "loginusers.vdf"), encoding="utf-8", errors="replace") as f:
            for line in f:
                words = [w for w in line.strip().split('"') if w.strip()]
                if len(words) == 1 and words[0].isdigit():
                    one = known.setdefault(str(int(words[0]) - 76561197960265728), {})
                elif len(words) == 2:
                    one[words[0].lower()] = words[1]
    except OSError:
        pass
    ids = [d for d in os.listdir(os.path.join(root, "userdata")) if d.isdigit() and d != "0"]

    def last(i):
        u = known.get(i, {})
        return u.get("mostrecent") == "1", int(u.get("timestamp", "0")) if u.get("timestamp", "0").isdigit() else 0
    return [(i, known.get(i, {}).get("accountname", "")) for i in sorted(ids, key=last, reverse=True)]


# ---------------------------------------------------------------- shortcuts.vdf: maps (0), texts (1), numbers of 4 bytes (2, 3) and 8 (7), 8 = a map's end

def text(b, i):
    j = b.index(b"\0", i)
    return b[i:j], j + 1


def read_map(b, i):
    items = []
    while (kind := b[i]) != 8:
        key, i = text(b, i + 1)
        if kind == 0:
            value, i = read_map(b, i)
        elif kind == 1:
            value, i = text(b, i)
        elif kind in (2, 3, 7):
            n = 8 if kind == 7 else 4
            value, i = b[i:i + n], i + n
        else:
            raise ValueError(f"an entry of the kind {kind}")
        items.append((kind, key, value))
    return items, i + 1


def write_map(items):
    return b"".join(bytes([k]) + key + b"\0" + (write_map(v) if k == 0 else v + b"\0" if k == 1 else v) for k, key, v in items) + b"\x08"


def read_shortcuts(path):
    """(the file's bytes, all of it, its list of shortcuts)"""
    b = b""
    if os.path.isfile(path):
        with open(path, "rb") as f:
            b = f.read()
    old = b or b"\0shortcuts\0\x08\x08"
    try:
        top, end = read_map(old, 0)
        if end != len(old) or write_map(top) != old:
            raise ValueError("it does not read back the same")
        return b, top, next(v for k, key, v in top if k == 0 and key.lower() == b"shortcuts")
    except (ValueError, IndexError, StopIteration) as e:
        raise Stop(f"Steam's list of shortcuts has something in it that this script does not know, so it was left alone: {path} ({e})")


def field(entry, name):
    return next((v.decode("utf-8", "replace") for k, key, v in entry if k == 1 and key.lower() == name), "")


def same(a, b):
    return os.path.normcase(os.path.realpath(a)) == os.path.normcase(os.path.realpath(b))


# ---------------------------------------------------------------- pictures

def pictures(game, grid, number):
    """The library's pictures from the game's two: ICON0.PNG, its name (320x176), and PIC1.PNG, the picture behind it (1920x1080). Steam shows PIC1 and
    the name on the game's page as they are; the two for the shelf are cut with ffmpeg, which SteamOS has. None of them is a reason to stop."""
    name, back = os.path.join(game, "ICON0.PNG"), os.path.join(game, "PIC1.PNG")
    if not os.path.isfile(name) or not os.path.isfile(back):
        return
    to = lambda end: os.path.join(grid, f"{number}{end}.png")
    os.makedirs(grid, exist_ok=True)
    for source, end in ((back, "_hero"), (name, "_logo")):
        if not os.path.exists(to(end)):
            shutil.copyfile(source, to(end))
    ffmpeg = shutil.which("ffmpeg")
    for end, cut in (("p", "[0]crop=720:1080:1088:0,scale=600:900[b];[1]scale=520:-2[n];[b][n]overlay=(W-w)/2:H-h-24"),
                     ("", "[0]crop=1920:897:0:120,scale=920:430[b];[1]scale=440:-2[n];[b][n]overlay=40:(H-h)/2")):
        if ffmpeg and not os.path.exists(to(end)):
            subprocess.run([ffmpeg, "-n", "-i", back, "-i", name, "-filter_complex", cut, "-frames:v", "1", to(end)], **QUIET)


# ---------------------------------------------------------------- the two commands

def add(root, user="", exe="", close=False):
    """-> the name it has in the library"""
    exe = os.path.abspath(exe or os.path.join(ROOT, *(["Play inFAMOUS.cmd"] if WINDOWS else ["tools", "play.sh"])))
    if not os.path.isfile(exe):
        raise Stop(f"This file of the port is missing: {exe}")
    user = user or next((i for i, _ in users(root)), "")
    if not user or not os.path.isdir(os.path.join(root, "userdata", user)):
        raise Stop("Nobody has signed in to Steam on this PC yet. Start Steam, sign in, then try again.")
    config = os.path.join(root, "userdata", user, "config")
    path = os.path.realpath(os.path.join(config, "shortcuts.vdf"))

    def look():
        old, top, games = read_shortcuts(path)
        there = next((field(v, b"appname") for k, _, v in games if k == 0 and (e := field(v, b"exe").strip().strip('"')) and same(e, exe)), None)
        if there is not None:
            raise Stop(f"It is in your Steam library already, as \"{there}\".", 4)
        return old, top, games
    look()
    closed = running()
    if closed:
        if not close:
            raise Stop("Steam is running. It can only be added while Steam is closed.", 3)
        close_steam(root)
    try:
        old, top, games = look()                # (Steam has just written it)
        names, name, n = {field(v, b"appname").lower() for k, _, v in games if k == 0}, NAME, 2
        while name.lower() in names:
            name, n = f"{NAME} {n}", n + 1
        quoted = f'"{exe}"'
        number = zlib.crc32((quoted + name).encode()) | 0x80000000          # as Steam makes it; the pictures' names begin with it
        game = os.path.join(ROOT, "game", "disc", "PS3_GAME")
        try:
            pictures(game, os.path.join(config, "grid"), number)
        except OSError as e:
            print(f"no pictures: {e}")
        icon = os.path.join(game, "ICON0.PNG")
        entry = [(2, b"appid", struct.pack("<I", number)), (1, b"AppName", name.encode()), (1, b"Exe", quoted.encode()), (1, b"StartDir", f'"{os.path.join(ROOT, "")}"'.encode()),
                 (1, b"icon", icon.encode() if os.path.isfile(icon) else b""), (1, b"ShortcutPath", b""), (1, b"LaunchOptions", b""), (2, b"IsHidden", bytes(4)),
                 (2, b"AllowDesktopConfig", b"\1\0\0\0"), (2, b"AllowOverlay", b"\1\0\0\0"), (2, b"OpenVR", bytes(4)), (2, b"Devkit", bytes(4)),
                 (1, b"DevkitGameID", b""), (2, b"DevkitOverrideAppID", bytes(4)), (2, b"LastPlayTime", bytes(4)), (1, b"FlatpakAppID", b""), (0, b"tags", [])]
        games.append((0, b"%d" % (max([int(key) for _, key, _ in games if key.isdigit()], default=-1) + 1), entry))
        new = write_map(top)
        if not new.startswith(old[:-2]):
            raise Stop("The new list would not hold the old one unchanged, so nothing was written.")
        os.makedirs(config, exist_ok=True)
        if old:
            shutil.copy2(path, path + time.strftime(".bak-%Y%m%d-%H%M%S"))
        with open(path + ".new", "wb") as f:
            f.write(new)
        os.chmod(path + ".new", os.stat(path).st_mode & 0o7777 if old else 0o755)
        os.replace(path + ".new", path)
        if not WINDOWS:
            os.chmod(exe, os.stat(exe).st_mode | 0o111)                     # (some programs unpack a zip without its marks)
        return name
    finally:
        if closed:
            try:
                steam(root)
            except OSError as e:
                print(f"Steam did not start again: {e}")


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("what", choices=("users", "add"))
    for o in ("user", "exe", "steam"):
        ap.add_argument("--" + o, default="")
    ap.add_argument("--close-steam", action="store_true")
    a = ap.parse_args()
    sys.stdout.reconfigure(encoding="utf-8")
    root = steam_folder(a.steam)
    if a.what == "users":
        print("".join(f"{i}\t{name or i}\n" for i, name in (users(root) if root else [])), end="")
        return 0
    try:
        if not root:
            raise Stop("There is no Steam on this PC, or nobody has signed in to it yet.")
        print(f'Added to your Steam library as "{add(root, a.user, a.exe, a.close_steam)}".')
        return 0
    except (Stop, OSError) as e:
        print(f"It could not be added to Steam: {e}" if isinstance(e, OSError) else e)
        return getattr(e, "code", 1)


if __name__ == "__main__":
    sys.exit(main())
