"""What training runs counted (tools/train.ps1), and the part of it that goes out with the port, so that nobody else has to train.

    python -P tools/counts.py merge   --out work/pgo/trained.profdata <run>.profraw ...
    python -P tools/counts.py library --from work/pgo/trained.profdata      -> counts/library.txt
    python -P tools/counts.py engine  --from work/pgo/engine.profdata       -> counts/engine.txt
    python -P tools/counts.py heat    --from work/pgo/trained.profdata [--map <trained InfamousGame.map>]  -> titles/<id>.heat.txt
    python -P tools/counts.py compare <a.profdata> <b.profdata>             how well a training on a fits what b plays

The compiler makes better code when it knows which way a branch goes and which functions run all the time. Those numbers come from
playing. Two kinds go out:
- counts/*.txt: the counts of OUR OWN functions (natives/, engine/, port/): a line per function with its name, the compiler's
  checksum of its control flow, and how often each part ran. Four fifths of what the game library executes is our own code. A
  function that changed since the training has another checksum and is compiled as if it had no line; so is one that never ran.
  Behind the counts: which of our functions a call through a pointer reached, and how long the copies were (VALUES below).
  One line, REST, stands for everything that is not ours: how many parts ran about how often, nothing else. The compiler calls
  "hot" what makes up 99 % of all counts and "cold" what is left after 99.9999 %. Without the rest both lines lay four times too high, and
  our own functions of the middle were inlined less, or made small.
- titles/<id>.heat.txt: which of the GAME's functions run at all and which run all the time, as addresses in the order in which
  they should lie in the file. No counts, no checksums, no code.
The counts of the game's own functions stay in work/. This program refuses to write them: is_own() below.
Used by tools/build_module.py (library, heat) and tools/rebuild.py (engine).
"""
import argparse
import collections
import hashlib
import os
import re
import subprocess
import sys

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
LIBRARY = os.path.join(ROOT, "counts", "library.txt")
ENGINE = os.path.join(ROOT, "counts", "engine.txt")
OURS = (("natives",), ("engine", "include"), ("engine", "libs"), ("engine", "runtime"), ("port",))
SOURCE = (".c", ".cpp", ".h", ".inc")
TRANSLATED = re.compile(r"func_[0-9A-Fa-f]{8}|recomp")                  # the names the translators give
PPU = re.compile(r"^\?func_([0-9A-F]{8}\w*)@@YAXPEAUppu_context@@@Z$")   # void func_<address>(struct ppu_context *)
LINE = re.compile(r"^(\S{1,4000}) (\d{1,20})((?: \d{1,20}(?:\*\d{1,7})?)+)((?: \+\S+)*)$")     # (a name with templates in it can be long)
REST = "everything_that_is_not_ours"
# VALUES, " +<kind>/<sites>;<site>=<value>:<count>,..;.." for each kind: 0 = calls through a pointer (the values are functions), 1 = sizes of copies
KINDS = ("IPVK_IndirectCallTarget", "IPVK_MemOPSize")
HEAT = re.compile(r"^[0-9A-F]{8}(?:_\w+)?$")


def heat_file(title):
    return os.path.join(ROOT, "titles", title + ".heat.txt")


# ---- LLVM's text form of a profile: name, checksum, number of counters, the counters; then what it knows of indirect calls
def parse(lines, values=None):
    """[(name, checksum, [counts])]; values: a dictionary to fill, {(name, checksum): {kind: [[(value, count)] for each site]}}"""
    out, i, n = [], 0, len(lines)
    while i < n:
        if i + 1 < n and lines[i + 1].startswith("# Func Hash"):
            k = int(lines[i + 4])
            out.append((lines[i], int(lines[i + 2]), [int(x) for x in lines[i + 6:i + 6 + k]]))
            i += 6 + k
            if values is not None and i < n and lines[i].startswith("# Num Value Kinds"):
                kinds, i = int(lines[i + 1]), i + 2
                for _ in range(kinds):
                    kind, sites, i = int(lines[i + 1]), [], i + 4
                    for _ in range(int(lines[i - 1])):
                        m = int(lines[i])
                        sites.append([(v, int(c)) for v, _, c in (x.rpartition(":") for x in lines[i + 1:i + 1 + m])])
                        i += 1 + m
                    values.setdefault(out[-1][:2], {})[kind] = sites
        else:
            i += 1
    return out


def profdata_tool(llvm=None):
    """llvm-profdata of the LLVM that builds, or None: then everything is compiled without counts"""
    if not llvm:
        sys.path.insert(0, os.path.join(ROOT, "tools"))
        import port_paths
        llvm = port_paths.get("llvm", required=False)
    p = os.path.join(llvm, "bin", "llvm-profdata" + (".exe" if os.name == "nt" else "")) if llvm else ""
    return p if os.path.isfile(p) else None


