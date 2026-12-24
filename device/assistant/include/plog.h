#ifndef PLOG_H
#define PLOG_H

#include <stdarg.h>
#include <sys/types.h>

#define PLOG_LEVEL_ERROR 0
#define PLOG_LEVEL_WARN  1
#define PLOG_LEVEL_INFO  2
#define PLOG_LEVEL_DEBUG 3
#define PLOG_LEVEL_STATE (-1) /* T5.40: 状态广播，不受日志级别过滤（供 UI/面板读取） */

#define PLOG_PATH_DEFAULT "/mnt/udisk/zhiban/logs/xiaozhi.log"

void plog_init(const char* path);
void plog_close(void);
void plog_set_level(int level);
void plog_set_level_persist(int level); /* T5.37: 设置并持久化到 /var/upgrade/.sair_log_level */
int plog_get_level(void);
void plog_write(int level, const char* tag, const char* fmt, ...);
void plog_vwrite(int level, const char* tag, const char* fmt, va_list ap);
void plog_sync(void);
void plog_crash(const char* fmt, ...);
void plog_flush(void);
off_t plog_get_size(void);
const char* plog_get_path(void);
int plog_read_last_lines(char* buf, int buf_size, int max_lines);

#define PLOG_E(tag, fmt, ...) plog_write(PLOG_LEVEL_ERROR, tag, fmt, ##__VA_ARGS__)
#define PLOG_W(tag, fmt, ...) plog_write(PLOG_LEVEL_WARN,  tag, fmt, ##__VA_ARGS__)
#define PLOG_I(tag, fmt, ...) plog_write(PLOG_LEVEL_INFO,  tag, fmt, ##__VA_ARGS__)
#define PLOG_D(tag, fmt, ...) plog_write(PLOG_LEVEL_DEBUG, tag, fmt, ##__VA_ARGS__)
#define PLOG_STATE(tag, fmt, ...) plog_write(PLOG_LEVEL_STATE, tag, fmt, ##__VA_ARGS__)
#define PLOG_FLUSH() plog_flush()

#endif
