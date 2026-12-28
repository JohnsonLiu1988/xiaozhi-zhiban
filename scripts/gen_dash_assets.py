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
SS = 8
DW, DH = 48, 68
SDW, SDH = 60, 85  # T5.50: 屏保大时钟原生尺寸（取代 1.25x 双线性放大）
ICON_SZ = 72
FONT_ROUND = "/System/Library/Fonts/SFNSRounded.ttf"
FONT_ASCII = "/System/Library/Fonts/SFNS.ttf"
FONT_CJK = "/System/Library/Fonts/STHeiti Medium.ttc"
FONT_IPA = "/Library/Fonts/Arial Unicode.ttf"

CHARS = "0123456789:"
SW, SH = 18, 20
# dashboard 卡片内所有文案覆盖：ASCII 32..126 + 固定汉字
SMALL_CP = list(range(32, 127)) + [ord(c) for c in dict.fromkeys(
    "月日星期一二三四五六电量距放寒假春节暑假开学天识字查单词点按认汉字词听发音未连接信号音量语音助手电池今日播报"
    "设置网络状态已卡管理配置声音与显示系统亮度外观主题自动当前明亮暗夜插画切关于本机手动"
    # WiFi 弹窗 / 查单词 / 识字页全部文案汉字（2.3.7 三页风格统一）
    "上下不个中为么也书仅任体你例保入内写准出分删到刷功加勿区可后唤回在备多大失好如存完容密小形待怎意成或所扫拼持换据描摸支数整文新无暂最果标正步母用的直看码确秒稍笔等红结美色英藏要触试询说请读败输近返退选醒重键闭附除隐韵顺"
    "无线附网络附近密码显示隐藏刷新连接所选扫描已保存手动加网切换删除确认下一步请勿退出最多等待准备中加密开放暂不支持"
    "语音换词美音英音未查到正在查询输入英文单词请说出要查的内容例如唤醒后直接说单词或中文说完自动查询也可说你好用英语怎么说"
    "上一个下一个动态笔顺单步拼读整字笔画动态笔顺中单步书写中拼读发音中红色为笔顺点拼读听声母韵母整字整体认读字形数据不可用"
    "（）：，「」择添"
    # T5.18 识字字库列表与拼音搜索
    "库列表搜索清空第共匹找页"
    # T5.34 日期与时间设置（手动设置 / 网络对时）
    "期年间同步取消耗对互联校时错"
    # T5.44 充电状态：充电中 / 已充满
    "充满"
    # T5.45 顶部呼吸灯设置卡与夜间定时
    "呼吸灯光顶触角夜间定时熄亮精灵"
    # T5.48 关于本机版本弹窗与设置页重排 + 补齐原缺失字
    "版详情信息软件服务运行设备启屏幕")]
SET_ICON_SZ = 48
SET_ICON_KINDS = ("wifi", "status", "volume", "bright", "theme", "about", "clock")
TITLE_CHARS = "设置查单词识字日期与时间充满电中已关于本机"
TITLE_W, TITLE_H = 36, 36
TW, TH = 12, 14  # 紧凑抗锯齿字形（设置页次级信息行）
BIG_CP = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz'-0123456789%"
BW, BH = 42, 50  # 查词页单词大字（T5.53: 加大画布避免宽字母裁切）
FONT_SMALL_ASCII = FONT_ASCII
FONT_SMALL_CJK = "/System/Library/Fonts/Hiragino Sans GB.ttc"
FONT_SMALL_CJK_INDEX = 2  # W6 中黑，与 GBFA 全字集一致（默认 index 0 为 W3 细体）

