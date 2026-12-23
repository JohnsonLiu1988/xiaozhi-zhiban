#!/usr/bin/env python3
"""生成识字应用笔顺二进制数据 strokes.bin（CTIS 格式）。

数据源：hanzi-writer-data@2.0（Make Me a Hanzi / Arphic UKai 派生，逐笔 SVG path），
默认从 .workbuddy/hanzi_data/<汉字>.json 读取本地缓存，缺失时自动下载。

输出格式（小端，单文件 mmap 友好）：
  Header 24B : "CTIS" + uint32 ver=1 + uint32 count=303 + uint32 data_off
               + uint32 pinyin_off + uint32 pinyin_count
  Index 12B  : uint32 off + uint8 nstrokes + uint8 res[3] + uint32 len
  Stroke     : uint8 no + uint8 ox[no] + uint8 oy[no]   (笔画轮廓闭合多边形，灰底稿/红色填充同源)
               uint8 nm + uint8 mx[nm] + uint8 my[nm]   (笔画中心线，渐进动画)
  Pinyin 32B : char hanzi[8] + char initial[8] + char final_tone[8] + char final_plain[8]
               （UTF-8, NUL 结尾；带调韵母用于音频 key，无调韵母用于 5x7 ASCII 显示）
  坐标源域 0..1024（原点左下，y 向上）→ 翻转 y 后量化到 0..255（q = (1024-y)/4），
  绘制时 x = ox + q*200/255（与 glyphs.bin 200x200 左上角原点对齐）
"""
import json
import os
import re
import struct
import sys
import urllib.parse
import urllib.request
from concurrent.futures import ThreadPoolExecutor

from lit_pinyin import INITIALS, split_pinyin
from pypinyin import pinyin, Style

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
CHARS_TXT = os.path.join(ROOT, ".workbuddy", "chars303.txt")
CACHE_DIR = os.path.join(ROOT, ".workbuddy", "hanzi_data")
OUT_PATH = os.path.join(ROOT, "device", "launcher-stub", "strokes.bin")
URL = "https://cdn.jsdelivr.net/npm/hanzi-writer-data@2.0/{}.json"
TOKEN_RE = re.compile(r"([MLQCZmlqcz])|(-?\d+(?:\.\d+)?)")


def qcoord(v, flip=False):
    v = float(v)
    if flip:
        v = 1024.0 - v
    return int(round(max(0.0, min(1020.0, v)) / 4.0))  # 0..255


def sample_stroke(path):
    """把 SVG path (M/L/Q/C/Z) 采样为量化后的去重折线点序列。"""
    toks = TOKEN_RE.findall(path)
    pts = []
    i = 0
    cmd = None
    cur = (0.0, 0.0)
    start = (0.0, 0.0)

    def emit(x, y):
        q = (qcoord(x), qcoord(y, flip=True))
        if not pts or abs(q[0] - pts[-1][0]) + abs(q[1] - pts[-1][1]) >= 2:
            pts.append(q)

    while i < len(toks):
        c, num = toks[i]
        if c:
            cmd = c.upper()
            i += 1
            if cmd == "Z":
                continue
        if cmd in ("M", "L"):
            if i + 1 >= len(toks):
                break
            x, y = float(toks[i][1]), float(toks[i + 1][1])
            i += 2
            emit(x, y)
            cur = (x, y)
            if cmd == "M":
                start = cur
                cmd = "L"
        elif cmd == "Q":
            if i + 3 >= len(toks):
                break
            cx, cy = float(toks[i][1]), float(toks[i + 1][1])
            x, y = float(toks[i + 2][1]), float(toks[i + 3][1])
            i += 4
            for k in range(1, 7):
                t = k / 6.0
                u = 1.0 - t
                emit(u * u * cur[0] + 2 * u * t * cx + t * t * x,
                     u * u * cur[1] + 2 * u * t * cy + t * t * y)
            cur = (x, y)
        elif cmd == "C":
            if i + 5 >= len(toks):
                break
            x1, y1 = float(toks[i][1]), float(toks[i + 1][1])
            x2, y2 = float(toks[i + 2][1]), float(toks[i + 3][1])
            x, y = float(toks[i + 4][1]), float(toks[i + 5][1])
            i += 6
            for k in range(1, 9):
                t = k / 8.0
                u = 1.0 - t
                emit(u**3 * cur[0] + 3 * u * u * t * x1 + 3 * u * t * t * x2 + t**3 * x,
                     u**3 * cur[1] + 3 * u * u * t * y1 + 3 * u * t * t * y2 + t**3 * y)
            cur = (x, y)
        else:
            break
    return pts


