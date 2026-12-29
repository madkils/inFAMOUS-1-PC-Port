#!/usr/bin/env python3
# Adapted for the inFamous 1 port from ps3recomp (Drakfix fork, MIT licence, see engine/LICENSE):
#  * input = a plain lift (SPU_LIFT_MERGE_CHUNKS/CONST_BI/DSE/SPEC_FLOAT/LEAN_FLOAT=0) of the same module; output goes to
#    <spu>/rg_<module>/spu_recomp.c and one gate line per head into <spu>/<module>/spu_recomp.c (the optimised lift);
#  * exact single precision (spu_*_lean), no finite-operand shortcuts; functions with a native rewrite (natives.txt) stay
#    calls / transfers to the lifted entry, where the native hook is.
# usage: spu_regions.py <plain spu dir> <spu dir> <natives.txt> <module>[:inline][:once][:round]... [--poison] [--max-lines N]
"""spu_regions.py -- whole-region code for the hot lifted SPU job modules (spu_recomp_rg.c next to spu_recomp.c).

The lifter makes one C function per SPU basic-block run, and spu_regcache.py keeps registers in locals only inside one
such function: at every block boundary the registers go through ctx->gpr, the per-hop checks run, and the compiler
forgets every constant (a shuffle whose mask it knows is 1 instruction, one whose mask it does not know is about 9).

This tool makes one C function per REGION: everything reachable from a head (a call target, the module entry, a loop or
function pointer head) through direct transfers, up to other call targets. Inside a region
  * transfers are gotos; computed branches (`bi rN`, `bi r0`) are compared with the region's own `ila` addresses first;
  * registers live in locals; ctx->gpr is written before anything that can observe it (calls, channels, DMA, leaving
    the region) and only the registers that are read later are loaded back (may-dirty + liveness over the whole region);
  * a pending SPU interrupt is taken on backward transfers (every loop has one) and at `bie`, by leaving the region
    through the old path; forward transfers do not test for it;
  * the single-precision operand clamp is dropped for operands that are finite on every path (float results with the
    SPU's round-toward-zero mode cannot overflow to infinity; words moved or loaded as finite constants).
  * functions that are only called through a pointer are heads too;
  * small callees (INL_LINES / INL_BUDGET) are copied into their callers, see inline(), in modules given as
    <module>:inline (it helps where tiny helpers are called all the time, and costs a little elsewhere);
  * chains of steps that jump to each other through a table (THREAD) become one region in modules given with :thread;
    the same option puts in the hand-written loops and functions of LOOPS and JUMPED (runtime/spu/spu_kernels.h).
Everything else is the lifter's own line, unchanged. Blocks that are not heads keep their register-cached version: an
interrupt return or any unexpected entry in the middle of a region runs the old code from there.

The register-cached file gets one line at each head: `if (g_spu_rg > 0) -> region`. SPU_REGIONS=0/1 selects at run time.
Modules given with :b2 test g_spu_rg2 instead (SPU_REGIONS2=0 switches just these off).

usage: spu_regions.py <spu dir> <module dir name>[:inline][:thread][:round][:b2]... [--max-lines N]       (run after spu_ibfast.py and spu_v200.py)
Check with recorded jobs: inFamousRecomp.exe --spu-replay <dir> (runtime/spu/spu_replay.c)."""
import hashlib, os, re, sys

GPR = re.compile(r'ctx->gpr\[(\d+)\]')
ASSIGN = re.compile(r'ctx->gpr\[(\d+)\]\s*=(?!=)')
MARK = '/* spu_regions */'
XFER = re.compile(r'^\s*\{ ctx->pc = 0x([0-9A-F]+); SPU_XFER\(ctx, \w+_spu_func_([0-9A-F]{8})\); \}\s*$')
CXFER = re.compile(r'^\s*if \((.*)\) \{ ctx->pc = 0x([0-9A-F]+); SPU_XFER\(ctx, \w+_spu_func_([0-9A-F]{8})\); \}\s*$')
LXFER = re.compile(r'^\s*(ctx->gpr\[\d+\] = spu_link\(0x[0-9A-F]+\);) \{ ctx->pc = 0x([0-9A-F]+); SPU_XFER\(ctx, \w+_spu_func_([0-9A-F]{8})\); \}\s*$')
IND = re.compile(r'^\s*(?:ctx->int_enable = ([01]); )?ctx->pc = ctx->gpr\[(\d+)\]\._u32\[0\]; g_spu_trampoline_fn = spu_indirect_branch; return;\s*$')
CIND = re.compile(r'^\s*if \((.*)\) \{ (?:ctx->int_enable = ([01]); )?ctx->pc = ctx->gpr\[(\d+)\]\._u32\[0\]; g_spu_trampoline_fn = spu_indirect_branch; return; \}\s*$')
RET = re.compile(r'^\s*(?:ctx->int_enable = ([01]); )?SPU_RET\(ctx\);\s*$')
CRET = re.compile(r'^\s*if \((.*)\) \{ (?:ctx->int_enable = ([01]); )?SPU_RET\(ctx\); \}\s*$')
LABEL = re.compile(r'^\s*(loc_[0-9A-Fa-f]+):\s*;?\s*$')
GOTO = re.compile(r'^\s*(?:if \((.*)\) )?goto (loc_[0-9A-Fa-f]+);\s*$')
NORET = re.compile(r'\breturn\b|\bSPU_RET(?:_REG)?\b|\bSPU_XFER\b')
CALL = re.compile(r'host_depth\+\+; (?:g_spu_frag_delta = _rd; )?\w+_spu_func_([0-9A-F]{8})\(ctx\);')
LODX = re.compile(r'^lodx233_test\(ctx, (\d)\);')
PLUG = re.compile(r'^wwsplug\d\d$')

CHAN = re.compile(r'^(?:ctx->gpr\[\d+\] = )?(?:spu_wrch|spu_rdch|spu_rchcnt|\w*\(?spu_rchcnt)\([^;{}]*\);$')
HEADS = set()
LOOPS = {}
INLINE, ONCE, COUNT, POISON, THREADED, ROUND, GATE = True, False, False, False, False, False, 'g_spu_rg'
def is_pure(s):
    t = GPR.sub('', s).replace('spu_ls_read128(ctx,', '').replace('spu_ls_write128(ctx,', '')
    return not re.search(r'\bctx\b|\breturn\b|\bextern\b|g_spu_|\bSPU_|\blodx|^\s*#', t)

class Line:
    """kind: p pure | h channel access | s switch over a jump table (condition, value, targets) | l label | g goto (cond or None, target) | x runtime line | r leaves the function |
    c 'if (cond) { leaves }' | ci 'if (cond) { runtime line }'"""
    __slots__ = ('k', 'cond', 'text', 'to', 'pre')
    def __init__(s, k, text='', cond=None, to=None, pre=''): s.k, s.text, s.cond, s.to, s.pre = k, text, cond, to, pre

def split_if(s):
    st = s.strip()
    if not st.startswith('if ('): return None
    d = 0
    for j in range(3, len(st)):
        if st[j] == '(': d += 1
        elif st[j] == ')':
            d -= 1
            if d == 0: break
    else: return None
    rest = st[j + 1:].strip()
    if not (rest.startswith('{') and rest.endswith('}')): return None
    d = 0
    for i, ch in enumerate(rest):
        d += (ch == '{') - (ch == '}')
        if d == 0 and i != len(rest) - 1: return None
    return st[4:j], rest[1:-1].strip()

# Threaded code: steps that jump to each other through one table of step addresses, which is read in another block than
# the jump. {module hash: [(first, end) of the table]}. An address that is not in it takes the lifter's line as before.
THREAD = {'2e6aac472eee': [(0x10FC0, 0x11080)]}       # skinning, by the number of bones per vertex and the vertex format

def image_elf(path):
    d = open(path, 'rb').read(); be = lambda o, n: int.from_bytes(d[o:o + n], 'big'); m = bytearray()
    for i in range(be(44, 2)):
        h = be(28, 4) + 32 * i; off, va, fs = be(h + 4, 4), be(h + 8, 4), be(h + 16, 4)
        if be(h, 4) == 1 and va >= 0x4000: m.extend(bytes(max(0, va - 0x4000 + fs - len(m)))); m[va - 0x4000:va - 0x4000 + fs] = d[off:off + fs]
    return be(24, 4), bytes(m)

