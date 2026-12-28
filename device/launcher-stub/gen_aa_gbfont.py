#!/usr/bin/env python3
"""生成 GBFA 抗锯齿中英点阵字库 gb2312_aa18.bin（供查词页中文释义使用）。

字符集复用 gb2312_16.bin 的 7445 字，并补齐 ASCII 0x20-0x7E（合计 7540 字形，
升序排列便于设备端二分查找）。8x 超采样 + LANCZOS + 0.125px 微描边 + 1B/px alpha，
字体与 dash_assets.h 的 18x20 小字库同源（Hiragino Sans GB / SFNS）。

格式 GBFA（与 GBF2 同布局，仅像素格式不同）：
  0..7   "GBFA\\0\\0\\0\\0"
  8..11  u32 count
  12..15 u32 index_off (=24)
  16..19 u32 bitmap_off (=24 + count * 8)
  20..21 u16 w (=18)
  22..23 u16 h (=20)
  索引   count * 8B: (u32 codepoint, u32 bitmap_offset)
  位图   count * w * h B: 单色 alpha (0=透明, 255=实色)，设备端按 tint 混合

用法：python3 gen_aa_gbfont.py [输出路径=device/launcher-stub/gb2312_aa18.bin]
"""
import os
import struct
import sys

from PIL import Image, ImageDraw, ImageFont

HERE = os.path.dirname(os.path.abspath(__file__))
SRC = os.path.join(HERE, "gb2312_16.bin")
OUT = os.path.join(HERE, "gb2312_aa18.bin")

SS = 8
W, H = 18, 20
PT = 16
STROKE = 1  # 超采样像素，即 0.125px 逻辑微描边：补细笔画但不粘连
FONT_CJK = "/System/Library/Fonts/Hiragino Sans GB.ttc"
FONT_ASCII = "/System/Library/Fonts/SFNS.ttf"


def load_cps():
    d = open(SRC, "rb").read()
    count, idx, _ = struct.unpack_from("<III", d, 8)
    cps = [struct.unpack_from("<I", d, idx + i * 8)[0] for i in range(count)]
    return sorted(set(cps) | set(range(0x20, 0x7F)))


def glyph_alpha(ch, cp, fa, fc, digit_bot):
    font = fa if cp < 128 else fc
    layer = Image.new("RGBA", (W * SS, H * SS), (0, 0, 0, 0))
    d = ImageDraw.Draw(layer)
    bbox = d.textbbox((0, 0), ch, font=font)
    tw, th = bbox[2] - bbox[0], bbox[3] - bbox[1]
    # ASCII 左对齐按墨宽推进；中文/标点全宽居中
    x = (SS - bbox[0]) if cp < 128 else ((W * SS - tw) // 2 - bbox[0])
    y = (digit_bot - bbox[3]) if cp == ord('.') else ((H * SS - th) // 2 - bbox[1])
    try:
        d.text((x, y), ch, font=font, fill=(255, 255, 255, 255),
               stroke_width=STROKE, stroke_fill=(255, 255, 255, 255))
    except Exception:
        return bytes(W * H), 5 if cp == ord(' ') else W
    sm = layer.resize((W, H), Image.Resampling.LANCZOS)
    # 中文细笔画多，仅去极低灰边，保留抗锯齿过渡（与 IPA 字库一致的 soft 策略）
    alpha = bytes(0 if a <= 3 else a for _, _, _, a in sm.get_flattened_data())
    if cp == ord(' '):
        adv = 5
    elif cp < 128:
        adv = max(4, min(W - 1, (tw + SS - 1) // SS + 2))
    else:
        adv = W
    return alpha, adv


def main():
    out = sys.argv[1] if len(sys.argv) > 1 else OUT
    cps = load_cps()
    fa = ImageFont.truetype(FONT_ASCII, PT * SS)
    fc = ImageFont.truetype(FONT_CJK, PT * SS)
    digit_bot = ImageDraw.Draw(Image.new("RGBA", (1, 1))).textbbox((0, 0), "0", font=fa)[3]

    idx_off = 24
    bitmap_off = idx_off + len(cps) * 8
    header = bytearray(b"GBFA\0\0\0\0")
    header += struct.pack("<IIIHH", len(cps), idx_off, bitmap_off, W, H)
    assert len(header) == idx_off
    index = bytearray()
    bitmaps = bytearray()
    for cp in cps:
        alpha, _ = glyph_alpha(chr(cp), cp, fa, fc, digit_bot)
        index += struct.pack("<II", cp, len(bitmaps))
        bitmaps += alpha
    data = bytes(header) + bytes(index) + bytes(bitmaps)
    with open(out, "wb") as f:
        f.write(data)
    print("%s: %d glyphs, %dx%d, %d bytes (%.2f MB)" %
          (out, len(cps), W, H, len(data), len(data) / 1048576.0))
    return 0


if __name__ == "__main__":
    sys.exit(main())