def load(profdata, values=None):
    tool = profdata_tool() or sys.exit("counts: no llvm-profdata in the LLVM folder")
    r = subprocess.run([tool, "merge", "-text", "-o", "-", profdata], capture_output=True)
    if r.returncode:
        sys.exit("counts: " + r.stderr.decode("utf-8", "replace").strip())
    return parse(r.stdout.decode("ascii").replace("\r", "").split("\n"), values)


# ---- what is ours
def our_words(root=ROOT):
    """(the names of our source files, every identifier in them)"""
    files, words = set(), set()
    for d in OURS:
        for at, _, names in os.walk(os.path.join(root, *d)):
            for n in names:
                if n.endswith(SOURCE):
                    files.add(n)
                    with open(os.path.join(at, n), encoding="utf-8", errors="replace") as f:
                        words.update(re.findall(r"[A-Za-z_]\w*", f.read()))
    return files, words


def is_own(name, files, words):
    """A function that stands in our own published sources. Never one that a translator made, whatever else is true of it."""
    file, _, fn = name.rpartition(";")                # a static function: "<file>;<name>"
    if TRANSLATED.search(name) or (file and file not in files):
        return False
    m = (re.match(r"\?\??[0-9_]?([A-Za-z_]\w*)@", fn) or re.match(r"([A-Za-z_]\w*)(?:@@\d+)?$", fn) or
         re.match(r"\?\?\$([A-Za-z_]\w*)@", fn) or re.match(r"\?\?R<lambda_\d+>@\?\w+\?\?([A-Za-z_]\w*)@", fn))    # a template; a lambda in a function
    return bool(m and m.group(1) in words)


def write(path, text):
    os.makedirs(os.path.dirname(os.path.abspath(path)), exist_ok=True)
    with open(path, "w", encoding="ascii", newline="\n") as f:
        f.write(text)


def short(counts):
    """5 0 0 0 7 -> "5 0*3 7" """
    out, i = [], 0
    while i < len(counts):
        j = i
        while j < len(counts) and counts[j] == counts[i]:
            j += 1
        out.append(f"{counts[i]}*{j - i}" if j - i > 2 else " ".join([str(counts[i])] * (j - i)))
        i = j
    return " ".join(out)


def own_values(kinds, words):
    """What goes behind a function's counts. A call that mostly reaches something that is not ours says nothing: its site stays empty, the
    number of sites has to be right or the compiler takes none of them."""
    out = ""
    for kind in range(len(KINDS)):
        sites, kept = kinds.get(kind, []), ""
        for i, site in enumerate(sites):
            good = [(v, c) for v, c in site if c and (is_own(v, *words) if kind == 0 else v.isdigit())]
            if good and sum(c for _, c in good) >= 0.9 * sum(c for _, c in site):
                kept += f";{i}=" + ",".join(f"{v}:{c}" for v, c in good)
        if kept:
            out += f" +{kind}/{len(sites)}{kept}"
    return out


def rest_line(recs):
    """REST: how many parts of all the others ran about how often (steps of an eighth), so that the lines for hot and cold lie where they lay"""
    steps = collections.Counter()
    for _, _, c in recs:
        for x in c:
            if x:
                e = max(0, x.bit_length() - 4)
                steps[x >> e << e] += 1
    return f"{REST} 0 " + " ".join(f"{x}*{k}" for x, k in sorted(steps.items(), reverse=True)) + "\n" if steps else ""


def export(recs, out, what, anywhere=True, words=None, values=None):
    """anywhere: False = the compiler was given the sources' full paths; then a name in an unnamed namespace holds a checksum of
    the folder and fits no other PC."""
    words, values = words or our_words(), values or {}
    total = sum(sum(c) for _, _, c in recs) or 1
    own = [r for r in recs if is_own(r[0], *words) and any(r[2])]
    here = [] if anywhere else [r for r in own if "?A0x" in r[0]]
    own = sorted(r for r in own if r not in here)
    kept = sum(sum(c) for _, _, c in own)
    names = {r[:2] for r in own}
    write(out, f"# How often the parts of our own functions run, {what} (tools/counts.py, written by tools/train.ps1 -Keep).\n"
               "# name, checksum of the control flow, counts (n*k: k times the same), where calls through pointers went and how long copies were\n"
          + rest_line([r for r in recs if r[:2] not in names]) + "".join(f"{n} {h} {short(c)}{own_values(values.get((n, h), {}), words)}\n" for n, h, c in own))
    read(out)
    print(f"{out}: {len(own)} functions, {100 * kept / total:.1f} % of everything counted, {os.path.getsize(out) / 1024:.0f} KB"
          + (f"; left out for their names: {len(here)}, {100 * sum(sum(r[2]) for r in here) / total:.1f} %" if here else ""))