class Module:
    def __init__(self, path, P):
        self.P = P
        src = open(path, encoding='utf-8', errors='surrogateescape').read()
        src = re.sub(r'SPU_DIRECT\(ctx, (0x[0-9A-F]+), (\w+)\);', r'ctx->pc = \1; SPU_XFER(ctx, \2);', src); self.src = src
        self.nat = NATIVES.get(P, {})
        self.plug = bool(PLUG.match(P))        # position independent: every address is (offset + _rd)
        if self.plug:                          # to the job modules' form; lower() writes the plugin form back
            src = re.sub(r'ctx->pc = \((0x[0-9A-F]+)u \+ _rd\); g_spu_frag_delta = _rd; SPU_PLUG_XFER\(', r'ctx->pc = \1; SPU_XFER(', src)
            src = re.sub(r'^\s*const uint32_t _rd = g_spu_frag_delta; (?:\(void\)_rd;\n)?', '', src, flags=re.M)
            src = re.sub(r'(spu_link\(\(0x[0-9A-F]+u \+ _rd\)\);) goto ', r'\1\n\tgoto ', src, flags=re.I)
        self.F = {}
        for m in re.finditer(r'^void ' + re.escape(P) + r'_spu_func_([0-9A-F]{8})\(spu_context\* ctx\) \{\n(.*?)^\}\n', src, re.M | re.S):
            self.F[int(m[1], 16)] = m[2].rstrip('\n').split('\n')
        self.calls = (set(int(t, 16) for t in CALL.findall(src)) | set(self.nat)) & set(self.F)
        self.sites, self.inl, self.nokern = {}, {}, set()
        for c in CALL.findall(src): self.sites[int(c, 16)] = self.sites.get(int(c, 16), 0) + 1
        elf = image_elf(os.path.join(os.path.dirname(os.path.dirname(path)), 'images', P + '.elf')) if P.startswith('spu_') else None   # an embedded SPU ELF (entry, bytes from LS 0x4000)
        self.entry = -1 if self.plug else elf[0] if elf else 0x4000 + int(P.rsplit('_e', 1)[1], 16)
        # jump tables: code addresses in the module image at the table bases (ila) and constant quadwords the code loads
        img = os.path.join(os.path.dirname(os.path.dirname(path)), 'jobmods', P + '.bin')
        img = open(img, 'rb').read() if not self.plug and os.path.exists(img) else b''
        if elf: img = elf[1]
        def word(x): return int.from_bytes(img[x - 0x4000:x - 0x3FFC], 'big') if 0x4000 <= x <= 0x4000 + len(img) - 4 and x % 4 == 0 else 0
        def table(b):
            t = []
            while word(b) in self.F and len(t) < 64: t.append(word(b)); b += 4
            return t if len(set(t)) > 1 else []
        self.X, self.ILA, self.TAB, self.quad = {}, {}, {}, set()
        for a, b in self.F.items():
            t = '\n'.join(b)
            self.X[a] = [int(x, 16) for x in re.findall(r'SPU_XFER\(ctx, \w+_spu_func_([0-9A-F]{8})\)', t)]
            self.ILA[a] = [] if self.plug else [x for x in (int(v, 16) for v in re.findall(r'spu_ila\(0x([0-9A-Fa-f]+)\)', t)) if x in self.F]
            T = set()
            for v in re.findall(r'spu_ila\(0x([0-9A-Fa-f]+)\)', t): T.update(table(int(v, 16)))
            for v in re.findall(r'spu_ls_read128\(ctx, 0x([0-9A-Fa-f]+)u?\)', t):
                q = [word((int(v, 16) & ~15) + k) for k in (0, 4, 8, 12)]
                T.update(x for x in q if x in self.F); self.quad.update(x for x in q if x in self.F)
            self.TAB[a] = sorted(T)
        if not any(re.search(r'ctx->gpr\[(\d+)\] = spu_rotqby\(.*ctx->pc = ctx->gpr\[\1\]\._u32\[0\]; g_spu_tr', '\n'.join(b), re.S) for b in self.F.values()):
            for T in self.TAB.values(): self.calls.update(T)
            self.TAB = {a: [] for a in self.F}      # no jump goes through a table here: these are function pointers
        # Functions called through a pointer need an entry of their own: without one the call lands in the old code and
        # stays there (the pointer is found in the table of regions by its address). A block that calls through a
        # pointer: the addresses it loads or finds in a table are functions, unless it jumps to them itself. Pointers can
        # also be loaded in one block and called in another: those (loose) get an entry and stay part of the region too.
        self.loose = set(); jumped = set(); direct = set(x for v in self.X.values() for x in v)
        for a, b in self.F.items():
            t = '\n'.join(b); J = set(re.findall(r'ctx->pc = ctx->gpr\[(\d+)\]\._u32\[0\]; g_spu_trampoline_fn', t))
            own = set(int(x, 16) for r, x in re.findall(r'ctx->gpr\[(\d+)\] = spu_ila\(0x([0-9A-Fa-f]+)\)', t) if r in J)
            jumped |= own
            if '{ uint32_t _bt = ' in t: self.calls.update(x for x in self.ILA[a] + self.TAB[a] if x not in own)
        self.calls -= jumped
        for v in list(self.ILA.values()) + [self.quad]: self.loose.update(x for x in v if x not in jumped and x not in direct)

        self.loose |= HEADS & set(self.F)
        self.loose |= set(c for c in self.nat.values() if c in self.F)      # where a native rewrite of a block goes on: back into a region
        self.thread = set()
        for lo, hi in THREAD.get(P.split('_')[1], []) if THREADED and not self.plug else []:
            T = [word(x) for x in range(lo, hi, 4) if word(x) in self.F]; near = [a for a in self.F if min(T) - 0x400 <= a <= max(T)] if T else []
            for a in near:
                J = [m for m in map(IND.match, self.F[a]) if m]
                if J and not J[-1][1] and not self.TAB[a] and not self.ILA[a]: self.TAB[a] = sorted(set(T)); self.thread.add(a)
            self.loose -= set(T)               # the steps are entered from each other: no copy of the chain for each

    def region(self, h, cap):
        S, W, n = {h}, [h], len(self.F[h])
        while W:
            W.sort(key=lambda a: abs(a - h), reverse=True)
            a = W.pop()
            for t in self.X[a] + self.ILA[a] + self.TAB[a]:
                if t in S or t not in self.F or (t in self.calls and t != h): continue
                if n + len(self.F[t]) > cap: continue
                S.add(t); W.append(t); n += len(self.F[t])
        return S

    def heads(self, cap):
        R, cov = {}, set()
        ila = sorted(set(x for v in self.ILA.values() for x in v))
        for group in (sorted(self.calls | ({self.entry} & set(self.F))), ila, sorted(self.F)):
            for h in group:
                if h not in R and (h in self.calls or h in self.loose or h == self.entry or h not in cov):
                    R[h] = self.region(h, cap); cov |= R[h]
        # a transfer that leaves a region should land on a region again
        while True:
            more = sorted(set(t for h, S in R.items() for a in S for t in self.X[a] if t in self.F and t not in S and t not in R))
            if not more: return R
            for h in more: R[h] = self.region(h, cap)

CALLX = re.compile(r'^(?:ctx->pc = [^;]*; (?:g_spu_frag_delta = _rd; )?)?ctx->gpr\[0\] = spu_link\(([^;]*)\); \{ int32_t _si = \(int32_t\)ctx->image_id; ctx->host_depth\+\+; '
                   r'(?:g_spu_frag_delta = _rd; )?\w+_r[gc]_spu_func_([0-9A-F]{8})\(ctx\); spu_drain_call\(ctx, ([^;]*)\); ctx->host_depth--; spu_img_restore\(ctx, _si\); \}$')
RETX = re.compile(r'^(?:ctx->int_enable = ([01]); )?SPU_RET\(ctx\);$')
TRAMP = re.compile(r'^(.*g_spu_trampoline_fn = \w+;) return;$')
XFERX = re.compile(r'^(?:\{ )?(.*?)SPU_(?:PLUG_)?XFER\(ctx, (\w+)\);(?: \})?$')
INL_ONCE = int(os.environ.get('INL_ONCE', 3000))      # :once -- a callee with one call site may be this big: no second copy, no registers through ctx around it
INL_LINES, INL_BUDGET = int(os.environ.get('INL_LINES', 24)), int(os.environ.get('INL_BUDGET', 200))      # inline a callee of up to this many lines, or one whose copies stay below the budget together

def code_lines(L): return sum(1 for l in L if l.k != 'l')

def inline(M, t, link, ret, L, n):
    """the lines of `call t` with the callee's lines L in place, or None. `return` becomes a goto past the call.
    Whatever leaves the callee in another way (a pending interrupt, a computed branch to an unknown place, a changed
    link register) runs the rest of it exactly as the real call would: inside spu_drain_call, one level deeper."""
    if n[0] is None: return None
    k = n[0]; lab = lambda s: 'I%d_%s' % (k, s)
    body, tail, touched = [], [], any(l.k in 'hx' or l.k == 'ci' for l in L)
    r0 = any(l.k in ('p', 'h', 'x') and re.search(r'ctx->gpr\[0\]\s*=(?!=)', l.text) or l.k == 'ci' for l in L)
    drain = ' spu_drain_call(ctx, %s); ctx->host_depth--; spu_img_restore(ctx, _si%d); /* rest of call %X */' % (ret, k, t)
    def slow(text, cond):
        if cond:
            q = lab('s%d' % len(tail)); body.append(Line('g', cond=cond, to=q)); tail.extend([Line('l', q), Line('x', text + drain), Line('g', to=lab('fin'))])
        else: body.extend([Line('x', text + drain), Line('g', to=lab('fin'))])
    for l in L:
        if l.k == 'l': body.append(Line('l', lab(l.text)))
        elif l.k == 'g': body.append(Line('g', cond=l.cond, to=lab(l.to), pre=l.pre))
        elif l.k == 's': body.append(Line('s', l.text, l.cond, [lab(x) for x in l.to]))
        elif l.k in ('p', 'h', 'x', 'ci'): body.append(Line(l.k, l.text, l.cond))
        else:
            m = RETX.match(l.text)
            if m:
                pre = 'ctx->int_enable = %s; ' % m[1] if m[1] else ''
                if not r0: body.append(Line('g', cond=l.cond, to=lab('end'), pre=pre)); continue
                ok = '((ctx->gpr[0]._u32[0] ^ %s) & SPU_LS_MASK) == 0' % ret
                body.append(Line('g', cond='(%s) && %s' % (l.cond, ok) if l.cond else ok, to=lab('end'), pre=pre))
                slow(pre + 'ctx->pc = ctx->gpr[0]._u32[0];', l.cond); continue
            m = TRAMP.match(l.text)
            if m: slow(m[1], l.cond); continue
            m = XFERX.match(l.text)
            if m: slow(m[1] + 'g_spu_trampoline_fn = %s;' % m[2], l.cond); continue
            return None
    n[0] += 1
    out = [Line('p', 'ctx->gpr[0] = spu_link(%s);' % link), Line('p', '_si%d = (int32_t)ctx->image_id;' % k), Line('p', 'ctx->host_depth++;')]
    out += body + tail + [Line('l', lab('end'))]
    if touched:                 # a channel or call may have left something to run
        out += [Line('g', cond='!g_spu_trampoline_fn', to=lab('ok')), Line('x', 'ctx->pc = %s;' % ret + drain), Line('g', to=lab('fin')), Line('l', lab('ok'))]
    return out + [Line('p', 'ctx->pc = %s; ctx->drain_ret_pc = 0; ctx->host_depth--; spu_img_restore(ctx, _si%d);' % (ret, k)), Line('l', lab('fin'), pre='%X' % t)]

