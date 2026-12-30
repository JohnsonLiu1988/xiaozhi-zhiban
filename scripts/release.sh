#!/bin/bash
# 发布脚本：升版 → 更新 CHANGELOG → 提交 → 打 tag
#
# 用法：
#   scripts/release.sh <assistant|xwebd|launcher> <major|minor|patch> [--notes-file <path>] [--push]
#   scripts/release.sh <assistant|xwebd|launcher> <x.y.z>             [--notes-file <path>] [--push]
#   scripts/release.sh --help
#
# 示例：
#   scripts/release.sh assistant patch        # 4.1.5 -> 4.1.6
#   scripts/release.sh xwebd 2.0.0            # 显式指定版本
#   scripts/release.sh launcher patch         # 2.3.54 -> 2.3.55
#   scripts/release.sh assistant minor --push # 升版并推送分支与 tag
#
# 约定：在 develop 分支执行；脚本只提交 .version 与 CHANGELOG.md，
# 推送后由 CI 编译并同步预编译产物到 main，tag 触发 release 工作流发布产物。
set -euo pipefail

REPO_ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
cd "$REPO_ROOT"

die() { echo "错误: $*" >&2; exit 1; }

usage() {
    cat <<'EOF'
发布脚本：升版 → 更新 CHANGELOG → 提交 → 打 tag

用法：
  scripts/release.sh <module> <bump> [--notes-file <path>] [--push]
  scripts/release.sh --help

参数：
  module        assistant | xwebd | launcher
  bump          major | minor | patch | x.y.z（显式版本必须大于当前版本）
  --notes-file  使用人工整理的 release note 作为 CHANGELOG 条目（可选；
                 默认仍按上次 tag 以来的提交自动生成）
  --push        提交后同时推送 develop 与 tag，由 CI 编译并创建 GitHub Release

示例：
  scripts/release.sh assistant patch          # 4.1.5 -> 4.1.6（问题修复）
  scripts/release.sh assistant minor          # 4.1.5 -> 4.2.0（兼容性新增功能）
  scripts/release.sh xwebd major              # 1.6.0 -> 2.0.0（不兼容变更）
  scripts/release.sh xwebd 1.7.3              # 显式指定版本
  scripts/release.sh launcher patch           # 2.3.54 -> 2.3.55（启动器修复）
  scripts/release.sh assistant patch --push   # 升版并推送，CI 自动发布

执行前提：
  - 当前分支为 develop，且工作区干净（无未提交改动）
  - 目标版本大于 .version 中的当前版本，且该版本 tag 尚未存在

脚本行为：
  1. 更新 device/<module>/.version
  2. 将上次 tag 以来的提交生成条目并插入 CHANGELOG.md
  3. 提交 chore(release): <module> vX.Y.Z
  4. 创建 annotated tag <module>-vX.Y.Z

后续流程：
  推送 tag 后，release 工作流从该 tag 编译、校验版本号并创建带二进制的
  GitHub Release；build-and-sync 工作流会把预编译产物同步到 main。
EOF
}

for arg in "$@"; do
    case "$arg" in
        -h|--help) usage; exit 0 ;;
    esac
done

PUSH=0
NOTES_FILE=""
ARGS=()
while [ "$#" -gt 0 ]; do
    arg="$1"; shift
    if [ "$arg" = "--push" ]; then
        PUSH=1
    elif [ "$arg" = "--notes-file" ]; then
        [ "$#" -gt 0 ] || die "--notes-file 缺少文件路径"
        NOTES_FILE="$1"; shift
        [ -f "$NOTES_FILE" ] || die "找不到 release note 文件: $NOTES_FILE"
    else
        ARGS+=("$arg")
    fi
done

[ "${#ARGS[@]}" -eq 2 ] || { usage >&2; exit 1; }
MODULE="${ARGS[0]}"
BUMP="${ARGS[1]}"

case "$MODULE" in
    assistant) TAG_PREFIX="assistant" ;;
    xwebd)     TAG_PREFIX="xwebd" ;;
    launcher)  TAG_PREFIX="launcher" ;;
    *) die "未知模块 '$MODULE'（可选 assistant / xwebd / launcher）" ;;
esac

VERSION_DIR="$MODULE"
[ "$MODULE" = "launcher" ] && VERSION_DIR="launcher-stub" # 目录名带 -stub
VERSION_FILE="device/$VERSION_DIR/.version"
[ -f "$VERSION_FILE" ] || die "找不到 $VERSION_FILE"
CURRENT="$(tr -d '[:space:]' < "$VERSION_FILE")"
[[ "$CURRENT" =~ ^[0-9]+\.[0-9]+\.[0-9]+$ ]] || die "$VERSION_FILE 内容不是合法 SemVer: $CURRENT"

# 计算目标版本
if [[ "$BUMP" =~ ^[0-9]+\.[0-9]+\.[0-9]+$ ]]; then
    TARGET="$BUMP"
