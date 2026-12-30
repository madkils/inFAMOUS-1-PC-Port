"""Every order of steps of PS3_COH_QUICK (spu_coherency.c, s_want), in small: can a reservation stay although its line was stored into?

    python model_coh_quick.py            the code as it is, then each fault, which has to be found

The processor's rule is x86's: each thread has a queue of stores the others do not see yet; loads look into the own queue first; swaps and
fences wait until it is empty. All orders of a few threads are tried, not a sample. Lines 1 and 2 share a stripe and a flag."""
import sys

MANY = 9
def V(x, r): return x(r) if callable(x) else x

def writer(ln, mine=0, slot=None, slots=(), fault=""):
    """a store into line ln the long way; mine: the thread's own id in the flag, slot: its own reservation, which stays"""
    p = [("lock",), ("ld", "q", "seq")]
    odd = ("st", "seq", lambda r: r["q"] + 1)
    if fault != "seq never odd": p.append(odd)
    p.append(("add", f"L{ln}"))                                  # the store itself (the lock is held: a load and a store)
    if fault != "store without fence": p.append(("fence",))
    p += [("ld", "t", "want"), ("br", lambda r: r["t"] == 0 or (mine and r["t"] == mine), "out")]
    if fault != "walk, then clear": p.append(("xchg", "_", "want", 0))
    p.append(("set", "left", 0))
    for i in slots:
        p.append(("ld", "v", f"r{i}"))
        p.append(("br", lambda r: r["v"] == 0, f"n{i}"))
        own = i == slot
        if own: p.append(("set", "left", lambda r: r["left"] if fault == "own forgotten" else 1))
        else:
            p.append(("br", lambda r: r["v"] == ln, f"b{i}"))
            p.append(("set", "left", lambda r: r["left"] if fault == "other lines forgotten" else 1))
            p.append(("br", lambda r: True, f"n{i}"))
            p.append(("label", f"b{i}"))
            p.append(("cas", "ok", f"r{i}", ln, 0))
        p.append(("label", f"n{i}"))
    if fault == "walk, then clear": p.append(("xchg", "_", "want", 0))
    p += [("br", lambda r: not r["left"], "out"), ("st", "want", MANY), ("label", "out"),
          ("st", "seq", lambda r: r["q"] + 2), ("st", "lock", 0)]
    return p

def look(ln, slot):
    """the store-conditional: with the stripe held, a reservation still there means the line is as it was read"""
    return [("lock",), ("ld", "v", f"r{slot}"), ("ld", "x", f"L{ln}"),
            ("must", lambda r: not (r["v"] == ln and r["x"] != r["a"])), ("xchg", "_", f"r{slot}", 0), ("st", "lock", 0)]

def lwarx(ln, slot, me, fault=""):
    flag = [("ld", "t", "want"), ("br", lambda r: r["t"] in (me, MANY), "set"), ("br", lambda r: r["t"] != 0, "many"),
            ("cas", "ok", "want", 0, me), ("br", lambda r: r["ok"], "set"),
            ("label", "many")] + ([] if fault == "second one says nothing" else [("xchg", "_", "want", MANY)]) + [("label", "set")]
    pub = [("xchg", "_", f"r{slot}", ln)]
    if fault == "publish without fence": pub = [("st", f"r{slot}", ln)]
    return (flag + pub if fault == "flag, then publish" else pub + flag) + [("ld", "a", f"L{ln}")] + look(ln, slot)

def getllar(ln, slot, fault=""):
    p = [("label", "again"), ("ld", "q", "seq"), ("br", lambda r: r["q"] & 1, "again"), ("fence",), ("ld", "a", f"L{ln}"), ("st", f"r{slot}", ln)]
    if fault not in ("spu without fence", "spu without fence and second look"): p.append(("fence",))
    p += [("ld", "t", "want"), ("br", lambda r: r["t"] == MANY, "set")]
    if fault != "spu sets no flag": p.append(("xchg", "_", "want", MANY))
    p.append(("label", "set"))
    if fault not in ("spu without second look", "spu without fence and second look"):
        p += [("fence",), ("ld", "s", "seq"), ("br", lambda r: r["s"] == r["q"], "done"), ("ld", "v", f"r{slot}"), ("br", lambda r: r["v"] != 0, "again"), ("label", "done")]
    return p + look(ln, slot)

def drop(slot): return [("xchg", "_", f"r{slot}", 0)]