# 查词页 IPA 音标字符表，与 gen_ipafont.py 完全一致（160 字形）
IPA_CPS = sorted(set(ord(c) for c in (
    "əˈˌʊɪɛɔæθðʃʒŋʌɒɜɑːʰˑʲʷʼ"
    "ɐɘɵɤɯɨʉɋɚɝɞɶʙʀⱱɾɽɫɬɮ"
    "ʧʤʦʣɱɳɲɸβʔħʕʢʜɦʰ"
    "̴̩̯̃̚"
    "ˈˌːˑ′″"
    "()[];,./-'"
)) | set(range(0x20, 0x7F)))
IPW, IPH = 20, 28  # 抗锯齿 IPA 音标字形（26px 印刷体，字距按墨宽紧凑推进）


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


def crisp_alpha(a):
    """轻度收敛低 alpha 灰边，使 RGB565 屏上的英文/数字边缘更利落而不发糊"""
    return 0 if a <= 8 else min(255, int((a - 8) * 255 / 235))


def pack_alpha(im):
    """单色抗锯齿字形 -> 1B/像素 alpha（设备端按 tint 单色混合，省 2/3 体积）"""
    return bytes(crisp_alpha(a) for _, _, _, a in im.get_flattened_data())


def pack_alpha_soft(im):
    """细笔画 IPA 字形：仅去极低灰边，保留抗锯齿过渡，避免笔画变细断裂"""
    return bytes(0 if a <= 3 else a for _, _, _, a in im.get_flattened_data())


def emit_array(f, name, raw):
    f.write("static const uint8_t %s[] = {\n" % name)
    for i in range(0, len(raw), 16):
        chunk = raw[i:i + 16]
        f.write("  " + ",".join("0x%02x" % b for b in chunk) + ",\n")
    f.write("};\n\n")


def make_digit_atlas(w, h, pt, stroke, sx, sy):
    """大时钟数字 RGBA 字形：8x 超采样 + LANCZOS + 柔和深蓝阴影 + 白色主体。"""
    font = ImageFont.truetype(FONT_ROUND, pt * SS)
    atlas = bytearray()
    for ch in CHARS:
        layer = Image.new("RGBA", (w * SS, h * SS), (0, 0, 0, 0))
        d = ImageDraw.Draw(layer)
        bbox = d.textbbox((0, 0), ch, font=font, stroke_width=stroke * SS)
        tw, th = bbox[2] - bbox[0], bbox[3] - bbox[1]
        x = (w * SS - tw) // 2 - bbox[0]
        y = (h * SS - th) // 2 - bbox[1]
        d.text((x + sx * SS, y + sy * SS), ch, font=font,
               fill=(0, 45, 90, 150), stroke_width=stroke * SS, stroke_fill=(0, 45, 90, 150))
        d.text((x, y), ch, font=font,
               fill=(255, 255, 255, 255), stroke_width=stroke * SS, stroke_fill=(255, 255, 255, 255))
        atlas.extend(pack_rgba(layer.resize((w, h), Image.Resampling.LANCZOS)))
    return bytes(atlas)


def make_digits():
    return make_digit_atlas(DW, DH, 56, 3, 2, 3)


def make_saver_digits():
    """T5.50: 屏保 60x85 原生字形，1:1 直绘，消除 48x68 1.25x 放大插值彩边。"""
    return make_digit_atlas(SDW, SDH, 70, 3, 3, 4)


def make_icon(kind, dark=False, size=ICON_SZ):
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
    return pack_rgba(im.resize((size, size), Image.Resampling.LANCZOS))


def glyph_metrics(cp, tw_px, w, h):
    """返回 (advance 逻辑像素, x 超采样绘制起点)。
    ASCII 按实际字宽变宽排版（消除等宽大间距），中文保持全宽居中；
    句点/空格单独收窄，使 IP 与版本号中的 '.' 贴紧数字。"""
    if cp == ord('.'):
        return (4 if w == SW else 3), 0
    if cp == ord(' '):
        return (5 if w == SW else 3), 0
    if cp < 128:
        adv = (tw_px + SS + SS - 1) // SS + 2
        return max(4, min(w - 1, adv)), 0  # 左对齐、不裁切右侧笔画
    return w, None  # 中文居中