def read(path, values=None):
    """[(name, checksum, [counts])]; values: a dictionary to fill, {(name, checksum): what own_values() wrote}"""
    out = []
    with open(path, encoding="ascii") as f:
        for i, s in enumerate(f, 1):
            s = s.rstrip("\r\n")
            if not s or s.startswith("#"):
                continue
            m = LINE.match(s)
            if not m or TRANSLATED.search(m.group(1) + m.group(4)):
                raise ValueError(f"{path}, line {i}: not a name of ours with its counts")
            c = []
            for x in m.group(3).split():
                v, _, k = x.partition("*")
                c += [int(v)] * int(k or 1)
            out.append((m.group(1), int(m.group(2)), c))
            if values is not None:
                values[out[-1][:2]] = m.group(4)
    return out


def values_text(s):
    """own_values() in LLVM's text form"""
    kinds = s.split()
    out = f"# Num Value Kinds:\n{len(kinds)}\n" if kinds else ""
    for k in kinds:
        head, *sites = k[1:].split(";")
        # (the name of a static function has a ";" of its own: "<file>;<name>")
        joined = []
        for x in sites:
            if re.match(r"\d+=", x):
                joined.append(x)
            else:
                joined[-1] += ";" + x
        kind, n = map(int, head.split("/"))
        at = {int(a): b.split(",") for a, _, b in (x.partition("=") for x in joined)}
        out += f"# ValueKind = {KINDS[kind]}:\n{kind}\n# NumValueSites:\n{n}\n"
        out += "".join("\n".join([str(len(at.get(i, [])))] + at.get(i, [])) + "\n" for i in range(n))
    return out


def ready(path, folder, tool):
    """The file clang reads, made from one of ours; its name changes with what is in it, so that only then our functions are
    compiled again. "" when there are none or they cannot be read: no reason to stop a build."""
    if not os.path.isfile(path):
        return ""
    with open(path, "rb") as f:
        sha = hashlib.sha256(f.read().replace(b"\r", b"")).hexdigest()[:12]
    name = os.path.splitext(os.path.basename(path))[0]
    out = os.path.join(folder, f"{name}-{sha}.profdata")
    if os.path.isfile(out):
        return out
    if not tool:
        print("  no llvm-profdata: compiled without the counts of a training run, a little slower", flush=True)
        return ""
    try:
        values = {}
        text = ":ir\n" + "\n".join(f"{n}\n# Func Hash:\n{h}\n# Num Counters:\n{len(c)}\n# Counter Values:\n"
                                   + "\n".join(map(str, c)) + "\n" + values_text(values[n, h]) for n, h, c in read(path, values))
        os.makedirs(folder, exist_ok=True)
        for f in os.listdir(folder):
            if re.fullmatch(re.escape(name) + r"-[0-9a-f]{12}\.profdata", f):
                os.remove(os.path.join(folder, f))
        tmp = os.path.join(folder, name + ".proftext")
        write(tmp, text)
        subprocess.run([tool, "merge", "-o", out + ".new", tmp], check=True, capture_output=True)
        os.replace(out + ".new", out)
        os.remove(tmp)
        return out
    except (OSError, ValueError, subprocess.CalledProcessError) as e:
        print(f"  the counts in {path} cannot be used ({e}): compiled without them", flush=True)
        return ""


def lost(said):
    """From what clang said: (functions whose counts no longer fit, the hottest of them with its counts)"""
    hits = {}
    for n, c in re.findall(r"\(hash mismatch\) (\S+) Hash = \d+ up to (\d+) count", said):
        hits[n] = max(hits.get(n, 0), int(c))
    return hits


def say_lost(said, who):
    """One line, or a change of the sources makes them slower and nobody notices"""
    top = sorted(lost(said).items(), key=lambda kv: -kv[1])
    if top:
        print(f"[{who}] {len(top)} functions changed since the training and are compiled without their counts; hottest: "
              + ", ".join(f"{n} ({c:.1e})" for n, c in top[:4]), flush=True)


# ---- the game's functions: addresses, no counts
def hot_line(recs, share=0.99):
    """the count from which on a part belongs to the few that make up this share of everything (the compiler's own rule)"""
    all_ = sorted((x for _, _, c in recs for x in c if x), reverse=True)
    left = share * sum(all_)
    for x in all_:
        left -= x
        if left <= 0:
            return x
    return 1


def places(map_file):
    """{name: place} from the linker's map of a trained library: there functions that call each other lie together"""
    out = {}
    with open(map_file, encoding="utf-8", errors="replace") as f:
        for l in f:
            m = re.match(r"^ 0001:([0-9a-f]{8})\s+(\S+)", l)
            if m:
                out.setdefault(m.group(2), int(m.group(1), 16))
    return out


