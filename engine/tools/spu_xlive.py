"""Register liveness across the lifted functions of one SPU image (inf1 2026-12-24; spu_lifter.py SPU_LIFT_XLIVE).

SPU_LIFT_XLIVE=1       a register write no later code can read is not stored to ctx->gpr (cg_rewrite keeps it in a local)
SPU_LIFT_XLIVE=poison  test build: such a register gets a junk value instead, so a wrong answer here shows in the job replay
SPU_LIFT_XLIVE=abi     as 1, and a return is taken to follow the SPU calling convention: r2 and r4..r79 are not read after it
                       ("abipoison": the same with junk values)
SPU_LIFT_XLIVE=0       (default) off

Works on the lifted statements, one per line of LiftedFunction.body_lines. Whatever is not understood reads every register:
indirect branches, stops, native rewrites, functions outside the image, and the returns of a function that something
other than a direct call or branch may enter (its address is in the image's data or in an immediate, or nobody calls it).
"""
import re

ALL = (1 << 128) - 1
GPR = re.compile(r'ctx->gpr\[(\d+)\]')
DEF = re.compile(r'ctx->gpr\[(\d+)\] =(?!=)')
LABEL = re.compile(r'^(loc_[0-9A-F]+):')
GOTO = re.compile(r'goto (loc_[0-9A-F]+);')
FN = re.compile(r'(\w*spu_func_[0-9A-F]{8})\b')
DIRECT = re.compile(r'SPU_DIRECT(?:_TAIL)?\(ctx,(?: [^,;]+,)? (\w*spu_func_[0-9A-F]{8})\)')
CALL = re.compile(r'(\w*spu_func_[0-9A-F]{8})\(ctx\);')
KNOWN = re.compile(r'\b(?:spu_ls_read128|spu_ls_write128|spu_wrch|spu_rdch|spu_rchcnt|spu_drain_call|spu_img_restore)\(ctx\b'
                   r'|ctx->(?:code_base|image_id|host_depth|int_enable|pc|status|stop_code)\b')


def _bits(rx, s):
    m = 0
    for r in rx.findall(s):
        m |= 1 << int(r)
    return m


class Line:
    __slots__ = ("use", "kill", "gotos", "tails", "call", "ret", "falls", "label")


def parse(s, prev_const):
    """One statement line. prev_const(reg) -> the register holds a constant set in the same straight run."""
    ln = Line()
    ln.gotos, ln.tails, ln.call, ln.ret, ln.falls, ln.label = [], [], None, False, True, None
    m = LABEL.match(s)
    if m:
        ln.label = m.group(1); ln.use = ln.kill = 0
        return ln
    defs = _bits(DEF, s)
    ln.use = _bits(GPR, DEF.sub('', s))
    cond = s.startswith('if')
    ln.kill = 0 if cond or 'g_spu_patch' in s else defs
    if 'HALT-ASSERT' in s:                              # the job is over if it fires: no guest code runs after it
        return ln
    ln.gotos = GOTO.findall(s)
    ln.tails = DIRECT.findall(s)
    ln.ret = 'SPU_RET' in s
    if '; { int32_t _si' in s and CALL.search(s):
        ln.call = CALL.search(s).group(1)
    ends = ln.ret or bool(ln.tails) or 'return;' in s or (s.startswith('goto '))
    ln.falls = not ends or cond
    if 'spu_native_entry' in s:
        ln.use = ALL
        return ln
    if 'spu_indirect_branch' in s:
        m = re.search(r'ctx->pc = ctx->gpr\[(\d+)\]', s)
        if not ('SPU_CONST_BI_OK' in s and m and prev_const(int(m.group(1)))):
            ln.use = ALL
        return ln
    rest = KNOWN.sub('', GPR.sub('', DIRECT.sub('', CALL.sub('', s))))
    rest = re.sub(r'SPU_RET(_REG)?\(ctx', '', rest)
    if 'SPU_RET_REG' in s:
        ln.use |= 1 << int(re.search(r'SPU_RET_REG\(ctx, (\d+)', s).group(1))
    elif ln.ret:
        ln.use |= 1
    if re.search(r'\bctx\b', rest) or 'goto' in GOTO.sub('', s) or (FN.search(s) and not (ln.tails or ln.call)):
        ln.use = ALL
    return ln


