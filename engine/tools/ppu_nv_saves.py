"""ppu_nv_saves.py -- a lifted function's callee-saves without the guest stack.

Used by ppu_nv_dirty.rewrite_function (PPU_NV_SAVES=1, PPU_FRAME_BARE=1), on a body whose
registers are still spelt ctx->gpr[N], before they become locals.

A compiled PPC function stores every non-volatile register it uses into its frame and loads it
back before it returns. In the lift those stores each go through the byte swap and the page map,
and what they keep is already kept: r14-r31 come back from a snapshot of the register file made
at entry (PPULifter._callee_saves). elide() takes a save out where nothing can see its slot:

  the registers  r14-r31, f14-f31, v20-v31, cr2-cr4. Restores that still read the slot (the last
      three kinds, and the r14-r31 the lifter did not pair) become a snapshot too (`ctx->fpr[31] = _cs_f31;`).
  PPU_FRAME_BARE  the link register's save (8 + 8 above the frame), the stdu's back chain, and
      r2's save before an indirect call (its reload is a constant in a one-module program).

Why the function computes the same without the store: a slot is written once, in the straight
line at the function's entry, before the register is assigned, so it holds the register's value
at entry for as long as nothing else writes it; the snapshot holds the same value. It is taken out only if

  * every change of r1 in the body is a constant one, so that every access through r1 has a known
    offset from the r1 of the entry, and none but the save and its restores touches the slot
    (an r1-relative access with an index that is not a known constant, a frame pointer or an
    alloca: the function keeps its saves), nor is an address inside the slot taken;
  * on every path from the save to a jump into another function (a tail jump, the end of the
    body, a jump through CTR: the target may be another part of this very function, with the
    epilogue in it) the register has been restored first;
  * the register is unchanged, or restored, at every return.

The scratch register that carried a CR word to or from its slot goes with it where nothing in the body
reads it before the next call or return: no callee and no caller may expect a value in r0, r11 or r12
there. On the way into other code by a jump it counts as read.

What differs is memory below the stack pointer of whoever called, and in the live frame the bytes
of the slot itself: only a reader of someone else's frame could see them. For the registers that
is nobody. The back chain and the saved LR are what stack walkers read (the engine's thread dump
and crash report: they stop at the first implausible link), which is why those have their own switch.
The game's own reader of all of them is the C++ runtime's unwinder, for a thrown exception, which no lift
carries: the handler's frame would be a host frame that is still in the middle of its call.
A callee never restores LR for its caller's sake either: `ctx->lr = ...` before a return is dropped
(every call site sets it anew, and a function reads it only at its entry, for its own save).
"""
import re

RE_HAVE = re.compile(r"uint64_t _cs_(\d+) = ctx->gpr\[\1\];$")
RE_LABEL = re.compile(r"(loc_[0-9A-Fa-f]{8}):")
RE_GOTO = re.compile(r"\bgoto (loc_[0-9A-Fa-f]{8});")
RE_STOP = re.compile(r"\bgoto\b|\breturn\b|^if\b|^switch\b|^for\b|^while\b|^do\b|\w*func_[0-9A-Fa-f]+\(ctx\)|"
                     r"ps3_indirect_call|ps3_hle_call|lv2_syscall|g_trampoline_fn|^loc_")