def heat(recs, out, title, map_file=None):
    ppu = [(PPU.match(n).group(1), n, c) for n, _, c in recs if PPU.match(n)]
    line = hot_line(ppu)
    most = {}
    for a, n, c in ppu:                                # (both processor levels: the same name twice)
        most[a, n] = max(most.get((a, n), 0), max(c, default=0))
    at = places(map_file) if map_file else {}
    rank = lambda k: (at.get(k[1], 1 << 40), -most[k])
    hot = [a for a, n in sorted((k for k, v in most.items() if v >= line), key=rank)]
    ran = [a for a, n in sorted((k for k, v in most.items() if 0 < v < line), key=rank)]
    rows = lambda l: "".join(" ".join(l[i:i + 12]) + "\n" for i in range(0, len(l), 12))
    write(out, f"# {title}: which of the game's functions run (tools/counts.py heat). Addresses only, in the order in which they lie best;\n"
               "# tools/build_module.py puts them together in the library. What is not named here never ran in the training.\n"
               "hot\n" + rows(hot) + "ran\n" + rows(ran))
    read_heat(out)
    print(f"{out}: {len(hot)} hot, {len(ran)} that ran, {len(set(a for a, _ in most)) - len(hot) - len(ran)} that never did")


def read_heat(path):
    """{"hot": [addresses], "ran": [addresses]}"""
    out, now = {"hot": [], "ran": []}, None
    with open(path, encoding="ascii") as f:
        for i, s in enumerate(f, 1):
            for w in s.partition("#")[0].split():
                if w in out:
                    now = out[w]
                elif now is not None and HEAT.match(w):
                    now.append(w)
                else:
                    raise ValueError(f"{path}, line {i}: {w[:40]!r} is not an address")
    return out


# ---- training runs
def merge(files, out):
    """Every run weighs the same, however many pictures it drew: that follows what else the PC did. A run that never got into the
    game would make everything else look as if it never ran: such a one stops the merge."""
    tool = profdata_tool() or sys.exit("counts: no llvm-profdata in the LLVM folder")
    totals = {}
    for f in files:
        r = subprocess.run([tool, "show", f], capture_output=True, text=True, errors="replace")
        m = re.search(r"Total count: (\d+)", r.stdout)
        totals[f] = int(m.group(1)) if m and not r.returncode else 0
    most = max(totals.values(), default=0)
    bad = [f for f, n in totals.items() if n < most / 20 or not n]
    if bad or not files:
        sys.exit("counts: these runs counted next to nothing, play them again: " + ", ".join(bad))
    r = subprocess.run([tool, "merge", "-o", out] + [f"-weighted-input={max(1, round(8 * most / n))},{f}" for f, n in totals.items()])
    if r.returncode:
        sys.exit("counts: the runs could not be put together")
    print(f"{out}: " + ", ".join(f"{os.path.basename(f)} {n / 1e9:.0f} billion" for f, n in totals.items()))


def compare(a, b):
    """Would counts of a help what b plays? Of the work b does: how much lies in functions that never ran in a (compiled as if they
    did not matter), and how much in functions hot in both. By whose code."""
    words = our_words()
    A, B = load(a), load(b)
    ran = collections.Counter()
    for n, _, c in A:
        ran[n] = max(ran[n], max(c, default=0))
    line = hot_line(A)
    total = sum(sum(c) for _, _, c in B) or 1
    for what, pick in (("our own functions", lambda n: is_own(n, *words)), ("the game's functions", lambda n: PPU.match(n) is not None)):
        r = [(n, sum(c)) for n, _, c in B if pick(n)]
        t = sum(s for _, s in r) or 1
        never = sum(s for n, s in r if not ran[n])
        both = sum(s for n, s in r if ran[n] >= line)
        print(f"{what}: {100 * t / total:.1f} % of what {os.path.basename(b)} does; of that {100 * both / t:.1f} % in functions hot in "
              f"{os.path.basename(a)} too, {100 * never / t:.1f} % ({sum(1 for n, s in r if s and not ran[n])} functions) in functions that never ran there")


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("what", choices=("merge", "library", "engine", "heat", "compare"))
    ap.add_argument("files", nargs="*")
    ap.add_argument("--from", dest="src")
    ap.add_argument("--out")
    ap.add_argument("--map")
    ap.add_argument("--title", default="BCUS98119")
    a = ap.parse_intermixed_args()
    values = {}
    if a.what == "merge":
        merge(a.files, a.out or ap.error("--out"))
    elif a.what == "compare":
        compare(*a.files)
    elif not a.src:
        ap.error("--from <file>.profdata")
    elif a.what == "library":
        export(load(a.src, values), a.out or LIBRARY, "in the game library", values=values)
    elif a.what == "engine":
        export(load(a.src, values), a.out or ENGINE, "in the engine", anywhere=False, values=values)
    else:
        heat(load(a.src), a.out or heat_file(a.title), a.title, a.map)


if __name__ == "__main__":
    main()
