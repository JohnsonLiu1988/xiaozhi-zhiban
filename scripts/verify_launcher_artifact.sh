#!/bin/sh
# =============================================================================
# T0.4 — Launcher 产物本地静态验证（Mac 可直接跑，无需交叉工具链）
#
# 用途：远程构建（GitHub Actions）产出 artifact 后，在本地做 ELF 静态检查，
#       拦截架构错误 / 动态依赖错误 / 符号缺失 / 脚本 CRLF 等低级问题，
#       减少真机往返次数。运行时行为（IPC/fb/背光）不在本脚本范围，见真机验收。
#
# 用法：
#   sh scripts/verify_launcher_artifact.sh                       # 默认检查 device/launcher-stub/build/
#   ARTIFACT_DIR=/path/to/artifact sh scripts/verify_launcher_artifact.sh
#
# 依赖：macOS 自带 file/strings/sh/md5；可选 brew install binutils（提供 readelf/nm）
# =============================================================================
set -u

SCRIPT_DIR="$(cd "$(dirname "$0")" && pwd)"
ARTIFACT_DIR="${ARTIFACT_DIR:-$SCRIPT_DIR/../device/launcher-stub/build}"
STUB_SRC="${STUB_SRC:-$SCRIPT_DIR/../device/launcher-stub}"

PASS=0; FAIL=0
ok()   { echo "  [PASS] $1"; PASS=$((PASS+1)); }
bad()  { echo "  [FAIL] $1"; FAIL=$((FAIL+1)); }
info() { echo "  [INFO] $1"; }

echo "============================================================"
echo " Launcher 产物静态验证"
echo " 产物目录: $ARTIFACT_DIR"
echo "============================================================"

# ---- 1. 文件存在性 ----
echo ""
echo "[1/5] 文件存在性"
LAUNCHER="$ARTIFACT_DIR/launcher_new"
if [ -f "$LAUNCHER" ]; then
    ok "launcher_new 存在 ($(wc -c < "$LAUNCHER" | tr -d ' ') bytes)"
else
    bad "launcher_new 不存在: $LAUNCHER"
    echo ""
    echo "结果: $PASS PASS / $FAIL FAIL —— 产物缺失，后续检查跳过"
    exit 1
fi

# 版本头文件（与 assistant/xwebd 一致，由 .version + git 元数据生成）
VERSION_H="$ARTIFACT_DIR/version.h"
if [ -f "$VERSION_H" ]; then
    if grep -q 'LAUNCHER_VERSION' "$VERSION_H"; then
        ok "version.h 存在: $(cat "$VERSION_H")"
    else
        bad "version.h 缺少 LAUNCHER_VERSION 宏"
    fi
else
    info "version.h 不存在（旧产物可忽略）"
fi

# ---- 2. ELF 架构 / ABI ----
echo ""
echo "[2/5] ELF 架构 / ABI（必须 ARM EABI soft-float）"
if command -v file >/dev/null 2>&1; then
    FOUT=$(file "$LAUNCHER")
    info "$FOUT"
    case "$FOUT" in
        *ARM*|*arm*) ok "架构为 ARM" ;;
        *) bad "架构不是 ARM（可能是本地误编译的 x86）" ;;
    esac
    case "$FOUT" in
        *EABI*|*eabi*) ok "ABI 为 EABI" ;;
        *) info "ABI 未显式标注 EABI（file 版本差异，人工确认）" ;;
    esac
else
    info "未找到 file，跳过架构检查"
fi

# 可选：readelf 深度检查
if command -v arm-linux-gnueabi-readelf >/dev/null 2>&1; then
    READELF=arm-linux-gnueabi-readelf
elif command -v readelf >/dev/null 2>&1; then
    READELF=readelf
else
    READELF=""
fi
if [ -n "$READELF" ]; then
    info "readelf: $READELF"
    NEEDED=$($READELF -d "$LAUNCHER" 2>/dev/null | grep NEEDED || true)
    if [ -n "$NEEDED" ]; then
        info "动态依赖:"; echo "$NEEDED" | sed 's/^/      /'
        case "$NEEDED" in
            *libapplib*) ok "链接 libapplib.so（真库）" ;;
            *) bad "未链接 libapplib.so（可能误用空 stub 库）" ;;
        esac
    else
        info "无 NEEDED 项（静态或读取失败，人工确认）"
    fi
else
    # Mac 无 readelf（brew binutils 在受限沙箱下装不上），用 pyelftools 做等价深度检查
    # 安装：python3 -m pip install --user pyelftools
    if python3 -c "import elftools" 2>/dev/null; then
        info "readelf 不可用，改用 pyelftools 深度检查 ELF 头/动态段"
        PYELF=$(python3 - "$LAUNCHER" <<'PYEOF'
import sys
from elftools.elf.elffile import ELFFile
p=sys.argv[1]
with open(p,'rb') as f:
    e=ELFFile(f)
    h=e.header
    flags=h['e_flags']
    machine=h['e_machine']
    soft = bool(flags & 0x200)   # EF_ARM_ABI_FLOAT_SOFT
    hard = bool(flags & 0x400)   # EF_ARM_ABI_FLOAT_HARD
    needed=[]
    dyn=e.get_section_by_name('.dynamic')
    if dyn:
        for tag in dyn.iter_tags():
            if tag.entry.d_tag=='DT_NEEDED':
                needed.append(tag.needed)
    print('MACHINE=%s' % machine)
    print('FLAGS=0x%08x' % flags)
    print('SOFT=%s' % ('1' if soft and not hard else '0'))
    print('NEEDED=%s' % ','.join(needed))
PYEOF
        )
        echo "$PYELF" | sed 's/^/      /'
        echo "$PYELF" | grep -q "MACHINE=EM_ARM" && ok "pyelftools: 架构 EM_ARM" || bad "pyelftools: 架构非 ARM"
        echo "$PYELF" | grep -q "SOFT=1" && ok "pyelftools: e_flags 软浮点位(0x200)置位" || bad "pyelftools: 未标记 soft-float（留意 hard-float 覆盖）"
        echo "$PYELF" | grep "NEEDED=" | grep -q "libapplib.so" && ok "pyelftools: 链接 libapplib.so（真库）" || bad "pyelftools: 未链接 libapplib.so"
    else
        info "未找到 readelf/pyelftools，跳过动态依赖检查（建议 python3 -m pip install --user pyelftools）"
    fi
