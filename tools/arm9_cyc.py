"""Rough ARM946E-S cycle model over a qemu-arm -d in_asm,exec,nochain log.
usage: arm9_cyc.py LOG ELF PIXELS [function-regex]
Per function: instructions and cycles a pixel. Model: 1 cycle an instruction;
taken branch / pc written +2; mul/mla 2 (+1 if the next uses the result);
ldr +1 if the next instruction uses the loaded register; ldrb/ldrh/ldrsb/ldrsh
+2 if the next uses it, +1 if the one after; ldm/stm one a register; shift by
register +1. No cache misses (the camera measures those)."""
import sys, re, collections, subprocess
log, elf, px = sys.argv[1], sys.argv[2], float(sys.argv[3])
dis = {}
for l in subprocess.run(['arm-none-eabi-objdump', '-d', '--no-show-raw-insn', elf], capture_output=True, text=True).stdout.split('\n'):
    m = re.match(r'\s+([0-9a-f]+):\s+(\S+)\s*([^;<]*)', l)
    if m: dis[int(m.group(1), 16)] = (m.group(2), m.group(3).strip())
tbs, seq = {}, []
start = None; n = 0
for line in open(log, errors='replace'):
    if line.startswith('IN:'): start = None; n = 0
    elif re.match(r'^0x[0-9a-f]+:', line):
        if start is None: start = int(line.split(':')[0], 16)
    elif line.startswith('OBJD-T:'):
        n += len(line.split(':', 1)[1].strip()) // 8; tbs[start] = n
    elif line.startswith('Trace'):
        m = re.search(r'\[[0-9a-f]+/([0-9a-f]+)/', line)
        if m: seq.append(int(m.group(1), 16))
COND = r'(eq|ne|cs|cc|mi|pl|vs|vc|hi|ls|ge|lt|gt|le|al|hs|lo)?'
REG = re.compile(r'\b(r1[0-5]|r[0-9]|sl|fp|ip|sp|lr|pc)\b')
def base(mn):
    for b in ('ldrsb', 'ldrsh', 'ldrb', 'ldrh', 'ldrd', 'ldr', 'strb', 'strh', 'strd', 'str', 'ldm', 'stm', 'push', 'pop',
              'smlabb', 'smulbb', 'smla', 'smul', 'umull', 'smull', 'umlal', 'smlal', 'mul', 'mla', 'b', 'bl', 'bx', 'blx',
              'mov', 'mvn', 'add', 'adc', 'sub', 'sbc', 'rsb', 'rsc', 'and', 'orr', 'eor', 'bic', 'cmp', 'cmn', 'tst', 'teq', 'clz', 'qadd', 'qsub'):
        if re.fullmatch(b + r's?' + COND + r'(ia|ib|da|db|fd|ed|fa|ea)?(\.w|\.n)?', mn) or re.fullmatch(b + COND + r's?(\.w)?', mn):
            return b
    return mn
def regs(ops): return REG.findall(ops)
info = {}
def ins(a):
    if a in info: return info[a]
    mn, ops = dis.get(a, ('?', ''))
    b = base(mn); rs = regs(ops)
    dst, src = None, rs
    if b in ('ldr', 'ldrb', 'ldrh', 'ldrsb', 'ldrsh'):
        dst, src = rs[0] if rs else None, rs[1:]
    elif b in ('mul', 'mla', 'smul', 'smla', 'smulbb', 'smlabb', 'mov', 'mvn', 'add', 'adc', 'sub', 'sbc', 'rsb', 'rsc', 'and', 'orr', 'eor', 'bic', 'clz', 'qadd', 'qsub'):
        dst, src = rs[0] if rs else None, rs[1:]
    c = 1
    if b in ('mul', 'mla', 'smull', 'umull', 'smlal', 'umlal'): c = 2 if b in ('mul', 'mla') else 3
    if b in ('ldm', 'stm', 'push', 'pop'): c = max(2, len(rs) - (1 if '!' in ops or b in ('ldm', 'stm') else 0))
    if re.search(r'(lsl|lsr|asr|ror) (r1[0-5]|r[0-9]|ip|lr|sl|fp)', ops): c += 1
    if dst == 'pc' or (b in ('pop', 'ldm') and 'pc' in rs): c += 2
    lat = {'ldr': 1, 'ldrb': 2, 'ldrh': 2, 'ldrsb': 2, 'ldrsh': 2, 'mul': 1, 'mla': 1, 'smul': 1, 'smla': 1, 'smulbb': 1, 'smlabb': 1}.get(b, 0)
    info[a] = (b, dst, set(src), c, lat, mn)
    return info[a]
addr2fn = {}
syms = []
for l in subprocess.run(['arm-none-eabi-nm', '-n', elf], capture_output=True, text=True).stdout.split('\n'):
    p = l.split()
    if len(p) == 3 and p[1] in 'tT': syms.append((int(p[0], 16), p[2]))
import bisect
sa = [s[0] for s in syms]
def fn(a):
    i = bisect.bisect_right(sa, a) - 1
    return syms[i][1] if i >= 0 else '?'
ic, cy = collections.Counter(), collections.Counter()
pa_i, pa_c = collections.Counter(), collections.Counter()
for k, s in enumerate(seq):
    n = tbs.get(s, 0)
    nxt = seq[k + 1] if k + 1 < len(seq) else None
    f = fn(s)
    pend = []          # (reg, cycles of stall if used now)
    for i in range(n):
        a = s + 4 * i
        b, dst, src, c, lat, mn = ins(a)
        st = 0
        for r, l, age in pend:
            if r in src: st = max(st, l - age)
        c += max(0, st)
        if i == n - 1 and b in ('b', 'bl', 'bx', 'blx') and nxt is not None and nxt != a + 4: c += 2
        pend = [(r, l, age + 1) for r, l, age in pend if l - age - 1 > 0]
        if dst and lat: pend.append((dst, lat, 0))
        ic[f] += 1; cy[f] += c; pa_i[a] += 1; pa_c[a] += c
pat = re.compile(sys.argv[4]) if len(sys.argv) > 4 else None
ti = tc = 0
for f, v in ic.most_common(25):
    if pat and not pat.search(f): continue
    ti += v; tc += cy[f]
    print('%7.1f instr/px %7.1f cyc/px  %s' % (v / px, cy[f] / px, f))
print('%7.1f instr/px %7.1f cyc/px  total shown' % (ti / px, tc / px))

import os
if os.environ.get('LINES'):
    addrs = sorted(a for a in pa_i if re.search(os.environ['LINES'], fn(a)))
    out = subprocess.run(['arm-none-eabi-addr2line', '-i', '-e', elf] + ['0x%x' % a for a in addrs], capture_output=True, text=True).stdout
    # with -i, inlined frames give several lines an address; take the first (innermost)
    lines = subprocess.run(['arm-none-eabi-addr2line', '-e', elf] + ['0x%x' % a for a in addrs], capture_output=True, text=True).stdout.split('\n')
    bl_i, bl_c = collections.Counter(), collections.Counter()
    for a, l in zip(addrs, lines):
        k = os.path.basename(l.split(' ')[0])
        bl_i[k] += pa_i[a]; bl_c[k] += pa_c[a]
    for k, v in sorted(bl_c.items(), key=lambda t: -t[1])[:40]:
        print('%7.1f instr/px %7.1f cyc/px  %s' % (bl_i[k] / px, v / px, k))