RE_CALL = re.compile(r"\w*func_[0-9A-Fa-f]+\(ctx\)|ps3_indirect_call\(ctx\)|ps3_hle_call\(|lv2_syscall\(ctx\)")
RE_NOFALL = re.compile(r"(?:goto\b|return;|\{ g_trampoline_fn = |\{ \w*func_[0-9A-Fa-f]+\(ctx\); DRAIN_TRAMPOLINE\(ctx\); goto )")
RE_SP_ADJ = re.compile(r"ctx->gpr\[1\] \+= (-0x[0-9A-Fa-f]+|-\d+);")
RE_SP_POP = re.compile(r"ctx->gpr\[1\] = ctx->gpr\[1\] \+ \(int64_t\)\((-?(?:0x[0-9A-Fa-f]+|\d+))\);$")
_OFF = r"(-?(?:0x[0-9A-Fa-f]+|\d+))"
RE_ACC = re.compile(r"vm_(read|write)(8|16|32|64)\(ctx->gpr\[1\] \+ " + _OFF + r"(?=[,)])")
RE_IDX = re.compile(r"\(?\((?:ctx->gpr\[1\] \+ ctx->gpr\[(\d+)\]|ctx->gpr\[(\d+)\] \+ ctx->gpr\[1\])\)\)?")
RE_ADDR = re.compile(r"ctx->gpr\[\d+\] = ctx->gpr\[1\] \+ \(int64_t\)\(" + _OFF + r"\);$")
RE_CONST = re.compile(r"ctx->gpr\[(\d+)\] = \(int64_t\)\(int32_t\)\(" + _OFF + r"\);$")
RE_GDEF = re.compile(r"ctx->gpr\[(\d+)\]\s*(?:=(?!=)|[-+*/%&|^]=|<<=|>>=|\+\+|--)|(?:\+\+|--|&)ctx->gpr\[(\d+)\]")

RE_STDU = re.compile(r"vm_write64\(ctx->gpr\[1\] \+ (-0x[0-9A-Fa-f]+|-\d+), ctx->gpr\[1\]\); ctx->gpr\[1\] \+= \1;$")
RE_SAVE_G = re.compile(r"vm_write64\(ctx->gpr\[1\] \+ " + _OFF + r", ctx->gpr\[(\d+)\]\);$")
RE_SAVE_W = re.compile(r"vm_write32\(ctx->gpr\[1\] \+ " + _OFF + r", ctx->gpr\[(\d+)\]\);$")
RE_SAVE_F = re.compile(r"\{ uint64_t tmp; memcpy\(&tmp, &ctx->fpr\[(\d+)\], 8\); vm_write64\(ctx->gpr\[1\] \+ " + _OFF + r", tmp\); \}$")
RE_SAVE_V = re.compile(r"\{ uint64_t ea = \(\((?:ctx->gpr\[1\] \+ ctx->gpr\[(\d+)\]|ctx->gpr\[(\d+)\] \+ ctx->gpr\[1\])\)\) & ~0xFULL; "
                       r"vm_raw_st16\(ea, &ctx->vr\[(\d+)\]\); \}$")
RE_REST_G = re.compile(r"ctx->gpr\[(\d+)\] = _cs_(\d+);$")
RE_REST_F = re.compile(r"\{ uint64_t tmp = vm_read64\(ctx->gpr\[1\] \+ " + _OFF + r"\); memcpy\(&ctx->fpr\[(\d+)\], &tmp, 8\); \}$")
RE_REST_V = re.compile(r"\{ uint64_t ea = \(\((?:ctx->gpr\[1\] \+ ctx->gpr\[(\d+)\]|ctx->gpr\[(\d+)\] \+ ctx->gpr\[1\])\)\) & ~0xFULL; "
                       r"vm_raw_ld16\(&ctx->vr\[(\d+)\], ea\); \}$")
RE_LOAD = re.compile(r"ctx->gpr\[(\d+)\] = vm_read(32|64)\(ctx->gpr\[1\] \+ " + _OFF + r"\);$")
RE_CR_TAKE = re.compile(r"\{ ctx->crf\[(\d)\] = \(\(uint32_t\)ctx->gpr\[(\d+)\] >> (\d+)\) & 0xFu; \}$")
RE_LR_SET = re.compile(r"ctx->lr = ctx->gpr\[(\d+)\];$")

# a register's snapshot, and its restore from it
SNAP = {"g": ("uint64_t _cs_%d = ctx->gpr[%d];", "ctx->gpr[%d] = _cs_%d;"),
        "f": ("double _cs_f%d = ctx->fpr[%d];", "ctx->fpr[%d] = _cs_f%d;"),
        "v": ("ppu_vr _cs_v%d = ctx->vr[%d];", "ctx->vr[%d] = _cs_v%d;")}


