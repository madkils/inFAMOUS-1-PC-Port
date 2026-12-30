"""The PS3's system software, and the decrypting of the player's own files, without RPCS3.

    python -I tools/sony_files.py firmware <folder>             liblv2.prx, libsysmodule.prx and libsre.prx into this folder
    python -I tools/sony_files.py decrypt <in> <out>            the program in an encrypted EBOOT.BIN or .sprx
    python -I tools/sony_files.py iso <image> <folder> [--dkey <key file>]     an encrypted disc image, unpacked

System software (tools/firmware.json): version 4.93 from Sony's own update servers, the file that a PS3 downloads. A player can
download it as well and put it into the folder "Sony files" beside Setup.cmd: any name will do, it is only read. Three of its
modules are kept, because the build translates them; the download and everything else in it are deleted again. The same file has the
updates of the game that some discs need ("updates"; tools/game_copy.py fetches them).

ps3tool.py, which decrypts, belongs to the inFAMOUS 2 port and is not part of this repository. It comes from that repository, from
one fixed commit, into tools-cache. It is only run, as a program of its own, and each time only after its git blob id was compared.
With pycryptodome it is much faster. That goes only into the Python that Setup has downloaded, and nothing depends on it.

Sony's servers speak plain http. That is no weakness here: a file with another SHA-256 than the known one is never opened.
"""
import argparse
import hashlib
import importlib.util
import json
import os
import subprocess
import sys
import tempfile
import time

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
import fetch_tools as ft   # noqa: E402
from fetch_tools import Stop, say, mb   # noqa: E402

OWN = os.path.join(os.path.dirname(HERE), "Sony files")

PS3TOOL = dict(commit="7fbfc3b682e6598deb1c40beed27e0c411fc9e59", blob="e91f637fc029f244d62153551396783244ec847b", size=64895)
PS3TOOL_URLS = ("https://raw.githubusercontent.com/SamiEnazi/infamous2-port/{commit}/tools/ps3tool.py",
                "https://api.github.com/repos/SamiEnazi/infamous2-port/contents/tools/ps3tool.py?ref={commit}")   # (some networks block the first)

PYCRYPTO = dict(label="pycryptodome 4.3.0", name="pycryptodome-4.3.0-cp39-abi3-win_amd64.whl", size=1675134,
                sha256="195c9d781905605b3b9de8567c47986a9d0ee513566b5150eb9400692465b610",
                urls=("https://files.pythonhosted.org/packages/e1/52/7d0830ccb961c9e7224b88a60df1a4eab7fa6c5fd426d7b7c972988a4cac/pycryptodome-4.3.0-cp39-abi3-win_amd64.whl",
                      "https://github.com/SamiEnazi/infamous2-port/releases/download/v0.6.0/pycryptodome-4.3.0-cp39-abi3-win_amd64.whl"))


def first_of(urls, path, what, **k):
    """download() from the first address that has the file."""
    for i, u in enumerate(urls):
        try:
            return ft.download(u, path, what, **k)
        except Stop as e:
            if i == len(urls) - 1:
                raise
            say(f"{e}. Trying another address")


# ---------------------------------------------------------------- ps3tool

def is_ps3tool(data):
    return len(data) == PS3TOOL["size"] and hashlib.sha1(b"blob %d\0" % len(data) + data).hexdigest() == PS3TOOL["blob"]


