#!/usr/bin/env python3
"""识字应用拼音拆分共享逻辑（供 gen_lit_strokes.py / gen_lit_audio.py 共用）。"""
from pypinyin import pinyin, Style

INITIALS = ["zh", "ch", "sh", "b", "p", "m", "f", "d", "t", "n", "l",
            "g", "k", "h", "j", "q", "x", "r", "z", "c", "s", "y", "w"]
# 声母呼读音（教学规范：b 读“玻”、t 读“特”…）
INITIAL_SPELL = {
    "b": "玻", "p": "坡", "m": "摸", "f": "佛", "d": "得", "t": "特",
    "n": "讷", "l": "勒", "g": "哥", "k": "科", "h": "喝", "j": "基",
    "q": "欺", "x": "希", "zh": "知", "ch": "吃", "sh": "诗", "r": "日",
    "z": "资", "c": "雌", "s": "思", "y": "衣", "w": "乌",
}
WHOLE_BASE = set("zhi chi shi ri zi ci si yi wu yu ye yue yuan yin yun ying".split())


def split_pinyin(ch):
    """返回 (initial, final, whole)；whole 是整字标准读音 key（即汉字本身）。"""
    py = pinyin(ch, style=Style.TONE)[0][0].lower()
    plain = pinyin(ch, style=Style.NORMAL)[0][0].lower()
    if plain in WHOLE_BASE:
        return ("", "", ch)
    ini = next((x for x in INITIALS if plain.startswith(x)), "")
    fin = py[len(ini):] if ini else py
    return (ini, fin, ch)


def build_plan(chars):
    return [(ch,) + split_pinyin(ch) for ch in chars]
