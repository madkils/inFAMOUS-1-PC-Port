"""Is there a newer version? tools/start_linux.py runs this beside the game, which shows the answer: a notice, and F2 > Updates.

    python3 -I tools/update_check.py [--root <port folder>] [--force] [--no-ask]

    --force    ask GitHub now. Otherwise at most every 6 hours, and the last answer counts until then
    --no-ask   only the last answer ("Check automatically" is off)

The answer is work/update/status.txt (engine/libs/video/vk_overlay_update_status.h); check.json beside it is what GitHub said last. Offline,
without a release or with any other trouble there is a line in it that says so, and never more than that. Windows: tools/update_check.ps1
"""
import argparse
import json
import os
import re
import sys
import time
import urllib.error
import urllib.request

REPO = "madkils/inFAMOUS-1-PC-Port"
ZIP = re.compile(r"inFAMOUS-port-v[\d.]+-Linux-x64\.zip")


def api():
    """(tests: a server on this PC in GitHub's place; no other address is taken)"""
    test = os.environ.get("PORT_SETUP_API", "")
    return test if re.fullmatch(r"http://127\.0\.0\.1:\d+", test) else "https://api.github.com"


def port_version(root):
    """"v0.1.0" out of port-version.txt, or "" where the folder did not come out of a release's zip"""
    try:
        with open(os.path.join(root, "port-version.txt"), encoding="utf-8") as f:
            m = re.match(r"Release (v\d+(?:\.\d+){1,3}) [^\n]*\n\s*(\S+) [0-9a-f]{40}\s*$", f.read())
    except (OSError, ValueError):
        return ""
    return m[1] if m and m[2] == REPO else ""


def number(name):
    """v0.10.0 is newer than v0.9.1, and v0.2 is v0.2.0"""
    m = re.match(r"v?(\d{1,6}(?:\.\d{1,6}){0,3})(?![\d.])", name or "")
    return tuple(([int(n) for n in m[1].split(".")] + [0] * 3)[:4]) if m else None


def updates_by(root, env=os.environ):
    """Who sees to new versions in this folder: "" = these scripts, else "recomplauncher", "git", or "none" (no release's zip)"""
    if env.get("RECOMPLAUNCHER") == "1" or env.get("RECOMPLAUNCHER_DATA") or os.path.isdir(os.path.join(root, "recompdata")):
        return "recomplauncher"
    if os.path.exists(os.path.join(root, ".git")):
        return "git"
    return "" if port_version(root) else "none"


def newest_release(etag="", timeout=5):
    """(HTTP status, its headers, the release or None): GitHub's public list, without signing in. Nothing about this PC or the player goes out.
    etag: of the answer that is known already; the same one again is only a short "304". Without any answer (offline) an OSError."""
    ask = urllib.request.Request(f"{api()}/repos/{REPO}/releases/latest", headers={"User-Agent": "port-setup", "Accept": "application/vnd.github+json"})
    if etag:
        ask.add_header("If-None-Match", etag)
    try:
        with urllib.request.urlopen(ask, timeout=timeout) as r:
            return r.status, r.headers, json.loads(r.read(4 << 20))
    except urllib.error.HTTPError as e:
        e.close()
        return e.code, e.headers, None


def port_zip(release):
    """The release's zip for Linux as (name, address, size, SHA-256), or None: it is still being put together, or GitHub names no SHA-256 to check it by"""
    for a in release.get("assets") or []:
        if ZIP.fullmatch(a.get("name") or "") and re.fullmatch(r"sha256:[0-9a-fA-F]{64}", a.get("digest") or "") and a.get("size"):
            return a["name"], a.get("browser_download_url") or "", int(a["size"]), a["digest"][7:].lower()
    return None


def write_whole(path, text):
    """In one move: the game may be reading the old one this very moment"""
    os.makedirs(os.path.dirname(path), exist_ok=True)
    with open(path + ".part", "w", encoding="utf-8", errors="replace", newline="\n") as f:
        f.write(text)
    os.replace(path + ".part", path)


