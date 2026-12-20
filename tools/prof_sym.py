#!/usr/bin/env python3
"""frank-neogeo: a frank-sdk profile (PROF BEGIN .. PROF END, hex PCs) by function.
   prof_sym.py FIRMWARE.elf CONSOLE.txt [N]"""
import bisect, re, subprocess, sys
from collections import Counter
elf, log = sys.argv[1], sys.argv[2]
n = int(sys.argv[3]) if len(sys.argv) > 3 else 40
syms = []
for l in subprocess.run(["arm-none-eabi-nm", "-n", "-S", "--defined-only", elf], capture_output=True, text=True).stdout.splitlines():
    p = l.split()
    if len(p) >= 4 and p[2].lower() in "tw":
        syms.append((int(p[0], 16), int(p[1], 16), p[3]))
syms.sort()
starts = [s[0] for s in syms]
text = open(log, errors="replace").read()
m = re.search(r"PROF BEGIN.*?\n(.*?)PROF END", text, re.S)
pcs = [int(x, 16) for x in re.findall(r"\b[0-9a-fA-F]{8}\b", m.group(1))] if m else []
c = Counter()
for pc in pcs:
    i = bisect.bisect_right(starts, pc & ~1) - 1
    name = syms[i][2] if i >= 0 and (pc & ~1) < syms[i][0] + max(syms[i][1], 2) else "?%08x" % pc
    region = "SRAM" if 0x20000000 <= pc < 0x20082000 else "flash" if 0x10000000 <= pc < 0x11000000 else "?"
    c[(name, region)] += 1
t = sum(c.values()) or 1
print("%d samples" % t)
for (name, region), k in c.most_common(n):
    print("%5.1f%%  %-5s %s" % (100.0 * k / t, region, name))
