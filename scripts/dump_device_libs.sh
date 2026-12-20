#!/bin/sh
# =============================================================================
# T0.1 — 从设备 dump 真实 so 库与原始二进制（launcher 替换构建前置）
#
# 用途：launcher stub 必须链接设备上的真库（libapplib/libapconfig/libconfigpart），
#       用空 stub 库会导致 get_config 无法解析而退出；manager 补丁也需要原始二进制。
#
# 设备连接方式：项目面板已支持 ADB（有线）与 WiFi（网络）。本脚本用 adb，
#       若设备通过 WiFi 连接，先 `adb connect <device-ip>:5555`。
#
# 用法：
#   sh scripts/dump_device_libs.sh                 # dump 到项目 toolchain/device-libs/
#   OUT=/path/to/dir sh scripts/dump_device_libs.sh  # 指定输出目录
#
# 前置：设备已连接（adb devices 可见），且 /usr/lib 下的 so 可读。
# 说明：这些 so 是厂商资产且凭据绑定设备，不随仓库分发（已加入 .gitignore）。
# =============================================================================
set -e

PROJECT_DIR="$(cd "$(dirname "$0")/.." && pwd)"
OUT="${OUT:-$PROJECT_DIR/toolchain/device-libs}"
ADB="${ADB:-adb}"

# 设备上的源路径（GS705B 原厂固件）
LIB_SRC="/usr/lib"
BIN_SRC="/usr/bin"
RESOURCE_SRC="/usr/local/resource/duilite"

echo "==> 输出目录: $OUT"
echo "==> 检查设备连接..."
if ! command -v "$ADB" >/dev/null 2>&1; then
    echo "错误: 未找到 adb，请先安装 Android Platform Tools 或确认 ADB 在 PATH 中" >&2
    exit 1
fi
DEVICES=$($ADB devices | awk 'NR>1 && $2=="device" {print $1}' | wc -l | tr -d ' ')
if [ "$DEVICES" -lt 1 ]; then
    echo "错误: 无已连接设备。请先用 USB 连接，或 adb connect <ip>:5555" >&2
    $ADB devices >&2
    exit 1
fi
echo "    已连接设备数: $DEVICES"

mkdir -p "$OUT"
cd "$OUT"

dump() {
    src="$1"; dst="$2"
    printf '    %-52s -> %s\n' "$src" "$dst"
    if ! $ADB pull "$src" "$dst" 2>/dev/null; then
        echo "    [警告] 拉取失败: $src（可能路径不同或权限不足）" >&2
        return 1
    fi
}

echo "==> 拉取真实 so 库（构建 stub 必需）:"
fail=0
dump "$LIB_SRC/libapplib.so"     "libapplib.so"     || fail=1
dump "$LIB_SRC/libapconfig.so"   "libapconfig.so"   || fail=1
dump "$LIB_SRC/libconfigpart.so" "libconfigpart.so" || fail=1

echo "==> 拉取原始二进制（生成 manager_patched / 备份）:"
dump "$BIN_SRC/manager"  "manager.orig"  || fail=1
dump "$BIN_SRC/launcher" "launcher.orig" || true

echo "==> 拉取授权档案（唤醒修复已由 1d6ab0f 在 sair 内实现，此处仅备份留档，可选）:"
dump "$RESOURCE_SRC/saveprofile.txt" "saveprofile.txt" || true

echo "==> 生成 MD5SUM:"
rm -f MD5SUM
for f in libapplib.so libapconfig.so libconfigpart.so manager.orig launcher.orig saveprofile.txt; do
    [ -f "$f" ] || continue
    if command -v md5 >/dev/null 2>&1; then
        md5 -q "$f" | awk -v n="$f" '{print $1"  "n}' >> MD5SUM
    else
        md5sum "$f" >> MD5SUM
    fi
done
cat MD5SUM

echo "==> 生成 manifest（供 CI / 验证脚本核对）:"
cat > MANIFEST.txt <<EOF
# 从设备 dump 的库与二进制清单
# 设备: $($ADB shell 'cat /proc/cpuinfo 2>/dev/null | grep -m1 Hardware || echo unknown' 2>/dev/null | tr -d '\r')
# dump 时间: $(date '+%Y-%m-%d %H:%M:%S %z')
# 用途: launcher stub 构建链接 / manager 补丁源
EOF

if [ "$fail" -ne 0 ]; then
    echo "" >&2
    echo "==> 部分必需文件拉取失败，请检查设备路径后重试。" >&2
    echo "    参考：adb shell 'ls -l /usr/lib/libapplib.so /usr/lib/libapconfig.so /usr/lib/libconfigpart.so'" >&2
    exit 1
fi

echo ""
echo "==> 完成。下一步："
echo "    1. 核对 MD5SUM 与设备原始文件一致"
echo "    2. 将 so 放到远程构建机对应目录（LIB_DIR），或作为 CI secret / git-lfs 提供"
echo "    3. 执行 T0.3 构建 job 与 T0.4 静态验证"
