"""The player's copy of the game: which one it is, what it needs, and its program. For tools/setup.ps1 and tools/setup_linux.py.

    python -I tools/game_copy.py look <folder, .iso or .pkg> [--rap <file>] [--hdd <folder>]...     what it is (look())
    python -I tools/game_copy.py find [--rpcs3 <folder>]... [--hdd <folder>]...                     the copies an RPCS3 has
    python -I tools/game_copy.py package <.pkg>                                                     unpacks it to game/disc
    python -I tools/game_copy.py program <PS3_GAME folder> [--rap <file>] [--beside <path>] [--hdd <folder>]...

The last line is JSON; with "why" in it the copy cannot be used: that is for the player, and "code" is one of recomplauncher.json's.

The game is known by what is in it: the title in its PARAM.SFO, its program and its archives. There is no list of title IDs. A copy is
  disc      a folder that holds PS3_GAME, from a disc of any region
  store     a folder as the PS3 installs a game from the PlayStation Store (dev_hdd0/game/<title ID>, PARAM.SFO and USRDIR in it)
  image     a disc image (tools/game_image.py)
  package   the .pkg from the PlayStation Store
All of them become game/disc/PS3_GAME. A program from the store opens only with the player's own license, a .rap file. The program itself
says so and names the file (its NPD block). The port has no licenses.

An update that the player has is used: its package, or RPCS3's dev_hdd0/game/<title ID>. It goes where a PS3 has it, into
game/dev_hdd0/game/<title ID>. For a disc in firmware.json's "updates" that update is the rule, and it comes from Sony when it is not there.
The program in titles/BCUS98119.json is used as it is: the port was written with it. That copy calls itself the American disc, but its program
is the European one, 1.00: a title ID says nothing about the program, only its hash does. The real American disc is an edition like the others.

tools/edition.py says whether the port can work with a program, and writes work/edition/title.json for the build: it does so again at every
build. What belongs to the copy is beside it in copy.json, for the start: the same keys, with the sizes of its archives and its saves' names.

--hdd: a dev_hdd0 of an RPCS3. Everything of the player's is only read.
"""
import argparse
import glob
import hashlib
import json
import os
import re
import struct
import subprocess
import sys
import unicodedata

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(HERE)
sys.path.insert(0, HERE)
import fetch_tools as ft   # noqa: E402
import game_image   # noqa: E402
import sony_files as sf   # noqa: E402
from fetch_tools import say   # noqa: E402

US = "BCUS98119"
REGIONS = {"U": "US", "E": "European", "A": "Asian", "H": "Asian", "J": "Japanese", "K": "Korean"}      # (a title ID's third letter)
ISSUES = "github.com/madkils/inFAMOUS-1-PC-Port/issues"


class No(Exception):
    """Why this copy cannot be used, for the player"""
    def __init__(self, text, code=72):
        super().__init__(text)
        self.code = code


def at(*names):
    return os.path.join(ROOT, *names)


# ---------------------------------------------------------------- what a copy says of itself

def sfo(folder):
    """The texts of the PARAM.SFO in a folder, {} when there is none"""
    try:
        with open(os.path.join(folder, "PARAM.SFO"), "rb") as f:
            return game_image.sfo_texts(f.read(1 << 20))
    except OSError:
        return {}


def version(s):
    return s.get("APP_VER") or s.get("VERSION", "")


def edition(title_id, ver=""):
    region = REGIONS.get(title_id[2:3], "")
    return " ".join(w for w in (region, "PlayStation Store copy" if title_id.startswith("NP") else "disc", ver) if w)


def name(title_id, ver=""):
    return f"inFAMOUS, {edition(title_id, ver)} ({title_id})"


def is_this_game(title):
    """Whatever the region writes behind it: the trade mark, or a second title in other letters"""
    return re.sub("[^a-z0-9]", "", unicodedata.normalize("NFKC", title).lower()) in ("infamous", "infamoustm", "infamous1")


def must_be_this_game(title, title_id):
    if not is_this_game(title):
        raise No(f"This is {title or 'something without a name'} ({title_id}). The port is only for the first inFAMOUS, the whole game.")


