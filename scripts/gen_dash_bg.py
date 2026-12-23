#!/usr/bin/env python3
"""把 docs/design/dash_card_art.png (800x480) 转为设备 bg.bmp (24bit bottom-up BMP)。

输出 device/launcher-stub/dash_card_bg.bmp（1152054B），部署到
/var/upgrade/background/bg.bmp 替换原深绿渐变背景，空间零增长。
"""
import os
import struct
from PIL import Image

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
SRC = os.path.join(ROOT, "docs", "design", "dash_card_art.png")
OUT = os.path.join(ROOT, "device", "launcher-stub", "dash_card_bg.bmp")


def main():
    im = Image.open(SRC).convert("RGB")
    if im.size != (800, 480):
        im = im.resize((800, 480), Image.Resampling.LANCZOS)
    w, h = im.size
    stride = (w * 3 + 3) & ~3
    px = im.load()
    rows = []
    for y in range(h - 1, -1, -1):  # bottom-up BMP
        row = bytearray()
        for x in range(w):
            r, g, b = px[x, y]
            row += bytes((b, g, r))
        row += b"\x00" * (stride - w * 3)
        rows.append(bytes(row))
    data = b"".join(rows)
    hdr = struct.pack("<2sIHHI", b"BM", 54 + len(data), 0, 0, 54)
    dib = struct.pack("<IiiHHIIiiII", 40, w, h, 1, 24, 0, len(data), 2835, 2835, 0, 0)
    open(OUT, "wb").write(hdr + dib + data)
    print("bg.bmp: %d bytes (%dx%d 24bit bottom-up)" % (len(hdr + dib + data), w, h))


if __name__ == "__main__":
    main()
