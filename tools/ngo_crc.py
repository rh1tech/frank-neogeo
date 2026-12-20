#!/usr/bin/env python3
"""Each region's CRC-32 in a <set>.NGO, as the board's ~C check~ prints it."""
import struct, sys, zlib
names = ["program", "Z80", "fix", "sprites", "ADPCM-A", "ADPCM-B"]
with open(sys.argv[1], "rb") as f:
    h = f.read(4096)
    ofs = struct.unpack_from("<6I", h, 24)
    size = struct.unpack_from("<6I", h, 48)
    for r in range(6):
        if size[r]:
            f.seek(ofs[r])
            print(f"{names[r]:8s} {size[r]:8d} bytes  crc {zlib.crc32(f.read(size[r])):08x}")
