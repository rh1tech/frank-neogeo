#!/usr/bin/env python3
"""frank-neogeo — each MAME set's NGH number, for tools/mame2neo (the .neo
header's NGH: Geolith picks a cartridge's special board by it, KOF '98's
protection, Metal Slug X's, Super Sidekicks' ...).

    tools/mkngh.py neogeo.xml > tools/neo_ngh.h

neogeo.xml is MAME's software list (hash/neogeo.xml). A set's serial
"NGM-2420" or "NGH-052" gives NGH 0x242 or 0x052 (the number's digits as
hex, a four-digit one less its last); a clone without one takes its
parent's.

SPDX-License-Identifier: GPL-3.0-or-later
"""
import re
import sys
import xml.etree.ElementTree as ET


def ngh_of(serial):
    m = re.search(r"NG[MH]-?(\d{3,4})", serial or "")
    if not m:
        return None
    d = m.group(1)
    if len(d) == 4:
        d = d[:3]
    return int(d, 16)


def main():
    root = ET.parse(sys.argv[1]).getroot()
    sets, parent = {}, {}
    for sw in root.iter("software"):
        name = sw.get("name")
        parent[name] = sw.get("cloneof")
        for info in sw.iter("info"):
            if info.get("name") == "serial":
                n = ngh_of(info.get("value"))
                if n is not None:
                    sets[name] = n
    out = {}
    for name in parent:
        n, p = sets.get(name), parent[name]
        while n is None and p:
            n, p = sets.get(p), parent.get(p)
        if n is not None:
            out[name] = n
    print("/* frank-neogeo: each MAME set's NGH number (tools/mkngh.py, from MAME's hash/neogeo.xml) */")
    print("static const struct { const char *set; unsigned ngh; } neo_ngh[] = {")
    for name in sorted(out):
        print('    {"%s", 0x%03x},' % (name, out[name]))
    print("};")


if __name__ == "__main__":
    main()
