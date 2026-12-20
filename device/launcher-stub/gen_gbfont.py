#!/usr/bin/env python3
"""生成 GBF2 点阵字库（gb2312_<px>.bin），字符集复用 gb2312_16.bin 的 7445 字。
用法：python3 gen_gbfont.py [输出目录=/tmp/gbfonts] [字体=/System/Library/Fonts/STHeiti Medium.ttc]
产出 24/32/42px：上传到设备 SD 卡 /mnt/card/fonts/，文件名 gb2312_24.bin 等。"""
import os
import struct
import sys

from PIL import Image, ImageDraw, ImageFont

HERE = os.path.dirname(os.path.abspath(__file__))
SRC = os.path.join(HERE, "gb2312_16.bin")


def gen(cps, font, px, thr):
    f = ImageFont.truetype(font, px)
    rb = (px + 7) // 8
    entries = []
    bits = bytearray()
    for cp in cps:
        im = Image.new("L", (px, px), 0)
        try:
            if cp < 0x80:
                # ASCII: 左中锚点排版(墨宽即实际宽, launcher 按 ink 宽度推进光标),
                # 与中文同字号渲染, 保证中西文视觉大小一致
                ImageDraw.Draw(im).text((1, px // 2), chr(cp), font=f, fill=255, anchor="lm")
            else:
                ImageDraw.Draw(im).text((px // 2, px // 2), chr(cp), font=f, fill=255, anchor="mm")
        except Exception:
            pass
        pxc = im.load()
        off = len(bits)
        for y in range(px):
            row = bytearray(rb)
            for x in range(px):
                if pxc[x, y] >= thr:
                    row[x >> 3] |= 0x80 >> (x & 7)
            bits += row
        entries.append((cp, off))
    count = len(entries)
    idx_off = 24
    bmp_off = idx_off + count * 8
    out = bytearray(b"GBF2\x00\x00\x00\x00")
    out += struct.pack("<III", count, idx_off, bmp_off)
    out += struct.pack("<HH", px, 0)
    for cp, off in entries:
        out += struct.pack("<II", cp, off)
    return bytes(out) + bits


def main():
    outdir = sys.argv[1] if len(sys.argv) > 1 else "/tmp/gbfonts"
    font = sys.argv[2] if len(sys.argv) > 2 else "/System/Library/Fonts/STHeiti Medium.ttc"
    d = open(SRC, "rb").read()
    count, idx, _ = struct.unpack_from("<III", d, 8)
    cps = [struct.unpack_from("<I", d, idx + i * 8)[0] for i in range(count)]
    # 补齐 ASCII 0x20-0x7E 并整体保持升序(launcher 二分查找依赖有序索引)
    cps = sorted(set(cps) | set(range(0x20, 0x7F)))
    os.makedirs(outdir, exist_ok=True)
    for px, thr in ((24, 110), (32, 110), (42, 128)):
        data = gen(cps, font, px, thr)
        path = os.path.join(outdir, f"gb2312_{px}.bin")
        open(path, "wb").write(data)
        print(path, len(data))


if __name__ == "__main__":
    main()
