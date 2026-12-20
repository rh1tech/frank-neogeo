#!/usr/bin/env python3
"""Compare two folders of frame_NNNNN.ppm: the reference's 8-bit levels to 5 bits.
   cmp_frames.py REFDIR TESTDIR  ->  per frame: differing pixels (0: identical)"""
import glob, os, sys
ref, test = sys.argv[1], sys.argv[2]
def rd(p):
    d = open(p, 'rb').read(); parts = d.split(b'\n', 3); w, h = map(int, parts[1].split()); return w, h, parts[3]
bad = 0; n = 0
for f in sorted(glob.glob(os.path.join(test, 'frame_*.ppm'))):
    r = os.path.join(ref, os.path.basename(f))
    if not os.path.exists(r): continue
    w, h, a = rd(r); w2, h2, b = rd(f)
    if (w, h) != (w2, h2): print(os.path.basename(f), 'size', (w, h), (w2, h2)); bad += 1; continue
    d = sum(1 for i in range(0, len(a), 3) if (a[i] >> 3, a[i+1] >> 3, a[i+2] >> 3) != (b[i] >> 3, b[i+1] >> 3, b[i+2] >> 3))
    n += 1
    if d: bad += 1; print(os.path.basename(f), d, 'pixels differ')
print(f'{n} frames compared, {bad} differ')
