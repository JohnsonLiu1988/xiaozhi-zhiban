/**
 * zb_log_paths.h - 设备端统一日志路径解析（T5.36 / A0+A1 收尾）
 *
 * 背景：/var/upgrade (nand0p5, 10MB) 只放可执行代码，所有日志统一迁到
 *       /mnt/udisk/zhiban/logs (nand0p6, 57MB 持久分区)。
 *
 * 关键约束：/mnt/udisk 由原厂 manager 异步挂载，开机早期尚未挂载时
 *           往该目录写文件会落到 rootfs，因此必须先核对 /proc/mounts。
 *           未就绪时最多等待 3 秒，仍不可用则回退 /var/upgrade 旧路径，
 *           保证任何启动时序下日志都不丢。
 */
#ifndef ZB_LOG_PATHS_H
#define ZB_LOG_PATHS_H

#include <stdio.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#define ZB_LOG_DIR  "/mnt/udisk/zhiban/logs"
#define ZB_OLD_DIR  "/var/upgrade"

static inline int zb_udisk_ready(void)
{
    FILE *fp = fopen("/proc/mounts", "r");
    if (!fp) return 0;
    char line[512];
    int mounted = 0;
    while (fgets(line, sizeof(line), fp)) {
        if (strstr(line, " /mnt/udisk ")) { mounted = 1; break; }
    }
    fclose(fp);
    if (!mounted) return 0;

    if (access(ZB_LOG_DIR, W_OK) == 0) return 1;
    if (mkdir("/mnt/udisk/zhiban", 0755) != 0 &&
        access("/mnt/udisk/zhiban", F_OK) != 0) return 0;
    if (mkdir(ZB_LOG_DIR, 0755) != 0 &&
        access(ZB_LOG_DIR, F_OK) != 0) return 0;
    return access(ZB_LOG_DIR, W_OK) == 0;
}

/* 写日志路径：返回 1=使用 udisk，0=回退 /var/upgrade */
static inline int zb_log_write_path(const char *name, char *out, size_t sz)
{
    for (int i = 0; i < 30; i++) {
        if (zb_udisk_ready()) {
            snprintf(out, sz, "%s/%s", ZB_LOG_DIR, name);
            return 1;
        }
        usleep(100000);
    }
    snprintf(out, sz, "%s/%s", ZB_OLD_DIR, name);
    return 0;
}

/* 读日志路径：新位置优先，旧文件存在时兜底读取 */
static inline void zb_log_read_path(const char *name, char *out, size_t sz)
{
    snprintf(out, sz, "%s/%s", ZB_LOG_DIR, name);
    if (access(out, F_OK) != 0)
        snprintf(out, sz, "%s/%s", ZB_OLD_DIR, name);
}

#endif /* ZB_LOG_PATHS_H */
