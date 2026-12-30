"""An update unpacked over an older folder compiles what changed, all of it, and nothing else.

Ninja and tools/build_module.py go by file times, and a zip's times say nothing about the objects that are there: every file
carries the hour of the version it came from. A changed file can be older than the object made from the version before it (then
the old engine stays in the new version), an unchanged one looks new (then the whole game is compiled again), and west of UTC a
fresh version lies hours in the future (CMake then starts over until ninja gives up).

So the build folder keeps each source file's hash and time. Before a build
  - a file whose bytes are not those gets the time now,
  - a file with the same bytes gets its old time back: also translated code that came out the same again,
  - nothing keeps a time in the future.
The list is written before the build: what a build that stops half-way did not compile still counts as changed.

An unpacked version also leaves behind what it no longer has, and CMake takes every source file it finds. Where nearly all files
came from one zip (they share one time) and a few were not touched, those few go to work/left-over. Never in a git checkout.
"""
import collections
import hashlib
import json
import os
import shutil
import time

LIST = ".source-times.json"
SKIP = ("build", ".git", "__pycache__")


def files(root, trees):
    """{path relative to root, with /: (size, time in ns)}"""
    out = {}
    for t in trees:
        for d, subs, names in os.walk(os.path.join(root, t)):
            subs[:] = [s for s in subs if not s.startswith(SKIP)]
            for n in names:
                p = os.path.join(d, n)
                try:
                    st = os.stat(p)
                except OSError:
                    continue
                out[os.path.relpath(p, root).replace("\\", "/")] = (st.st_size, st.st_mtime_ns)
    return out


def digest(path):
    with open(path, "rb") as f:
        return hashlib.sha1(f.read()).hexdigest()


def left_over(have, old):
    """The files a version unpacked over an older one did not bring: not touched since the last build, where nearly all others
    were, and all by one zip."""
    if not old or len(have) < 20:
        return []
    still = [p for p, now in have.items() if p in old and tuple(old[p][1:]) == now]
    came = collections.Counter(t // 2_000_000_000 for p, (_, t) in have.items() if p not in still)   # a zip counts in 2 s
    same = came.most_common(1)[0][1] if came else 0
    return sorted(still) if still and same >= 0.95 * sum(came.values()) and same >= 0.9 * len(have) else []


def settle(root, build, unpacked, made=(), say=print):
    """Before a build. unpacked: the folders a version brings; made: those the translation writes."""
    path = os.path.join(build, LIST)
    try:
        with open(path, encoding="utf-8") as f:
            old = json.load(f)
    except (OSError, ValueError):
        old = {}
    have = files(root, unpacked)
    checkout = os.path.exists(os.path.join(root, ".git"))
    # built before there was a list: git gives a file it changes the time now, a zip does not, so there every file counts as changed once
    trust = not old and (checkout or not os.path.isfile(os.path.join(build, ".ninja_log")))
    if not checkout:
        for p in left_over(have, old):
            to = os.path.join(root, "work", "left-over", *p.split("/"))
            os.makedirs(os.path.dirname(to), exist_ok=True)
            shutil.move(os.path.join(root, *p.split("/")), to)
            del have[p]
            say(f"  {p} is not in this version any more: moved to work/left-over")
    have.update(files(root, made))
    now, new, changed, back = time.time_ns(), {}, 0, 0
    for p, (size, t) in have.items():
        full, was = os.path.join(root, *p.split("/")), old.get(p)
        if was and tuple(was[1:]) == (size, t) and t <= now:
            new[p] = was
            continue
        h, want = digest(full), t
        if was and was[0] == h:
            want = was[2]
            back += 1
        elif not trust:
            want = now
            changed += 1
        want = min(want, now)
        if want != t:
            os.utime(full, ns=(want, want))
            want = os.stat(full).st_mtime_ns
        new[p] = [h, size, want]
    os.makedirs(build, exist_ok=True)
    with open(path + ".tmp", "w", encoding="utf-8", newline="\n") as f:
        json.dump(new, f, separators=(",", ":"))
    os.replace(path + ".tmp", path)
    if back or changed:
        say(f"  {changed} source files changed since the last build, {back} only had other times")
    return changed, back