def make_font(w, h, pt):
    """生成变宽抗锯齿字形 + advance 表。
    T5.49: ASCII 改用 SFNS 且去掉 1px 描边（描边使小号英文/数字笔画粘连发糊），
    8x 超采样 + LANCZOS + 轻 alpha 收敛，与中文 Hiragino Sans GB 字重视觉对齐。"""
    fa = ImageFont.truetype(FONT_SMALL_ASCII, pt * SS)
    fc = ImageFont.truetype(FONT_SMALL_CJK, pt * SS, index=FONT_SMALL_CJK_INDEX)
    digit_bot = ImageDraw.Draw(Image.new("RGBA", (1, 1))).textbbox((0, 0), "0", font=fa)[3]
    atlas = bytearray()
    advs = bytearray()
    for cp in SMALL_CP:
        layer = Image.new("RGBA", (w * SS, h * SS), (0, 0, 0, 0))
        d = ImageDraw.Draw(layer)
        ch = chr(cp)
        if cp == ord(' '):
            adv, _ = glyph_metrics(cp, 0, w, h)
            advs.append(adv)
            atlas.extend(pack_alpha(layer.resize((w, h), Image.Resampling.LANCZOS)))
            continue
        font = fa if cp < 128 else fc
        bbox = d.textbbox((0, 0), ch, font=font)
        tw, th = bbox[2] - bbox[0], bbox[3] - bbox[1]
        adv, x_left = glyph_metrics(cp, tw, w, h)
        x = x_left - bbox[0] if x_left is not None else (w * SS - tw) // 2 - bbox[0]
        y = (digit_bot - bbox[3]) if cp == ord('.') else (h * SS - th) // 2 - bbox[1]
        d.text((x, y), ch, font=font, fill=(255, 255, 255, 255))
        advs.append(adv)
        atlas.extend(pack_alpha(layer.resize((w, h), Image.Resampling.LANCZOS)))
    return bytes(atlas), bytes(advs)


def make_small_font():
    return make_font(SW, SH, 15)  # T5.56: W6 15pt 与 GBFA 18x20 档一致


def make_tiny_font():
    return make_font(TW, TH, 12)  # T5.56: W6 12pt 与 GBFA 14x16 档一致


