#!/usr/bin/env python3
"""lift_relocmods.py EBOOT.elf [--out spu] [--first-image-id 300]

Position-independent SPU blobs ("plugins"): the game streams them to a different local-store address on every
run, so a lift at a fixed address never matches them. Each one is lifted at LS 0 in --relocatable mode and
registered at its guest address; the GET that loads it makes the lift resident wherever it landed.

The blobs are found by their header, twelve words: four `ila` (the GUID), an entry point, the blob's size, 0 or 0x80,
the first entry point (always 0x40), two more entry points, 0, 1. The job that loads a blob calls it at these entries.
The game loads a blob without its header, so the lift and its registration start behind it; the names keep the
blob's own address.
"""
import argparse, os, re, struct, subprocess, sys

here = os.path.dirname(os.path.abspath(__file__))
toolkit = os.environ.get('PS3RECOMP', os.path.join(here, '..', '..', 'engine'))
sys.path.insert(0, os.path.join(toolkit, 'tools'))
import lift_jobmods as lj          # noqa: E402  (manual_link_targets, switch_table_targets)
from wrap_spu_elf import wrap      # noqa: E402

HEADER = 0x30
INC_RE = re.compile(r'#include "(?:\.\./)+runtime/spu/')


def find_blobs(d):
    """[(file offset, size, entry points)], header included"""
    out = []
    for o in range(0, len(d) - 0x30, 0x10):
        w = struct.unpack_from('>12I', d, o)
        if (all(x >> 25 == 0x21 for x in w[:4]) and w[7] == 0x40 and w[10] == 0 and w[11] == 1
                and all(0x40 < x < w[5] and x % 4 == 0 for x in (w[4], w[8], w[9])) and o + w[5] <= len(d)):
            out.append((o, w[5], (w[7], w[4], w[8], w[9])))
    return out


def computed_call_targets(blob):
    """Functions a blob reaches through an address it computes: `ila rX, offset`, `a rX, rX, base`, `bisl r0, rX` (or
    `bi`). Every blob calls its main function this way, so no branch names it. Offsets count from the blob's start."""
    words = struct.unpack_from(f'>{len(blob) // 4}I', blob)
    out = set()
    for i in range(HEADER // 4, len(words)):
        if words[i] >> 25 != 0x21:                              # ila
            continue
        reg, off = words[i] & 0x7F, words[i] >> 7 & 0x3FFFF
        if off % 4 or not HEADER <= off < len(blob):
            continue
        holds, based = {reg}, False                             # registers that hold the address
        for w in words[i + 1:i + 13]:
            rt, ra, rb = w & 0x7F, w >> 7 & 0x7F, w >> 14 & 0x7F
            if w >> 21 == 0x0C0 and (ra in holds or rb in holds):    # a
                holds, based = {rt}, True
            elif w >> 21 in (0x1A8, 0x1A9):                          # bi, bisl
                if based and ra in holds:
                    out.add(off)
                break
    return sorted(out)


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument('eboot')
    ap.add_argument('--out', default=os.path.join(here, '..', 'spu'))
    ap.add_argument('--first-image-id', type=int, default=300)
    ap.add_argument('--va-offset', type=lambda x: int(x, 0), default=0x10000,
                    help='guest address = file offset + this (the first PT_LOAD)')
    ap.add_argument('--extra', default='',
                    help='comma-separated EA+offset pairs "0xEA:0xOFF" to add as entries '
                         '(interpreter entries seen inside a resident blob)')
    ap.add_argument('--name', action='append', default=[], metavar='FOUND=NAME',
                    help='call relocmod_<address> another name: the same blob in another edition keeps the one natives/spu knows')
    a = ap.parse_args()
    names = dict(n.split('=') for n in a.name)

    d = open(a.eboot, 'rb').read()
    blobs = find_blobs(d)
    if not blobs:
        sys.exit('no relocatable SPU blobs in this EBOOT')
    extra = {}
    for tok in filter(None, (t.strip() for t in a.extra.split(','))):
        ea, off = (int(x, 0) for x in tok.split(':'))
        extra.setdefault(ea, set()).add(off)

    regs = []
    for n, (s, span, entries) in enumerate(blobs):
        ea = s + a.va_offset
        blob = d[s:s + span]
        raw = blob[HEADER:]
        name = f'relocmod_{ea:08x}'
        name = names.get(name, name)
        prefix = name + '_'
        outsub = os.path.join(a.out, name)
        os.makedirs(outsub, exist_ok=True)
        tmp = os.path.join(a.out, f'_tmp_{name}.elf')
        with open(tmp, 'wb') as f:
            f.write(wrap(raw, base=0, entry=0))
        points = {HEADER, *entries, *extra.get(ea, ()), *computed_call_targets(blob),
                  *lj.manual_link_targets(blob, base=0), *lj.switch_table_targets(blob, base=0)}
        extras = {hex(x - HEADER) for x in points}
        cmd = [sys.executable, os.path.join(toolkit, 'tools', 'spu_lifter.py'), '--auto-functions', tmp,
               '--base', '0', '--relocatable', '--symbol-prefix', prefix, '-o', outsub,
               '--source-name', 'spu_recomp.c', '--header-name', 'spu_recomp.h',
               '--code-end', hex(len(raw)), '--extra-funcs', ','.join(sorted(extras, key=lambda x: int(x, 16)))]
        r = subprocess.run(cmd, capture_output=True, text=True)
        os.remove(tmp)
        if r.returncode != 0:
            sys.exit(f'{name}: lift failed\n{r.stderr[-3000:]}')
        for fn in ('spu_recomp.c', 'spu_recomp.h'):
            p = os.path.join(outsub, fn)
            t = open(p).read()
            open(p, 'w').write(INC_RE.sub('#include "', t))
        funcs = next((l.strip() for l in r.stdout.splitlines() if l.strip().endswith('function(s) lifted')), '?')
        img = a.first_image_id + n
        print(f'  {name}: file+0x{s:X} span 0x{span:X} -> image {img}, {funcs}')
        regs.append((name, prefix, ea + HEADER, len(raw), img))

    reg = os.path.join(a.out, 'relocmods_register.c')
    L = ['/* relocmods_register.c -- GENERATED by tools/lift_relocmods.py.',
         ' * Position-independent SPU job code streamed from the EBOOT to a different',
         ' * local-store address on every run. Lifted at LS 0 in --relocatable mode and',
         ' * registered as relocatable code regions at their guest addresses: the GET',
         ' * that loads one makes its lift resident wherever it landed. */',
         '#include <stdint.h>', '',
         'extern void spu_begin_image(int image_id);',
         'extern void spu_overlay_register_region_reloc(uint32_t content_ea, uint32_t span, int image_id);']
    L += [f'extern void {p}spu_recomp_register(void);' for _, p, _, _, _ in regs]
    L += ['', '__attribute__((constructor)) static void infamous1_relocmods_register(void)', '{',
          '    /* PS3_RELOCMODS=0 leaves them to the interpreter (A/B comparisons). */',
          '    { extern char* getenv(const char*); const char* e = getenv("PS3_RELOCMODS");',
          '      if (e && e[0] == \'0\') return; }']
    for name, p, ea, span, img in regs:
        L.append(f'    spu_begin_image({img}); {p}spu_recomp_register();')
        L.append(f'    spu_overlay_register_region_reloc(0x{ea:08X}u, 0x{span:X}u, {img});   /* {name} */')
    L += ['    spu_begin_image(0);', '}', '']
    open(reg, 'w').write('\n'.join(L))
    print(f'wrote {reg} ({len(regs)} modules)')


if __name__ == '__main__':
    main()