def ps3tool(wait=3):
    """tools-cache/ps3tool.py, downloaded when it is not there or not the known one."""
    path = os.path.join(ft.CACHE, "ps3tool.py")
    try:
        with open(path, "rb") as f:
            if is_ps3tool(f.read()):
                return path
    except OSError:
        pass
    why = {}
    for attempt in range(6):
        url = PS3TOOL_URLS[attempt % len(PS3TOOL_URLS)].format(**PS3TOOL)
        try:
            with ft.open_url(url, {"Accept": "application/vnd.github.raw+json, */*"}) as r:
                data = r.read(PS3TOOL["size"] + 1)
            if is_ps3tool(data):
                os.makedirs(ft.CACHE, exist_ok=True)
                with open(path + ".part", "wb") as f:
                    f.write(data)
                ft.retry_os(os.replace, path + ".part", path)
                return path
            why[url] = "what arrived is not the file this port knows, so it is not used"
        except OSError as e:
            why[url] = ft.why_not(e)
        time.sleep(wait * (attempt // 2))
    raise Stop(f"ps3tool, which decrypts, could not be downloaded from GitHub: {'; '.join(dict.fromkeys(why.values()))}")


def pycrypto():     # (the Python of the Windows download has it already)
    """Makes ps3tool fast. Only for the Python in tools-cache, and never a reason to stop."""
    if importlib.util.find_spec("Crypto"):
        return
    home = os.path.join(ft.CACHE, "python")
    try:
        if not os.path.isdir(home) or not os.path.samefile(os.path.dirname(sys.executable), home):
            return say("(this Python has no pycryptodome: decrypting takes some minutes longer)")
        whl = os.path.join(ft.DL, PYCRYPTO["name"])
        first_of(PYCRYPTO["urls"], whl, PYCRYPTO["label"], sha256=PYCRYPTO["sha256"], size=PYCRYPTO["size"], tries=2)
        site, tmp = os.path.join(home, "Lib", "site-packages"), os.path.join(home, "pycryptodome.unpack")
        ft.fresh(tmp)
        ft.unzip(whl, tmp)
        for n in sorted(os.listdir(tmp), key=lambda n: n == "Crypto"):      # (last: with it, all of it is there)
            ft.remove_tree(os.path.join(site, n))
            ft.retry_os(os.replace, os.path.join(tmp, n), os.path.join(site, n))
        ft.remove_tree(tmp)
        os.remove(whl)
    except (Stop, OSError) as e:
        say(f"(without pycryptodome, decrypting takes some minutes longer: {e})")


def size_of(folder):
    n = 0
    for top, _, files in os.walk(folder):
        for f in files:
            try:
                n += os.path.getsize(os.path.join(top, f))
            except OSError:
                pass
    return n


def run_ps3tool(args, what, watch="", total=0):
    """watch: the folder it fills; it says nothing while it works, so what is there is the progress."""
    tool = ps3tool()
    with tempfile.TemporaryFile() as out:
        p = subprocess.Popen([sys.executable, "-X", "utf8", "-I", tool] + args, stdin=subprocess.DEVNULL, stdout=out, stderr=subprocess.STDOUT)
        try:
            while True:
                try:
                    p.wait(2)
                    break
                except subprocess.TimeoutExpired:
                    if watch:
                        n = size_of(watch)
                        say(f"progress: {what}: {mb(n)}" + (f" of {mb(total)}" if total else ""))
        finally:
            if p.poll() is None:
                p.kill()
                p.wait()
        out.seek(0)
        said = out.read().decode("utf-8", "replace").strip().splitlines()
    if p.returncode:
        raise Stop(f"{what} failed: {said[-1].strip() if said else f'ps3tool ended with {p.returncode}'}")


def decrypt(source, out, raps=()):
    """Nothing gets the name out that is not a program. raps: the player's licenses that may open one from the PlayStation Store"""
    part = out + ".part"
    os.makedirs(os.path.dirname(os.path.abspath(out)), exist_ok=True)
    if os.path.exists(part):
        os.remove(part)
    name = os.path.basename(source)
    run_ps3tool(["decrypt"] + [a for r in raps for a in ("--rap", r)] + [source, part], f"decrypting {name}")
    try:
        with open(part, "rb") as f:
            good = f.read(4) == b"\x7fELF"
    except OSError:
        good = False
    if not good:
        if os.path.exists(part):
            os.remove(part)
        raise Stop(f"decrypting {name} gave no program")
    ft.retry_os(os.replace, part, out)


# ---------------------------------------------------------------- the system software

def facts():
    with open(os.path.join(HERE, "firmware.json"), encoding="utf-8") as f:
        return json.load(f)


def own_file(fw):
    """The player's own download, whatever its name is."""
    names = sorted(os.listdir(OWN)) if os.path.isdir(OWN) else []
    for n in names:
        p = os.path.join(OWN, n)
        if os.path.isfile(p) and os.path.getsize(p) == fw["bytes"] and ft.file_hash(p) == fw["sha256"]:
            say(f"system software {fw['version']}: your own file, {n}")
            return p
    if fw["file"].lower() in (n.lower() for n in names):
        say(f"{fw['file']} in \"Sony files\" is not version {fw['version']} or is damaged, so it is not used")
    return ""


def firmware(to):
    fw = facts()

    def right(m):
        p = os.path.join(to, m + ".prx")
        return os.path.isfile(p) and ft.file_hash(p) == fw["modules"][m]
    left = [m for m in fw["modules"] if not right(m)]
    if not left:
        return
    pup, what = own_file(fw), f"PS3 system software {fw['version']}"
    mine = "" if pup else os.path.join(ft.DL, fw["sha256"][:12] + "-" + fw["file"])
    if mine:
        pup = mine
        try:
            first_of(fw["urls"], pup, what + " from Sony", sha256=fw["sha256"], size=fw["bytes"], plain=True)
        except Stop as e:
            os.makedirs(OWN, exist_ok=True)
            raise Stop(f"{e}. Or download it yourself, {fw['urls'][0]} , and put it into the folder {OWN}")
    pycrypto()
    tmp = os.path.join(ft.CACHE, "firmware.unpack")
    ft.fresh(tmp)
    try:
        run_ps3tool(["pup", pup, tmp], f"unpacking the {what}", tmp)
        for m in left:
            new = os.path.join(tmp, m + ".prx")
            decrypt(os.path.join(tmp, "sys", "external", m + ".sprx"), new)
            if ft.file_hash(new) != fw["modules"][m]:
                raise Stop(f"{m} came out of the system software, but it is not the module this port knows")
            os.makedirs(to, exist_ok=True)
            ft.retry_os(os.replace, new, os.path.join(to, m + ".prx"))
    finally:
        ft.remove_tree(tmp)
    if mine:
        ft.retry_os(os.remove, mine)


def main():
    ap = argparse.ArgumentParser(description=__doc__.split("\n\n")[0])
    sub = ap.add_subparsers(dest="cmd", required=True)
    sub.add_parser("firmware").add_argument("folder")
    for n in ("decrypt", "iso"):
        s = sub.add_parser(n)
        s.add_argument("source")
        s.add_argument("out")
    s.add_argument("--dkey", default="")
    a = ap.parse_args()
    try:
        if a.cmd == "firmware":
            firmware(a.folder)
            return
        pycrypto()
        if a.cmd == "decrypt":
            decrypt(a.source, a.out)
        else:
            run_ps3tool(["iso"] + (["--dkey", a.dkey] if a.dkey else []) + [a.source, a.out], "decrypting the disc image", a.out, os.path.getsize(a.source))
    except OSError as e:
        raise Stop(ft.in_words(e))


if __name__ == "__main__":
    main()