# Leaves replaced by hand-written code (runtime/spu/spu_kernels.h) at their call sites: module id -> address ->
# (hash of the lifted text, condition, statement). Another text under the same address keeps the normal call.
KERNELS = {
    '50f371dc382d': {
        0x7AE0: ('03c45fa69097b8cc', 'SPU_K_UNBOX_OK(ctx->gpr[4]._u32[0])', 'spu_k_unbox(ctx, ctx->gpr[3]._u32[0], ctx->gpr[4]._u32[0]);'),
        0x7598: ('97fab08796da6881', '1', 'spu_k_xfbox(ctx, ctx->gpr[3]._u32[0], ctx->gpr[4]._u32[0], ctx->gpr[5]._u32[0]);'),
        0x4778: ('eb83b4ec57583e2c', 'SPU_K_TREE_OK(ctx->gpr[1]._u32[0])', 'ctx->gpr[3] = spu_k_tree(ctx, ctx->gpr[1], ctx->gpr[3]._u32[0], ctx->gpr[4]._u32[0]);'),
    }}
# The same for single loops inside a region: module id -> block that holds the loop -> (blocks to hash, their hash, condition
# that also says "at the start of the loop", statement). The loop's own registers hold nothing useful afterwards.
_w = lambda r: 'ctx->gpr[%d]._u32[0]' % r
_k = lambda *r: '(const u128[]){' + ', '.join('ctx->gpr[%d]' % x for x in r) + '}'
CULL = (0xF400, 0xF620, 0xF8B8, 0xF8C0)
LOOPS = {
    '2e6aac472eee': {
        0xF620: (CULL, '1fb24661515a44a0', 'spu_k_cullvtx_ok(%s, %s, %s, %s)' % (_w(39), _w(44), _w(37), _w(19)),
                 'spu_k_cullvtx(ctx, %s, %s, %s, %s);' % (_k(36, 38, 41, 42, 52, 53, 56, 32, 46, 49, 50, 51, 2, 58, 59, 26, 25, 27), _w(39), _w(37), _w(19))),
        0xF8C0: (CULL, '1fb24661515a44a0', 'spu_k_culltri_ok(%s, %s, %s, %s, %s, %s)' % (_w(41), _w(80), _w(24), _w(3), _w(8), _w(33)),
                 'ctx->gpr[24] = spu_k_culltri(ctx, %s, %s, %s, %s, %s);' % (_k(5, 26, 35, 37, 50, 48, 60, 43), _w(41), _w(3), _w(8), _w(33))),
        0xAA20: ((0xA7C0, 0xA878, 0xAA20), '321451c5e464f4a3', 'spu_k_unpack_ok(%s, %s, %s, %s, %s, %s)' % (_w(25), _w(23), _w(3), _w(3), _w(13), _w(4)),
                 'spu_k_unpack8(ctx, %s, %s, %s, %s, %s);' % (_k(15, 21, 20, 19, 7, 17, 8, 6, 9, 18, 22, 2, 10, 11, 12), _w(25), _w(3), _w(13), _w(4))),
        0xACD0: ((0xA7C0, 0xAB08, 0xACD0), 'e46de1f8a6b94323', 'spu_k_unpack_ok(%s, %s, %s, %s, %s, %s)' % (_w(41), _w(29), _w(3), _w(30), _w(13), _w(4)),
                 'spu_k_unpack16(ctx, %s, %s, %s, %s, %s, %s);' % (_k(32, 9, 21, 33, 34, 23, 7, 22, 18, 24, 28, 8, 15, 20, 19, 6, 17, 2, 10, 11, 12), _w(41), _w(3), _w(30), _w(13), _w(4))),
    }}
# The same for a function that is entered by a jump: first block -> (its blocks, their hash, condition, statement). It returns.
JUMPED = {
    '2e6aac472eee': {
        0xAE00: ((0xAE00, 0xAE80, 0xAF20, 0xAF58), '4f3a45f58c4542c7', 'spu_k_put_ok(%s, %s, 4u * %s, %s, %s)' % (_w(4), _w(5), _w(6), _w(7), _w(8)),
                 'spu_k_putraw(ctx, %s, %s, %s, %s, %s, %s);' % (_w(4), _w(5), _w(6), _w(7), _w(8), _w(3))),
        0xB300: ((0xB300, 0xB380, 0xB438, 0xB478), 'ead1a929e0faf44c', '%s <= 4u && spu_k_put_ok(%s, %s, 2u * %s, %s, %s)' % (_w(6), _w(4), _w(5), _w(6), _w(7), _w(8)),
                 'spu_k_puthalf(ctx, ctx->gpr[9], ctx->gpr[10], %s, %s, %s, %s, %s, %s);' % (_w(4), _w(5), _w(6), _w(7), _w(8), _w(3))),
        0xDC78: ((0xDC78, 0xDC90, 0xDFB0, 0xE018, 0xE098, 0xE120, 0xE1C8, 0xE818, 0xEAE8, 0xED08, 0xEF1C, 0xEFC8, 0xDEE0), '1f0eb1f2af85ca98', 'spu_k_skin(ctx, %s)' % ', '.join(_w(x) for x in (3, 4, 5, 6, 7, 8, 9, 10, 1)),
                 ' '.join('spu_ls_write128(ctx, %s - 800 + 0x%X, ctx->gpr[%d]);' % (_w(1), o, x) for o, x in [(0, 1), (0x330, 0)] + [(16 * x - 0x4E0, x) for x in range(80, 128)])),
    }}
def _unused_jumped_kernel(M, a, S):
    """lines in front of block a that do the whole function and return, or nothing"""
    e = JUMPED.get((M.P.split('_') + [''])[1], {}).get(a)
    if not e or not THREADED: return []
    if text_hash(M, e[0]) != e[1]:
        if a not in M.nokern: M.nokern.add(a); print('%s: function %X is not the known one (%s), no kernel' % (M.P, a, text_hash(M, e[0])))
        return []
    junk = bits(mask(int(x) for b in e[0] for q in M.F[b] for x in ASSIGN.findall(q)) & ~(defs(e[3]) | 3) & (1 << 80) - 1)
    v = lambda x: 'spu_ila(0x2BAD%d)' % (x % 10) if POISON else 'spu_rg_junk()'
    return [Line('g', cond='!SPU_K_ON || !(%s)' % e[2], to='B%X_kold' % a)] + [Line('p', q + ';') for q in e[3].split(';') if q.strip()] + \
           [Line('p', 'ctx->gpr[%d] = %s;' % (x, v(x))) for x in junk] + [Line('r', 'SPU_RET(ctx);'), Line('l', 'B%X_kold' % a)]
def loop_kernel(M, a):
    """(lines before the loop, line after it) for the first loop of block a, or None"""
    e = LOOPS.get((M.P.split('_') + [''])[1], {}).get(a)
    if not e or not THREADED: return None
    if text_hash(M, e[0]) != e[1]:
        if a not in M.nokern: M.nokern.add(a); print('%s: loop %X is not the known one (%s), no kernel' % (M.P, a, text_hash(M, e[0])))
        return None
    i = next(i for i, q in enumerate(M.F[a]) if LABEL.match(q)); j = next(j for j, q in enumerate(M.F[a]) if GOTO.match(q))
    junk = bits(mask(int(x) for q in M.F[a][i:j] for x in ASSIGN.findall(q)) & ~defs(e[3]))
    v = lambda x: 'spu_ila(0x2BAD%d)' % (x % 10) if POISON else 'spu_rg_junk()'
    return [Line('g', cond='!SPU_K_ON || !%s' % e[2], to='B%X_kloop' % a), Line('p', e[3])] + \
           [Line('p', 'ctx->gpr[%d] = %s;' % (x, v(x))) for x in junk] + [Line('g', to='B%X_kend' % a), Line('l', 'B%X_kloop' % a)], Line('l', 'B%X_kend' % a)
