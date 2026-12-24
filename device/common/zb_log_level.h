/**
 * zb_log_level.h - 设备端统一日志级别解析与持久化（T5.37）
 *
 * 三路设备日志（xwebd / sair / launcher_stub）共用同一套级别语义：
 *   ERROR=0 < WARN=1 < INFO=2 < DEBUG=3，默认 ERROR（最小化闪存写入）。
 *
 * 配置文件放在 /var/upgrade（jffs2 持久分区），与可执行程序同生命周期，
 * 不依赖 /mnt/udisk 异步挂载；写入采用 tmp + rename 原子替换。
 */
#ifndef ZB_LOG_LEVEL_H
#define ZB_LOG_LEVEL_H

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <ctype.h>
#include <unistd.h>

#define ZB_LL_ERROR 0
#define ZB_LL_WARN  1
#define ZB_LL_INFO  2
#define ZB_LL_DEBUG 3
#define ZB_LL_DEFAULT ZB_LL_ERROR

#define ZB_LAUNCHER_LOG_LEVEL_CONF "/var/upgrade/.launcher_log_level"
#define ZB_SAIR_LOG_LEVEL_CONF     "/var/upgrade/.sair_log_level"

static inline const char *zb_log_level_name(int level)
{
    switch (level) {
        case ZB_LL_DEBUG: return "DEBUG";
        case ZB_LL_INFO:  return "INFO";
        case ZB_LL_WARN:  return "WARN";
        default:          return "ERROR";
    }
}

static inline char zb_log_level_tag(int level)
{
    switch (level) {
        case ZB_LL_DEBUG: return 'D';
        case ZB_LL_INFO:  return 'I';
        case ZB_LL_WARN:  return 'W';
        default:          return 'E';
    }
}

/* 解析 DEBUG/INFO/WARN(WARNING)/ERROR 或 0-3；成功返回 0 */
static inline int zb_log_level_parse(const char *s, int *out)
{
    char up[16];
    int i = 0;
    if (!s || !out) return -1;
    while (*s == ' ' || *s == '\t') s++;
    if (!*s) return -1;
    while (*s && *s != '\n' && *s != '\r' && *s != ' ' && *s != '\t' && i < 15)
        up[i++] = (char)toupper((unsigned char)*s++);
    up[i] = '\0';
    if (strcmp(up, "DEBUG") == 0) *out = ZB_LL_DEBUG;
    else if (strcmp(up, "INFO") == 0) *out = ZB_LL_INFO;
    else if (strcmp(up, "WARN") == 0 || strcmp(up, "WARNING") == 0) *out = ZB_LL_WARN;
    else if (strcmp(up, "ERROR") == 0) *out = ZB_LL_ERROR;
    else if (up[0] >= '0' && up[0] <= '3' && up[1] == '\0') *out = up[0] - '0';
    else return -1;
    return 0;
}

/* 读取 "log_level=NAME" 或 单独 "NAME"；文件缺失或值非法时返回 def */
static inline int zb_log_level_load(const char *path, int def)
{
    char line[128];
    int level = def;
    FILE *fp;
    if (!path) return def;
    fp = fopen(path, "r");
    if (!fp) return def;
    while (fgets(line, sizeof(line), fp)) {
        char *p = line;
        while (*p == ' ' || *p == '\t') p++;
        if (!*p || *p == '#' || *p == '\n' || *p == '\r') continue;
        if (strncmp(p, "log_level=", 10) == 0) p += 10;
        if (zb_log_level_parse(p, &level) == 0) break;
    }
    fclose(fp);
    return level;
}

/* 原子写入 "log_level=NAME\n"；成功返回 0 */
static inline int zb_log_level_save(const char *path, int level)
{
    char tmp[256];
    FILE *fp;
    int n, rc;
    if (!path) return -1;
    snprintf(tmp, sizeof(tmp), "%s.tmp", path);
    fp = fopen(tmp, "w");
    if (!fp) return -1;
    n = fprintf(fp, "log_level=%s\n", zb_log_level_name(level));
    rc = (n > 0 && fflush(fp) == 0 && fsync(fileno(fp)) == 0) ? 0 : -1;
    fclose(fp);
    if (rc == 0 && rename(tmp, path) != 0) rc = -1;
    if (rc != 0) unlink(tmp);
    return rc;
}

#endif /* ZB_LOG_LEVEL_H */
