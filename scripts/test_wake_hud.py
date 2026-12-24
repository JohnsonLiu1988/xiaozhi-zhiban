#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""语音唤醒动画 HUD 回归测试（T5.40）

两种运行模式：
  --unit    离线单元测试（默认，无需设备）：宿主 gcc 编译 scripts/test_wake_hud.c，
            直接 include 固件使用的 device/launcher-stub/wake_hud_logic.h，
            覆盖状态源解析、默认 ERROR 解耦、日志回退与动画状态机。CI 每次构建必跑。
  --device  真机闭环：校验默认 ERROR 级别下唤醒 → 状态文件 → launcher_stub 动画日志
            → framebuffer 声波像素变化 → 中止后 2s 渐隐消失的完整链路。
  --all     依次执行两种模式。

真机模式可通过 --dev IP:PORT 指定设备；默认从 adb 自动探测 wlan0 IP。
"""
import argparse
import os
import struct
import subprocess
import sys
import tempfile
import time
import urllib.error
import urllib.request

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
UNIT_SRC = os.path.join(ROOT, "scripts", "test_wake_hud.c")
LOGIC_INC = os.path.join(ROOT, "device", "launcher-stub")
STUB_LOG = "/mnt/udisk/zhiban/logs/launcher_stub.log"
SAIR_LOG = "/mnt/udisk/zhiban/logs/xiaozhi.log"
STATUS_FILE = "/tmp/sair_status.json"
CMD_FILE = "/tmp/sair_cmd.json"
FB_REMOTE = "/tmp/zb_test_fb.raw"
FB_W, FB_PHYS_H, FB_PAGES = 480, 800, 2
FB_BYTES = FB_W * FB_PHYS_H * 2 * FB_PAGES

RESULTS = []


def check(name, ok, detail=""):
    RESULTS.append((name, bool(ok), detail))
    tag = "PASS" if ok else "FAIL"
    print(f"{tag} | {name}" + (f" | {detail[:140]}" if detail else ""))
    return bool(ok)


def run_static_guards():
    """静态护栏：防止迭代中把状态源改回日志级别依赖或移除 HUD 调用点。"""
    def rd(rel):
        with open(os.path.join(ROOT, rel), encoding="utf-8") as f:
            return f.read()

    main_c = rd("device/assistant/src/main.c")
    plog_c = rd("device/assistant/src/plog.c")
    plog_h = rd("device/assistant/include/plog.h")
    stub_c = rd("device/launcher-stub/launcher_stub.c")
    level_h = rd("device/common/zb_log_level.h")
    guards = [
        ("sair 7 个状态转移均为 PLOG_I（受日志级别过滤）",
         all(f'PLOG_I("STATE", "{s}:' in main_c for s in
             ("Starting", "Activating", "Idle", "Connecting", "Listening", "Speaking", "Cleaning"))),
        ("plog 无绕过级别过滤的 STATE 例外",
         "PLOG_LEVEL_STATE" not in plog_c and "PLOG_LEVEL_STATE" not in plog_h),
        ("版本变更无临时提级绕过 ERROR",
         "plog_set_level(PLOG_LEVEL_DEBUG)" not in main_c and
         "g_stub_log_level = ZB_LL_DEBUG" not in stub_c),
        ("三路日志过滤均为纯级别比较（无隐藏例外）",
         "if (level > g_plog_level)\n        return;" in plog_c and
         "if (level > g_stub_log_level) return;" in stub_c and
         "if (level > g_plog_level) return;" in rd("device/xwebd/src/xwebd.c")),
        ("launcher_stub 主状态源为 /tmp/sair_status.json",
         'zb_sair_state_from_file("/tmp/sair_status.json"' in stub_c),
        ("唤醒动画 HUD 在 present_osd 处叠加",
         "present_osd:" in stub_c and "wake_hud_draw();" in stub_c),
        ("设备三路默认日志级别为 ERROR", "#define ZB_LL_DEFAULT ZB_LL_ERROR" in level_h),
    ]
    for name, ok in guards:
        check("GUARD " + name, ok)


def run_unit():
    with tempfile.TemporaryDirectory() as td:
        exe = os.path.join(td, "test_wake_hud")
        cmd = ["gcc", "-std=gnu99", "-Wall", "-Wextra", "-Werror",
               "-I", LOGIC_INC, UNIT_SRC, "-o", exe]
        try:
            p = subprocess.run(cmd, capture_output=True, text=True)
        except FileNotFoundError:
            return check("UNIT 编译 gcc 可用", False, "gcc not found")
        if p.returncode != 0:
            return check("UNIT 编译通过", False, (p.stderr or p.stdout)[-500:])
        r = subprocess.run([exe], capture_output=True, text=True, timeout=30)
        print(r.stdout.strip())
        lines = [l for l in r.stdout.splitlines() if l.startswith("PASS |") or l.startswith("FAIL |")]
        ok = r.returncode == 0 and lines and all(l.startswith("PASS |") for l in lines)
        ret = check("UNIT 唤醒动画纯逻辑回归", ok, f"{len(lines)} 项断言")
        run_static_guards()
        return ret


def adb(cmd, timeout=20):
    try:
        p = subprocess.run(["adb", "shell", cmd], capture_output=True, text=True, timeout=timeout)
        return p.stdout.strip()
    except Exception as e:
        return ""


def detect_dev():
    out = adb("ip addr show wlan0 2>/dev/null | awk '/inet /{print $2}' | cut -d/ -f1")
    if not out:
        out = adb("ifconfig wlan0 2>/dev/null | awk '/inet /{print $2}' | cut -d: -f2")
    ip = out.splitlines()[0].strip() if out.strip() else ""
    return f"{ip}:8080" if ip else "192.168.88.116:8080"


def http(method, path, body=None, dev="", timeout=8):
    req = urllib.request.Request(f"http://{dev}{path}",
                                 data=body.encode() if isinstance(body, str) else body,
                                 method=method)
    if isinstance(body, str):
        req.add_header("Content-Type", "application/json")
    try:
        with urllib.request.urlopen(req, timeout=timeout) as r:
            return r.status, r.read().decode(errors="replace")
    except urllib.error.HTTPError as e:
        return e.code, e.read().decode(errors="replace")
    except Exception as e:
        return -1, str(e)


def rgb565(px):
    r = ((px >> 11) & 0x1F) << 3
    g = ((px >> 5) & 0x3F) << 2
    b = (px & 0x1F) << 3
    return r, g, b


def count_hud_colors(raw):
    """统计两页 framebuffer 中唤醒 HUD 的状态色像素数，及声波区帧间差异用采样集。
    逻辑 (x,y) → 物理页内 (px=479-y, py=x)，与 launcher_stub fb_px 一致。"""
    if len(raw) < FB_BYTES:
        return None
    page_bytes = FB_W * FB_PHYS_H * 2
    stats = {"green": 0, "blue": 0, "purple": 0}
    for page in range(FB_PAGES):
        off = page * page_bytes
        # HUD 卡片区域 X=180..620, Y=148..332 → py 180..620, px 148..332
        for py in range(180, 620, 2):
            for px in range(148, 332, 2):
                idx = off + (py * FB_W + px) * 2
                r, g, b = rgb565(struct.unpack_from("<H", raw, idx)[0])
                if g > 150 and g > r + 40 and g > b + 20:
                    stats["green"] += 1
                elif b > 170 and b > r + 40 and g > 130 and r < 150:
                    stats["blue"] += 1
                elif b > 170 and r > 140 and g < 175 and b > g + 40:
                    stats["purple"] += 1
    return stats


def wave_diff(b1, b2):
    """比较两帧声波柱区域(两页)的像素变化数，验证是动态动画而非静态卡片。"""
    if not b1 or not b2 or len(b1) < FB_BYTES or len(b2) < FB_BYTES:
        return -1
    page_bytes = FB_W * FB_PHYS_H * 2
    n = 0
    for page in range(FB_PAGES):
        off = page * page_bytes
        for py in range(270, 530, 2):
            for px in range(170, 240, 2):
                idx = off + (py * FB_W + px) * 2
                if b1[idx:idx + 2] != b2[idx:idx + 2]:
                    n += 1
    return n


def capture_fb(local_dir):
    adb(f"dd if=/dev/fb0 of={FB_REMOTE} bs=4096 count=375 2>/dev/null")
    local = os.path.join(local_dir, "fb.raw")
    try:
        p = subprocess.run(["adb", "pull", FB_REMOTE, local],
                           capture_output=True, text=True, timeout=30)
        if p.returncode != 0 or not os.path.exists(local):
            return None
        with open(local, "rb") as f:
            return f.read()
    finally:
        adb(f"rm -f {FB_REMOTE}")


def wait_until(fn, timeout, step=0.3):
    deadline = time.time() + timeout
    while time.time() < deadline:
        v = fn()
        if v:
            return v
        time.sleep(step)
    return None


LAUNCHER_LEVEL_CONF = "/var/upgrade/.launcher_log_level"


def active_state():
    s = adb(f"cat {STATUS_FILE}")
    return s if any(k in s for k in ('"Connecting"', '"Listening"', '"Speaking"')) else None


def send_sair_cmd(cmd):
    adb(f"printf '%s' '{{\"cmd\":\"{cmd}\"}}' > {CMD_FILE}")


def run_device(dev):
    print(f"设备: {dev}")
    st, body = http("GET", "/api/config", dev=dev)
    level = ""
    try:
        import json
        level = str(json.loads(body).get("log_level", "")).upper()
    except Exception:
        pass
    check("D1 默认日志级别为 ERROR", st == 200 and level == "ERROR", f"log_level={level or body[:60]}")

    before_status = adb(f"cat {STATUS_FILE}")
    check("D2 唤醒前状态为 Idle", '"state":"Idle"' in before_status, before_status[:80])

    with tempfile.TemporaryDirectory() as td:
        base = capture_fb(td)
        base_stats = count_hud_colors(base) if base else None
        check("D3 framebuffer 抓取成功(480x1600x2)", base_stats is not None,
              f"bytes={len(base) if base else 0}")
        base_active = (base_stats["green"] + base_stats["blue"] + base_stats["purple"]) if base_stats else -1
        check("D4 记录唤醒前 HUD 区域基线色", 0 <= base_active < 3000, f"baseline_active_px={base_active}")

        # ---- 第一轮：保持默认 ERROR 级别，验证动画不依赖日志级别 ----
        try:
            sair_n0 = int(adb(f"wc -l < {SAIR_LOG}").strip()) + 1
        except ValueError:
            sair_n0 = 1
        send_sair_cmd("wakeup")
        state = wait_until(active_state, timeout=25, step=0.5)
        check("D5 wakeup 触发状态转移", state is not None, (state or "").strip()[:100])
        if not state:
            return

        f1 = capture_fb(td)
        time.sleep(0.35)
        f2 = capture_fb(td)
        s1, s2 = count_hud_colors(f1) if f1 else None, count_hud_colors(f2) if f2 else None
        if s1 and s2:
            a1 = s1["green"] + s1["blue"] + s1["purple"]
            a2 = s2["green"] + s2["blue"] + s2["purple"]
            diff = wave_diff(f1, f2)
            check("D6 默认 ERROR 下 HUD 状态色可见", max(a1, a2) > base_active + 600,
                  f"baseline={base_active} green={s1['green']}/{s2['green']} blue={s1['blue']}/{s2['blue']} purple={s1['purple']}/{s2['purple']}")
            check("D7 声波动画帧间变化", diff > 10, f"wave_px_diff={diff}")
        else:
            check("D6 默认 ERROR 下 HUD 状态色可见", False, "framebuffer 抓取失败")
            check("D7 声波动画帧间变化", False, "framebuffer 抓取失败")

        new_sair = adb(f"tail -n +{sair_n0} {SAIR_LOG}")
        new_state_lines = [l for l in new_sair.splitlines() if "[STATE]" in l or "[S]" in l]
        check("D8 ERROR 级别下 xiaozhi.log 无状态行新增",
              len(new_state_lines) == 0,
              f"new_lines={len(new_sair.splitlines())} state_hits={len(new_state_lines)}")

        send_sair_cmd("abort")
        idle = wait_until(lambda: ('"state":"Idle"' in adb(f"cat {STATUS_FILE}") or None),
                          timeout=30, step=0.5)
        time.sleep(2.5)  # 等 2000ms 渐隐收尾完成
        end_fb = capture_fb(td)
        end_stats = count_hud_colors(end_fb) if end_fb else None
        end_active = (end_stats["green"] + end_stats["blue"] + end_stats["purple"]) if end_stats else -1
        check("D9 会话结束收尾后 HUD 消失", idle is not None and 0 <= end_active <= base_active + 100,
              f"idle={idle is not None} baseline={base_active} active_px={end_active}")

        # ---- 第二轮：临时开 INFO 验证 launcher_stub 状态机日志，结束恢复 ERROR ----
        orig_level = adb(f"cat {LAUNCHER_LEVEL_CONF} 2>/dev/null").strip() or "log_level=ERROR"
        try:
            adb(f"echo 'log_level=INFO' > {LAUNCHER_LEVEL_CONF}")
            time.sleep(1.2)  # 等 stub 热重载级别
            try:
                n0 = int(adb(f"wc -l < {STUB_LOG}").strip()) + 1
            except ValueError:
                n0 = 1
            send_sair_cmd("wakeup")
            started = wait_until(lambda: ("voice hud start state=STATE:" in
                                          adb(f"tail -n +{n0} {STUB_LOG}") or None),
                                 timeout=20, step=0.4)
            check("D10 launcher_stub 动画状态机日志触发", started is not None,
                  "voice hud start" if started else "超时未见 voice hud start")
            time.sleep(1.5)  # 等 sair 进入 Listening 再中止，避免与 wakeup 命令竞争
            send_sair_cmd("abort")
            stopped = wait_until(lambda: ("voice hud stop" in
                                          adb(f"tail -n +{n0} {STUB_LOG}") or None),
                                 timeout=30, step=0.5)
            check("D11 launcher_stub 动画收尾日志触发", stopped is not None,
                  "voice hud stop" if stopped else "超时未见 voice hud stop")
        finally:
            adb(f"echo '{orig_level}' > {LAUNCHER_LEVEL_CONF}")


def main():
    ap = argparse.ArgumentParser(description="语音唤醒动画 HUD 回归测试")
    ap.add_argument("--unit", action="store_true", help="仅运行离线单元测试（默认）")
    ap.add_argument("--device", action="store_true", help="运行真机闭环测试")
    ap.add_argument("--all", action="store_true", help="离线单测 + 真机闭环")
    ap.add_argument("--dev", default="", help="设备地址 IP:PORT（默认从 adb 探测）")
    args = ap.parse_args()

    if args.device:
        run_device(args.dev or detect_dev())
    elif args.all:
        run_unit()
        print()
        run_device(args.dev or detect_dev())
    else:
        run_unit()

    passed = sum(1 for _, ok, _ in RESULTS if ok)
    print("\n" + "=" * 50)
    print(f"唤醒动画测试: {passed}/{len(RESULTS)} 通过")
    fails = [(n, d) for n, ok, d in RESULTS if not ok]
    if fails:
        print("失败项:")
        for n, d in fails:
            print(f"  - {n}: {d[:120]}")
    return 1 if fails else 0


if __name__ == "__main__":
    sys.exit(main())
