/**
 * evidence_paths.h - 排障证据目录白名单与读写策略（T5.56 第一步）
 *
 * 背景：原文件管理把路径锁死在 /var/upgrade，真正排障用的 udisk 运行日志、
 *       状态/心跳与配置快照全部够不着。改为「多根白名单 + 只读标记」：
 *
 *   /var/upgrade         可读写（升级/上传/下载/删除/清理，二进制保护清单不变）
 *   /mnt/udisk/zhiban    只读（logs/background/data/tts_cache 等排障证据）
 *   /tmp                 只读（launcher_status.json / sair_status.json 等状态）
 *
 * 安全边界：拒绝 ".."、realpath 解析后必须命中允许根（防符号链接逃逸）；
 *           只读根禁止上传/删除/清理；/var/upgrade 内的配置与心跳快照按只读文件处理。
 *
 * 由 xwebd.c 与 plugins/xwplug_files.c 共同 include，保证核心与插件规则同源。
 */
#ifndef EVIDENCE_PATHS_H
#define EVIDENCE_PATHS_H

#include <string.h>

#define EVIDENCE_WRITABLE_ROOT "/var/upgrade"

typedef struct {
    const char *path;
    int writable;
    const char *label;
} evidence_root_t;

static const evidence_root_t k_evidence_roots[] = {
    {"/var/upgrade",        1, "升级目录（可读写）"},
    {"/mnt/udisk/zhiban",   0, "运行日志与持久化数据（只读）"},
    {"/tmp",                0, "状态与心跳（只读）"},
    {NULL, 0, NULL}
};

/* /var/upgrade 内的关键配置/心跳快照：可浏览下载，禁止删除或上传覆盖 */
static const char *k_evidence_readonly_files[] = {
    ".last_heartbeat",
    "xwebd_persist.conf",
    ".voice_wakeup",
    ".launcher_log_level",
    ".sair_log_level",
    ".launcher_version",
    ".xiaozhi_version",
    NULL
};

static inline const char *evidence_basename(const char *path)
{
    const char *p = strrchr(path, '/');
    return p ? p + 1 : path;
}

static inline int evidence_is_readonly_file(const char *resolved)
{
    const char *name = evidence_basename(resolved);
    for (int i = 0; k_evidence_readonly_files[i]; i++) {
        if (strcmp(name, k_evidence_readonly_files[i]) == 0) return 1;
    }
    /* 插件独立配置 xwplug_<name>.conf 同属只读快照 */
    size_t n = strlen(name);
    if (n > 12 && strncmp(name, "xwplug_", 7) == 0 &&
        strcmp(name + n - 5, ".conf") == 0) return 1;
    return 0;
}

/* 命中白名单返回 1 并输出 writable 与标签；否则返回 0 */
static inline int evidence_check(const char *resolved, int *writable, const char **label)
{
    for (int i = 0; k_evidence_roots[i].path; i++) {
        const char *root = k_evidence_roots[i].path;
        size_t len = strlen(root);
        if (strncmp(resolved, root, len) != 0) continue;
        char next = resolved[len];
        if (next != '/' && next != '\0') continue;
        if (writable) *writable = k_evidence_roots[i].writable && !evidence_is_readonly_file(resolved);
        if (label) *label = k_evidence_roots[i].label;
        return 1;
    }
    return 0;
}

#endif /* EVIDENCE_PATHS_H */
