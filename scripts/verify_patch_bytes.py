#!/usr/bin/env python3
"""
T0.4 — 二进制补丁字节级校验

用途：patch 是 4~6 字节的精确修改，肉眼/strings 无法确认。本脚本直接读指定偏移
     校验补丁是否生效，用于 manager_patched 和（将来若需要的）libsair_asr.so。

用法：
    python3 scripts/verify_patch_bytes.py manager_patched
    python3 scripts/verify_patch_bytes.py --all --dir /var/upgrade

校验项（来自逆向定论，见方案 §2.2 / §12.4）：
    manager 0x34af: b"reboot\\0" -> b"resp &\\0"   (.rodata 字符串等长替换)
    manager 0x2e04: bl system@plt 保持不动 (e1a00000 为 NOP 变体，此处只确认非 NOP)
    libsair_asr.so 0x2270: b"\\x49\\x03\\x00\\x1a"(bne) -> b"\\x00\\xf0\\x20\\xe3"(NOP)
                      —— 仅当将来日志确认 pre_auth 失败才需要，默认不启用
"""
import sys
import os
import argparse

# (名称, 偏移, 期望字节, 说明)
# 注意：reboot\0 与 resp &\0 都是 7 字节（等长替换），按 7 字节读取校验。
CHECKS = {
    "manager": [
        ("manager reboot->resp", 0x34AF, b"resp &\x00",
         "S2 补丁：异常退出改为拉起 resp 守护脚本（7 字节等长替换）"),
        ("manager bl system 保留", 0x2E04, None,
         "确认 0x2e04 未被 NOP（保留 bl system，仅改字符串）"),
    ],
    "libsair_asr": [
        ("asr pre_auth bne->nop", 0x2270, b"\x00\xf0\x20\xe3",
         "wakeup-fix（默认不启用，仅 pre_auth 失败时才需要）"),
    ],
}


def check_file(path, kind, quiet=False):
    """返回 (pass_count, fail_count, skip_count)"""
    p = f = s = 0
    if not os.path.isfile(path):
        if not quiet:
            print(f"  [FAIL] 文件不存在: {path}")
        return 0, 1, 0

    with open(path, "rb") as fh:
        data = fh.read()
    size = len(data)
    if not quiet:
        print(f"  文件: {path} ({size} bytes)")

    for name, off, expected, desc in CHECKS.get(kind, []):
        # 读取长度：期望字节为 7 字节（reboot\0→resp &\0），其他按自身长度
        nread = 7 if expected == b"resp &\x00" else (len(expected) if expected else 4)
        if off + nread > size:
            print(f"  [FAIL] {name}: 偏移 0x{off:X} 超出文件大小")
            f += 1
            continue
        actual = data[off:off + nread]
        if expected is None:
            # 特殊项：确认 0x2e04 处不是 NOP(e1a00000 小端 = 00 00 a0 e1)
            if actual[:4] == b"\x00\x00\xa0\xe1":
                print(f"  [FAIL] {name}: 0x{off:X} 被改成 NOP（方案要求保留 bl system）")
                f += 1
            else:
                print(f"  [PASS] {name}: 0x{off:X} 保留原指令 ({actual[:4].hex()})")
                p += 1
            continue
        if actual[:len(expected)] == expected:
            print(f"  [PASS] {name}: 0x{off:X} = {expected!r}")
            p += 1
        else:
            print(f"  [FAIL] {name}: 0x{off:X} = {actual[:len(expected)]!r}, "
                  f"期望 {expected!r} —— 补丁未生效或版本不匹配")
            f += 1
        if not quiet:
            print(f"         {desc}")
    return p, f, s


def guess_kind(path):
    base = os.path.basename(path).lower()
    if "manager" in base:
        return "manager"
    if "sair_asr" in base or "asr" in base:
        return "libsair_asr"
    return None


def main():
    ap = argparse.ArgumentParser(description="校验二进制补丁字节")
    ap.add_argument("files", nargs="*", help="待校验文件")
    ap.add_argument("--all", action="store_true", help="校验目录下所有已知文件")
    ap.add_argument("--dir", default="/var/upgrade", help="--all 时的目录")
    ap.add_argument("--kind", choices=list(CHECKS.keys()), help="强制指定校验类型")
    args = ap.parse_args()

    targets = []
    if args.all:
        d = args.dir
        for fname, kind in [("manager_patched", "manager"),
                            ("manager", "manager"),
                            ("libsair_asr.so", "libsair_asr")]:
            fp = os.path.join(d, fname)
            if os.path.isfile(fp):
                targets.append((fp, kind))
        if not targets:
            print(f"[ERROR] {d} 下未找到已知文件")
            sys.exit(1)
    elif args.files:
        for fp in args.files:
            kind = args.kind or guess_kind(fp)
            if not kind:
                print(f"[WARN] 无法识别文件类型: {fp}（用 --kind 指定）")
                continue
            targets.append((fp, kind))
    else:
        ap.print_help()
        sys.exit(1)

    tp = tf = 0
    print("=" * 60)
    print(" 二进制补丁字节校验")
    print("=" * 60)
    for fp, kind in targets:
        print(f"\n[{kind}]")
        p, f, s = check_file(fp, kind)
        tp += p; tf += f

    print("\n" + "=" * 60)
    print(f" 结果: {tp} PASS / {tf} FAIL")
    print("=" * 60)
    sys.exit(1 if tf else 0)


if __name__ == "__main__":
    main()