ABI_RET = ALL & ~(((1 << 80) - 1) & ~0b1011)          # r0 r1 r3 r80..r127


def analyse(functions, data, base, insns, const_bi, entries, abi=False):
    """{function name: [registers live after each body line]}, and a summary string."""
    names = {f.name: f for f in functions}
    code = {}
    for f in functions:
        lines, const = [], set()
        for raw in f.body_lines:
            s = raw.strip()
            ln = parse(s, lambda r: r in const)
            if ln.label or ln.call or ln.gotos or ln.tails:
                const = set()
            for r in DEF.findall(s):
                (const.add if 'gpr' not in DEF.sub('', s) and 'spu_ls_read' not in s and '(ctx' not in s
                 else const.discard)(int(r))
            lines.append(ln)
        code[f.name] = lines

    # who may be entered by something else than a direct call or branch
    taken = set(entries)
    for o in range(0, len(data) - 3, 4):
        taken.add(int.from_bytes(data[o:o + 4], 'big'))
    known_bi = set(const_bi.values())
    for i in insns:
        if i.mnemonic in ('il', 'ila', 'iohl', 'ilhu'):
            m = re.search(r'(-?(?:0x[0-9A-Fa-f]+|\d+))\s*$', i.operands)
            v = int(m.group(1), 0) & 0x3FFFF if m else -1
            if v not in known_bi:
                taken.add(v)
    callers = {n: [] for n in names}
    jumpers = {n: [] for n in names}
    for n, lines in code.items():
        for k, ln in enumerate(lines):
            if ln.call in names:
                callers[ln.call].append((n, k))
            for t in ln.tails:
                if t in names:
                    jumpers[t].append(n)
    opened = {n for n, f in names.items() if f.start_addr in taken or not (callers[n] or jumpers[n])}

    livein = {n: 0 for n in names}
    unknown = ABI_RET if abi else ALL
    ret = {n: unknown if n in opened else 0 for n in names}
    after = {n: [0] * len(code[n]) for n in names}
    labels = {n: {ln.label: k for k, ln in enumerate(code[n]) if ln.label} for n in names}
    changed = True
    rounds = 0
    while changed:
        changed = False
        rounds += 1
        for n in reversed(list(names)):
            lines, aft, lab = code[n], after[n], labels[n]
            inn = [0] * (len(lines) + 1)
            inn[-1] = ALL                               # falling off the end of the C function
            while True:
                again = False
                for k in range(len(lines) - 1, -1, -1):
                    ln = lines[k]
                    out = inn[k + 1] if ln.falls else 0
                    for g in ln.gotos:
                        out |= inn[lab[g]] if g in lab else ALL
                    for t in ln.tails:
                        out |= livein.get(t, ALL)
                    if ln.ret:
                        out |= ret[n]
                    aft[k] = out                        # a call: the state after it has returned
                    o = livein.get(ln.call, ALL) if ln.call else out
                    v = (o & ~ln.kill) | ln.use
                    if v != inn[k]:
                        inn[k] = v
                        again = True
                if not again:
                    break
            if inn[0] != livein[n]:
                livein[n] = inn[0]
                changed = True
        for n in names:
            v = ret[n]
            for c, k in callers[n]:
                v |= after[c][k]
            for j in jumpers[n]:
                v |= ret[j]
            if v != ret[n]:
                ret[n] = v
                changed = True
    nall = sum(1 for n in names if ret[n] == unknown)
    allin = sum(1 for n in names if livein[n] == ALL)
    return after, (f"{len(names)} functions, {len(opened)} open entries, {nall} with every register live at return, "
                   f"{allin} at entry, {rounds} rounds")