def text_hash(M, S): return hashlib.sha1('\n'.join('%X\n' % a + '\n'.join(M.F[a]) for a in sorted(S)).replace(M.P, '').encode('utf-8', 'surrogateescape')).hexdigest()[:16]
def kernel(M, t, S, m, old):
    """the lines of `call t` (region S) as a kernel, with the call kept for when it is switched off, or None"""
    e = KERNELS.get((M.P.split('_') + [''])[1], {}).get(t)
    if not e: return None
    if text_hash(M, S) != e[0]:
        if t not in M.nokern: M.nokern.add(t); print('%s: function %X is not the known one (%s), no kernel' % (M.P, t, text_hash(M, S)))
        return None
    body = [q for a in S for q in M.F[a]]
    if any('host_depth++' in q for q in body): raise ValueError('kernel %X is not a leaf' % t)
    k = M.kern = getattr(M, 'kern', 0) + 1
    junk = bits(mask(int(x) for q in body for x in ASSIGN.findall(q)) & ~(defs(e[2]) | 3))       # $sp comes back unchanged
    v = lambda x: 'spu_ila(0x2BAD%d)' % (x % 10) if POISON else 'spu_rg_junk()'
    out = [Line('g', cond='!SPU_K_ON || !(%s)' % e[1], to='K%d_call' % k), Line('p', 'ctx->gpr[0] = spu_link(%s);' % m[1]), Line('p', e[2])]
    out += [Line('p', 'ctx->gpr[%d] = %s;' % (x, v(x))) for x in junk]
    return out + [Line('p', 'ctx->pc = %s; ctx->drain_ret_pc = 0;' % m[3]), Line('g', to='K%d_end' % k),
                  Line('l', 'K%d_call' % k), Line('x', old), Line('l', 'K%d_end' % k)]

FLOW = os.environ.get('SPU_RG_FLOW', '1') != '0'
F_ILA = re.compile(r'^ctx->gpr\[(\d+)\] = spu_(?:ila|link)\(0x([0-9A-Fa-f]+)\);')
F_CPY = re.compile(r'^ctx->gpr\[(\d+)\] = spu_(?:ori|shlqbyi|ai|rotqbyi)\(ctx->gpr\[(\d+)\], 0\);')
F_SEL = re.compile(r'^ctx->gpr\[(\d+)\] = spu_selb\(ctx->gpr\[(\d+)\], ctx->gpr\[(\d+)\], ')
def jump_hints(M, h, S):
    """(block, line, register) -> code addresses of the region a computed branch can go to: ila / link constants followed
    through copies and selb over the region's blocks. A hint only (what it misses takes the lifter's line, as before)."""
    ila = set(x for a in S for x in M.ILA[a] if x in S); In = {a: {} for a in S}; H = {}; W = [h] + sorted(S - {h}); seen = set()
    while W:
        a = W.pop(); st = {r: set(v) for r, v in In[a].items()}; seen.add(a); out = []
        def push(t, st):
            if t not in S: return
            ch = False
            for r, v in st.items():
                o = In[t].setdefault(r, set())
                if not v <= o: o |= v; ch = True
            if (ch or t not in seen) and t not in W: W.append(t)
        for i, s in enumerate(M.F[a]):
            q = s.strip()
            for m in re.finditer(r'SPU_XFER\(ctx, \w+_spu_func_([0-9A-F]{8})\)', q):
                k = re.search(r'ctx->gpr\[(\d+)\] = spu_link\(0x([0-9A-Fa-f]+)\)', q)
                if k: st[k[1]] = {int(k[2], 16)}
                push(int(m[1], 16), st)
            j = '0' if 'SPU_RET(ctx)' in q else (re.search(r'ctx->pc = ctx->gpr\[(\d+)\]\._u32\[0\]; g_spu_tr', q) or [0, None])[1]
            if j is not None:
                c = sorted(x for x in st.get(j, ()) if x in S); H[a, i] = c
                for x in c or (() if j == '0' else sorted(ila | set(M.TAB[a]) & S)): push(x, st)
                continue
            if 'SPU_XFER' in q: continue
            m = F_ILA.match(q)
            if m: st[m[1]] = {int(m[2], 16)}; continue
            m = F_CPY.match(q)
            if m: st[m[1]] = set(st.get(m[2], ())); continue
            m = F_SEL.match(q)
            if m: st[m[1]] = set(st.get(m[2], ())) | set(st.get(m[3], ())); continue
            for r in ASSIGN.findall(q): st.pop(r, None)
    return H

def lower(M, h, S, heads, n=None, stack=()):
    """the region's lines, blocks in address order, as Line objects"""
    n = n or [0 if INLINE else None]
    P = M.P; L = []
    cands = sorted(set(x for a in S for x in M.ILA[a] if x in S))
    tabs = sorted(set(x for a in S if a not in M.thread for x in M.TAB[a] if x in S))
    hints = jump_hints(M, h, S) if FLOW else None
    fn = lambda a: '%s_%s_spu_func_%08X' % (P, 'rg' if a in heads and a not in M.nat else 'rc', a)
    ev = 'SPU_RG_EV(ctx)'
    at = lambda a: 'ctx->pc = (0x%Xu + _rd); g_spu_frag_delta = _rd;' % a if M.plug else 'ctx->pc = 0x%X;' % a
    def leave(a): return at(a) + ' g_spu_trampoline_fn = %s_rc_spu_func_%08X; return;' % (P, a)
    order = [h] + sorted(S - {h})
    order = sorted(S)
    if order[0] != h: L.append(Line('g', to='B%X' % h))
    pos = [0]
    for bi, a in enumerate(order):
        L.append(Line('l', 'B%X' % a))
        if a in LOOPS:                       # a native loop runs first: it gets and leaves only the registers it names
            f_, in_, out_, end_ = LOOPS[a]
            for r_ in in_: L.append(Line('p', 'SPU_RG_PUT(ctx, %d, ctx->gpr[%d]);' % (r_, r_)))
            L.append(Line('p', 'ctx->gpr[%d] = %s(ctx);' % (out_[0], f_)))
            for r_ in out_[1:]: L.append(Line('p', 'ctx->gpr[%d] = SPU_RG_GET(ctx, %d);' % (r_, r_)))
            if end_: L.append(Line('g', cond='ctx->gpr[%d]._u32[0] == ctx->gpr[%d]._u32[0]' % end_[:2], to='B%X' % end_[2]))
        body = M.F[a]; needpc = True; LK = None; 
        def goto(t, cond):
            """direct transfer to block t"""
            if t in S:
                if t <= a:                      # backward: let a pending interrupt in first
                    L.append(Line('c', leave(t), cond='(%s) && %s' % (cond, ev) if cond else ev))
                L.append(Line('g', cond=cond, to='B%X' % t))
            else:
                x = '%s %s(ctx, %s);' % (at(t), 'SPU_PLUG_XFER' if M.plug else 'SPU_XFER', fn(t))
                L.append(Line('c', x, cond=cond) if cond else Line('r', '{ ' + x + ' }'))
        def computed(reg, cond, en, final):
            """`bi reg`: the region's own addresses first, then the lifter's line"""
            src = [q for q in body if q.strip().startswith('ctx->gpr[%s] = ' % reg)]
            m = re.match(r'\s*ctx->gpr\[\d+\] = spu_ila\(0x([0-9A-Fa-f]+)\);\s*$', src[-1]) if src and INLINE and not M.plug else None
            if m and int(m[1], 16) in S and not any(LABEL.match(q) for q in body) and sum(1 for q in body if re.search(r'ctx->gpr\[%s\]\s*=(?!=)' % reg, q)) == 1 \
                    and not any('host_depth++' in q for q in body) and body.index(src[-1]) < pos[0]:
                a_ = int(m[1], 16); pre = 'ctx->int_enable = %s; ' % en if en else ''      # the address is loaded right here
                if en != '0':
                    e = 'SPU_RG_EV_ON(ctx)' if en else ev
                    L.append(Line('c', pre + leave(a_), cond='(%s) && %s' % (cond, e) if cond else e))
                L.append(Line('g', cond=cond, to='B%X' % a_, pre=pre)); return
            if a in M.thread and en is None and any(x in S for x in M.TAB[a]):
                L.append(Line('s', cond='(%s) && !%s' % (cond, ev) if cond else '!' + ev, text='ctx->gpr[%s]._u32[0]' % reg, to=['B%X' % t for t in M.TAB[a] if t in S]))
                L.append(Line('c', final, cond=cond) if cond else Line('r', final)); return
            if tabs and en is None and src and 'spu_rotqby(' in src[-1]:       # the address comes from a table
                L.append(Line('s', cond='(%s) && !%s' % (cond, ev) if cond else '!' + ev, text='ctx->gpr[%s]._u32[0]' % reg, to=['B%X' % t for t in sorted(set(tabs + cands))]))
                L.append(Line('c', final, cond=cond) if cond else Line('r', final)); return
            cs = cands
            if hints is not None:
                cs = hints.get((a, pos[0]), [])
                if not cs and reg != '0': cs = cands
            for t in cs:
                c = '(ctx->gpr[%s]._u32[0] & SPU_LS_MASK) == 0x%Xu' % (reg, t)
                if cond: c = '(%s) && %s' % (cond, c)
                if en == '0': L.append(Line('g', cond=c, to='B%X' % t, pre='ctx->int_enable = 0; '))
                else:
                    c += ' && !%s' % ('SPU_RG_EV_ON(ctx)' if en == '1' else ev)
                    L.append(Line('g', cond=c, to='B%X' % t, pre='ctx->int_enable = 1; ' if en == '1' else ''))
            L.append(Line('c', final, cond=cond) if cond else Line('r', final))
        for pos[0], s in enumerate(body):
            t = s.strip()
            if not t or t.startswith('/*') and t.endswith(('*/', '*/;')) and t.count('*/') == 1: continue
            m = LABEL.match(s)
            if m:
                if LK and LK[0]: L.extend(LK[0]); LK[0].clear()
                L.append(Line('l', 'B%X_%s' % (a, m[1]))); needpc = True; continue
            m = GOTO.match(s)
            if m:
                if m[1] and not is_pure(m[1]): raise ValueError('impure goto: ' + s)
                L.append(Line('g', cond=m[1], to='B%X_%s' % (a, m[2])))
                if LK: L.append(LK[1]); LK = None
                continue
            m = XFER.match(s)
            if m: goto(int(m[2], 16), None); continue
            m = LXFER.match(s)
            if m: L.append(Line('p', m[1])); goto(int(m[3], 16), None); continue
            m = CXFER.match(s)
            if m and is_pure(m[1]): goto(int(m[3], 16), m[1]); continue
            m = IND.match(s)
            if m: computed(m[2], None, m[1], t); continue
            m = CIND.match(s)
            if m and is_pure(m[1]): computed(m[3], m[1], m[2], split_if(t)[1]); continue
            m = RET.match(s)
            if m: computed('0', None, m[1], t); continue
            m = CRET.match(s)
            if m and is_pure(m[1]): computed('0', m[1], m[2], split_if(t)[1]); continue
            if is_pure(s): L.append(Line('p', t)); continue
            # runtime line: ctx->pc is this block's address when the block was entered (diagnostics read it)
            if re.search(r'\bgoto\b', s): raise ValueError('impure goto: ' + s)
            t = CALL.sub(lambda m: 'host_depth++; %s%s(ctx);' % ('g_spu_frag_delta = _rd; ' if M.plug else '', fn(int(m[1], 16))), t)
            if 0: t = t.replace('ctx->pc = _bt; ctx->host_depth++; spu_indirect_branch(ctx);', 'ctx->pc = _bt; ctx->host_depth++; SPU_RG_CALL(ctx, s_rg_c[@], %s_rg_find)' % P)
            pc = (at(a) + ' ' if needpc else '')
            c = split_if(t)
            if c and is_pure(c[0]):
                L.append(Line('c' if NORET.search(c[1]) else 'ci', c[1], cond=c[0])); continue
            if pc: needpc = False
            k_ = LODX.match(t)                      # draw distance hook: it reads three registers and writes none
            if k_: t = 'lodx233_test_r(ctx, %s, ctx->gpr[1], ctx->gpr[82], ctx->gpr[87]);' % k_[1]
            if k_ or CHAN.match(t):                       # channel access: reads and writes no other register
                L.append(Line('h', pc + t)); continue
            m = CALLX.match(pc + t)
            X = None
            if X: L.extend(X); continue
            if n[0] is None or m and int(m[2], 16) in M.nat: m = None
            if m and int(m[2], 16) in heads and int(m[2], 16) != h and int(m[2], 16) not in stack:
                c_ = int(m[2], 16); size = M.inl.get(c_)
                if size is None: size = M.inl[c_] = code_lines(lower(M, c_, heads[c_], heads, [None]))
                if size <= INL_LINES or size * M.sites.get(c_, 1) <= INL_BUDGET or ONCE and M.sites.get(c_, 1) == 1 and size <= INL_ONCE:
                    k_ = n[0]; n[0] += 1; X = lower(M, c_, heads[c_], heads, n, stack + (h,)); top_ = n[0]; n[0] = k_
                    X = inline(M, c_, m[1], m[3], X, n); n[0] = max(top_, n[0])
                    if X: L.extend(X); continue
            leaves = NORET.search(t) and not re.search(r'\bif\b', t)
            L.append(Line('r' if leaves else 'x', pc + t))
        if L[-1].k not in ('r', 'g') or (L[-1].k == 'g' and L[-1].cond): L.append(Line('r', 'return;'))
    return L