fi

# ---- 3. 符号表 ----
echo ""
echo "[3/5] 关键符号（applib 框架函数）"
NM=""
if command -v arm-linux-gnueabi-nm >/dev/null 2>&1; then
    NM=arm-linux-gnueabi-nm
elif command -v nm >/dev/null 2>&1; then
    NM=nm
fi
if [ -n "$NM" ]; then
    SYMS=$($NM -D "$LAUNCHER" 2>/dev/null || $NM "$LAUNCHER" 2>/dev/null || true)
    # stub 是消息【接收方】：get_msg 取消息 + dispatch_msg 分发，不调用 broadcast_msg
    # （broadcast_msg 是 sair 侧发消息用的，见 device/assistant/src/main.c，不应在此检查）
    for s in applib_init applib_register_app get_msg dispatch_msg; do
        if echo "$SYMS" | grep -q "$s"; then ok "符号 $s 存在"; else bad "符号 $s 缺失"; fi
    done
else
    info "未找到 nm，跳过符号检查"
fi

# ---- 4. 关键字符串（协议号 / 版本 / 日志 tag）----
echo ""
echo "[4/5] 关键字符串（协议号 0x233/0x231、日志 tag）"
if command -v strings >/dev/null 2>&1; then
    STR=$(strings "$LAUNCHER" 2>/dev/null || true)
    for pat in "launcher" "subtitle" "standby"; do
        if echo "$STR" | grep -qi "$pat"; then ok "字符串 '$pat' 存在"; else info "字符串 '$pat' 未找到（可能被 strip/优化）"; fi
    done
else
    info "未找到 strings，跳过"
fi

# ---- 5. 脚本语法与换行 ----
echo ""
echo "[5/5] 配套脚本语法与 LF 换行"
for s in manager.wrapper.sh launcher_entry.sh resp; do
    if [ -f "$STUB_SRC/$s" ]; then
        if sh -n "$STUB_SRC/$s" 2>/dev/null; then ok "$s 语法通过"; else bad "$s 语法错误"; fi
        if command -v file >/dev/null 2>&1; then
            case "$(file "$STUB_SRC/$s")" in
                *CRLF*) bad "$s 含 CRLF（vfat 上会报 not found）" ;;
                *) ok "$s 为 LF 换行" ;;
            esac
        fi
    else
        info "$s 不在 $STUB_SRC（artifact 场景，跳过）"
    fi
done

# ---- 6. 源码 HEAD ↔ 预编译产物版本一致性（T5.41 防误部署旧产物） ----
echo ""
echo "[6/6] 源码 HEAD 与预编译产物版本一致性"
REPO_ROOT="$(cd "$SCRIPT_DIR/.." && pwd)"
if git -C "$REPO_ROOT" rev-parse --git-dir >/dev/null 2>&1; then
    CODE_SHA="$(git -C "$REPO_ROOT" log -1 --format=%h --grep='\[skip ci\]' --invert-grep 2>/dev/null)"
    for mod in assistant launcher-stub xwebd; do
        vh="$REPO_ROOT/device/$mod/prebuilt/version.h"
        if [ ! -f "$vh" ]; then
            info "$mod: prebuilt/version.h 不存在，跳过"
            continue
        fi
        ver="$(sed -n 's/.*"\([^"]*\)".*/\1/p' "$vh" | head -1)"
        artifact_sha="$(printf '%s' "$ver" | sed -n 's/.*+\([0-9a-f]\{7\}\).*/\1/p')"
        if [ -n "$CODE_SHA" ] && [ -n "$artifact_sha" ] && [ "$artifact_sha" = "$CODE_SHA" ]; then
            ok "$mod 产物版本 +$artifact_sha 与最新代码提交一致 ($ver)"
        else
            bad "$mod 产物落后: 产物 +${artifact_sha:-?} != 最新代码提交 ${CODE_SHA:-?} ($ver)；请等待 CI 回写或下载最新 artifact 后再部署"
        fi
    done
else
    info "非 git 仓库，跳过版本一致性检查"
fi

# ---- 汇总 ----
echo ""
echo "============================================================"
echo " 结果: $PASS PASS / $FAIL FAIL"
echo "============================================================"
if [ "$FAIL" -gt 0 ]; then
    echo "存在 FAIL，禁止部署到真机。" >&2
    exit 1
fi
echo "静态验证通过。可继续真机部署（S0→S1→S2）。"
