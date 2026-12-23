#!/usr/bin/env python3
"""生成卡片式 dashboard 抗锯齿 RGBA 资源（编译进 stub，不占 /var/upgrade 空间）。

输出 device/launcher-stub/dash_assets.h：
  - 大时钟数字字集 0-9 + ':'（48x68/字，白色主体 + 柔和深蓝阴影）
  - 2 个 72x72 彩色圆形应用入口（识字 / 查单词，带描边与柔和阴影）
像素格式：每像素 3 字节 [uint16 RGB565 小端][uint8 alpha]，设备端按 alpha 混合到 fb。
4x 超采样 + LANCZOS 缩放抗锯齿，彻底消除点阵/整数画圆的毛刺。
"""
import os
import sys
from PIL import Image, ImageDraw, ImageFont

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
OUT = os.path.join(ROOT, "device", "launcher-stub", "dash_assets.h")
SS = 4
DW, DH = 48, 68
ICON_SZ = 72
FONT_ROUND = "/System/Library/Fonts/SFNSRounded.ttf"
FONT_CJK = "/System/Library/Fonts/STHeiti Medium.ttc"

CHARS = "0123456789:"
SW, SH = 18, 20
# dashboard 卡片内所有文案覆盖：ASCII 32..126 + 固定汉字
SMALL_CP = list(range(32, 127)) + [ord(c) for c in dict.fromkeys(
    "月日星期一二三四五六电量距放寒假春节暑假开学天识字查单词点按认汉字词听发音未连接信号音量语音助手电池今日播报")]
FONT_SMALL_ASCII = "/System/Library/Fonts/SFNSRounded.ttf"
FONT_SMALL_CJK = "/System/Library/Fonts/Hiragino Sans GB.ttc"


def rgb565(r, g, b):
    return ((r & 0xF8) << 8) | ((g & 0xFC) << 3) | (b >> 3)


def pack_rgba(im):
    """RGBA PIL 图 -> 3B/像素字节串（RGB565 LE + alpha）"""
    out = bytearray()
    for r, g, b, a in im.get_flattened_data():
        c = rgb565(r, g, b)
        out.append(c & 0xFF)
        out.append(c >> 8)
        out.append(a)
    return bytes(out)


def emit_array(f, name, raw):
    f.write("static const uint8_t %s[] = {\n" % name)
    for i in range(0, len(raw), 16):
        chunk = raw[i:i + 16]
        f.write("  " + ",".join("0x%02x" % b for b in chunk) + ",\n")
    f.write("};\n\n")


def make_digits():
    font = ImageFont.truetype(FONT_ROUND, 56 * SS)
    atlas = bytearray()
    for ch in CHARS:
        layer = Image.new("RGBA", (DW * SS, DH * SS), (0, 0, 0, 0))
        d = ImageDraw.Draw(layer)
        bbox = d.textbbox((0, 0), ch, font=font, stroke_width=3 * SS)
        tw, th = bbox[2] - bbox[0], bbox[3] - bbox[1]
        x = (DW * SS - tw) // 2 - bbox[0]
        y = (DH * SS - th) // 2 - bbox[1]
        # 柔和深蓝阴影
        d.text((x + 2 * SS, y + 3 * SS), ch, font=font,
               fill=(0, 45, 90, 150), stroke_width=3 * SS, stroke_fill=(0, 45, 90, 150))
        # 白色主体
        d.text((x, y), ch, font=font,
               fill=(255, 255, 255, 255), stroke_width=3 * SS, stroke_fill=(255, 255, 255, 255))
        small = layer.resize((DW, DH), Image.Resampling.LANCZOS)
        atlas.extend(pack_rgba(small))
    return bytes(atlas)