def fetch_char(ch):
    p = os.path.join(CACHE_DIR, ch + ".json")
    if os.path.exists(p) and os.path.getsize(p) > 100:
        return ch
    url = URL.format(urllib.parse.quote(ch))
    for _ in range(3):
        try:
            with urllib.request.urlopen(url, timeout=20) as r:
                b = r.read()
            json.loads(b)
            open(p, "wb").write(b)
            return ch
        except Exception:
            pass
    raise RuntimeError("fetch stroke json failed: " + ch)


def main():
    if not os.path.exists(CHARS_TXT):
        print("missing chars303.txt", file=sys.stderr)
        return 1
    chars = open(CHARS_TXT, encoding="utf-8").read()
    os.makedirs(CACHE_DIR, exist_ok=True)
    uniq = sorted(set(chars))
    with ThreadPoolExecutor(max_workers=12) as ex:
        list(ex.map(fetch_char, uniq))

    data = bytearray()
    index = []
    plan = []
    for ch in chars:
        ini, fin, whole = split_pinyin(ch)
        plain_all = pinyin(ch, style=Style.NORMAL)[0][0].lower()
        ini_plain = next((x for x in INITIALS if plain_all.startswith(x)), "")
        fin_plain = plain_all[len(ini_plain):] if ini_plain else plain_all
        # 整体认读字 ini/fin 为空（拼读只播整字），仍写无调全拼供列表标注与拼音搜索
        plan.append((ch, ini, fin, fin_plain if fin else plain_all))
    for ch in chars:
        j = json.load(open(os.path.join(CACHE_DIR, ch + ".json"), encoding="utf-8"))
        medians = j.get("medians") or []
        use_medians = (len(medians) == len(j["strokes"]) and
                       all(len(m) >= 2 for m in medians))
        char_data = bytearray()
        for si, path in enumerate(j["strokes"]):
            # 轮廓多边形：灰底稿与红色完成笔均用它填充，保证 100% 覆盖
            outline = sample_stroke(path)
            if len(outline) < 3:
                outline = [(0, 0), (255, 0), (255, 255)]
            if len(outline) > 255:
                outline = outline[:255]
            # 中心线：渐进书写动画
            if use_medians:
                pts = []
                for xy in medians[si]:
                    q = (qcoord(xy[0]), qcoord(xy[1], flip=True))
                    if not pts or abs(q[0] - pts[-1][0]) + abs(q[1] - pts[-1][1]) >= 2:
                        pts.append(q)
            else:
                pts = sample_stroke(path)
            if len(pts) < 2:
                pts = [(0, 0), (255, 255)]
            if len(pts) > 255:
                pts = pts[:255]
            char_data.append(len(outline))
            for x, y in outline:
                char_data.append(x)
                char_data.append(y)
            char_data.append(len(pts))
            for x, y in pts:
                char_data.append(x)
                char_data.append(y)
        off = 24 + len(chars) * 12 + len(data)
        index.append((off, len(j["strokes"]), len(char_data)))
        data.extend(char_data)

    data_off = 24 + len(chars) * 12
    pinyin_off = data_off + len(data)
    out = bytearray()
    out.extend(struct.pack("<4sIIIII", b"CTIS", 1, len(chars), data_off,
                           pinyin_off, len(chars)))
    for off, nstrokes, clen in index:
        out.extend(struct.pack("<IB3sI", off, min(nstrokes, 255), b"\0\0\0", clen))
    out.extend(data)
    for ch, ini, fin, fin_plain in plan:
        row = bytearray(32)
        for slot, val in enumerate((ch, ini, fin, fin_plain)):
            b = val.encode("utf-8")[:7]
            row[slot * 8:slot * 8 + len(b)] = b
        out.extend(row)
    os.makedirs(os.path.dirname(OUT_PATH), exist_ok=True)
    open(OUT_PATH, "wb").write(out)
    print("strokes.bin: chars=%d strokes=%d bytes=%d (pinyin at %d)" %
          (len(chars), sum(x[1] for x in index), len(out), pinyin_off))
    return 0


if __name__ == "__main__":
    sys.exit(main())