def plain(text):
    """A release's text as plain lines: the game's menu has no headings, links or pictures, and its letters no emoji"""
    out = []
    for line in (text or "").splitlines():
        for what, to in ((r"[\U00010000-\U0010FFFF\u2600-\u27BF\uFE0F\u200D]", ""), (r"!\[[^\]]*\]\([^)]*\)", ""), (r"\[([^\]]+)\]\([^)]+\)", r"\1"), (r"<[^>]+>", ""),
                         (r"\*\*|`", ""), (r"^\s{0,3}#{1,6}\s*", ""), (r"^\s*>\s?", ""), (r"^(\s*)[*+]\s+", r"\1- "), (r"^\s*([-*_]\s*){3,}$", ""), (r"[\x00-\x1f]", " ")):
            line = re.sub(what, to, line)
        if line.strip() or (out and out[-1]):
            out.append(line.rstrip())
        if len(out) >= 120:
            return out + ["..."]
    return out


def check(root, force=False, may_ask=True):
    folder = os.path.join(root, "work", "update")
    cache = os.path.join(root, "work/update/check.json")
    c = dict(asked=0, wait=0, etag="", tag="", title="", published="", zip=False, notes=[], error="")
    try:
        with open(cache, encoding="utf-8") as f:
            c.update({k: v for k, v in json.load(f).items() if isinstance(v, type(c.get(k)))})
    except (OSError, ValueError, AttributeError):
        pass
    now = int(time.time())
    due = now >= c["wait"] and (now >= c["asked"] + 6 * 3600 or now < c["asked"])       # (asked in the future: the clock was wrong)
    if force or (may_ask and due):
        try:
            code, headers, release = newest_release(c["etag"] if c["tag"] else "")
            c.update(error="", wait=0)
            if code == 200:
                there = port_zip(release)
                c.update(tag=release.get("tag_name") or "", title=release.get("name") or "", zip=bool(there), etag=headers.get("ETag") or "" if there else "",
                         published=(release.get("published_at") or "").split("T")[0], notes=plain(release.get("body")))
            elif code == 404:                       # not public, or nothing released yet
                c["tag"] = ""
            elif code in (403, 429):
                c.update(error="GitHub is limiting questions from this network right now", wait=now + 3600)
                if re.fullmatch(r"\d{9,11}", headers.get("X-RateLimit-Reset") or ""):
                    c["wait"] = min(int(headers["X-RateLimit-Reset"]) + 60, now + 86400)
            elif code != 304:
                c.update(error=f"GitHub answered {code}", wait=now + 3600)
            if not c["error"]:
                c["asked"] = now
        except (OSError, ValueError, AttributeError) as e:
            c.update(error=f"GitHub could not be reached ({str(getattr(e, 'reason', e)).strip().rstrip('.')})", wait=now + 1800)
        write_whole(cache, json.dumps(c, indent=1))

    mine, new = port_version(root), number(c["tag"])
    state, say = "unknown", ""
    if not new:
        if c["error"]:
            state, say = "error", c["error"] + "."
        else:
            say = "No release on GitHub yet." if c["asked"] else "GitHub has not been asked yet."
    else:
        if not mine or number(mine) >= new:
            state = "current"
        elif c["zip"]:
            state = "available"
        else:
            say = f"The files of {c['tag']} are not there yet."
        say = c["error"] + "." if c["error"] else say
    lines = [f"state={state}", f"installed={mine}", f"message={say}"]
    if new:
        lines += [f"latest={c['tag']}", f"title={c['title']}", f"published={c['published']}", f"url=https://github.com/{REPO}/releases"]
    if c["asked"]:
        lines.append("checked=" + time.strftime("%Y-%m-%d %H:%M", time.localtime(c["asked"])))
    lines = [re.sub(r"[\x00-\x1f]+", " ", s) for s in lines]
    if state == "available":
        lines += ["notes=" + n for n in c["notes"]]
    write_whole(os.path.join(folder, "status.txt"), "\n".join(lines) + "\n")


def watch(root, may_ask=True):
    """A thread of the start script: the check, then the menu's "Check now" (it writes work/update/check-now) for as long as the game runs"""
    ask, force = os.path.join(root, "work", "update", "check-now"), False
    while True:
        try:
            check(root, force, may_ask)
        except Exception as e:                      # never a reason to disturb the game
            print(f"No answer about updates: {e}", file=sys.stderr)
        while not os.path.exists(ask):
            time.sleep(2)
        try:
            os.remove(ask)
        except OSError:
            time.sleep(2)
        force = True


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--root", default=os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
    ap.add_argument("--force", action="store_true")
    ap.add_argument("--no-ask", action="store_true")
    a = ap.parse_args()
    if port_version(a.root):                        # (else there is nothing to compare with: a checkout)
        check(a.root, a.force, not a.no_ask)


if __name__ == "__main__":
    main()
