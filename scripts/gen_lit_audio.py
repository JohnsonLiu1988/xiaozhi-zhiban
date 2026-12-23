#!/usr/bin/env python3
"""生成识字应用离线发音包 lit_audio.bin（CTIA 格式）。

包含：
  - 23 个声母呼读音（教学规范：b→“玻”、t→“特”…）
  - 303 字实际用到的带调韵母（拼音自然拼读音素）
  - 303 字（去重 299）整字标准读音
音频由 edge-tts (zh-CN-XiaoxiaoNeural) 离线预生成 MP3，设备端用已验证的
libmusic_player_api.so 播放，无需网络。

容器格式（小端）：
  Header 16B : "CTIA" + uint32 ver=1 + uint32 count + uint32 data_off
  Index 24B  : uint32 off + uint32 len + char key[16]  (UTF-8, NUL 结尾)
  Data       : 连续 MP3 字节
"""
import asyncio
import os
import struct
import sys
import unicodedata

from lit_pinyin import INITIAL_SPELL, build_plan

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
CHARS_TXT = os.path.join(ROOT, ".workbuddy", "chars303.txt")
CACHE_DIR = os.path.join(ROOT, ".workbuddy", "lit_mp3")
OUT_PATH = os.path.join(ROOT, "device", "launcher-stub", "lit_audio.bin")
VOICES = ["zh-CN-XiaoxiaoNeural", "zh-CN-YunxiNeural"]
RATE = "-10%"


def speak_for(key, speak):
    """Edge TTS 对裸带调 i/u/ü 单韵母（如 ì、ǐ、ǜ）不识别，补隔音 y/w 成合法音节。"""
    if key in INITIAL_SPELL:
        return INITIAL_SPELL[key]
    c = key[0]
    if c in "ǖǘǚǜ":
        return "yu" + key[1:]
    base = unicodedata.normalize("NFD", c)[0].lower()
    if base == "i":
        return "y" + key
    if base == "u":
        return "w" + key
    return speak


def build_entries():
    chars = open(CHARS_TXT, encoding="utf-8").read()
    text = {}
    for ch, ini, fin, whole in build_plan(chars):
        if ini:
            text[ini] = INITIAL_SPELL[ini]
        if fin:
            text[fin] = fin
        if whole:
            text[whole] = whole  # 整字直接送汉字，读音最准
    return {k: speak_for(k, v) for k, v in text.items()}


async def synth_one(key, speak):
    p = os.path.join(CACHE_DIR, key + ".mp3")
    if os.path.exists(p) and os.path.getsize(p) > 500:
        return
    import edge_tts
    for voice in VOICES:
        for attempt in range(2):
            try:
                c = edge_tts.Communicate(speak, voice, rate=RATE)
                await c.save(p)
                if os.path.getsize(p) > 500:
                    return
            except Exception:
                pass
            if os.path.exists(p):
                os.unlink(p)
            await asyncio.sleep(0.4)
    raise RuntimeError("tts failed: %s speak=%s" % (key, speak))


async def synth_all(text):
    os.makedirs(CACHE_DIR, exist_ok=True)
    sem = asyncio.Semaphore(4)

    async def run(key, speak):
        async with sem:
            await synth_one(key, speak)

    await asyncio.gather(*(run(k, v) for k, v in text.items()))


def main():
    text = build_entries()
    print("entries=%d (initials+finals+chars)" % len(text), flush=True)
    asyncio.run(synth_all(text))
    keys = sorted(text.keys(), key=lambda k: (len(k.encode("utf-8")), k))
    index = bytearray()
    data = bytearray()
    data_off = 16 + len(keys) * 24
    for k in keys:
        kb = k.encode("utf-8")
        if len(kb) > 15:
            raise ValueError("key too long: " + k)
        mp3 = open(os.path.join(CACHE_DIR, k + ".mp3"), "rb").read()
        off = data_off + len(data)
        index.extend(struct.pack("<II16s", off, len(mp3), kb.ljust(16, b"\0")))
        data.extend(mp3)
    out = struct.pack("<4sIII", b"CTIA", 1, len(keys), data_off) + index + data
    open(OUT_PATH, "wb").write(out)
    print("lit_audio.bin: entries=%d bytes=%d (%.2f MB)" %
          (len(keys), len(out), len(out) / 1048576.0))
    return 0


if __name__ == "__main__":
    sys.exit(main())
