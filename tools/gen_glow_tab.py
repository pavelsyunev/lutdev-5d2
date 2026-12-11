#!/usr/bin/env python3
"""Writes engine/ld_glow_tab.h: the constant tables of ld_glow.c, so the
camera computes no floats and needs no libm (beta 27). GPL v2."""
import math, sys
def eotf(v): return v/12.92 if v <= 0.04045 else ((v+0.055)/1.055)**2.4
def oetf(x): return 12.92*x if x <= 0.0031308 else 1.055*x**(1/2.4)-0.055
def arr(name, ctype, vals, per=16):
    s = "static const %s %s[%d] = {\n" % (ctype, name, len(vals))
    for i in range(0, len(vals), per):
        s += "    " + ", ".join(str(v) for v in vals[i:i+per]) + ",\n"
    return s + "};\n"
out = ["/* ld_glow_tab.h - made by tools/gen_glow_tab.py, do not edit. GPL v2. */\n"]
out.append(arr("lin8", "uint16_t", [round(eotf(i/255)*4096) for i in range(256)]))
out.append(arr("lg8", "int16_t", [math.floor(math.log2(eotf(i/255)+1e-4)*256+0.5) for i in range(256)]))
out.append(arr("enc", "uint8_t", [min(255, int(oetf(i/4096)*255+0.5)) for i in range(4097)]))
out.append(arr("glow_dark", "uint16_t", [max(0, min(256, round(256*(1 - eotf(i/255)/0.8)))) for i in range(256)]))   # 1.0.1: how much glow shows on a level
out.append(arr("exp2q", "uint32_t", [round(2**(i/256)*65536) for i in range(256)], 8))   # 2^(i/256), Q16
out.append(arr("log2m", "uint16_t", [round(math.log2(1+i/256)*256) for i in range(257)]))  # Q8
k = 0.7
rows = []
for ev in range(0, 16):
    g = 2**(ev/10)
    r = []
    for v in range(256):
        x = eotf(v/255)*g
        y = x if (ev == 0 or x <= k) else k+(1-k)*(1-math.exp(-(x-k)/(1-k)))
        r.append(v if ev == 0 else min(255, int(oetf(min(y, 1.0))*255+0.5)))
    rows += r
out.append(arr("expo", "uint8_t", rows))
open(sys.argv[1], "w").write("".join(out))