class _Keep(Exception):
    """The function's frame cannot be followed: it keeps every save."""


def _num(s):
    return int(s, 0)


def _parse(s):
    """(goto targets, exits by a plain return?, leaves for other code?, falls through?) of a line"""
    targets = RE_GOTO.findall(s) if "goto" in s else ()
    ret = "return" in s
    leaves = ret and ("g_trampoline_fn" in s or RE_CALL.search(s) is not None)
    if s.startswith("switch "):
        if not s.endswith("return;"):
            raise _Keep("a switch over several lines")
        return targets, False, True, False
    return targets, ret and not leaves, leaves, not RE_NOFALL.match(s)


def elide(lines, defs, cr_word, bare=False, stats=None, saved=None):
    """The body without the saves nothing can see (the module's text says which).

    lines    the body, `uint64_t _cs_N = ...` first, CR as its fields (ctx->crf[N]) or whole
    defs     line -> the registers ("g", N) ("f", N) ("v", N) ("c", N) it may assign
    cr_word  the right-hand side an mfcr has here (ppu_nv_dirty.CR_PACK), None where CR is whole
    bare     PPU_FRAME_BARE
    saved    (a set) gets the registers the function saves in its own frame at its entry, taken out or not"""
    first = 0
    while first < len(lines) and lines[first].strip().startswith("uint64_t _cs_"):
        if "vm_read" in lines[first]:
            return lines                    # another function's tail: its saves are not here
        first += 1
    if not any("ctx->gpr[1] + " in l for l in lines[first:]):
        return lines
    return _elide(lines, first, defs, cr_word, bare, stats, saved)


def _walk(text, first):
    """(label -> line, line -> _parse, line -> the lines that may follow it if not just the next,
    r1 - the entry's r1 before each line: None where not reached)"""
    n = len(text)
    labels = {}
    flow = [None] * n
    for li in range(first, n):
        s = text[li]
        m = RE_LABEL.match(s) if s.startswith("loc_") else None
        if m:
            labels[m.group(1)] = li
            s = s[m.end():].strip()
        if s and ("goto" in s or "return" in s or s.startswith("switch ")):
            flow[li] = _parse(s)
    succ = {}
    for li, f in enumerate(flow):
        if f is None:
            continue
        try:
            t = [labels[x] for x in f[0]]
        except KeyError:
            raise _Keep("a goto to a label outside the function")
        succ[li] = t + [li + 1] if f[3] else t
    at = [None] * (n + 1)                   # r1 - the entry's r1, before each line (None: not reached)
    at[first] = 0
    work = [first]
    while work:
        li = work.pop()
        while li < n:
            d, s = at[li], text[li]
            if "ctx->gpr[1]" in s:
                m = RE_SP_ADJ.search(s) or RE_SP_POP.match(s)
                if m:
                    d += _num(m.group(1))
                elif any(k == ("g", 1) for k in _gdefs(s)):
                    raise _Keep("r1 set some other way")
            nx = succ.get(li)
            if nx is None:
                nx = (li + 1,)
            go = None
            for x in nx:
                if at[x] is None:
                    at[x] = d
                    if x == li + 1:
                        go = x
                    else:
                        work.append(x)
                elif at[x] != d:
                    raise _Keep("r1 differs between two paths")
            if go is None:
                break
            li = go
    return labels, flow, succ, at


def _count(stats, why):
    if stats is not None:
        d = stats.setdefault("saves_kept", {})
        d[why] = d.get(why, 0) + 1


def pad_(s):
    return "    " + s


