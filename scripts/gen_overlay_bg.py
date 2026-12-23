#!/usr/bin/env python3
"""生成设置页 / WiFi 页 / 识字页 / 查单词页专属背景（16bit RGB565 BMP）。

源图 4x 超采样 -> LANCZOS 缩放 -> 4x4 Bayer 抖动转 16bit RGB565，
设备 bg_render() 以双线性插值平滑放大到 800x480，零全屏大图压力。
输出（部署到 /var/upgrade/background/）：
  bg_settings.bmp  400x240  浅青灰科技网格 + 柔和光晕（188KB）
  bg_wifi.bmp      400x240  浅天蓝信号波纹 + 点阵（188KB）
  bg_lit.bmp       320x192  暖杏色田字格暗纹 + 暖光晕（123KB）
  bg_word.bmp      320x192  浅青蓝音波暗纹 + 光晕（123KB）

四张均为浅色系，与 light 主题的浅卡片/深墨字协调；dark 主题由 stub 的
overlay_bg_init() 程序化冷色暗化，零额外资产与空间。
"""
import math
import os
import struct
from PIL import Image, ImageDraw

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
DESIGN = os.path.join(ROOT, "docs", "design")
OUTDIR = os.path.join(ROOT, "device", "launcher-stub")
W, H = 400, 240
SS = 4
BAYER = ((0, 8, 2, 10), (12, 4, 14, 6), (3, 11, 1, 9), (15, 7, 13, 5))


def lerp(a, b, t):
    return tuple(int(a[i] + (b[i] - a[i]) * t) for i in range(3))


def make_settings():
    """设置页：浅青灰科技渐变 + 细点阵网格 + 右上柔和白光晕 + 左下抽象弧线"""
    w, h = W * SS, H * SS
    im = Image.new("RGB", (w, h))
    p = im.load()
    top, bot = (236, 246, 248), (216, 234, 238)
    for y in range(h):
        t = y / (h - 1)
        base = lerp(top, bot, t)
        for x in range(w):
            c = base
            d = math.hypot((x - w * 0.85) / (w * 0.525), (y - h * 0.167) / (h * 0.625))
            if d < 1.0:
                g = (1.0 - d) ** 2 * 16
                c = (min(255, int(c[0] + g)),
                     min(255, int(c[1] + g)),
                     min(255, int(c[2] + g)))
            p[x, y] = c
    im = im.resize((W, H), Image.Resampling.LANCZOS)
    d = ImageDraw.Draw(im, "RGBA")
    for y in range(8, H, 12):
        for x in range(8, W, 12):
            d.ellipse((x - 1, y - 1, x + 1, y + 1), fill=(70, 155, 170, 42))
    for cx, cy, r0 in ((30, 230, 60), (380, 15, 45)):
        for k in range(4):
            r = r0 + k * 13
            d.arc((cx - r, cy - r, cx + r, cy + r), 180, 270, fill=(55, 165, 185, 42), width=1)
    return im.convert("RGB")


def make_wifi():
    """WiFi 页：浅天蓝径向渐变 + 右上同心信号弧 + 细点阵"""
    w, h = W * SS, H * SS
    im = Image.new("RGB", (w, h))
    p = im.load()
    top, bot = (232, 246, 252), (206, 233, 245)
    for y in range(h):
        t = y / (h - 1)
        base = lerp(top, bot, t)
        for x in range(w):
            c = base
            d = math.hypot((x - w * 0.5) / (w * 0.6), (y - h * 0.5) / (h * 0.708))
            if d < 1.0:
                g = (1.0 - d) ** 2 * 16
                c = (min(255, int(c[0] + g * 0.4)),
                     min(255, int(c[1] + g * 0.8)),
                     min(255, int(c[2] + g)))
            p[x, y] = c
    im = im.resize((W, H), Image.Resampling.LANCZOS)
    d = ImageDraw.Draw(im, "RGBA")
    cx, cy = 360, 45
    for k in range(7):
        r = 45 + k * 31
        d.arc((cx - r, cy - r, cx + r, cy + r), 100, 260, fill=(55, 155, 205, 48), width=1)
    for y in range(10, H, 14):
        for x in range(10, W, 14):
            d.ellipse((x - 1, y - 1, x + 1, y + 1), fill=(70, 155, 195, 36))
    return im.convert("RGB")