def mask(it):
    v = 0
    for x in it: v |= 1 << x
    return v
def bits(v):
    out = []
    while v: b = v & -v; out.append(b.bit_length() - 1); v ^= b
    return out
def regs(t): return mask(set(int(x) for x in GPR.findall(t)))
def defs(t): return mask(set(int(x) for x in ASSIGN.findall(t)))
def uses(t):
    """registers read by a straight line of statements (a register assigned first and read later counts as read)"""
    u = 0
    for q in t.split(';'):
        m = ASSIGN.search(q); u |= regs(q[:m.start()] + q[m.end():]) if m else regs(q)
    return u
LANE = re.compile(r'\bctx->gpr\[(\d+)\]\._u(32|16)\[0\]')
def loc(t):
    """ctx->gpr[N] -> local rN. Lane 0 is read at full width: a narrow union read makes the compiler split the register
    into pieces at every use in the function (spu__lane0_u32, spu_helpers_vec.h)."""
    t = LANE.sub(lambda m: 'spu__lane0_u%s(r%s)' % (m[2], m[1]), t)
    return GPR.sub(lambda m: 'r' + m.group(1), t)

FLEAN = ('spu_fa', 'spu_fs', 'spu_fm', 'spu_fma', 'spu_fms', 'spu_fnms', 'spu_fceq', 'spu_fcgt', 'spu_fcmeq', 'spu_fcmgt')
FOP = {'spu_fa': 2, 'spu_fs': 2, 'spu_fm': 2, 'spu_fma': 3, 'spu_fms': 3, 'spu_fnms': 3}
OPLINE = re.compile(r'^ctx->gpr\[(\d+)\] = (spu_\w+)\((.*)\);$')
def finite_const(f, a):
    try: v = int(a, 0)
    except ValueError: return False
    if f == 'spu_ila': w = v & 0x3FFFF
    elif f == 'spu_il': w = v & 0xFFFFFFFF
    elif f == 'spu_ilhu': w = (v & 0xFFFF) << 16
    else: return False
    return (w >> 23) & 0xFF != 0xFF
CMPK = ('spu_fcgt', 'spu_fceq')
MASKOP = ('spu_fcgt', 'spu_fceq', 'spu_fcmgt', 'spu_fcmeq', 'spu_ceq', 'spu_cgt', 'spu_clgt', 'spu_ceqi', 'spu_cgti', 'spu_clgti')
def const_bytes(f, a):
    """the 16 bytes (SPU order) of a loaded constant, or None"""
    try: v = int(a, 0)
    except ValueError: return None
    if f == 'spu_fsmbi': return bytes(0xFF if v >> (15 - i) & 1 else 0 for i in range(16))
    if f == 'spu_ila': w = v & 0x3FFFF
    elif f == 'spu_il': w = v & 0xFFFFFFFF
    elif f == 'spu_ilhu': w = (v & 0xFFFF) << 16
    else: return None
    return w.to_bytes(4, 'big') * 4
def words(c): return [c[i:i + 4] for i in (0, 4, 8, 12)]
def ctl_sources(c):
    """shuffle control c: which of (a, b) it reads if it moves whole aligned words (or zeros), else None"""
    s = set()
    for w in words(c):
        if all(x & 0xC0 == 0x80 for x in w): continue
        if any(x & 0x80 for x in w) or w[0] & 3 or any((w[i] & 31) != (w[0] & 31) + i for i in range(4)): return None
        s.add(w[0] >> 4 & 1)
    return s
class Facts:
    """what is known about registers before a line: fin = no word is an infinity / NaN pattern, msk = every word is 0 or
    all ones, win = a shuffle control that moves whole words, al = its first word is a multiple of 16, con = the constant
    it holds (SPU byte order), ins = a control made by c?d / c?x that inserts so many bytes"""
    __slots__ = ('fin', 'msk', 'win', 'al', 'con', 'ins')
    def __init__(s, fin=0, msk=0, win=0, al=0, con=None, ins=None): s.fin, s.msk, s.win, s.al, s.con, s.ins = fin, msk, win, al, con or {}, ins or {}
    def kill(s, m):
        k = lambda d: {r: c for r, c in d.items() if not m >> r & 1}
        return Facts(s.fin & ~m, s.msk & ~m, s.win & ~m, s.al & ~m, k(s.con), k(s.ins))
    def meet(s, o):
        k = lambda d, e: {r: c for r, c in d.items() if e.get(r) == c}
        return Facts(s.fin & o.fin, s.msk & o.msk, s.win & o.win, s.al & o.al, k(s.con, o.con), k(s.ins, o.ins))
    def same(s, o): return all(getattr(s, x) == getattr(o, x) for x in Facts.__slots__)
INS = {'spu_cwd': 4, 'spu_cwx': 4, 'spu_cdd': 8, 'spu_cdx': 8, 'spu_chd': 2, 'spu_chx': 2, 'spu_cbd': 1, 'spu_cbx': 1}
def ins_const(f, a, F):
    """position of `c?d rN, k` when rN is known to be a multiple of 16 (the stack pointer), else None"""
    if len(a) != 2 or f not in ('spu_cwd', 'spu_cdd', 'spu_chd', 'spu_cbd'): return None
    m = GPR.fullmatch(a[0])
    return int(a[1], 0) & 15 if m and F.al >> int(m[1]) & 1 else None
