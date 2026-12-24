#!/bin/bash
# 最小 launcher stub 构建脚本
# 依赖: 编译机 /opt/zb-build/sdk + 从设备取回的 libapplib.so / libapconfig.so / libconfigpart.so
#       (放到 LIB_DIR, 默认 $SCRIPT_DIR 或 /opt/zb-build/launcher-stub)
set -e
SCRIPT_DIR="$(cd "$(dirname "$0")" && pwd)"
BUILD_DIR="$SCRIPT_DIR/build"
SDK_PATH="${SDK_PATH:-/opt/zb-build/sdk}"
export PATH="$SDK_PATH/bin:$PATH"
CC=${CC:-arm-buildroot-linux-uclibcgnueabi-gcc}
STRIP=${STRIP:-arm-buildroot-linux-uclibcgnueabi-strip}
SYSROOT="$SDK_PATH/arm-buildroot-linux-uclibcgnueabi/sysroot"
REVERSE_INCLUDE="$SCRIPT_DIR/../assistant/include/reverse"
LIB_DIR="${LIB_DIR:-$SCRIPT_DIR}"
STUB_DIR="${STUB_DIR:-$BUILD_DIR/stubs}"
mkdir -p "$STUB_DIR" "$BUILD_DIR"

# 版本号只读：基准版本由 .version 维护（scripts/release.sh 升版），
# 构建时附加 git 元数据，与 assistant/xwebd 完全一致，不修改任何仓库文件
VERSION_FILE="$SCRIPT_DIR/.version"
VERSION_BASE="$(tr -d '[:space:]' < "$VERSION_FILE" 2>/dev/null || true)"
[ -n "$VERSION_BASE" ] || VERSION_BASE="2.3.54"
[[ "$VERSION_BASE" =~ ^[0-9]+\.[0-9]+\.[0-9]+$ ]] || { echo "错误: $VERSION_FILE 不是合法 SemVer: $VERSION_BASE" >&2; exit 1; }
source "$SCRIPT_DIR/../../scripts/version.sh"
BUILD_VERSION="$(compute_version "$VERSION_BASE" launcher)"
echo "#define LAUNCHER_VERSION \"$BUILD_VERSION\"" > "$BUILD_DIR/version.h"
echo "Version: $BUILD_VERSION"

$CC -Wall -Os -g0 -mcpu=cortex-a5 -mfloat-abi=soft -no-pie --sysroot="$SYSROOT" \
    -I"$BUILD_DIR" -I"$REVERSE_INCLUDE" -I"$SCRIPT_DIR/../common" -D_GNU_SOURCE \
    "$SCRIPT_DIR/launcher_stub.c" "$SCRIPT_DIR/sound_fx.c" \
    -L"$LIB_DIR" -Wl,--no-as-needed -lapplib -lapconfig -lconfigpart -Wl,--allow-shlib-undefined -lpthread -lrt \
    -o "$BUILD_DIR/launcher_new"
# 不加 -rdynamic：stub 不需要向 dlopen 的模块导出自身符号；导出 main 会与
# applib_run_module() 内部的 dlsym(...,"main") 抢符号（uClibc 按全局表查找）。
$STRIP --strip-unneeded "$BUILD_DIR/launcher_new" 2>/dev/null || true
ls -l "$BUILD_DIR/launcher_new"

PREBUILT_DIR="$SCRIPT_DIR/prebuilt"
mkdir -p "$PREBUILT_DIR"
cp "$BUILD_DIR/launcher_new" "$PREBUILT_DIR/launcher_new"
cp "$BUILD_DIR/version.h" "$PREBUILT_DIR/version.h"
echo "Copied to: $PREBUILT_DIR/launcher_new"