def make_lit(w=320, h=192):
    """识字页：暖杏色渐变 + 淡田字格暗纹 + 暖光晕（衬托田字格楷体与红笔顺）"""
    sw, sh = w * SS, h * SS
    im = Image.new("RGB", (sw, sh))
    p = im.load()
    top, bot = (248, 242, 230), (234, 223, 203)
    for y in range(sh):
        t = y / (sh - 1)
        base = lerp(top, bot, t)
        for x in range(sw):
            d = math.hypot((x - sw * 0.8) / (sw * 0.55), (y - sh * 0.15) / (sh * 0.6))
            g = max(0.0, 1.0 - d) ** 2 * 14
            p[x, y] = (min(255, int(base[0] + g)),
                       min(255, int(base[1] + g * 0.8)),
                       min(255, int(base[2] + g * 0.4)))
    im = im.resize((w, h), Image.Resampling.LANCZOS)
    d = ImageDraw.Draw(im, "RGBA")
    # 淡田字格暗纹（每 40px 一格，虚线十字）
    for gy in range(0, h, 40):
        for gx in range(0, w, 40):
            d.rectangle((gx, gy, gx + 40, gy + 40), outline=(180, 155, 120, 46), width=1)
            for k in range(0, 40, 8):
                d.line((gx + k, gy + 20, gx + k + 4, gy + 20), fill=(180, 155, 120, 36), width=1)
                d.line((gx + 20, gy + k, gx + 20, gy + k + 4), fill=(180, 155, 120, 36), width=1)
    return im.convert("RGB")


def make_word(w=320, h=192):
    """查单词页：浅青蓝渐变 + 淡音波暗纹 + 柔和光晕"""
    sw, sh = w * SS, h * SS
    im = Image.new("RGB", (sw, sh))
    p = im.load()
    top, bot = (232, 245, 251), (210, 233, 244)
    for y in range(sh):
        t = y / (sh - 1)
        base = lerp(top, bot, t)
        for x in range(sw):
            d = math.hypot((x - sw * 0.5) / (sw * 0.6), (y - sh * 0.4) / (sh * 0.7))
            g = max(0.0, 1.0 - d) ** 2 * 16
            p[x, y] = (min(255, int(base[0] + g * 0.4)),
                       min(255, int(base[1] + g * 0.8)),
                       min(255, int(base[2] + g)))
    im = im.resize((w, h), Image.Resampling.LANCZOS)
    d = ImageDraw.Draw(im, "RGBA")
    # 淡音波弧（右下发散）+ 细点阵
    cx, cy = int(w * 0.88), int(h * 0.85)
    for k in range(6):
        r = 28 + k * 22
        d.arc((cx - r, cy - r, cx + r, cy + r), 180, 270, fill=(70, 165, 210, 52), width=1)
    for y in range(10, h, 16):
        for x in range(10, w, 16):
            d.ellipse((x - 1, y - 1, x + 1, y + 1), fill=(90, 170, 210, 30))
    return im.convert("RGB")


def write_bmp565(im, path):
    w, h = im.size
    stride = (w * 2 + 3) & ~3
    px = im.load()
    rows = []
    for y in range(h - 1, -1, -1):  # bottom-up BMP
        row = bytearray()
        for x in range(w):
            r, g, b = px[x, y]
            d = BAYER[y & 3][x & 3] - 8
            r = max(0, min(255, r + d // 2))
            g = max(0, min(255, g + d))
            b = max(0, min(255, b + d // 2))
            c = ((r & 0xF8) << 8) | ((g & 0xFC) << 3) | (b >> 3)
            row += bytes((c & 0xFF, c >> 8))
        row += b"\x00" * (stride - w * 2)
        rows.append(bytes(row))
    data = b"".join(rows)
    hdr = struct.pack("<2sIHHI", b"BM", 54 + len(data), 0, 0, 54)
    dib = struct.pack("<IiiHHIIiiII", 40, w, h, 1, 16, 0, len(data), 2835, 2835, 0, 0)
    open(path, "wb").write(hdr + dib + data)
    return len(hdr + dib + data)


def main():
    os.makedirs(DESIGN, exist_ok=True)
    for name, fn in (("settings", make_settings), ("wifi", make_wifi),
                     ("lit", make_lit), ("word", make_word)):
        im = fn()
        im.save(os.path.join(DESIGN, "bg_%s.png" % name))
        n = write_bmp565(im, os.path.join(OUTDIR, "bg_%s.bmp" % name))
        print("bg_%s.bmp: %dx%d 16bit %d bytes" % (name, im.width, im.height, n))


if __name__ == "__main__":
    main()