else
    IFS='.' read -r CUR_MAJOR CUR_MINOR CUR_PATCH <<< "$CURRENT"
    case "$BUMP" in
        major) TARGET="$((CUR_MAJOR + 1)).0.0" ;;
        minor) TARGET="${CUR_MAJOR}.$((CUR_MINOR + 1)).0" ;;
        patch) TARGET="${CUR_MAJOR}.${CUR_MINOR}.$((CUR_PATCH + 1))" ;;
        *) die "未知升版类型 '$BUMP'（可选 major / minor / patch / x.y.z）" ;;
    esac
fi

IFS='.' read -r CUR_MAJOR CUR_MINOR CUR_PATCH <<< "$CURRENT"
IFS='.' read -r TGT_MAJOR TGT_MINOR TGT_PATCH <<< "$TARGET"
if (( TGT_MAJOR < CUR_MAJOR )) \
    || (( TGT_MAJOR == CUR_MAJOR && TGT_MINOR < CUR_MINOR )) \
    || (( TGT_MAJOR == CUR_MAJOR && TGT_MINOR == CUR_MINOR && TGT_PATCH <= CUR_PATCH )); then
    die "目标版本 $TARGET 必须大于当前版本 $CURRENT"
fi

# 前置检查
BRANCH="$(git rev-parse --abbrev-ref HEAD)"
[ "$BRANCH" = "develop" ] || die "请在 develop 分支执行（当前: $BRANCH）"
# 与 scripts/version.sh 的 dirty 口径一致：只检查 tracked 改动，忽略工作区临时未跟踪文件
[ -z "$(git status --porcelain --untracked-files=no)" ] || die "工作区有未提交改动，请先提交或暂存"

TAG="${TAG_PREFIX}-v${TARGET}"
git rev-parse -q --verify "refs/tags/$TAG" >/dev/null && die "tag $TAG 已存在"

# 生成 CHANGELOG 条目
LAST_TAG="$(git describe --tags --abbrev=0 --match "${TAG_PREFIX}-v[0-9]*" 2>/dev/null || true)"
if [ -n "$LAST_TAG" ]; then
    LOG_RANGE=("${LAST_TAG}..HEAD")
else
    # 尚未打过 tag（首次发布）：从 .version 最近一次变更处起算，避免把全部历史写进 CHANGELOG
    BASE_COMMIT="$(git log -1 --format=%H -- "$VERSION_FILE" 2>/dev/null || true)"
    if [ -n "$BASE_COMMIT" ]; then
        LOG_RANGE=("${BASE_COMMIT}..HEAD")
    else
        LOG_RANGE=(-n 30)
    fi
fi
if [ -n "$NOTES_FILE" ]; then
    NOTES="$(cat "$NOTES_FILE")"
else
    NOTES="$(git log --no-merges --pretty=format:'- %s (%h)' "${LOG_RANGE[@]}" \
        | grep -Ev '^- (chore\(ci\)|release):' || true)"
    [ -n "$NOTES" ] || NOTES="- 无新增提交"
fi

SECTION="## ${MODULE} v${TARGET} ($(date +%F))

${NOTES}
"

if [ ! -f CHANGELOG.md ]; then
    cat > CHANGELOG.md <<'EOF'
# Changelog

本项目按 [SemVer](https://semver.org/lang/zh-CN/) 管理版本，条目由 `scripts/release.sh` 自动生成，最新版本在最上方。
EOF
fi

TMP_FILE="$(mktemp)"
SECTION_FILE="$(mktemp)"
printf '%s\n' "$SECTION" > "$SECTION_FILE"
# awk -v 在 BSD awk 下无法承载多行字符串，改为从临时文件读入
awk -v section_file="$SECTION_FILE" '
    BEGIN {
        while ((getline line < section_file) > 0) section = section line "\n";
        close(section_file);
        inserted = 0;
    }
    /^## / && !inserted { printf "%s", section; inserted = 1 }
    { print }
    END { if (!inserted) { printf "\n%s", section } }
' CHANGELOG.md > "$TMP_FILE"
mv "$TMP_FILE" CHANGELOG.md
rm -f "$SECTION_FILE"

# 写入版本、提交、打 tag
printf '%s\n' "$TARGET" > "$VERSION_FILE"
git add "$VERSION_FILE" CHANGELOG.md
git commit -m "chore(release): ${MODULE} v${TARGET}"
git tag -a "$TAG" -m "${MODULE} v${TARGET}"

echo ""
echo "已创建发布提交与 tag: $TAG"
if [ "$PUSH" -eq 1 ]; then
    git push origin HEAD:develop
    git push origin "$TAG"
    echo "已推送 develop 与 $TAG，CI 将编译并创建 GitHub Release"
else
    echo "下一步推送："
    echo "  git push origin develop && git push origin $TAG"
    echo "（下次可直接加 --push，由脚本完成推送）"
fi