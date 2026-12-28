#!/usr/bin/env python3
"""生成 GBFA 抗锯齿中英点阵字库（供查词释义、设置页、识字页次要中文使用）。

字符集复用 gb2312_16.bin 的 7445 字，并补齐 ASCII 0x20-0x7E（合计 7540 字形，
升序排列便于设备端二分查找）。8x 超采样 + LANCZOS + 1B/px alpha，字体与
dash_assets.h 的小字库同源（Hiragino Sans GB / SFNS）。

两档产出（T5.56 字重优化：改用 Hiragino Sans GB W6 中黑，取代默认 W3 细体）：
  gb2312_aa18.bin  18x20, W6 15pt, 无描边 + soft alpha（主小字/查词释义）
  gb2312_aa14.bin  14x16, W6 12pt, 无描边 + crisp_alpha（次级小字/拼音/提示行）

格式 GBFA（与 GBF2 同布局，仅像素格式不同）：
  0..7   "GBFA\\0\\0\\0\\0"
  8..11  u32 count
  12..15 u32 index_off (=24)
  16..19 u32 bitmap_off (=24 + count * 8)
  20..21 u16 w
  22..23 u16 h
  索引   count * 8B: (u32 codepoint, u32 bitmap_offset)
  位图   count * w * h B: 单色 alpha (0=透明, 255=实色)，设备端按 tint 混合

用法：python3 gen_aa_gbfont.py [输出目录=device/launcher-stub]
"""
import os
import struct
import sys

from PIL import Image, ImageDraw, ImageFont

HERE = os.path.dirname(os.path.abspath(__file__))
SRC = os.path.join(HERE, "gb2312_16.bin")
SS = 8
FONT_CJK = "/System/Library/Fonts/Hiragino Sans GB.ttc"
FONT_CJK_INDEX = 2  # W6 中黑（默认 index 0 是 W3 细体，小字号下笔画发虚）
FONT_ASCII = "/System/Library/Fonts/SFNS.ttf"

# (文件名, 宽, 高, 字号pt, 超采样描边px, alpha策略)
PROFILES = (
    ("gb2312_aa18.bin", 18, 20, 15, 0, "soft"),
    ("gb2312_aa14.bin", 14, 16, 12, 0, "crisp"),
)


def load_cps():
    d = open(SRC, "rb").read()
    count, idx, _ = struct.unpack_from("<III", d, 8)
    cps = [struct.unpack_from("<I", d, idx + i * 8)[0] for i in range(count)]
    return sorted(set(cps) | set(range(0x20, 0x7F)))


def crisp_alpha(a):
    return 0 if a <= 8 else min(255, int((a - 8) * 255 / 235))


def glyph_alpha(ch, cp, fa, fc, digit_bot, w, h, pt, stroke, mode):
    font = fa if cp < 128 else fc
    layer = Image.new("RGBA", (w * SS, h * SS), (0, 0, 0, 0))
    d = ImageDraw.Draw(layer)
    bbox = d.textbbox((0, 0), ch, font=font)
    tw, th = bbox[2] - bbox[0], bbox[3] - bbox[1]
    # ASCII 左对齐按墨宽推进；中文/标点全宽居中
    x = (SS - bbox[0]) if cp < 128 else ((w * SS - tw) // 2 - bbox[0])
    y = (digit_bot - bbox[3]) if cp == ord('.') else ((h * SS - th) // 2 - bbox[1])
    try:
        d.text((x, y), ch, font=font, fill=(255, 255, 255, 255),
               stroke_width=stroke, stroke_fill=(255, 255, 255, 255))
    except Exception:
        return bytes(w * h)
    sm = layer.resize((w, h), Image.Resampling.LANCZOS)
    if mode == "soft":
        # 中文细笔画多，仅去极低灰边，保留抗锯齿过渡（与 IPA 字库一致）
        return bytes(0 if a <= 3 else a for _, _, _, a in sm.get_flattened_data())
    return bytes(crisp_alpha(a) for _, _, _, a in sm.get_flattened_data())


def gen_profile(cps, outdir, name, w, h, pt, stroke, mode):
    fa = ImageFont.truetype(FONT_ASCII, pt * SS)
    fc = ImageFont.truetype(FONT_CJK, pt * SS, index=FONT_CJK_INDEX)
    digit_bot = ImageDraw.Draw(Image.new("RGBA", (1, 1))).textbbox((0, 0), "0", font=fa)[3]

    idx_off = 24
    bitmap_off = idx_off + len(cps) * 8
    header = bytearray(b"GBFA\0\0\0\0")
    header += struct.pack("<IIIHH", len(cps), idx_off, bitmap_off, w, h)
    assert len(header) == idx_off
    index = bytearray()
    bitmaps = bytearray()
    for cp in cps:
        alpha = glyph_alpha(chr(cp), cp, fa, fc, digit_bot, w, h, pt, stroke, mode)
        index += struct.pack("<II", cp, len(bitmaps))
        bitmaps += alpha
    data = bytes(header) + bytes(index) + bytes(bitmaps)
    path = os.path.join(outdir, name)
    with open(path, "wb") as f:
        f.write(data)
    print("%s: %d glyphs, %dx%d, %d bytes (%.2f MB)" %
          (path, len(cps), w, h, len(data), len(data) / 1048576.0))


def main():
    outdir = sys.argv[1] if len(sys.argv) > 1 else HERE
    os.makedirs(outdir, exist_ok=True)
    cps = load_cps()
    for name, w, h, pt, stroke, mode in PROFILES:
        gen_profile(cps, outdir, name, w, h, pt, stroke, mode)
    return 0


if __name__ == "__main__":
    sys.exit(main())