def make_set_icon(kind):
    """设置中心 48x48 彩色圆形图标（4x 超采样，白描边 + 渐变圆底 + 白色图案）。"""
    S = SET_ICON_SZ * SS
    im = Image.new("RGBA", (S, S), (0, 0, 0, 0))
    d = ImageDraw.Draw(im)
    r = 22 * SS
    cx = cy = S // 2
    pal = {
        "wifi":   ((90, 205, 255), (35, 130, 225)),
        "status": ((110, 225, 165), (35, 165, 115)),
        "volume": ((210, 150, 255), (135, 80, 220)),
        "bright": ((255, 210, 105), (245, 145, 50)),
        "theme":  ((135, 165, 255), (75, 90, 205)),
        "about":  ((170, 195, 215), (95, 125, 155)),
        "gear":   ((150, 195, 235), (70, 115, 185)),
        "clock":  ((130, 188, 245), (55, 118, 205)),
        "battery": ((120, 230, 175), (40, 165, 110)),
    }[kind]
    d.ellipse((cx - r + SS, cy - r + SS, cx + r + SS, cy + r + SS), fill=(0, 20, 45, 85))
    d.ellipse((cx - r, cy - r, cx + r, cy + r), fill=(255, 255, 255, 255))
    ri = 20 * SS
    for y in range(cy - ri, cy + ri + 1):
        dx = int((ri * ri - (y - cy) * (y - cy)) ** 0.5)
        t = (y - (cy - ri)) / (2 * ri)
        col = tuple(int(pal[0][k] + (pal[1][k] - pal[0][k]) * t) for k in range(3)) + (255,)
        d.line((cx - dx, y, cx + dx, y), fill=col)
    W = (255, 255, 255, 255)
    lw = 2 * SS
    if kind == "wifi":
        for k, rad in enumerate((7, 12, 17)):
            d.arc((cx - rad * SS, cy - rad * SS + (3 - k) * SS,
                   cx + rad * SS, cy + rad * SS + (3 - k) * SS), 215, 325, fill=W, width=lw)
        d.ellipse((cx - 2 * SS, cy + 9 * SS, cx + 2 * SS, cy + 13 * SS), fill=W)
    elif kind == "status":
        d.line((cx - 9 * SS, cy + 1 * SS, cx - 2 * SS, cy + 8 * SS,
                cx + 10 * SS, cy - 8 * SS), fill=W, width=3 * SS, joint="curve")
    elif kind == "volume":
        d.rounded_rectangle((cx - 12 * SS, cy - 4 * SS, cx - 6 * SS, cy + 4 * SS), radius=SS, fill=W)
        d.polygon([(cx - 6 * SS, cy - 4 * SS), (cx + 1 * SS, cy - 10 * SS),
                   (cx + 1 * SS, cy + 10 * SS), (cx - 6 * SS, cy + 4 * SS)], fill=W)
        for k in range(2):
            rr = (6 + k * 5) * SS
            d.arc((cx + 2 * SS - rr, cy - rr, cx + 2 * SS + rr, cy + rr),
                  -55, 55, fill=W, width=lw)
    elif kind == "bright":
        import math
        d.ellipse((cx - 6 * SS, cy - 6 * SS, cx + 6 * SS, cy + 6 * SS), fill=W)
        for k in range(8):
            a = k * math.pi / 4
            x0, y0 = cx + int(9 * SS * math.cos(a)), cy + int(9 * SS * math.sin(a))
            x1, y1 = cx + int(14 * SS * math.cos(a)), cy + int(14 * SS * math.sin(a))
            d.line((x0, y0, x1, y1), fill=W, width=2 * SS)
    elif kind == "theme":
        d.ellipse((cx - 9 * SS, cy - 11 * SS, cx + 7 * SS, cy + 5 * SS), fill=W)
        d.ellipse((cx - 4 * SS, cy - 13 * SS, cx + 11 * SS, cy + 2 * SS), fill=pal[0] + (255,))
        d.ellipse((cx + 8 * SS, cy - 10 * SS, cx + 10 * SS, cy - 8 * SS), fill=W)
        d.ellipse((cx + 3 * SS, cy - 4 * SS, cx + 5 * SS, cy - 2 * SS), fill=W)
    elif kind == "gear":
        import math
        teeth = 8
        step = 2 * math.pi / teeth
        r_out, r_in = 13.5 * SS, 9.5 * SS
        pts = []
        for k in range(teeth):
            a0 = k * step
            for frac, rad in ((0.00, r_in), (0.14, r_out), (0.46, r_out), (0.60, r_in)):
                a = a0 + step * frac
                pts.append((cx + int(rad * math.cos(a)), cy + int(rad * math.sin(a))))
        d.polygon(pts, fill=W)
        hole = 4.5 * SS
        mid = tuple((pal[0][i] + pal[1][i]) // 2 for i in range(3)) + (255,)
        d.ellipse((cx - hole, cy - hole, cx + hole, cy + hole), fill=mid)
    elif kind == "clock":
        d.ellipse((cx - 12 * SS, cy - 12 * SS, cx + 12 * SS, cy + 12 * SS),
                  outline=W, width=2 * SS)
        d.line((cx, cy, cx, cy - 8 * SS), fill=W, width=2 * SS)
        d.line((cx, cy, cx + 6 * SS, cy + 3 * SS), fill=W, width=2 * SS)
        d.ellipse((cx - SS, cy - SS, cx + SS, cy + SS), fill=W)
    elif kind == "battery":
        d.rounded_rectangle((cx - 12 * SS, cy - 7 * SS, cx + 8 * SS, cy + 7 * SS),
                            radius=2 * SS, outline=W, width=2 * SS)
        d.rounded_rectangle((cx + 8 * SS, cy - 3 * SS, cx + 11 * SS, cy + 3 * SS),
                            radius=SS, fill=W)
        for k in range(4):
            x0 = cx - 9 * SS + k * 4 * SS
            d.rectangle((x0, cy - 4 * SS, x0 + 3 * SS, cy + 4 * SS), fill=W)
    else:
        f = ImageFont.truetype(FONT_ROUND, 26 * SS)
        bbox = d.textbbox((0, 0), "i", font=f, stroke_width=SS)
        d.text((cx - (bbox[2] - bbox[0]) // 2 - bbox[0],
                cy - (bbox[3] - bbox[1]) // 2 - bbox[1]), "i",
               font=f, fill=W, stroke_width=SS, stroke_fill=W)
        d.ellipse((cx - 13 * SS, cy - 13 * SS, cx + 13 * SS, cy + 13 * SS),
                  outline=W, width=2 * SS)
    return pack_rgba(im.resize((SET_ICON_SZ, SET_ICON_SZ), Image.Resampling.LANCZOS))


def make_big_ascii():
    """查词页单词大字 42x50 抗锯齿 alpha 字形 + 变宽 advance 表。
    T5.56: 改用 SFNS Medium 38pt（取代圆头 Regular，笔画更扎实且与中文 W6 对齐），
    8x 超采样 + crisp_alpha，配合取消深蓝阴影，消除毛边与灰边发糊。"""
    f = ImageFont.truetype(FONT_ASCII, 38 * SS)
    f.set_variation_by_name("Medium")
    atlas = bytearray()
    advs = bytearray()
    for ch in BIG_CP:
        layer = Image.new("RGBA", (BW * SS, BH * SS), (0, 0, 0, 0))
        d = ImageDraw.Draw(layer)
        bbox = d.textbbox((0, 0), ch, font=f)
        tw = bbox[2] - bbox[0]
        x = SS - bbox[0]  # 左对齐，按实际字宽推进
        y = (BH * SS - (bbox[3] - bbox[1])) // 2 - bbox[1]
        d.text((x, y), ch, font=f, fill=(255, 255, 255, 255))
        advs.append(max(6, min(BW - 1, (tw + SS - 1) // SS + 2)))
        atlas.extend(pack_alpha(layer.resize((BW, BH), Image.Resampling.LANCZOS)))
    return bytes(atlas), bytes(advs)


def make_ipa_atlas():
    """查词页 IPA 音标 20x28 抗锯齿 alpha 字形 + 紧凑墨宽推进表。
    与 gen_ipafont.py 同源 Arial Unicode 26pt，8x 超采样 + LANCZOS + 软 alpha，
    取代 24px 1bit 点阵（锯齿、方括号 4x 放大块感）；字形按墨迹左对齐，
    推进宽度 = 真实墨宽 + 2px（避免中心锚点在大画布里产生稀疏字距）；
    [] 沿用 T5.25 上移 3px。"""
    f = ImageFont.truetype(FONT_IPA, 26 * SS)
    atlas = bytearray()
    advs = bytearray()
    for cp in IPA_CPS:
        ch = chr(cp)
        im = Image.new("RGBA", (IPW * SS, IPH * SS), (0, 0, 0, 0))
        d = ImageDraw.Draw(im)
        dy = -3 if ch in "[]" else 0
        try:
            # 0.25px 微描边（8x 下 2px），让细笔画 IPA 在 RGB565 屏上饱满不发虚
            d.text((IPW * SS // 2, IPH * SS // 2 + dy * SS), ch, font=f,
                   fill=(255, 255, 255, 255), anchor="mm",
                   stroke_width=2, stroke_fill=(255, 255, 255, 255))
        except Exception:
            pass
        px = im.load()
        left, right = IPW * SS, -1
        for y in range(IPH * SS):
            for x in range(IPW * SS):
                if px[x, y][3] > 3:
                    if x < left: left = x
                    if x > right: right = x
        if right < left:
            atlas.extend(bytes(IPW * IPH))
            advs.append(8 if cp == ord(' ') else 4)
            continue
        # 去掉居中带来的左右留白：裁剪后左移 1px 边距，垂直对齐保持不变
        shifted = Image.new("RGBA", (IPW * SS, IPH * SS), (0, 0, 0, 0))
        shifted.paste(im.crop((left, 0, right + 1, IPH * SS)), (SS, 0))
        atlas.extend(pack_alpha_soft(shifted.resize((IPW, IPH), Image.Resampling.LANCZOS)))
        advs.append(max(4, min(IPW, (right - left + SS - 1) // SS + 2)))
    return bytes(atlas), bytes(advs)


def make_title():
    """覆盖层大标题 36x36 抗锯齿 alpha 字形（设置/查单词/识字）。"""
    f = ImageFont.truetype(FONT_CJK, 30 * SS)
    atlas = bytearray()
    for ch in TITLE_CHARS:
        layer = Image.new("RGBA", (TITLE_W * SS, TITLE_H * SS), (0, 0, 0, 0))
        d = ImageDraw.Draw(layer)
        bbox = d.textbbox((0, 0), ch, font=f)
        x = (TITLE_W * SS - (bbox[2] - bbox[0])) // 2 - bbox[0]
        y = (TITLE_H * SS - (bbox[3] - bbox[1])) // 2 - bbox[1]
        d.text((x, y), ch, font=f, fill=(255, 255, 255, 255))
        atlas.extend(pack_alpha(layer.resize((TITLE_W, TITLE_H), Image.Resampling.LANCZOS)))
    return bytes(atlas)


def main():
    digits = make_digits()
    saver_digits = make_saver_digits()
    lit = make_icon("lit")
    word = make_icon("word")
    lit_dark = make_icon("lit", dark=True)
    word_dark = make_icon("word", dark=True)
    lit48 = make_icon("lit", size=SET_ICON_SZ)
    word48 = make_icon("word", size=SET_ICON_SZ)
    lit48_dark = make_icon("lit", dark=True, size=SET_ICON_SZ)
    word48_dark = make_icon("word", dark=True, size=SET_ICON_SZ)
    small, small_adv = make_small_font()
    set_icons = [make_set_icon(k) for k in SET_ICON_KINDS]
    gear = make_set_icon("gear")  # T5.23: 设置页顶栏齿轮，区别于外观主题的月亮
    battery = make_set_icon("battery")  # T5.29: dashboard 顶栏电池图标
    title = make_title()
    tiny, tiny_adv = make_tiny_font()
    big, big_adv = make_big_ascii()
    ipa, ipa_adv = make_ipa_atlas()
    with open(OUT, "w", encoding="ascii") as f:
        f.write("/* Auto-generated by scripts/gen_dash_assets.py -- DO NOT EDIT */\n")
        f.write("#ifndef DASH_ASSETS_H\n#define DASH_ASSETS_H\n\n")
        f.write("#define DASH_DIGIT_CW %d\n#define DASH_DIGIT_CH %d\n#define DASH_DIGIT_N %d\n"
                % (DW, DH, len(CHARS)))
        f.write("#define DASH_SAVER_DIGIT_CW %d\n#define DASH_SAVER_DIGIT_CH %d\n"
                % (SDW, SDH))
        f.write("#define DASH_ICON_SZ %d\n" % ICON_SZ)
        f.write("#define DASH_SET_ICON_SZ %d\n#define DASH_SET_ICON_N %d\n" %
                (SET_ICON_SZ, len(SET_ICON_KINDS)))
        f.write("#define DASH_TITLE_W %d\n#define DASH_TITLE_H %d\n#define DASH_TITLE_N %d\n" %
                (TITLE_W, TITLE_H, len(TITLE_CHARS)))
        f.write("#define DASH_SMALL_W %d\n#define DASH_SMALL_H %d\n#define DASH_SMALL_N %d\n"
                % (SW, SH, len(SMALL_CP)))
        f.write("#define DASH_TINY_W %d\n#define DASH_TINY_H %d\n" % (TW, TH))
        f.write("#define DASH_BIG_W %d\n#define DASH_BIG_H %d\n#define DASH_BIG_N %d\n\n" %
                (BW, BH, len(BIG_CP)))
        f.write("#define DASH_IPA_W %d\n#define DASH_IPA_H %d\n#define DASH_IPA_N %d\n\n" %
                (IPW, IPH, len(IPA_CPS)))
        emit_array(f, "g_dash_digit_atlas", digits)
        emit_array(f, "g_dash_saver_digit_atlas", saver_digits)
        emit_array(f, "g_dash_icon_lit", lit)
        emit_array(f, "g_dash_icon_word", word)
        emit_array(f, "g_dash_icon_lit_dark", lit_dark)
        emit_array(f, "g_dash_icon_word_dark", word_dark)
        for kind, raw in zip(SET_ICON_KINDS, set_icons):
            emit_array(f, "g_dash_set_icon_%s" % kind, raw)
        emit_array(f, "g_dash_set_icon_lit", lit48)
        emit_array(f, "g_dash_set_icon_word", word48)
        emit_array(f, "g_dash_set_icon_lit_dark", lit48_dark)
        emit_array(f, "g_dash_set_icon_word_dark", word48_dark)
        emit_array(f, "g_dash_set_icon_gear", gear)
        emit_array(f, "g_dash_set_icon_battery", battery)
        f.write("static const uint8_t *const g_dash_set_icons[] = {\n  " +
                ",".join("g_dash_set_icon_%s" % k for k in SET_ICON_KINDS) + "\n};\n\n")
        f.write("static const uint32_t g_dash_title_cp[] = {\n  " +
                ",".join("0x%04X" % ord(c) for c in TITLE_CHARS) + "\n};\n\n")
        emit_array(f, "g_dash_title_atlas", title)
        f.write("static const uint32_t g_dash_small_cp[] = {\n")
        for i in range(0, len(SMALL_CP), 12):
            f.write("  " + ",".join("0x%04X" % c for c in SMALL_CP[i:i + 12]) + ",\n")
        f.write("};\n\n")
        emit_array(f, "g_dash_small_adv", small_adv)
        emit_array(f, "g_dash_small_font", small)
        emit_array(f, "g_dash_tiny_adv", tiny_adv)
        emit_array(f, "g_dash_tiny_font", tiny)
        f.write("static const char g_dash_big_cp[] = \"%s\";\n\n" % BIG_CP)
        emit_array(f, "g_dash_big_adv", big_adv)
        emit_array(f, "g_dash_big_ascii", big)
        f.write("static const uint32_t g_dash_ipa_cp[] = {\n")
        for i in range(0, len(IPA_CPS), 12):
            f.write("  " + ",".join("0x%04X" % c for c in IPA_CPS[i:i + 12]) + ",\n")
        f.write("};\n\n")
        emit_array(f, "g_dash_ipa_adv", ipa_adv)
        emit_array(f, "g_dash_ipa_atlas", ipa)
        f.write("#endif\n")
    icons = (len(lit) + len(word) + len(lit_dark) + len(word_dark) +
             sum(len(x) for x in set_icons) +
             len(lit48) + len(word48) + len(lit48_dark) + len(word48_dark) + len(gear) + len(battery))
    print("dash_assets.h: digits=%d saver=%d icons=%d title=%d small=%d(%d glyphs) tiny=%d big=%d ipa=%d(%d glyphs) total=%d bytes" %
          (len(digits), len(saver_digits), icons, len(title), len(small), len(SMALL_CP),
           len(tiny), len(big), len(ipa), len(IPA_CPS),
           len(digits) + len(saver_digits) + icons + len(title) + len(small) + len(tiny) + len(big) + len(ipa)))
    return 0


if __name__ == "__main__":
    sys.exit(main())