def archive_length(f):
    """How long an archive has to be, from its own table: the end of its last file"""
    head = f.read(32)
    _, _, _, table, entry, n, block, _ = struct.unpack(">4sI4sIIIII", head)
    t, wide = f.read(table - 32), 2
    while 256 ** wide < block:
        wide += 1
    end, sizes = table, t[n * entry:]
    for i in range(n):
        e = t[i * entry:]
        first, size, start = (int.from_bytes(e[a:b], "big") for a, b in ((16, 20), (20, 25), (25, 30)))
        blocks = (sizes[k * wide:(k + 1) * wide] for k in range(first, first + -(-size // block)))
        end = max(end, start + sum(int.from_bytes(b, "big") or block for b in blocks))
    return end


def us_title():
    with open(at("titles", US + ".json"), encoding="utf-8") as f:
        return json.load(f)


def archives(game):
    """{path below USRDIR: bytes} of the game's large files. They tell a whole, decrypted copy from one that is neither. How long each has to
    be it says itself: every pressing of the disc has other ones"""
    top, known = os.path.join(game, "USRDIR"), {a["path"]: a["bytes"] for a in us_title()["archives"]}
    want = {os.path.relpath(p, top).replace("\\", "/"): 0 for p in
            sorted(glob.glob(os.path.join(glob.escape(top), "cache", "psarc", "**", "*.psarc*"), recursive=True))}
    if not want:
        raise No(f"The game's large files are missing: there is no archive in {os.path.join(top, 'cache', 'psarc')}")
    if any(n in want for n in known):                       # (one without the other: a copy that was cut off)
        want.update(dict.fromkeys(known, 0))
    for n in want:
        p = os.path.join(top, *n.split("/"))
        if not os.path.isfile(p):
            raise No(f"A file of the game is missing: {p}")
        has = os.path.getsize(p)
        with open(p, "rb") as f:
            if f.read(4) != b"PSAR":
                raise No(f"This file of the game is still encrypted or damaged: {p} . A decrypted copy is needed.")
            f.seek(0)
            try:
                need = has if has == known.get(n) else archive_length(f)
            except (struct.error, ZeroDivisionError):
                need = has + 1
        if has < need:
            raise No(f"This file of the game is not whole: {p} . It has {has} bytes instead of {need}.")
        want[n] = has
    return want


def program_of(game):
    return next((p for p in (os.path.join(game, "USRDIR", n) for n in ("EBOOT.BIN", "EBOOT.elf")) if os.path.isfile(p)), "")


def license_of(program):
    """The content ID of the license that a program needs, "" when it opens without one"""
    try:
        with open(program, "rb") as f:
            b = f.read(1 << 16)
        start, size = struct.unpack_from(">QQ", b, 0x58)        # (the "control info" of the console's program files)
        n = b.find(b"NPD\0", start, start + size) if b[:4] == b"SCE\0" else -1
        # 1 = a license from the network, 2 = one on the console, 3 = none is needed
        if n < 0 or struct.unpack_from(">I", b, n + 8)[0] not in (1, 2):
            return ""
        return b[n + 16:n + 64].split(b"\0")[0].decode("ascii", "replace")
    except (OSError, struct.error):
        return ""


# ---------------------------------------------------------------- where things lie

def beside(path):
    """The folders in which a player puts what belongs to a copy: its own, the one above, and "Sony files" beside Setup"""
    p = os.path.abspath(path) if path else ""
    return [d for d in ([p, os.path.dirname(p)] if p else []) + [sf.OWN] if os.path.isdir(d)]


def hdd_around(path):
    """A copy that lies in an RPCS3 as the PS3 installs it: that dev_hdd0"""
    d = os.path.dirname(os.path.dirname(os.path.abspath(path)))
    return [d] if os.path.isdir(os.path.join(d, "home")) and os.path.isdir(os.path.join(d, "game")) else []


def files_in(folder, ending):
    try:
        return sorted(e.path for e in os.scandir(folder) if e.name.lower().endswith(ending) and e.is_file())
    except OSError:
        return []


def find_licenses(content_id, given, folders, hdds):
    """The .rap files that may open it, the best first"""
    if given:
        if not os.path.isfile(given) or os.path.getsize(given) != 16:
            raise No(f"This is no license of the PlayStation Store: {given} . It is a file of 16 bytes named {content_id}.rap", 84)
        return [given]
    title_id, found = content_id[7:16], []
    for d in folders + [u for h in hdds for u in sorted(glob.glob(os.path.join(glob.escape(h), "home", "*", "exdata")))]:
        found += [p for p in files_in(d, ".rap") if title_id in os.path.basename(p).upper() and os.path.getsize(p) == 16]
    return sorted(dict.fromkeys(found), key=lambda p: os.path.basename(p).upper() != content_id.upper() + ".RAP")


def no_license(content_id):
    return No(f"This copy is from the PlayStation Store: its program opens only with your own license for it, the file {content_id}.rap. "
              "Put it beside the game, or choose it (an RPCS3 that plays this copy has it in dev_hdd0/home/00000001/exdata). The port has no licenses.", 84)


# ---------------------------------------------------------------- which copy it is

def resolve(path):
    """What was chosen -> (kind, folder): itself, the one above, or one of those in it"""
    def kind(d):
        if sfo(os.path.join(d, "PS3_GAME")):
            return "disc", d
        if sfo(d):
            return ("disc", os.path.dirname(d)) if os.path.basename(d) == "PS3_GAME" else ("store", d)
    d = path
    for _ in range(3):
        if kind(d):
            return kind(d)
        if os.path.basename(d) not in ("PS3_GAME", "USRDIR"):
            break
        d = os.path.dirname(d)
    try:
        inside = [k for k in (kind(e.path) for e in sorted(os.scandir(path), key=lambda e: e.name)[:500] if e.is_dir()) if k]
    except OSError:
        inside = []

    def order(k):
        s = sfo(os.path.join(k[1], "PS3_GAME") if k[0] == "disc" else k[1])
        return not is_this_game(s.get("TITLE", "")), not program_of(os.path.join(k[1], "PS3_GAME") if k[0] == "disc" else k[1]), s.get("TITLE_ID") != US
    if inside:
        return min(inside, key=order)
    for ending, what in ((".iso", "disc image"), (".pkg", "package")):
        if files_in(path, ending):
            raise No(f"There is no game in {path} , but there is a {what} in this folder: choose the {ending} file itself.", 71)
    raise No(f"There is no game in {path} . Needed is the folder that holds PS3_GAME, a disc image (.iso), or a copy from the PlayStation Store (its folder or its .pkg).", 71)


def look_image(path):
    try:
        a = game_image.look(path)
    except SystemExit as e:
        raise No(f"This disc image cannot be used: {path} . {e}", 84 if re.search(r"\bkey\b", str(e)) else 71)
    if a["title_id"]:                                          # (an encrypted one does not always say)
        must_be_this_game(a["title"], a["title_id"])
    return dict(a, kind="image", version="")


def package_head(path):
    """What a .pkg says of itself, {} when it is none"""
    with open(path, "rb") as f:
        b = f.read(1 << 16)
    try:
        if b[:4] != b"\x7fPKG":
            return {}
        n, count = struct.unpack_from(">II", b, 8)
        data, size = struct.unpack_from(">QQ", b, 0x20)
        about = {}
        for _ in range(count):
            key, long = struct.unpack_from(">II", b, n)
            about[key] = int.from_bytes(b[n + 8:n + 8 + long], "big")
            n += 8 + long
        content = b[0x30:0x54].rstrip(b"\0").decode("ascii", "replace")
        return dict(content_id=content, title_id=content[7:16], end=data + size, license=about.get(1) in (1, 2), update=about.get(2) == 4)
    except struct.error:
        return {}


def look_package(path):
    p = package_head(path)
    if p["update"]:
        raise No(f"This package is an update or an add-on of {p['title_id']}, not the game: {path}", 71)
    has = os.path.getsize(path)
    if has < p["end"]:
        raise No(f"This package is not whole: {path} . It has {has} bytes instead of {p['end']}. Download it again.")
    return dict(kind="package", title_id=p["title_id"], title="", version="", bytes=has, license=p["content_id"] if p["license"] else "")


def look_folder(path):
    kind, folder = resolve(path)
    game = os.path.join(folder, "PS3_GAME") if kind == "disc" else folder
    s = sfo(game)
    title_id, category = s.get("TITLE_ID", ""), s.get("CATEGORY", "")
    if category == "SD" or not title_id:
        raise No(f"{folder} is a save, not the game.", 71)
    must_be_this_game(s.get("TITLE", ""), title_id)
    if kind == "store" and not title_id.startswith("NP") and category != "HG":
        if program_of(game) and os.path.isdir(os.path.join(game, "USRDIR", "cache")) and category != "GD":
            raise No(f"{folder} is the game, but not as it lies on the disc: there its folder is named PS3_GAME, in a folder of its own.", 71)
        raise No(f"{folder} holds only an update, or what the disc has installed, not the game. Choose your copy of the disc.", 71)
    program = program_of(game)
    if not program:
        raise No(f"The game's program is missing: {os.path.join(game, 'USRDIR', 'EBOOT.BIN')}")
    archives(game)
    return dict(kind=kind, path=folder, title_id=title_id, title=s.get("TITLE", ""), version=version(s), bytes=0, license=license_of(program))


def look(path, rap="", hdds=()):
    """kind, path; title_id, title, version, name; bytes: what it takes unpacked; encrypted, key: of an image (game_image.look());
    license: the content ID of the license it needs, rap: the file that is there for it"""
    if re.fullmatch("[A-Za-z]:", path):
        path += "\\"
    path = os.path.abspath(path)
    if not os.path.exists(path):
        raise No(f"There is no game in {path} : it does not exist.", 71)
    about = dict(path=path, encrypted=False, key="", license="", rap="")
    if not os.path.isfile(path):
        about.update(look_folder(path))
    else:
        about.update(look_package(path) if package_head(path) else look_image(path))
    about["name"] = name(about["title_id"], about["version"]) if about["title_id"] else "inFAMOUS, an encrypted disc image"
    if about["license"]:
        about["rap"] = next(iter(find_licenses(about["license"], rap, beside(about["path"]), hdd_around(about["path"]) + list(hdds))), "")
    return about


def find(rpcs3=(), hdds=(), more=()):
    """The copies of the game that an RPCS3 knows: its list of games, and what is installed in it"""
    paths = [p for h in hdds for p in sorted(glob.glob(os.path.join(glob.escape(h), "game", "NP*")))] + list(more)
    for d in rpcs3:
        for y in (os.path.join(d, "config", "games.yml"), os.path.join(d, "games.yml")):
            try:
                with open(y, encoding="utf-8", errors="replace") as f:
                    paths += [os.path.join(d, m[1].strip("\"'")) for m in re.finditer(r'^\s*"?[A-Z]{4}\d{5}"?\s*:\s*(.+?)\s*$', f.read(), re.M)]
            except OSError:
                pass
    out = {}
    for p in paths:
        try:
            about = look(p, hdds=hdds)
            out.setdefault(os.path.normcase(about["path"]), about)
        except (No, SystemExit, OSError):
            pass
    return sorted(out.values(), key=lambda a: a["title_id"] != US)


# ---------------------------------------------------------------- packages and updates

def unpack(package, to, what):
    """-> the folder with PARAM.SFO in it"""
    ft.fresh(to)
    sf.run_ps3tool(["pkg", package, to], what, to, os.path.getsize(package))
    return next((d for d in [to] + sorted(e.path for e in os.scandir(to) if e.is_dir()) if sfo(d)), to)


def take_package(path):
    """The game's .pkg -> game/disc/PS3_GAME"""
    tmp, to = at("game", "disc.unpack"), at("game", "disc", "PS3_GAME")
    try:
        got = unpack(path, tmp, "unpacking your package")
        s = sfo(got)
        if not s:
            raise No(f"No game came out of this package: {path}")
        must_be_this_game(s.get("TITLE", ""), s.get("TITLE_ID", ""))
        archives(got)
        names = [os.path.relpath(os.path.join(top, f), got) for top, _, fs in os.walk(got) for f in fs]
        for n in sorted(names, key=lambda n: n == "PARAM.SFO"):            # (last: it says that all is there)
            os.makedirs(os.path.dirname(os.path.join(to, n)), exist_ok=True)
            ft.retry_os(os.replace, os.path.join(got, n), os.path.join(to, n))
    finally:
        ft.remove_tree(tmp)


def get_update(title_id, than, folders, hdds):
    """The newest update of this copy, newer than it is -> its folder in the port, "" when there is none"""
    mine, known = at("game", "dev_hdd0", "game", title_id), sf.facts().get("updates", {}).get(title_id)
    than = "" if known else than                               # (that one is always used)

    def ready(d):
        """An update's version, "" when it is none for this copy, or not the known one"""
        s, p = sfo(d), os.path.join(d, "USRDIR", "EBOOT.BIN")
        good = s.get("TITLE_ID") == title_id and version(s) > than and os.path.isfile(p) and (not known or ft.file_hash(p) == known["program"])
        return version(s) if good else ""

    def put(source, names):
        for n in sorted(names, key=lambda n: n == "PARAM.SFO"):            # (last: it says that all is there)
            to = os.path.join(mine, n)
            os.makedirs(os.path.dirname(to), exist_ok=True)
            with open(os.path.join(source, n), "rb") as i, open(to + ".part", "wb") as o:
                while b := i.read(4 << 20):
                    o.write(b)
            ft.retry_os(os.replace, to + ".part", to)
        say(f"the update {version(sfo(mine))} of your copy")
        return version(sfo(mine)), True, mine

    def take(package, have):
        """What there is afterwards: the package's update, or the one from before when that is as new"""
        tmp = os.path.join(ft.CACHE, "update.unpack")
        try:
            got = unpack(package, tmp, "unpacking the update")
            if ready(got) > have[0]:
                return put(got, [os.path.relpath(os.path.join(top, f), got) for top, _, fs in os.walk(got) for f in fs])
        finally:
            ft.remove_tree(tmp)
        return have

    have = max(((ready(d), d == mine, d) for d in [mine] + [os.path.join(h, "game", title_id) for h in hdds]), default=("", False, ""))
    packages = []
    for p in dict.fromkeys(p for d in folders for p in files_in(d, ".pkg")):
        h = package_head(p)
        if h and h["update"] and h["title_id"] == title_id and (not known or os.path.getsize(p) == known["bytes"] and ft.file_hash(p) == known["sha256"]):
            m = re.search(r"-A(\d\d)(\d\d)-", os.path.basename(p))
            packages.append((f"{m[1]}.{m[2]}" if m else "99", p))         # (a renamed one: what is in it says it)
    for ver, p in sorted(packages, reverse=True):
        if not have[0] if known else ver > max(have[0], than):
            try:
                have = take(p, have)
            except SystemExit as e:
                say(f"{os.path.basename(p)} is not used: {e}")
    if have[0] and not have[1]:
        have = put(have[2], ["PARAM.SFO", os.path.join("USRDIR", "EBOOT.BIN")])
    if have[0] or not known:
        return have[2] if have[0] else ""
    package = os.path.join(ft.DL, known["file"])
    try:
        sf.first_of(known["urls"], package, f"the game's update {known['version']} from Sony", sha256=known["sha256"], size=known["bytes"], plain=True)
        if not take(package, have)[0]:
            raise ft.Stop("what is in it is not the update this port knows")
        ft.retry_os(os.remove, package)
        return mine
    except SystemExit as e:
        raise No(f"{name(title_id)} needs Sony's update {known['version']}, and it could not be had: {e} . Start Setup again when the internet works, or download it yourself, "
                 f"{known['urls'][0]} , and put it beside your copy or into the folder {sf.OWN}", 74)


# ---------------------------------------------------------------- the program

def log_report(file, said="", most=300):
    """How well the copy's program fits goes into Setup's log, too ("log: " = not on the screen): who has only that log sees what is missing"""
    try:
        with open(file, encoding="utf-8") as f:
            text = f.read()
    except OSError:
        text = ""
    lines = [n.rstrip() for n in (text or said).splitlines() if n.strip()]
    for n in lines[:most]:
        say("log:   " + n[:400])
    if len(lines) > most:
        say(f"log:   ({len(lines) - most} more lines in {file})")


def program(game, rap="", near="", hdds=()):
    """The program of a copy, decrypted, and what the port needs to know of it"""
    s, elf, out = sfo(game), at("eboot", "EBOOT.elf"), at("work", "edition")
    title_id, title_file, copy_file, report = s.get("TITLE_ID", ""), *(os.path.join(out, n) for n in ("title.json", "copy.json", "report.txt"))
    sizes, ver = archives(game), version(s)
    near = near or (os.path.dirname(game) if os.path.basename(game) == "PS3_GAME" else game)
    hdds = hdd_around(near) + list(hdds)
    update = "" if title_id == US else get_update(title_id, ver, beside(near), hdds)
    source = program_of(update or game)
    if update:
        ver = version(sfo(update))
    try:
        with open(copy_file, encoding="utf-8") as f:
            before = json.load(f)
    except (OSError, ValueError):
        before = {}
    sha, new = ft.file_hash(source), elf + ".new"
    fresh = before.get("program") != sha or not os.path.isfile(elf) or ft.file_hash(elf) != before.get("eboot_elf_sha256")
    if fresh:
        need = license_of(source)
        raps = find_licenses(need, rap, beside(near), hdds) if need else []
        if need and not raps:
            raise no_license(need)
        try:
            sf.decrypt(source, new, raps)
        except SystemExit as e:
            raise No(f"Your license does not open this copy's program: {', '.join(map(os.path.basename, raps))} . Needed is {need}.rap ({e})", 84) if need else e
    tool, last = os.path.join(HERE, "edition.py"), ""
    if not os.path.isfile(tool):
        raise ft.Stop(f"a part of the port is missing: {tool}")
    if os.path.exists(report):
        ft.retry_os(os.remove, report)
    say(f"progress: looking for the port's places in the program of {name(title_id, ver)}")
    r = subprocess.run([sys.executable, "-X", "utf8", "-I", tool, "--elf", new if fresh else elf, "--title-id", title_id, "--out", out], stdin=subprocess.DEVNULL,
                       stdout=subprocess.PIPE, stderr=subprocess.STDOUT, encoding="utf-8", errors="replace")
    last = next((n.strip() for n in reversed(r.stdout.splitlines()) if n.strip()), f"edition.py ended with {r.returncode}")
    log_report(report, r.stdout if r.returncode else "")
    if r.returncode:                                            # nothing is left that a build or a start could take for this copy's
        for p in (title_file, copy_file, new):
            if os.path.exists(p):
                ft.retry_os(os.remove, p)
        if r.returncode != 3:
            raise ft.Stop(f"a fault of the port with {name(title_id, ver)}: {last}")
        last = re.sub(r" *Please send a report.*", "", last)
        file = f" and the file {report} (nothing of the game is in it)" if os.path.isfile(report) else ""
        raise No(f"Your copy is {name(title_id, ver)}. The port does not work with this one yet: {last} Nothing was built from it. "
                 f"So that it gets there, please open an issue at {ISSUES} with this message{file}.")
    if fresh:
        ft.retry_os(os.replace, new, elf)
    with open(title_file, encoding="utf-8") as f:
        t = json.load(f)
    us = us_title()
    main = [a["path"] for a in us["archives"] if a["path"] in sizes] or list(sizes)
    t.update(title_id=title_id, name=us["name"], edition=edition(title_id, ver), eboot_elf_sha256=ft.file_hash(elf), program=sha,
             archives=[dict(path=n, bytes=sizes[n]) for n in main],
             saves=dict(us["saves"], prefix=title_id + "_INFAMOUS_", missions=title_id + "_INF1_MISSION_"))
    with open(copy_file + ".part", "w", encoding="utf-8") as f:
        json.dump(t, f, indent=1)
    ft.retry_os(os.replace, copy_file + ".part", copy_file)
    return dict(title_id=title_id, version=ver, name=name(title_id, ver))


def main():
    ap = argparse.ArgumentParser(description=__doc__.split("\n\n")[0])
    sub = ap.add_subparsers(dest="cmd", required=True)
    for n in ("look", "find", "package", "program"):
        s = sub.add_parser(n)
        if n != "find":
            s.add_argument("path")
        s.add_argument("--rap", default="")
        s.add_argument("--beside", default="")
        s.add_argument("--hdd", action="append", default=[])
        s.add_argument("--rpcs3", action="append", default=[])
    a = ap.parse_args()
    try:
        if a.cmd == "look":
            out = look(a.path, a.rap, a.hdd)
        elif a.cmd == "find":
            out = dict(copies=find(a.rpcs3, a.hdd))
        else:
            sf.pycrypto()
            out = (take_package(a.path) or {}) if a.cmd == "package" else program(a.path, a.rap, a.beside, a.hdd)
    except No as e:
        out = dict(why=str(e), code=e.code)
    except OSError as e:
        raise ft.Stop(ft.in_words(e))
    print(json.dumps(out), flush=True)


if __name__ == "__main__":
    main()