def ins_bytes(n, pos):
    c = list(range(16, 32)); p = pos & ~(n - 1); s = {4: 0, 8: 0, 2: 2, 1: 3}[n]
    c[p:p + n] = range(s, s + n); return bytes(c)
def facts_out(t, F):
    d = defs(t)
    if not d: return F
    m = OPLINE.match(t); out = F.kill(d)
    if not m: return out
    f, bit = m[2], 1 << int(m[1]); a = [x.strip() for x in m[3].split(',')]
    g = [int(GPR.fullmatch(x)[1]) if GPR.fullmatch(x) else None for x in a]
    is_ = lambda v, i: i < len(g) and g[i] is not None and bool(v >> g[i] & 1)
    con = const_bytes(f, a[0]) if len(a) == 1 else None
    if f == 'spu_ori' and len(a) == 2 and a[1] == '0' and g[0] is not None: con = F.con.get(g[0])
    if f in INS:
        pos = ins_const(f, a, F)
        if pos is None:
            out.ins[int(m[1])] = INS[f]
            if INS[f] >= 4: out.win |= bit
            return out
        con = ins_bytes(INS[f], pos)
    if con:
        if con[3] & 15 == 0: out.al |= bit
        out.con[int(m[1])] = con
        if all(w[0] & 0x7F != 0x7F or not w[1] & 0x80 for w in words(con)): out.fin |= bit
        if all(w in (b'\0' * 4, b'\xFF' * 4) for w in words(con)): out.msk |= bit
        if ctl_sources(con) is not None: out.win |= bit
        return out
    fin = bool(fin_out(t, F.fin) & bit); msk = win = False
    if f in MASKOP: msk = True
    elif f == 'spu_ai' and int(a[1], 0) % 16 == 0 or f == 'spu_ori' and a[1] == '0':
        if is_(F.al, 0): out.al |= bit
        if f == 'spu_ori' and g[0] in F.ins: out.ins[int(m[1])] = F.ins[g[0]]
    elif f == 'spu_a' and is_(F.al, 0) and is_(F.al, 1): out.al |= bit
    elif f in ('spu_and', 'spu_or', 'spu_xor', 'spu_nor', 'spu_nand', 'spu_andc', 'spu_orc', 'spu_eqv'): msk = is_(F.msk, 0) and is_(F.msk, 1)
    if f == 'spu_ori' and a[1] == '0': msk, win = is_(F.msk, 0), is_(F.win, 0)
    if f == 'spu_and': fin = is_(F.fin, 0) or is_(F.fin, 1)             # clearing bits cannot make the exponent all ones
    elif f in ('spu_andc', 'spu_andi'): fin = is_(F.fin, 0)
    elif f in ('spu_or', 'spu_xor'):                                     # only the sign bit changes
        for i in (0, 1):
            c = F.con.get(g[i]) if len(g) == 2 and g[i] is not None else None
            if c and is_(F.fin, 1 - i) and all(w[0] & 0x7F == 0 and w[1] & 0x80 == 0 for w in words(c)): fin = True
    elif f == 'spu_selb': fin = is_(F.fin, 0) and is_(F.fin, 1) and is_(F.msk, 2)
    elif f == 'spu_shufb':
        c = F.con.get(g[2]) if len(g) == 3 and g[2] is not None else None
        if c is not None: s = ctl_sources(c); fin = s is not None and all(is_(F.fin, i) for i in s)
        else: fin = is_(F.win, 2) and is_(F.fin, 0) and is_(F.fin, 1)
    if fin: out.fin |= bit
    if msk: out.msk |= bit
    if win: out.win |= bit
    return out
def fin_out(t, fin):
    """mask of registers known to hold 4 finite floats after pure line t"""
    d = defs(t)
    if not d: return fin
    m = OPLINE.match(t); out = fin & ~d
    if m:
        f, args = m[2], m[3]; a = [x.strip() for x in args.split(',')]
        g = [int(GPR.fullmatch(x)[1]) if GPR.fullmatch(x) else None for x in a]
        isfin = g[0] is not None and fin >> g[0] & 1
        ok = f in FOP or f in ('spu_csflt', 'spu_cuflt') or finite_const(f, args)
        if f in ('spu_rotqbyi', 'spu_shlqbyi') and isfin:            # whole words move (zeros shift in)
            try: ok = int(a[1], 0) % 4 == 0
            except ValueError: ok = False
        if f in ('spu_ori', 'spu_ai') and isfin and a[1] == '0': ok = True
        if ok: out |= 1 << int(m[1])
    return out

# --- which registers does anybody still need? ---------------------------------------------------------------------
# At a call, a tail transfer or an interrupt exit the answer comes from the code itself (summaries of every region of
# the module, to a fixpoint). Only at `bi $r0` the callers may be unknown: there the SPU calling convention is used --
# the caller may read the link/stack registers, the callee-saved r80-r127 and the return values. RET_KEEP keeps r3-r11
# plus every register that ANY lifted caller in the module reads after a call (solve() adds those), so code with its
# own convention keeps what it uses. `bi $rN` helpers and unknown targets keep everything.
# --poison writes a pattern to every register that is not kept, instead of leaving the old value: a replay that is
# still identical shows nobody read them.
ALL = (1 << 128) - 1
VOL = mask(range(2, 80))
RET_KEEP = ALL & ~VOL | mask(range(3, 12))
PTR_ARGS = mask(range(2, 12))          # a call through a pointer reads at most these below r80 (plus the kept ones)
def w_all(w): return w == 'all'