def _elide(lines, first, defs, cr_word, bare, stats, saved):
    n = len(lines)
    text = [l.strip() for l in lines]
    slots = {}                              # what is saved -> (offset from the entry's r1, size, line)
    twice = set()

    def save(key, e, size, li):
        if key in slots or key in twice:
            twice.add(key)
            slots.pop(key, None)
        else:
            slots[key] = (e, size, li)

    # ---- the straight line at the entry: the saves
    disp, consts, holds, assigned, lr_set, mfcr = 0, {}, {}, set(), False, None
    aimed, again = None, False              # `again`: past a label that the body jumps back to
    for li in range(first, n):
        s = text[li]
        if s.startswith("loc_") and s.endswith(":"):
            if aimed is None:
                aimed = {x for t in text if "goto" in t for x in RE_GOTO.findall(t)}
            again |= s[:-1] in aimed
            continue
        if RE_STOP.search(s):
            break
        m = RE_STDU.match(s)
        if m:
            disp += _num(m.group(1))
            save("chain", disp, 8, li)
            continue
        m = RE_SAVE_G.match(s)
        if m:
            r = int(m.group(2))
            if r >= 14 and ("g", r) not in assigned:
                save(("g", r), disp + _num(m.group(1)), 8, li)
            elif holds.get(r) == "lr":
                save("lr", disp + _num(m.group(1)), 8, li)
            continue
        m = RE_SAVE_W.match(s)
        if m:
            if holds.get(int(m.group(2))) == "cr":
                save("cr", disp + _num(m.group(1)), 4, li)
            continue
        m = RE_SAVE_F.match(s)
        if m:
            r = int(m.group(1))
            if r >= 14 and ("f", r) not in assigned:
                save(("f", r), disp + _num(m.group(2)), 8, li)
            continue
        m = RE_SAVE_V.match(s)
        if m:
            r, c = int(m.group(3)), consts.get(int(m.group(1) or m.group(2)))
            if r >= 20 and c is not None and ("v", r) not in assigned:
                save(("v", r), (disp + c) & ~15, 16, li)
            continue
        assigned |= defs(lines[li])
        lr_set |= "ctx->lr = " in s
        if RE_SP_ADJ.search(s) or RE_SP_POP.match(s):
            break                           # (the frame made some other way)
        for a, b in RE_GDEF.findall(s):
            r = int(a or b)
            consts.pop(r, None)
            holds.pop(r, None)
        m = RE_CONST.match(s)
        if m:
            consts[int(m.group(1))] = _num(m.group(2))
        elif s.startswith("ctx->gpr["):
            r, _, rhs = s.partition(" = ")
            if again:
                pass
            elif rhs == "ctx->lr;" and not lr_set:
                holds[int(r[9:-1])] = "lr"
            elif cr_word is not None and rhs == cr_word + ";" and not any(k[0] == "c" and 2 <= k[1] <= 4 for k in assigned):
                holds[int(r[9:-1])] = "cr"
                mfcr = li
    if saved is not None:
        saved.update(k for k, v in slots.items() if isinstance(k, tuple) and v[0] < 0)
    chain = slots.get("chain")
    if not bare:
        slots.pop("chain", None)
        slots.pop("lr", None)
    toc_saves = {li for li in range(first, n) if text[li] == "vm_write64(ctx->gpr[1] + 0x28, ctx->gpr[2]);"} if bare else set()
    if not slots and not toc_saves:
        return lines
    have = {("g", int(m.group(1))) for m in map(RE_HAVE.match, text[:first]) if m}
    new = {}                                # line -> its new text (None: gone)

    def from_snapshot(k):
        """The save stays, and stores the snapshot: what the file held at entry, so that the
        caller has no need to write the register back for it."""
        li, kind, r = slots[k][2], k[0], k[1]
        name = "_cs_%s%d" % ("" if kind == "g" else kind, r)
        old = "ctx->%s[%d]" % ({"g": "gpr", "f": "fpr", "v": "vr"}[kind], r)
        new[li] = text[li].replace(old, name)

    try:
        labels, flow, succ, at = _walk(text, first)
    except _Keep as e:
        _count(stats, str(e))
        for k in slots:
            if k in have and not again:
                from_snapshot(k)
        return [pad_(new[li]) if li in new else l for li, l in enumerate(lines)]
    reached = [li for li in range(first, n) if at[li] is not None]

    # ---- every access through r1
    all_const = {}

    def index(li, r):
        """The values the index register r may have at line li, or None."""
        for j in range(li - 1, first - 1, -1):
            s = text[j]
            if s.startswith("loc_") or flow[j] is not None and not flow[j][3]:
                break
            if "ctx->gpr[%d]" % r in s and ("g", r) in _gdefs(s):
                m = RE_CONST.match(s)
                return (_num(m.group(2)),) if m else None
        if r not in all_const:
            vals = set()
            for j in reached:
                s = text[j]
                if "ctx->gpr[%d]" % r in s and ("g", r) in _gdefs(s) and not RE_REST_G.match(s):
                    m = RE_CONST.match(s)
                    if not m:
                        vals = None
                        break
                    vals.add(_num(m.group(2)))
            all_const[r] = tuple(vals) if vals else None
        return all_const[r]

    wild = None                             # an access that may be anywhere in the frame
    acc = []                                # (line, offset from the entry's r1, size)
    taken = []
    for li in reached:
        s = text[li]
        if "ctx->gpr[1]" not in s:
            continue
        d, rest = at[li], s
        if RE_SP_POP.match(s):
            continue
        for m in RE_ACC.finditer(s):
            acc.append((li, d + _num(m.group(3)), int(m.group(2)) // 8))
        rest = RE_ACC.sub("", rest)
        m = RE_ADDR.match(rest)
        if m:
            taken.append(d + _num(m.group(1)))
            continue
        if RE_STDU.match(s):
            continue
        if rest.startswith("{ uint64_t ea = (") and "ctx->gpr[1] = " not in rest:
            m = RE_IDX.search(rest)
            if m:
                vals = index(li, int(m.group(1) or m.group(2)))
                if vals is None:
                    wild = wild or "an access through r1 and an index"
                    continue
                acc.extend((li, (d + c) & ~15, 32 if c & 15 else 16) for c in vals)
                rest = RE_IDX.sub("", rest)
        if "ctx->gpr[1]" in rest:
            wild = wild or "r1 used some other way"

    if chain and any(li != chain[2] and a < chain[0] + 8 and a + z > chain[0] for li, a, z in acc):
        wild = wild or "the back chain is read"     # and the frame through it

    # ---- the restores of each slot
    restores = {k: [] for k in slots}       # what is saved -> [line]
    takes = {}
    for li in reached:
        s = text[li]
        if "_cs_" in s:
            m = RE_REST_G.match(s)
            if m and ("g", int(m.group(1))) in slots:
                restores["g", int(m.group(1))].append(li)
            continue
        if "ctx->gpr[1]" not in s:
            continue
        d = at[li]
        m = RE_REST_F.match(s)
        if m:
            k = ("f", int(m.group(2)))
            if k in slots and slots[k][0] == d + _num(m.group(1)):
                restores[k].append(li)
            continue
        m = RE_REST_V.match(s)
        if m:
            k = ("v", int(m.group(3)))
            if k in slots:
                vals = index(li, int(m.group(1) or m.group(2)))
                if vals and len(vals) == 1 and (d + vals[0]) & ~15 == slots[k][0]:
                    restores[k].append(li)
            continue
        m = RE_LOAD.match(s)
        if not m:
            continue
        r, e = int(m.group(1)), d + _num(m.group(3))
        k = ("g", r)
        if k in slots and k not in have and m.group(2) == "64" and e == slots[k][0]:
            restores[k].append(li)
            continue
        if "lr" in slots and m.group(2) == "64" and e == slots["lr"][0]:
            restores["lr"].append(li)
        elif "cr" in slots and m.group(2) == "32" and e == slots["cr"][0]:
            # the word may only go into the fields, in the straight line down to the return
            tok, got = "ctx->gpr[%d]" % r, []
            for j in range(li + 1, n):
                t = text[j]
                m = RE_CR_TAKE.match(t)
                if m and int(m.group(2)) == r and int(m.group(3)) == 28 - 4 * int(m.group(1)) and m.group(1) in "234":
                    got.append((j, int(m.group(1))))
                elif t == "return;" or t.startswith(tok + " = ") and tok not in t[len(tok):]:
                    restores["cr"].append(li)
                    takes[li] = got
                    break
                elif tok in t or t.startswith("loc_") or flow[j] is not None and not t.startswith("if "):
                    break

    # ---- the slots nothing else touches
    def alone(key):
        e, size, li0 = slots[key]
        ok = set(restores[key])
        ok.add(li0)
        return (all(li in ok or a >= e + size or a + z <= e for li, a, z in acc)
                and not any(e <= t < e + size for t in taken))

    head = []

    def snapshot(k):
        head.append(SNAP[k[0]][0] % (k[1], k[1]))
        for j in restores[k]:
            new[j] = SNAP[k[0]][1] % (k[1], k[1])

    def keep(k):
        """Register k's save stays."""
        if k not in have:
            if k[0] not in SNAP or not restores[k]:
                return                      # (its value may be data here: the tail of a split function)
            snapshot(k)
        from_snapshot(k)

    shared = {k for k in slots if not alone(k)}
    if wild:
        _count(stats, wild)
        toc_saves = set()
    if toc_saves:
        toc_at = {at[li] + 0x28 for li in toc_saves if at[li] is not None}
        if any(li not in toc_saves and a < t + 8 and a + z > t for t in toc_at for li, a, z in acc) or \
           any(t <= x < t + 8 for t in toc_at for x in taken):
            toc_saves = set()

    # ---- at the save: unchanged (the body may come back to its start); at a return: put back;
    # at a way into other code: put back, and the slot not needed any more
    keys = [k for k in slots if k not in ("chain",)]
    bit = {k: 1 << i for i, k in enumerate(keys)}
    live = {slots[k][2]: 0 for k in keys}   # line -> saves made there
    for k in keys:
        live[slots[k][2]] |= bit[k]
    back = {}                               # line -> restored there
    for k in keys:
        for li in restores[k]:
            for j in ([t for t, _f in takes[li]] if k == "cr" else ()):
                back.setdefault(j, 0)
            back[li] = back.get(li, 0) | bit[k]
    reg_bits = {}
    for k in keys:
        if k == "cr":
            for f in (2, 3, 4):
                reg_bits["c", f] = bit[k]
        elif k != "lr":
            reg_bits[k] = bit[k]
    cr_fields = {f for li in restores.get("cr", ()) for _j, f in takes[li]} if "cr" in bit else set()
    inn = {first: (0, 0)}                   # (slots in use, registers changed) where paths begin or meet
    heads = {first} | set(labels.values()) | {x for v in succ.values() for x in v}
    bad = resaved = 0
    unpopped = False
    work = [first]
    while work:
        li = work.pop()
        sl, dirty = inn[li]
        while True:
            if li >= n:                     # the end of the body: on into another function
                bad |= sl | dirty
                unpopped |= at[n] is not None and at[n] != 0
                break
            s = text[li]
            f = flow[li]
            calls = RE_CALL.search(s) if "(ctx" in s or "ps3_hle_call" in s else None
            if f is not None and f[2] or calls and li + 1 < n and text[li + 1].startswith("return;"):
                bad |= sl | dirty
                unpopped |= at[li] != 0
            if f is not None and f[1]:
                bad |= dirty
            if li in live:
                resaved |= dirty & live[li]
                sl |= live[li]
            b = back.get(li)
            if b is not None:
                sl &= ~b
                dirty &= ~b
            elif reg_bits:
                for k in defs(lines[li]):
                    if k in reg_bits:
                        dirty |= reg_bits[k]
            nx = succ.get(li)
            if nx is None:
                nx = (li + 1,)
            cont = False
            for x in nx:
                if x not in heads:
                    cont = True
                    continue
                old = inn.get(x)
                new_in = (sl, dirty) if old is None else (old[0] | sl, old[1] | dirty)
                if new_in != old:
                    inn[x] = new_in
                    if x not in work:
                        work.append(x)
            if not cont:
                break
            li += 1
    for k in list(slots):
        b = bit.get(k, 0)
        if resaved & b or k in shared:      # (a shared slot may be read as data: the save is a read)
            del slots[k]
        elif wild or bad & b:
            keep(k)
            del slots[k]
    if "cr" in slots:
        # a field assigned but not among those taken back at every restore: not the pattern
        changed = {k[1] for li in reached if li not in back for k in defs(lines[li]) if k[0] == "c" and k[1] in (2, 3, 4)}
        if any({f for _j, f in takes[li]} != cr_fields for li in restores["cr"]) or changed - cr_fields or not restores["cr"]:
            del slots["cr"]
    if unpopped:
        slots.pop("chain", None)
        toc_saves = set()
    if not slots and not toc_saves and not new:
        return lines

    # ---- the new body
    count = {}
    for k in slots:
        _e, _size, li = slots[k]
        kind = k if isinstance(k, str) else k[0]
        count[kind] = count.get(kind, 0) + 1
        if k == "chain":
            new[li] = "ctx->gpr[1] += %s;" % RE_STDU.match(text[li]).group(1)
            continue
        new[li] = None
        if k == "lr":
            head.append("uint64_t _cs_lr = ctx->lr;")
            for j in restores[k]:
                new[j] = "ctx->gpr[%s] = _cs_lr;" % RE_LOAD.match(text[j]).group(1)
        elif k == "cr":
            for f in sorted(cr_fields):
                head.append("uint32_t _cs_c%d = (ctx->cr >> %d) & 0xFu;" % (f, 28 - 4 * f))
            for j in restores[k]:
                new[j] = None
                for t, f in takes[j]:
                    new[t] = "ctx->crf[%d] = _cs_c%d;" % (f, f)
            # the mfcr, if its word went nowhere but into the slot
            tok = text[mfcr].partition(" = ")[0]
            seen, work = {mfcr}, [mfcr + 1]
            while work:
                j = work.pop()
                if j in seen:
                    continue
                if j >= n or flow[j] is not None and flow[j][2]:
                    break                   # on into other code: it may read the word
                seen.add(j)
                s = text[j]
                if tok in s and j not in new:
                    if s.startswith(tok + " = ") and tok not in s[len(tok):]:
                        continue            # rX gets something else
                    break
                if RE_CALL.search(s) and not s.startswith("if "):
                    continue                # a scratch register: gone after a call
                work.extend(succ.get(j, (j + 1,)))
            else:
                new[mfcr] = None
        elif k not in have:
            snapshot(k)
    for li in toc_saves:
        new[li] = None
    if toc_saves:
        count["toc"] = len(toc_saves)
    if "lr" in slots:                       # LR put back only for a return: nobody reads it
        for li in reached:
            if RE_LR_SET.match(text[li]) and li not in new:
                for j in range(li + 1, n):
                    s = text[j]
                    if s == "return;":
                        new[li] = None
                        break
                    if RE_STOP.search(s) or "ctx->lr" in s:
                        break
    if stats is not None:
        d = stats.setdefault("saves_gone", {})
        for k, v in count.items():
            d[k] = d.get(k, 0) + v
    out = lines[:first] + [pad_(h) for h in head]
    for li in range(first, n):
        if li in new:
            if new[li] is not None:
                out.append(pad_(new[li]))
        else:
            out.append(lines[li])
    return out


_GDEFS: dict = {}


def _gdefs(s):
    r = _GDEFS.get(s)
    if r is None:
        if len(_GDEFS) > 30_000:
            _GDEFS.clear()
        r = _GDEFS[s] = frozenset(("g", int(a or b)) for a, b in RE_GDEF.findall(s))
    return r