def run(threads, start):
    progs, labels = [], []
    for t in threads:
        lab, out = {}, []
        for op in t:
            if op[0] == "label": lab[op[1]] = len(out)
            else: out.append(op)
        progs.append(out); labels.append(lab)
    names = sorted({"seq", "lock", "want", "L1", "L2", "r0", "r1", "r2"} | set(start))
    at = {n: i for i, n in enumerate(names)}
    first = (tuple(start.get(n, 0) for n in names), tuple((0, (), ()) for _ in progs))
    seen, todo = {first}, [first]
    while todo:
        mem, ths = todo.pop()
        def go(i, mem2, th):
            n = (mem2, ths[:i] + (th,) + ths[i + 1:])
            if n not in seen: seen.add(n); todo.append(n)
        for i, (pc, regs, buf) in enumerate(ths):
            if buf:                                              # the oldest store in the queue becomes visible
                a, v = buf[0]
                go(i, mem[:a] + (v,) + mem[a + 1:], (pc, regs, buf[1:]))
            if pc >= len(progs[i]): continue
            op, r = progs[i][pc], dict(regs)
            def see(a):
                for b, v in reversed(buf):
                    if b == a: return v
                return mem[a]
            def done(mem2=mem, buf2=buf, pc2=pc + 1): go(i, mem2, (pc2, tuple(sorted(r.items())), buf2))
            def put(a, v): return mem[:a] + (v,) + mem[a + 1:]
            k = op[0]
            if k == "ld": r[op[1]] = see(at[op[2]]); done()
            elif k == "st": done(buf2=buf + ((at[op[1]], V(op[2], r)),))
            elif k == "add": a = at[op[1]]; done(buf2=buf + ((a, see(a) + 1),))
            elif k == "set": r[op[1]] = V(op[2], r); done()
            elif k == "br": done(pc2=labels[i][op[2]] if op[1](r) else pc + 1)
            elif k == "must":
                if not op[1](r): return len(seen), False
                done()
            elif buf: continue                                   # the rest waits for an empty queue
            elif k == "fence": done()
            elif k == "lock":
                if mem[at["lock"]] == 0: done(mem2=put(at["lock"], 1))
            elif k == "xchg": a = at[op[2]]; r[op[1]] = mem[a]; done(mem2=put(a, V(op[3], r)))
            elif k == "cas":
                a = at[op[2]]; r[op[1]] = int(mem[a] == op[3]); done(mem2=put(a, op[4]) if mem[a] == op[3] else mem)
    return len(seen), True

def cases(f=""):
    s2, s3 = (0, 1), (0, 1, 2)
    w = lambda ln, **k: writer(ln, slots=k.pop("slots", s2), fault=f, **k)
    yield "a lwarx, two stores into its line", [lwarx(1, 0, 1, f), w(1), w(1)], {}
    yield "a lwarx, a store into its line, one into the other line", [lwarx(1, 0, 1, f), w(1), w(2)], {}
    yield "the same, the flag set for nothing", [lwarx(1, 0, 1, f), w(1), w(2)], {"want": MANY}
    yield "two lwarx on two lines, a store into one", [lwarx(1, 0, 1, f), lwarx(2, 1, 2, f), w(1)], {}
    yield "two lwarx on one line, a store", [lwarx(1, 0, 1, f), lwarx(1, 1, 2, f), w(1)], {}
    yield "an SPU, two stores into its line", [getllar(1, 0, f), w(1), w(1)], {}
    yield "an SPU, a store into its line, one into the other line", [getllar(1, 0, f), w(1), w(2)], {"want": MANY}
    yield "an SPU and a lwarx, a store", [getllar(1, 0, f), lwarx(2, 1, 2, f), w(1)], {}
    yield "a lwarx whose thread then stores into both lines, a foreign store", [lwarx(1, 0, 1, f)[:-6] + w(2, mine=1, slot=0) + look(1, 0), w(1)], {}
    yield "the same, the flag set for nothing", [lwarx(1, 0, 1, f)[:-6] + w(2, mine=1, slot=0) + look(1, 0), w(1)], {"want": MANY}
    yield "a lwarx, a thread that stores under its own flag, one more store", [lwarx(1, 0, 1, f), lwarx(2, 1, 2, f)[:-6] + drop(1) + w(1, mine=2, slot=1), w(2)], {}

def rename(threads):
    """one program after another in a thread: labels have to differ"""
    out = []
    for t in threads:
        seen, n, new = {}, 0, []
        for op in reversed(t):                                   # a branch goes to the next label of its name ("again" goes back)
            if op[0] == "label": n += 1; seen[op[1]] = f"{op[1]}#{n}"; new.append(("label", seen[op[1]]))
            elif op[0] == "br" and op[2] != "again": new.append((op[0], op[1], seen[op[2]]))
            elif op[0] == "br": new.append(op)
            else: new.append(op)
        new.reverse()
        out.append([("label", "again") if op[0] == "label" and op[1].startswith("again#") else op for op in new])
    return out

NEEDED = ["store without fence", "walk, then clear", "own forgotten", "other lines forgotten", "publish without fence", "flag, then publish",
          "second one says nothing", "spu sets no flag", "spu without second look", "spu without fence and second look"]
if __name__ == "__main__":
    bad = 0
    for name, threads, start in cases():
        n, ok = run(rename(threads), start)
        bad += not ok
        print(f"{'ok   ' if ok else 'WRONG'} {n:8} states  {name}", flush=True)
    for f in NEEDED + ["spu without fence"]:
        hit = next((name for name, threads, start in cases(f) if not run(rename(threads), start)[1]), None)
        if f in NEEDED: bad += hit is None
        print(f"fault '{f}': " + (f"found ({hit})" if hit else "NOT FOUND" if f in NEEDED else "changes nothing: the second look has a fence of its own"), flush=True)
    sys.exit(bad != 0)