class Region:
    """lowered lines of one region + what the analysis needs from each line"""
    def __init__(R, M, h, S, heads):
        R.h, R.L = h, lower(M, h, S, heads)
        L = R.L; n = len(L); lab = {l.text: i for i, l in enumerate(L) if l.k == 'l'}
        R.succ = [([i + 1] if l.cond else []) + [lab[l.to]] if l.k == 'g' else [i + 1] + [lab[t] for t in l.to] if l.k == 's' else [] if l.k == 'r' else [i + 1] for i, l in enumerate(L)]
        seen = [False] * (n + 1); W = [0]
        while W:
            i = W.pop()
            if seen[i]: continue
            seen[i] = True
            if i < n: W += R.succ[i]
        R.seen = seen
        R.C = [(regs(l.cond) if l.cond else 0) | (regs(l.text) if l.k == 's' else 0) for l in L]
        R.U = [uses(l.text) if l.k in 'phx' else 0 for l in L]
        R.D = [defs(l.text) if l.k in 'phx' else 0 for l in L]
        # `bi $r0` closing a loop whose head is not in this region is not a return
        stray = any(x not in S and x not in M.calls for a in S for x in M.ILA[a])
        R.N = []                 # where control goes: None | 'all' | 'ret' | 'stop' | 'ptr' (call through a pointer) | ('b', line) | ('h', head) | ('call', head)
        for l in L:
            w = None
            if l.k in ('c', 'r', 'x', 'ci'):
                w = 'all'; t = l.text
                m = re.search(r'g_spu_trampoline_fn = \w+_rc_spu_func_([0-9A-F]{8}); return;$', t)
                if l.k in 'cr' and m and 'B%X' % int(m[1], 16) in lab: w = ('b', lab['B%X' % int(m[1], 16)])
                elif l.k in 'cr' and re.search(r'\bSPU_RET\(ctx\);$', t): w = 'all' if stray else 'ret'
                elif l.k in 'cr' and re.search(r'\bspu_stop\(ctx\); return;$', t): w = 'stop'
                elif l.k == 'x' and 'host_depth++' in t: w = 'ptr'
                m = re.search(r'\bSPU_(?:PLUG_)?XFER\(ctx, \w+_r[gc]_spu_func_([0-9A-F]{8})\)', t)
                if l.k in 'cr' and m: w = ('h', int(m[1], 16))
                m = re.search(r'host_depth\+\+; (?:g_spu_frag_delta = _rd; )?\w+_r[gc]_spu_func_([0-9A-F]{8})\(ctx\);', t)
                if l.k == 'x' and m: w = ('call', int(m[1], 16))
                m = re.search(r'/\* rest of call ([0-9A-F]+) \*/$', t)
                if l.k == 'x' and m: w = ('slow', int(m[1], 16))       # the rest of an inlined callee, run by the old code
            R.N.append(w)
        R.preds = set(w[1] for i, w in enumerate(R.N) if isinstance(w, tuple) and w[0] in ('h', 'call', 'slow') and seen[i])

    def alive(R, S, keep, seen_only=False):
        """registers whose GUEST value matters before each line (seen_only: count only reads that are in the code)"""
        L, n = R.L, len(R.L); A = [0] * (n + 1); ch = True
        while ch:
            ch = False
            for i in range(n - 1, -1, -1):
                if not R.seen[i]: continue
                l = L[i]; o = 0
                for j in R.succ[i]: o |= A[j]
                if l.k in 'ph': v = R.U[i] | o & ~R.D[i]
                elif l.k in ('g', 'l', 's'): v = R.C[i] | o
                elif l.k == 'x':
                    w = R.N[i]
                    v = (0 if seen_only else ALL) | o if w == 'all' else (0 if seen_only else PTR_ARGS | keep) & ~R.D[i] | R.U[i] | o & ~R.D[i] if w == 'ptr' else S[w[1]][0] | o if w[0] == 'slow' else S[w[1]][0] & ~R.D[i] | R.U[i] | o & ~S[w[1]][2] & ~R.D[i]
                else: v = R.C[i] | (0 if seen_only and w_all(R.N[i]) else R.need(i, A, S, keep)) | o
                if v != A[i]: A[i] = v; ch = True
        return A
    def need(R, i, A, S, keep):
        """registers that must be right in ctx when line i leaves"""
        w = R.N[i]
        if w == 'ret': return keep
        if w == 'stop': return 0
        if isinstance(w, tuple): return A[w[1]] if w[0] == 'b' else S[w[1]][0]
        return ALL
    def summary(R, S, keep):
        A = R.alive(S, keep); may = 0; n = len(R.L)
        must = [None] * (n + 1); must[0] = 0; W = [0]; out = ALL
        for i, l in enumerate(R.L):
            if not R.seen[i]: continue
            may |= R.D[i]; w = R.N[i]
            if isinstance(w, tuple) and w[0] in ('h', 'call', 'slow'): may |= S[w[1]][1]
            elif w in ('all', 'ptr'): may = ALL
        while W:
            i = W.pop()
            if i >= n: continue
            m = must[i] | R.D[i]; w = R.N[i]
            if isinstance(w, tuple) and w[0] == 'call': m |= S[w[1]][2]
            for j in R.succ[i]:
                k = m if must[j] is None else must[j] & m
                if k != must[j]: must[j] = k; W.append(j)
        for i, l in enumerate(R.L):
            w = R.N[i]
            if l.k in 'cr' and R.seen[i] and must[i] is not None:
                if isinstance(w, tuple): out &= ALL if w[0] == 'b' else must[i] | S[w[1]][2]
                elif w != 'stop': out &= must[i]
        return A[0], may, out
    def facts(R, S, PA):
        """r1 is a multiple of 16 at the top (emit() tests it) and stays one through callees that keep it so (PA)"""
        n = len(R.L); K = [None] * (n + 1); K[0] = Facts(al=2); W = [0]
        while W:
            i = W.pop()
            if i >= n: continue
            l, f = R.L[i], K[i]
            if l.k == 'p': f = facts_out(l.text, f)
            elif l.k == 'h': f = f.kill(R.D[i])
            elif l.k == 'x':
                al = f.al & 2 if isinstance(R.N[i], tuple) and PA.get(R.N[i][1]) and not R.D[i] & 2 else 0
                f = f.kill(ALL if R.N[i] in ('all', 'ptr') else S[R.N[i][1]][1] | R.D[i]); f.al |= al
            elif l.k == 'ci': f = Facts()
            for j in R.succ[i]:
                nf = f if K[j] is None else K[j].meet(f)
                if K[j] is None or not nf.same(K[j]): K[j] = nf; W.append(j)
        return K
    def keeps_aligned(R, S, PA):
        """does r1 stay a multiple of 16 up to every return of this region?"""
        K = R.facts(S, PA)
        for i, l in enumerate(R.L):
            w = R.N[i]
            if not R.seen[i] or l.k not in 'cr' or w == 'stop' or isinstance(w, tuple) and w[0] == 'b': continue
            if not (w == 'ret' or isinstance(w, tuple) and PA.get(w[1])) or not K[i] or not K[i].al & 2: return False
        return True
    def flow(R, S, keep):
        """per line: registers to store before it, registers to load after it, finite floats before it; and the loads at the top"""
        L, n = R.L, len(R.L); A = R.alive(S, keep)
        din = [None] * (n + 1); din[0] = 0; W = [0]
        def may(i): return ALL if R.N[i] in ('all', 'ptr') else S[R.N[i][1]][1] | R.D[i]
        def store(i):
            l = L[i]
            if l.k == 'x':
                if R.N[i] == 'all' or R.N[i][0] == 'slow': return din[i]
                o = 0
                for j in R.succ[i]: o |= A[j]
                return din[i] & ((PTR_ARGS | keep if R.N[i] == 'ptr' else S[R.N[i][1]][0]) | R.U[i] | o & may(i))
            if l.k == 'ci': return din[i]
            return din[i] & R.need(i, A, S, keep) if l.k in 'cr' else 0
        while W:
            i = W.pop()
            if i >= n: continue
            l, d = L[i], din[i]
            if l.k in 'ph': d |= R.D[i]
            elif l.k == 'x': d &= ~store(i) & ~may(i)
            for j in R.succ[i]:
                nd = d if din[j] is None else din[j] | d
                if nd != din[j]: din[j] = nd; W.append(j)
        st = [store(i) if R.seen[i] and L[i].k in ('x', 'ci', 'c', 'r') else 0 for i in range(n)]
        live = [0] * (n + 1); ch = True          # registers whose LOCAL is read later
        while ch:
            ch = False
            for i in range(n - 1, -1, -1):
                if not R.seen[i]: continue
                l = L[i]; o = 0
                for j in R.succ[i]: o |= live[j]
                if l.k in 'ph': v = R.U[i] | o & ~R.D[i]
                elif l.k in ('g', 'l', 's'): v = R.C[i] | o
                elif l.k == 'x': v = st[i] | o & ~may(i)
                else: v = R.C[i] | st[i] | o
                if v != live[i]: live[i] = v; ch = True
        ld = [live[i + 1] & may(i) if L[i].k == 'x' and R.seen[i] else live[i + 1] if L[i].k == 'ci' else 0 for i in range(n)]
        return st, ld, live[0], din, A

def solve(M, heads):
    """summaries of all regions (live-in, may-write, must-write) and the registers kept at a return"""
    # Every block must be reachable from the head of some region: a block that is only listed (its address is loaded or
    # sits in a table, but no jump in the region uses it) would never be looked at below, and registers its code reads
    # after calls would be dropped. Such blocks become heads.
    while True:
        G = {h: Region(M, h, S, heads) for h, S in heads.items()}
        got = set(int(l.text[1:], 16) for R in G.values() for i, l in enumerate(R.L) if l.k == 'l' and '_' not in l.text and R.seen[i])
        lost = sorted(set(M.F) - got)
        if not lost: break
        while lost:                 # one at a time: a new region usually reaches the others
            h = lost[0]; heads[h] = M.region(h, M.cap)
            R = Region(M, h, heads[h], heads)
            now = set(int(l.text[1:], 16) for i, l in enumerate(R.L) if l.k == 'l' and '_' not in l.text and R.seen[i])
            lost = [x for x in lost if x not in now]
    S = {h: (0, 0, ALL) for h in G}; rev = {h: set() for h in G}
    for h, R in G.items():
        for t in R.preds: rev[t].add(h)
    keep = RET_KEEP
    while True:
        W = set(G)
        while W:
            h = W.pop(); v = G[h].summary(S, keep)
            if v != S[h]: S[h] = v; W |= rev[h]
        rv = 0; Z = {h: (0, S[h][1], S[h][2]) for h in G}; W = set(G)       # live-in again, counting only real reads
        while W:
            h = W.pop(); v = G[h].alive(Z, keep, True)[0]
            if v != Z[h][0]: Z[h] = (v,) + Z[h][1:]; W |= rev[h]
        for R in G.values():
            A = R.alive(Z, keep, True)
            for i, l in enumerate(R.L):
                if R.seen[i] and l.k in ('x', 'ci') and ('host_depth++' in l.text or R.N[i][0] == 'slow'):
                    rv |= A[i + 1] & ~R.D[i] & (S[R.N[i][1]][1] if isinstance(R.N[i], tuple) else ALL)
                # past an inlined callee: the old code can make the same call for real and read the same registers after it
                if R.seen[i] and l.k == 'l' and l.pre: rv |= A[i] & S[int(l.pre, 16)][1]
        if not rv & ~keep: return G, S, keep
        keep |= rv

def aligned(G, S):
    """the regions that keep the stack pointer a multiple of 16 (greatest fixpoint: assume all, drop the ones that fail)"""
    PA = {h: True for h in G}
    while True:
        bad = [h for h in G if PA[h] and not G[h].keeps_aligned(S, PA)]
        if not bad: return PA
        for h in bad: PA[h] = False

