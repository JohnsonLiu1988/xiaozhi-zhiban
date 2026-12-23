#!/usr/bin/env python3
"""生成 GBF2 格式 IPA 音标点阵字库（ipa_24.bin）。
格式与 gen_gbfont.py 完全一致：GBF2 魔数 + count/idx_off/bmp_off + px + 有序(cp,off) 索引 + 位图。
包含常见 IPA 符号、重音/长音标记及 ASCII 0x20-0x7E，用 Arial Unicode.ttf 渲染。
用法：python3 gen_ipafont.py [输出路径=device/launcher-stub/ipa_24.bin]
"""
import os, struct, sys
from PIL import Image, ImageDraw, ImageFont

FONT = "/Library/Fonts/Arial Unicode.ttf"
PX = 24
THR = 110
IPA = (
    "əˈˌʊɪɛɔæθðʃʒŋʌɒɜɑːʰˑʲʷʼ"
    "ɐɘɵɤɯɨʉɋɚɝɞɶʙʀⱱɾɽɫɬɮ"
    "ʧʤʦʣɱɳɲɸβʔħʕʢʜɦʰ"
    "̴̩̯̃̚"
    "ˈˌːˑ′″"
    "()[];,./-'"
)
CPS = sorted(set(ord(c) for c in IPA) | set(range(0x20, 0x7F)))


def gen():
    f = ImageFont.truetype(FONT, PX)
    rb = (PX + 7) // 8
    entries, bits = [], bytearray()
    for cp in CPS:
        im = Image.new("L", (PX, PX), 0)
        try:
            # 统一居中锚点，重音/下标记号按字符自身字形居中；
            # T5.25: [] 字形墨心比锚点低 3.5px，默认居中时底边贴 24px 画布被裁；
            # 上移 3px 后完整 22px 字形落在 y=2..23，与 IPA 字母上下对称且不裁切
            dy = -3 if chr(cp) in "[]" else 0
            ImageDraw.Draw(im).text((PX // 2, PX // 2 + dy), chr(cp), font=f, fill=255, anchor="mm")
        except Exception:
            pass
        pxc = im.load()
        off = len(bits)
        for y in range(PX):
            row = bytearray(rb)
            for x in range(PX):
                if pxc[x, y] >= THR:
                    row[x >> 3] |= 0x80 >> (x & 7)
            bits += row
        entries.append((cp, off))
    count = len(entries)
    idx_off = 24
    bmp_off = idx_off + count * 8
    out = bytearray(b"GBF2\x00\x00\x00\x00")
    out += struct.pack("<III", count, idx_off, bmp_off)
    out += struct.pack("<HH", PX, 0)
    for cp, off in entries:
        out += struct.pack("<II", cp, off)
    return bytes(out) + bits


if __name__ == "__main__":
    path = sys.argv[1] if len(sys.argv) > 1 else os.path.join(os.path.dirname(__file__), "ipa_24.bin")
    data = gen()
    open(path, "wb").write(data)
    print(f"wrote {path}: {len(data)} bytes, {len(CPS)} glyphs, px={PX}")
