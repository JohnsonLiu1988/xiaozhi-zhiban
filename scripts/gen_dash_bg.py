#!/usr/bin/env python3
"""把设计插画转为设备 bg.bmp / bg_dark.bmp。

- docs/design/dash_card_art.png      -> device/launcher-stub/dash_card_bg.bmp      (800x480 16bit RGB565, 768054B)
- docs/design/dash_card_art_dark.png -> device/launcher-stub/dash_card_bg_dark.bmp (800x480 16bit RGB565, 768054B)

两套均用 16bit RGB565（设备 framebuffer 本就是 RGB565，视觉无损，比 24bit 省 384KB/张）；
暗夜版另加 4x4 Bayer 抖动抑制深色渐变色带。
部署：bg.bmp -> /var/upgrade/background/bg.bmp，bg_dark.bmp -> /var/upgrade/background/bg_dark.bmp。
"""
import os
import struct
from PIL import Image

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
BAYER = ((0, 8, 2, 10), (12, 4, 14, 6), (3, 11, 1, 9), (15, 7, 13, 5))


def write_bmp(src, dst, bpp, dither=False):
    im = Image.open(src).convert("RGB")
    if im.size != (800, 480):
        im = im.resize((800, 480), Image.Resampling.LANCZOS)
    w, h = im.size
    bytes_px = bpp // 8
    stride = (w * bytes_px + 3) & ~3
    px = im.load()
    rows = []
    for y in range(h - 1, -1, -1):  # bottom-up BMP
        row = bytearray()
        for x in range(w):
            r, g, b = px[x, y]
            if bpp == 16:
                d = (BAYER[y & 3][x & 3] - 8) if dither else 0
                r = max(0, min(255, r + d))
                g = max(0, min(255, g + d))
                b = max(0, min(255, b + d))
                c = ((r & 0xF8) << 8) | ((g & 0xFC) << 3) | (b >> 3)
                row += bytes((c & 0xFF, c >> 8))
            else:
                row += bytes((b, g, r))
        row += b"\x00" * (stride - w * bytes_px)
        rows.append(bytes(row))
    data = b"".join(rows)
    hdr = struct.pack("<2sIHHI", b"BM", 54 + len(data), 0, 0, 54)
    dib = struct.pack("<IiiHHIIiiII", 40, w, h, 1, bpp, 0, len(data), 2835, 2835, 0, 0)
    open(dst, "wb").write(hdr + dib + data)
    print("%s: %d bytes (%dx%d %dbit)" % (os.path.basename(dst), len(hdr + dib + data), w, h, bpp))


def main():
    write_bmp(os.path.join(ROOT, "docs", "design", "dash_card_art.png"),
              os.path.join(ROOT, "device", "launcher-stub", "dash_card_bg.bmp"), 16)
    write_bmp(os.path.join(ROOT, "docs", "design", "dash_card_art_dark.png"),
              os.path.join(ROOT, "device", "launcher-stub", "dash_card_bg_dark.bmp"), 16)


if __name__ == "__main__":
    main()