def emit(M, h, R, S, keep, st):
    L = R.L; store, load, top, din, A = R.flow(S, keep)
    K = R.facts(S, M.PA); used_al = False
    def sp(i):
        t = ''.join('ctx->gpr[%d] = r%d; ' % (x, x) for x in bits(store[i]))
        if POISON and (L[i].k in 'cr' or R.N[i] == 'ptr'): t += ''.join('ctx->gpr[%d] = spu_ila(0x2BAD%d); ' % (x, x % 10) for x in bits(din[i] & ~store[i]))
        return t
    ld = lambda v: ''.join('r%d = ctx->gpr[%d]; ' % (x, x) for x in bits(v))
    allr = top
    for i, l in enumerate(L):
        if R.seen[i]: allr |= (R.U[i] | R.D[i] if l.k in 'ph' else 0) | R.C[i] | store[i] | load[i]
    out = ['void %s_rg_spu_func_%08X(spu_context* ctx) {' % (M.P, h), '\t(void)0;'] + (['\tconst uint32_t _rd = g_spu_frag_delta; (void)_rd;'] if M.plug else [])
    cnt = lambda i, what: ('SPU_RG_CNT(%d) ' % st['cid'].setdefault((h, i, what), len(st['cid']))) if st['count'] else ''
    if allr: out.append('\tu128 ' + ', '.join('r%d%s' % (x, ' = ctx->gpr[%d]' % x if top >> x & 1 else '') for x in bits(allr)) + ';')
    si = sorted(set(re.findall(r'\b_si\d+\b', ' '.join(l.text for l in L))), key=lambda x: int(x[3:]))
    if si: out.append('\tint32_t ' + ', '.join(si) + ';')
    used_lab = set(l.to for i, l in enumerate(L) if l.k == 'g' and R.seen[i]) | set(t for i, l in enumerate(L) if l.k == 's' and R.seen[i] for t in l.to)
    new = True                       # a straight run of lines starts here
    for i, l in enumerate(L):
        if not R.seen[i]: st['dead'] += 1; continue
        if l.k == 'l':
            if l.text in used_lab: out.append('%s: ;' % l.text); new = True
            continue
        if new and st['count']: out.append('\t' + cnt(i, 'run'))
        new = l.k in ('g', 'c', 'ci', 's')
        if l.k == 'g':
            out.append('\t' + ('if (%s) ' % loc(l.cond) if l.cond else '') + ('{ %sgoto %s; }' % (l.pre, l.to) if l.pre else 'goto %s;' % l.to))
        elif l.k == 'p':
            t = l.text; m = OPLINE.match(t)
            if m and m[2] in FLEAN: t = t.replace(m[2] + '(', m[2] + '_lean(', 1)
            elif 0:
                g = [GPR.fullmatch(x.strip()) for x in m[3].split(',')]
                if all(g):
                    k = sum(1 << q for q, x in enumerate(g) if not K[i].fin >> int(x[1]) & 1); c = bin(k).count('1')
                    st['clamp'] += c; st['noclamp'] += len(g) - c
                    t = 'ctx->gpr[%s] = %s_k(%s, %d);' % (m[1], m[2], m[3], k)
            elif m and m[2] in INS:
                a = [x.strip() for x in m[3].split(',')]; pos = ins_const(m[2], a, K[i])
                if pos is not None: t = 'ctx->gpr[%s] = %s_pos(%d);' % (m[1], m[2], pos); used_al = True
            elif m and m[2] == 'spu_shufb':
                x = GPR.fullmatch(m[3].split(',')[2].strip())
                if x and int(x[1]) in K[i].ins: t = 'ctx->gpr[%s] = spu_shufb_i%d(%s);' % (m[1], K[i].ins[int(x[1])], m[3])
            out.append('\t' + loc(t))
        elif l.k == 's': out.append('\tif (%s) switch (%s & SPU_LS_MASK) { %s default: break; }' % (loc(l.cond), loc(l.text), ' '.join('case 0x%su: goto %s;' % (t[1:], t) for t in l.to)))
        elif l.k == 'h': out.append('\t' + loc(l.text))
        elif l.k == 'c': out.append('\tif (%s) { %s%s%s }' % (loc(l.cond), cnt(i, 'exit'), sp(i), l.text))
        elif l.k == 'ci': out.append('\tif (%s) { %s%s %s}' % (loc(l.cond), sp(i), l.text, ld(load[i])))
        elif l.k == 'r': out.append('\t' + sp(i) + l.text)
        else:
            out.append('\t' + sp(i) + l.text); out.append('\t' + ld(load[i]))
        if l.k in ('x', 'c', 'r', 'ci'): st['store'] += bin(store[i]).count('1'); st['drop'] += bin(din[i] & ~store[i]).count('1')
    out.append('}')
    if used_al:                 # not a multiple of 16: the old code, which looks at the address every time
        out.insert(1, '\tif (__builtin_expect(ctx->gpr[1]._u32[0] & 15, 0)) { __attribute__((musttail)) return %s_rc_spu_func_%08X(ctx); }' % (M.P, h))
        M.al.add(h)
    st['lines'] += len(out)
    return '\n'.join(out)

def patch_lift(path, P, heads, al, nat):
    """one gate line per region head in the optimised lift, after its native hook"""
    s0 = s = open(path, encoding='utf-8', errors='surrogateescape').read()
    s = re.sub(r'^[^\n]*' + re.escape(MARK) + r'\n', '', s, flags=re.M); n = 0
    decl = 'extern int g_spu_rg; %s\n' % MARK
    out = []; W = s.split('\n'); k = 0; pend = None
    for l in W:
        m = re.match(r'^void ' + re.escape(P) + r'_spu_func_([0-9A-F]{8})\(spu_context\* ctx\) \{$', l)
        if m and int(m[1], 16) in heads: pend = int(m[1], 16)
        out.append(l)
        if pend is not None and (pend not in nat and m or pend in nat and 'spu_native_entry(ctx' in l):
            h = pend; pend = None; n += 1
            out.append('\tif (__builtin_expect(g_spu_rg > 0%s, 1)) { __attribute__((musttail)) return %s_rg_spu_func_%08X(ctx); } %s' % (' && !(ctx->gpr[1]._u32[0] & 15)' if h in al else '', P, h, MARK))
    assert n == len(heads) and pend is None, (path, n, len(heads), pend)
    decl += ''.join('extern void %s_rg_spu_func_%08X(spu_context* ctx); %s\n' % (P, h, MARK) for h in sorted(heads))
    s = '\n'.join(out); i = s.index('\n', s.rindex('#include "', 0, 4000)) + 1; s = s[:i] + decl + s[i:]
    if s != s0: open(path, 'w', encoding='utf-8', errors='surrogateescape', newline='\n').write(s)

PRE = '''/* GENERATED by engine/tools/spu_regions.py from a plain lift -- one function per region */
%s#include "../%s/spu_recomp.h"
#include "../../runtime/spu/spu_helpers.h"
#include "spu_region.h"
%s
'''
def write_if_changed(path, s):
    b = s.encode('utf-8', 'surrogateescape')
    if not os.path.exists(path) or open(path, 'rb').read() != b: open(path, 'wb').write(b)

def process(plain, root, P, cap):
    M = Module(os.path.join(plain, P, 'spu_recomp.c'), P)
    M.cap = cap; R = M.heads(cap); st = dict(dead=0, clamp=0, noclamp=0, lines=0, store=0, drop=0, count=False, cid={})
    G, S, keep = solve(M, R); M.PA = aligned(G, S); M.al = set()
    body = [emit(M, h, G[h], S, keep, st) for h in sorted(R)]
    txt = '\n\n'.join(body)
    txt = re.sub(re.escape(P) + r'_rc_spu_func_', P + '_spu_func_', txt)
    decl = ['void %s_rg_spu_func_%08X(spu_context* ctx);' % (P, a) for a in sorted(R)]
    decl += ['u128 %s(spu_context* ctx);' % f_[0] for f_ in LOOPS.values()]
    pre = PRE % ('#pragma STDC FENV_ACCESS ON   /* :round */\n#pragma clang fp exceptions(ignore)\n' if ROUND else '', P, '\n'.join(decl))
    d = os.path.join(root, 'rg_' + P); os.makedirs(d, exist_ok=True)
    write_if_changed(os.path.join(d, 'spu_recomp.c'), pre + '\n' + txt + '\n')
    patch_lift(os.path.join(root, P, 'spu_recomp.c'), P, set(R), M.al, M.nat)
    print('%-28s %4d blocks -> %3d regions, %6d lines (largest %d blocks), exit stores %d kept %d dropped, extra return registers %s' %
          (P, len(M.F), len(R), st['lines'], max(len(S) for S in R.values()), st['store'], st['drop'], bits(keep & ~RET_KEEP) or '-'))

def natives(path):
    N = {}
    for l in open(path, encoding='utf-8') if path != '-' else []:
        w = l.split('#')[0].split()
        if len(w) > 1 and w[0].startswith('jobmod_'):
            for x in w[1:]: N.setdefault(w[0], {})[int(x.split(':')[0], 16)] = int(x.split(':')[1], 16) if ':' in x else None
    return N

def main():
    global POISON, INLINE, ONCE, THREADED, ROUND, NATIVES, HEADS, LOOPS
    cap = 3000; a = sys.argv[1:]
    if '--poison' in a: POISON = True; a.remove('--poison')
    if '--max-lines' in a: i = a.index('--max-lines'); cap = int(a[i + 1]); del a[i:i + 2]
    NATIVES = natives(a[2])
    for P in a[3:]:
        P, *opt = P.split(':'); INLINE = 'inline' in opt; ONCE = 'once' in opt; THREADED = 'thread' in opt; ROUND = 'round' in opt; HEADS = set(int(x, 16) for o in opt if o.startswith('head=') for x in o[5:].split('+'))
        LOOPS = {}
        for q in (o[5:].split('/') for o in opt if o.startswith('loop=')):      # loop=<block>+<block>/<function>/<registers in>/<out>[/<r>.<r>.<block>: goes on there when the two are equal]
            e = q[4].split('.') if len(q) > 4 else None
            for x in q[0].split('+'): LOOPS[int(x, 16)] = (q[1], [int(r) for r in q[2].split('.')], [int(r) for r in q[3].split('.')], (int(e[0]), int(e[1]), int(e[2], 16)) if e else None)
        process(a[0], a[1], P, cap)
if __name__ == '__main__': main()
