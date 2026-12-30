"""The player's game from a disc image (.iso), without a program that opens or unpacks one.

    python -I tools/game_image.py look <image>                       what is in it, as one line of JSON
    python -I tools/game_image.py unpack <image> <folder> [--dkey <key file>]

A decrypted image is read here: ISO 9660, with the Joliet names when it has them, and files that lie in several pieces. Of the disc,
PS3_GAME and PS3_DISC.SFB are taken; the console's update on it is not needed. PS3_GAME/PARAM.SFO comes last: it says that all is
there. What is there already stays, so an unpacking that was broken off goes on.

An encrypted image (a raw copy of the disc) is unpacked by ps3tool (tools/sony_files.py) and needs the disc's key, which the player
has: <the image's name>.dkey, .key or .ird beside it, another file given with --dkey, or inside an image made by a 3K3Y drive. The
port has no keys and looks for none elsewhere.

The image is only read, and no name in it can lead out of the folder.
"""
import argparse
import json
import os
import struct
import subprocess
import sys
import time

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
import fetch_tools as ft   # noqa: E402
from fetch_tools import Stop, say   # noqa: E402

SECTOR = 2048
SFO = "PS3_GAME/PARAM.SFO"
ARCHIVES = "PS3_GAME/USRDIR/cache/psarc"
KEYS = (".dkey", ".key", ".ird")


def gb(n):
    return f"{n / (1 << 30):.1f} GB"


def sfo_texts(b):
    """PARAM.SFO's entries, {} when it is none."""
    try:
        if b[:4] != b"\0PSF":
            return {}
        keys, data, n = struct.unpack_from("<III", b, 8)
        out = {}
        for i in range(n):
            ko, kind, size, _, at = struct.unpack_from("<HHIII", b, 20 + 16 * i)
            k = b[keys + ko:b.index(b"\0", keys + ko)].decode("ascii", "replace")
            if kind != 0x0404:
                out[k] = b[data + at:data + at + size].rstrip(b"\0").decode("utf-8", "replace")
        return out
    except (struct.error, ValueError):
        return {}


