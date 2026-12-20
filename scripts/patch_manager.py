#!/usr/bin/env python3
"""
T2.3 — 生成 manager_patched（S2 防复位补丁）

原理（逆向定论，见方案 §2.2）：
  manager 唯一 reboot 分支在文件偏移 0x2e04 的 `bl system@plt`；
  其 .rodata 在偏移 0x34af 有字符串 "reboot\\0"。
  把该字符串等长替换为 "resp &\\0"（7 字节），保留 bl system 指令不动，
  则子进程异常退出时 manager 执行 system("resp &") 拉起守护脚本，而非 reboot。

用法：
    python3 scripts/patch_manager.py toolchain/device-libs/manager.orig
    python3 scripts/patch_manager.py <src> -o <dst>
    python3 scripts/patch_manager.py --verify <patched>   # 仅校验不生成

安全检查：
  - 源文件 0x34af 必须是 "reboot\\0"，否则拒绝（版本不匹配）
  - 已是 "resp &\\0" 则提示跳过（幂等）
  - 0x2e04 的 bl system 指令不得被 NOP（00 00 a0 e1）
  - 输出不覆盖源文件（保留原版用于回退）
"""
import sys
import os
import argparse
import hashlib

OFF_REBOOT = 0x34AF
OFF_BL_SYSTEM = 0x2E04
ORIGINAL = b"reboot\x00"
PATCHED = b"resp &\x00"          # 7 字节等长替换
NOP_ARM = b"\x00\x00\xa0\xe1"  # mov r0,r0（小端）
# 原厂 manager 大小 15256 字节（方案 §2.2 逆向记录）；不同固件可能略有差异，
# 只做提示不强制，关键以 0x34af 字节校验为准。
EXPECTED_SIZE = 15256


def md5(data):
    return hashlib.md5(data).hexdigest()


def check_patched(data, label):
    """校验补丁状态，返回 0=已打补丁, 1=未打补丁, 2=异常"""
    if OFF_REBOOT + 7 > len(data):
        print(f"[ERROR] {label}: 文件太小 ({len(data)}B)，偏移 0x{OFF_REBOOT:X} 越界")
        return 2
    cur = data[OFF_REBOOT:OFF_REBOOT + 7]
    bl = data[OFF_BL_SYSTEM:OFF_BL_SYSTEM + 4] if OFF_BL_SYSTEM + 4 <= len(data) else b""
    if bl == NOP_ARM:
        print(f"[ERROR] {label}: 0x{OFF_BL_SYSTEM:X} 被改成 NOP（方案要求保留 bl system）")
        return 2
    if cur == PATCHED:
        return 0
    if cur == ORIGINAL:
        return 1
    print(f"[ERROR] {label}: 0x{OFF_REBOOT:X} = {cur!r}，既非 reboot\\0 也非 resp &\\0，版本不匹配")
    return 2


def main():
    ap = argparse.ArgumentParser(description="生成 manager_patched（S2 reboot→resp 补丁）")
    ap.add_argument("src", nargs="?", help="原始 manager 路径")
    ap.add_argument("-o", "--output", help="输出路径（默认 <src 目录>/manager_patched）")
    ap.add_argument("--verify", metavar="FILE", help="仅校验指定文件是否已打补丁")
    args = ap.parse_args()

    if args.verify:
        data = open(args.verify, "rb").read()
        st = check_patched(data, args.verify)
        print(f"  文件: {args.verify} ({len(data)}B, md5={md5(data)})")
        if st == 0:
            print("  [OK] 已打补丁（reboot\\0 → resp &\\0），bl system 保留")
            sys.exit(0)
        elif st == 1:
            print("  [FAIL] 未打补丁")
            sys.exit(1)
        else:
            sys.exit(2)

    if not args.src:
        ap.print_help()
        sys.exit(1)
    src = os.path.abspath(args.src)
    if not os.path.isfile(src):
        print(f"[ERROR] 源文件不存在: {src}")
        sys.exit(1)
    dst = os.path.abspath(args.output) if args.output else os.path.join(
        os.path.dirname(src), "manager_patched")
    if os.path.abspath(dst) == src:
        print("[ERROR] 输出不能覆盖源文件（保留原版用于回退）")
        sys.exit(1)

    data = bytearray(open(src, "rb").read())
    print(f"源文件: {src} ({len(data)}B, md5={md5(data)})")
    if len(data) != EXPECTED_SIZE:
        print(f"  [提示] 大小与预期 {EXPECTED_SIZE}B 不同，以字节校验为准")

    st = check_patched(data, src)
    if st == 2:
        sys.exit(2)
    if st == 0:
        print("源已是补丁版本，无需重复打补丁。")
        sys.exit(0)

    # 执行补丁
    data[OFF_REBOOT:OFF_REBOOT + 7] = PATCHED
    # 复核
    if check_patched(data, "patched") != 0:
        print("[ERROR] 补丁后复核失败")
        sys.exit(2)
    open(dst, "wb").write(data)
    print(f"\n[OK] 已生成: {dst} ({len(data)}B, md5={md5(data)})")
    print(f"     0x{OFF_REBOOT:X}: {ORIGINAL!r} -> {PATCHED!r}")
    print(f"     0x{OFF_BL_SYSTEM:X}: bl system 保留")
    print("\n部署: 传到设备 /var/upgrade/manager_patched，wrapper 的 S2 行会自动 bind")
    print("回退: 删除 /var/upgrade/manager_patched 或建 DISABLE_B 后重启")


if __name__ == "__main__":
    main()