def make_icon(kind, dark=False):
    S = ICON_SZ * SS
    im = Image.new("RGBA", (S, S), (0, 0, 0, 0))
    d = ImageDraw.Draw(im)
    r = 34 * SS
    cx = cy = S // 2
    # 柔和阴影
    d.ellipse((cx - r + 2 * SS, cy - r + 3 * SS, cx + r + 2 * SS, cy + r + 3 * SS),
              fill=(0, 20, 45, 130 if dark else 90))
    if dark:
        # 暗夜主题：青色外发光 + 深蓝紫渐变圆底
        d.ellipse((cx - r - 2 * SS, cy - r - 2 * SS, cx + r + 2 * SS, cy + r + 2 * SS),
                  fill=(70, 200, 255, 55))
        d.ellipse((cx - r, cy - r, cx + r, cy + r), fill=(95, 215, 255, 255))
    else:
        d.ellipse((cx - r, cy - r, cx + r, cy + r), fill=(255, 255, 255, 255))
    # 渐变圆底（逐行）
    ri = 31 * SS
    if dark:
        top, bot = ((55, 75, 150), (25, 35, 90)) if kind == "lit" else ((35, 105, 160), (18, 55, 110))
    else:
        top, bot = ((255, 165, 70), (245, 105, 40)) if kind == "lit" else ((95, 210, 250), (35, 145, 225))
    for y in range(cy - ri, cy + ri + 1):
        dx = int((ri * ri - (y - cy) * (y - cy)) ** 0.5)
        t = (y - (cy - ri)) / (2 * ri)
        col = tuple(int(top[k] + (bot[k] - top[k]) * t) for k in range(3)) + (255,)
        d.line((cx - dx, y, cx + dx, y), fill=col)
    if kind == "lit":
        # 田字格 + 白「字」
        q = 20 * SS
        d.rounded_rectangle((cx - q, cy - q, cx + q, cy + q), radius=4 * SS,
                            outline=(255, 255, 255, 255), width=2 * SS)
        d.line((cx, cy - q, cx, cy + q), fill=(255, 255, 255, 210), width=SS)
        d.line((cx - q, cy, cx + q, cy), fill=(255, 255, 255, 210), width=SS)
        f = ImageFont.truetype(FONT_CJK, 22 * SS)
        bbox = d.textbbox((0, 0), "字", font=f)
        d.text((cx - (bbox[2] - bbox[0]) // 2 - bbox[0],
                cy - (bbox[3] - bbox[1]) // 2 - bbox[1] - 1 * SS),
               "字", font=f, fill=(255, 255, 255, 255))
    else:
        # 白色粗 A + 声波弧
        f = ImageFont.truetype(FONT_ROUND, 36 * SS)
        bbox = d.textbbox((0, 0), "A", font=f, stroke_width=2 * SS)
        d.text((cx - 12 * SS - bbox[0], cy - (bbox[3] - bbox[1]) // 2 - bbox[1]),
               "A", font=f, fill=(255, 255, 255, 255),
               stroke_width=2 * SS, stroke_fill=(255, 255, 255, 255))
        for k in range(3):
            rr = (10 + k * 5) * SS
            d.arc((cx + 5 * SS - rr, cy - rr, cx + 5 * SS + rr, cy + rr),
                  -50, 50, fill=(255, 255, 255, 255), width=2 * SS)
    return pack_rgba(im.resize((ICON_SZ, ICON_SZ), Image.Resampling.LANCZOS))


def make_small_font():
    """统一的小号抗锯齿字形：ASCII 用 SFNSRounded（与时钟同家族），汉字用 Hiragino Sans GB。"""
    fa = ImageFont.truetype(FONT_SMALL_ASCII, 16 * SS)
    fc = ImageFont.truetype(FONT_SMALL_CJK, 16 * SS)
    atlas = bytearray()
    for cp in SMALL_CP:
        layer = Image.new("RGBA", (SW * SS, SH * SS), (0, 0, 0, 0))
        d = ImageDraw.Draw(layer)
        font = fa if cp < 128 else fc
        ch = chr(cp)
        bbox = d.textbbox((0, 0), ch, font=font, stroke_width=SS if cp < 128 else 0)
        tw, th = bbox[2] - bbox[0], bbox[3] - bbox[1]
        x = (SW * SS - tw) // 2 - bbox[0]
        y = (SH * SS - th) // 2 - bbox[1] + (1 * SS if cp < 128 else 0)
        sw = SS if cp < 128 else 0
        d.text((x, y), ch, font=font, fill=(255, 255, 255, 255),
               stroke_width=sw, stroke_fill=(255, 255, 255, 255))
        atlas.extend(pack_rgba(layer.resize((SW, SH), Image.Resampling.LANCZOS)))
    return bytes(atlas)


def main():
    digits = make_digits()
    lit = make_icon("lit")
    word = make_icon("word")
    lit_dark = make_icon("lit", dark=True)
    word_dark = make_icon("word", dark=True)
    small = make_small_font()
    with open(OUT, "w", encoding="ascii") as f:
        f.write("/* Auto-generated by scripts/gen_dash_assets.py -- DO NOT EDIT */\n")
        f.write("#ifndef DASH_ASSETS_H\n#define DASH_ASSETS_H\n\n")
        f.write("#define DASH_DIGIT_CW %d\n#define DASH_DIGIT_CH %d\n#define DASH_DIGIT_N %d\n"
                % (DW, DH, len(CHARS)))
        f.write("#define DASH_ICON_SZ %d\n" % ICON_SZ)
        f.write("#define DASH_SMALL_W %d\n#define DASH_SMALL_H %d\n#define DASH_SMALL_N %d\n\n"
                % (SW, SH, len(SMALL_CP)))
        emit_array(f, "g_dash_digit_atlas", digits)
        emit_array(f, "g_dash_icon_lit", lit)
        emit_array(f, "g_dash_icon_word", word)
        emit_array(f, "g_dash_icon_lit_dark", lit_dark)
        emit_array(f, "g_dash_icon_word_dark", word_dark)
        f.write("static const uint32_t g_dash_small_cp[] = {\n")
        for i in range(0, len(SMALL_CP), 12):
            f.write("  " + ",".join("0x%04X" % c for c in SMALL_CP[i:i + 12]) + ",\n")
        f.write("};\n\n")
        emit_array(f, "g_dash_small_font", small)
        f.write("#endif\n")
    icons = len(lit) + len(word) + len(lit_dark) + len(word_dark)
    print("dash_assets.h: digits=%d icons=%d small=%d(%d glyphs) total=%d bytes" %
          (len(digits), icons, len(small), len(SMALL_CP),
           len(digits) + icons + len(small)))
    return 0


if __name__ == "__main__":
    sys.exit(main())