class Iso:
    """Entries are (name, is a folder, [(first sector, bytes), ...])."""

    def __init__(self, path):
        self.f = open(path, "rb")
        self.name = os.path.basename(path)
        self.joliet = False
        root = joliet = None
        for n in range(16, 64):
            d = self.read(n, SECTOR)
            if len(d) < SECTOR or d[1:6] != b"CD001" or d[0] == 255:
                break
            if d[0] == 1 and not root:
                root = d[156:190]
            elif d[0] == 2 and d[88:91] in (b"%/@", b"%/C", b"%/E"):
                joliet = d[156:190]
        if not root:
            self.f.close()
            raise Stop(f"{self.name} is not a disc image that Setup can read")
        self.joliet = bool(joliet)
        self.root = self.record(joliet or root)[2]

    def __enter__(self):
        return self

    def __exit__(self, *a):
        self.f.close()

    def read(self, sector, n, at=0):
        self.f.seek(sector * SECTOR + at)
        return self.f.read(n)

    def record(self, r):
        """(name, is a folder, [(sector, bytes)], more pieces follow)"""
        if len(r) < 34 or 33 + r[32] > len(r):
            raise Stop(f"{self.name} is damaged: a folder in it cannot be read")
        raw = r[33:33 + r[32]]
        name = "" if raw in (b"\0", b"\1") else raw.decode("utf-16-be" if self.joliet else "latin-1", "replace").split(";", 1)[0]
        folder = bool(r[25] & 2)
        if not folder and name.endswith("."):
            name = name[:-1]
        return name, folder, [(struct.unpack_from("<I", r, 2)[0], struct.unpack_from("<I", r, 10)[0])], bool(r[25] & 0x80)

    def entries(self, folder):
        sector, size = folder[0]
        data, at, out, open_file = self.read(sector, min(size, 64 << 20)), 0, [], None
        while at < len(data):
            if not data[at]:                                    # (no entry goes over the end of a sector: the rest of it is empty)
                at = (at // SECTOR + 1) * SECTOR
                continue
            name, is_dir, where, more = self.record(data[at:at + data[at]])
            at += data[at]
            if not name:                                        # (the folder itself and the one above)
                continue
            if name in (".", "..") or any(c in '/\\:*?"<>|' or c < " " for c in name) or name[-1] in ". ":
                raise Stop(f"{self.name} is damaged: a file in it has a name that cannot be used")
            if open_file and open_file[0] == name:
                open_file[2].extend(where)
            else:
                open_file = (name, is_dir, where)
                out.append(open_file)
            if not more:
                open_file = None
        return out

    def find(self, path):
        """The pieces of a file or folder, or None. Upper and lower case count the same."""
        where = self.root
        for part in path.split("/"):
            where = next((w for n, _, w in self.entries(where) if n.lower() == part.lower()), None)
            if where is None:
                return None
        return where

    def head(self, path, n):
        where = self.find(path)
        return self.read(where[0][0], min(n, where[0][1])) if where else None

    def files(self, path):
        """(path, pieces) of every file below."""
        todo, seen = [(path, self.find(path))], set()
        while todo:
            at, where = todo.pop()
            if not where or where[0][0] in seen:                # (a folder that holds itself: only in a damaged image)
                continue
            seen.add(where[0][0])
            for name, is_dir, w in self.entries(where):
                if is_dir:
                    todo.append((f"{at}/{name}", w))
                else:
                    yield f"{at}/{name}", w

    def wanted(self):
        """What the port needs of the disc, PARAM.SFO last."""
        sfb = self.find("PS3_DISC.SFB")
        out = [("PS3_DISC.SFB", sfb)] if sfb else []
        return sorted(out + list(self.files("PS3_GAME")), key=lambda f: f[0].upper() == SFO)


def size_of(pieces):
    return sum(n for _, n in pieces)


def key_beside(image):
    base = os.path.splitext(image)[0]
    return next((base + e for e in KEYS if os.path.isfile(base + e)), "")


def look(image):
    """title_id, title; encrypted; key: "" (none found), "inside" or the key file beside it; bytes: what it takes unpacked"""
    with Iso(image) as iso:
        raw = iso.head(SFO, 1 << 16)
        if raw is None:
            raise Stop(f"{iso.name} holds no PS3 game (there is no PS3_GAME/PARAM.SFO in it)")
        sfo = sfo_texts(raw)
        locked = not sfo
        for path, where in iso.files(ARCHIVES):
            locked = locked or iso.read(where[0][0], 4) != b"PSAR"
        out = dict(title_id=sfo.get("TITLE_ID", ""), title=sfo.get("TITLE", ""), encrypted=locked, key="",
                   bytes=os.path.getsize(image) if locked else sum(size_of(w) for _, w in iso.wanted()))
        if locked:
            out["key"] = key_beside(image) or ("inside" if iso.read(0, 16, 0xF70)[1:] == b"ncrypted 3K BLD" else "")
        return out


def copy_out(iso, pieces, path, tell):
    part, left = path + ".part", size_of(pieces)
    os.makedirs(os.path.dirname(path), exist_ok=True)
    with open(part, "wb") as f:
        for sector, n in pieces:
            at = 0
            while at < n:
                b = iso.read(sector, min(4 << 20, n - at), at)
                if not b:
                    raise Stop(f"{iso.name} is not whole: it ends inside {os.path.basename(path)}")
                f.write(b)
                at += len(b)
                tell(len(b))
    if os.path.getsize(part) != left:
        raise Stop(f"{os.path.basename(path)} did not come out whole")
    ft.retry_os(os.replace, part, path)


def unpack(image, to):
    with Iso(image) as iso:
        files = [(os.path.join(to, *p.split("/")), w) for p, w in iso.wanted()]
        left = [(p, w) for p, w in files if not (os.path.isfile(p) and os.path.getsize(p) == size_of(w))]
        total, done, last = sum(size_of(w) for _, w in left), 0, 0.0

        def tell(n):
            nonlocal done, last
            done += n
            if time.time() - last >= 1:
                last = time.time()
                say(f"progress: {100 * done // max(1, total)} % ({gb(done)} of {gb(total)})")
        if left:
            say(f"taking your game out of the disc image: {gb(total)}")
        for p, w in left:
            copy_out(iso, w, p, tell)


def unpack_locked(image, to, dkey):
    """ps3tool unpacks all of the disc into a folder beside to; what the port needs goes from there to its place."""
    tmp = os.path.abspath(to) + ".unpack"
    ft.fresh(tmp)
    try:
        say(f"decrypting your disc image: {gb(os.path.getsize(image))}")
        r = subprocess.run([sys.executable, "-I", os.path.join(HERE, "sony_files.py"), "iso", image, tmp] + (["--dkey", dkey] if dkey else []))
        if r.returncode:                                        # (it has said why)
            raise SystemExit(r.returncode)
        names = {n.upper(): os.path.join(tmp, n) for n in os.listdir(tmp)}
        game = names.get("PS3_GAME", "")
        found = [os.path.join(top, f) for top, _, fs in os.walk(game) for f in fs] if game else []
        for p in found:
            if "/cache/psarc/" in p.replace("\\", "/").lower():
                with open(p, "rb") as f:
                    if f.read(4) != b"PSAR":
                        raise Stop("the game in this disc image is still unreadable: the key is not the one of this disc")
        if not found:
            raise Stop("no game came out of this disc image")
        for p in sorted(found, key=lambda p: os.path.relpath(p, game).upper() == "PARAM.SFO"):
            t = os.path.join(to, "PS3_GAME", os.path.relpath(p, game))
            os.makedirs(os.path.dirname(t), exist_ok=True)
            ft.retry_os(os.replace, p, t)
        if "PS3_DISC.SFB" in names:
            ft.retry_os(os.replace, names["PS3_DISC.SFB"], os.path.join(to, "PS3_DISC.SFB"))
    finally:
        ft.remove_tree(tmp)


def main():
    ap = argparse.ArgumentParser(description=__doc__.split("\n\n")[0])
    sub = ap.add_subparsers(dest="cmd", required=True)
    s = sub.add_parser("look")
    s.add_argument("image")
    s = sub.add_parser("unpack")
    s.add_argument("image")
    s.add_argument("folder")
    s.add_argument("--dkey", default="")
    a = ap.parse_args()
    try:
        about = look(a.image)
        if a.cmd == "look":
            print(json.dumps(about), flush=True)
        elif about["encrypted"]:
            unpack_locked(a.image, a.folder, a.dkey)
        else:
            unpack(a.image, a.folder)
    except OSError as e:
        raise Stop(ft.in_words(e))


if __name__ == "__main__":
    main()
