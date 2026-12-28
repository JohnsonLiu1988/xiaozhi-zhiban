#!/usr/bin/env python3
"""生成识字字库表专用抗锯齿汉字字库（lit_lib_aa.bin，GBFA 26x26）。

字形源直接复用识字田字格的 200x200 Arphic UKai 楷体轮廓（data/glyphs.bin），
BOX 降采样 + 轻度 3x3 膨胀 + gamma 提浓，保证：
  1) 与田字格 200px 大字笔画同源、风格一致；
  2) 边缘平滑无 1bit 锯齿，复杂字（影/森/学）笔画仍扎实；
  3) 仅 303 个常用字，约 202KB，不占用全字集字库体积。

GBFA 格式与 gen_aa_gbfont.py 一致，按 Unicode 升序排列供设备端二分查找：
  0..7   "GBFA\\0\\0\\0\\0"
  8..11  u32 count
  12..15 u32 index_off (=24)
  16..19 u32 bitmap_off (=24 + count * 8)
  20..21 u16 w
  22..23 u16 h
  索引   count * 8B: (u32 codepoint, u32 bitmap_offset)
  位图   count * w * h B: 单色 alpha (0=透明, 255=实色)

用法：python3 gen_lit_lib_font.py [glyphs.bin 路径] [输出路径]
"""
import os
import struct
import sys

from PIL import Image, ImageFilter

HERE = os.path.dirname(os.path.abspath(__file__))
DEFAULT_SRC = os.path.join(
    os.path.dirname(os.path.dirname(HERE)),
    "backup/device-upgrade-20261222/upgrade/data/glyphs.bin",
)
DEFAULT_OUT = os.path.join(HERE, "lit_lib_aa.bin")
W = H = 26
BOLD_MIX = 0.35
GAMMA = 0.78


def load_entries(path):
    d = open(path, "rb").read()
    if d[:4] != b"CTIL":
        raise ValueError("bad glyphs.bin magic")
    ver, count = struct.unpack_from("<II", d, 4)
    if ver != 1 or count == 0 or count > 303:
        raise ValueError("bad glyphs.bin header")
    out = {}
    for i in range(count):
        p = 20 + i * 24
        glyph_off, end_off, pw, ph = struct.unpack_from("<IIHH", d, p)
        hz = d[p + 12:p + 20].split(b"\0")[0].decode("utf-8")
        if len(hz) != 1:
            raise ValueError("bad hanzi at %d" % i)
        raw = d[glyph_off:glyph_off + 5000]
        if len(raw) != 5000:
            raise ValueError("bad 200x200 glyph at %d" % i)
        out[ord(hz)] = raw
    return out


def glyph_alpha(raw):
    im = Image.new("L", (200, 200))
    im.putdata([
        255 if (raw[y * 25 + (x >> 3)] >> (7 - (x & 7))) & 1 else 0
        for y in range(200) for x in range(200)
    ])
    a = im.resize((W, H), Image.Resampling.BOX)
    mx = a.filter(ImageFilter.MaxFilter(3))
    a = Image.blend(a, mx, BOLD_MIX)
    return bytes(min(255, int(((v / 255.0) ** GAMMA) * 255)) for v in a.get_flattened_data())


def main():
    src = sys.argv[1] if len(sys.argv) > 1 else DEFAULT_SRC
    out = sys.argv[2] if len(sys.argv) > 2 else DEFAULT_OUT
    raws = load_entries(src)
    cps = sorted(raws.items())
    idx_off = 24
    bmp_off = idx_off + len(cps) * 8
    header = bytearray(b"GBFA\0\0\0\0")
    header += struct.pack("<IIIHH", len(cps), idx_off, bmp_off, W, H)
    assert len(header) == idx_off
    index = bytearray()
    bitmaps = bytearray()
    for cp, _ in cps:
        index += struct.pack("<II", cp, len(bitmaps))
        bitmaps += glyph_alpha(raws[cp])
    data = bytes(header) + bytes(index) + bytes(bitmaps)
    with open(out, "wb") as f:
        f.write(data)
    print("%s: %d glyphs, %dx%d, %d bytes" % (out, len(cps), W, H, len(data)))
    return 0


if __name__ == "__main__":
    sys.exit(main())
