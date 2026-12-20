#!/usr/bin/env python3
"""frank-neogeo — the games' box art as one file, /neogeo/metadata.bin.

  tools/mkmeta.py BOXARTS_DIR OUT.bin [NEO_DIR]

BOXARTS_DIR: the Named_Boxarts folder of libretro's Neo Geo thumbnails
  git clone --depth 1 https://github.com/libretro-thumbnails/SNK_-_Neo_Geo
Its pictures are named by MAME's description of the game, & * / : ` < > ? \\ |
written as _ ("Art of Fighting _ Ryuuko no Ken (NGM-044)(NGH-044).png").
A .neo file's header has the same description, cut to 33 characters; the
board looks a game up by it (src/app/romdb.c): the first name, in the file's
order, that begins with the header's title, case ignored. The browser shows
the name up to its other title (" _ ") or its brackets as the game's title
(_ as /).
NEO_DIR: only the covers of the .neo files in it (a smaller file).

The file (little-endian):
  header  "FNMN", u16 version 1, u16 0, u32 count, u32 names size,
          u16 cover w, u16 cover h, 12 bytes 0                    (32 bytes)
  index   count entries: u32 name offset (in names), u32 cover offset
  names   the names (the pictures' file names without .png), each ended by a 0
  cover   u8 colours (1..112), u8 w, u8 h, u8 0, colours * RGB, w*h colour
          numbers: scaled to fit the browser's 150x207, reduced to 112 colours
The entries go by name with what follows it in brackets taken off, and among
the same game's: the home cartridge's box (NGH) first, bootlegs, hacks and
other boards last.

SPDX-License-Identifier: GPL-3.0-or-later
"""
import os
import re
import struct
import sys

from PIL import Image

COVER_W, COVER_H = 150, 207   # the browser's art box (browser_view.h BV_ART_W/H)
COLORS = 112                  # the art's palette entries (art.h ART_MAX_COLORS)
TITLE_LEN = 33                # the .neo header's name field


def norm(s):
    """as the board compares names: libretro's replaced characters, lowercase"""
    s = re.sub(r"[&*/:`<>?\\|]", "_", s)
    return s.strip().lower()


def base(n):
    """the name without what follows it in brackets"""
    return re.sub(r"\s*[(\[].*$", "", n)


def rank(n):
    """lower first: the home box, then the arcade's, then the rest"""
    r = 0
    if re.search(r"bootleg|hack|korean|prototype|alternate|set \d|version|ver\.|rev\.", n):
        r += 4
    if "ngh-" not in n:
        r += 1
    return r


def cover_of(path):
    img = Image.open(path).convert("RGB")
    w, h = img.size
    s = min(COVER_W / w, COVER_H / h)
    dw, dh = max(1, min(COVER_W, round(w * s))), max(1, min(COVER_H, round(h * s)))
    img = img.resize((dw, dh), Image.LANCZOS)
    q = img.quantize(COLORS, method=Image.Quantize.MEDIANCUT, dither=Image.Dither.NONE)
    pal = q.getpalette()[:3 * COLORS]
    idx = q.tobytes()
    used = max(idx) + 1
    return struct.pack("<BBBB", used, dw, dh, 0) + bytes(pal[:3 * used]) + idx


def neo_titles(d):
    out = []
    for f in sorted(os.listdir(d)):
        if not f.lower().endswith(".neo"):
            continue
        h = open(os.path.join(d, f), "rb").read(96)
        if h[:4] != b"NEO\1":
            continue
        t = norm(h[44:44 + TITLE_LEN].split(b"\0")[0].decode("latin-1").rstrip())
        if t:
            out.append((f, t))
    return out


def main():
    if len(sys.argv) not in (3, 4):
        sys.exit(__doc__)
    src, dst = sys.argv[1], sys.argv[2]
    names, stems = {}, {}
    for f in os.listdir(src):
        stem, e = os.path.splitext(f)
        if e.lower() == ".png":
            names[norm(stem)] = os.path.join(src, f)
            stems[norm(stem)] = stem
    order = sorted(names, key=lambda n: (base(n), rank(n), n))
    if len(sys.argv) == 4:   # only what the board would pick for these games
        keep = []
        for f, t in neo_titles(sys.argv[3]):
            hit = next((n for n in order if n.startswith(t)), None)
            print("%s: %s" % (f, hit or "no cover"))
            if hit and hit not in keep:
                keep.append(hit)
        order = [n for n in order if n in keep]
    blob, index, text = bytearray(), [], bytearray()
    for n in order:
        try:
            c = cover_of(names[n])
        except OSError as e:
            print("%s: %s" % (names[n], e))
            continue
        index.append((len(text), len(blob)))
        text += stems[n].encode("utf-8") + b"\0"
        blob += c
    covers_at = 32 + 8 * len(index) + len(text)
    out = bytearray(struct.pack("<4sHHIIHH12x", b"FNMN", 1, 0, len(index), len(text), COVER_W, COVER_H))
    for t_off, c_off in index:
        out += struct.pack("<II", t_off, covers_at + c_off)
    out += text + blob
    open(dst, "wb").write(out)
    print("%s: %d covers, %.1f MB" % (dst, len(index), len(out) / 1e6))


if __name__ == "__main__":
    main()
