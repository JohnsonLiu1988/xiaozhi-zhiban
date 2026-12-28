#!/bin/bash
# 版本号计算（供 device/*/build.sh source 使用）
#
# 约定：
#   基准版本 = 模块目录下的 .version 文件（人工/scripts/release.sh 维护，构建不修改）
#   构建版本 = 基准版本 + git 元数据，用于区分同一基准版本下的不同构建
#     - HEAD 恰好是 <prefix>-vX.Y.Z tag      -> X.Y.Z（正式发布版本）
#     - 否则                              -> X.Y.Z-dev.<提交数>+<短SHA>[.dirty]
#   .dirty 仅表示「源码有未提交改动」：排除构建产物目录(prebuilt/、build/)，
#   否则 CI 顺序编译 assistant→xwebd→launcher 时，前一个 build.sh 回写
#   tracked prebuilt/ 会让后两个模块被误判为 dirty（同一 SHA 出现两种版本串）。
#     - 无 git 环境（如源码压缩包）        -> X.Y.Z
#
# 用法：source scripts/version.sh && compute_version "$BASE" assistant

REPO_ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"

# compute_version <base-version> <tag-prefix>
# 输出满足 SemVer 2.0.0 的版本字符串
compute_version() {
    local base="$1"
    local prefix="$2"

    if ! git -C "$REPO_ROOT" rev-parse --git-dir >/dev/null 2>&1; then
        printf '%s\n' "$base"
        return 0
    fi

    local exact
    exact="$(git -C "$REPO_ROOT" describe --tags --exact-match --match "${prefix}-v[0-9]*" 2>/dev/null || true)"
    if [ -n "$exact" ]; then
        printf '%s\n' "${exact#${prefix}-v}"
        return 0
    fi

    local last_tag count sha dirty
    last_tag="$(git -C "$REPO_ROOT" describe --tags --abbrev=0 --match "${prefix}-v[0-9]*" 2>/dev/null || true)"
    if [ -n "$last_tag" ]; then
        count="$(git -C "$REPO_ROOT" rev-list --count "${last_tag}..HEAD")"
    else
        count="$(git -C "$REPO_ROOT" rev-list --count HEAD)"
    fi
    sha="$(git -C "$REPO_ROOT" rev-parse --short=7 HEAD)"

    dirty=""
    if [ -n "$(git -C "$REPO_ROOT" status --porcelain --untracked-files=no \
            -- . ':!*/prebuilt/*' ':!*/build/*')" ]; then
        dirty=".dirty"
    fi

    printf '%s-dev.%s+%s%s\n' "$base" "$count" "$sha" "$dirty"
}