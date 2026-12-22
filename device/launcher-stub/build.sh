#!/bin/bash
# 最小 launcher stub 构建脚本
# 依赖: 编译机 /opt/zb-build/sdk + 从设备取回的 libapplib.so / libapconfig.so / libconfigpart.so
#       (放到 LIB_DIR, 默认 $SCRIPT_DIR 或 /opt/zb-build/launcher-stub)
set -e
SCRIPT_DIR="$(cd "$(dirname "$0")" && pwd)"
SDK_PATH="${SDK_PATH:-/opt/zb-build/sdk}"
export PATH="$SDK_PATH/bin:$PATH"
CC=${CC:-arm-buildroot-linux-uclibcgnueabi-gcc}
STRIP=${STRIP:-arm-buildroot-linux-uclibcgnueabi-strip}
SYSROOT="$SDK_PATH/arm-buildroot-linux-uclibcgnueabi/sysroot"
REVERSE_INCLUDE="$SCRIPT_DIR/../assistant/include/reverse"
LIB_DIR="${LIB_DIR:-$SCRIPT_DIR}"
STUB_DIR="${STUB_DIR:-$SCRIPT_DIR/build/stubs}"
mkdir -p "$STUB_DIR" "$SCRIPT_DIR/build"
$CC -Wall -Os -g0 -mcpu=cortex-a5 -mfloat-abi=soft -no-pie --sysroot="$SYSROOT" \
    -I"$REVERSE_INCLUDE" -D_GNU_SOURCE \
    "$SCRIPT_DIR/launcher_stub.c" "$SCRIPT_DIR/sound_fx.c" \
    -L"$LIB_DIR" -Wl,--no-as-needed -lapplib -lapconfig -lconfigpart -Wl,--allow-shlib-undefined -lpthread -lrt \
    -o "$SCRIPT_DIR/build/launcher_new"
# 不加 -rdynamic：applib_run_module() 内部 dlsym(handle,"main") 在 uClibc 下会先命中
# 主程序导出的全局符号；一旦 stub 导出 main，原生 setting.so 的 wifi_setup 场景就永远
# 加载不到（实测递归启动第二个 stub）。stub 不需要向 dlopen 的模块导出自身符号。
$STRIP --strip-unneeded "$SCRIPT_DIR/build/launcher_new" 2>/dev/null || true
ls -l "$SCRIPT_DIR/build/launcher_new"
