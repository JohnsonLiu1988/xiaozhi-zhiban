/* Minimal launcher stub for B plan: fb UI (clock/status/subtitle) + applib keepalive */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <stdarg.h>
#include <stdint.h>
#include <ctype.h>
#include <unistd.h>
#include <signal.h>
#include <fcntl.h>
#include <time.h>
#include <errno.h>
#include <sys/stat.h>
#include <dirent.h>
#include <sys/mman.h>
#include <sys/mount.h>
#include <sys/ioctl.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <netinet/in.h>
#include <netdb.h>
#include <linux/input.h>
#include <pthread.h>
#include <dlfcn.h>
#include "applib_api.h"
#include "sound_fx.h"
#include "dash_assets.h"
#include "zb_log_paths.h"
#include "zb_log_level.h"
#include "wake_hud_logic.h"
#include "version.h" /* LAUNCHER_VERSION: 由 .version + git 元数据生成，与 assistant/xwebd 一致 */

extern int applib_register_app(const char *appname);
extern int applib_unregister_app(const char *appname);

/* 物理 fb0 为 480x800 竖屏双缓冲；配置 GUI_ROTATE=90，UI 按 800x480 横屏逻辑坐标绘制 */
#define UI_W 800
#define UI_H 480
#define FB_PHYS_W 480
#define FB_PHYS_H 800
#define FB_BYTES (FB_PHYS_W * FB_PHYS_H * 2)
#define FB_REFRESH_IOCTL 0xc0046625
#define FB_GET_VSCREENINFO_IOCTL 0x4600
#define FB_PAN_DISPLAY_IOCTL 0x4606
#define FB_LCD_ENABLE_IOCTL 0x4611 /* 厂商 swc_enable_lcd(1) 用的开屏 ioctl，参数 0=enable */
#define SUBTITLE_MAX 240
#define SUB_PX_DEFAULT 24
/* T5.35 A1: 只读资源与日志外置到持久 UDISK 分区（/dev/nand0p6, 57MB），
 * /var/upgrade(nand0p5, 10MB) 只保留必须被 PATH/bind 覆盖的可执行文件与启动配置。
 * 所有资源读取遵循「/mnt/udisk/zhiban 优先 → /var/upgrade 兜底」，
 * 即使 udisk 未挂载或被 USB LUN 占用也不会白屏。 */
#define RES_ROOT    "/mnt/udisk/zhiban"
#define BG_DIR      RES_ROOT "/background"
#define BG_DIR_OLD  "/var/upgrade/background"
#define STUB_LOG_PATH RES_ROOT "/logs/launcher_stub.log"
#define DASH_SHOW_SUBTITLE 0 /* 卡片式 dashboard 暂隐藏语音助手播报字幕；改 1 恢复居中字幕胶囊 */
/* 版本路径与语音助手对齐：
 *   /var/upgrade/.launcher_version  版本标记（对齐 .xiaozhi_version）
 *   /var/upgrade/launcher           运行二进制（bind 到 /usr/bin/launcher，对齐 sair）
 *   /var/upgrade/launcher_new       待更新包（对齐 sair_new）
 *   /var/upgrade/launcher_backup    旧版备份（对齐 sair_backup）
 *   /tmp/launcher_cmd.json          热更新命令（对齐 /tmp/sair_cmd.json）
 *   /tmp/launcher_status.json       运行状态/版本（对齐 /tmp/sair_status.json）
 */

static int g_pan_warned = 0;

static volatile sig_atomic_t g_run = 1;
static void on_term(int sig) { (void)sig; g_run = 0; }

/* 统一日志级别（默认 ERROR），支持 /var/upgrade/.launcher_log_level 热重载 */
static int g_stub_log_level = ZB_LL_DEFAULT;
static char g_stub_log_level_raw[64] = "";

static void stub_log_level_reload(void)
{
    char buf[64] = {0};
    int fd = open(ZB_LAUNCHER_LOG_LEVEL_CONF, O_RDONLY);
    if (fd >= 0) {
        ssize_t n = read(fd, buf, sizeof(buf) - 1);
        close(fd);
        if (n > 0) buf[n] = 0;
    }
    if (strcmp(buf, g_stub_log_level_raw) == 0) return;
    snprintf(g_stub_log_level_raw, sizeof(g_stub_log_level_raw), "%s", buf);
    const char *p = buf;
    if (strncmp(p, "log_level=", 10) == 0) p += 10;
    int lvl = g_stub_log_level;
    if (zb_log_level_parse(p, &lvl) == 0) g_stub_log_level = lvl;
}

static void logmsg_lv(int level, const char *fmt, ...)
{
    if (level > g_stub_log_level) return;
    char line[512];
    time_t t = time(NULL);
    struct tm tmv;
    localtime_r(&t, &tmv);
    int n = snprintf(line, sizeof(line), "[%02d:%02d:%02d][%c] ",
                     tmv.tm_hour, tmv.tm_min, tmv.tm_sec,
                     zb_log_level_tag(level));
    va_list ap;
    va_start(ap, fmt);
    int m = vsnprintf(line + n, sizeof(line) - n - 2, fmt, ap);
    va_end(ap);
    if (m < 0) m = 0;
    n += m;
    if (n > (int)sizeof(line) - 2) n = (int)sizeof(line) - 2;
    line[n++] = '\n';
    static int g_log_dir_ready = 0;
    if (!g_log_dir_ready) {
        mkdir(RES_ROOT, 0755);
        mkdir(RES_ROOT "/logs", 0755);
        g_log_dir_ready = 1;
    }
    /* 长稳防日志无限增长：超过 64KB 把当前日志滚到 .old */
    struct stat ls;
    if (stat(STUB_LOG_PATH, &ls) == 0 && ls.st_size > 65536)
        rename(STUB_LOG_PATH, STUB_LOG_PATH ".old");
    int fd = open(STUB_LOG_PATH, O_WRONLY | O_CREAT | O_APPEND, 0644);
    if (fd < 0) return;
    write(fd, line, n);
    close(fd);
}

#define LOG_E(...) logmsg_lv(ZB_LL_ERROR, __VA_ARGS__)
#define LOG_W(...) logmsg_lv(ZB_LL_WARN,  __VA_ARGS__)
#define LOG_I(...) logmsg_lv(ZB_LL_INFO,  __VA_ARGS__)
#define LOG_D(...) logmsg_lv(ZB_LL_DEBUG, __VA_ARGS__)

/* T5.39: 热更新信号与命令通道，与语音助手一致（cmd.json + SIGUSR1 + execv，PID 不变） */
static struct sigaction g_old_sigusr1_sa;
static volatile sig_atomic_t g_hot_update_pending = 0;

/* PID 转十进制 ASCII，返回长度；纯算术，async-signal-safe（信号上下文不用 snprintf） */
static int pid_to_dec(int pid, char *out, int sz)
{
    char tmp[16];
    int n = 0;
    if (pid <= 0) { if (sz > 1) { out[0] = '0'; out[1] = '\0'; return 1; } return 0; }
    while (pid > 0 && n < (int)sizeof(tmp)) { tmp[n++] = (char)('0' + pid % 10); pid /= 10; }
    int k = 0;
    while (n > 0 && k + 1 < sz) out[k++] = tmp[--n];
    out[k] = '\0';
    return k;
}

/* 写热更新识别标记：由 launcher 自己写，与 xwebd /api/launcher/upgrade 写入内容一致，
 * 使 adb 手动热更与面板热更行为一致，不再依赖调用方预先写标记
 * （对齐 sair 通过 app_running_list 自识别热更新）。async-signal-safe。 */
static void launcher_write_hot_mark(int pid)
{
    char mark[16];
    int len = pid_to_dec(pid, mark, sizeof(mark));
    int fd = open("/var/upgrade/.launcher_hot_update", O_WRONLY | O_CREAT | O_TRUNC, 0644);
    if (fd >= 0) { if (len > 0) (void)write(fd, mark, (size_t)len); close(fd); }
}

static void sigusr1_handler(int sig)
{
    /* get_msg 空闲阻塞约 30s，若仅置标志等主循环处理，热更新会延迟半分钟。
     * 与 sair 的 cmd.json + SIGUSR1 + execvp 语义一致：收到 upgrade 命令时
     * 在信号上下文直接 execv（open/read/close/strstr/unlink/execv/_exit 均为
     * async-signal-safe），秒级完成、PID 不变、不重启设备。 */
    int fd = open("/tmp/launcher_cmd.json", O_RDONLY);
    if (fd >= 0) {
        char buf[128];
        ssize_t n = read(fd, buf, sizeof(buf) - 1);
        close(fd);
        if (n > 0) {
            buf[n] = '\0';
            if (strstr(buf, "upgrade")) {
                launcher_write_hot_mark((int)getpid());
                unlink("/tmp/launcher_cmd.json");
                unlink("/tmp/launcher_status.json");
                for (int i = 3; i < 256; i++) close(i);
                char *new_argv[] = { (char *)"/var/upgrade/launcher", NULL };
                execv("/var/upgrade/launcher", new_argv);
                _exit(1);
            }
        }
    }
    /* 非升级命令：applib 自身使用 SIGUSR1 驱动定时器，必须链式调用旧处理器 */
    g_hot_update_pending = 1;
    if (g_old_sigusr1_sa.sa_handler &&
        g_old_sigusr1_sa.sa_handler != SIG_IGN &&
        g_old_sigusr1_sa.sa_handler != SIG_DFL)
        g_old_sigusr1_sa.sa_handler(sig);
}

static void stub_install_sigusr1(void)
{
    struct sigaction sa;
    memset(&sa, 0, sizeof(sa));
    sigemptyset(&sa.sa_mask);
    sa.sa_handler = sigusr1_handler;
    sa.sa_flags = 0; /* 不设 SA_RESTART，避免阻塞在 get_msg 时无法及时响应 */
    sigaction(SIGUSR1, &sa, &g_old_sigusr1_sa);
    sigset_t set;
    sigemptyset(&set);
    sigaddset(&set, SIGUSR1);
    sigprocmask(SIG_UNBLOCK, &set, NULL);
}

/* T5.52: 与 sair 对齐——仅写 /tmp/launcher_cmd.json 即可触发热更，无需外部 kill SIGUSR1。
 * 在 ui_thread 低频节拍检查，发现 upgrade 命令后向自身发 SIGUSR1 走既有快速 execv 路径。 */
static void launcher_cmd_poll(void)
{
    int fd = open("/tmp/launcher_cmd.json", O_RDONLY);
    if (fd < 0) return;
    char buf[128];
    ssize_t n = read(fd, buf, sizeof(buf) - 1);
    close(fd);
    if (n > 0) {
        buf[n] = '\0';
        if (strstr(buf, "upgrade")) kill(getpid(), SIGUSR1);
    }
}

/* 读取 /tmp/launcher_cmd.json，仅当 cmd=upgrade 时执行 execv 自替换 */
static void do_launcher_hot_update(void)
{
    const char *bin = "/var/upgrade/launcher";
    char cmd_buf[256] = {0};
    int fd = open("/tmp/launcher_cmd.json", O_RDONLY);
    int has_cmd = (fd >= 0);
    if (fd >= 0) {
        ssize_t n = read(fd, cmd_buf, sizeof(cmd_buf) - 1);
        close(fd);
        if (n > 0) cmd_buf[n] = '\0';
    }
    if (!strstr(cmd_buf, "upgrade")) {
        /* applib 定时器 SIGUSR1 是正常心跳，cmd.json 不存在时静默返回，避免误报 WARN */
        if (has_cmd) LOG_W("hot update: no upgrade cmd in /tmp/launcher_cmd.json, ignored");
        return;
    }
    if (access(bin, X_OK) != 0) {
        LOG_E("hot update: %s not executable, ignored", bin);
        return;
    }
    launcher_write_hot_mark((int)getpid());
    unlink("/tmp/launcher_cmd.json");
    unlink("/tmp/launcher_status.json");
    LOG_I("hot update: execv %s pid=%d ver=%s", bin, (int)getpid(), LAUNCHER_VERSION);

    g_run = 0;
    usleep(60000); /* 等 UI 线程退出，避免写 fb 竞态 */
    int max_fd = sysconf(_SC_OPEN_MAX);
    if (max_fd > 4096) max_fd = 4096;
    for (int i = 3; i < max_fd; i++) close(i);

    char *new_argv[] = { (char *)bin, NULL };
    execv(bin, new_argv);
    LOG_E("hot update: execv failed (%s)", strerror(errno));
    _exit(1);
}

/* 写运行状态文件，供 xwebd /api/launcher/status 读取（对齐 /tmp/sair_status.json） */
static void launcher_write_status(int hot)
{
    int fd = open("/tmp/launcher_status.json", O_WRONLY | O_CREAT | O_TRUNC, 0644);
    if (fd < 0) return;
    char buf[192];
    int n = snprintf(buf, sizeof(buf), "{\"version\":\"%s\",\"pid\":%d,\"hot_update\":%s}\n",
                     LAUNCHER_VERSION, (int)getpid(), hot ? "true" : "false");
    if (n > 0) (void)write(fd, buf, (size_t)n);
    close(fd);
}

/* 启动版本标记与版本变更日志清理（对齐 sair main.c 的 .xiaozhi_version 处理） */
static void launcher_version_init(int hot)
{
    const char *ver_file = "/var/upgrade/.launcher_version";
    char old_ver[64] = {0};
    FILE *fp = fopen(ver_file, "r");
    if (fp) {
        if (fgets(old_ver, sizeof(old_ver), fp)) {
            int len = (int)strlen(old_ver);
            while (len > 0 && (old_ver[len - 1] == '\n' || old_ver[len - 1] == '\r'))
                old_ver[--len] = '\0';
        }
        fclose(fp);
    }
    if (strcmp(old_ver, LAUNCHER_VERSION) != 0) {
        int lfd = open(STUB_LOG_PATH, O_WRONLY | O_CREAT | O_TRUNC, 0644);
        if (lfd >= 0) close(lfd);
        LOG_I("version changed %s -> %s, old log cleared",
              old_ver[0] ? old_ver : "(none)", LAUNCHER_VERSION);
        fp = fopen(ver_file, "w");
        if (fp) {
            fprintf(fp, "%s\n", LAUNCHER_VERSION);
            fclose(fp);
        }
    } else if (hot) {
        LOG_I("hot update boot: version unchanged %s", LAUNCHER_VERSION);
    }
    launcher_write_status(hot);
}

/* T5.35: 只读资源路径解析 —— udisk 优先，/var/upgrade 兜底。
 * rel 为相对于 RES_ROOT 或 /var/upgrade 的路径，如 "background/bg.bmp"。
 * 返回 1=udisk, 0=旧路径, -1=均不存在。 */
static int res_path(const char *rel, char *out, size_t n)
{
    snprintf(out, n, "%s/%s", RES_ROOT, rel);
    if (access(out, R_OK) == 0) return 1;
    snprintf(out, n, "/var/upgrade/%s", rel);
    if (access(out, R_OK) == 0) return 0;
    return -1;
}

static int res_open(const char *rel)
{
    char p[192];
    if (res_path(rel, p, sizeof(p)) < 0) return -1;
    return open(p, O_RDONLY);
}

/* ---- 5x7 ASCII font (clock/status/ascii subtitle) ---- */
struct glyph { char c; uint8_t rows[7]; };
static const struct glyph g_font[] = {
    {' ', {0, 0, 0, 0, 0, 0, 0}},
    {'!', {0x04, 0x04, 0x04, 0x04, 0x04, 0x00, 0x04}},
    {'%', {0x19, 0x1A, 0x02, 0x04, 0x08, 0x0B, 0x13}},
    {'-', {0, 0, 0, 0x1F, 0, 0, 0}},
    {'+', {0, 0x04, 0x04, 0x1F, 0x04, 0x04, 0}},
    {'.', {0x00, 0x00, 0x00, 0x00, 0x00, 0x0C, 0x0C}},
    {'/', {0x01, 0x01, 0x02, 0x04, 0x08, 0x10, 0x10}},
    {':', {0x00, 0x04, 0x04, 0x00, 0x04, 0x04, 0x00}},
    {'?', {0x0E, 0x11, 0x01, 0x02, 0x04, 0x00, 0x04}},
    {'_', {0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x1F}},
    {'(', {0x02, 0x04, 0x08, 0x08, 0x08, 0x04, 0x02}},
    {')', {0x08, 0x04, 0x02, 0x02, 0x02, 0x04, 0x08}},
    {';', {0x00, 0x04, 0x04, 0x00, 0x04, 0x04, 0x08}},
    {',', {0x00, 0x00, 0x00, 0x00, 0x04, 0x04, 0x08}},
    {'0', {0x0E, 0x11, 0x13, 0x15, 0x19, 0x11, 0x0E}},
    {'1', {0x04, 0x0C, 0x04, 0x04, 0x04, 0x04, 0x0E}},
    {'2', {0x0E, 0x11, 0x01, 0x02, 0x04, 0x08, 0x1F}},
    {'3', {0x1F, 0x02, 0x04, 0x02, 0x01, 0x11, 0x0E}},
    {'4', {0x02, 0x06, 0x0A, 0x12, 0x1F, 0x02, 0x02}},
    {'5', {0x1F, 0x10, 0x1E, 0x01, 0x01, 0x11, 0x0E}},
    {'6', {0x06, 0x08, 0x10, 0x1E, 0x11, 0x11, 0x0E}},
    {'7', {0x1F, 0x01, 0x02, 0x04, 0x08, 0x08, 0x08}},
    {'8', {0x0E, 0x11, 0x11, 0x0E, 0x11, 0x11, 0x0E}},
    {'9', {0x0E, 0x11, 0x11, 0x0F, 0x01, 0x02, 0x0C}},
    {'A', {0x0E, 0x11, 0x11, 0x1F, 0x11, 0x11, 0x11}},
    {'B', {0x1E, 0x11, 0x11, 0x1E, 0x11, 0x11, 0x1E}},
    {'C', {0x0E, 0x11, 0x10, 0x10, 0x10, 0x11, 0x0E}},
    {'D', {0x1C, 0x12, 0x11, 0x11, 0x11, 0x12, 0x1C}},
    {'E', {0x1F, 0x10, 0x10, 0x1E, 0x10, 0x10, 0x1F}},
    {'F', {0x1F, 0x10, 0x10, 0x1E, 0x10, 0x10, 0x10}},
    {'G', {0x0E, 0x11, 0x10, 0x17, 0x11, 0x11, 0x0E}},
    {'H', {0x11, 0x11, 0x11, 0x1F, 0x11, 0x11, 0x11}},
    {'I', {0x0E, 0x04, 0x04, 0x04, 0x04, 0x04, 0x0E}},
    {'J', {0x07, 0x02, 0x02, 0x02, 0x02, 0x12, 0x0C}},
    {'K', {0x11, 0x12, 0x14, 0x18, 0x14, 0x12, 0x11}},
    {'L', {0x10, 0x10, 0x10, 0x10, 0x10, 0x10, 0x1F}},
    {'M', {0x11, 0x1B, 0x15, 0x15, 0x11, 0x11, 0x11}},
    {'N', {0x11, 0x19, 0x15, 0x13, 0x11, 0x11, 0x11}},
    {'O', {0x0E, 0x11, 0x11, 0x11, 0x11, 0x11, 0x0E}},
    {'P', {0x1E, 0x11, 0x11, 0x1E, 0x10, 0x10, 0x10}},
    {'Q', {0x0E, 0x11, 0x11, 0x11, 0x15, 0x12, 0x0D}},
    {'R', {0x1E, 0x11, 0x11, 0x1E, 0x14, 0x12, 0x11}},
    {'S', {0x0F, 0x10, 0x10, 0x0E, 0x01, 0x01, 0x1E}},
    {'T', {0x1F, 0x04, 0x04, 0x04, 0x04, 0x04, 0x04}},
    {'U', {0x11, 0x11, 0x11, 0x11, 0x11, 0x11, 0x0E}},
    {'V', {0x11, 0x11, 0x11, 0x11, 0x11, 0x0A, 0x04}},
    {'W', {0x11, 0x11, 0x11, 0x15, 0x15, 0x1B, 0x11}},
    {'X', {0x11, 0x11, 0x0A, 0x04, 0x0A, 0x11, 0x11}},
    {'Y', {0x11, 0x11, 0x0A, 0x04, 0x04, 0x04, 0x04}},
    {'Z', {0x1F, 0x01, 0x02, 0x04, 0x08, 0x10, 0x1F}},
    /* 小写字母 + 尖括号（T5.12 查词释义/音标需要真实大小写，避免 int. -> INT.、<非正式> -> ??） */
    {'a', {0x00, 0x00, 0x0E, 0x01, 0x0F, 0x11, 0x0F}},
    {'b', {0x10, 0x10, 0x16, 0x19, 0x11, 0x11, 0x1E}},
    {'c', {0x00, 0x00, 0x0E, 0x10, 0x10, 0x10, 0x0E}},
    {'d', {0x01, 0x01, 0x0D, 0x13, 0x11, 0x11, 0x0F}},
    {'e', {0x00, 0x00, 0x0E, 0x11, 0x1F, 0x10, 0x0E}},
    {'f', {0x06, 0x09, 0x08, 0x1C, 0x08, 0x08, 0x08}},
    {'g', {0x00, 0x00, 0x0F, 0x11, 0x0F, 0x01, 0x0E}},
    {'h', {0x10, 0x10, 0x16, 0x19, 0x11, 0x11, 0x11}},
    {'i', {0x04, 0x00, 0x0C, 0x04, 0x04, 0x04, 0x0E}},
    {'j', {0x02, 0x00, 0x06, 0x02, 0x02, 0x12, 0x0C}},
    {'k', {0x10, 0x10, 0x12, 0x14, 0x18, 0x14, 0x12}},
    {'l', {0x0C, 0x04, 0x04, 0x04, 0x04, 0x04, 0x0E}},
    {'m', {0x00, 0x00, 0x1A, 0x15, 0x15, 0x11, 0x11}},
    {'n', {0x00, 0x00, 0x16, 0x19, 0x11, 0x11, 0x11}},
    {'o', {0x00, 0x00, 0x0E, 0x11, 0x11, 0x11, 0x0E}},
    {'p', {0x00, 0x00, 0x1E, 0x11, 0x1E, 0x10, 0x10}},
    {'q', {0x00, 0x00, 0x0F, 0x11, 0x0F, 0x01, 0x01}},
    {'r', {0x00, 0x00, 0x16, 0x19, 0x10, 0x10, 0x10}},
    {'s', {0x00, 0x00, 0x0F, 0x10, 0x0E, 0x01, 0x1E}},
    {'t', {0x08, 0x08, 0x1C, 0x08, 0x08, 0x09, 0x06}},
    {'u', {0x00, 0x00, 0x11, 0x11, 0x11, 0x13, 0x0D}},
    {'v', {0x00, 0x00, 0x11, 0x11, 0x11, 0x0A, 0x04}},
    {'w', {0x00, 0x00, 0x11, 0x11, 0x15, 0x15, 0x0A}},
    {'x', {0x00, 0x00, 0x11, 0x0A, 0x04, 0x0A, 0x11}},
    {'y', {0x00, 0x00, 0x11, 0x11, 0x0F, 0x01, 0x0E}},
    {'z', {0x00, 0x00, 0x1F, 0x02, 0x04, 0x08, 0x1F}},
    {'<', {0x02, 0x04, 0x08, 0x10, 0x08, 0x04, 0x02}},
    {'>', {0x08, 0x04, 0x02, 0x01, 0x02, 0x04, 0x08}},
    {'[', {0x0E, 0x08, 0x08, 0x08, 0x08, 0x08, 0x0E}},
    {']', {0x0E, 0x02, 0x02, 0x02, 0x02, 0x02, 0x0E}},
};

/* ---- GB2312 点阵字库：gb2312_<px>.bin
 * 旧格式 GBF16（16x16 1bpp，索引/位图偏移在 8/12/16）；
 * 新格式 GBF2（8 字节魔数 + 索引/位图偏移 + u16 px 于 20，行按 8 位对齐 MSB 在前）。 */
static uint8_t *g_gb = NULL;
static size_t g_gb_size = 0;
static uint32_t g_gb_count = 0, g_gb_index = 0, g_gb_bitmap = 0;
static int g_gb_px = 0;
static void *g_gb_map = NULL;
static size_t g_gb_map_size = 0;

static void gb_unload(void)
{
    if (g_gb_map) munmap(g_gb_map, g_gb_map_size);
    g_gb_map = NULL;
    g_gb_map_size = 0;
    g_gb = NULL;
    g_gb_size = 0;
    g_gb_count = g_gb_index = g_gb_bitmap = 0;
    g_gb_px = 0;
}

static int gb_load_file(const char *path, int want_px)
{
    int fd = open(path, O_RDONLY);
    if (fd < 0) return -1;
    struct stat st;
    if (fstat(fd, &st) != 0 || st.st_size < 24) { close(fd); return -1; }
    void *m = mmap(NULL, st.st_size, PROT_READ, MAP_PRIVATE, fd, 0);
    close(fd);
    if (m == MAP_FAILED) return -1;
    uint8_t *p = (uint8_t *)m;
    int px = 0;
    if (memcmp(p, "GBF16", 5) == 0) px = 16;
    else if (memcmp(p, "GBF2", 4) == 0) memcpy(&px, p + 20, 2);
    if (px <= 0 || px > 96 || px != want_px) {
        munmap(m, (size_t)st.st_size);
        return -1;
    }
    gb_unload();
    g_gb_map = m;
    g_gb_map_size = (size_t)st.st_size;
    g_gb = p;
    g_gb_size = (size_t)st.st_size;
    memcpy(&g_gb_count, p + 8, 4);
    memcpy(&g_gb_index, p + 12, 4);
    memcpy(&g_gb_bitmap, p + 16, 4);
    g_gb_px = px;
    LOG_D("gb font loaded px=%d chars=%u size=%u", px, (unsigned)g_gb_count, (unsigned)g_gb_size);
    return 0;
}

/* 确保加载目标字号字库：SD 卡 /mnt/card/fonts 优先，其次 udisk /var/upgrade；失败回退 16px */
static void gb_ensure(int want_px)
{
    if (g_gb && g_gb_px == want_px) return;
    char path[192], rel[64];
    snprintf(path, sizeof(path), "/mnt/card/fonts/gb2312_%d.bin", want_px);
    if (gb_load_file(path, want_px) == 0) return;
    snprintf(rel, sizeof(rel), "gb2312_%d.bin", want_px);
    if (res_path(rel, path, sizeof(path)) >= 0 && gb_load_file(path, want_px) == 0) return;
    if (want_px != 16 && (!g_gb || g_gb_px != 16)) {
        if (res_path("gb2312_16.bin", path, sizeof(path)) < 0 ||
            gb_load_file(path, 16) != 0)
            LOG_W("gb font unavailable want=%d errno=%d", want_px, errno);
        else
            LOG_W("gb font fallback px=16 (want=%d)", want_px);
    }
}

static const uint8_t *gb_lookup(uint32_t cp)
{
    if (!g_gb || !g_gb_px) return NULL; /* ASCII 字形也走字库(新版字库含 0x20-0x7E) */
    uint32_t lo = 0, hi = g_gb_count;
    int rb = (g_gb_px + 7) / 8;
    uint32_t glyph_bytes = (uint32_t)rb * (uint32_t)g_gb_px;
    while (lo < hi) {
        uint32_t mid = (lo + hi) / 2;
        uint8_t *e = g_gb + g_gb_index + mid * 8;
        uint32_t u;
        memcpy(&u, e, 4);
        if (u == cp) {
            uint32_t off;
            memcpy(&off, e + 4, 4);
            if ((uint64_t)g_gb_bitmap + off + glyph_bytes > (uint64_t)g_gb_size) return NULL;
            return g_gb + g_gb_bitmap + off;
        }
        if (u < cp) lo = mid + 1;
        else hi = mid;
    }
    return NULL;
}

/* ---- 字幕独立 24px 中英混排字库（GBF2，含 GB2312 + ASCII 0x20-0x7E）----
 * 主字库保持 16px 给 18/20px UI 文字用；字幕英文不再用 5x7 放大 6 倍（马赛克且过大）。
 * 找不到时回退主字库/5x7，保证向后兼容。 */
static uint8_t *g_subf = NULL;
static size_t g_subf_size = 0;
static void *g_subf_map = NULL;
static size_t g_subf_map_size = 0;
static uint32_t g_subf_count = 0, g_subf_index = 0, g_subf_bitmap = 0;
static int g_subf_px = 0;

static void subf_ensure(void)
{
    if (g_subf) return;
    char rel[64];
    snprintf(rel, sizeof(rel), "background/gb2312_%d.bin", SUB_PX_DEFAULT);
    int fd = res_open(rel);
    if (fd < 0) return;
    struct stat st;
    if (fstat(fd, &st) != 0 || st.st_size < 24) { close(fd); return; }
    void *m = mmap(NULL, st.st_size, PROT_READ, MAP_PRIVATE, fd, 0);
    close(fd);
    if (m == MAP_FAILED) return;
    uint8_t *p = (uint8_t *)m;
    int px = 0;
    if (memcmp(p, "GBF2", 4) == 0) memcpy(&px, p + 20, 2);
    if (px != SUB_PX_DEFAULT) { munmap(m, (size_t)st.st_size); return; }
    g_subf_map = m; g_subf_map_size = (size_t)st.st_size;
    g_subf = p; g_subf_size = (size_t)st.st_size;
    memcpy(&g_subf_count, p + 8, 4);
    memcpy(&g_subf_index, p + 12, 4);
    memcpy(&g_subf_bitmap, p + 16, 4);
    g_subf_px = px;
    LOG_D("sub font loaded px=%d chars=%u size=%u", px, (unsigned)g_subf_count, (unsigned)g_subf_size);
}

static const uint8_t *subf_lookup(uint32_t cp)
{
    if (!g_subf) return NULL;
    uint32_t lo = 0, hi = g_subf_count;
    int rb = (g_subf_px + 7) / 8;
    uint32_t glyph_bytes = (uint32_t)rb * (uint32_t)g_subf_px;
    while (lo < hi) {
        uint32_t mid = (lo + hi) / 2;
        uint8_t *e = g_subf + g_subf_index + mid * 8;
        uint32_t u;
        memcpy(&u, e, 4);
        if (u == cp) {
            uint32_t off;
            memcpy(&off, e + 4, 4);
            if ((uint64_t)g_subf_bitmap + off + glyph_bytes > (uint64_t)g_subf_size) return NULL;
            return g_subf + g_subf_bitmap + off;
        }
        if (u < cp) lo = mid + 1;
        else hi = mid;
    }
    return NULL;
}

/* ---- T5.54/T5.55/T5.57 抗锯齿中英点阵字库（GBFA, 1B/px alpha, mmap 只读）----
 * 两档全字集（7445 汉字 + ASCII 0x20-0x7E），8x 超采样生成，与 dash_assets.h 同源：
 *   [0] 18x20 主小字 / 查词释义（gb2312_aa18.bin）
 *   [1] 14x16 次级小字 / 拼音 / 提示行（gb2312_aa14.bin）
 * 一档识字字库表专用（299 去重汉字，与田字格 glyphs.bin 同源 Arphic UKai 楷体）：
 *   [2] 26x26 识字字库表网格汉字（lit_lib_aa.bin）
 * 找不到或格式不符时回退内嵌字库 / 16px GBF16 点阵，保证旧设备可用。 */
#define AA_N 3
#define AA_MAIN 0
#define AA_SUB  1
#define AA_LIT  2
#define AA_MAIN_W 18
#define AA_MAIN_H 20
#define AA_SUB_W  14
#define AA_SUB_H  16
#define AA_LIT_W  26
#define AA_LIT_H  26
struct aa_font {
    const char *rel;
    int w, h;
    void *map; size_t map_size;
    uint8_t *data; size_t size;
    uint32_t count, index, bitmap;
};
static struct aa_font g_aa[AA_N] = {
    { "background/gb2312_aa18.bin", AA_MAIN_W, AA_MAIN_H, 0 },
    { "background/gb2312_aa14.bin", AA_SUB_W, AA_SUB_H, 0 },
    { "background/lit_lib_aa.bin", AA_LIT_W, AA_LIT_H, 0 },
};

static void aa_ensure(int id)
{
    if (id < 0 || id >= AA_N) return;
    struct aa_font *f = &g_aa[id];
    if (f->data) return;
    int fd = res_open(f->rel);
    if (fd < 0) return;
    struct stat st;
    if (fstat(fd, &st) != 0 || st.st_size < 24) { close(fd); return; }
    void *m = mmap(NULL, st.st_size, PROT_READ, MAP_PRIVATE, fd, 0);
    close(fd);
    if (m == MAP_FAILED) return;
    uint8_t *p = (uint8_t *)m;
    uint16_t w = 0, h = 0;
    if (memcmp(p, "GBFA", 4) != 0) { munmap(m, (size_t)st.st_size); return; }
    memcpy(&w, p + 20, 2);
    memcpy(&h, p + 22, 2);
    if (w != f->w || h != f->h) { munmap(m, (size_t)st.st_size); return; }
    f->map = m; f->map_size = (size_t)st.st_size;
    f->data = p; f->size = (size_t)st.st_size;
    memcpy(&f->count, p + 8, 4);
    memcpy(&f->index, p + 12, 4);
    memcpy(&f->bitmap, p + 16, 4);
    LOG_D("aa font loaded %dx%d chars=%u size=%u", w, h,
          (unsigned)f->count, (unsigned)f->size);
}

/* 命中返回字形 alpha 起点；*adv=0 表示 ASCII 需按墨宽计算 */
static const uint8_t *aa_lookup(int id, uint32_t cp, int *adv)
{
    if (id < 0 || id >= AA_N) return NULL;
    struct aa_font *f = &g_aa[id];
    aa_ensure(id);
    if (!f->data) return NULL;
    uint32_t lo = 0, hi = f->count;
    const uint32_t glyph_bytes = (uint32_t)(f->w * f->h);
    while (lo < hi) {
        uint32_t mid = (lo + hi) / 2;
        uint8_t *e = f->data + f->index + mid * 8;
        uint32_t u, off;
        memcpy(&u, e, 4);
        if (u == cp) {
            memcpy(&off, e + 4, 4);
            if ((uint64_t)f->bitmap + off + glyph_bytes > (uint64_t)f->size) return NULL;
            if (adv) {
                if (cp == ' ') *adv = (f->w == AA_MAIN_W) ? 5 : 3;
                else if (cp == '.') *adv = (f->w == AA_MAIN_W) ? 4 : 3;
                else if (cp < 128) *adv = 0;
                else *adv = f->w;
            }
            return f->data + f->bitmap + off;
        }
        if (u < cp) lo = mid + 1;
        else hi = mid;
    }
    return NULL;
}

static int aa_ink_adv(const uint8_t *alpha, int w, int h)
{
    int maxc = -1;
    for (int y = 0; y < h; y++)
        for (int x = w - 1; x > maxc; x--)
            if (alpha[y * w + x]) { maxc = x; break; }
    return maxc < 0 ? 4 : (maxc + 2);
}

static void aa_ensure_all(void)
{
    aa_ensure(AA_MAIN);
    aa_ensure(AA_SUB);
    aa_ensure(AA_LIT);
}

/* ---- T5.12 独立 IPA 音标字库（GBF2，24px，/var/upgrade/background/ipa_24.bin）----
 * 不动 297KB 主字库，独立加载约 13KB；找不到时回退 5x7 矢量字形。 */
static uint8_t *g_ipaf = NULL;
static size_t g_ipaf_size = 0;
static void *g_ipaf_map = NULL;
static size_t g_ipaf_map_size = 0;
static uint32_t g_ipaf_count = 0, g_ipaf_index = 0, g_ipaf_bitmap = 0;
static int g_ipaf_px = 0;

static void ipa_font_unload(void)
{
    if (g_ipaf_map) munmap(g_ipaf_map, g_ipaf_map_size);
    g_ipaf_map = NULL; g_ipaf_map_size = 0;
    g_ipaf = NULL; g_ipaf_size = 0;
    g_ipaf_count = g_ipaf_index = g_ipaf_bitmap = 0;
    g_ipaf_px = 0;
}

static int ipa_font_load(void)
{
    if (g_ipaf) return 0;
    const char *paths[] = {
        RES_ROOT "/background/ipa_24.bin",
        "/var/upgrade/background/ipa_24.bin",
        "/var/upgrade/ipa_24.bin",
        "/mnt/card/fonts/ipa_24.bin",
    };
    for (size_t i = 0; i < sizeof(paths)/sizeof(paths[0]); i++) {
        int fd = open(paths[i], O_RDONLY);
        if (fd < 0) continue;
        struct stat st;
        if (fstat(fd, &st) != 0 || st.st_size < 24) { close(fd); continue; }
        void *m = mmap(NULL, st.st_size, PROT_READ, MAP_PRIVATE, fd, 0);
        close(fd);
        if (m == MAP_FAILED) continue;
        uint8_t *p = (uint8_t *)m;
        int px = 0;
        if (memcmp(p, "GBF2", 4) == 0) memcpy(&px, p + 20, 2);
        if (px <= 0 || px > 48) { munmap(m, (size_t)st.st_size); continue; }
        ipa_font_unload();
        g_ipaf_map = m; g_ipaf_map_size = (size_t)st.st_size;
        g_ipaf = p; g_ipaf_size = (size_t)st.st_size;
        memcpy(&g_ipaf_count, p + 8, 4);
        memcpy(&g_ipaf_index, p + 12, 4);
        memcpy(&g_ipaf_bitmap, p + 16, 4);
        g_ipaf_px = px;
        LOG_D("ipa font loaded px=%d chars=%u size=%u", px, (unsigned)g_ipaf_count, (unsigned)g_ipaf_size);
        return 0;
    }
    return -1;
}

/* 返回字形位图指针，并输出实际墨宽（用于紧凑排版） */
static const uint8_t *ipa_font_lookup(uint32_t cp, int *ink_w)
{
    if (!g_ipaf || !g_ipaf_px) return NULL;
    uint32_t lo = 0, hi = g_ipaf_count;
    int rb = (g_ipaf_px + 7) / 8;
    uint32_t glyph_bytes = (uint32_t)rb * (uint32_t)g_ipaf_px;
    while (lo < hi) {
        uint32_t mid = (lo + hi) / 2;
        uint8_t *e = g_ipaf + g_ipaf_index + mid * 8;
        uint32_t u;
        memcpy(&u, e, 4);
        if (u == cp) {
            uint32_t off;
            memcpy(&off, e + 4, 4);
            if ((uint64_t)g_ipaf_bitmap + off + glyph_bytes > (uint64_t)g_ipaf_size) return NULL;
            const uint8_t *bm = g_ipaf + g_ipaf_bitmap + off;
            int right = 0;
            for (int y = 0; y < g_ipaf_px; y++)
                for (int x = g_ipaf_px - 1; x > right; x--)
                    if (bm[y * rb + (x >> 3)] & (0x80 >> (x & 7))) { right = x; break; }
            *ink_w = right + 2;
            return bm;
        }
        if (u < cp) lo = mid + 1;
        else hi = mid;
    }
    return NULL;
}

/* ---- framebuffer drawing ---- */
static uint16_t *g_fb = NULL;

static void fb_fill(uint16_t color)
{
    if (!g_fb) return;
    for (int i = 0; i < FB_PHYS_W * FB_PHYS_H; i++) g_fb[i] = color;
}

/* 横屏逻辑坐标 (800x480) -> 物理竖屏坐标 (480x800)：按 GUI_ROTATE=90 顺时针旋转 */
static void fb_px(int x, int y, uint16_t color)
{
    if (x < 0 || x >= UI_W || y < 0 || y >= UI_H) return;
    int px = FB_PHYS_W - 1 - y;
    int py = x;
    g_fb[py * FB_PHYS_W + px] = color;
}

static void fb_rect(int x, int y, int w, int h, uint16_t color)
{
    for (int yy = y; yy < y + h; yy++)
        for (int xx = x; xx < x + w; xx++)
            fb_px(xx, yy, color);
}

/* 按 alpha 混合单像素（与 fb_px 共用横屏->竖屏旋转映射） */
static void fb_blend_px(int x, int y, uint16_t color, int a)
{
    if (!g_fb || x < 0 || x >= UI_W || y < 0 || y >= UI_H) return;
    int px = FB_PHYS_W - 1 - y;
    int py = x;
    uint16_t *dst = &g_fb[py * FB_PHYS_W + px];
    if (a >= 255) { *dst = color; return; }
    uint16_t bg = *dst;
    int r = (((color >> 11) & 0x1f) * a + ((bg >> 11) & 0x1f) * (255 - a) + 127) / 255;
    int g = (((color >> 5) & 0x3f) * a + ((bg >> 5) & 0x3f) * (255 - a) + 127) / 255;
    int b = ((color & 0x1f) * a + (bg & 0x1f) * (255 - a) + 127) / 255;
    *dst = (uint16_t)((r << 11) | (g << 5) | b);
}

/* ---- 设置中心视觉原语（借鉴 zhiban-ui redesign：圆角卡片 + 发丝线 + 单色图标） ----
 * RGB565 无抗锯齿，用整数半径的圆角矩形；半径像素逐行算边界，纯 fb_px 实现。 */
static void fb_round_rect(int x, int y, int w, int h, int r, uint16_t color)
{
    if (w <= 0 || h <= 0) return;
    if (r < 1) r = 1;
    if (r > w / 2) r = w / 2;
    if (r > h / 2) r = h / 2;
    int r2 = r * r;
    for (int yy = 0; yy < h; yy++) {
        int inset = 0;
        if (yy < r || yy >= h - r) {
            int dy = (yy < r) ? (r - yy) : (yy - (h - r - 1));
            if (dy < 0) dy = 0;
            int s = 0;
            while (s < r && (s + 1) * (s + 1) <= r2 - dy * dy) s++;
            inset = r - s;
        }
        fb_rect(x + inset, y + yy, w - 2 * inset, 1, color);
    }
}

/* ---- 矢量线性图标引擎（参考 Lucide / Material Symbols 线稿风格） ----
 * 旧版 12x12 点阵放大 2 倍是马赛克（每点 2x2 方块、边缘锯齿明显）。这里改为
 * 整数 SDF（signed distance field）+ 边缘覆盖混合，直接在 framebuffer 上画
 * 抗锯齿线性图标。全程整数运算（Q4 定点），适配 -mfloat-abi=soft 的 ARM。
 * 用法：ic_begin(ox,oy,size,color) -> ic_seg()/ic_arc_dir() -> ic_end() 提交。
 */
#define IC_Q 16
#define IC_MAX_PX 64
static int16_t g_ic_sdf[IC_MAX_PX * IC_MAX_PX];
static int g_ic_x0, g_ic_y0, g_ic_w, g_ic_h;
static uint16_t g_ic_color;

static int ic_min_i(int a, int b) { return a < b ? a : b; }
static int ic_max_i(int a, int b) { return a > b ? a : b; }

/* 整数 sqrt：输入 Q8 距离平方，返回 Q4 距离 */
static int ic_sqrt_q8(unsigned int v)
{
    unsigned int r = 0, bit = 1u << 30;
    while (bit > v) bit >>= 2;
    while (bit) {
        if (v >= r + bit) { v -= r + bit; r = (r >> 1) + bit; }
        else r >>= 1;
        bit >>= 2;
    }
    return (int)r;
}

static void ic_begin(int ox, int oy, int size, uint16_t color)
{
    int i, n;
    if (size > IC_MAX_PX) size = IC_MAX_PX;
    g_ic_x0 = ox; g_ic_y0 = oy; g_ic_w = size; g_ic_h = size;
    g_ic_color = color;
    n = size * size;
    for (i = 0; i < n; i++) g_ic_sdf[i] = 32767;
}

/* 点到线段距离(Q4)，坐标均为 Q4；投影参数 t 用 Q8(0..256) 保证长线段精度 */
static int ic_seg_dist_q4(int px, int py, int ax, int ay, int bx, int by)
{
    int vx = bx - ax, vy = by - ay;
    int wx = px - ax, wy = py - ay;
    int len2 = vx * vx + vy * vy;
    int t = 0;
    if (len2 > 0) {
        t = (wx * vx + wy * vy) * 256 / len2;
        if (t < 0) t = 0;
        if (t > 256) t = 256;
    }
    {
        int dx = wx - vx * t / 256;
        int dy = wy - vy * t / 256;
        return ic_sqrt_q8((unsigned)(dx * dx + dy * dy));
    }
}

/* 胶囊线段：局部整数像素坐标，hw = 半线宽(px)。更新 SDF 取更小值 */
static void ic_seg(int ax, int ay, int bx, int by, int hw)
{
    int xmin = ic_max_i(0, ic_min_i(ax, bx) - hw - 2);
    int xmax = ic_min_i(g_ic_w - 1, ic_max_i(ax, bx) + hw + 2);
    int ymin = ic_max_i(0, ic_min_i(ay, by) - hw - 2);
    int ymax = ic_min_i(g_ic_h - 1, ic_max_i(ay, by) + hw + 2);
    int axq = ax * IC_Q, ayq = ay * IC_Q, bxq = bx * IC_Q, byq = by * IC_Q;
    int hq = hw * IC_Q;
    int x, y;
    for (y = ymin; y <= ymax; y++) {
        int py = y * IC_Q + IC_Q / 2;
        for (x = xmin; x <= xmax; x++) {
            int px = x * IC_Q + IC_Q / 2;
            int s = ic_seg_dist_q4(px, py, axq, ayq, bxq, byq) - hq;
            int idx = y * g_ic_w + x;
            if (s < g_ic_sdf[idx]) g_ic_sdf[idx] = (int16_t)s;
        }
    }
}

/* 圆弧：中心(cx,cy)、半径 r，从方向 (ux0,uy0) 到 (ux1,uy1) 的扇区（跨度 <=180°，
 * 屏幕 y 向下时角度顺时针增加）。方向向量不需归一化，仅定边界射线。 */
static void ic_arc_dir(int cx, int cy, int r, int ux0, int uy0, int ux1, int uy1, int hw)
{
    int reach = r + hw + 2;
    int xmin = ic_max_i(0, cx - reach), xmax = ic_min_i(g_ic_w - 1, cx + reach);
    int ymin = ic_max_i(0, cy - reach), ymax = ic_min_i(g_ic_h - 1, cy + reach);
    int cq = cx * IC_Q, cyq = cy * IC_Q, rq = r * IC_Q, hq = hw * IC_Q;
    int x, y;
    for (y = ymin; y <= ymax; y++) {
        int vy = y * IC_Q + IC_Q / 2 - cyq;
        for (x = xmin; x <= xmax; x++) {
            int vx = x * IC_Q + IC_Q / 2 - cq;
            if (ux0 * vy - uy0 * vx < 0) continue;
            if (vx * uy1 - vy * ux1 < 0) continue;
            {
                int dist = ic_sqrt_q8((unsigned)(vx * vx + vy * vy));
                int s = (dist > rq ? dist - rq : rq - dist) - hq; /* |dist-r| - hw，环形 */
                int idx = y * g_ic_w + x;
                if (s < g_ic_sdf[idx]) g_ic_sdf[idx] = (int16_t)s;
            }
        }
    }
}

static void ic_full_circle(int cx, int cy, int r, int hw)
{
    ic_arc_dir(cx, cy, r,  1, 0, -1, 0, hw); /* 下半 */
    ic_arc_dir(cx, cy, r, -1, 0,  1, 0, hw); /* 上半 */
}

/* 提交 SDF：每个像素按覆盖度与当前背景混合（背景来自卡片/顶栏，已先画好） */
static void ic_end(void)
{
    int x, y;
    for (y = 0; y < g_ic_h; y++) {
        for (x = 0; x < g_ic_w; x++) {
            int s = g_ic_sdf[y * g_ic_w + x];
            int cov, xx, yy, pidx;
            uint16_t bg;
            if (s >= IC_Q * 2) continue;
            cov = 128 - s * 16; /* s(Q4) -> 0..255 覆盖度，边界=128 半覆盖 */
            if (cov <= 0) continue;
            if (cov > 255) cov = 255;
            xx = g_ic_x0 + x; yy = g_ic_y0 + y;
            if (xx < 0 || xx >= UI_W || yy < 0 || yy >= UI_H) continue;
            pidx = xx * FB_PHYS_W + (FB_PHYS_W - 1 - yy);
            bg = g_fb[pidx];
            if (cov == 255) { g_fb[pidx] = g_ic_color; continue; }
            {
                int r0 = (bg >> 11) & 31, g0 = (bg >> 5) & 63, b0 = bg & 31;
                int r1 = (g_ic_color >> 11) & 31;
                int g1 = (g_ic_color >> 5) & 63;
                int b1 = g_ic_color & 31;
                int r = r0 + (r1 - r0) * cov / 255;
                int g = g0 + (g1 - g0) * cov / 255;
                int b = b0 + (b1 - b0) * cov / 255;
                g_fb[pidx] = (uint16_t)((r << 11) | (g << 5) | b);
            }
        }
    }
}

/* 图标类型：在 32x32 设计画布上定义，按 size 等比缩放 */
enum { IC_WIFI = 0, IC_BATTERY, IC_MIC, IC_GEAR, IC_BACK, IC_SUN, IC_SPEAKER,
       IC_BATTERY_LVL, IC_WIFI_LVL, IC_WORD, IC_HANZI };
/* 动态图标的级别，由调用前设置：电池=电量百分比(0..100)，WiFi=信号格数(0..3) */
static int g_icon_level = 0;

static void fb_icon_v(int ox, int oy, int size, uint16_t color, int type)
{
    int i;
    int d[8][2] = {{10,0},{7,7},{0,10},{-7,7},{-10,0},{-7,-7},{0,-10},{7,-7}};
    if (size < 16) size = 16;
    if (size > IC_MAX_PX) size = IC_MAX_PX;
#define IX(v) ((v) * size / 32)
#define IW(v) (((v) * size / 32) < 1 ? 1 : ((v) * size / 32))
    ic_begin(ox, oy, size, color);
    switch (type) {
    case IC_WIFI:
        /* 圆心在下方(16,22)，三层弧开口朝上、半径递减，网关圆点贴近最内弧 */
        ic_arc_dir(IX(16), IX(22), IX(13), -10, -6, 10, -6, IW(1));
        ic_arc_dir(IX(16), IX(22), IX(9),  -9, -5,  9, -5, IW(1));
        ic_arc_dir(IX(16), IX(22), IX(5),  -7, -3,  7, -3, IW(1));
        ic_seg(IX(16), IX(24), IX(16), IX(24), IW(2));
        break;
    case IC_BATTERY:
        ic_seg(IX(4), IX(9),  IX(26), IX(9),  IW(1));
        ic_seg(IX(4), IX(9),  IX(4),  IX(23), IW(1));
        ic_seg(IX(4), IX(23), IX(26), IX(23), IW(1));
        ic_seg(IX(26), IX(9), IX(26), IX(23), IW(1));
        ic_seg(IX(28), IX(14), IX(28), IX(18), IW(1));
        ic_seg(IX(7),  IX(13), IX(7),  IX(19), IW(1));
        ic_seg(IX(12), IX(13), IX(12), IX(19), IW(1));
        ic_seg(IX(17), IX(13), IX(17), IX(19), IW(1));
        break;
    case IC_MIC:
        ic_seg(IX(12), IX(6),  IX(12), IX(15), IW(1));
        ic_seg(IX(20), IX(6),  IX(20), IX(15), IW(1));
        ic_seg(IX(12), IX(15), IX(20), IX(15), IW(1));
        ic_arc_dir(IX(16), IX(15), IX(8), 1, 0, -1, 0, IW(1));
        ic_seg(IX(16), IX(23), IX(16), IX(27), IW(1));
        ic_seg(IX(11), IX(27), IX(21), IX(27), IW(1));
        break;
    case IC_GEAR:
        ic_full_circle(IX(16), IX(16), IX(8), IW(1));
        for (i = 0; i < 8; i++) {
            int x0 = 16 + d[i][0] * 10 / 10, y0 = 16 + d[i][1] * 10 / 10;
            int x1 = 16 + d[i][0] * 14 / 10, y1 = 16 + d[i][1] * 14 / 10;
            ic_seg(IX(x0), IX(y0), IX(x1), IX(y1), IW(1));
        }
        ic_seg(IX(16), IX(16), IX(16), IX(16), IW(2));
        break;
    case IC_BACK:
        ic_seg(IX(8),  IX(16), IX(25), IX(16), IW(1));
        ic_seg(IX(8),  IX(16), IX(16), IX(8),  IW(1));
        ic_seg(IX(8),  IX(16), IX(16), IX(24), IW(1));
        break;
    case IC_SUN:
        ic_full_circle(IX(16), IX(16), IX(6), IW(1));
        for (i = 0; i < 8; i++) {
            int x0 = 16 + d[i][0] * 9 / 10,  y0 = 16 + d[i][1] * 9 / 10;
            int x1 = 16 + d[i][0] * 14 / 10, y1 = 16 + d[i][1] * 14 / 10;
            ic_seg(IX(x0), IX(y0), IX(x1), IX(y1), IW(1));
        }
        break;
    case IC_SPEAKER:
        ic_seg(IX(7),  IX(13), IX(11), IX(13), IW(1));
        ic_seg(IX(11), IX(13), IX(17), IX(8),  IW(1));
        ic_seg(IX(17), IX(8),  IX(17), IX(24), IW(1));
        ic_seg(IX(17), IX(24), IX(11), IX(19), IW(1));
        ic_seg(IX(11), IX(19), IX(7),  IX(19), IW(1));
        break;
    case IC_WORD:
        /* 字母 A + 右侧三道声波：表达「查单词 + 读音」 */
        ic_seg(IX(4),  IX(25), IX(11), IX(7),  IW(1));
        ic_seg(IX(11), IX(7),  IX(18), IX(25), IW(1));
        ic_seg(IX(7),  IX(19), IX(15), IX(19), IW(1));
        ic_seg(IX(23), IX(13), IX(23), IX(19), IW(1));
        ic_seg(IX(26), IX(10), IX(26), IX(22), IW(1));
        ic_seg(IX(29), IX(7),  IX(29), IX(25), IW(1));
        break;
    case IC_HANZI:
        /* 田字格：汉字识字练习格 */
        ic_seg(IX(4),  IX(4),  IX(28), IX(4),  IW(1));
        ic_seg(IX(28), IX(4),  IX(28), IX(28), IW(1));
        ic_seg(IX(28), IX(28), IX(4),  IX(28), IW(1));
        ic_seg(IX(4),  IX(28), IX(4),  IX(4),  IW(1));
        ic_seg(IX(16), IX(5),  IX(16), IX(27), IW(1));
        ic_seg(IX(5),  IX(16), IX(27), IX(16), IW(1));
        break;
    case IC_BATTERY_LVL: {
        /* 外框固定 + 正极；内部按电量百分比填充 4 段（每段 25%）。
         * 低电量(<20%)由调用方传入红色 0xF800 作整体警示色。 */
        int pct = g_icon_level;
        int segs = pct < 0 ? 0 : (pct + 24) / 25; /* 0..4 */
        ic_seg(IX(4), IX(9),  IX(26), IX(9),  IW(1));
        ic_seg(IX(4), IX(9),  IX(4),  IX(23), IW(1));
        ic_seg(IX(4), IX(23), IX(26), IX(23), IW(1));
        ic_seg(IX(26), IX(9), IX(26), IX(23), IW(1));
        ic_seg(IX(28), IX(14), IX(28), IX(18), IW(1));
        for (i = 0; i < segs && i < 4; i++)
            ic_seg(IX(7 + i * 5), IX(13), IX(7 + i * 5), IX(19), IW(2));
        break;
    }
    case IC_WIFI_LVL: {
        /* 按信号格数(0..3)画同心弧：满格 3 层，递减只画内层；断连画底部圆点+斜杠 */
        int bars = g_icon_level;
        if (bars < 0) bars = 0;
        if (bars > 3) bars = 3;
        if (bars == 0) {
            ic_seg(IX(16), IX(24), IX(16), IX(24), IW(2)); /* 仅圆点 */
            ic_seg(IX(9),  IX(9),  IX(23), IX(23), IW(1)); /* 断连斜杠 */
        } else {
            if (bars >= 3) ic_arc_dir(IX(16), IX(22), IX(13), -10, -6, 10, -6, IW(1));
            if (bars >= 2) ic_arc_dir(IX(16), IX(22), IX(9),  -9, -5,  9, -5, IW(1));
            ic_arc_dir(IX(16), IX(22), IX(5),  -7, -3,  7, -3, IW(1));
            ic_seg(IX(16), IX(24), IX(16), IX(24), IW(2));
        }
        break;
    }
    default:
        break;
    }
    ic_end();
#undef IX
#undef IW
}

/* 静态小图标：设置中心连接状态卡仍用齿轮 */
static void fb_icon_gear(int x, int y, uint16_t c)     { fb_icon_v(x, y, 20, c, IC_GEAR); }
/* 动态图标：先设级别再画；低电量电池整体转红警示 */
static void fb_icon_battery_lvl(int x, int y, int size, uint16_t c, int pct)
{
    g_icon_level = pct;
    fb_icon_v(x, y, size, (pct >= 0 && pct < 20) ? 0xF800 : c, IC_BATTERY_LVL);
}
static void fb_icon_wifi_lvl(int x, int y, int size, uint16_t c, int bars)
{
    g_icon_level = bars;
    fb_icon_v(x, y, size, c, IC_WIFI_LVL);
}

/* 卡片底 + 发丝边（只画外圈，不涂黑内部） */
static void ui_card(int x, int y, int w, int h, uint16_t fill, uint16_t edge)
{
    fb_round_rect(x, y, w, h, 14, fill);
    fb_round_rect(x, y, w, 1, 1, edge);
    fb_round_rect(x, y + h - 1, w, 1, 1, edge);
    fb_rect(x, y, 1, h, edge);
    fb_rect(x + w - 1, y, 1, h, edge);
}

static int bg_active(void);
/* 主题：0=light 明亮插画，2=dark 暗夜插画；背景仅两套。
 * theme.txt `theme auto|light|dark`（默认 auto）：auto 按本地时间 19:00–次日07:00 自动 dark，
 * 其余 light；light/dark 为用户手动固定。bg_render 据此选常驻背景槽。 */
static int g_ui_theme = 0;
static int g_theme_mode = 0; /* 0=auto 1=light 2=dark */
static uint16_t g_shadow_col = 0x0000; /* 当前绘制区域阴影色 */
static uint16_t g_theme_shadow = 0x0000; /* 全局默认阴影色，可由 SD 卡 theme.txt 配置 */
static int g_draw_shadow = 0; /* 当前绘制区域是否加阴影（按区域配置） */

static void fb_ascii_glyph(const struct glyph *g, int x, int y, int scale, uint16_t color)
{
    for (int row = 0; row < 7; row++) {
        uint8_t bits = g->rows[row];
        for (int col = 0; col < 5; col++) {
            if (bits & (1 << (4 - col))) {
                int px = x + col * scale, py = y + row * scale;
                for (int dy = 0; dy < scale; dy++)
                    for (int dx = 0; dx < scale; dx++)
                        fb_px(px + dx, py + dy, color);
            }
        }
    }
}

static void fb_ascii(int x, int y, int scale, uint16_t color, const char *s)
{
    if (!g_fb) return;
    for (; *s; s++) {
        char ch = *s; /* g_font 已含真实小写字形，不再强转大写 */
        const struct glyph *g = NULL;
        for (size_t i = 0; i < sizeof(g_font) / sizeof(g_font[0]); i++) {
            if (g_font[i].c == ch) { g = &g_font[i]; break; }
        }
        if (g) {
            if (g_draw_shadow) {
                int so = (scale >= 4) ? 2 : 1;
                fb_ascii_glyph(g, x + so, y + so, scale, g_shadow_col);
            }
            fb_ascii_glyph(g, x, y, scale, color);
        }
        x += 6 * scale;
    }
}

static uint32_t utf8_next(const unsigned char **pp)
{
    const unsigned char *p = *pp;
    uint32_t cp;
    if (p[0] < 0x80) { cp = p[0]; *pp = p + 1; return cp; }
    if ((p[0] & 0xE0) == 0xC0 && (p[1] & 0xC0) == 0x80) {
        cp = ((p[0] & 0x1F) << 6) | (p[1] & 0x3F); *pp = p + 2; return cp;
    }
    if ((p[0] & 0xF0) == 0xE0 && (p[1] & 0xC0) == 0x80 && (p[2] & 0xC0) == 0x80) {
        cp = ((p[0] & 0x0F) << 12) | ((p[1] & 0x3F) << 6) | (p[2] & 0x3F); *pp = p + 3; return cp;
    }
    *pp = p + 1;
    return '?';
}

static void fb_glyph_n_draw(int x, int y, uint16_t color, const uint8_t *b, int px)
{
    int rb = (px + 7) / 8;
    for (int row = 0; row < px; row++) {
        const uint8_t *r = b + row * rb;
        for (int col = 0; col < px; col++)
            if (r[col >> 3] & (0x80 >> (col & 7)))
                fb_px(x + col, y + row, color);
    }
}

static void fb_glyph_n(int x, int y, uint16_t color, const uint8_t *b, int px)
{
    if (g_draw_shadow) {
        int so = (px >= 32) ? 2 : 1;
        fb_glyph_n_draw(x + so, y + so, g_shadow_col, b, px);
    }
    fb_glyph_n_draw(x, y, color, b, px);
}

/* 字幕行高：字号 px + 行间距（随字号增大） */
static int sub_line_h(int px)
{
    return px + (px >= 32 ? px / 4 : (px >= 24 ? 6 : 8));
}

static int fb_subtitle(int x0, int y0, int max_w, int max_lines, uint16_t color, int px, const char *s)
{
    if (!g_fb || !s || !s[0]) return 0;
    int s_ascii = (px + 3) / 7;
    if (s_ascii < 1) s_ascii = 1;
    int line_h = sub_line_h(px);
    int x = x0, y = y0, line = 1;
    const unsigned char *p = (const unsigned char *)s;
    while (*p) {
        uint32_t cp = utf8_next(&p);
        if (cp == '\n') {
            if (line >= max_lines) break;
            line++; x = x0; y += line_h; continue;
        }
        int w = (cp < 0x80) ? 6 * s_ascii : px;
        if (x + w > x0 + max_w) {
            if (line >= max_lines) break;
            line++; x = x0; y += line_h;
        }
        if (cp < 0x80) {
            char tmp[2] = {(char)cp, 0};
            int asc_off = (px - 7 * s_ascii) / 2;
            fb_ascii(x, y + (asc_off > 0 ? asc_off : 0), s_ascii, color, tmp);
        } else {
            const uint8_t *g = gb_lookup(cp);
            int gpx = g_gb_px ? g_gb_px : px;
            if (g) fb_glyph_n(x, y, color, g, gpx);
            else {
                char tmp[2] = {'?', 0};
                fb_ascii(x, y + (px - 7 * s_ascii) / 2, s_ascii, color, tmp);
            }
        }
        x += w;
    }
    return line;
}

/* ---- 字幕折行绘制: 单条字幕超宽按字自动换行 ---- */
/* 计算字库字形实际墨宽(最右置亮列+1); 无字形或空白返回 0 */
static int gb_ink_w(const uint8_t *b, int px)
{
    if (!b) return 0;
    int rb = (px + 7) / 8;
    int maxc = -1;
    for (int y = 0; y < px; y++)
        for (int c = maxc + 1; c < px; c++)
            if (b[y * rb + (c >> 3)] & (0x80 >> (c & 7))) maxc = c;
    return maxc + 1;
}

/* 字幕字符推进宽度: 中文=px; ASCII 优先字库字形(与中文同字号, 按墨宽比例排版),
 * 字库无 ASCII 时回退 5x7 位图放大(6*s_ascii); 空格/空白按 px/4 */
static int sub_char_w(uint32_t cp, int px, int s_ascii)
{
    if (cp == ' ') return px / 4 > 1 ? px / 4 : 1;
    int iw = gb_ink_w(subf_lookup(cp), g_subf_px);
    if (iw > 0) return iw + 1; /* 24px 中英字库：按墨宽紧凑推进 */
    iw = gb_ink_w(gb_lookup(cp), g_gb_px);
    if (iw > 0) return iw + 1;
    return (cp >= 0x80) ? px : 6 * s_ascii;
}

static void sub_draw_cp(int x, int y, uint16_t color, int px, int s_ascii, uint32_t cp)
{
    const uint8_t *g = subf_lookup(cp);
    int gpx = g_subf_px;
    if (!g) { g = gb_lookup(cp); gpx = g_gb_px ? g_gb_px : px; }
    if (g) {
        fb_glyph_n(x, y, color, g, gpx);
    } else if (cp < 0x80) {
        char tmp[2] = {(char)cp, 0};
        int asc_off = (px - 7 * s_ascii) / 2;
        fb_ascii(x, y + (asc_off > 0 ? asc_off : 0), s_ascii, color, tmp);
    } else {
        char tmp[2] = {'?', 0};
        fb_ascii(x, y + (px - 7 * s_ascii) / 2, s_ascii, color, tmp);
    }
}

/* 按 max_w 自动折行绘制一条字幕。base=该条字幕首视觉行的全局行号,
 * top_row=仅绘制全局行号 >= top_row 的行(超出屏幕上限不画)。返回该条占用的视觉行数。 */
static int sub_flow_ex(int x0, int y0, int max_w, int y_limit, int lh, uint16_t color, int px,
                       int s_ascii, const char *s, int base, int top_row, int center)
{
    int row = 0, x = 0, line_x0 = x0;
    const unsigned char *p = (const unsigned char *)s;
    while (*p) {
        uint32_t cp = utf8_next(&p);
        if (cp == '\n') { row++; x = 0; line_x0 = x0; continue; }
        int w = sub_char_w(cp, px, s_ascii);
        if (x + w > max_w && x > 0) { row++; x = 0; line_x0 = x0; }
        if (center && x == 0) {
            /* 预扫描当前行宽度以水平居中 */
            const unsigned char *q = p;
            int lw = w;
            while (*q && *q != '\n') {
                uint32_t c2 = utf8_next(&q);
                int w2 = sub_char_w(c2, px, s_ascii);
                if (lw + w2 > max_w) break;
                lw += w2;
            }
            line_x0 = x0 + (max_w - lw) / 2;
            if (line_x0 < x0) line_x0 = x0;
        }
        int g = base + row;
        if (g >= top_row) {
            int y = y0 + (g - top_row) * lh;
            if (y + lh <= y_limit) sub_draw_cp(line_x0 + x, y, color, px, s_ascii, cp);
        }
        x += w;
    }
    return row + 1;
}

static int sub_flow(int x0, int y0, int max_w, int y_limit, int lh, uint16_t color, int px,
                    int s_ascii, const char *s, int base, int top_row)
{
    return sub_flow_ex(x0, y0, max_w, y_limit, lh, color, px, s_ascii, s, base, top_row, 0);
}

/* 居中单行中文提示：水平/垂直居中于 [y0,y1) 区域 */
static void fb_text_center(int y0, int y1, uint16_t color, int px, const char *s)
{
    if (!g_fb || !s || !s[0]) return;
    int s_ascii = (px + 3) / 7;
    if (s_ascii < 1) s_ascii = 1;
    int w = 0;
    const unsigned char *p = (const unsigned char *)s;
    while (*p) {
        uint32_t cp = utf8_next(&p);
        w += (cp < 0x80) ? 6 * s_ascii : px;
    }
    int x = (UI_W - w) / 2;
    if (x < 8) x = 8;
    int lh = sub_line_h(px);
    int y = y0 + ((y1 - y0) - lh) / 2;
    if (y < y0) y = y0;
    fb_subtitle(x, y, w + 4, 1, color, px, s);
}

/* ---- T5.12-P4 矢量 IPA 音标字形（方案 A：5x7 点阵，UTF-8 解码查表） ----
 * 设备 gb2312_16.bin 仅 7445 汉字/ASCII，不含 IPA 符号；这里为常见音标手写
 * 5x7 点阵，复用 fb_ascii_glyph 的缩放/阴影机制，零额外字库文件。 */
struct ipa_glyph { uint32_t cp; uint8_t rows[7]; };
static const struct ipa_glyph g_ipa[] = {
    {0x0259, {0x00,0x0E,0x10,0x1E,0x11,0x0E,0x00}}, /* ə schwa：开口 e，中间横 */
    {0x02C8, {0x10,0x08,0x04,0x00,0x00,0x00,0x00}}, /* ˈ 主重音：右上短撇 */
    {0x02CC, {0x00,0x00,0x00,0x00,0x02,0x04,0x08}}, /* ˌ 次重音：右下短撇 */
    {0x028A, {0x00,0x11,0x11,0x11,0x11,0x0A,0x04}}, /* ʊ：清晰 U 形带收口 */
    {0x026A, {0x04,0x04,0x0C,0x04,0x04,0x04,0x0E}}, /* ɪ */
    {0x025B, {0x00,0x0E,0x11,0x1F,0x11,0x11,0x00}}, /* ɛ */
    {0x0254, {0x00,0x0E,0x11,0x11,0x11,0x0E,0x04}}, /* ɔ */
    {0x00E6, {0x00,0x0E,0x11,0x1F,0x11,0x11,0x13}}, /* æ */
    {0x03B8, {0x00,0x0E,0x04,0x04,0x04,0x11,0x0E}}, /* θ */
    {0x00F0, {0x00,0x0E,0x11,0x05,0x11,0x11,0x0E}}, /* ð */
    {0x0283, {0x00,0x0A,0x0A,0x0A,0x0E,0x04,0x04}}, /* ʃ */
    {0x0292, {0x00,0x04,0x04,0x0E,0x0A,0x0A,0x0A}}, /* ʒ */
    {0x014B, {0x00,0x0E,0x11,0x11,0x0F,0x01,0x0E}}, /* ŋ */
    {0x028C, {0x00,0x0E,0x11,0x11,0x0E,0x04,0x04}}, /* ʌ */
    {0x0252, {0x00,0x0E,0x11,0x11,0x11,0x0E,0x0C}}, /* ɒ */
    {0x025C, {0x00,0x0E,0x11,0x04,0x11,0x11,0x0E}}, /* ɜ */
    {0x0251, {0x00,0x0E,0x04,0x04,0x04,0x04,0x0E}}, /* ɑ */
    {0x0279, {0x00,0x1E,0x11,0x11,0x1E,0x10,0x10}}, /* ɹ */
    {0x02B0, {0x0E,0x00,0x00,0x00,0x00,0x00,0x00}}, /* ʰ 送气 */
    {0x0339, {0x00,0x00,0x00,0x00,0x00,0x00,0x1F}}, /* ̹ 圆唇下标记 */
    {0x031C, {0x1F,0x00,0x00,0x00,0x00,0x00,0x00}}, /* ̜ 略圆下标记 */
    {0x02D0, {0x00,0x00,0x0E,0x00,0x00,0x0E,0x00}}, /* ː 长音 */
    {0x2032, {0x04,0x04,0x04,0x04,0x04,0x00,0x00}}, /* ′ -primary */
    {0x02BC, {0x04,0x04,0x04,0x0C,0x00,0x00,0x00}}, /* ʼ 喉塞 */
};
static const struct glyph *ipa_find(uint32_t cp)
{
    /* 复用 g_font 中已覆盖的 ASCII 字符 */
    if (cp < 128) {
        /* g_font 已含真实小写字形 */
        for (size_t i = 0; i < sizeof(g_font)/sizeof(g_font[0]); i++)
            if ((unsigned char)g_font[i].c == cp) return &g_font[i];
        return NULL;
    }
    return NULL; /* IPA 由下方专用绘制处理 */
}
static const struct ipa_glyph *ipa_glyph_find(uint32_t cp)
{
    for (size_t i = 0; i < sizeof(g_ipa)/sizeof(g_ipa[0]); i++)
        if (g_ipa[i].cp == cp) return &g_ipa[i];
    return NULL;
}
/* T5.53: 查词页 IPA 抗锯齿字形（20x28，8x 超采样）优先，返回紧凑推进宽度 */
static void dash_blit_tint(const uint8_t *alpha, int w, int h, int ox, int oy, uint16_t color);
static int dash_ipa_lookup(uint32_t cp, const uint8_t **alpha)
{
    for (int i = 0; i < DASH_IPA_N; i++) {
        if (g_dash_ipa_cp[i] == cp) {
            *alpha = g_dash_ipa_atlas + (size_t)i * DASH_IPA_W * DASH_IPA_H;
            return g_dash_ipa_adv[i];
        }
    }
    return 0;
}

/* 绘制含 IPA 的 UTF-8 字符串（抗锯齿 IPA 字库优先，回退 24px 点阵 / 5x7 矢量）；
 * 返回像素宽度，便于居中排版。 */
static int fb_ipa_text(int x, int y, int scale, uint16_t color, const char *s)
{
    int cx = x;
    const unsigned char *p = (const unsigned char *)s;
    while (*p) {
        uint32_t cp = 0;
        int len = 0;
        if (*p < 0x80) { cp = *p; len = 1; }
        else if ((*p & 0xE0) == 0xC0 && (p[1] & 0xC0) == 0x80) {
            cp = ((p[0] & 0x1F) << 6) | (p[1] & 0x3F); len = 2;
        } else if ((*p & 0xF0) == 0xE0 && (p[1] & 0xC0) == 0x80 && (p[2] & 0xC0) == 0x80) {
            cp = ((p[0] & 0x0F) << 12) | ((p[1] & 0x3F) << 6) | (p[2] & 0x3F); len = 3;
        } else { p++; continue; }
        p += len;
        /* T5.53: 优先用 20x28 8x 超采样抗锯齿 IPA 字形（含 []，消除点阵锯齿与放大块感） */
        const uint8_t *aa = NULL;
        int aa_adv = dash_ipa_lookup(cp, &aa);
        if (aa) {
            dash_blit_tint(aa, DASH_IPA_W, DASH_IPA_H, cx, y, color);
            cx += aa_adv;
            continue;
        }
        /* 回退 24px IPA 点阵字库，失败再回退 5x7 矢量字形 */
        int ink_w = 0;
        const uint8_t *bm = ipa_font_lookup(cp, &ink_w);
        if (bm) {
            int rb = (g_ipaf_px + 7) / 8;
            for (int row = 0; row < g_ipaf_px; row++) {
                for (int col = 0; col < g_ipaf_px; col++) {
                    if (bm[row * rb + (col >> 3)] & (0x80 >> (col & 7)))
                        fb_rect(cx + col, y + row, 1, 1, color);
                }
            }
            cx += ink_w;
            continue;
        }
        if (cp < 128) {
            const struct glyph *g = ipa_find(cp);
            if (g) { fb_ascii_glyph(g, cx, y, scale, color); cx += 6 * scale; }
        } else {
            const struct ipa_glyph *ig = ipa_glyph_find(cp);
            if (ig) {
                struct glyph tmp = {0, {0}};
                memcpy(tmp.rows, ig->rows, 7);
                fb_ascii_glyph(&tmp, cx, y, scale, color);
                cx += 6 * scale;
            }
        }
    }
    return cx - x;
}

/* 在指定矩形内水平垂直居中绘制文字（按钮标签用，fb_text_center 是全屏居中） */
static void fb_text_box(int x, int y, int w, int h, uint16_t color, int px, const char *s)
{
    if (!g_fb || !s || !s[0]) return;
    int s_ascii = (px + 3) / 7;
    if (s_ascii < 1) s_ascii = 1;
    int tw = 0;
    const unsigned char *p = (const unsigned char *)s;
    while (*p) {
        uint32_t cp = utf8_next(&p);
        tw += (cp < 0x80) ? 6 * s_ascii : px;
    }
    int tx = x + (w - tw) / 2;
    if (tx < x) tx = x;
    int lh = sub_line_h(px);
    int ty = y + (h - lh) / 2;
    if (ty < y) ty = y;
    fb_subtitle(tx, ty, tw + 4, 1, color, px, s);
}

/* ---- system status helpers ---- */
static int read_trim(const char *path, char *out, int n)
{
    int fd = open(path, O_RDONLY);
    if (fd < 0) return -1;
    int r = read(fd, out, n - 1);
    close(fd);
    if (r <= 0) return -1;
    out[r] = 0;
    while (r > 0 && (out[r-1] == '\n' || out[r-1] == '\r' || out[r-1] == ' ')) out[--r] = 0;
    return r;
}

static uint64_t mono_ms(void);
/* dashboard 状态行显示真实连接的 WiFi SSID（不再显示 UP 这种无信息状态）。
 * 每 3s 经 wpa_cli status 刷新并缓存，避免每秒 fork 一次进程；非 ASCII 字符
 * 用 '?' 代替（stub 的 fb_ascii 仅支持 ASCII）。 */
static char g_ssid_cache[24] = "";
static uint64_t g_ssid_ts = 0;
static void status_wifi(char *out, int n)
{
    char b[32];
    if (read_trim("/sys/class/net/wlan0/operstate", b, sizeof(b)) <= 0 || strcmp(b, "up") != 0) {
        g_ssid_cache[0] = 0;
        snprintf(out, n, "WIFI:DOWN");
        return;
    }
    uint64_t now = mono_ms();
    if (now - g_ssid_ts > 3000) {
        g_ssid_ts = now;
        FILE *fp = popen("wpa_cli -i wlan0 -p /var/run/wpa_supplicant status 2>/dev/null", "r");
        char line[160];
        g_ssid_cache[0] = 0;
        if (fp) {
            while (fgets(line, sizeof(line), fp)) {
                if (strncmp(line, "ssid=", 5) == 0) {
                    char *s = line + 5;
                    int k = 0;
                    while (*s && *s != '\r' && *s != '\n' && k < (int)sizeof(g_ssid_cache) - 1) {
                        unsigned char c = (unsigned char)*s++;
                        g_ssid_cache[k++] = (c >= 32 && c < 127) ? (char)c : '?';
                    }
                    g_ssid_cache[k] = 0;
                    break;
                }
            }
            pclose(fp);
        }
    }
    if (g_ssid_cache[0]) snprintf(out, n, "WIFI:%s", g_ssid_cache);
    else snprintf(out, n, "WIFI:CONNECTED");
}

/* T5.44: 充电状态 0=未充电/未知 1=充电中 2=已充满（与 zhiban-ui / 小花 OS 同源 sysfs） */
static int battery_charge_state(void)
{
    char s[32];
    if (read_trim("/sys/class/power_supply/battery/status", s, sizeof(s)) <= 0) return 0;
    if (strncmp(s, "Charging", 8) == 0) return 1;
    if (strncmp(s, "Full", 4) == 0) return 2;
    return 0;
}

static void status_battery(char *out, int n)
{
    char b[32];
    if (read_trim("/sys/class/power_supply/battery/capacity", b, sizeof(b)) > 0)
        snprintf(out, n, "BAT:%s%%", b);
    else
        snprintf(out, n, "BAT:--");
}

/* S5.1 实时图标数据源：电量百分比(0..100, -1=未知) 与 WiFi 信号格数(0..3)。
 * 电量直接读 sysfs；RSSI 经 signal_poll 取，5s 节流避免每秒 fork。 */
static int battery_pct(void)
{
    char b[16];
    if (read_trim("/sys/class/power_supply/battery/capacity", b, sizeof(b)) > 0)
        return atoi(b);
    return -1;
}

static int g_rssi = -127;          /* dBm，-127=未知/断连 */
static uint64_t g_rssi_ts = 0;
static int wifi_rssi(void)
{
    uint64_t now = mono_ms();
    if (now - g_rssi_ts < 5000) return g_rssi;
    g_rssi_ts = now;
    char b[16];
    /* 断连时不必要 poll */
    if (read_trim("/sys/class/net/wlan0/operstate", b, sizeof(b)) <= 0 || strcmp(b, "up") != 0) {
        g_rssi = -127;
        return g_rssi;
    }
    FILE *fp = popen("wpa_cli -i wlan0 -p /var/run/wpa_supplicant signal_poll 2>/dev/null", "r");
    if (fp) {
        char line[128];
        while (fgets(line, sizeof(line), fp)) {
            int v;
            if (strncmp(line, "RSSI=", 5) == 0 && sscanf(line + 5, "%d", &v) == 1) {
                g_rssi = v;
                break;
            }
        }
        pclose(fp);
    }
    return g_rssi;
}

/* RSSI(dBm) -> 信号格数 0..3：-60 以上满格，-70/-80 递减，断连 0 */
static int wifi_bars(void)
{
    int r = wifi_rssi();
    if (r == -127) {
        /* RSSI 未就绪：若已关联(有 SSID)按满格显示，避免刚重启短暂误显示断连斜杠 */
        return g_ssid_cache[0] ? 3 : 0;
    }
    if (r >= -60) return 3;
    if (r >= -70) return 2;
    if (r >= -80) return 1;
    return 1; /* 极弱仍连着，保底 1 格 */
}

static void status_sair(char *out, int n)
{
    /* T5.40: 主状态源为 /tmp/sair_status.json（sair 每次状态变化原子写，
     * 与日志级别完全解耦）；仅当状态文件缺失/不可解析时回退到 xiaozhi.log 倒扫。 */
    if (zb_sair_state_from_file("/tmp/sair_status.json", out, n)) return;

    char log_path[256];
    zb_log_read_path("xiaozhi.log", log_path, sizeof(log_path));
    int fd = open(log_path, O_RDONLY);
    out[0] = 0;
    if (fd < 0) { snprintf(out, n, "STATE:-"); return; }
    off_t end = lseek(fd, 0, SEEK_END);
    static char buf[4096];
    off_t pos = end;
    for (int iter = 0; iter < 64 && pos > 0 && !out[0]; iter++) {
        off_t start = pos > (off_t)sizeof(buf) - 1 ? pos - ((off_t)sizeof(buf) - 1) : 0;
        lseek(fd, start, SEEK_SET);
        int len = read(fd, buf, (size_t)(pos - start));
        if (len <= 0) break;
        if (zb_sair_state_from_log(buf, len, out, n)) break;
        if (start == 0) break;
        pos = start + 64; /* 重叠 64 字节，防行被块边界截断 */
    }
    close(fd);
    if (!out[0]) snprintf(out, n, "STATE:-");
}

/* ---- subtitle buffer ----
 * 多行历史: sair 打字机每次推当前句前缀; 同一句的前缀扩展更新最后一行, 新句另起一行,
 * 保留最近 SUB_HIST 行; 显示时按宽度自动折行取最近若干视觉行, 上一行不立即清除。
 * 清屏(空文本/0x231)不按定时执行, 而是挂起等待 sair 状态回到 IDLE 才清屏,
 * 避免 listening/speaking 期间文字还没看完就跳回等待提示。 */
#define SUB_HIST 8
static char g_sub[SUBTITLE_MAX + 1];          /* 最新一行(活动检测/等待提示判断用) */
static char g_sub_lines[SUB_HIST][SUBTITLE_MAX + 1];
static volatile int g_sub_clear_pending = 0;  /* 待清屏标志(状态到 IDLE 才执行) */
static volatile int g_sair_idle = 1;          /* sair 当前是否 IDLE(状态轮询更新) */
static int g_sub_n = 0;
static uint64_t mono_ms(void);
static void screen_off_wake_check(void);
/* T5.12 查词卡前向声明（定义在下，供 wifi_dlg_tick / wifi_hot_tap 引用） */
static volatile int g_word_active = 0;
static int g_word_input_active = 0;
static int g_word_voice_wait = 0;
static int g_word_input_upper = 0;
static char g_word_input_buf[40] = "";
static char g_word_query_src[64] = ""; /* 语音查词原始中文，如「你好」 */
static int g_dash_word_x0 = 0, g_dash_word_y0 = 0, g_dash_word_x1 = 0, g_dash_word_y1 = 0;
static int g_dash_lit_x0 = 0, g_dash_lit_y0 = 0, g_dash_lit_x1 = 0, g_dash_lit_y1 = 0;
static volatile int g_lit_active = 0;
static int g_lit_idx = 0;
static void lit_card_tap(int x, int y);
static void lit_open(void);
static int g_word_chg_x0 = 0, g_word_chg_y0 = 0, g_word_chg_x1 = 0, g_word_chg_y1 = 0;
static int g_word_voice_x0 = 0, g_word_voice_y0 = 0, g_word_voice_x1 = 0, g_word_voice_y1 = 0;
static void word_card_tap(int x, int y);
static void word_lookup_start(const char *word);
static volatile int g_sub_dirty = 0;
/* T5.19 触摸即时反馈：按下态 + 同轮重绘，消除「点了没反应」体感 */
static volatile int g_tap_dirty = 0;
static volatile int g_tp_pressed = 0;
static int g_tp_press_x = 0, g_tp_press_y = 0;
static int g_tp_down = 0, g_tp_start_x = 0, g_tp_start_y = 0, g_tp_start_valid = 0;
static uint64_t g_tp_down_ms = 0; /* T5.21: 抬起丢失防御，按下超时强制释放 */
/* T5.22: 按 EV_SYN/SYN_REPORT 帧聚合，避免按下事件先到时沿用上次遗留坐标 */
static int g_tp_pending_down = 0, g_tp_pending_up = 0, g_tp_moved_since_sync = 0;
static int g_tp_boot_inited = 0;
static uint64_t g_tp_boot_ms = 0;
static pthread_mutex_t g_sub_lock = PTHREAD_MUTEX_INITIALIZER;

static int handle_msg(unsigned char *buf, int n)
{
    if (n <= 0) return 0;
    /* 顶部触摸区 IPC 0x39：熄屏态补写 sair 唤醒触发，避免只亮屏不唤醒 */
    if (buf[0] == 0x39) screen_off_wake_check();
    if (n > 2048) n = 2048;
    for (int off = 0; off + 9 <= n && off <= 0x140; off += 4) {
        int magic;
        memcpy(&magic, buf + off, 4);
        if (magic == 0x233) {
            int sub;
            memcpy(&sub, buf + off + 4, 4);
            if (sub == 5) {
                char *txt = (char *)(buf + off + 8);
                int max = n - (off + 8);
                if (max > SUBTITLE_MAX) max = SUBTITLE_MAX;
                int l = 0;
                while (l < max && txt[l]) l++;
                pthread_mutex_lock(&g_sub_lock);
                memcpy(g_sub, txt, l);
                g_sub[l] = 0;
                if (l == 0) {
                    /* 空文本清屏: 挂起, 等 sair 状态回 IDLE 才执行 */
                    if (g_sub_n > 0) g_sub_clear_pending = 1;
                } else {
                    int merged = 0;
                    g_sub_clear_pending = 0; /* 新字幕到达, 取消挂起的清屏 */
                    if (g_sub_n > 0) {
                        char *last = g_sub_lines[g_sub_n - 1];
                        size_t ll = strlen(last);
                        /* 打字机前缀扩展: 新文本以旧文本开头 → 更新同一行 */
                        if (ll > 0 && l >= (int)ll && strncmp(txt, last, ll) == 0) {
                            memcpy(last, txt, (size_t)l);
                            last[l] = 0;
                            merged = 1;
                        }
                    }
                    if (!merged) {
                        if (g_sub_n >= SUB_HIST) {
                            memmove(g_sub_lines[0], g_sub_lines[1],
                                    sizeof(g_sub_lines[0]) * (SUB_HIST - 1));
                            g_sub_n = SUB_HIST - 1;
                        }
                        memcpy(g_sub_lines[g_sub_n], txt, (size_t)l);
                        g_sub_lines[g_sub_n][l] = 0;
                        g_sub_n++;
                    }
                }
                int nl = g_sub_n;
                g_sub_dirty = 1;
                pthread_mutex_unlock(&g_sub_lock);
                LOG_D("subtitle update len=%d lines=%d text=%.80s", l, nl, txt);
                return 1;
            }
        } else if (magic == 0x231) {
            pthread_mutex_lock(&g_sub_lock);
            g_sub[0] = 0;
            if (g_sub_n > 0) g_sub_clear_pending = 1;
            pthread_mutex_unlock(&g_sub_lock);
            LOG_D("subtitle clear request (wait idle)");
            return 1;
        }
    }
    return 0;
}

/* ---- volume OSD ---- */
static int g_osd_vol = -1;
static int g_osd_active = 0;
static uint64_t g_osd_until_ms = 0;
static uint64_t g_vol_last_ts = 0;
static int g_vol_evt = 0; /* 有新音量事件（区别于 OSD 显隐切换），用于活动检测 */
static uint64_t g_key_last_ts = 0; /* T5.6: /tmp/key_activity 上次时间戳 */
static int g_key_evt = 0;          /* T5.6: 有新按键活动（HOME 等），用于熄屏态点亮 */
static volatile int g_native_dialog_active = 0; /* 弹窗期间视为活动，禁止 stub 熄屏 */
static void wifi_dlg_open(void);
static char g_wifi_dlg_ssid[24]; /* 设置中心 WiFi 卡副标题复用 */
static char g_wifi_dlg_ip[20];
static void settings_open(void);
static void wifi_dlg_collect(void);

static uint64_t mono_ms(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint64_t)ts.tv_sec * 1000u + ts.tv_nsec / 1000000u;
}

/* 读取 sair 写入的 /tmp/volume_osd，返回 1 表示需要重绘（新值或显示态切换） */
static int vol_osd_poll(void)
{
    int changed = 0;
    int fd = open("/tmp/volume_osd", O_RDONLY);
    if (fd >= 0) {
        char b[64] = {0};
        int n = read(fd, b, sizeof(b) - 1);
        close(fd);
        int vol = 0;
        unsigned long long ts = 0;
        if (n > 0 && sscanf(b, "%d %llu", &vol, &ts) == 2 &&
            ts != (unsigned long long)g_vol_last_ts) {
            g_vol_last_ts = (uint64_t)ts;
            g_osd_vol = vol;
            g_osd_until_ms = (uint64_t)ts + 2000;
            g_vol_evt = 1;
            changed = 1;
        }
    }
    int act = (g_osd_vol >= 0 && mono_ms() < g_osd_until_ms);
    if (act != g_osd_active) {
        g_osd_active = act;
        changed = 1;
    }
    return changed;
}

/* T5.6: 读取 sair 写入的 /tmp/key_activity（格式 "source 单调时钟ms"），
 * ts 变化即视为用户活动（HOME 键等）。目的：stub 自待机熄屏（brightness=0、
 * owner 全 0）时，sair 的 display_ctrl 认为自己没息屏、notify_input 返回 0
 * 不点亮，HOME 键又只走 process_pending_key 的 Idle default:break——两头都不
 * 点亮。这里让 stub 直接感知按键活动，复用已验证的 active→退出待机→bl_set 链路。
 * 只取时间戳、不解析 source，避免与音量 OSD / T4.3 顶部键 toggle 语义耦合。 */
static void key_activity_poll(void)
{
    int fd = open("/tmp/key_activity", O_RDONLY);
    if (fd >= 0) {
        char b[96] = {0};
        int n = read(fd, b, sizeof(b) - 1);
        close(fd);
        char src[32] = {0};
        unsigned long long ts = 0;
        uint64_t now = mono_ms();
        if (n > 0 && sscanf(b, "%31s %llu", src, &ts) == 2 &&
            ts != (unsigned long long)g_key_last_ts) {
            /* 重启后单调时钟归零：旧文件时间戳可能大于当前值或过期，忽略，
             * 否则开机瞬间会把残留的 /tmp/key_activity 当成按键，误跳过开机动画 */
            g_key_last_ts = (uint64_t)ts;
            if (ts <= now && now - (uint64_t)ts <= 3000) {
                g_key_evt = 1;
                g_tap_dirty = 1; /* HOME 返回/双击/长按即时重绘 */
                /* HOME 退出时清掉可能粘滞的触摸按下态，避免图标高亮残留与下次点击起点错乱 */
                g_tp_down = 0; g_tp_pressed = 0; g_tp_start_valid = 0;
                g_tp_pending_down = 0; g_tp_pending_up = 0; g_tp_moved_since_sync = 0;
                LOG_D("key activity (%s)", src);
                /* T5.33: 移除 HOME 双击进无线设置，避免与长按进设置中心冲突；
                 * 短按 HOME 只负责返回主屏/关闭覆盖层，长按 0.5s 统一进设置中心。 */
            }
        }
    }
}

static void status_volume(char *out, int n)
{
    char buf[2048];
    int fd = open("/tmp/sair_config.json", O_RDONLY);
    if (fd < 0) { snprintf(out, n, "VOL:--"); return; }
    int len = read(fd, buf, sizeof(buf) - 1);
    close(fd);
    if (len <= 0) { snprintf(out, n, "VOL:--"); return; }
    buf[len] = 0;
    char *p = strstr(buf, "\"volume\":");
    if (!p) { snprintf(out, n, "VOL:--"); return; }
    int v = atoi(p + 9);
    if (v < 0 || v > 40) snprintf(out, n, "VOL:--");
    else snprintf(out, n, "VOL:%d", v);
}

/* ---- Background images: bg.bmp / bg_dark.bmp / saver/*.bmp (16/24/32bpp BMP) ----
 * 三槽各自 mmap 常驻、按 mtime 原子热重载；主题切换只换指针，无背景空窗，
 * 文件暂时不可读时保留上一份有效图。
 * 2026-12-22：从 /mnt/card/background 迁到 /var/upgrade/background——
 * 本设备 mmc0 是 SDIO WiFi 模块（无存储卡），/mnt/card 只是 nand0p5 的 bind mount、
 * reboot 即丢失；/var/upgrade 是持久分区，主题/背景/待机配置放这里才可靠。 */
#define BG_PATH BG_DIR "/bg.bmp"
#define BG_DARK_PATH BG_DIR "/bg_dark.bmp"
/* 设置页 / WiFi 页 / 识字页 / 查单词页专属背景（400x240 / 320x192 16bit，双线性插值放大） */
#define BG_SETTINGS_PATH BG_DIR "/bg_settings.bmp"
#define BG_WIFI_PATH BG_DIR "/bg_wifi.bmp"
#define BG_LIT_PATH BG_DIR "/bg_lit.bmp"
#define BG_WORD_PATH BG_DIR "/bg_word.bmp"
/* 屏保照片轮播目录：面板上传 800x480 BMP，launcher 进入屏保时按文件名序轮播 */
#define SAVER_DIR BG_DIR "/saver"
#define SAVER_MAX 64
/* 明亮/暗夜/屏保三槽各自 mmap 常驻：主题切换只换指针，零 I/O、零背景空窗。
 * 每个槽原子重载：先加载并校验新图成功，才释放旧图；失败则保留上一份有效图。 */
struct bg_slot {
    uint8_t *map;
    size_t map_size;
    const uint8_t *px;
    int w, h, bpp, topdown, stride;
    off_t mtime, size;
    char path[160];
};
static struct bg_slot g_slot_light, g_slot_dark, g_slot_saver;
static struct bg_slot g_slot_settings, g_slot_wifi, g_slot_lit, g_slot_word;
static struct bg_slot *g_bg = &g_slot_light;
static char g_saver_names[SAVER_MAX][64];
static int g_saver_count = 0;
static int g_saver_idx = 0;
static int g_saver_sec = 30;
static int g_saver_rand = 0; /* 0=顺序(按文件名) 1=随机 */
static time_t g_saver_last = 0;
static char g_saver_path[160];

static int bg_active(void) { return g_bg && g_bg->map != NULL; }

static uint32_t rd32le(const uint8_t *p)
{
    uint32_t v;
    memcpy(&v, p, 4);
    return v;
}

static int rd16le(const uint8_t *p)
{
    return (int)p[0] | ((int)p[1] << 8);
}

static void bg_slot_unload(struct bg_slot *s)
{
    if (s->map) {
        munmap(s->map, s->map_size);
        s->map = NULL;
    }
    s->map_size = 0;
    s->px = NULL;
    s->path[0] = 0;
    s->w = s->h = s->bpp = s->topdown = s->stride = 0;
    s->mtime = 0;
    s->size = -1;
}

static void bg_mkdir_if_card(void)
{
    /* T5.35: udisk 是持久分区，资源与日志落这里；/var/upgrade 仅留兜底 */
    mkdir(RES_ROOT, 0755);
    mkdir(BG_DIR, 0755);
    mkdir(SAVER_DIR, 0755);
    mkdir(RES_ROOT "/data", 0755);
    mkdir(RES_ROOT "/logs", 0755);
    mkdir(RES_ROOT "/tts_cache", 0755);
    if (access("/mnt/card", F_OK) == 0) mkdir("/mnt/card/fonts", 0755);
    /* 一次性迁移旧配置（不覆盖 udisk 上已有配置） */
    const char *cfgs[] = {"theme.txt", "standby.txt"};
    for (size_t i = 0; i < sizeof(cfgs)/sizeof(cfgs[0]); i++) {
        char src[192], dst[192];
        snprintf(src, sizeof(src), "%s/%s", BG_DIR_OLD, cfgs[i]);
        snprintf(dst, sizeof(dst), "%s/%s", BG_DIR, cfgs[i]);
        if (access(dst, F_OK) == 0 || access(src, R_OK) != 0) continue;
        FILE *fi = fopen(src, "rb"), *fo = fopen(dst, "wb");
        if (fi && fo) {
            char buf[512];
            size_t n;
            while ((n = fread(buf, 1, sizeof(buf), fi)) > 0) fwrite(buf, 1, n, fo);
            LOG_I("config migrated %s -> %s", src, dst);
        }
        if (fi) fclose(fi);
        if (fo) fclose(fo);
    }
}

/* T5.36: 一次性把 /var/upgrade 遗留日志归拢到 udisk/logs，释放代码区空间 */
static void logs_migrate_once(void)
{
    const char *names[] = {
        "manager_wrapper.log", "launcher_stub.log", "launcher_stub.log.old",
        "health_stub.log", "xiaozhi.log", "xwebd.log", "xwplug.log",
        "charge_log.csv", "lowbattery.log", "crash.log", "sair_boot.log",
        NULL
    };
    for (int i = 0; names[i]; i++) {
        char src[192], dst[192];
        snprintf(src, sizeof(src), "/var/upgrade/%s", names[i]);
        snprintf(dst, sizeof(dst), "%s/logs/%s", RES_ROOT, names[i]);
        struct stat st;
        if (stat(src, &st) != 0 || !S_ISREG(st.st_mode) || st.st_size <= 0) continue;
        FILE *fi = fopen(src, "rb");
        FILE *fo = fopen(dst, "ab");
        if (fi && fo) {
            char buf[1024];
            size_t n;
            while ((n = fread(buf, 1, sizeof(buf), fi)) > 0) fwrite(buf, 1, n, fo);
            LOG_I("log migrated %s -> %s (%ldB)", src, dst, (long)st.st_size);
        }
        if (fi) fclose(fi);
        if (fo) fclose(fo);
        if (fi && fo) unlink(src);
    }
}

/* 扫描屏保照片目录（按文件名排序），返回是否有变化 */
static int saver_cmp(const void *a, const void *b)
{
    return strcmp((const char *)a, (const char *)b);
}

static int saver_has_bmp_ext(const char *n)
{
    size_t l = strlen(n);
    if (l < 5) return 0;
    const char *e = n + l - 4;
    return e[0] == '.' && (e[1] | 0x20) == 'b' && (e[2] | 0x20) == 'm' && (e[3] | 0x20) == 'p';
}

/* 下一张下标：顺序循环；随机时在其余 count-1 张中取，避免连续重复 */
static int saver_next_idx(int cur)
{
    if (g_saver_rand && g_saver_count > 1) {
        int r = (int)(rand() % (g_saver_count - 1));
        if (r >= cur) r++;
        return r;
    }
    return (cur + 1) % g_saver_count;
}

/* 进入屏保时的起始下标 */
static int saver_start_idx(void)
{
    if (g_saver_rand && g_saver_count > 1) return (int)(rand() % g_saver_count);
    return 0;
}

static void saver_rescan(void)
{
    static char old[SAVER_MAX][64];
    int oldn = g_saver_count;
    memcpy(old, g_saver_names, sizeof(g_saver_names));
    g_saver_count = 0;
    DIR *d = opendir(SAVER_DIR);
    if (d) {
        struct dirent *de;
        while ((de = readdir(d)) != NULL) {
            if (de->d_name[0] == '.' || !saver_has_bmp_ext(de->d_name)) continue;
            if (g_saver_count >= SAVER_MAX) break;
            snprintf(g_saver_names[g_saver_count], sizeof(g_saver_names[0]), "%s", de->d_name);
            g_saver_count++;
        }
        closedir(d);
    }
    if (g_saver_count > 1) qsort(g_saver_names, (size_t)g_saver_count, sizeof(g_saver_names[0]), saver_cmp);
    int changed = (g_saver_count != oldn);
    if (!changed) {
        for (int i = 0; i < g_saver_count; i++) {
            if (strcmp(g_saver_names[i], old[i]) != 0) { changed = 1; break; }
        }
    }
    if (changed) {
        if (g_saver_idx >= g_saver_count) g_saver_idx = 0;
        LOG_I("saver rescan count=%d", g_saver_count);
    }
}

/* 单槽原子重载：先 mmap+校验到局部变量，全部通过才替换；失败保留上一份有效图 */
static void bg_slot_reload(struct bg_slot *s, const char *path)
{
    struct stat st;
    char fb[192];
    if (stat(path, &st) != 0) {
        const char *pref = RES_ROOT "/background/";
        size_t plen = strlen(pref);
        if (strncmp(path, pref, plen) != 0) return;
        snprintf(fb, sizeof(fb), "%s/%s", BG_DIR_OLD, path + plen);
        path = fb;
        if (stat(path, &st) != 0) return;
    }
    if (!S_ISREG(st.st_mode) || st.st_size < 54) return;
    if (s->map && strcmp(s->path, path) == 0 && st.st_mtime == s->mtime && st.st_size == s->size)
        return;
    int fd = open(path, O_RDONLY);
    if (fd < 0) return;
    void *m = mmap(NULL, (size_t)st.st_size, PROT_READ, MAP_PRIVATE, fd, 0);
    close(fd);
    if (m == MAP_FAILED) { LOG_E("background mmap fail %s errno=%d", path, errno); return; }
    const uint8_t *p = (const uint8_t *)m;
    if (memcmp(p, "BM", 2) != 0) { munmap(m, (size_t)st.st_size); return; }
    uint32_t data_off = rd32le(p + 10);
    uint32_t dib = rd32le(p + 14);
    int32_t w = (int32_t)rd32le(p + 18);
    int32_t h = (int32_t)rd32le(p + 22);
    int bpp = rd16le(p + 28);
    uint32_t comp = rd32le(p + 30);
    int topdown = h < 0;
    if (h < 0) h = -h;
    int bytes = bpp / 8;
    int stride = ((w * bytes + 3) & ~3);
    if (dib < 40 || w <= 0 || h <= 0 || (bpp != 16 && bpp != 24 && bpp != 32) || comp != 0 ||
        data_off < 54 || (uint64_t)data_off + (uint64_t)stride * (uint64_t)h > (uint64_t)st.st_size) {
        LOG_E("background bad bmp %s w=%d h=%d bpp=%d comp=%u size=%lld",
               path, w, h, bpp, comp, (long long)st.st_size);
        munmap(m, (size_t)st.st_size);
        return;
    }
    /* 校验通过，原子替换 */
    if (s->map) munmap(s->map, s->map_size);
    s->map = (uint8_t *)m;
    s->map_size = (size_t)st.st_size;
    s->px = p + data_off;
    s->w = w; s->h = h; s->bpp = bpp; s->topdown = topdown; s->stride = stride;
    s->mtime = st.st_mtime;
    s->size = st.st_size;
    snprintf(s->path, sizeof(s->path), "%s", path);
    LOG_D("background loaded %s w=%d h=%d bpp=%d topdown=%d size=%lld",
           path, w, h, bpp, topdown, (long long)st.st_size);
}

/* 明亮/暗夜/屏保三槽各自常驻；主题切换只换 g_bg 指针，零 I/O、零背景空窗 */
static void bg_reload_if_changed(const char *saver_path)
{
    bg_slot_reload(&g_slot_light, BG_PATH);
    bg_slot_reload(&g_slot_dark, BG_DARK_PATH);
    bg_slot_reload(&g_slot_settings, BG_SETTINGS_PATH);
    bg_slot_reload(&g_slot_wifi, BG_WIFI_PATH);
    bg_slot_reload(&g_slot_lit, BG_LIT_PATH);
    bg_slot_reload(&g_slot_word, BG_WORD_PATH);
    if (saver_path && saver_path[0]) {
        bg_slot_reload(&g_slot_saver, saver_path);
        g_bg = &g_slot_saver;
    } else {
        g_bg = (g_ui_theme == 2) ? &g_slot_dark : &g_slot_light;
    }
}

/* 专属背景双线性缩放查表：避免每像素 64 位除法（ARMv7 无硬件除法，500ms→数十 ms） */
static int g_scale_w = 0, g_scale_h = 0;
static uint16_t g_sx[UI_W], g_sx1[UI_W], g_sy[UI_H], g_sy1[UI_H];
static uint8_t g_fx[UI_W], g_fy[UI_H];

static void bg_scale_tables(int w, int h)
{
    if (g_scale_w == w && g_scale_h == h) return;
    g_scale_w = w; g_scale_h = h;
    for (int x = 0; x < UI_W; x++) {
        long long num = (long long)x * w;
        int sx = (int)(num / UI_W);
        g_sx[x] = (uint16_t)sx;
        g_sx1[x] = (uint16_t)(sx + 1 < w ? sx + 1 : sx);
        g_fx[x] = (uint8_t)((num % UI_W) * 256 / UI_W);
    }
    for (int y = 0; y < UI_H; y++) {
        long long num = (long long)y * h;
        int sy = (int)(num / UI_H);
        g_sy[y] = (uint16_t)sy;
        g_sy1[y] = (uint16_t)(sy + 1 < h ? sy + 1 : sy);
        g_fy[y] = (uint8_t)((num % UI_H) * 256 / UI_H);
    }
}

/* 整屏绘制背景(横屏逻辑 800x480 -> 物理 fb 旋转)：light=bg.bmp，dark=bg_dark.bmp */
static void bg_render(void)
{
    if (!g_fb) return;
    /* 覆盖层绘制不经过 bg_reload_if_changed，这里同步主题槽，避免背景与卡片配色错配 */
    /* 仅当前是主题槽时按主题选择；覆盖层显式指定的专属槽不被覆盖 */
    if (!g_bg || g_bg == &g_slot_light || g_bg == &g_slot_dark)
        g_bg = (g_ui_theme == 2) ? &g_slot_dark : &g_slot_light;
    /* 开机首帧直接进入覆盖层时双槽尚未 mmap，懒加载兜底（已加载则仅查 mtime） */
    if (!g_bg || !g_bg->map || !g_bg->px) {
        bg_reload_if_changed(NULL);
        g_bg = (g_ui_theme == 2) ? &g_slot_dark : &g_slot_light;
    }
    if (!g_bg || !g_bg->map || !g_bg->px) { fb_fill(0x0841); return; }
    int bytes = g_bg->bpp / 8;
    int fast = (g_bg->w == UI_W && g_bg->h == UI_H);
    if (!fast) bg_scale_tables(g_bg->w, g_bg->h);
#define BG_READ(qq) ((g_bg->bpp == 16) ? (uint16_t)((qq)[0] | ((qq)[1] << 8)) : \
                     (uint16_t)((((qq)[2] & 0xF8) << 8) | (((qq)[1] & 0xFC) << 3) | ((qq)[0] >> 3)))
    for (int y = 0; y < UI_H; y++) {
        int sy = fast ? y : g_sy[y];
        int sy1 = fast ? y : g_sy1[y];
        int fy = fast ? 0 : g_fy[y];
        const uint8_t *row0 = g_bg->px + (off_t)(g_bg->topdown ? sy : (g_bg->h - 1 - sy)) * g_bg->stride;
        const uint8_t *row1 = g_bg->px + (off_t)(g_bg->topdown ? sy1 : (g_bg->h - 1 - sy1)) * g_bg->stride;
        int px = FB_PHYS_W - 1 - y;
        for (int x = 0; x < UI_W; x++) {
            int sx = fast ? x : g_sx[x];
            int sx1 = fast ? x : g_sx1[x];
            uint16_t c = BG_READ(row0 + sx * bytes);
            if (!fast) {
                /* 专属背景双线性插值放大到 800x480，缩放表预计算，视觉等价 */
                int fx = g_fx[x];
                uint16_t c1 = BG_READ(row0 + sx1 * bytes);
                uint16_t c2 = BG_READ(row1 + sx * bytes);
                uint16_t c3 = BG_READ(row1 + sx1 * bytes);
                int w00 = (256 - fx) * (256 - fy), w10 = fx * (256 - fy);
                int w01 = (256 - fx) * fy,          w11 = fx * fy;
                int r = (((c >> 11) & 31) * w00 + ((c1 >> 11) & 31) * w10 +
                         ((c2 >> 11) & 31) * w01 + ((c3 >> 11) & 31) * w11) >> 16;
                int g = (((c >> 5) & 63) * w00 + ((c1 >> 5) & 63) * w10 +
                         ((c2 >> 5) & 63) * w01 + ((c3 >> 5) & 63) * w11) >> 16;
                int b = ((c & 31) * w00 + (c1 & 31) * w10 +
                         (c2 & 31) * w01 + (c3 & 31) * w11) >> 16;
                c = (uint16_t)((r << 11) | (g << 5) | b);
            }
            g_fb[x * FB_PHYS_W + px] = c;
        }
    }
#undef BG_READ
}

/* ---- 主题配置 /var/upgrade/background/theme.txt ----
 * 每行一条：全局 `shadow R G B`（默认阴影色）；各区域 `key_color R G B`、`key_scale N`（字号）、
 * `key_shadow 0|1`（是否加阴影）、`key_shadow_color R G B`（该区域阴影色，缺省用全局）。
 * key ∈ clock/date/status/sub/label/wait/foot/osd。
 * 兼容旧键：`fg R G B`（未单独配色的区域用它）、`subsize N`（=sub_scale，px）。
 * 另有分隔线（STATE 上方）：`line_color R G B`、`line_thick N`（1–20）、`line_width N`（40–800）。
 * 缺失项用内置默认；每秒读内容比对，变化即生效。 */
#define THEME_PATH BG_DIR "/theme.txt"
enum { Z_CLOCK, Z_DATE, Z_STATUS, Z_SUB, Z_LABEL, Z_WAIT, Z_FOOT, Z_OSD, Z_COUNT };
struct zone_cfg {
    const char *key;
    uint16_t def_no_bg, def_bg;
    int def_scale;
    uint16_t color;
    int has_color;
    int scale;
    int has_scale;
    int shadow; /* -1=跟随背景图（有背景图时加阴影） */
    uint16_t shcol; /* 该区域阴影色 */
    int has_shcol; /* 0=用全局 shadow */
};
static struct zone_cfg g_zone[Z_COUNT] = {
    {"clock",  0x07FF, 0x07FF, 10},
    {"date",   0x8C71, 0xD69A, 5},
    {"status", 0xBDF7, 0xBDF7, 2},
    {"sub",    0xFFFF, 0xFFFF, 42},
    {"label",  0x4A69, 0xBDF7, 1},
    {"wait",   0x4A69, 0xBDF7, 32},
    {"foot",   0x4208, 0x8C71, 2},
    {"osd",    0xFFFF, 0xFFFF, 4},
};
static int g_theme_fg = -1;
static uint16_t g_line_color = 0x2945; /* 状态文字上方分隔线：颜色/高度/宽度 */
static int g_line_thick = 2;
static int g_line_w = UI_W - 80;
static char g_theme_raw[1024];

/* S5 UI 调色板：dashboard 之外各应用页（设置/WiFi/识字/查词）共用。
 * light=浅卡片深墨字（与明亮插画 dashboard 一致）；dark=深蓝卡片白字。 */
struct ui_palette {
    uint16_t card, edge, ink, muted, accent, topbar, track, shadow;
};
static const struct ui_palette PAL_GRAPHITE = {
    0xFFFF, 0xB5F8, 0x1905, 0x5B2E, 0x03D0, 0xEFFA, 0xCEDC, 0x0000
};
/* 暗夜（深蓝卡片 / 青描边 / 白字 / 青强调） */
static const struct ui_palette PAL_DARK = {
    0x0A2E, 0x2A6B, 0xFFFF, 0x8C71, 0x46FF, 0x08A5, 0x198A, 0x0000
};
static struct ui_palette g_pal = {0xFFFF, 0xB5F8, 0x1905, 0x5B2E, 0x03D0, 0xEFFA, 0xCEDC, 0x0000};

/* 覆盖层按主题取色：light 浅底深字、dark 深底浅字 */
static int ov_dark(void) { return g_ui_theme == 2; }
static uint16_t ov_title(void) { return ov_dark() ? 0xFFFF : g_pal.ink; }
static uint16_t ov_sub(void) { return ov_dark() ? 0xBDF7 : 0x0360; } /* 深色青蓝，浅底可读 */
static uint16_t ov_field(void) { return ov_dark() ? 0x0820 : 0xEFBF; }
static uint16_t ov_field_edge(void) { return ov_dark() ? 0x5AEB : 0x4A9B; }
static uint16_t ov_def(void) { return ov_dark() ? 0xBDF7 : g_pal.ink; } /* 释义深墨色，对比度高于 muted */
static uint16_t ov_white(void) { return ov_dark() ? 0xFFFF : g_pal.ink; }
static uint16_t ov_err(void) { return ov_dark() ? 0xF81F : 0xE008; }

static uint16_t rgb565(int r, int g, int b)
{
    return (uint16_t)(((r & 0xF8) << 8) | ((g & 0xFC) << 3) | (b >> 3));
}

static int parse_rgb(const char *line, const char *key, int *r, int *g, int *b)
{
    size_t k = strlen(key);
    if (strncmp(line, key, k) != 0) return 0;
    return sscanf(line + k, "%d %d %d", r, g, b) == 3 &&
           *r >= 0 && *r <= 255 && *g >= 0 && *g <= 255 && *b >= 0 && *b <= 255;
}

static uint16_t zone_color(int z)
{
    if (g_zone[z].has_color) return g_zone[z].color;
    if (g_theme_fg >= 0) return (uint16_t)g_theme_fg;
    return bg_active() ? g_zone[z].def_bg : g_zone[z].def_no_bg;
}

static int zone_scale(int z)
{
    return g_zone[z].has_scale ? g_zone[z].scale : g_zone[z].def_scale;
}

static int zone_shadow(int z)
{
    if (g_zone[z].shadow >= 0) return g_zone[z].shadow;
    if (z == Z_OSD) return 0; /* 音量弹窗自带深色底板，默认无阴影 */
    return bg_active() ? 1 : 0;
}

static uint16_t zone_shadow_color(int z)
{
    return g_zone[z].has_shcol ? g_zone[z].shcol : g_theme_shadow;
}

/* 绘制某区域前应用其阴影开关与阴影色 */
static void zone_apply(int z)
{
    g_draw_shadow = zone_shadow(z);
    g_shadow_col = zone_shadow_color(z);
}

static void theme_reset(void)
{
    g_theme_fg = -1;
    g_theme_shadow = 0x0000;
    g_shadow_col = 0x0000;
    g_line_color = 0x2945;
    g_line_thick = 2;
    g_line_w = UI_W - 80;
    g_ui_theme = 0; /* 默认 light 明亮插画；下方解析到 theme dark 再切 */
    g_pal = PAL_GRAPHITE;
    for (int i = 0; i < Z_COUNT; i++) {
        g_zone[i].has_color = 0;
        g_zone[i].has_scale = 0;
        g_zone[i].shadow = -1;
        g_zone[i].has_shcol = 0;
    }
}

/* 自动主题时段：19:00–次日 07:00 暗夜，07:00–19:00 明亮（设备本地时间） */
static int theme_auto_dark_now(void)
{
    time_t t = time(NULL);
    struct tm tm;
    localtime_r(&t, &tm);
    return (tm.tm_hour >= 19 || tm.tm_hour < 7) ? 1 : 0;
}

static void settings_tier3_bg_invalidate(void); /* T5.66: 主题/权威态变化时失效第三层底图缓存 */

/* 根据 g_theme_mode 与当前时段派生实际主题；变化时立即触发重绘 */
static void theme_apply_effective(int old_theme)
{
    int want_dark = (g_theme_mode == 2) ? 1 :
                    (g_theme_mode == 1) ? 0 : theme_auto_dark_now();
    if (want_dark) {
        g_ui_theme = 2; g_pal = PAL_DARK; g_line_color = 0x2A6B;
    } else {
        g_ui_theme = 0; g_pal = PAL_GRAPHITE; g_line_color = 0x2945;
    }
    if (g_ui_theme != old_theme) {
        g_sub_dirty = 1;
        settings_tier3_bg_invalidate();
        LOG_I("theme auto switched to %s (mode=%s)",
               want_dark ? "dark" : "light",
               g_theme_mode == 0 ? "auto" : (g_theme_mode == 2 ? "dark" : "light"));
    }
}

static void theme_reload_if_changed(void)
{
    char buf[1024];
    int n = 0;
    int fd = open(THEME_PATH, O_RDONLY);
    if (fd >= 0) {
        n = (int)read(fd, buf, sizeof(buf) - 1);
        close(fd);
        if (n < 0) n = 0;
    }
    buf[n] = 0;
    if (strcmp(buf, g_theme_raw) == 0) {
        if (g_theme_mode == 0) theme_apply_effective(g_ui_theme);
        return;
    }
    memcpy(g_theme_raw, buf, (size_t)n + 1);
    int old_theme = g_ui_theme;

    theme_reset();
    int sh = -1;
    char *line = buf;
    while (line && *line) {
        char *nl = strchr(line, '\n');
        if (nl) *nl = 0;
        if (line[0] && line[0] != '#') {
            int r, g, b, v;
            /* 主题键：auto=按时间自动(默认) / light=明亮插画(兼容旧 graphite) / dark=暗夜插画 */
            if (strncmp(line, "theme ", 6) == 0) {
                const char *v = line + 6;
                while (*v == ' ') v++;
                if (strncmp(v, "auto", 4) == 0) g_theme_mode = 0;
                else if (strstr(v, "dark")) g_theme_mode = 2;
                else g_theme_mode = 1;
            }
            else if (parse_rgb(line, "fg ", &r, &g, &b)) g_theme_fg = rgb565(r, g, b);
            else if (parse_rgb(line, "shadow ", &r, &g, &b)) sh = rgb565(r, g, b);
            else if (parse_rgb(line, "line_color ", &r, &g, &b)) g_line_color = rgb565(r, g, b);
            else if (sscanf(line, "line_thick %d", &v) == 1 && v >= 1 && v <= 20) g_line_thick = v;
            else if (sscanf(line, "line_width %d", &v) == 1 && v >= 40 && v <= UI_W) g_line_w = v;
            else if (sscanf(line, "subsize %d", &v) == 1 && v >= 16 && v <= 64) {
                g_zone[Z_SUB].has_scale = 1;
                g_zone[Z_SUB].scale = v;
            } else {
                for (int i = 0; i < Z_COUNT; i++) {
                    char k[32];
                    int m;
                    snprintf(k, sizeof(k), "%s_color", g_zone[i].key);
                    if (parse_rgb(line, k, &r, &g, &b)) {
                        g_zone[i].has_color = 1;
                        g_zone[i].color = rgb565(r, g, b);
                        break;
                    }
                    snprintf(k, sizeof(k), "%s_scale", g_zone[i].key);
                    m = (int)strlen(k);
                    if (strncmp(line, k, (size_t)m) == 0 && sscanf(line + m, "%d", &v) == 1) {
                        int is_px = (i == Z_SUB || i == Z_WAIT);
                        int lo = is_px ? 16 : 1;
                        /* S1 大字号时钟：clock 允许放大到 96px（5×7 点阵 scale≈13），
                         * 其余 ASCII 区域仍限 8，避免误配撑破布局 */
                        int hi = is_px ? 64 : (i == Z_CLOCK ? 16 : 8);
                        if (v >= lo && v <= hi) {
                            g_zone[i].has_scale = 1;
                            g_zone[i].scale = v;
                        }
                        break;
                    }
                    snprintf(k, sizeof(k), "%s_shadow_color", g_zone[i].key);
                    m = (int)strlen(k);
                    if (parse_rgb(line, k, &r, &g, &b)) {
                        g_zone[i].has_shcol = 1;
                        g_zone[i].shcol = rgb565(r, g, b);
                        break;
                    }
                    snprintf(k, sizeof(k), "%s_shadow", g_zone[i].key);
                    m = (int)strlen(k);
                    if (strncmp(line, k, (size_t)m) == 0 && sscanf(line + m, "%d", &v) == 1) {
                        g_zone[i].shadow = v ? 1 : 0;
                        break;
                    }
                }
            }
        }
        line = nl ? nl + 1 : NULL;
    }
    g_theme_shadow = (uint16_t)(sh >= 0 ? sh : 0x0000);
    g_shadow_col = g_theme_shadow;
    theme_apply_effective(old_theme);
    settings_tier3_bg_invalidate(); /* T5.66: 主题/调色板变化后重建第三层底图缓存 */
    if (g_ui_theme != old_theme) g_sub_dirty = 1; /* 主题变化立即触发重绘，不等下一秒 */
    LOG_D("theme loaded mode=%s effective=%s fg=%d sh=%d sub=%d clock=%d/%d",
           g_theme_mode == 0 ? "auto" : (g_theme_mode == 2 ? "dark" : "light"),
           g_ui_theme == 2 ? "dark" : "light",
           g_theme_fg, sh, zone_scale(Z_SUB), zone_scale(Z_CLOCK), zone_shadow(Z_CLOCK));
}

/* ---- 待机配置 /var/upgrade/background/standby.txt ----
 * mode N: 0=关闭待机 1=仅屏保 2=先屏保再熄屏(默认) 3=仅熄屏
 * standby_min N: 无操作进入待机分钟数（默认 1）
 * screenoff_min N: 屏保后多久熄屏分钟数（默认 5，仅 mode=2 使用）
 * saver_sec N: 屏保照片轮播间隔秒数（默认 30，5-3600）
 * saver_order seq|rand: 轮播顺序（默认 seq=按文件名顺序；rand=随机且不连续重复）
 * 屏保：有 /var/upgrade/background/saver/*.bmp 时全屏轮播照片，否则黑底大时钟+日期；
 * 熄屏：黑屏 + 背光调 0；字幕/状态/音量 OSD 变化即视为操作并唤醒。 */
#define STANDBY_PATH BG_DIR "/standby.txt"
#define BL_BRIGHT_PATH "/sys/class/backlight/owl_backlight/brightness"
static int g_stby_mode = 2;
static int g_stby_min = 1;
static int g_soff_min = 5;
static int g_stby_state = 0; /* 0=亮屏 1=屏保 2=熄屏 */
static int g_screen_off = 0;
static char g_stby_raw[256];
static int g_bl_saved = 200;
static int g_bl_off = 0;

/* ---- sair 背光归属互斥（方案 §12.2 决策）----
 * sair 把会话/息屏状态写到 /var/upgrade/.display_owner：
 *   session=1 会话中 / bl_off=1 sair 已用 bl_power 断电 / manual=1 MCP 主动息屏
 * 任一为 1 视为"sair 占用屏幕"，stub 暂停待机计时、且不覆盖 brightness
 * （sair 独占 bl_power，stub 独占 brightness，靠此文件互斥，避免两套背光打架）。
 * 注意：状态轮询放在 UI 线程（非 get_msg 循环），每 1s 读一次。 */
#define DISPLAY_OWNER_PATH "/var/upgrade/.display_owner"
static volatile int g_owner_session = 0;
static volatile int g_owner_bl_off = 0;
static volatile int g_owner_manual = 0;
static time_t g_owner_mtime = 0;

static int owner_is_active(void)
{
    return g_owner_session || g_owner_bl_off || g_owner_manual;
}

static void owner_poll(void)
{
    struct stat st;
    if (stat(DISPLAY_OWNER_PATH, &st) != 0)
    {
        /* 文件不存在 = sair 未发布/老版本 sair：视为未占用，退回原行为 */
        if (g_owner_session || g_owner_bl_off || g_owner_manual)
        {
            g_owner_session = g_owner_bl_off = g_owner_manual = 0;
            LOG_I("owner state cleared (no file)");
        }
        return;
    }
    /* 内容未变则跳过（vfat 上 mtime 精度有限，用 size+mtime 粗判） */
    if (st.st_mtime == g_owner_mtime && st.st_size > 0)
        return;
    g_owner_mtime = st.st_mtime;

    char buf[128];
    int fd = open(DISPLAY_OWNER_PATH, O_RDONLY);
    if (fd < 0) return;
    int n = read(fd, buf, sizeof(buf) - 1);
    close(fd);
    if (n <= 0) return;
    buf[n] = 0;

    int s = 0, b = 0, m = 0;
    /* 格式: "session=%d bl_off=%d manual=%d\n" */
    if (sscanf(buf, "session=%d bl_off=%d manual=%d", &s, &b, &m) >= 1)
    {
        int changed = (s != g_owner_session) || (b != g_owner_bl_off) || (m != g_owner_manual);
        g_owner_session = s ? 1 : 0;
        g_owner_bl_off = b ? 1 : 0;
        g_owner_manual = m ? 1 : 0;
        if (changed)
            LOG_I("owner state: session=%d bl_off=%d manual=%d", s, b, m);
    }
}

static int bl_get(void)
{
    char b[16] = {0};
    int fd = open(BL_BRIGHT_PATH, O_RDONLY);
    if (fd < 0) return -1;
    int n = read(fd, b, sizeof(b) - 1);
    close(fd);
    return n > 0 ? atoi(b) : -1;
}

static void bl_set(int v)
{
    char b[16];
    int fd = open(BL_BRIGHT_PATH, O_WRONLY);
    if (fd < 0) return;
    int n = snprintf(b, sizeof(b), "%d", v);
    if (n > 0) {
        ssize_t w = write(fd, b, (size_t)n);
        (void)w;
    }
    close(fd);
}

/* ---- 内存水位监控（每分钟采样）----
 * 写 /mnt/udisk/zhiban/logs/health_stub.log（>16KB 截断，只保留最近若干行），最后一行格式：
 *   YYYY-MM-DD HH:MM:SS free=<KB> cached=<KB> sunrec=<KB> sair_rss=<KB> self_rss=<KB> alert=0|1 reasons=<...>
 * 阈值：MemFree<2048KB / sair RSS>15360KB / launcher RSS>4096KB；告警状态变化时另打一条 MEM 日志。 */
#define HEALTH_PATH RES_ROOT "/logs/health_stub.log"
#define HEALTH_MAX_SIZE 16384
#define HEALTH_FREE_WARN 2048
#define HEALTH_SAIR_WARN 15360
#define HEALTH_SELF_WARN 4096
static time_t g_last_health = 0;
static int g_last_alert = -1;

static int meminfo_kb(const char *key)
{
    FILE *f = fopen("/proc/meminfo", "r");
    char line[160];
    int v = -1;
    size_t klen;
    if (!f) return -1;
    klen = strlen(key);
    while (fgets(line, sizeof(line), f)) {
        if (strncmp(line, key, klen) == 0 && line[klen] == ':') {
            sscanf(line + klen + 1, " %d", &v);
            break;
        }
    }
    fclose(f);
    return v;
}

/* 读 /proc/<pid>/status 的 VmRSS（KB） */
static int status_rss_kb(const char *status_path)
{
    FILE *f = fopen(status_path, "r");
    char line[160];
    int rss = -1;
    if (!f) return -1;
    while (fgets(line, sizeof(line), f)) {
        if (strncmp(line, "VmRSS:", 6) == 0) {
            sscanf(line + 6, "%d", &rss);
            break;
        }
    }
    fclose(f);
    return rss;
}

/* 按 /proc/<pid>/comm 名查某进程 RSS（sair 的 comm 为 sair_main） */
static int comm_rss_kb(const char *want)
{
    DIR *d = opendir("/proc");
    struct dirent *e;
    int rss = -1;
    if (!d) return -1;
    while ((e = readdir(d))) {
        const char *p = e->d_name;
        char path[64], buf[64];
        FILE *f;
        size_t l;
        if (*p < '0' || *p > '9') continue;
        snprintf(path, sizeof(path), "/proc/%s/comm", p);
        f = fopen(path, "r");
        if (!f) continue;
        if (!fgets(buf, sizeof(buf), f)) { fclose(f); continue; }
        fclose(f);
        l = strlen(buf);
        while (l > 0 && (buf[l - 1] == '\n' || buf[l - 1] == '\r')) buf[--l] = 0;
        if (strcmp(buf, want) != 0) continue;
        snprintf(path, sizeof(path), "/proc/%s/status", p);
        rss = status_rss_kb(path);
        if (rss >= 0) break;
    }
    closedir(d);
    return rss;
}

static void health_tick(void)
{
    time_t now = time(NULL);
    if (g_last_health && now - g_last_health < 60) return;
    g_last_health = now;
    int free_kb = meminfo_kb("MemFree");
    int cached_kb = meminfo_kb("Cached");
    int sunrec_kb = meminfo_kb("SUnreclaim");
    int sair_kb = comm_rss_kb("sair_main");
    int self_kb = status_rss_kb("/proc/self/status");
    char reasons[96] = "";
    int alert = 0;
    if (free_kb >= 0 && free_kb < HEALTH_FREE_WARN) { strcat(reasons, "low_free"); alert = 1; }
    if (sair_kb > HEALTH_SAIR_WARN) { if (reasons[0]) strcat(reasons, ","); strcat(reasons, "high_sair"); alert = 1; }
    if (self_kb > HEALTH_SELF_WARN) { if (reasons[0]) strcat(reasons, ","); strcat(reasons, "high_self"); alert = 1; }
    if (!reasons[0]) strcpy(reasons, "-");

    char ts[24];
    struct tm tmv;
    localtime_r(&now, &tmv);
    strftime(ts, sizeof(ts), "%Y-%m-%d %H:%M:%S", &tmv);
    char line[256];
    int n = snprintf(line, sizeof(line),
                     "%s free=%d cached=%d sunrec=%d sair_rss=%d self_rss=%d alert=%d reasons=%s\n",
                     ts, free_kb, cached_kb, sunrec_kb, sair_kb, self_kb, alert, reasons);
    if (n <= 0) return;
    struct stat hs;
    int trunc = (stat(HEALTH_PATH, &hs) == 0 && hs.st_size > HEALTH_MAX_SIZE);
    int fd = open(HEALTH_PATH, O_WRONLY | O_CREAT | O_APPEND | (trunc ? O_TRUNC : 0), 0644);
    if (fd >= 0) {
        write(fd, line, (size_t)n);
        close(fd);
    }
    if (alert != g_last_alert) {
        LOG_D("MEM %s free=%d cached=%d sunrec=%d sair_rss=%d self_rss=%d reasons=%s",
               alert ? "ALERT" : "OK", free_kb, cached_kb, sunrec_kb, sair_kb, self_kb, reasons);
        g_last_alert = alert;
    }
}

static void standby_reload_if_changed(void)
{
    char buf[256];
    int n = 0;
    int fd = open(STANDBY_PATH, O_RDONLY);
    if (fd >= 0) {
        n = (int)read(fd, buf, sizeof(buf) - 1);
        close(fd);
        if (n < 0) n = 0;
    }
    buf[n] = 0;
    if (strcmp(buf, g_stby_raw) == 0) return;
    memcpy(g_stby_raw, buf, (size_t)n + 1);
    g_stby_mode = 2;
    g_stby_min = 1;
    g_soff_min = 5;
    g_saver_sec = 30;
    g_saver_rand = 0;
    int v;
    char ord[16];
    char *line = buf;
    while (line && *line) {
        char *nl = strchr(line, '\n');
        if (nl) *nl = 0;
        if (sscanf(line, "mode %d", &v) == 1 && v >= 0 && v <= 3) g_stby_mode = v;
        else if (sscanf(line, "standby_min %d", &v) == 1 && v >= 1 && v <= 120) g_stby_min = v;
        else if (sscanf(line, "screenoff_min %d", &v) == 1 && v >= 1 && v <= 120) g_soff_min = v;
        else if (sscanf(line, "saver_sec %d", &v) == 1 && v >= 5 && v <= 3600) g_saver_sec = v;
        else if (sscanf(line, "saver_order %15s", ord) == 1) g_saver_rand = (strcmp(ord, "rand") == 0);
        line = nl ? nl + 1 : NULL;
    }
    LOG_D("standby loaded mode=%d min=%d off=%d saver_sec=%d saver_order=%s", g_stby_mode, g_stby_min, g_soff_min, g_saver_sec, g_saver_rand ? "rand" : "seq");
}

/* T5.26: 休眠界面复用既有函数的前向声明 */
static void settings_dim_region(int y0, int y1, int a);
static void dash_blend_px(int x, int y, uint16_t c, int a);
static void dash_blit_rgba(const uint8_t *rgba, int w, int h, int ox, int oy);
static void dash_text_center(int center_x, int y, const char *s, uint16_t color, int shadow);

/* T5.50: 屏保大时钟使用 dash_assets.h 原生 60x85 预渲染字形 1:1 直绘，
 * 取代原 48x68 位图 1.25x 双线性放大（放大插值会把白色主体与深蓝阴影混出彩边/毛边）。
 * 保持 T5.28 的紧凑推进：数字 60px、冒号 30px。 */
static void saver_clock_draw(int cx, int y, const char *s)
{
    static const char keys[] = "0123456789:";
    const int DW = DASH_SAVER_DIGIT_CW; /* 60 */
    const int DH = DASH_SAVER_DIGIT_CH; /* 85 */
    int adv[16], total = 0, n = 0;
    for (; s[n] && n < 16; n++) { adv[n] = (s[n] == ':') ? 30 : DW; total += adv[n]; }
    int x = cx - total / 2;
    for (int i = 0; i < n; i++) {
        const char *p = strchr(keys, s[i]);
        int k = p ? (int)(p - keys) : 0;
        const uint8_t *g = g_dash_saver_digit_atlas +
                           (size_t)k * DASH_SAVER_DIGIT_CW * DASH_SAVER_DIGIT_CH * 3;
        /* 冒号字形占满 60px 格子但墨迹居中，左移 (DW-adv)/2 使其精确落在窄推进槽中央 */
        int ox = (adv[i] < DW) ? (x - (DW - adv[i]) / 2) : x;
        dash_blit_rgba(g, DW, DH, ox, y);
        x += adv[i];
    }
}

static int saver_text_width(const char *s, int px)
{
    int sa = (px + 3) / 7, w = 0;
    const unsigned char *p = (const unsigned char *)s;
    while (*p) w += utf8_next(&p) < 0x80 ? 6 * sa : px;
    return w;
}

/* 屏保：插画暗化背景 + 左时钟右插画分栏 + 星点/萤火虫环境动效
 * 有 saver/*.bmp 照片时仍保持全屏照片轮播；空目录时走此增强版，零新增磁盘资源。 */
static void draw_saver(void)
{
    if (!g_fb) return;
    if (g_saver_count > 0 && g_bg == &g_slot_saver && g_bg->map && g_bg->px) {
        bg_render();
        return;
    }
    gb_ensure(16);
    g_bg = (g_ui_theme == 2) ? &g_slot_dark : &g_slot_light;
    g_draw_shadow = 0;
    int phase = (int)((mono_ms() / 250) % 16);       /* 250ms 相位，4s 一个呼吸周期 */
    int breath = (phase < 8) ? phase : (15 - phase); /* 0..7 缓慢呼吸 */
    if (g_bg && g_bg->map && g_bg->px) {
        bg_render();
        /* 整屏暗化强度随呼吸微动（±14/255），不额外画描边，只保留插画原生虚线卡片框 */
        settings_dim_region(0, UI_H, (g_ui_theme == 2 ? 98 : 168) + breath * 2);
    } else {
        memset(g_fb, 0, FB_BYTES);
    }
    uint16_t hint_col = g_ui_theme == 2 ? 0x8DAB : 0x4A69;
    uint16_t wave_col = (g_ui_theme == 2)
        ? rgb565(24 + breath * 3, 80 + breath * 5, 115 + breath * 6)
        : rgb565(55 + breath * 3, 115 + breath * 5, 150 + breath * 6);

    /* 左栏：时钟 + 日期 + 低亮度呼吸声波（不侵入右侧小熊插画） */
    const int LX = 250;
    time_t now = time(NULL);
    struct tm tmv;
    localtime_r(&now, &tmv);
    char hm[16], dt[32];
    snprintf(hm, sizeof(hm), "%02d:%02d", tmv.tm_hour, tmv.tm_min);
    saver_clock_draw(LX, 156, hm);
    snprintf(dt, sizeof(dt), "%02d月%02d日  %s", tmv.tm_mon + 1, tmv.tm_mday,
             (const char *[]){"星期日","星期一","星期二","星期三","星期四","星期五","星期六"}[tmv.tm_wday & 7]);
    dash_text_center(LX, 266, dt, hint_col, 0);

    int amp = 3 + breath; /* 3..10 */
    for (int i = 0; i < 7; i++) {
        int k = (i <= 3) ? i : (6 - i);
        int h = amp * (3 - k) / 3 + 2;
        fb_rect(LX - 48 + i * 14, 330 - h, 8, h * 2, wave_col);
    }

    /* 右栏：星点/萤火虫缓动，衬托小熊插画，不遮挡主体 */
    static const int star_x[8] = { 446, 492, 536, 582, 626, 666, 472, 612 };
    static const int star_y[8] = { 118, 152, 132, 186, 146, 202, 282, 326 };
    for (int k = 0; k < 8; k++) {
        int lp = (phase * 2 + k * 3) % 16;
        int lum = (lp < 8) ? lp : (15 - lp); /* 0..7 */
        if (lum < 2) continue;
        int dx = ((phase + k) % 4) - 1;
        int dy = ((phase * 2 + k) % 5) - 2;
        uint16_t sc = (g_ui_theme == 2)
            ? rgb565(30 + lum * 8, 95 + lum * 13, 135 + lum * 15)
            : rgb565(65 + lum * 8, 130 + lum * 10, 175 + lum * 10);
        int sz = (lum >= 6) ? 3 : 2;
        fb_rect(star_x[k] + dx, star_y[k] + dy, sz, sz, sc);
    }

    const char *hint = "轻触屏幕或说「智伴智伴」唤醒";
    int hw = saver_text_width(hint, 16);
    fb_subtitle((UI_W - hw) / 2, 424, hw + 4, 1, hint_col, 16, hint);
}

/* 双页清黑（熄屏用） */
static void fb_black_all(int fd)
{
    void *m = mmap(NULL, FB_BYTES * 2, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
    if (m == MAP_FAILED) return;
    memset(m, 0, FB_BYTES * 2);
    munmap(m, FB_BYTES * 2);
}

/* ---- T5.7: 语音唤醒声波 HUD ----
 * 移植 zhiban-ui/src/voice_hud.c 的 7 柱声波思路，但复用 stub 已有的
 * status_sair() 状态机（从 xiaozhi.log 的 [STATE] 行读）与字幕渲染，
 * 不接 /tmp/sair_status.json、不重复画覆盖层按钮，避免与 T3.3 字幕冲突。
 * 声波画在 STATE 标签左右两侧（y=184 行），处于分隔线 y=164 与字幕 y=216
 * 之间，完全不遮挡字幕；会话结束以 2s 渐隐收尾。 */
static char g_hud_state[36] = "";
static zb_hud_state_t g_hud;

/* 每 tick(30ms) 调用：状态切换/收尾/相位推进，返回 1 表示需要重绘 */
static int hud_tick(uint64_t now_ms)
{
    int prev_active = g_hud.active;
    uint64_t prev_hold = g_hud.hold_until_ms;
    int redraw = zb_hud_tick(&g_hud, g_hud_state, now_ms);
    if (!prev_active && g_hud.active)
        LOG_I("voice hud start state=%s", g_hud_state);
    else if (prev_active && g_hud.active && !prev_hold && g_hud.hold_until_ms)
        LOG_I("voice hud hold %dms state=%s", ZB_HUD_HOLD_MS, g_hud_state);
    else if (prev_active && !g_hud.active)
        LOG_I("voice hud stop");
    return redraw;
}

/* ---- T5.8: 开机/关机动画 + 唤醒语音提示 ----
 * 借鉴三个开源参考项目：
 *  - xiaohua-os：约 3.5s 可跳过开机动画 + 复用原厂问候与告别 WAV 素材；
 *  - zhiban-ui：自绘 framebuffer 横幅/声波 + audio_track PCM 播放链路；
 *  - xiaozhi-1x：提示音人声防 ASR 自激（sound_fx.c 写 /tmp/fx_guard）。
 * 事件由 sair 经 /tmp/fx_event 传入（与 T5.6 /tmp/key_activity 同构）。 */
#define FX_EVENT_PATH "/tmp/fx_event"
#define FX_BOOT_WAV_PATTERN "/usr/local/resource/say_hi_wav/tts_hi_%d.wav"
#define FX_WAKE_WAV "/usr/local/resource/say_hi_wav/tts_hi_0.wav" /* 0.84s 最短，避免叠云端 TTS */
#define FX_QUIT_WAV "/usr/local/resource/say_hi_wav/quit.wav"    /* 3.28s */
#define FX_BOOT_MS 3500
#define FX_SHUTDOWN_MS 3600
#define FX_MCP_SHUTDOWN_MS 5000 /* MCP: 等云端 TTS 告别语播完再断电 */
#define FX_POWEROFF_EXTRA_MS 200

static uint64_t g_fx_last_ts = 0;
static uint64_t g_boot_until_ms = 0;
static uint64_t g_shutdown_until_ms = 0;
static uint64_t g_poweroff_at_ms = 0; /* 非0=已排定断电，期间常驻关机画面不回 dashboard */

/* ---- 设备端 WiFi 设置弹窗（纯 framebuffer 自绘 overlay） ----
 * 参考 zhiban-ui 的纯 framebuffer 设置页与 xiaohua-ui 的轮询式提示弹窗：
 * 不接闭源 SWF、不复用 /usr/lib/setting.so。实测原生路径在 stub 替换 launcher 后
 * 无法成立：get_msg 空闲阻塞约 30s；setting.so 的 main 里 applib_init 返回 0
 * (errno=17) 直接早退，applib_quit 还会引发 manager 重启设备（1.2.3~1.2.5 三轮实测）。
 * 故直接在现有 draw_ui 双缓冲链上叠一张卡片，数据用与面板同源的 wpa_cli；
 * 密码仍在控制面板输入（T5.3 已闭环），这里负责「屏幕上看得见的弹窗」。
 * 触发源：/tmp/fx_event 的 "wifi_setup <ts>"（面板「设备端弹窗」按钮）。 */
/* ---- 设置中心（1.3.0 S2）：长按 HOME 弹出，WiFi 作为「网络」区入口 ----
 * 借鉴 zhiban-ui redesign：顶栏 + 分区标签 + 双列圆角卡片 + 发丝边 + 单强调色。
 * 与 WiFi 弹窗共用 g_native_dialog_active（表示"有覆盖层"），但独立标志；不自动超时退出。 */
#define SETTINGS_MS 30000
static volatile int g_settings_active = 0;
static uint64_t g_settings_until_ms = 0;
/* T5.63 层级重构：单一分类状态机，替代 g_settings_page + g_native_dialog_active + g_about_active 交叉判断
 * SET_CAT_HOME 为一级分类目录；其余为二级弹窗。g_settings_active 仅表示"当前由设置中心体系绘制"。 */
enum {
    SET_CAT_NONE = 0,
    SET_CAT_HOME,
    SET_CAT_NETWORK,
    SET_CAT_DISPLAY,
    SET_CAT_LIGHT_VOICE,
    SET_CAT_POWER,
    SET_CAT_TIME,
    SET_CAT_ABOUT,
    SET_CAT_TSD,            /* T5.64 第三层：定时关机设置（相对时长 / 指定时间点） */
    SET_CAT_TSP,            /* T5.65 第三层：定时开机设置（指定时间点） */
};
static int g_settings_cat = SET_CAT_NONE;
static int g_shome_x0[6], g_shome_y0[6], g_shome_x1[6], g_shome_y1[6]; /* 一级 6 分类热区 */
static int g_modal_x0 = 0, g_modal_y0 = 0, g_modal_x1 = 0, g_modal_y1 = 0; /* 二级浮层范围 */
/* T5.64 指定时间点定时关机：权威态 + 第三层编辑态 + 热区 */
static int g_tsd_mode = 0;      /* 0=关闭 1=相对时长 2=指定时间点 */
static int g_tsd_at = 0;        /* HHMM，如 2215 */
static int g_tsd_repeat = 0;    /* 0=一次性 1=每日重复 */
static int g_tsd_edit_h = 22, g_tsd_edit_m = 15, g_tsd_edit_repeat = 0;
static time_t g_tsd_last_seen_time = 0;
enum {
    TSD_R_OFF = 0, TSD_R_DUR, TSD_R_AT,
    TSD_R_M15, TSD_R_M30, TSD_R_M45, TSD_R_M60,
    TSD_R_HM, TSD_R_HP, TSD_R_MM, TSD_R_MP,
    TSD_R_ONCE, TSD_R_DAILY, TSD_R_SAVE, TSD_R_COUNT
};
static int g_tsd_rx[TSD_R_COUNT][4];
/* T5.65 方案 B：定时开机权威态 + 第三层编辑态 + 热区 */
static int g_tpo_enabled = 0;
static int g_tpo_at = 0;        /* HHMM，如 2215 */
static int g_tpo_repeat = 0;
static long g_tpo_deadline = 0;
static int g_tsp_edit_open = 0;
static int g_tsp_edit_h = 7, g_tsp_edit_m = 0, g_tsp_edit_repeat = 0;
static time_t g_tpo_last_seen_time = 0;
enum {
    TSP_R_OFF = 0, TSP_R_AT,
    TSP_R_HM, TSP_R_HP, TSP_R_MM, TSP_R_MP,
    TSP_R_ONCE, TSP_R_DAILY, TSP_R_SAVE, TSP_R_COUNT
};
static int g_tsp_rx[TSP_R_COUNT][4];
static int g_set_tpo_x0 = 0, g_set_tpo_y0 = 0, g_set_tpo_x1 = 0, g_set_tpo_y1 = 0;
/* 子页返回防抖：从 WiFi/时间/关于页返回设置中心后, 同轮 key_evt 不得再关掉设置中心 */
static uint64_t g_settings_back_ms = 0;
/* WiFi 覆盖层来源：1=由设置中心进入(返回回设置页), 0=面板独立弹窗(关闭回主屏) */
static int g_wifi_from_settings = 0;
/* WiFi 覆盖层独立激活标志：与设置中心/时间页等共用 g_native_dialog_active,
 * 但只有本标志为真时 wifi_dlg_tick/close 才生效, 防止状态机串扰 */
static int g_wifi_overlay_active = 0;
static int g_wifi_back_x0=0, g_wifi_back_y0=0, g_wifi_back_x1=0, g_wifi_back_y1=0;
static int g_overlay_back_x0=0, g_overlay_back_y0=0, g_overlay_back_x1=0, g_overlay_back_y1=0;
/* 设置卡片点击热区（逻辑坐标，draw 时更新） */
static int g_set_wifi_x0=0, g_set_wifi_y0=0, g_set_wifi_x1=0, g_set_wifi_y1=0;
static int g_set_back_x0=0, g_set_back_y0=0, g_set_back_x1=0, g_set_back_y1=0;
/* S5 主题卡热区（点击切换石墨/纸白） */
static int g_set_theme_x0=0, g_set_theme_y0=0, g_set_theme_x1=0, g_set_theme_y1=0;
/* T5.43 语音唤醒开关卡热区 */
static int g_set_wakeup_x0=0, g_set_wakeup_y0=0, g_set_wakeup_x1=0, g_set_wakeup_y1=0;
/* T5.45 顶部呼吸灯开关卡热区与权威状态 */
static int g_set_led_x0=0, g_set_led_y0=0, g_set_led_x1=0, g_set_led_y1=0;
static int g_set_led = -1; /* -1=未知(绘制按开)，0=关，1=开 */
static uint64_t g_led_last_poll_ms = 0;
/* T5.48 夜间定时熄灯开关卡 + 关于本机卡热区 */
static int g_set_led_night_x0=0, g_set_led_night_y0=0, g_set_led_night_x1=0, g_set_led_night_y1=0;
static int g_set_led_night = -1; /* -1=未知(绘制按关)，0=关，1=开 */
/* T5.60 电源与定时子页：顶栏入口 + 低电保护开关卡 */
static int g_set_lowbat_x0=0, g_set_lowbat_y0=0, g_set_lowbat_x1=0, g_set_lowbat_y1=0;
static int g_set_timed_x0=0, g_set_timed_y0=0, g_set_timed_x1=0, g_set_timed_y1=0;
static int g_low_bat_guard = 1; /* xwebd 权威态，默认开；与 xwplug_battery 共用 */
static int g_timed_min = 0;     /* T5.61 定时关机：0/15/30/45/60 */
static long g_timed_deadline = 0; /* epoch 秒，0=未排定 */
static volatile int g_about_active = 0; /* 关于本机版本弹窗 */
static int g_about_btn_x0=0, g_about_btn_y0=0, g_about_btn_x1=0, g_about_btn_y1=0;
/* S3 音量/亮度 +- 热区 */
static int g_set_vol_minus_x0=0,g_set_vol_minus_y0=0,g_set_vol_minus_x1=0,g_set_vol_minus_y1=0;
static int g_set_vol_plus_x0=0, g_set_vol_plus_y0=0, g_set_vol_plus_x1=0, g_set_vol_plus_y1=0;
static int g_set_bl_minus_x0=0, g_set_bl_minus_y0=0, g_set_bl_minus_x1=0, g_set_bl_minus_y1=0;
static int g_set_bl_plus_x0=0,  g_set_bl_plus_y0=0,  g_set_bl_plus_x1=0,  g_set_bl_plus_y1=0;
static int g_set_vol = -1;  /* 当前系统音量 0..40，从 sair_config.json 读 */
static int g_set_bl = -1;   /* 当前亮度，从 bl_get() 读 */

/* T5.34 日期与时间子页热区 */
static int g_tp_plus_x0[5], g_tp_plus_y0[5], g_tp_plus_x1[5], g_tp_plus_y1[5];
static int g_tp_minus_x0[5], g_tp_minus_y0[5], g_tp_minus_x1[5], g_tp_minus_y1[5];
static int g_tp_sync_x0=0, g_tp_sync_y0=0, g_tp_sync_x1=0, g_tp_sync_y1=0;
static int g_tp_save_x0=0, g_tp_save_y0=0, g_tp_save_x1=0, g_tp_save_y1=0;
static int g_tp_back_x0=0, g_tp_back_y0=0, g_tp_back_x1=0, g_tp_back_y1=0;
static uint64_t g_vol_cmd_ms = 0;      /* 最近一次音量命令时刻：落地保护窗口用 */
static uint64_t g_vol_last_poll_ms = 0; /* 上次回读权威源时刻 */

/* ---- WiFi 子页：软键盘 + 连接控制层（P2/P3，2026-12-22）----
 * 设备端自包含：扫描选网 → 键盘输密码 → 后台线程连接 → 结果/回滚。
 * 键盘参考 zhiban-ui/src/app_translate.c 的纯 framebuffer 方案，扩数字/符号页。
 * 控制层搬 panel/wifi_setup.py 的 wpa_cli 命令序列（含双层转义与失败回滚）。 */
#define WIFI_KB_BUF 64                 /* WPA2 PSK 上限 63 字符 */
#define WIFI_AP_MAX 8                  /* 列表页最多显示 8 个 AP */
#define WIFI_CTL_STATE "/var/upgrade/.wifi_ctl_state"
#define WIFI_SCAN_FILE "/var/upgrade/.wifi_scan"   /* 每行 netid|ssid|rssi|flags|band */
#define WIFI_CFG_BAK   "/var/upgrade/.wifi_cfg_bak"

/* 子页枚举：0=信息 1=AP列表 2=密码键盘 3=连接中 4=结果 5=已保存网络 6=手动SSID */
static int g_wifi_page = 0;
static char g_wifi_kb_buf[WIFI_KB_BUF] = "";
static int g_wifi_kb_page = 0;         /* 0=字母小写 1=字母大写 2=数字 3=符号 */
static int g_wifi_kb_masked = 1;       /* 1=密码显示 * */
static char g_wifi_target_ssid[64] = "";
static char g_wifi_target_flags[64] = ""; /* 含 WPA/OPEN 标记 */
static int g_wifi_target_band = 0;     /* 1=2.4G 可连 */
/* P5：连接模式 0=新建/复用设密码 1=切换已保存(不重设密码) 2=隐藏网络(scan_ssid 1) */
static int g_wifi_conn_mode = 0;
static char g_wifi_conn_netid[16] = "";      /* 切换模式的目标 net id */
static int g_wifi_hidden_net = 0;            /* 1=隐藏网络，连接线程加 scan_ssid 1 */
static int g_wifi_pwd_from_manual = 0;       /* 1=密码页从手动SSID页进入，返回回页面6 */
/* P5：已保存网络列表 */
typedef struct { char id[8]; char ssid[40]; int current; } wifi_saved_t;
static wifi_saved_t g_wifi_saved[WIFI_AP_MAX];
static int g_wifi_saved_n = 0;
static int g_wifi_saved_sel = 0;
static int g_wifi_del_confirm = -1;    /* >=0 等待二次确认的已保存项索引 */
static int g_wifi_saved_btn_x0=0, g_wifi_saved_btn_y0=0, g_wifi_saved_btn_x1=0, g_wifi_saved_btn_y1=0; /* 信息页「已保存网络」按钮 */

/* AP 列表项（扫描结果），键盘页上方也显示目标 SSID */
typedef struct { char ssid[40]; int rssi; int band; int secured; } wifi_ap_t;
static wifi_ap_t g_wifi_ap_list[WIFI_AP_MAX];
static int g_wifi_ap_n = 0;
static int g_wifi_sel = 0;             /* 当前选中项 */
static int g_wifi_connected_id = -1;   /* 连接前原网络 id，回滚用 */

/* 控制层状态（工作线程写，ui_thread 读） */
static volatile int g_wifi_ctl_busy = 0;
static char g_wifi_ctl_result[8] = ""; /* OK / FAIL */
static char g_wifi_ctl_msg[96] = "";   /* 结果说明 */
static uint64_t g_wifi_ctl_done_ms = 0;

/* 键盘/列表/按钮热区（逻辑坐标，draw 时更新）；用数组存键位 */
static int g_kb_key_x0[64], g_kb_key_y0[64], g_kb_key_x1[64], g_kb_key_y1[64];
static char g_kb_key_ch[64];   /* 可打印字符；功能键用编号 0x80+ */
static int g_kb_key_n = 0;
#define KB_FN_DEL   0x80
#define KB_FN_CLR   0x81
#define KB_FN_SPACE 0x82
#define KB_FN_SHIFT 0x83
#define KB_FN_NUM   0x84
#define KB_FN_SYMBOL 0x85
#define KB_FN_OK    0x86
#define KB_FN_BACK  0x87
#define KB_FN_EYE   0x88

/* ---- T5.34 日期与时间：HTTP Date 对时 + 写回 RTC ----
 * 参照 zhiban-ui/src/main.c time_sync_worker（同硬件真机验证）：
 *   1) 内核 RTC 以「北京时间」语义存储，全局 TZ=UTC0，避免 libc 再做 +8h 双重偏移；
 *   2) 向 www.baidu.com / cn.bing.com 发 HTTP HEAD，取 Date 头解析 UTC epoch；
 *   3) clock_settime(CLOCK_REALTIME, t_utc + 28800) 后 hwclock -w 写回 RTC，
 *      否则拆机/断电后 RTC 复位，重启又回到 2018-01-01。
 * 手动设置与 MCP 接口写入同一套语义，保证设备各处时间显示一致。 */
#define TIME_BJ_OFFSET 28800
#define TIME_UNSET_EPOCH 1577836800LL  /* 2020-01-01 UTC：低于此视为 RTC 未对时 */
static volatile int g_time_sync_busy = 0;
static int g_time_sync_delay = 0;
static char g_time_sync_result[64] = "";
static uint64_t g_time_sync_done_ms = 0;
static int g_time_edit_active = 0;
static struct tm g_time_edit_tm;
static char g_time_edit_msg[64] = "";

static int time_parse_http_date(const char *hdr, time_t *out_utc)
{
    const char *p = strstr(hdr, "Date:");
    if (!p) p = strstr(hdr, "date:");
    if (!p) return -1;
    int day = 0, year = 0, hh = 0, mm = 0, ss = 0;
    char mstr[8] = {0};
    if (sscanf(p, "%*[^,], %d %7s %d %d:%d:%d", &day, mstr, &year, &hh, &mm, &ss) != 6)
        return -1;
    static const char *mons[12] = {
        "Jan", "Feb", "Mar", "Apr", "May", "Jun",
        "Jul", "Aug", "Sep", "Oct", "Nov", "Dec"
    };
    int mon = 0;
    for (int i = 0; i < 12; i++) {
        if (strcasecmp(mstr, mons[i]) == 0) { mon = i + 1; break; }
    }
    if (mon < 1 || mon > 12 || day < 1 || day > 31 || year < 2020) return -1;
    int y = year - (mon <= 2);
    int era = (y >= 0 ? y : y - 399) / 400;
    int yoe = y - era * 400;
    int doy = (153 * (mon + (mon > 2 ? -3 : 9)) + 2) / 5 + day - 1;
    int doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
    long long days = (long long)era * 146097LL + (long long)doe - 719468LL;
    *out_utc = (time_t)(days * 86400LL + hh * 3600LL + mm * 60LL + ss);
    return 0;
}

static int time_probe_http_date(const char *host, time_t *out_utc)
{
    struct hostent *he = gethostbyname(host);
    if (!he || !he->h_addr_list || !he->h_addr_list[0]) return -1;
    int sock = socket(AF_INET, SOCK_STREAM, 0);
    if (sock < 0) return -1;
    struct sockaddr_in sa;
    memset(&sa, 0, sizeof(sa));
    sa.sin_family = AF_INET;
    sa.sin_port = htons(80);
    memcpy(&sa.sin_addr, he->h_addr_list[0], sizeof(sa.sin_addr));
    struct timeval tv = {2, 0};
    setsockopt(sock, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
    setsockopt(sock, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof(tv));
    if (connect(sock, (struct sockaddr *)&sa, sizeof(sa)) != 0) { close(sock); return -1; }
    char req[160];
    int rl = snprintf(req, sizeof(req),
                      "HEAD / HTTP/1.0\r\nHost: %s\r\nConnection: close\r\n\r\n", host);
    if (send(sock, req, (size_t)rl, 0) < 0) { close(sock); return -1; }
    char hdr[1024];
    int n = 0;
    while (n < (int)sizeof(hdr) - 1) {
        ssize_t r = recv(sock, hdr + n, (size_t)(sizeof(hdr) - 1 - n), 0);
        if (r <= 0) break;
        n += (int)r;
        hdr[n] = '\0';
        if (strstr(hdr, "\r\n\r\n")) break;
    }
    close(sock);
    return (n > 0) ? time_parse_http_date(hdr, out_utc) : -1;
}

/* 写入内核时间（北京时间语义 epoch）并同步到硬件 RTC */
static int time_apply_beijing(time_t t_bj)
{
    struct timespec ts;
    ts.tv_sec = t_bj;
    ts.tv_nsec = 0;
    if (clock_settime(CLOCK_REALTIME, &ts) != 0) {
        LOG_E("time clock_settime failed errno=%d", errno);
        return -1;
    }
    /* ATC2603C RTC 存在 ~1-2s 写入延迟，1s 后补写一次确保断电后落地 */
    int r = system("hwclock -w >/dev/null 2>&1; sleep 1; hwclock -w >/dev/null 2>&1");
    LOG_I("time applied epoch=%lld hwclock_rc=%d", (long long)t_bj, r);
    return 0;
}

/* 手动设置：输入北京时间各字段，按 TZ=UTC0 语义换算为内核 epoch */
static int time_manual_apply(int y, int mon, int d, int h, int mi)
{
    if (y < 2020 || y > 2099 || mon < 1 || mon > 12 || d < 1 || d > 31 ||
        h < 0 || h > 23 || mi < 0 || mi > 59) return -1;
    struct tm tmv;
    memset(&tmv, 0, sizeof(tmv));
    tmv.tm_year = y - 1900; tmv.tm_mon = mon - 1; tmv.tm_mday = d;
    tmv.tm_hour = h; tmv.tm_min = mi; tmv.tm_sec = 0;
    tmv.tm_isdst = 0;
    time_t t_bj = mktime(&tmv);
    if (t_bj < 0) return -1;
    return time_apply_beijing(t_bj);
}

static void *time_sync_worker(void *arg)
{
    (void)arg;
    if (g_time_sync_delay > 0) { sleep(g_time_sync_delay); g_time_sync_delay = 0; }
    time_t t_utc = 0;
    if (time_probe_http_date("www.baidu.com", &t_utc) != 0 &&
        time_probe_http_date("cn.bing.com", &t_utc) != 0) {
        snprintf(g_time_sync_result, sizeof(g_time_sync_result), "同步失败 网络不可用");
        LOG_W("time sync fail: no http date");
        g_time_sync_busy = 0;
        g_time_sync_done_ms = mono_ms();
        return NULL;
    }
    time_t t_bj = t_utc + TIME_BJ_OFFSET;
    if (time_apply_beijing(t_bj) != 0) {
        snprintf(g_time_sync_result, sizeof(g_time_sync_result), "同步失败 设置出错");
    } else {
        struct tm bj;
        gmtime_r(&t_bj, &bj);
        snprintf(g_time_sync_result, sizeof(g_time_sync_result),
                 "同步成功 %02d-%02d %02d:%02d",
                 bj.tm_mon + 1, bj.tm_mday, bj.tm_hour, bj.tm_min);
        LOG_I("time sync ok utc=%lld bj=%lld", (long long)t_utc, (long long)t_bj);
    }
    g_time_sync_busy = 0;
    g_time_sync_done_ms = mono_ms();
    snprintf(g_time_edit_msg, sizeof(g_time_edit_msg), "%s", g_time_sync_result);
    if (g_time_edit_active) {
        time_t now = time(NULL);
        localtime_r(&now, &g_time_edit_tm);
    }
    g_tap_dirty = 1;
    return NULL;
}

static void time_sync_start_ex(int delay_sec)
{
    if (g_time_sync_busy) return;
    g_time_sync_delay = delay_sec > 0 ? delay_sec : 0;
    g_time_sync_busy = 1;
    snprintf(g_time_sync_result, sizeof(g_time_sync_result), "正在同步...");
    pthread_t th;
    pthread_attr_t attr;
    pthread_attr_init(&attr);
    pthread_attr_setdetachstate(&attr, PTHREAD_CREATE_DETACHED);
    if (pthread_create(&th, &attr, time_sync_worker, NULL) != 0) {
        g_time_sync_busy = 0;
        snprintf(g_time_sync_result, sizeof(g_time_sync_result), "同步失败 请重试");
    }
    pthread_attr_destroy(&attr);
}

static void time_sync_start(void)
{
    time_sync_start_ex(0);
}

/* 读 sair_config.json 的 "volume":N（stub 已有 status_volume，这里单独取整数值） */
static int settings_read_volume(void)
{
    char buf[2048] = {0};
    int fd = open("/tmp/sair_config.json", O_RDONLY);
    if (fd < 0) return -1;
    int n = (int)read(fd, buf, sizeof(buf) - 1);
    close(fd);
    if (n <= 0) return -1;
    char *p = strstr(buf, "\"volume\"");
    if (!p) return -1;
    p = strchr(p, ':');
    if (!p) return -1;
    int v = atoi(p + 1);
    return (v >= 0 && v <= 40) ? v : -1;
}

/* 写 sair 命令：音量 0..40，经 /tmp/sair_cmd.json 由 sair api_server 执行并持久化。
 * ⚠️ 2026-12-22 事故：sair 的所有配置处理都在 if(cmd=="set_config") 分支内，
 * 只写 {"volume":N} 会被打印「收到命令」后直接丢弃（音量不生效、dashboard 不刷新）。
 * 必须带 "cmd":"set_config"，sair 才会调 sound_set_sys_volume 并回写 sair_config.json。 */
static void settings_set_volume(int v)
{
    if (v < 0) v = 0;
    if (v > 40) v = 40;
    int fd = open("/tmp/sair_cmd.json", O_WRONLY | O_CREAT | O_TRUNC, 0644);
    if (fd < 0) { LOG_E("settings volume cmd open failed errno=%d", errno); return; }
    char cmd[128];
    int n = snprintf(cmd, sizeof(cmd), "{\"cmd\":\"set_config\",\"volume\":%d}\n", v);
    if (n > 0) (void)write(fd, cmd, (size_t)n);
    close(fd);
    /* 乐观更新显示 + 记录命令时刻；settings_tick 在保护窗口后回读权威源校准。
     * 这样连续点击能立即累加，又不会与 sair_config.json（dashboard 数据源）长期脱节。 */
    g_set_vol = v;
    g_vol_cmd_ms = mono_ms();
    LOG_I("settings volume cmd -> %d (await sair apply)", v);
}

static void settings_set_brightness(int v)
{
    if (v < 20) v = 20;   /* 留最低可视亮度，别把屏灭了 */
    if (v > 400) v = 400;
    bl_set(v);
    /* 回读 sysfs 校准：写入可能被驱动限幅，以实际值为准 */
    int actual = bl_get();
    g_set_bl = (actual >= 0) ? actual : v;
    LOG_I("settings brightness -> %d (actual=%d)", v, g_set_bl);
}

/* 设置页抗锯齿资源前置声明（定义在文件末尾 dash 资源段） */
static void dash_blit_rgba(const uint8_t *rgba, int w, int h, int ox, int oy);
static void dash_blit_tint(const uint8_t *alpha, int w, int h, int ox, int oy, uint16_t color);
static void dash_title_text(int x, int y, const char *s, uint16_t color);
static void dash_text(int x, int y, const char *s, uint16_t color, int shadow);
static int dash_text_width(const char *s);
static void dash_text_center(int center_x, int y, const char *s, uint16_t color, int shadow);
static void dash_tiny_text(int x, int y, const char *s, uint16_t color);
static int dash_tiny_width(const char *s);
static void dash_tiny_center(int cx, int y, const char *s, uint16_t color);
static void dash_big_center(int cx, int y, const char *s, uint16_t color, int shadow);
static int dash_big_width(const char *s);

/* 对指定逻辑行区间叠半透明暗化层（保留插画氛围，保证卡片文字对比度）
 * T5.66: RGB565 三通道预计算查表，消除每像素 3 次整数除法（全屏 384k 像素
 * 从 ~200ms 降到 ~15ms），数值结果与原公式完全一致。 */
static void settings_dim_region(int y0, int y1, int a)
{
    if (!g_fb || a <= 0) return;
    static int s_dim_last_a = -1;
    static uint16_t s_dim_r[32], s_dim_g[64], s_dim_b[32];
    if (a != s_dim_last_a) {
        s_dim_last_a = a;
        for (int i = 0; i < 32; i++) {
            s_dim_r[i] = (uint16_t)((i * (255 - a) / 255) << 11);
            s_dim_b[i] = (uint16_t)(i * (255 - a) / 255);
        }
        for (int i = 0; i < 64; i++)
            s_dim_g[i] = (uint16_t)((i * (255 - a) / 255) << 5);
    }
    for (int y = y0; y < y1 && y < UI_H; y++) {
        if (y < 0) continue;
        int px = FB_PHYS_W - 1 - y;
        for (int x = 0; x < UI_W; x++) {
            int idx = x * FB_PHYS_W + px;
            uint16_t c = g_fb[idx];
            g_fb[idx] = (uint16_t)(s_dim_r[(c >> 11) & 31] |
                                   s_dim_g[(c >> 5) & 63] |
                                   s_dim_b[c & 31]);
        }
    }
}

/* T5.66 第三层定时设置底图缓存：二级电源弹窗 + 二次暗化在编辑时是不变的，
 * 缓存整帧后每次步进只需 memcpy + 画第三层卡片，避免重绘一级目录/图标/文字。 */
static uint16_t *g_tier3_bg = NULL;
static int g_tier3_bg_valid = 0;
static int g_tier3_bg_fast = 0; /* 仅从电源弹窗切入第三层时允许复用可见页 */
static void settings_tier3_bg_invalidate(void)
{
    g_tier3_bg_valid = 0;
    g_tier3_bg_fast = 0;
}

static int btn_pressed(int x, int y, int w, int h);

/* 圆角卡片（外描边 1px + 内填充；手指按下时整卡高亮） */
static void settings_card(int x, int y, int w, int h, uint16_t fill, uint16_t edge)
{
    uint16_t f = btn_pressed(x, y, w, h) ? (ov_dark() ? 0x1A2C : 0xCF5E) : fill;
    fb_round_rect(x, y, w, h, 16, edge);
    fb_round_rect(x + 1, y + 1, w - 2, h - 2, 15, f);
}

/* 覆盖层背景类型：各页面独立专属背景，缺失时回退 dashboard 插画+暗化 */
#define OVERLAY_BG_ART      0
#define OVERLAY_BG_SETTINGS 1
#define OVERLAY_BG_WIFI     2
#define OVERLAY_BG_LIT      3
#define OVERLAY_BG_WORD     4

static void overlay_bg_init(int kind)
{
    struct bg_slot *saved = g_bg;
    struct bg_slot *target = NULL;
    if (kind == OVERLAY_BG_SETTINGS) target = &g_slot_settings;
    else if (kind == OVERLAY_BG_WIFI) target = &g_slot_wifi;
    else if (kind == OVERLAY_BG_LIT) target = &g_slot_lit;
    else if (kind == OVERLAY_BG_WORD) target = &g_slot_word;
    if (target && target->map) g_bg = target;
    else kind = OVERLAY_BG_ART;
    bg_render();
    g_bg = saved; /* 恢复主题槽，避免影响 dashboard 帧 */
    if (kind == OVERLAY_BG_ART) {
        settings_dim_region(0, UI_H, (g_ui_theme == 2) ? 110 : 95);
    } else if (ov_dark()) {
        /* 四张专属背景均为浅色系，暗夜档程序化冷色暗化，零额外资产与空间 */
        for (int y = 0; y < UI_H; y++) {
            int px = FB_PHYS_W - 1 - y;
            for (int x = 0; x < UI_W; x++) {
                int idx = x * FB_PHYS_W + px;
                uint16_t c = g_fb[idx];
                int r = ((c >> 11) & 31) * 28 / 100;
                int g = ((c >> 5) & 63) * 34 / 100;
                int b = (c & 31) * 48 / 100 + 5;
                if (b > 31) b = 31;
                g_fb[idx] = (uint16_t)((r << 11) | (g << 5) | b);
            }
        }
    }
    g_draw_shadow = 0;
}

/* 覆盖层统一顶栏：半透明底色 + 48px 彩色圆形图标 + 36px 抗锯齿标题
 * icon_id: -1 无图标；0..5 设置图标；6=识字 7=查单词（按主题自动选明暗版）；8=设置齿轮 */
static void overlay_topbar(const char *title, int icon_id)
{
    settings_dim_region(0, 76, ov_dark() ? 205 : 24);
    fb_rect(0, 75, UI_W, 1, g_pal.edge);
    int tx = 28;
    if (icon_id >= 0) {
        const uint8_t *ic = NULL;
        if (icon_id == 6) ic = ov_dark() ? g_dash_set_icon_lit_dark : g_dash_set_icon_lit;
        else if (icon_id == 7) ic = ov_dark() ? g_dash_set_icon_word_dark : g_dash_set_icon_word;
        else if (icon_id == 8) ic = g_dash_set_icon_gear;
        else if (icon_id < 6) ic = g_dash_set_icons[icon_id];
        if (ic) {
            dash_blit_rgba(ic, DASH_SET_ICON_SZ, DASH_SET_ICON_SZ, 20, 14);
            tx = 80;
        }
    }
    dash_title_text(tx, 20, title, ov_title());
}

/* 覆盖层半透明大面板：圆角描边 + 半透明填充，透出专属背景且保证文字对比 */
static void overlay_panel(int x, int y, int w, int h)
{
    if (!g_fb) return;
    int r = 16, r2 = r * r;
    int a = ov_dark() ? 110 : 175;
    uint16_t fc = g_pal.card;
    int fr = (fc >> 11) & 31, fg = (fc >> 5) & 63, fb_ = fc & 31;
    for (int yy = 1; yy < h - 1; yy++) {
        int inset = 0;
        if (yy < r || yy >= h - r) {
            int dy = (yy < r) ? (r - yy) : (yy - (h - r - 1));
            int s = 0;
            while (s < r && (s + 1) * (s + 1) <= r2 - dy * dy) s++;
            inset = r - s;
        }
        int py = y + yy;
        if (py < 0 || py >= UI_H) continue;
        int pbase = FB_PHYS_W - 1 - py;
        for (int px = x + inset; px < x + w - inset; px++) {
            if (px < 0 || px >= UI_W) continue;
            int idx = px * FB_PHYS_W + pbase;
            uint16_t d = g_fb[idx];
            int dr = (d >> 11) & 31, dg = (d >> 5) & 63, db = d & 31;
            int nr = (fr * a + dr * (255 - a)) / 255;
            int ng = (fg * a + dg * (255 - a)) / 255;
            int nb = (fb_ * a + db * (255 - a)) / 255;
            g_fb[idx] = (uint16_t)((nr << 11) | (ng << 5) | nb);
        }
    }
    /* 1px 圆角描边（逐像素端点，避免整块填充） */
    uint16_t ec = ov_dark() ? g_pal.accent : g_pal.edge;
    for (int yy = 0; yy < h; yy++) {
        int inset = 0;
        if (yy < r || yy >= h - r) {
            int dy = (yy < r) ? (r - yy) : (yy - (h - r - 1));
            int s = 0;
            while (s < r && (s + 1) * (s + 1) <= r2 - dy * dy) s++;
            inset = r - s;
        }
        fb_px(x + inset, y + yy, ec);
        fb_px(x + w - 1 - inset, y + yy, ec);
    }
    for (int xx = 0; xx < w; xx++) {
        fb_px(x + xx, y, ec);
        fb_px(x + xx, y + h - 1, ec);
    }
}

/* 当前手指是否按在该按钮视觉框内（用于按下态高亮） */
static int btn_pressed(int x, int y, int w, int h)
{
    return g_tp_pressed && g_tp_press_x >= x && g_tp_press_x <= x + w &&
           g_tp_press_y >= y && g_tp_press_y <= y + h;
}

/* 统一圆角抗锯齿按钮（视觉框内居中；热区由各页面按原约定外扩） */
static void overlay_btn(int x, int y, int w, int h, const char *label,
                        uint16_t edge, uint16_t tc)
{
    uint16_t fill = btn_pressed(x, y, w, h) ? (ov_dark() ? 0x1A2C : 0xCF5E) : g_pal.topbar;
    settings_card(x, y, w, h, fill, edge);
    dash_text_center(x + w / 2, y + (h - DASH_SMALL_H) / 2, label, tc, 0);
}

/* T5.57 可见返回按钮：‹ + 文字，统一放在顶栏右上角，热区外扩 6px。
 * T5.62 降为次级导航层级：弱化描边与文字色（muted），与内容入口按钮区分。 */
static void overlay_back_btn(int x, int y, int w, int h, const char *label,
                             int *hx0, int *hy0, int *hx1, int *hy1)
{
    uint16_t fill = btn_pressed(x, y, w, h) ? (ov_dark() ? 0x1A2C : 0xCF5E) : g_pal.topbar;
    settings_card(x, y, w, h, fill, g_pal.edge);
    fb_icon_v(x + 12, y + (h - 28) / 2, 28, g_pal.muted, IC_BACK);
    dash_text(x + 44, y + (h - DASH_SMALL_H) / 2, label, g_pal.muted, 0);
    *hx0 = x - 6; *hy0 = y - 6;
    *hx1 = x + w + 6; *hy1 = y + h + 6;
}

/* 画一个 −/+ 圆角步进按钮，热区 = 视觉框外扩（左右 +4，上下 +6） */
static void settings_step_button(int x, int y, int w, int h, const char *label,
                                 int *hx0, int *hy0, int *hx1, int *hy1)
{
    uint16_t fill = btn_pressed(x, y, w, h) ? (ov_dark() ? 0x1A2C : 0xCF5E) : g_pal.topbar;
    settings_card(x, y, w, h, fill, g_pal.edge);
    *hx0 = x - 4; *hy0 = y - 6; *hx1 = x + w + 4; *hy1 = y + h + 6;
    dash_text_center(x + w / 2, y + (h - DASH_SMALL_H) / 2, label, ov_title(), 0);
}

static void time_page_open(void);
static void time_page_close(const char *why);
static void time_page_draw(void);
static void time_page_tap(int x, int y);
static void about_page_open(void);
static void about_page_close(const char *why);
static void about_page_draw(void);
static void about_page_tap(int x, int y);
static void settings_back_to_home(const char *why); /* T5.63: 二级 → 一级目录统一返回 */
static void settings_back_one_level(const char *why); /* T5.64: 逐层返回（三级→二级→一级） */

static void settings_close(const char *why)
{
    if (!g_settings_active) return;
    g_settings_active = 0;
    g_settings_until_ms = 0;
    g_native_dialog_active = 0;
    g_settings_cat = SET_CAT_NONE;
    g_overlay_back_x0 = g_overlay_back_x1 = 0;
    settings_tier3_bg_invalidate();
    LOG_I("settings close (%s)", why);
}

static void settings_led_poll(void); /* T5.45 前向声明：定义在下方 */

static void settings_open(void)
{
    if (g_shutdown_until_ms || g_poweroff_at_ms) return;
    if (g_native_dialog_active) return;
    g_settings_active = 1;
    g_settings_cat = SET_CAT_HOME;
    g_settings_until_ms = mono_ms() + SETTINGS_MS;
    g_native_dialog_active = 1;
    g_key_evt = 0; /* 丢弃触发本次长按的 key_activity，避免同轮被 settings_tick 秒关 */
    wifi_dlg_collect(); /* 刷新 WiFi 卡的 SSID/IP 副标题 */
    g_led_last_poll_ms = 0; /* 打开设置中心立即回读一次呼吸灯权威态 */
    settings_led_poll();
    if (!owner_is_active() && bl_get() == 0) bl_set(200);
    LOG_I("settings opened ssid=%s ip=%s", g_wifi_dlg_ssid[0] ? g_wifi_dlg_ssid : "(none)",
           g_wifi_dlg_ip[0] ? g_wifi_dlg_ip : "(none)");
}

static void settings_tick(int key_activity)
{
    if (g_time_edit_active) {
        /* T5.57: 短按 HOME 先从日期时间子页返回设置中心，再按一次才回主屏 */
        if (key_activity) time_page_close("key");
        return;
    }
    if (g_about_active) {
        if (key_activity) about_page_close("key");
        return;
    }
    if (!g_settings_active) return;
    /* 不设自动超时退出：仅短按 HOME / 返回触发关闭，避免停留阅读时被踢回 dashboard。
     * 音量权威源回读：sair 执行 set_config 后回写 sair_config.json 有延迟，
     * 每 300ms 从文件读一次，保证设置中心与 dashboard 的 status_volume() 同源。
     * 命令刚发出的 1.5s 内跳过回读（sair 尚未落地，回读会把乐观值打回旧值）。 */
    uint64_t now = mono_ms();
    if (now - g_vol_last_poll_ms >= 300) {
        g_vol_last_poll_ms = now;
        if (now - g_vol_cmd_ms >= 1500) {
            int v = settings_read_volume();
            if (v >= 0 && v != g_set_vol) {
                g_set_vol = v;
                LOG_I("settings volume synced=%d", v);
            }
        }
    }
    /* 呼吸灯权威态同步：面板/语音/夜间定时改过后，设置中心开关同步刷新 */
    if (now - g_led_last_poll_ms >= 1000) {
        g_led_last_poll_ms = now;
        settings_led_poll();
    }
    /* 短按 HOME 等按键活动视为返回；音量键不关（由调用方只传 key_evt）。
     * 刚从子页返回设置中心的同轮 key_evt 不立刻关闭，避免一键跳过设置页。 */
    if (key_activity && !(g_settings_back_ms && mono_ms() - g_settings_back_ms < 300)) {
        /* T5.63/64: 逐层返回（第三层→电源弹窗→一级目录→主屏） */
        if (g_settings_cat != SET_CAT_HOME) {
            settings_back_one_level("key");
        } else {
            settings_close("key");
        }
    }
}

/* S5 主题切换：改写 theme.txt 的 theme 行（保留 clock_scale 等其它键），强制重载生效 */
static void settings_toggle_theme(void)
{
    char buf[1024] = {0}, out[1024] = {0};
    int n = 0, fd = open(THEME_PATH, O_RDONLY);
    if (fd >= 0) {
        n = (int)read(fd, buf, sizeof(buf) - 1);
        close(fd);
        if (n < 0) n = 0;
        buf[n] = 0;
    }
    /* 逐行复制，跳过旧的 theme 行 */
    int pos = 0;
    char *line = buf;
    int want = (g_theme_mode + 1) % 3; /* auto -> light(手动) -> dark(手动) -> auto */
    while (line && *line) {
        char *nl = strchr(line, '\n');
        if (nl) *nl = 0;
        if (strncmp(line, "theme ", 6) != 0 && line[0]) {
            pos += snprintf(out + pos, sizeof(out) - (size_t)pos, "%s\n", line);
            if (pos >= (int)sizeof(out) - 32) break;
        }
        line = nl ? nl + 1 : NULL;
    }
    const char *mname = want == 0 ? "auto" : (want == 2 ? "dark" : "light");
    pos += snprintf(out + pos, sizeof(out) - (size_t)pos, "theme %s\n", mname);
    fd = open(THEME_PATH, O_WRONLY | O_CREAT | O_TRUNC, 0644);
    if (fd >= 0) { write(fd, out, (size_t)pos); close(fd); }
    g_theme_raw[0] = 0; /* 强制 theme_reload_if_changed 下次重读 */
    theme_reload_if_changed();
    LOG_I("theme switched to %s (effective=%s)", mname, g_ui_theme == 2 ? "dark" : "light");
}

/* T5.43 语音唤醒开关：与 sair 共用 /var/upgrade/.voice_wakeup（缺省 on）。
 * 关闭后 sair 跳过 duilite 唤醒引擎初始化，消除 1ms 轮询与 900MHz 锁频，
 * 用于待机功耗排查；按键/面板唤醒的对讲不受影响。 */
#define VOICE_WAKEUP_CONF "/var/upgrade/.voice_wakeup"
static int settings_voice_wakeup_on(void)
{
    char v[32] = {0};
    if (read_trim(VOICE_WAKEUP_CONF, v, sizeof(v)) <= 0)
        return 1; /* 文件缺失 = 默认开启，保持原有行为 */
    return strcmp(v, "off") != 0;
}

static void settings_toggle_voice_wakeup(void)
{
    int on = !settings_voice_wakeup_on();
    const char *val = on ? "on\n" : "off\n";
    const char *tmp = VOICE_WAKEUP_CONF ".tmp";
    int fd = open(tmp, O_WRONLY | O_CREAT | O_TRUNC, 0644);
    if (fd < 0) { LOG_E("voice wakeup conf open failed errno=%d", errno); return; }
    (void)write(fd, val, strlen(val));
    close(fd);
    if (rename(tmp, VOICE_WAKEUP_CONF) != 0) {
        unlink(tmp);
        LOG_E("voice wakeup conf rename failed errno=%d", errno);
        return;
    }
    /* 经 sair 既有热更新链(execv)重载开关，不重启设备；仅在 sair 存活时发命令 */
    if (system("pidof sair >/dev/null 2>&1") == 0) {
        fd = open("/tmp/sair_cmd.json", O_WRONLY | O_CREAT | O_TRUNC, 0644);
        if (fd >= 0) {
            const char *cmd = "{\"cmd\":\"upgrade\"}\n";
            (void)write(fd, cmd, strlen(cmd));
            close(fd);
        }
    }
    LOG_I("settings voice wakeup -> %s (sair reload queued)", on ? "on" : "off");
}

/* T5.45 顶部呼吸灯开关：与面板、语音指令、夜间定时共用 xwebd 的 /api/services
 * 权威状态，设备端不另存一份配置，避免多处状态分裂。 */
/* 轻量本地 HTTP 请求（仅 127.0.0.1:8080，超时 1.5s；要求 200） */
static int settings_xwebd_http(const char *method, const char *path,
                               const char *body, char *resp, int resp_sz)
{
    int sock = socket(AF_INET, SOCK_STREAM, 0);
    if (sock < 0) return -1;
    struct sockaddr_in sa;
    memset(&sa, 0, sizeof(sa));
    sa.sin_family = AF_INET;
    sa.sin_port = htons(8080);
    sa.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    struct timeval tv = {1, 500000};
    setsockopt(sock, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
    setsockopt(sock, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof(tv));
    if (connect(sock, (struct sockaddr *)&sa, sizeof(sa)) != 0) { close(sock); return -1; }

    char req[512];
    int rl = snprintf(req, sizeof(req),
                      "%s %s HTTP/1.0\r\nHost: 127.0.0.1\r\nConnection: close\r\n",
                      method, path);
    int avail = (int)sizeof(req) - rl;
    if (rl < 0 || avail <= 0) { close(sock); return -1; }
    int add = body
        ? snprintf(req + rl, (size_t)avail,
                   "Content-Type: application/json\r\nContent-Length: %d\r\n\r\n%s",
                   (int)strlen(body), body)
        : snprintf(req + rl, (size_t)avail, "\r\n");
    if (add < 0 || add >= avail) { close(sock); return -1; }
    rl += add;
    if (send(sock, req, (size_t)rl, 0) < 0) {
        close(sock); return -1;
    }
    int n = 0;
    while (resp && resp_sz > 1 && n < resp_sz - 1) {
        ssize_t r = recv(sock, resp + n, (size_t)(resp_sz - 1 - n), 0);
        if (r <= 0) break;
        n += (int)r;
        resp[n] = '\0';
    }
    close(sock);
    if (n <= 0 || !strstr(resp, " 200 ")) return -1;
    return 0;
}

/* 回读 xwebd 权威呼吸灯状态（含夜间定时开关 night_mode） */
static void settings_led_poll(void)
{
    char resp[1400];
    if (settings_xwebd_http("GET", "/api/services", NULL, resp, sizeof(resp)) != 0)
        return;
    const char *p = strstr(resp, "\"led\":");
    if (!p) return;
    int changed = 0;
    const char *q = strstr(p, "\"enabled\":");
    if (q && q - p <= 32) {
        q += 10;
        int on = (strncmp(q, "true", 4) == 0) ? 1 : 0;
        if (on != g_set_led) { g_set_led = on; changed = 1; }
    }
    const char *nm = strstr(p, "\"night_mode\":");
    if (nm && nm - p <= 64) {
        nm += 13;
        int on = (strncmp(nm, "true", 4) == 0) ? 1 : 0;
        if (on != g_set_led_night) { g_set_led_night = on; changed = 1; }
    }
    /* T5.60: 同步低电保护权威态（面板/底层插件共用 xwebd persist.conf） */
    const char *pw = strstr(resp, "\"power\":");
    if (pw) {
        const char *lg = strstr(pw, "\"low_bat_guard\":");
        if (lg && lg - pw <= 48) {
            const char *en = strstr(lg, "\"enabled\":");
            if (en && en - lg <= 32) {
                en += 10;
                int on = (strncmp(en, "true", 4) == 0) ? 1 : 0;
                if (on != g_low_bat_guard) {
                    g_low_bat_guard = on;
                    if (g_settings_cat == SET_CAT_POWER) g_tap_dirty = 1;
                    LOG_I("low bat guard authority -> %s", on ? "on" : "off");
                }
            }
        }
        /* T5.64: 同步定时关机 mode/minutes/at/repeat/deadline（重启不丢） */
        const char *ts = strstr(pw, "\"timed_shutdown\":");
        if (ts && ts - pw <= 160) {
            const char *md = strstr(ts, "\"mode\":");
            const char *at = strstr(ts, "\"at\":");
            const char *rp = strstr(ts, "\"repeat\":");
            const char *mn = strstr(ts, "\"minutes\":");
            const char *dl = strstr(ts, "\"deadline\":");
            int mode = -1, atv = 0, rep = 0, mins = -1;
            long deadline = 0;
            /* "timed_shutdown": 本身 17 字节，md 偏移至少 17，阈值必须留余量 */
            if (md && md - ts <= 24) mode = atoi(md + 7);
            if (at && at - ts <= 56) {
                int hh = 0, mm = 0;
                if (sscanf(at + 6, "%2d:%2d", &hh, &mm) == 2) atv = hh * 100 + mm;
            }
            if (rp && rp - ts <= 72) rep = atoi(rp + 9) ? 1 : 0;
            if (mn && mn - ts <= 88) mins = atoi(mn + 10);
            if (dl && dl - ts <= 120) deadline = atol(dl + 11);
            if (mode >= 0 && (mode != g_tsd_mode || atv != g_tsd_at ||
                              rep != g_tsd_repeat || mins != g_timed_min ||
                              deadline != g_timed_deadline)) {
                g_tsd_mode = mode; g_tsd_at = atv; g_tsd_repeat = rep;
                g_timed_min = mins; g_timed_deadline = deadline;
                if (g_settings_cat == SET_CAT_POWER || g_settings_cat == SET_CAT_TSD ||
                    g_settings_cat == SET_CAT_HOME) g_tap_dirty = 1;
                settings_tier3_bg_invalidate();
                LOG_I("timed shutdown authority -> mode=%d min=%d at=%04d rep=%d deadline=%ld",
                      mode, mins, atv, rep, deadline);
            }
        }
        /* T5.65: 同步定时开机权威态（enabled/at/repeat/deadline） */
        const char *tp = strstr(pw, "\"timed_poweron\":");
        if (tp && tp - pw <= 256) {
            const char *en = strstr(tp, "\"enabled\":");
            const char *at = strstr(tp, "\"at\":");
            const char *rp = strstr(tp, "\"repeat\":");
            const char *dl = strstr(tp, "\"deadline\":");
            int enabled = -1, atv = 0, rep = 0;
            long deadline = 0;
            if (en && en - tp <= 32) enabled = (strncmp(en + 10, "true", 4) == 0) ? 1 : 0;
            if (at && at - tp <= 64) {
                int hh = 0, mm = 0;
                if (sscanf(at + 6, "%2d:%2d", &hh, &mm) == 2) atv = hh * 100 + mm;
            }
            if (rp && rp - tp <= 96) rep = atoi(rp + 9) ? 1 : 0;
            if (dl && dl - tp <= 140) deadline = atol(dl + 11);
            if (enabled >= 0 && (enabled != g_tpo_enabled || atv != g_tpo_at ||
                                 rep != g_tpo_repeat || deadline != g_tpo_deadline)) {
                g_tpo_enabled = enabled; g_tpo_at = atv; g_tpo_repeat = rep;
                g_tpo_deadline = deadline;
                if (g_settings_cat == SET_CAT_POWER || g_settings_cat == SET_CAT_TSP ||
                    g_settings_cat == SET_CAT_HOME) g_tap_dirty = 1;
                settings_tier3_bg_invalidate();
                LOG_I("timed poweron authority -> enabled=%d at=%04d rep=%d deadline=%ld",
                      enabled, atv, rep, deadline);
            }
        }
    }
    /* 系统时间手动修改或网络对时后，重算指定时间点 deadline */
    time_t now_t = time(NULL);
    if (g_tsd_mode == 2 && g_tsd_last_seen_time > 0 &&
        llabs((long long)(now_t - g_tsd_last_seen_time)) > 120) {
        char rb[160];
        snprintf(rb, sizeof(rb),
                 "{\"service\":\"timed_shutdown\",\"action\":\"enable\",\"mode\":2,"
                 "\"at\":%04d,\"repeat\":%d}", g_tsd_at, g_tsd_repeat);
        char rresp[256];
        if (settings_xwebd_http("POST", "/api/services/toggle", rb, rresp, sizeof(rresp)) == 0)
            LOG_I("timed shutdown at deadline resynced after time change");
    }
    g_tsd_last_seen_time = now_t;
    if (changed && g_settings_active) g_tap_dirty = 1;
}

static void settings_toggle_low_bat(void)
{
    settings_led_poll();
    int on = !g_low_bat_guard;
    char body[96];
    snprintf(body, sizeof(body), "{\"service\":\"low_bat_guard\",\"action\":\"%s\"}",
             on ? "enable" : "disable");
    char resp[512];
    if (settings_xwebd_http("POST", "/api/services/toggle", body, resp, sizeof(resp)) != 0) {
        LOG_E("settings low_bat_guard toggle failed on=%d", on);
        return;
    }
    g_low_bat_guard = on;
    g_tap_dirty = 1;
    LOG_I("settings low bat guard -> %s", on ? "on" : "off");
}

/* T5.64 定时关机关闭：写 xwebd 权威态 mode=0 */
static void settings_set_timed_shutdown(int mins)
{
    char body[128];
    snprintf(body, sizeof(body),
             "{\"service\":\"timed_shutdown\",\"action\":\"%s\",\"mode\":%d,\"minutes\":%d}",
             mins ? "enable" : "disable", mins ? 1 : 0, mins);
    char resp[512];
    if (settings_xwebd_http("POST", "/api/services/toggle", body, resp, sizeof(resp)) != 0) {
        LOG_E("settings timed_shutdown set failed min=%d", mins);
        return;
    }
    settings_led_poll(); /* 回读权威 deadline */
    g_tap_dirty = 1;
    LOG_I("settings timed shutdown -> %d min (deadline=%ld)", g_timed_min, g_timed_deadline);
}

/* T5.64 指定时间点定时关机：mode=2 + at=HHMM + repeat=0/1，deadline 由 xwebd 统一算 */
static void settings_set_timed_at(int hhmm, int repeat)
{
    char body[160];
    snprintf(body, sizeof(body),
             "{\"service\":\"timed_shutdown\",\"action\":\"enable\",\"mode\":2,"
             "\"at\":%04d,\"repeat\":%d}", hhmm, repeat ? 1 : 0);
    char resp[512];
    if (settings_xwebd_http("POST", "/api/services/toggle", body, resp, sizeof(resp)) != 0) {
        LOG_E("settings timed shutdown at failed at=%04d repeat=%d", hhmm, repeat);
        return;
    }
    settings_led_poll();
    g_tap_dirty = 1;
    LOG_I("settings timed shutdown at=%04d repeat=%d (deadline=%ld)",
          hhmm, repeat, g_timed_deadline);
}

/* T5.65 定时开机：写 xwebd 权威态并武装 RTC alarm */
static void settings_set_timed_poweron(int hhmm, int repeat)
{
    char body[160];
    snprintf(body, sizeof(body),
             "{\"service\":\"timed_poweron\",\"action\":\"%s\",\"at\":%04d,\"repeat\":%d}",
             hhmm > 0 ? "enable" : "disable", hhmm > 0 ? hhmm : 0, repeat ? 1 : 0);
    char resp[512];
    if (settings_xwebd_http("POST", "/api/services/toggle", body, resp, sizeof(resp)) != 0) {
        LOG_E("settings timed poweron failed at=%04d repeat=%d", hhmm, repeat);
        return;
    }
    settings_led_poll();
    g_tap_dirty = 1;
    LOG_I("settings timed poweron at=%04d repeat=%d (deadline=%ld)",
          hhmm, repeat, g_tpo_deadline);
}

static void settings_toggle_led(void)
{
    settings_led_poll(); /* 点击前取权威态，避免面板/语音改过后翻错 */
    int on = !(g_set_led == 1);
    char body[96];
    snprintf(body, sizeof(body), "{\"service\":\"led\",\"action\":\"%s\"}",
             on ? "enable" : "disable");
    char resp[512];
    if (settings_xwebd_http("POST", "/api/services/toggle", body, resp, sizeof(resp)) != 0) {
        LOG_E("settings led toggle failed on=%d", on);
        return;
    }
    g_set_led = on;
    g_tap_dirty = 1;
    LOG_I("settings top led -> %s", on ? "on" : "off");
}

/* T5.48 夜间定时熄灯开关（22:00-07:00，与面板/语音共用 xwebd led_night 权威态） */
static void settings_toggle_led_night(void)
{
    settings_led_poll();
    int on = !(g_set_led_night == 1);
    char body[96];
    snprintf(body, sizeof(body), "{\"service\":\"led_night\",\"action\":\"%s\"}",
             on ? "enable" : "disable");
    char resp[512];
    if (settings_xwebd_http("POST", "/api/services/toggle", body, resp, sizeof(resp)) != 0) {
        LOG_E("settings led night toggle failed on=%d", on);
        return;
    }
    g_set_led_night = on;
    g_tap_dirty = 1;
    LOG_I("settings led night -> %s", on ? "on" : "off");
}

/* 设置页开关胶囊（开=强调色+右圆钮，关=轨道色+左圆钮） */
static void settings_toggle_pill(int x, int y, int on)
{
    fb_round_rect(x, y, 80, 30, 15, on ? g_pal.accent : g_pal.track);
    fb_round_rect(on ? x + 52 : x + 4, y + 3, 24, 24, 12,
                  on ? 0xFFFF : g_pal.edge);
}

/* T5.63 层级重构：一级目录单卡（2 列 × 3 行，全部同级） */
static void settings_home_card(int idx, int x, int y, int w, int h,
                               int icon_id, const char *title, const char *sub)
{
    settings_card(x, y, w, h, g_pal.card, g_pal.edge);
    dash_blit_rgba(icon_id == 8 ? g_dash_set_icon_gear : g_dash_set_icons[icon_id],
                   DASH_SET_ICON_SZ, DASH_SET_ICON_SZ, x + 16, y + (h - DASH_SET_ICON_SZ) / 2);
    dash_text(x + 80, y + 22, title, g_pal.ink, 0);
    dash_tiny_text(x + 80, y + 56, sub, g_pal.muted);
    dash_text(x + w - 36, y + (h - DASH_SMALL_H) / 2, ">", g_pal.accent, 0);
    g_shome_x0[idx] = x - 6; g_shome_y0[idx] = y - 6;
    g_shome_x1[idx] = x + w + 6; g_shome_y1[idx] = y + h + 6;
}

/* 一级目录：只列 6 个分类，顶栏仅保留标题与次级「返回」，电源与网络/灯光完全平级
 * with_back=0 时仅作二级弹窗暗化底图，不画背景「返回」避免与弹窗返回按钮重叠 */
static void settings_home_draw(int with_back)
{
    overlay_bg_init(OVERLAY_BG_SETTINGS);
    overlay_topbar("设置", 8);
    g_set_back_x0 = 0; g_set_back_y0 = 0; g_set_back_x1 = 140; g_set_back_y1 = 76;
    if (with_back) {
        overlay_back_btn(660, 12, 116, 48, "返回",
                         &g_overlay_back_x0, &g_overlay_back_y0,
                         &g_overlay_back_x1, &g_overlay_back_y1);
    } else {
        g_overlay_back_x0 = g_overlay_back_x1 = 0;
    }

    char line[96];
    int ys[3] = {100, 216, 332};

    /* 网络 */
    snprintf(line, sizeof(line), "WiFi %s · %s",
             g_wifi_dlg_ssid[0] ? g_wifi_dlg_ssid : "未连接",
             g_wifi_dlg_ip[0] ? "已连接" : "未连接");
    settings_home_card(0, 24, ys[0], 364, 96, 0, "网络", line);

    /* 声音与显示 */
    if (g_set_vol < 0) g_set_vol = settings_read_volume();
    if (g_set_bl < 0)  g_set_bl = bl_get();
    snprintf(line, sizeof(line), "音量 %d · 亮度 %d",
             g_set_vol < 0 ? 0 : g_set_vol, g_set_bl < 0 ? 0 : g_set_bl);
    settings_home_card(1, 412, ys[0], 364, 96, 2, "声音与显示", line);

    /* 灯光与语音 */
    snprintf(line, sizeof(line), "呼吸灯 %s · 语音 %s",
             g_set_led != 0 ? "ON" : "OFF",
             settings_voice_wakeup_on() ? "ON" : "OFF");
    settings_home_card(2, 24, ys[1], 364, 96, 3, "灯光与语音", line);

    /* 电源与定时（与网络、灯光同级） */
    snprintf(line, sizeof(line), "%d%% · 低电%s · 定时%s",
             battery_pct() < 0 ? 0 : battery_pct(),
             g_low_bat_guard ? "ON" : "OFF",
             g_tsd_mode != 0 ? "ON" : "OFF");
    settings_home_card(3, 412, ys[1], 364, 96, 1, "电源与定时", line);

    /* 日期与时间 */
    {
        time_t tnow = time(NULL);
        struct tm tmv;
        localtime_r(&tnow, &tmv);
        snprintf(line, sizeof(line), "%04d-%02d-%02d %02d:%02d",
                 tmv.tm_year + 1900, tmv.tm_mon + 1, tmv.tm_mday,
                 tmv.tm_hour, tmv.tm_min);
    }
    settings_home_card(4, 24, ys[2], 364, 96, 6, "日期与时间", line);

    /* 关于本机 */
    settings_home_card(5, 412, ys[2], 364, 96, 5, "关于本机", "点按查看版本与设备信息");
}

/* 二级浮层通用行：开关卡片（pill>=0 画胶囊，pill<0 无开关） */
static void settings_modal_row(int x, int y, int w, int h, int icon_id,
                               const char *title, const char *sub, int pill)
{
    settings_card(x, y, w, h, g_pal.card, g_pal.edge);
    dash_blit_rgba(icon_id == 8 ? g_dash_set_icon_gear : g_dash_set_icons[icon_id],
                   DASH_SET_ICON_SZ, DASH_SET_ICON_SZ, x + 14, y + (h - DASH_SET_ICON_SZ) / 2);
    dash_text(x + 78, y + 10, title, g_pal.ink, 0);
    dash_tiny_text(x + 78, y + 40, sub, g_pal.muted);
    if (pill >= 0) settings_toggle_pill(x + w - 104, y + (h - 30) / 2, pill);
}

/* 二级浮层步进行：音量/亮度 −+ 与进度条 */
static void settings_modal_step_row(int x, int y, int w, int h, int icon_id,
                                    const char *title, const char *sub,
                                    int val, int max,
                                    int *mx0, int *my0, int *mx1, int *my1,
                                    int *px0, int *py0, int *px1, int *py1)
{
    settings_card(x, y, w, h, g_pal.card, g_pal.edge);
    dash_blit_rgba(g_dash_set_icons[icon_id], DASH_SET_ICON_SZ, DASH_SET_ICON_SZ,
                   x + 14, y + (h - DASH_SET_ICON_SZ) / 2);
    dash_text(x + 78, y + 10, title, g_pal.ink, 0);
    dash_tiny_text(x + 78, y + 38, sub, g_pal.muted);
    fb_round_rect(x + 78, y + 66, 260, 5, 2, g_pal.track);
    if (val > 0) fb_round_rect(x + 78, y + 66, 260 * val / max, 5, 2, g_pal.accent);
    settings_step_button(x + w - 168, y + 20, 64, 44, "-", mx0, my0, mx1, my1);
    settings_step_button(x + w - 96,  y + 20, 64, 44, "+", px0, py0, px1, py1);
}

/* 二级模态弹窗：暗化一级目录作底 + 居中 720×404 浮层 */
static void settings_modal_draw(int cat)
{
    settings_home_draw(0); /* 底图仍是一级目录，一眼可辨层级 */
    settings_dim_region(0, UI_H, ov_dark() ? 160 : 100);
    g_modal_x0 = 40; g_modal_y0 = 52; g_modal_x1 = 760; g_modal_y1 = 456;
    fb_round_rect(40, 52, 720, 404, 20, g_pal.edge);
    fb_round_rect(41, 53, 718, 402, 19, g_pal.card);
    fb_rect(56, 108, 688, 1, g_pal.edge);

    const char *title = "设置";
    int icon = 8;
    if (cat == SET_CAT_DISPLAY)          { title = "声音与显示"; icon = 2; }
    else if (cat == SET_CAT_LIGHT_VOICE) { title = "灯光与语音"; icon = 3; }
    else if (cat == SET_CAT_POWER)       { title = "电源与定时"; icon = 1; }
    dash_blit_rgba(icon == 8 ? g_dash_set_icon_gear : g_dash_set_icons[icon],
                   DASH_SET_ICON_SZ, DASH_SET_ICON_SZ, 60, 58);
    dash_text(122, 70, title, ov_title(), 0);
    g_overlay_back_x0 = g_overlay_back_x1 = 0;
    overlay_back_btn(596, 58, 116, 44, "返回",
                     &g_overlay_back_x0, &g_overlay_back_y0,
                     &g_overlay_back_x1, &g_overlay_back_y1);

    char line[128];
    int mx = 64, mw = 672;

    if (cat == SET_CAT_DISPLAY) {
        snprintf(line, sizeof(line), "%d / 40", g_set_vol < 0 ? 0 : g_set_vol);
        settings_modal_step_row(mx, 140, mw, 84, 2, "系统音量", line,
                                g_set_vol < 0 ? 0 : g_set_vol, 40,
                                &g_set_vol_minus_x0,&g_set_vol_minus_y0,
                                &g_set_vol_minus_x1,&g_set_vol_minus_y1,
                                &g_set_vol_plus_x0,&g_set_vol_plus_y0,
                                &g_set_vol_plus_x1,&g_set_vol_plus_y1);
        snprintf(line, sizeof(line), "%d / 400", g_set_bl < 0 ? 0 : g_set_bl);
        settings_modal_step_row(mx, 240, mw, 84, 3, "屏幕亮度", line,
                                g_set_bl < 0 ? 0 : g_set_bl, 400,
                                &g_set_bl_minus_x0,&g_set_bl_minus_y0,
                                &g_set_bl_minus_x1,&g_set_bl_minus_y1,
                                &g_set_bl_plus_x0,&g_set_bl_plus_y0,
                                &g_set_bl_plus_x1,&g_set_bl_plus_y1);
        if (g_theme_mode == 0)
            snprintf(line, sizeof(line), "自动 · 当前%s（19-07 暗夜） 点按切换",
                     g_ui_theme == 2 ? "暗夜" : "明亮");
        else
            snprintf(line, sizeof(line), "%s插画 · 点按切%s",
                     g_theme_mode == 2 ? "暗夜" : "明亮",
                     g_theme_mode == 2 ? "自动" : "暗夜");
        g_set_theme_x0 = mx - 6; g_set_theme_y0 = 340 - 6;
        g_set_theme_x1 = mx + mw + 6; g_set_theme_y1 = 340 + 84 + 6;
        settings_modal_row(mx, 340, mw, 84, 4, "外观主题", line, -1);
    } else if (cat == SET_CAT_LIGHT_VOICE) {
        int led_on = (g_set_led != 0);
        g_set_led_x0 = mx - 6; g_set_led_y0 = 140 - 6;
        g_set_led_x1 = mx + mw + 6; g_set_led_y1 = 140 + 84 + 6;
        settings_modal_row(mx, 140, mw, 84, 3, "呼吸灯",
                           led_on ? "ON 已开 点按关闭" : "OFF 已关 点按开启", led_on);
        int night_on = (g_set_led_night == 1);
        g_set_led_night_x0 = mx - 6; g_set_led_night_y0 = 240 - 6;
        g_set_led_night_x1 = mx + mw + 6; g_set_led_night_y1 = 240 + 84 + 6;
        settings_modal_row(mx, 240, mw, 84, 4, "夜间熄灯",
                           night_on ? "ON 22:00-07:00 自动熄灯" : "OFF 点按开启夜间定时", night_on);
        int wakeup_on = settings_voice_wakeup_on();
        g_set_wakeup_x0 = mx - 6; g_set_wakeup_y0 = 340 - 6;
        g_set_wakeup_x1 = mx + mw + 6; g_set_wakeup_y1 = 340 + 84 + 6;
        settings_modal_row(mx, 340, mw, 84, 2, "语音唤醒",
                           wakeup_on ? "ON 已开 唤醒可用" : "OFF 已关闭 点按重开", wakeup_on);
    } else if (cat == SET_CAT_POWER) {
        char vbuf[16] = "--";
        if (read_trim("/sys/class/power_supply/battery/voltage_now", vbuf, sizeof(vbuf)) > 0) {
            int uv = atoi(vbuf);
            if (uv > 0) snprintf(vbuf, sizeof(vbuf), "%d.%02dV", uv / 1000000, (uv / 10000) % 100);
        }
        int pct = battery_pct();
        int st = battery_charge_state();
        snprintf(line, sizeof(line), "%d%%  %s  %s",
                 pct < 0 ? 0 : pct, vbuf,
                 st == 1 ? "充电中" : (st == 2 ? "已充满" : "放电中"));
        settings_modal_row(mx, 120, mw, 68, 1, "电池状态", line, -1);

        g_set_lowbat_x0 = mx - 6; g_set_lowbat_y0 = 200 - 6;
        g_set_lowbat_x1 = mx + mw + 6; g_set_lowbat_y1 = 200 + 68 + 6;
        settings_modal_row(mx, 200, mw, 68, 3, "低电保护",
                           g_low_bat_guard ? "ON 20%或3.55V预警 · 5%或3.35V自动关机"
                                           : "OFF 已关闭 点按开启（不再自动关机）",
                           g_low_bat_guard != 0);

        g_set_timed_x0 = mx - 6; g_set_timed_y0 = 280 - 6;
        g_set_timed_x1 = mx + mw + 6; g_set_timed_y1 = 280 + 68 + 6;
        if (g_tsd_mode == 2 && g_timed_deadline > 0) {
            long left = g_timed_deadline - (long)time(NULL);
            if (left < 0) left = 0;
            snprintf(line, sizeof(line), "ON %s %02d:%02d 关机 · 剩余 %02ld:%02ld:%02ld 点按",
                     g_tsd_repeat ? "每天" : "单次",
                     g_tsd_at / 100, g_tsd_at % 100, left / 3600, (left % 3600) / 60, left % 60);
        } else if (g_timed_min > 0 && g_timed_deadline > 0) {
            long left = g_timed_deadline - (long)time(NULL);
            if (left < 0) left = 0;
            snprintf(line, sizeof(line), "ON %d分钟档 · 剩余 %02ld:%02ld:%02ld 点按",
                     g_timed_min, left / 3600, (left % 3600) / 60, left % 60);
        } else {
            snprintf(line, sizeof(line), "OFF 点按设置相对时长或指定时间点");
        }
        settings_modal_row(mx, 280, mw, 68, 6, "定时关机", line, g_tsd_mode != 0);

        g_set_tpo_x0 = mx - 6; g_set_tpo_y0 = 360 - 6;
        g_set_tpo_x1 = mx + mw + 6; g_set_tpo_y1 = 360 + 68 + 6;
        if (g_tpo_enabled && g_tpo_at > 0) {
            snprintf(line, sizeof(line), "ON %s %02d:%02d 开机 · 点按修改",
                     g_tpo_repeat ? "每天" : "单次",
                     g_tpo_at / 100, g_tpo_at % 100);
        } else {
            snprintf(line, sizeof(line), "OFF 点按设置开机时间");
        }
        settings_modal_row(mx, 360, mw, 68, 4, "定时开机", line, g_tpo_enabled != 0);
    }
}

/* T5.64 第三层定时关机设置：选项按钮（sel=1 强调色淡底 + 强调描边）
 * T5.65 修复：热区写入 rx 指向的数组，定时关机用 g_tsd_rx、定时开机用 g_tsp_rx，
 * 避免定时开机按钮热区误写入 g_tsd_rx 导致全部按钮不可点。 */
static void tsd_btn_rx(int *rx, int x, int y, int w, int h, const char *label, int sel)
{
    uint16_t fill = sel ? (ov_dark() ? 0x0A4A : 0xDCEF) : g_pal.topbar;
    settings_card(x, y, w, h, fill, sel ? g_pal.accent : g_pal.edge);
    dash_text_center(x + w / 2, y + (h - DASH_SMALL_H) / 2,
                     label, sel ? ov_title() : g_pal.ink, 0);
    rx[0] = x - 4; rx[1] = y - 4;
    rx[2] = x + w + 4; rx[3] = y + h + 4;
}

static void tsd_btn(int idx, int x, int y, int w, int h, const char *label, int sel)
{
    tsd_btn_rx(g_tsd_rx[idx], x, y, w, h, label, sel);
}

/* T5.66: 准备第三层底图（二级电源弹窗 + 二次暗化）。
 * 从电源弹窗切入第三层时直接复用当前可见页（已是正确底图，且抬手无按下高亮），
 * 省去重绘一级目录/6 个图标/全部文字；编辑时命中缓存只需一次 768KB memcpy。 */
static void settings_tier3_bg_prepare(void)
{
    if (!g_fb) return;
    if (!g_tier3_bg) g_tier3_bg = (uint16_t *)malloc(FB_BYTES);
    if (g_tier3_bg_valid && g_tier3_bg) {
        memcpy(g_fb, g_tier3_bg, FB_BYTES);
        return;
    }
    int fast = g_tier3_bg_fast;
    g_tier3_bg_fast = 0;
    if (fast && g_tier3_bg) {
        int fd = open("/dev/fb0", O_RDONLY);
        if (fd >= 0) {
            unsigned int vi[40];
            memset(vi, 0, sizeof(vi));
            int cur_page = 0;
            if (ioctl(fd, FB_GET_VSCREENINFO_IOCTL, vi) == 0 &&
                vi[5] >= (unsigned int)FB_PHYS_H) cur_page = 1;
            void *vis = mmap(NULL, FB_BYTES * 2, PROT_READ, MAP_SHARED, fd, 0);
            if (vis != MAP_FAILED) {
                memcpy(g_fb, (char *)vis + cur_page * FB_BYTES, FB_BYTES);
                munmap(vis, FB_BYTES * 2);
                close(fd);
                settings_dim_region(0, UI_H, ov_dark() ? 150 : 90);
                memcpy(g_tier3_bg, g_fb, FB_BYTES);
                g_tier3_bg_valid = 1;
                return;
            }
            close(fd);
        }
    }
    settings_modal_draw(SET_CAT_POWER); /* 兜底：完整重绘电源弹窗作暗化底图 */
    settings_dim_region(0, UI_H, ov_dark() ? 150 : 90);
    if (g_tier3_bg) memcpy(g_tier3_bg, g_fb, FB_BYTES);
    g_tier3_bg_valid = 1;
}

/* T5.64 第三层弹窗：定时关机（关闭 / 相对时长 / 指定时间点 HH:MM + 一次性|每日重复） */
static void settings_tsd_draw(void)
{
    for (int i = 0; i < TSD_R_COUNT; i++) g_tsd_rx[i][2] = 0; /* 清除上一模式残留热区 */
    settings_tier3_bg_prepare();
    fb_round_rect(50, 56, 700, 396, 20, g_pal.edge);
    fb_round_rect(51, 57, 698, 394, 19, g_pal.card);
    fb_rect(66, 112, 668, 1, g_pal.edge);
    dash_blit_rgba(g_dash_set_icons[6], DASH_SET_ICON_SZ, DASH_SET_ICON_SZ, 70, 62);
    dash_text(132, 74, "定时关机", ov_title(), 0);
    g_overlay_back_x0 = g_overlay_back_x1 = 0;
    overlay_back_btn(596, 62, 116, 44, "返回",
                     &g_overlay_back_x0, &g_overlay_back_y0,
                     &g_overlay_back_x1, &g_overlay_back_y1);

    /* 模式三选一 */
    tsd_btn(TSD_R_OFF, 74, 128, 208, 52, "关闭", g_tsd_mode == 0);
    tsd_btn(TSD_R_DUR, 298, 128, 208, 52, "相对时长", g_tsd_mode == 1);
    tsd_btn(TSD_R_AT,  522, 128, 208, 52, "指定时间点", g_tsd_mode == 2);

    if (g_tsd_mode == 0) {
        dash_tiny_center(400, 230, "定时关机已关闭 · 请选择上方模式", g_pal.muted);
    } else if (g_tsd_mode == 1) {
        dash_tiny_center(400, 198, "相对时长（当前档位高亮，点按立即生效）", g_pal.muted);
        static const int mins[4] = {15, 30, 45, 60};
        for (int i = 0; i < 4; i++) {
            char lab[24];
            snprintf(lab, sizeof(lab), "%d 分钟", mins[i]);
            tsd_btn(TSD_R_M15 + i, 74 + i * 172, 232, 156, 60, lab,
                    g_timed_min == mins[i]);
        }
        dash_tiny_center(400, 330, "到期前 30 秒提示 · 倒计时持久化，重启仍有效", g_pal.muted);
    } else {
        /* 时 / 分 步进器 */
        static const int hx[2] = {74, 426};
        static const char *hl[2] = {"时", "分"};
        for (int i = 0; i < 2; i++) {
            settings_card(hx[i], 196, 300, 92, g_pal.card, g_pal.edge);
            dash_tiny_center(hx[i] + 150, 202, hl[i], g_pal.muted);
            settings_step_button(hx[i] + 20, 232, 64, 44, "-",
                                 &g_tsd_rx[TSD_R_HM + i * 2][0],
                                 &g_tsd_rx[TSD_R_HM + i * 2][1],
                                 &g_tsd_rx[TSD_R_HM + i * 2][2],
                                 &g_tsd_rx[TSD_R_HM + i * 2][3]);
            char num[8];
            snprintf(num, sizeof(num), "%02d", i == 0 ? g_tsd_edit_h : g_tsd_edit_m);
            dash_big_center(hx[i] + 150, 238, num, g_pal.ink, 0);
            settings_step_button(hx[i] + 216, 232, 64, 44, "+",
                                 &g_tsd_rx[TSD_R_HP + i * 2][0],
                                 &g_tsd_rx[TSD_R_HP + i * 2][1],
                                 &g_tsd_rx[TSD_R_HP + i * 2][2],
                                 &g_tsd_rx[TSD_R_HP + i * 2][3]);
        }
        tsd_btn(TSD_R_ONCE,  74, 304, 320, 46, "一次性", !g_tsd_edit_repeat);
        tsd_btn(TSD_R_DAILY, 416, 304, 320, 46, "每日重复", g_tsd_edit_repeat != 0);

        /* 预览：今天或明天、距关机时长 */
        time_t now = time(NULL);
        struct tm tm;
        localtime_r(&now, &tm);
        int cur_min = tm.tm_hour * 60 + tm.tm_min;
        int tgt_min = g_tsd_edit_h * 60 + g_tsd_edit_m;
        int is_today = (cur_min < tgt_min);
        /* 统一按秒计算，避免把 tm_sec(0..59) 当作分钟扣减造成预览跳变 */
        long left = (long)((is_today ? 0 : 1440) + (tgt_min - cur_min)) * 60 - tm.tm_sec;
        if (left < 0) left = 0;
        char preview[96];
        snprintf(preview, sizeof(preview), "%s %02d:%02d 关机 · 约 %ld 小时 %02ld 分后",
                 g_tsd_edit_repeat ? "每天" : (is_today ? "今天" : "明天"),
                 g_tsd_edit_h, g_tsd_edit_m, left / 3600, (left % 3600) / 60);
        dash_tiny_center(400, 366, preview, g_pal.muted);
        tsd_btn(TSD_R_SAVE, 290, 398, 220, 44, "保存定时关机", 1);
    }
}

static void settings_tsd_tap(int x, int y)
{
    if (x < 50 || x > 750 || y < 56 || y > 452 ||
        (g_overlay_back_x0 && x >= g_overlay_back_x0 && x <= g_overlay_back_x1 &&
         y >= g_overlay_back_y0 && y <= g_overlay_back_y1)) {
        settings_back_one_level("tsd back");
        return;
    }
    for (int i = 0; i < TSD_R_COUNT; i++) {
        if (!(g_tsd_rx[i][2] > 0)) continue;
        if (x < g_tsd_rx[i][0] || x > g_tsd_rx[i][2] ||
            y < g_tsd_rx[i][1] || y > g_tsd_rx[i][3]) continue;
        if (i == TSD_R_OFF) {
            settings_set_timed_shutdown(0);
        } else if (i == TSD_R_DUR) {
            if (g_tsd_mode != 1) settings_set_timed_shutdown(15);
        } else if (i == TSD_R_AT) {
            if (g_tsd_mode != 2) {
                settings_set_timed_at(g_tsd_edit_h * 100 + g_tsd_edit_m, g_tsd_edit_repeat);
            }
        } else if (i >= TSD_R_M15 && i <= TSD_R_M60) {
            settings_set_timed_shutdown((i - TSD_R_M15 + 1) * 15);
        } else if (i == TSD_R_HM) {
            g_tsd_edit_h = (g_tsd_edit_h + 23) % 24; g_tap_dirty = 1;
        } else if (i == TSD_R_HP) {
            g_tsd_edit_h = (g_tsd_edit_h + 1) % 24; g_tap_dirty = 1;
        } else if (i == TSD_R_MM) {
            g_tsd_edit_m = (g_tsd_edit_m + 59) % 60; g_tap_dirty = 1;
        } else if (i == TSD_R_MP) {
            g_tsd_edit_m = (g_tsd_edit_m + 1) % 60; g_tap_dirty = 1;
        } else if (i == TSD_R_ONCE) {
            g_tsd_edit_repeat = 0; g_tap_dirty = 1;
        } else if (i == TSD_R_DAILY) {
            g_tsd_edit_repeat = 1; g_tap_dirty = 1;
        } else if (i == TSD_R_SAVE) {
            settings_set_timed_at(g_tsd_edit_h * 100 + g_tsd_edit_m, g_tsd_edit_repeat);
            settings_back_one_level("tsd saved");
        }
        return;
    }
}

/* T5.65 第三层定时开机设置弹窗 */
static void settings_tsp_draw(void)
{
    for (int i = 0; i < TSP_R_COUNT; i++) g_tsp_rx[i][2] = 0;
    settings_tier3_bg_prepare();
    fb_round_rect(50, 56, 700, 396, 20, g_pal.edge);
    fb_round_rect(51, 57, 698, 394, 19, g_pal.card);
    fb_rect(66, 112, 668, 1, g_pal.edge);
    dash_blit_rgba(g_dash_set_icons[6], DASH_SET_ICON_SZ, DASH_SET_ICON_SZ, 70, 62);
    dash_text(132, 74, "定时开机", ov_title(), 0);
    g_overlay_back_x0 = g_overlay_back_x1 = 0;
    overlay_back_btn(596, 62, 116, 44, "返回",
                     &g_overlay_back_x0, &g_overlay_back_y0,
                     &g_overlay_back_x1, &g_overlay_back_y1);

    tsd_btn_rx(g_tsp_rx[TSP_R_OFF], 74, 128, 320, 52, "关闭", !g_tsp_edit_open);
    tsd_btn_rx(g_tsp_rx[TSP_R_AT],  406, 128, 320, 52, "指定时间点", g_tsp_edit_open != 0);
    if (!g_tsp_edit_open) {
        dash_tiny_center(400, 230, "定时开机已关闭 · 请选择指定时间点", g_pal.muted);
        dash_tiny_center(400, 268, "与原厂语音闹钟共用 RTC alarm，以本设置为准", g_pal.muted);
    } else {
        static const int hx[2] = {74, 426};
        static const char *hl[2] = {"时", "分"};
        for (int i = 0; i < 2; i++) {
            settings_card(hx[i], 196, 300, 92, g_pal.card, g_pal.edge);
            dash_tiny_center(hx[i] + 150, 202, hl[i], g_pal.muted);
            settings_step_button(hx[i] + 20, 232, 64, 44, "-",
                                 &g_tsp_rx[TSP_R_HM + i * 2][0],
                                 &g_tsp_rx[TSP_R_HM + i * 2][1],
                                 &g_tsp_rx[TSP_R_HM + i * 2][2],
                                 &g_tsp_rx[TSP_R_HM + i * 2][3]);
            char num[8];
            snprintf(num, sizeof(num), "%02d", i == 0 ? g_tsp_edit_h : g_tsp_edit_m);
            dash_big_center(hx[i] + 150, 238, num, g_pal.ink, 0);
            settings_step_button(hx[i] + 216, 232, 64, 44, "+",
                                 &g_tsp_rx[TSP_R_HP + i * 2][0],
                                 &g_tsp_rx[TSP_R_HP + i * 2][1],
                                 &g_tsp_rx[TSP_R_HP + i * 2][2],
                                 &g_tsp_rx[TSP_R_HP + i * 2][3]);
        }
        tsd_btn_rx(g_tsp_rx[TSP_R_ONCE],  74, 304, 320, 46, "一次性", !g_tsp_edit_repeat);
        tsd_btn_rx(g_tsp_rx[TSP_R_DAILY], 416, 304, 320, 46, "每日重复", g_tsp_edit_repeat != 0);

        time_t now = time(NULL);
        struct tm tm;
        localtime_r(&now, &tm);
        int cur_min = tm.tm_hour * 60 + tm.tm_min;
        int tgt_min = g_tsp_edit_h * 60 + g_tsp_edit_m;
        int is_today = (cur_min < tgt_min);
        long left = (long)((is_today ? 0 : 1440) + (tgt_min - cur_min)) * 60 - tm.tm_sec;
        if (left < 0) left = 0;
        char preview[96];
        snprintf(preview, sizeof(preview), "%s %02d:%02d 开机 · 约 %ld 小时 %02ld 分后",
                 g_tsp_edit_repeat ? "每天" : (is_today ? "今天" : "明天"),
                 g_tsp_edit_h, g_tsp_edit_m, left / 3600, (left % 3600) / 60);
        dash_tiny_center(400, 366, preview, g_pal.muted);
        tsd_btn_rx(g_tsp_rx[TSP_R_SAVE], 290, 398, 220, 44, "保存定时开机", 1);
    }
}

static void settings_tsp_tap(int x, int y)
{
    if (x < 50 || x > 750 || y < 56 || y > 452 ||
        (g_overlay_back_x0 && x >= g_overlay_back_x0 && x <= g_overlay_back_x1 &&
         y >= g_overlay_back_y0 && y <= g_overlay_back_y1)) {
        settings_back_one_level("tsp back");
        return;
    }
    for (int i = 0; i < TSP_R_COUNT; i++) {
        if (!(g_tsp_rx[i][2] > 0)) continue;
        if (x < g_tsp_rx[i][0] || x > g_tsp_rx[i][2] ||
            y < g_tsp_rx[i][1] || y > g_tsp_rx[i][3]) continue;
        if (i == TSP_R_OFF) {
            g_tsp_edit_open = 0;
            settings_set_timed_poweron(0, 0);
        } else if (i == TSP_R_AT) {
            g_tsp_edit_open = 1;
            g_tap_dirty = 1;
        } else if (i == TSP_R_HM) {
            g_tsp_edit_h = (g_tsp_edit_h + 23) % 24; g_tap_dirty = 1;
        } else if (i == TSP_R_HP) {
            g_tsp_edit_h = (g_tsp_edit_h + 1) % 24; g_tap_dirty = 1;
        } else if (i == TSP_R_MM) {
            g_tsp_edit_m = (g_tsp_edit_m + 59) % 60; g_tap_dirty = 1;
        } else if (i == TSP_R_MP) {
            g_tsp_edit_m = (g_tsp_edit_m + 1) % 60; g_tap_dirty = 1;
        } else if (i == TSP_R_ONCE) {
            g_tsp_edit_repeat = 0; g_tap_dirty = 1;
        } else if (i == TSP_R_DAILY) {
            g_tsp_edit_repeat = 1; g_tap_dirty = 1;
        } else if (i == TSP_R_SAVE) {
            settings_set_timed_poweron(g_tsp_edit_h * 100 + g_tsp_edit_m, g_tsp_edit_repeat);
            settings_back_one_level("tsp saved");
        }
        return;
    }
}

/* 设置中心统一绘制分发 */
static void settings_draw(void)
{
    if (g_settings_cat == SET_CAT_HOME) { settings_home_draw(1); return; }
    if (g_settings_cat == SET_CAT_TSD) { settings_tsd_draw(); return; }
    if (g_settings_cat == SET_CAT_TSP) { settings_tsp_draw(); return; }
    if (g_settings_cat == SET_CAT_DISPLAY || g_settings_cat == SET_CAT_LIGHT_VOICE ||
        g_settings_cat == SET_CAT_POWER) { settings_modal_draw(g_settings_cat); return; }
}

/* T5.63 统一返回：二级弹窗 → 一级目录（不直接回主屏） */
static void settings_back_to_home(const char *why)
{
    g_settings_cat = SET_CAT_HOME;
    g_settings_active = 1;
    g_time_edit_active = 0;
    g_about_active = 0;
    g_native_dialog_active = 1;
    g_settings_until_ms = mono_ms() + SETTINGS_MS;
    g_settings_back_ms = mono_ms();
    g_overlay_back_x0 = g_overlay_back_x1 = 0;
    g_tap_dirty = 1;
    wifi_dlg_collect(); /* 刷新一级目录网络卡摘要 */
    LOG_I("settings -> home (%s)", why);
}

/* T5.64/65 逐级返回：第三层定时关机/定时开机 → 电源弹窗；其余 → 一级目录 */
static void settings_back_one_level(const char *why)
{
    if (g_settings_cat == SET_CAT_TSD || g_settings_cat == SET_CAT_TSP) {
        g_settings_cat = SET_CAT_POWER;
        g_settings_active = 1;
        g_native_dialog_active = 1;
        g_settings_until_ms = mono_ms() + SETTINGS_MS;
        g_settings_back_ms = mono_ms();
        g_overlay_back_x0 = g_overlay_back_x1 = 0;
        g_tap_dirty = 1;
        LOG_I("settings tsd -> power (%s)", why);
        return;
    }
    settings_back_to_home(why);
}

/* T5.63 统一分类入口：由一级目录进入任意二级 */
static void settings_cat_open(int cat)
{
    g_settings_back_ms = mono_ms();
    g_settings_until_ms = mono_ms() + SETTINGS_MS;
    g_settings_cat = cat;
    g_tap_dirty = 1;
    if (cat == SET_CAT_NETWORK) {
        if (g_wifi_ctl_busy) { g_settings_cat = SET_CAT_HOME; return; }
        g_settings_active = 0;
        g_settings_until_ms = 0;
        g_native_dialog_active = 1;
        g_wifi_from_settings = 1;
        wifi_dlg_open();
        LOG_I("settings -> network");
    } else if (cat == SET_CAT_TIME) {
        time_page_open();
        LOG_I("settings -> time");
    } else if (cat == SET_CAT_ABOUT) {
        about_page_open();
        LOG_I("settings -> about");
    } else {
        g_settings_active = 1;
        g_native_dialog_active = 1;
        settings_led_poll(); /* 进入弹窗前同步权威态 */
        settings_tier3_bg_invalidate(); /* T5.66: 每次进入三级页重建底图 */
        if (cat == SET_CAT_TSD || cat == SET_CAT_TSP) g_tier3_bg_fast = 1;
        if (cat == SET_CAT_TSD) {
            g_tsd_edit_h = g_tsd_at ? g_tsd_at / 100 : 22;
            g_tsd_edit_m = g_tsd_at ? g_tsd_at % 100 : 15;
            g_tsd_edit_repeat = g_tsd_repeat;
        } else if (cat == SET_CAT_TSP) {
            g_tsp_edit_open = g_tpo_enabled;
            g_tsp_edit_h = g_tpo_at ? g_tpo_at / 100 : 7;
            g_tsp_edit_m = g_tpo_at ? g_tpo_at % 100 : 0;
            g_tsp_edit_repeat = g_tpo_repeat;
        }
        LOG_I("settings -> modal cat=%d", cat);
    }
}

/* 二级模态弹窗点击（浮层外遮罩 / 右上返回 → 回一级目录） */
static void settings_modal_tap(int x, int y)
{
    if (x < g_modal_x0 || x > g_modal_x1 || y < g_modal_y0 || y > g_modal_y1 ||
        (g_overlay_back_x0 && x >= g_overlay_back_x0 && x <= g_overlay_back_x1 &&
         y >= g_overlay_back_y0 && y <= g_overlay_back_y1)) {
        settings_back_one_level("modal back");
        return;
    }
    if (g_settings_cat == SET_CAT_POWER) {
        if (x >= g_set_lowbat_x0 && x <= g_set_lowbat_x1 &&
            y >= g_set_lowbat_y0 && y <= g_set_lowbat_y1) {
            settings_toggle_low_bat();
            return;
        }
        /* T5.64: 定时关机整卡进入第三层（相对时长 / 指定时间点） */
        if (x >= g_set_timed_x0 && x <= g_set_timed_x1 &&
            y >= g_set_timed_y0 && y <= g_set_timed_y1) {
            settings_cat_open(SET_CAT_TSD);
            return;
        }
        /* T5.65: 定时开机整卡进入第三层（指定时间点） */
        if (x >= g_set_tpo_x0 && x <= g_set_tpo_x1 &&
            y >= g_set_tpo_y0 && y <= g_set_tpo_y1) {
            settings_cat_open(SET_CAT_TSP);
            return;
        }
        return;
    }
    if (g_settings_cat == SET_CAT_LIGHT_VOICE) {
        if (x >= g_set_led_x0 && x <= g_set_led_x1 &&
            y >= g_set_led_y0 && y <= g_set_led_y1) { settings_toggle_led(); return; }
        if (x >= g_set_led_night_x0 && x <= g_set_led_night_x1 &&
            y >= g_set_led_night_y0 && y <= g_set_led_night_y1) { settings_toggle_led_night(); return; }
        if (x >= g_set_wakeup_x0 && x <= g_set_wakeup_x1 &&
            y >= g_set_wakeup_y0 && y <= g_set_wakeup_y1) {
            settings_toggle_voice_wakeup(); g_tap_dirty = 1; return;
        }
        return;
    }
    if (g_settings_cat == SET_CAT_DISPLAY) {
        if (x >= g_set_theme_x0 && x <= g_set_theme_x1 &&
            y >= g_set_theme_y0 && y <= g_set_theme_y1) { settings_toggle_theme(); return; }
        if (x >= g_set_vol_minus_x0 && x <= g_set_vol_minus_x1 &&
            y >= g_set_vol_minus_y0 && y <= g_set_vol_minus_y1) {
            if (g_set_vol < 0) g_set_vol = settings_read_volume();
            settings_set_volume((g_set_vol < 0 ? 16 : g_set_vol) - 4); return;
        }
        if (x >= g_set_vol_plus_x0 && x <= g_set_vol_plus_x1 &&
            y >= g_set_vol_plus_y0 && y <= g_set_vol_plus_y1) {
            if (g_set_vol < 0) g_set_vol = settings_read_volume();
            settings_set_volume((g_set_vol < 0 ? 16 : g_set_vol) + 4); return;
        }
        if (x >= g_set_bl_minus_x0 && x <= g_set_bl_minus_x1 &&
            y >= g_set_bl_minus_y0 && y <= g_set_bl_minus_y1) {
            if (g_set_bl < 0) g_set_bl = bl_get();
            settings_set_brightness((g_set_bl < 0 ? 200 : g_set_bl) - 40); return;
        }
        if (x >= g_set_bl_plus_x0 && x <= g_set_bl_plus_x1 &&
            y >= g_set_bl_plus_y0 && y <= g_set_bl_plus_y1) {
            if (g_set_bl < 0) g_set_bl = bl_get();
            settings_set_brightness((g_set_bl < 0 ? 200 : g_set_bl) + 40); return;
        }
    }
}

/* 一级目录点击：返回主屏，或进入 6 个分类弹窗 */
static void settings_home_tap(int x, int y)
{
    if ((x >= g_set_back_x0 && x <= g_set_back_x1 && y >= g_set_back_y0 && y <= g_set_back_y1) ||
        (g_overlay_back_x0 && x >= g_overlay_back_x0 && x <= g_overlay_back_x1 &&
         y >= g_overlay_back_y0 && y <= g_overlay_back_y1)) {
        settings_close("back"); return;
    }
    static const int cats[6] = {
        SET_CAT_NETWORK, SET_CAT_DISPLAY, SET_CAT_LIGHT_VOICE,
        SET_CAT_POWER, SET_CAT_TIME, SET_CAT_ABOUT
    };
    for (int i = 0; i < 6; i++) {
        if (x >= g_shome_x0[i] && x <= g_shome_x1[i] &&
            y >= g_shome_y0[i] && y <= g_shome_y1[i]) {
            settings_cat_open(cats[i]);
            return;
        }
    }
}

/* 设置中心点击分发 */
static void settings_tap(int x, int y)
{
    if (!g_settings_active) return;
    g_settings_until_ms = mono_ms() + SETTINGS_MS; /* 有操作就续期 */
    if (g_settings_cat == SET_CAT_HOME) { settings_home_tap(x, y); return; }
    if (g_settings_cat == SET_CAT_TSD) { settings_tsd_tap(x, y); return; }
    if (g_settings_cat == SET_CAT_TSP) { settings_tsp_tap(x, y); return; }
    settings_modal_tap(x, y);
}

/* ---- T5.48 关于本机版本弹窗：完整版本串独立展示，避免设置卡片内超框 ---- */
static void about_page_open(void)
{
    if (!g_settings_active) return;
    g_settings_active = 0;
    g_native_dialog_active = 1;
    g_about_active = 1;
    g_tap_dirty = 1;
    LOG_I("about page opened");
}

static void about_page_close(const char *why)
{
    if (!g_about_active) return;
    g_about_active = 0;
    settings_back_to_home(why);
    LOG_I("about page close (%s)", why);
}

static void about_page_draw(void)
{
    const uint16_t CARD = g_pal.card, EDGE = g_pal.edge;
    const uint16_t INK = g_pal.ink, MUTED = g_pal.muted, ACCENT = g_pal.accent;
    overlay_bg_init(OVERLAY_BG_SETTINGS);
    overlay_topbar("关于本机", 5);
    g_about_btn_x0 = 0; g_about_btn_y0 = 0; g_about_btn_x1 = 140; g_about_btn_y1 = 76;
    overlay_back_btn(660, 12, 116, 48, "返回",
                     &g_overlay_back_x0, &g_overlay_back_y0,
                     &g_overlay_back_x1, &g_overlay_back_y1);

    char line[128];
    char vlab[80] = {0}, vv[80] = {0};
    if (read_trim("/var/upgrade/.launcher_version", vlab, sizeof(vlab)) <= 0) snprintf(vlab, sizeof(vlab), "?");
    if (read_trim("/var/upgrade/.xiaozhi_version", vv, sizeof(vv)) <= 0) snprintf(vv, sizeof(vv), "?");

    settings_card(24, 96, 752, 124, CARD, EDGE);
    dash_text(48, 110, "版本信息", ACCENT, 0);
    snprintf(line, sizeof(line), "launcher %s", vlab);
    dash_tiny_text(48, 148, line, INK);
    snprintf(line, sizeof(line), "sair     %s", vv);
    dash_tiny_text(48, 178, line, INK);

    char cap[16] = {0}, st[32] = {0};
    if (read_trim("/sys/class/power_supply/battery/capacity", cap, sizeof(cap)) <= 0) snprintf(cap, sizeof(cap), "?");
    if (read_trim("/sys/class/power_supply/battery/status", st, sizeof(st)) <= 0) st[0] = 0;
    const char *st_cn = strcmp(st, "Charging") == 0 ? "充电中" :
                        (strcmp(st, "Full") == 0 ? "已充满" : "放电中");
    settings_card(24, 236, 752, 116, CARD, EDGE);
    dash_text(48, 250, "设备信息", ACCENT, 0);
    snprintf(line, sizeof(line), "IP %s  电量 %s%% %s", g_wifi_dlg_ip[0] ? g_wifi_dlg_ip : "--", cap, st_cn);
    dash_tiny_text(48, 288, line, INK);
    time_t tnow = time(NULL);
    struct tm tmv;
    localtime_r(&tnow, &tmv);
    snprintf(line, sizeof(line), "时间 %04d-%02d-%02d %02d:%02d:%02d",
             tmv.tm_year + 1900, tmv.tm_mon + 1, tmv.tm_mday,
             tmv.tm_hour, tmv.tm_min, tmv.tm_sec);
    dash_tiny_text(48, 318, line, MUTED);

    overlay_btn(40, 396, 720, 52, "点按返回", ACCENT, ov_white());
    g_about_btn_x0 = 32; g_about_btn_y0 = 390; g_about_btn_x1 = 768; g_about_btn_y1 = 462;
}

static void about_page_tap(int x, int y)
{
    if (!g_about_active) return;
    (void)x; (void)y;
    about_page_close("tap");
}

/* ---- T5.34 日期与时间子页：年/月/日/时/分步进 + 手动保存 + 同步互联网时间 ---- */
static int time_days_in_month(int y, int m)
{
    static const int dm[12] = {31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31};
    if (m < 1 || m > 12) return 31;
    if (m == 2 && ((y % 4 == 0 && y % 100 != 0) || (y % 400 == 0))) return 29;
    return dm[m - 1];
}

static void time_page_open(void)
{
    g_settings_active = 0;
    g_settings_until_ms = 0;
    g_native_dialog_active = 1;
    g_time_edit_active = 1;
    time_t now = time(NULL);
    localtime_r(&now, &g_time_edit_tm);
    snprintf(g_time_edit_msg, sizeof(g_time_edit_msg), "手动设置 或 同步互联网时间");
    g_tap_dirty = 1;
    LOG_I("time page opened %04d-%02d-%02d %02d:%02d",
           g_time_edit_tm.tm_year + 1900, g_time_edit_tm.tm_mon + 1,
           g_time_edit_tm.tm_mday, g_time_edit_tm.tm_hour, g_time_edit_tm.tm_min);
}

static void time_page_close(const char *why)
{
    g_time_edit_active = 0;
    settings_back_to_home(why);
    LOG_I("time page close (%s)", why);
}

static void time_page_draw(void)
{
    overlay_bg_init(OVERLAY_BG_SETTINGS);
    overlay_topbar("日期与时间", -1);
    g_tp_back_x0 = 0; g_tp_back_y0 = 0; g_tp_back_x1 = 140; g_tp_back_y1 = 76;
    overlay_back_btn(660, 12, 116, 48, "返回",
                     &g_overlay_back_x0, &g_overlay_back_y0,
                     &g_overlay_back_x1, &g_overlay_back_y1);

    const uint16_t CARD = g_pal.card, EDGE = g_pal.edge;
    const uint16_t INK = g_pal.ink, MUTED = g_pal.muted, ACCENT = g_pal.accent;
    char line[96];

    /* 状态提示条：对时结果 / 保存结果 */
    settings_card(24, 88, 752, 44, CARD, EDGE);
    dash_tiny_center(400, 102, g_time_edit_msg, MUTED);

    /* 当前编辑时间预览（北京时间） */
    snprintf(line, sizeof(line), "%04d-%02d-%02d  %02d:%02d",
             g_time_edit_tm.tm_year + 1900, g_time_edit_tm.tm_mon + 1,
             g_time_edit_tm.tm_mday, g_time_edit_tm.tm_hour, g_time_edit_tm.tm_min);
    settings_card(24, 142, 752, 54, CARD, EDGE);
    dash_text_center(400, 159, line, ov_title(), 0);

    /* 5 列步进：年 月 日 时 分 */
    static const char *labels[5] = {"年", "月", "日", "时", "分"};
    int vals[5] = {
        g_time_edit_tm.tm_year + 1900, g_time_edit_tm.tm_mon + 1,
        g_time_edit_tm.tm_mday, g_time_edit_tm.tm_hour, g_time_edit_tm.tm_min
    };
    for (int i = 0; i < 5; i++) {
        int cx = 24 + i * 152;
        settings_card(cx, 208, 144, 176, CARD, EDGE);
        dash_text_center(cx + 72, 218, labels[i], MUTED, 0);
        settings_step_button(cx + 40, 248, 64, 44, "+",
                             &g_tp_plus_x0[i], &g_tp_plus_y0[i],
                             &g_tp_plus_x1[i], &g_tp_plus_y1[i]);
        if (i == 0) snprintf(line, sizeof(line), "%04d", vals[i]);
        else snprintf(line, sizeof(line), "%02d", vals[i]);
        dash_text_center(cx + 72, 306, line, INK, 0);
        settings_step_button(cx + 40, 336, 64, 44, "-",
                             &g_tp_minus_x0[i], &g_tp_minus_y0[i],
                             &g_tp_minus_x1[i], &g_tp_minus_y1[i]);
    }

    overlay_btn(40, 404, 340, 52, g_time_sync_busy ? "同步中..." : "同步网络时间",
                ACCENT, ov_white());
    g_tp_sync_x0 = 32; g_tp_sync_y0 = 398; g_tp_sync_x1 = 388; g_tp_sync_y1 = 462;
    overlay_btn(420, 404, 340, 52, "保存设置", EDGE, ov_title());
    g_tp_save_x0 = 412; g_tp_save_y0 = 398; g_tp_save_x1 = 768; g_tp_save_y1 = 462;
}

static void time_page_tap(int x, int y)
{
    if (!g_time_edit_active) return;
    g_tap_dirty = 1;
    if ((x >= g_tp_back_x0 && x <= g_tp_back_x1 && y >= g_tp_back_y0 && y <= g_tp_back_y1) ||
        (g_overlay_back_x0 && x >= g_overlay_back_x0 && x <= g_overlay_back_x1 &&
         y >= g_overlay_back_y0 && y <= g_overlay_back_y1)) {
        time_page_close("back");
        return;
    }
    for (int i = 0; i < 5; i++) {
        int step = 0;
        if (x >= g_tp_plus_x0[i] && x <= g_tp_plus_x1[i] &&
            y >= g_tp_plus_y0[i] && y <= g_tp_plus_y1[i]) step = 1;
        else if (x >= g_tp_minus_x0[i] && x <= g_tp_minus_x1[i] &&
                 y >= g_tp_minus_y0[i] && y <= g_tp_minus_y1[i]) step = -1;
        if (!step) continue;
        int vals[5] = {
            g_time_edit_tm.tm_year + 1900, g_time_edit_tm.tm_mon + 1,
            g_time_edit_tm.tm_mday, g_time_edit_tm.tm_hour, g_time_edit_tm.tm_min
        };
        int mins[5] = {2020, 1, 1, 0, 0};
        int maxs[5] = {2099, 12, 31, 23, 59};
        vals[i] += step;
        if (vals[i] > maxs[i]) vals[i] = mins[i];
        if (vals[i] < mins[i]) vals[i] = maxs[i];
        if (i == 2) {
            int lim = time_days_in_month(vals[0], vals[1]);
            if (vals[2] > lim) vals[2] = lim;
        }
        g_time_edit_tm.tm_year = vals[0] - 1900;
        g_time_edit_tm.tm_mon  = vals[1] - 1;
        g_time_edit_tm.tm_mday = vals[2];
        g_time_edit_tm.tm_hour = vals[3];
        g_time_edit_tm.tm_min  = vals[4];
        g_time_edit_tm.tm_sec  = 0;
        snprintf(g_time_edit_msg, sizeof(g_time_edit_msg), "请点保存设置");
        return;
    }
    if (x >= g_tp_sync_x0 && x <= g_tp_sync_x1 &&
        y >= g_tp_sync_y0 && y <= g_tp_sync_y1) {
        time_sync_start();
        snprintf(g_time_edit_msg, sizeof(g_time_edit_msg), "正在同步互联网时间");
        return;
    }
    if (x >= g_tp_save_x0 && x <= g_tp_save_x1 &&
        y >= g_tp_save_y0 && y <= g_tp_save_y1) {
        int yv = g_time_edit_tm.tm_year + 1900;
        int mv = g_time_edit_tm.tm_mon + 1;
        int dv = g_time_edit_tm.tm_mday;
        int lim = time_days_in_month(yv, mv);
        if (dv > lim) dv = lim;
        if (time_manual_apply(yv, mv, dv, g_time_edit_tm.tm_hour, g_time_edit_tm.tm_min) == 0) {
            snprintf(g_time_edit_msg, sizeof(g_time_edit_msg), "已保存 时间写入RTC");
            time_t now = time(NULL);
            localtime_r(&now, &g_time_edit_tm);
            LOG_I("time manual set %04d-%02d-%02d %02d:%02d",
                   yv, mv, dv, g_time_edit_tm.tm_hour, g_time_edit_tm.tm_min);
        } else {
            snprintf(g_time_edit_msg, sizeof(g_time_edit_msg), "保存失败 请重试");
        }
        return;
    }
}

#define WIFI_DLG_MS 30000
#define WIFI_DLG_AP_MAX 4
static uint64_t g_wifi_dlg_until_ms = 0;
/* ssid/ip 已在文件前部声明，供设置中心复用 */
static char g_wifi_dlg_aps[WIFI_DLG_AP_MAX][48];
static int g_wifi_dlg_nap = 0;

/* stub 字库仅 16px 且 fb_ascii 只支持 ASCII，SSID 的非 ASCII 字符用 '?' 代替 */
static void wifi_dlg_ascii(char *dst, int n, const char *src)
{
    int k = 0;
    while (*src && k < n - 1) {
        unsigned char c = (unsigned char)*src++;
        if (c == '\r' || c == '\n' || c == '\t') break;
        dst[k++] = (c >= 32 && c < 127) ? (char)c : '?';
    }
    dst[k] = 0;
}

/* ---- P3 控制层：wpa_cli 命令封装（搬 panel/wifi_setup.py，双层转义防注入）---- */
#define WPA_CLI "wpa_cli -i wlan0 -p /var/run/wpa_supplicant"

/* wpa_cli 层转义：双引号包裹，转义 \ 与 " */
static void wpa_quote(const char *src, char *dst, size_t dn)
{
    size_t k = 0;
    dst[k++] = '"';
    for (const unsigned char *p = (const unsigned char *)src; *p && k + 3 < dn; p++) {
        if (*p == '\\' || *p == '"') dst[k++] = '\\';
        dst[k++] = (char)*p;
    }
    if (k + 1 < dn) dst[k++] = '"';
    dst[k] = 0;
}

/* shell 层转义：单引号包裹，内部单引号用 '\'' 断开 */
static void sh_quote(const char *src, char *dst, size_t dn)
{
    size_t k = 0;
    dst[k++] = '\'';
    for (const unsigned char *p = (const unsigned char *)src; *p && k + 5 < dn; p++) {
        if (*p == '\'') {
            if (k + 5 < dn) { dst[k++] = '\''; dst[k++] = '\\'; dst[k++] = '\''; dst[k++] = '\''; }
        } else dst[k++] = (char)*p;
    }
    if (k + 1 < dn) dst[k++] = '\'';
    dst[k] = 0;
}

/* 执行 wpa_cli 子命令，把首行输出写入 out（可为 NULL），返回是否出现 FAIL */
static int wpa_cmd(const char *sub, char *out, size_t on)
{
    char cmd[512];
    snprintf(cmd, sizeof(cmd), "%s %s 2>/dev/null", WPA_CLI, sub);
    FILE *fp = popen(cmd, "r");
    if (!fp) return -1;
    char line[512] = "";
    if (fgets(line, sizeof(line), fp)) {
        char *nl = strchr(line, '\n'); if (nl) *nl = 0;
        nl = strchr(line, '\r'); if (nl) *nl = 0;
        if (out && on) snprintf(out, on, "%s", line);
    }
    int fail = !strncmp(line, "FAIL", 4);
    pclose(fp);
    return fail ? 1 : 0;
}

/* 读 status 的某个 key 到 out */
static void wpa_status_get(const char *key, char *out, size_t on)
{
    char line[256];
    out[0] = 0;
    FILE *fp = popen(WPA_CLI " status 2>/dev/null", "r");
    if (!fp) return;
    size_t kl = strlen(key);
    while (fgets(line, sizeof(line), fp)) {
        if (!strncmp(line, key, kl) && line[kl] == '=') {
            wifi_dlg_ascii(out, on, line + kl + 1);
            break;
        }
    }
    pclose(fp);
}

/* 写状态文件（单行全量重写），供 ui_thread 轮询 */
static void wifi_ctl_state(const char *line)
{
    int fd = open(WIFI_CTL_STATE, O_WRONLY | O_CREAT | O_TRUNC, 0644);
    if (fd < 0) return;
    (void)write(fd, line, strlen(line));
    close(fd);
}

/* 连接工作线程：不碰 framebuffer / 不碰 g_key_evt，只跑 wpa_cli + 状态文件 */
static void *wifi_connect_thread(void *arg)
{
    (void)arg;
    char ssid_q[160], pwd_q[160], cmd[512];
    char old_id[32] = "";
    int old_id_n = -1;
    char step[128];

    wpa_status_get("id", old_id, sizeof(old_id));
    if (old_id[0] && isdigit((unsigned char)old_id[0])) old_id_n = atoi(old_id);
    /* 备份配置 */
    snprintf(cmd, sizeof(cmd), "cp /tmp/wpa.cfg %s 2>/dev/null", WIFI_CFG_BAK);
    int backup_ok = (system(cmd) == 0);

    snprintf(step, sizeof(step), "CONNECT 1 配置网络"); wifi_ctl_state(step);

    char netid[32] = "";
    int new_created = 0;
    int switch_mode = (g_wifi_conn_mode == 1); /* 切换已保存：不重设密码 */
    if (switch_mode) {
        /* P5 切换已保存网络：直接用点选的 net id */
        snprintf(netid, sizeof(netid), "%s", g_wifi_conn_netid);
        if (!netid[0] || !isdigit((unsigned char)netid[0])) {
            wifi_ctl_state("FAIL 1 bad_netid");
            snprintf(g_wifi_ctl_result, sizeof(g_wifi_ctl_result), "FAIL");
            snprintf(g_wifi_ctl_msg, sizeof(g_wifi_ctl_msg), "无效网络 id");
            g_wifi_ctl_done_ms = mono_ms(); g_wifi_ctl_busy = 0;
            return NULL;
        }
    } else {
        /* 复用已保存网络 or 新建：先 list_networks 找同名 id */
        char lines[4096] = "";
        snprintf(cmd, sizeof(cmd), "%s list_networks 2>/dev/null", WPA_CLI);
        FILE *fp = popen(cmd, "r");
        if (fp) { size_t got = fread(lines, 1, sizeof(lines) - 1, fp); lines[got] = 0; pclose(fp); }
        char *save = NULL;
        for (char *ln = strtok_r(lines, "\n", &save); ln; ln = strtok_r(NULL, "\n", &save)) {
            char id[16], nm[64];
            if (sscanf(ln, "%15s\t%63[^\t]", id, nm) >= 2 && !strcmp(nm, g_wifi_target_ssid)) {
                snprintf(netid, sizeof(netid), "%s", id); break;
            }
        }
        if (!netid[0]) {
            if (wpa_cmd("add_network", netid, sizeof(netid)) != 0 || !isdigit((unsigned char)netid[0])) {
                snprintf(g_wifi_ctl_result, sizeof(g_wifi_ctl_result), "FAIL");
                snprintf(g_wifi_ctl_msg, sizeof(g_wifi_ctl_msg), "add_network 失败");
                wifi_ctl_state("FAIL 1 add_network");
                g_wifi_ctl_done_ms = mono_ms(); g_wifi_ctl_busy = 0;
                return NULL;
            }
            new_created = 1;
        }
    }

    snprintf(step, sizeof(step), "CONNECT 2 设置凭据"); wifi_ctl_state(step);
    int failed = 0;
    if (!switch_mode) {
        /* 正常连接/隐藏网络：设 ssid + psk + key_mgmt */
        wpa_quote(g_wifi_target_ssid, ssid_q, sizeof(ssid_q));
        wpa_quote(g_wifi_kb_buf, pwd_q, sizeof(pwd_q));
        char ssid_sq[200], pwd_sq[200];
        sh_quote(ssid_q, ssid_sq, sizeof(ssid_sq));
        sh_quote(pwd_q, pwd_sq, sizeof(pwd_sq));
        snprintf(cmd, sizeof(cmd), "set_network %s ssid %s", netid, ssid_sq);
        if (wpa_cmd(cmd, NULL, 0)) failed = 1;
        if (!failed) {
            snprintf(cmd, sizeof(cmd), "set_network %s psk %s", netid, pwd_sq);
            if (wpa_cmd(cmd, NULL, 0)) failed = 1;
        }
        if (!failed) {
            snprintf(cmd, sizeof(cmd), "set_network %s key_mgmt WPA-PSK", netid);
            if (wpa_cmd(cmd, NULL, 0)) failed = 1;
        }
        /* P5 隐藏网络：set_network <id> scan_ssid 1 */
        if (!failed && g_wifi_hidden_net) {
            char ssval[16] = "";
            snprintf(cmd, sizeof(cmd), "set_network %s scan_ssid 1", netid);
            if (wpa_cmd(cmd, NULL, 0)) failed = 1;
            snprintf(cmd, sizeof(cmd), "get_network %s scan_ssid", netid);
            wpa_cmd(cmd, ssval, sizeof(ssval));
            LOG_I("wifi hidden scan_ssid set: netid=%s val=%s", netid, ssval);
        }
    } /* switch_mode 跳过凭据设置，直接用已保存配置 */

    snprintf(step, sizeof(step), "CONNECT 3 选择网络"); wifi_ctl_state(step);
    if (!failed) {
        snprintf(cmd, sizeof(cmd), "select_network %s", netid);
        if (wpa_cmd(cmd, NULL, 0)) failed = 1;
    }
    if (!failed) {
        snprintf(cmd, sizeof(cmd), "enable_network %s", netid);
        if (wpa_cmd(cmd, NULL, 0)) failed = 1;
    }
    wpa_cmd("save_config", NULL, 0);

    /* 轮询 COMPLETED + IP，最多 20s */
    snprintf(step, sizeof(step), "CONNECT 4 等待连接"); wifi_ctl_state(step);
    char state[32] = "", ip[32] = "", got_id[32] = "";
    uint64_t deadline = mono_ms() + 20000;
    while (mono_ms() < deadline) {
        wpa_status_get("wpa_state", state, sizeof(state));
        wpa_status_get("ip_address", ip, sizeof(ip));
        wpa_status_get("id", got_id, sizeof(got_id));
        if (!strcmp(state, "COMPLETED") && ip[0] && !strcmp(got_id, netid)) break;
        if (!strcmp(state, "SCAN_SCANNING") || !strcmp(state, "DISCONNECTED") || !strcmp(state, "INACTIVE")) {
            /* 密码错误时 wpa 会直接 AUTHENTICATING 失败，靠超时判定 */
        }
        usleep(500000);
    }
    int connected = (!strcmp(state, "COMPLETED") && ip[0] && !strcmp(got_id, netid));
    if (connected && !ip[0]) {
        system("udhcpc -s /etc/udhcpc.script -i wlan0 -n -q -t 4 >/dev/null 2>&1");
        wpa_status_get("ip_address", ip, sizeof(ip));
        connected = ip[0] ? 1 : 0;
    }

    if (connected) {
        snprintf(g_wifi_ctl_result, sizeof(g_wifi_ctl_result), "OK");
        snprintf(g_wifi_ctl_msg, sizeof(g_wifi_ctl_msg), "已连接 %s (%s)", g_wifi_target_ssid, ip);
        snprintf(step, sizeof(step), "OK %s %s", g_wifi_target_ssid, ip);
        wifi_ctl_state(step);
        LOG_I("wifi ctl connected ssid=%s ip=%s", g_wifi_target_ssid, ip);
    } else {
        /* 失败回滚：恢复配置备份 + reconfigure；失败则 select 原网络 */
        int rolled = 0;
        if (backup_ok) {
            snprintf(cmd, sizeof(cmd), "cp %s /tmp/wpa.cfg && %s reconfigure", WIFI_CFG_BAK, WPA_CLI);
            rolled = (system(cmd) == 0);
        }
        if (!rolled && old_id_n >= 0) {
            snprintf(cmd, sizeof(cmd), "select_network %d", old_id_n);
            wpa_cmd(cmd, NULL, 0);
            snprintf(cmd, sizeof(cmd), "enable_network %d", old_id_n);
            wpa_cmd(cmd, NULL, 0);
            wpa_cmd("save_config", NULL, 0);
            rolled = 1;
        }
        snprintf(g_wifi_ctl_result, sizeof(g_wifi_ctl_result), "FAIL");
        snprintf(g_wifi_ctl_msg, sizeof(g_wifi_ctl_msg), "连接失败，已%s", rolled ? "回滚" : "尝试恢复原网络");
        snprintf(step, sizeof(step), "FAIL 2 %s", rolled ? "rollback" : "nobackup");
        wifi_ctl_state(step);
        LOG_I("wifi ctl failed ssid=%s state=%s rolled=%d (new_created=%d)",
               g_wifi_target_ssid, state, rolled, new_created);
    }
    g_wifi_ctl_done_ms = mono_ms();
    g_wifi_ctl_busy = 0;
    (void)failed;
    return NULL;
}

/* 启动连接线程（同一时刻只允许一个） */
static void wifi_ctl_start(void)
{
    if (g_wifi_ctl_busy) return;
    g_wifi_ctl_busy = 1;
    g_wifi_ctl_result[0] = 0;
    g_wifi_ctl_msg[0] = 0;
    wifi_ctl_state("CONNECT 0 启动");
    pthread_t tid;
    pthread_attr_t attr;
    pthread_attr_init(&attr);
    pthread_attr_setdetachstate(&attr, PTHREAD_CREATE_DETACHED);
    if (pthread_create(&tid, &attr, wifi_connect_thread, NULL) != 0) {
        g_wifi_ctl_busy = 0;
        wifi_ctl_state("FAIL 0 thread");
    }
    pthread_attr_destroy(&attr);
}

static void wifi_dlg_collect(void)
{
    g_wifi_dlg_ssid[0] = g_wifi_dlg_ip[0] = 0;
    g_wifi_dlg_nap = 0;
    char line[256];
    FILE *fp = popen("wpa_cli -i wlan0 -p /var/run/wpa_supplicant status 2>/dev/null", "r");
    if (fp) {
        while (fgets(line, sizeof(line), fp)) {
            if (!strncmp(line, "ssid=", 5))
                wifi_dlg_ascii(g_wifi_dlg_ssid, sizeof(g_wifi_dlg_ssid), line + 5);
            else if (!strncmp(line, "ip_address=", 11))
                wifi_dlg_ascii(g_wifi_dlg_ip, sizeof(g_wifi_dlg_ip), line + 11);
        }
        pclose(fp);
    }
    fp = popen("wpa_cli -i wlan0 -p /var/run/wpa_supplicant scan_results 2>/dev/null", "r");
    if (fp) {
        while (fgets(line, sizeof(line), fp) && g_wifi_dlg_nap < WIFI_DLG_AP_MAX) {
            int freq = 0, rssi = 0;
            char ssid[64] = "", name[24];
            if (sscanf(line, "%*s %d %d %*s %63[^\n]", &freq, &rssi, ssid) < 2) continue;
            wifi_dlg_ascii(name, sizeof(name), ssid);
            if (!name[0]) continue;
            snprintf(g_wifi_dlg_aps[g_wifi_dlg_nap], sizeof(g_wifi_dlg_aps[0]),
                     "%s  %ddBm  %s", name, rssi, (freq >= 5000) ? "5G不支持" : "2.4G");
            g_wifi_dlg_nap++;
        }
        pclose(fp);
    }
}

static void wifi_dlg_close(const char *why)
{
    if (!g_wifi_overlay_active) return;
    int back_to_settings = g_wifi_from_settings;
    g_wifi_overlay_active = 0;
    g_native_dialog_active = 0;
    g_wifi_dlg_until_ms = 0;
    g_wifi_from_settings = 0;
    g_wifi_back_x0 = g_wifi_back_x1 = 0;
    g_overlay_back_x0 = g_overlay_back_x1 = 0;
    if (back_to_settings) {
        /* T5.63: 从设置中心进入的网络弹窗，关闭后统一回一级目录并刷新 SSID/IP */
        settings_back_to_home(why);
        LOG_I("wifi dialog close (%s) -> home", why);
    } else {
        g_settings_cat = SET_CAT_NONE;
        LOG_I("wifi dialog close (%s)", why);
    }
}

static void wifi_dlg_open(void)
{
    if (g_shutdown_until_ms || g_poweroff_at_ms) return; /* 关机流程优先 */
    if (g_wifi_ctl_busy) return; /* 连接进行中不允许重开 */
    /* 面板 wifi_setup 事件若恰逢设置中心打开, 也挂到设置中心下以便原路返回 */
    if (g_settings_active) {
        g_settings_active = 0;
        g_settings_cat = SET_CAT_NETWORK;
        g_wifi_from_settings = 1;
    }
    wifi_dlg_collect();
    g_wifi_page = 0;             /* 从信息页开始 */
    g_wifi_kb_buf[0] = 0;
    g_wifi_conn_mode = 0;        /* 重置连接模式，避免上次残留 */
    g_wifi_hidden_net = 0;
    g_wifi_pwd_from_manual = 0;
    g_wifi_del_confirm = -1;
    g_wifi_dlg_until_ms = mono_ms() + WIFI_DLG_MS;
    g_native_dialog_active = 1;
    g_wifi_overlay_active = 1;
    if (!owner_is_active() && bl_get() == 0) bl_set(200); /* 熄屏态先点亮，弹窗才可见 */
    LOG_I("wifi dialog open ssid=%s ip=%s ap=%d from_settings=%d",
          g_wifi_dlg_ssid, g_wifi_dlg_ip, g_wifi_dlg_nap, g_wifi_from_settings);
}

static void wifi_dlg_tick(int user_activity)
{
    if (g_word_active || g_lit_active) return; /* 查词卡/识字页接管 g_native_dialog_active，避免误关 */
    if (!g_wifi_overlay_active) return; /* 仅 WiFi 覆盖层激活时处理, 不干预设置中心/时间页 */
    /* 连接中页面：工作线程完成后跳结果页，忽略用户活动 */
    if (g_wifi_page == 3) {
        if (!g_wifi_ctl_busy && g_wifi_ctl_result[0]) {
            g_wifi_page = 4;
            g_wifi_dlg_until_ms = mono_ms() + WIFI_DLG_MS; /* 结果页重新计时 */
            LOG_I("wifi -> result page %s", g_wifi_ctl_result);
        }
        return;
    }
    /* 不设自动超时退出：仅按任意触摸键(信息页)/返回按钮/HOME 关闭。
     * 只有信息页(0)允许任意触摸关闭；键盘/列表/连接/结果页必须走按钮或 HOME，
     * 否则打字/选择时同轮 key_activity 会把子页秒关（1.2.11 同类坑）。
     * T5.57: wifi_dlg_close 会按 g_wifi_from_settings 回到设置页或主屏。 */
    if (g_wifi_page == 0 && user_activity) wifi_dlg_close("touch");
}

/* 卡片背景 + 顶栏标题：统一插画暗化背景 + 圆角卡片 + 彩色图标 + 抗锯齿标题 */
static void wifi_page_frame(const char *title)
{
    const int bx = 40, by = 30, bw = 720, bh = 420;
    overlay_bg_init(OVERLAY_BG_WIFI);
    overlay_panel(bx, by, bw, bh);
    dash_text(bx + 24, by + 14, title, g_pal.accent, 0);
    fb_rect(bx + 20, by + 44, bw - 40, 1, g_pal.edge);
    /* T5.57: 从设置中心进入时, 每页右上角常驻「返回设置」 */
    if (g_wifi_from_settings) {
        overlay_back_btn(592, 36, 160, 44, "返回设置",
                         &g_wifi_back_x0, &g_wifi_back_y0,
                         &g_wifi_back_x1, &g_wifi_back_y1);
    } else {
        g_wifi_back_x0 = g_wifi_back_x1 = 0;
    }
}

/* 页面0：信息展示（当前网络 + 附近 AP 摘要 + 进入选择按钮） */
static void wifi_page_info(void)
{
    wifi_page_frame("无线设置");
    const int bx = 40, by = 30;
    char line[128];
    snprintf(line, sizeof(line), "当前网络: %s", g_wifi_dlg_ssid[0] ? g_wifi_dlg_ssid : "未连接");
    dash_tiny_text(bx + 30, by + 62, line, ov_sub());
    snprintf(line, sizeof(line), "IP: %s", g_wifi_dlg_ip[0] ? g_wifi_dlg_ip : "--");
    dash_tiny_text(bx + 30, by + 90, line, g_pal.muted);
    dash_tiny_text(bx + 30, by + 124, "附近网络 (仅支持 2.4G):", g_pal.accent);
    if (g_wifi_dlg_nap == 0)
        dash_tiny_text(bx + 44, by + 152, "暂无扫描结果", g_pal.muted);
    for (int i = 0; i < g_wifi_dlg_nap && i < 4; i++)
        dash_tiny_text(bx + 44, by + 152 + i * 24, g_wifi_dlg_aps[i], ov_white());
    /* 两个入口按钮：扫描选网 / 已保存网络（圆角 + 彩色图标 + 抗锯齿字） */
    const int aby = 300, abw = 320, abh = 56;
    const int abx1 = 68, abx2 = 412;
    settings_card(abx1, aby, abw, abh, g_pal.topbar, g_pal.accent);
    dash_blit_rgba(g_dash_set_icons[0], DASH_SET_ICON_SZ, DASH_SET_ICON_SZ, abx1 + 16, aby + 4);
    dash_text(abx1 + 78, aby + 18, "扫描选网", g_pal.accent, 0);
    g_set_wifi_x0 = abx1; g_set_wifi_y0 = aby; g_set_wifi_x1 = abx1 + abw; g_set_wifi_y1 = aby + abh;
    settings_card(abx2, aby, abw, abh, g_pal.topbar, ov_sub());
    dash_blit_rgba(g_dash_set_icons[1], DASH_SET_ICON_SZ, DASH_SET_ICON_SZ, abx2 + 16, aby + 4);
    dash_text(abx2 + 78, aby + 18, "已保存网络", ov_sub(), 0);
    g_wifi_saved_btn_x0 = abx2; g_wifi_saved_btn_y0 = aby;
    g_wifi_saved_btn_x1 = abx2 + abw; g_wifi_saved_btn_y1 = aby + abh;
    dash_tiny_text(bx + 30, by + 388,
                   g_wifi_from_settings ? "点右上角「返回设置」回到设置中心"
                                        : "按任意触摸键或 HOME 键关闭",
                   g_pal.muted);
}

/* 页面1：AP 列表（可选中，5G 灰显不可选，进入密码页） */
static void wifi_page_list(void)
{
    wifi_page_frame("选择网络");
    const int bx = 40, by = 30;
    dash_tiny_text(bx + 30, by + 58, "点选网络, 2.4G 可连接, 5G 暂不支持", g_pal.muted);
    if (g_wifi_ap_n == 0) {
        dash_tiny_text(bx + 30, by + 120, "暂无扫描结果，请稍后重试", g_pal.muted);
    }
    for (int i = 0; i < g_wifi_ap_n; i++) {
        int ry = by + 86 + i * 40;
        uint16_t col = g_wifi_ap_list[i].band ? (i == g_wifi_sel ? g_pal.accent : ov_white()) : (ov_dark() ? 0x4208 : g_pal.muted);
        if (i == g_wifi_sel && g_wifi_ap_list[i].band) {
            fb_round_rect(bx + 22, ry - 2, 660, 38, 10, g_pal.accent);
            fb_round_rect(bx + 23, ry - 1, 658, 36, 9, ov_field());
        }
        char line[96];
        snprintf(line, sizeof(line), "%c %s  %ddBm  %s%s",
                 i == g_wifi_sel ? '>' : ' ', g_wifi_ap_list[i].ssid,
                 g_wifi_ap_list[i].rssi,
                 g_wifi_ap_list[i].band ? "2.4G" : "5G",
                 g_wifi_ap_list[i].secured ? " [加密]" : " [开放]");
        dash_tiny_text(bx + 32, ry + 4, line, col);
    }
    /* 底部功能键：返回 / 刷新 / 连接 */
    const int fy = 400;
    overlay_btn(50, fy, 180, 44, "返回", g_pal.edge, ov_sub());
    overlay_btn(250, fy, 180, 44, "刷新", g_pal.edge, ov_sub());
    overlay_btn(450, fy, 280, 44, "连接所选", g_pal.accent, g_pal.accent);
    /* 列表项点击热区 + 功能键热区复用 g_kb_key_* 数组 */
    g_kb_key_n = 0;
    for (int i = 0; i < g_wifi_ap_n; i++) {
        int ry = by + 84 + i * 40;
        int k = g_kb_key_n++;
        g_kb_key_x0[k] = bx + 22; g_kb_key_y0[k] = ry;
        g_kb_key_x1[k] = bx + 682; g_kb_key_y1[k] = ry + 38;
        g_kb_key_ch[k] = (char)(0x90 + i); /* 0x90+=AP 项编号 */
    }
    int ka;
    ka = g_kb_key_n++; g_kb_key_x0[ka]=50;  g_kb_key_y0[ka]=fy; g_kb_key_x1[ka]=230;  g_kb_key_y1[ka]=fy+44; g_kb_key_ch[ka]=KB_FN_BACK;
    ka = g_kb_key_n++; g_kb_key_x0[ka]=250; g_kb_key_y0[ka]=fy; g_kb_key_x1[ka]=430;  g_kb_key_y1[ka]=fy+44; g_kb_key_ch[ka]=0x8F; /* 刷新 */
    ka = g_kb_key_n++; g_kb_key_x0[ka]=450; g_kb_key_y0[ka]=fy; g_kb_key_x1[ka]=730;  g_kb_key_y1[ka]=fy+44; g_kb_key_ch[ka]=KB_FN_OK;
}

/* 键盘页：三套布局 + 功能键 + 密码框 */
static void wifi_page_keyboard(void)
{
    wifi_page_frame("输入密码");
    const int bx = 40, by = 30;
    /* 目标 SSID + 密码框 */
    char line[96];
    snprintf(line, sizeof(line), "网络: %s  %s", g_wifi_target_ssid,
             g_wifi_target_band ? "2.4G" : "5G");
    dash_tiny_text(bx + 30, by + 56, line, ov_sub());
    /* 密码显示：掩码或明文（超长时显示末尾 54 字符，避免溢出） */
    char shown[WIFI_KB_BUF + 2] = "";
    if (g_wifi_kb_buf[0]) {
        if (g_wifi_kb_masked) memset(shown, '*', strlen(g_wifi_kb_buf));
        else snprintf(shown, sizeof(shown), "%s", g_wifi_kb_buf);
        shown[strlen(g_wifi_kb_buf)] = 0;
    } else snprintf(shown, sizeof(shown), "(输入密码)");
    settings_card(bx + 24, by + 84, 672, 36, ov_field(), ov_field_edge());
    int slen = (int)strlen(shown);
    dash_tiny_text(bx + 34, by + 95, shown + (slen > 54 ? slen - 54 : 0), ov_white());
    /* 功能键：显示/隐藏 */
    settings_card(590, by + 56, 100, 26, g_pal.topbar, g_pal.edge);
    dash_tiny_center(640, by + 62, g_wifi_kb_masked ? "显示" : "隐藏", ov_sub());

    /* 三套键盘布局 */
    static const char *rows_lower[3] = {"QWERTYUIOP", "ASDFGHJKL", "ZXCVBNM"};
    static const char *rows_upper[3] = {"QWERTYUIOP", "ASDFGHJKL", "ZXCVBNM"};
    static const char *rows_num[3]   = {"1234567890", "-@/:()&?!", ".,#$%*+_;"};
    static const char *rows_sym[3]   = {"!@#$%^&*()", "[]{}<>?/~", "\\|;:'\",.=+"};
    const char **rows = (g_wifi_kb_page == 0) ? rows_lower :
                        (g_wifi_kb_page == 1) ? rows_upper :
                        (g_wifi_kb_page == 2) ? rows_num : rows_sym;
    const int kh = 44, gap = 6, kw = 62, ky0 = by + 132;
    g_kb_key_n = 0;
    int cw = kw, cg = gap;
    for (int r = 0; r < 3; r++) {
        const char *rs = rows[r];
        int len = (int)strlen(rs);
        int total = len * cw + (len - 1) * cg;
        int ox = (UI_W - total) / 2;
        int ky = ky0 + r * (kh + cg);
        for (int c = 0; c < len; c++) {
            int kx = ox + c * (cw + cg);
            settings_card(kx, ky, cw, kh, g_pal.topbar, g_pal.edge);
            char lab[2] = {rs[c], 0};
            dash_text_center(kx + cw / 2, ky + (kh - DASH_SMALL_H) / 2, lab, ov_white(), 0);
            int k = g_kb_key_n++;
            g_kb_key_x0[k]=kx-3; g_kb_key_y0[k]=ky-3;
            g_kb_key_x1[k]=kx+cw+3; g_kb_key_y1[k]=ky+kh+3;
            g_kb_key_ch[k] = (g_wifi_kb_page == 1) ? (char)(rs[c]) : rs[c];
        }
    }
    /* 功能键行 */
    const int fy = ky0 + 3 * (kh + cg) + 4;
    struct { const char *lab; unsigned char fn; int w; } fkeys[] = {
        {"Del", KB_FN_DEL, 80}, {"Clr", KB_FN_CLR, 80}, {"Space", KB_FN_SPACE, 100},
        {"A/a", KB_FN_SHIFT, 80}, {"123", KB_FN_NUM, 80}, {"Sym", KB_FN_SYMBOL, 80},
        {"连接", KB_FN_OK, 110}, {"返回", KB_FN_BACK, 90},
    };
    int fx = 29;
    for (unsigned i = 0; i < sizeof(fkeys)/sizeof(fkeys[0]); i++) {
        overlay_btn(fx, fy, fkeys[i].w, kh, fkeys[i].lab,
                    fkeys[i].fn == KB_FN_OK ? g_pal.accent : g_pal.edge,
                    fkeys[i].fn == KB_FN_OK ? g_pal.accent : ov_sub());
        int k = g_kb_key_n++;
        g_kb_key_x0[k]=fx-3; g_kb_key_y0[k]=fy-3;
        g_kb_key_x1[k]=fx+fkeys[i].w+3; g_kb_key_y1[k]=fy+kh+3;
        g_kb_key_ch[k] = (char)fkeys[i].fn;
        fx += fkeys[i].w + gap;
    }
    /* 显示/隐藏热区 */
    int k = g_kb_key_n++;
    g_kb_key_x0[k]=590; g_kb_key_y0[k]=by+56; g_kb_key_x1[k]=690; g_kb_key_y1[k]=by+82;
    g_kb_key_ch[k]=KB_FN_EYE;
}

/* 页面3：连接中 */
static void wifi_page_connecting(void)
{
    wifi_page_frame("正在连接");
    const int bx = 40, by = 30;
    char line[128];
    snprintf(line, sizeof(line), "正在连接: %s", g_wifi_target_ssid);
    dash_text(bx + 30, by + 90, line, ov_sub(), 0);
    /* 读状态文件阶段提示 */
    char st[128] = "";
    int fd = open(WIFI_CTL_STATE, O_RDONLY);
    if (fd >= 0) { int n = read(fd, st, sizeof(st)-1); close(fd); if (n > 0) st[n] = 0; }
    char *sp = strchr(st, ' ');
    if (sp) sp = strchr(sp + 1, ' ');
    dash_text(bx + 30, by + 140, sp ? sp + 1 : "准备中...", g_pal.accent, 0);
    dash_tiny_text(bx + 30, by + 190, "请勿退出，最多等待 20 秒", g_pal.muted);
}

/* 页面4：结果 */
static void wifi_page_result(void)
{
    wifi_page_frame("连接结果");
    const int bx = 40, by = 30;
    int ok = !strcmp(g_wifi_ctl_result, "OK");
    dash_text(bx + 30, by + 100, ok ? "连接成功" : "连接失败", ok ? g_pal.accent : ov_err(), 0);
    dash_tiny_text(bx + 30, by + 150, g_wifi_ctl_msg, ov_white());
    overlay_btn(280, 300, 240, 52, "返回", g_pal.accent, g_pal.accent);
    int k = 0;
    g_kb_key_n = 0;
    g_kb_key_x0[k]=280; g_kb_key_y0[k]=300; g_kb_key_x1[k]=520; g_kb_key_y1[k]=352; g_kb_key_ch[k]=KB_FN_BACK;
    g_kb_key_n = 1;
}

/* P5：填充已保存网络列表（wpa_cli list_networks），并记当前连接 id */
static void wifi_saved_fill(const char *cur_id)
{
    g_wifi_saved_n = 0;
    g_wifi_saved_sel = 0;
    g_wifi_del_confirm = -1;
    char lines[4096] = "";
    char cmd[256];
    snprintf(cmd, sizeof(cmd), "%s list_networks 2>/dev/null", WPA_CLI);
    FILE *fp = popen(cmd, "r");
    if (fp) { size_t got = fread(lines, 1, sizeof(lines)-1, fp); lines[got]=0; pclose(fp); }
    char *save = NULL;
    for (char *ln = strtok_r(lines, "\n", &save); ln; ln = strtok_r(NULL, "\n", &save)) {
        char id[16], nm[64], flags[64] = "";
        if (sscanf(ln, "%15s\t%63[^\t]\t%*s\t%63s", id, nm, flags) < 2) continue;
        if (!isdigit((unsigned char)id[0])) continue; /* 跳过表头 */
        wifi_saved_t *s = &g_wifi_saved[g_wifi_saved_n];
        snprintf(s->id, sizeof(s->id), "%s", id);
        snprintf(s->ssid, sizeof(s->ssid), "%s", nm);
        s->current = (cur_id && !strcmp(id, cur_id)) ? 1 : 0;
        if (s->current) g_wifi_saved_sel = g_wifi_saved_n;
        if (++g_wifi_saved_n >= WIFI_AP_MAX) break;
    }
    LOG_I("wifi saved fill n=%d", g_wifi_saved_n);
}

/* 页面5：已保存网络（切换 / 删除二次确认） */
static void wifi_page_saved(void)
{
    wifi_page_frame("已保存网络");
    const int bx = 40, by = 30;
    dash_tiny_text(bx + 30, by + 56, "点选网络后按「切换」或「删除」", g_pal.muted);
    if (g_wifi_saved_n == 0)
        dash_tiny_text(bx + 30, by + 110, "暂无已保存网络", g_pal.muted);
    for (int i = 0; i < g_wifi_saved_n; i++) {
        int ry = by + 84 + i * 34;
        uint16_t col = (i == g_wifi_saved_sel) ? g_pal.accent : (g_wifi_saved[i].current ? ov_sub() : ov_white());
        if (i == g_wifi_saved_sel) {
            fb_round_rect(bx + 22, ry - 2, 660, 32, 8, g_pal.accent);
            fb_round_rect(bx + 23, ry - 1, 658, 30, 7, ov_field());
        }
        char line[96];
        snprintf(line, sizeof(line), "%c %-24s id=%s%s", i == g_wifi_saved_sel ? '>' : ' ',
                 g_wifi_saved[i].ssid, g_wifi_saved[i].id,
                 g_wifi_saved[i].current ? " [当前]" : "");
        dash_tiny_text(bx + 32, ry + 4, line, col);
    }
    g_kb_key_n = 0;
    /* 列表项热区 */
    for (int i = 0; i < g_wifi_saved_n; i++) {
        int ry = by + 82 + i * 34;
        int k = g_kb_key_n++;
        g_kb_key_x0[k]=bx+22; g_kb_key_y0[k]=ry; g_kb_key_x1[k]=bx+682; g_kb_key_y1[k]=ry+32;
        g_kb_key_ch[k]=(char)(0xA0 + i); /* 0xA0+=已保存项 */
    }
    /* 底部功能键 */
    const int fy = 400;
    overlay_btn(40, fy, 150, 44, "返回", g_pal.edge, ov_sub());
    overlay_btn(210, fy, 170, 44, "切换", g_pal.accent, g_pal.accent);
    overlay_btn(400, fy, 170, 44, (g_wifi_del_confirm>=0) ? "确认删除?" : "删除",
                (g_wifi_del_confirm>=0)?ov_err():g_pal.edge,
                (g_wifi_del_confirm>=0)?ov_err():ov_sub());
    overlay_btn(590, fy, 170, 44, "手动加网", g_pal.edge, ov_sub());
    int k;
    k=g_kb_key_n++; g_kb_key_x0[k]=40;  g_kb_key_y0[k]=fy; g_kb_key_x1[k]=190;  g_kb_key_y1[k]=fy+44; g_kb_key_ch[k]=KB_FN_BACK;
    k=g_kb_key_n++; g_kb_key_x0[k]=210; g_kb_key_y0[k]=fy; g_kb_key_x1[k]=380;  g_kb_key_y1[k]=fy+44; g_kb_key_ch[k]=0x91; /* 切换 */
    k=g_kb_key_n++; g_kb_key_x0[k]=400; g_kb_key_y0[k]=fy; g_kb_key_x1[k]=570;  g_kb_key_y1[k]=fy+44; g_kb_key_ch[k]=0x92; /* 删除 */
    k=g_kb_key_n++; g_kb_key_x0[k]=590; g_kb_key_y0[k]=fy; g_kb_key_x1[k]=760;  g_kb_key_y1[k]=fy+44; g_kb_key_ch[k]=0x93; /* 手动加网 */
}

/* 页面6：手动 SSID 输入（隐藏网络）——共用键盘，输完 SSID 后进入密码页 */
static void wifi_page_manual_ssid(void)
{
    wifi_page_frame("手动添加网络");
    const int bx = 40, by = 30;
    dash_tiny_text(bx + 30, by + 56, "输入隐藏网络的 SSID（区分大小写）", ov_sub());
    char shown[WIFI_KB_BUF + 2] = "";
    if (g_wifi_kb_buf[0]) snprintf(shown, sizeof(shown), "%s", g_wifi_kb_buf);
    else snprintf(shown, sizeof(shown), "(输入 SSID)");
    settings_card(bx + 24, by + 84, 672, 36, ov_field(), ov_field_edge());
    int slen = (int)strlen(shown);
    dash_tiny_text(bx + 34, by + 95, shown + (slen > 54 ? slen - 54 : 0), ov_white());
    /* 键位复用键盘布局（与 wifi_page_keyboard 相同，这里只画字母/数字/符号三页之一） */
    static const char *rows_lower[3] = {"QWERTYUIOP", "ASDFGHJKL", "ZXCVBNM"};
    static const char *rows_upper[3] = {"QWERTYUIOP", "ASDFGHJKL", "ZXCVBNM"};
    static const char *rows_num[3]   = {"1234567890", "-@/:()&?!", ".,#$%*+_;"};
    static const char *rows_sym[3]   = {"!@#$%^&*()", "[]{}<>?/~", "\\|;:'\",.=+"};
    const char **rows = (g_wifi_kb_page==0)?rows_lower:(g_wifi_kb_page==1)?rows_upper:(g_wifi_kb_page==2)?rows_num:rows_sym;
    const int kh=44, gap=6, kw=62, ky0=by+132;
    g_kb_key_n = 0;
    for (int r=0; r<3; r++) {
        const char *rs=rows[r]; int len=(int)strlen(rs);
        int total=len*kw+(len-1)*gap, ox=(UI_W-total)/2, ky=ky0+r*(kh+gap);
        for (int c=0;c<len;c++) {
            int kx=ox+c*(kw+gap);
            settings_card(kx,ky,kw,kh,g_pal.topbar,g_pal.edge);
            char lab[2]={rs[c],0};
            dash_text_center(kx+kw/2,ky+(kh-DASH_SMALL_H)/2,lab,ov_white(),0);
            int k=g_kb_key_n++;
            g_kb_key_x0[k]=kx;g_kb_key_y0[k]=ky;g_kb_key_x1[k]=kx+kw;g_kb_key_y1[k]=ky+kh;
            g_kb_key_ch[k]=(g_wifi_kb_page==1)?(char)rs[c]:rs[c];
        }
    }
    const int fy=ky0+3*(kh+gap)+4;
    struct { const char *lab; unsigned char fn; int w; } fkeys[] = {
        {"Del",KB_FN_DEL,80},{"Clr",KB_FN_CLR,80},{"Space",KB_FN_SPACE,100},
        {"A/a",KB_FN_SHIFT,80},{"123",KB_FN_NUM,80},{"Sym",KB_FN_SYMBOL,80},
        {"下一步",KB_FN_OK,110},{"返回",KB_FN_BACK,90},
    };
    int fx=29;
    for (unsigned i=0;i<sizeof(fkeys)/sizeof(fkeys[0]);i++) {
        overlay_btn(fx,fy,fkeys[i].w,kh,fkeys[i].lab,
                    fkeys[i].fn==KB_FN_OK?g_pal.accent:g_pal.edge,
                    fkeys[i].fn==KB_FN_OK?g_pal.accent:ov_sub());
        int k=g_kb_key_n++;
        g_kb_key_x0[k]=fx;g_kb_key_y0[k]=fy;g_kb_key_x1[k]=fx+fkeys[i].w;g_kb_key_y1[k]=fy+kh;
        g_kb_key_ch[k]=(char)fkeys[i].fn;
        fx+=fkeys[i].w+gap;
    }
}

static void wifi_dlg_draw(void)
{
    switch (g_wifi_page) {
        case 1: wifi_page_list(); break;
        case 2: wifi_page_keyboard(); break;
        case 3: wifi_page_connecting(); break;
        case 4: wifi_page_result(); break;
        case 5: wifi_page_saved(); break;
        case 6: wifi_page_manual_ssid(); break;
        default: wifi_page_info(); break;
    }
}

/* 扫描填充 g_wifi_ap_list（列表页用），复用 wpa_cli scan_results */
static void wifi_scan_fill(void)
{
    g_wifi_ap_n = 0;
    g_wifi_sel = 0;
    char cmd[256];
    snprintf(cmd, sizeof(cmd), "%s scan 2>/dev/null", WPA_CLI);
    system(cmd);  /* scan 立即返回，结果异步；稍后再读 */
    FILE *fp = popen(WPA_CLI " scan_results 2>/dev/null", "r");
    if (fp) {
        char line[256];
        while (fgets(line, sizeof(line), fp) && g_wifi_ap_n < WIFI_AP_MAX) {
            int freq = 0, rssi = 0;
            char ssid[64] = "", name[40];
            if (sscanf(line, "%*s %d %d %*s %63[^\n]", &freq, &rssi, ssid) < 2) continue;
            wifi_dlg_ascii(name, sizeof(name), ssid);
            if (!name[0]) continue;
            wifi_ap_t *ap = &g_wifi_ap_list[g_wifi_ap_n];
            snprintf(ap->ssid, sizeof(ap->ssid), "%s", name);
            ap->rssi = rssi;
            ap->band = (freq < 5000) ? 1 : 0;
            ap->secured = strstr(line, "WPA") || strstr(line, "WEP") ? 1 : 0;
            g_wifi_ap_n++;
        }
        pclose(fp);
    }
    LOG_I("wifi scan fill n=%d", g_wifi_ap_n);
}

/* 页面切换辅助：进入密码页 */
static void wifi_goto_password(void)
{
    if (g_wifi_sel < 0 || g_wifi_sel >= g_wifi_ap_n) return;
    wifi_ap_t *ap = &g_wifi_ap_list[g_wifi_sel];
    if (!ap->band) { LOG_W("wifi 5G not supported"); return; }
    snprintf(g_wifi_target_ssid, sizeof(g_wifi_target_ssid), "%s", ap->ssid);
    snprintf(g_wifi_target_flags, sizeof(g_wifi_target_flags), "%s", ap->secured ? "WPA" : "OPEN");
    g_wifi_target_band = ap->band;
    g_wifi_kb_buf[0] = 0;
    g_wifi_kb_page = 0;
    g_wifi_kb_masked = 1;
    g_wifi_conn_mode = 0;       /* 正常连接模式 */
    g_wifi_hidden_net = 0;      /* 列表选网不是隐藏网络 */
    g_wifi_pwd_from_manual = 0; /* 返回回列表页 */
    g_wifi_page = 2;
    LOG_I("wifi password page ssid=%s secured=%d", g_wifi_target_ssid, ap->secured);
}

/* WiFi 子页点击分发：返回 1 表示本次点击已消费 */
static int wifi_page_tap(int x, int y)
{
    /* 每次有效点击续期（保留计时用于状态诊断；本应用不自动超时退出） */
    g_wifi_dlg_until_ms = mono_ms() + WIFI_DLG_MS;
    /* T5.57: 右上角「返回设置」在 WiFi 任意子页均可直接回到设置中心 */
    if (g_wifi_from_settings && g_wifi_back_x0 &&
        x >= g_wifi_back_x0 && x <= g_wifi_back_x1 &&
        y >= g_wifi_back_y0 && y <= g_wifi_back_y1) {
        wifi_dlg_close("back-to-settings");
        return 1;
    }
    /* 页面0：信息页两个入口（扫描选网 / 已保存网络） */
    if (g_wifi_page == 0) {
        if (x >= g_set_wifi_x0 && x <= g_set_wifi_x1 && y >= g_set_wifi_y0 && y <= g_set_wifi_y1) {
            wifi_scan_fill();
            g_wifi_page = 1;
            LOG_I("wifi -> list page");
            return 1;
        }
        if (x >= g_wifi_saved_btn_x0 && x <= g_wifi_saved_btn_x1 &&
            y >= g_wifi_saved_btn_y0 && y <= g_wifi_saved_btn_y1) {
            char cur_id[32] = "";
            wpa_status_get("id", cur_id, sizeof(cur_id));
            wifi_saved_fill(cur_id);
            g_wifi_page = 5;
            LOG_I("wifi -> saved page");
            return 1;
        }
        return 0;
    }
    /* 页面4：结果页的返回键 */
    if (g_wifi_page == 4) {
        if (x >= g_kb_key_x0[0] && x <= g_kb_key_x1[0] && y >= g_kb_key_y0[0] && y <= g_kb_key_y1[0]) {
            wifi_dlg_close("result-back");
            return 1;
        }
        return 1; /* 结果页吞掉所有点击 */
    }
    /* 页面3：连接中，吞掉点击（不可中断） */
    if (g_wifi_page == 3) return 1;
    /* 页面1/2：遍历键位热区 */
    for (int k = 0; k < g_kb_key_n; k++) {
        if (x < g_kb_key_x0[k] || x > g_kb_key_x1[k] || y < g_kb_key_y0[k] || y > g_kb_key_y1[k]) continue;
        unsigned char ch = (unsigned char)g_kb_key_ch[k];
        if (g_wifi_page == 1) {
            if (ch >= 0x90) { g_wifi_sel = ch - 0x90; return 1; } /* AP 项 */
            if (ch == 0x8F) { wifi_scan_fill(); return 1; }        /* 刷新 */
            if (ch == KB_FN_BACK) { g_wifi_page = 0; return 1; }
            if (ch == KB_FN_OK) { wifi_goto_password(); return 1; }
            return 1;
        }
        /* 页面5：已保存网络（切换 / 删除二次确认 / 手动加网） */
        if (g_wifi_page == 5) {
            if (ch >= 0xA0) { g_wifi_saved_sel = ch - 0xA0; g_wifi_del_confirm = -1; return 1; }
            if (ch == KB_FN_BACK) { g_wifi_page = 0; return 1; }
            if (ch == 0x91) { /* 切换 */
                if (g_wifi_saved_sel < g_wifi_saved_n) {
                    snprintf(g_wifi_target_ssid, sizeof(g_wifi_target_ssid), "%s", g_wifi_saved[g_wifi_saved_sel].ssid);
                    snprintf(g_wifi_conn_netid, sizeof(g_wifi_conn_netid), "%s", g_wifi_saved[g_wifi_saved_sel].id);
                    g_wifi_conn_mode = 1; /* 切换已保存，不重设密码 */
                    g_wifi_hidden_net = 0;
                    g_wifi_page = 3;
                    wifi_ctl_start();
                    LOG_I("wifi switch to saved id=%s ssid=%s", g_wifi_conn_netid, g_wifi_target_ssid);
                }
                return 1;
            }
            if (ch == 0x92) { /* 删除（二次确认） */
                if (g_wifi_saved_sel >= g_wifi_saved_n) return 1;
                if (g_wifi_del_confirm == g_wifi_saved_sel) {
                    /* 确认删除 */
                    char cmd[128];
                    snprintf(cmd, sizeof(cmd), "remove_network %s", g_wifi_saved[g_wifi_saved_sel].id);
                    wpa_cmd(cmd, NULL, 0);
                    wpa_cmd("save_config", NULL, 0);
                    LOG_I("wifi remove saved id=%s", g_wifi_saved[g_wifi_saved_sel].id);
                    char cur_id[32] = "";
                    wpa_status_get("id", cur_id, sizeof(cur_id));
                    wifi_saved_fill(cur_id);
                    g_wifi_del_confirm = -1;
                } else {
                    g_wifi_del_confirm = g_wifi_saved_sel; /* 等第二次点击 */
                }
                return 1;
            }
            if (ch == 0x93) { /* 手动加网（隐藏网络） */
                g_wifi_kb_buf[0] = 0;
                g_wifi_kb_page = 0;
                g_wifi_hidden_net = 1;
                g_wifi_page = 6;
                LOG_I("wifi -> manual ssid page");
                return 1;
            }
            return 1;
        }
        /* 页面6：手动 SSID 输入（共用键盘逻辑，OK 进入密码页） */
        if (g_wifi_page == 6) {
            if (ch == KB_FN_DEL) {
                size_t n = strlen(g_wifi_kb_buf); if (n) g_wifi_kb_buf[n-1] = 0;
            } else if (ch == KB_FN_CLR) {
                g_wifi_kb_buf[0] = 0;
            } else if (ch == KB_FN_SPACE) {
                size_t n = strlen(g_wifi_kb_buf);
                if (n + 1 < WIFI_KB_BUF) { g_wifi_kb_buf[n] = ' '; g_wifi_kb_buf[n+1] = 0; }
            } else if (ch == KB_FN_SHIFT) {
                g_wifi_kb_page = (g_wifi_kb_page == 0) ? 1 : 0;
            } else if (ch == KB_FN_NUM) {
                g_wifi_kb_page = (g_wifi_kb_page == 2) ? 0 : 2;
            } else if (ch == KB_FN_SYMBOL) {
                g_wifi_kb_page = (g_wifi_kb_page == 3) ? 0 : 3;
            } else if (ch == KB_FN_BACK) {
                g_wifi_hidden_net = 0;
                g_wifi_page = 5; return 1;
            } else if (ch == KB_FN_OK) {
                if (!g_wifi_kb_buf[0]) return 1;
                snprintf(g_wifi_target_ssid, sizeof(g_wifi_target_ssid), "%s", g_wifi_kb_buf);
                g_wifi_kb_buf[0] = 0;      /* 清键盘缓冲，留给密码输入 */
                g_wifi_kb_masked = 1;
                g_wifi_conn_mode = 0;      /* 正常连接（新建网络） */
                g_wifi_target_band = 1;    /* 隐藏网络按 2.4G 处理（显示与列表筛选一致） */
                g_wifi_pwd_from_manual = 1;/* 返回回手动SSID页 */
                g_wifi_page = 2;           /* 进入密码页，g_wifi_hidden_net 已置 1 */
                LOG_I("wifi manual ssid=%s -> password", g_wifi_target_ssid);
                return 1;
            } else if (ch >= 32 && ch < 127) {
                size_t n = strlen(g_wifi_kb_buf);
                if (n + 1 < WIFI_KB_BUF) { g_wifi_kb_buf[n] = (char)ch; g_wifi_kb_buf[n+1] = 0; }
            }
            return 1;
        }
        /* 页面2 键盘 */
        if (ch == KB_FN_DEL) {
            size_t n = strlen(g_wifi_kb_buf); if (n) g_wifi_kb_buf[n-1] = 0;
        } else if (ch == KB_FN_CLR) {
            g_wifi_kb_buf[0] = 0;
        } else if (ch == KB_FN_SPACE) {
            size_t n = strlen(g_wifi_kb_buf);
            if (n + 1 < WIFI_KB_BUF) { g_wifi_kb_buf[n] = ' '; g_wifi_kb_buf[n+1] = 0; }
        } else if (ch == KB_FN_SHIFT) {
            g_wifi_kb_page = (g_wifi_kb_page == 0) ? 1 : 0; /* 大小写互切 */
        } else if (ch == KB_FN_NUM) {
            g_wifi_kb_page = (g_wifi_kb_page == 2) ? 0 : 2;
        } else if (ch == KB_FN_SYMBOL) {
            g_wifi_kb_page = (g_wifi_kb_page == 3) ? 0 : 3;
        } else if (ch == KB_FN_EYE) {
            g_wifi_kb_masked = !g_wifi_kb_masked;
        } else if (ch == KB_FN_BACK) {
            g_wifi_page = g_wifi_pwd_from_manual ? 6 : 1;
            return 1;
        } else if (ch == KB_FN_OK) {
            if (!g_wifi_kb_buf[0]) return 1; /* 空密码不允许连接（WPA 需密码） */
            g_wifi_page = 3;
            wifi_ctl_start();
            return 1;
        } else if (ch >= 32 && ch < 127) {
            size_t n = strlen(g_wifi_kb_buf);
            if (n + 1 < WIFI_KB_BUF) { g_wifi_kb_buf[n] = (char)ch; g_wifi_kb_buf[n+1] = 0; }
        }
        return 1;
    }
    return 0;
}

/* ---- 熄屏态统一判据 ----
 * 用户实测（11:33 反馈）：短按物理电源键「完全熄屏」后触摸顶部只点亮、不唤醒。
 * 根因是那条链属于 msg_server 的 enter_power_saving，熄屏写在
 *   /sys/class/backlight/owl_backlight/bl_power = 1（或 input2/bl_onoff = 0），
 * 而 brightness 仍是 200、stub 自身 g_stby_state 仍是 0 → 旧判据全部不成立。
 * msg_server 的 display_ctrl_notify_input() 会「只点亮并吞掉该次输入」，
 * 于是 0x39 广播到不了 sair，stub 也没补 /tmp/xiaozhi_wakeup_trigger。
 * 这里把 bl_power / bl_onoff 纳入判据，并保留熄屏记忆窗口：触摸点亮后
 * msg_server 会抢先恢复这两个 sysfs，窗口确保「熄屏后第一下」仍算唤醒手势。 */
#define BL_POWER_PATH "/sys/class/backlight/owl_backlight/bl_power"
#define BL_ONOFF_PATH "/sys/class/input/input2/bl_onoff"
#define SCREEN_OFF_GRACE_MS 2000
static volatile uint64_t g_hw_off_seen_ms = 0; /* 仅 ui_thread 写 */

static int bl_hw_off(void)
{
    char b[8] = {0};
    int fd = open(BL_POWER_PATH, O_RDONLY);
    if (fd >= 0) {
        int n = (int)read(fd, b, sizeof(b) - 1);
        close(fd);
        if (n > 0 && b[0] == '1') return 1;
    }
    b[0] = 0;
    fd = open(BL_ONOFF_PATH, O_RDONLY);
    if (fd >= 0) {
        int n = (int)read(fd, b, sizeof(b) - 1);
        close(fd);
        if (n > 0 && b[0] == '0') return 1;
    }
    return 0;
}

static int screen_is_off(void)
{
    return (g_stby_state == 2 || g_bl_off || g_owner_bl_off || bl_get() == 0 || bl_hw_off());
}

static void screen_off_tick(void)
{
    if (screen_is_off()) g_hw_off_seen_ms = mono_ms();
}

static int screen_wake_gesture(void)
{
    uint64_t now = mono_ms();
    return screen_is_off() ||
           (g_hw_off_seen_ms && now - g_hw_off_seen_ms <= SCREEN_OFF_GRACE_MS);
}

/* 熄屏按顶部语音触摸区（event2 key 167）：msg_server 在熄屏态可能只亮屏
 * 而不向 sair 广播 0x39。stub 直读 event2 捕获该键，点亮屏幕并写入 sair
 * 已支持的 /tmp/xiaozhi_wakeup_trigger，直接拉起语音会话。 */
#define TOP_TOUCH_KEY_CODE 167
#define WIFI_ENTRY_KEY_CODE 102 /* HOME「O」键：长按 0.5s 打开设置中心 */
#define WIFI_ENTRY_HOLD_MS 500
static int g_top_fd = -1;
static uint64_t g_top_last_ms = 0;
static int g_wifi_key_down = 0;        /* HOME 键当前是否按住 */
static uint64_t g_wifi_key_down_ms = 0;
static int g_wifi_key_fired = 0;       /* 本次按下是否已触发弹窗 */

/* 主入口：点按 dashboard 状态行的 WIFI 字段（设计文档 T5.10 P1 的触摸坐标层）。
 * goodix-ts 上报 ABS_MT_POSITION_X/Y（原生 800x480 横屏），映射回逻辑 800x480；
 * BTN_TOUCH / ABS_MT_TRACKING_ID 标记按下与抬起，抬起时若位移小则视为 TAP。 */
#define TP_TAP_MOVE_MAX 48 /* T5.22: 对齐竞品手感，容忍手指微移 */
static int g_tp_raw_x = 0, g_tp_raw_y = 0, g_tp_have_xy = 0;
static int g_tp_min_x = 0, g_tp_max_x = 799, g_tp_min_y = 0, g_tp_max_y = 479;
static int g_tp_absinfo_done = 0;
/* S5.2：dashboard 卡片热区已移除，卡片纯状态展示；设置入口仅长按 HOME。 */

static void tp_map_logical(int *lx, int *ly)
{
    int dx = g_tp_max_x - g_tp_min_x, dy = g_tp_max_y - g_tp_min_y;
    int x = g_tp_have_xy ? (g_tp_raw_x - g_tp_min_x) * (UI_W - 1) / (dx > 0 ? dx : 1) : 0;
    int y = g_tp_have_xy ? (g_tp_raw_y - g_tp_min_y) * (UI_H - 1) / (dy > 0 ? dy : 1) : 0;
    if (x < 0) x = 0; if (x >= UI_W) x = UI_W - 1;
    if (y < 0) y = 0; if (y >= UI_H) y = UI_H - 1;
    *lx = x; *ly = y;
}

static void tp_read_absinfo(int fd)
{
    if (g_tp_absinfo_done) return;
    g_tp_absinfo_done = 1;
    struct input_absinfo a;
    memset(&a, 0, sizeof(a));
    if (ioctl(fd, EVIOCGABS(ABS_MT_POSITION_X), &a) == 0 && a.maximum > a.minimum) {
        g_tp_min_x = a.minimum; g_tp_max_x = a.maximum;
    } else if (ioctl(fd, EVIOCGABS(ABS_X), &a) == 0 && a.maximum > a.minimum) {
        g_tp_min_x = a.minimum; g_tp_max_x = a.maximum;
    }
    memset(&a, 0, sizeof(a));
    if (ioctl(fd, EVIOCGABS(ABS_MT_POSITION_Y), &a) == 0 && a.maximum > a.minimum) {
        g_tp_min_y = a.minimum; g_tp_max_y = a.maximum;
    } else if (ioctl(fd, EVIOCGABS(ABS_Y), &a) == 0 && a.maximum > a.minimum) {
        g_tp_min_y = a.minimum; g_tp_max_y = a.maximum;
    }
    LOG_I("touch abs x=[%d,%d] y=[%d,%d]", g_tp_min_x, g_tp_max_x, g_tp_min_y, g_tp_max_y);
}

static void wifi_hot_tap(int x, int y)
{
    /* T5.28: 屏保/熄屏态触摸只唤醒回主屏，不触发 dashboard 应用入口（识字/查单词） */
    if (g_stby_state != 0) {
        g_key_evt = 1;
        g_tap_dirty = 1;
        return;
    }
    /* 识字页已开：点击交给识字页分发 */
    if (g_lit_active) { g_key_evt = 0; lit_card_tap(x, y); return; }
    /* 查词结果卡已开：点击交给查词卡分发（美音/英音/关闭） */
    if (g_word_active) { g_key_evt = 0; word_card_tap(x, y); return; }
    /* 关于本机版本弹窗已开：点按任意处返回设置中心 */
    if (g_about_active) { g_key_evt = 0; about_page_tap(x, y); return; }
    /* 日期与时间子页已开：所有点击交给时间页分发 */
    if (g_time_edit_active) { g_key_evt = 0; time_page_tap(x, y); return; }
    /* 设置中心已开：所有点击交给设置页分发（返回 / WiFi 卡） */
    if (g_settings_active) { g_key_evt = 0; settings_tap(x, y); return; }
    /* WiFi 子页已开：点击交给页面状态机（键盘/列表/按钮）；本次输入已消费，
     * 清 key_evt 避免同轮 key_activity 把弹窗当普通触摸关掉 */
    if (g_wifi_overlay_active) {
        g_key_evt = 0;
        wifi_page_tap(x, y);
        return;
    }
    if (screen_is_off()) return;               /* 熄屏态触摸只点亮、不进设置 */
    /* S5.2：四张状态卡仍为纯展示；设置中心唯一用户入口 = 长按 HOME 0.5s。
     * 查单词应用图标是独立入口，不经过语音助手对话，避免与 TTS 交互打架。 */
    if (x >= g_dash_word_x0 && x <= g_dash_word_x1 &&
        y >= g_dash_word_y0 && y <= g_dash_word_y1) {
        g_key_evt = 0;
        word_lookup_start(NULL);
        LOG_I("word app opened by dashboard icon (%d,%d)", x, y);
    } else if (x >= g_dash_lit_x0 && x <= g_dash_lit_x1 &&
               y >= g_dash_lit_y0 && y <= g_dash_lit_y1) {
        g_key_evt = 0;
        lit_open();
        LOG_I("lit app opened by dashboard icon (%d,%d)", x, y);
    }
}
/* T5.22: 按下/抬起的公共反馈处理，仅在 SYN_REPORT 帧边界调用，
 * 起点与终点均取当帧最终坐标，彻底避免沿用上一次触摸遗留坐标。 */
static void tp_press_begin(int lx, int ly)
{
    g_tp_down = 1; g_tp_down_ms = mono_ms();
    g_tp_pressed = 1; g_tap_dirty = 1;
    g_tp_start_x = lx; g_tp_start_y = ly;
    g_tp_press_x = lx; g_tp_press_y = ly;
    g_tp_start_valid = 1;
    g_tp_pending_down = 0; g_tp_pending_up = 0; g_tp_moved_since_sync = 0;
}

static void tp_press_end(int lx, int ly)
{
    int d2 = (lx - g_tp_start_x) * (lx - g_tp_start_x) +
             (ly - g_tp_start_y) * (ly - g_tp_start_y);
    g_tp_down = 0; g_tp_pressed = 0; g_tap_dirty = 1;
    g_tp_pending_down = 0; g_tp_pending_up = 0; g_tp_moved_since_sync = 0;
    LOG_I("tp end (%d,%d) start=(%d,%d) d2=%d valid=%d off=%d",
           lx, ly, g_tp_start_x, g_tp_start_y, d2, g_tp_start_valid, screen_is_off());
    if (g_tp_start_valid && d2 <= TP_TAP_MOVE_MAX * TP_TAP_MOVE_MAX)
        wifi_hot_tap((lx + g_tp_start_x) / 2, (ly + g_tp_start_y) / 2);
    g_tp_start_valid = 0;
}

static void wakeup_trigger_from_off(void)
{
    int fd = open("/tmp/xiaozhi_wakeup_trigger", O_WRONLY | O_CREAT | O_TRUNC, 0644);
    if (fd >= 0) { (void)write(fd, "1\n", 2); close(fd); }
    /* g_key_evt 只在 g_stby_state!=0 时走 draw_ui 的恢复分支；若背光是被别的
     * 路径置 0（stub 状态仍为亮屏态），这里补一次点亮，避免「唤醒了但屏还是黑的」。
     * sair 占用屏幕时由它独占 bl_power，stub 不写 brightness。 */
    if (!owner_is_active() && bl_get() == 0)
        bl_set(g_bl_saved > 0 ? g_bl_saved : 200);
}
static void top_touch_poll(void)
{
    if (g_top_fd < 0) {
        g_top_fd = open("/dev/input/event2", O_RDONLY | O_NONBLOCK);
        if (g_top_fd < 0) return;
        tp_read_absinfo(g_top_fd);
    }
    uint64_t now = mono_ms();
    if (!g_tp_boot_inited) { g_tp_boot_inited = 1; g_tp_boot_ms = now; }
    int boot_guard = (now - g_tp_boot_ms < 5000); /* goodix gt1x 上电初期幻影事件保护（覆盖 3.5s 开机动画） */
    /* 抬起事件丢失兜底：2s 仍处按下态则强制释放，避免按钮高亮与起点永久粘滞 */
    if (g_tp_down && now - g_tp_down_ms > 2000) {
        g_tp_down = 0; g_tp_pressed = 0; g_tp_start_valid = 0;
        g_tp_pending_down = 0; g_tp_pending_up = 0; g_tp_moved_since_sync = 0;
        g_tap_dirty = 1;
        LOG_W("touch press stuck, force release");
    }
    unsigned char ev[16 * 16];
    ssize_t n;
    while ((n = read(g_top_fd, ev, sizeof(ev))) >= 16) {
        for (ssize_t off = 0; off + 16 <= n; off += 16) {
            uint16_t type = (uint16_t)(ev[off + 8] | (ev[off + 9] << 8));
            uint16_t code = (uint16_t)(ev[off + 10] | (ev[off + 11] << 8));
            int32_t val = (int32_t)((uint32_t)ev[off + 12] | ((uint32_t)ev[off + 13] << 8) |
                          ((uint32_t)ev[off + 14] << 16) | ((uint32_t)ev[off + 15] << 24));

            /* T5.22: 一帧事件先累积 pending，SYN_REPORT 到达时再用当帧最终坐标
             * 统一定起点/终点，避免按下事件先到时沿用上一次触摸遗留坐标。 */
            if (type == EV_SYN) {
                if (code == SYN_REPORT) {
                    int lx, ly; tp_map_logical(&lx, &ly);
                    if (g_tp_pending_down && !g_tp_down && g_tp_have_xy) {
                        tp_press_begin(lx, ly);
                    } else if (g_tp_down && !g_tp_pending_up && g_tp_moved_since_sync) {
                        g_tp_press_x = lx; g_tp_press_y = ly; g_tap_dirty = 1;
                    }
                    if (g_tp_pending_up && g_tp_down) tp_press_end(lx, ly);
                    g_tp_pending_down = 0; g_tp_pending_up = 0; g_tp_moved_since_sync = 0;
                }
                continue;
            }
            if (type == EV_ABS) {
                if (boot_guard) continue;
                if (code == ABS_MT_POSITION_X || code == ABS_X) {
                    g_tp_raw_x = val; g_tp_have_xy = 1; g_tp_moved_since_sync = 1;
                } else if (code == ABS_MT_POSITION_Y || code == ABS_Y) {
                    g_tp_raw_y = val; g_tp_have_xy = 1; g_tp_moved_since_sync = 1;
                } else if (code == ABS_MT_TRACKING_ID) {
                    if (val >= 0) { if (!g_tp_down) g_tp_pending_down = 1; }
                    else { if (g_tp_down) g_tp_pending_up = 1; }
                }
                continue;
            }
            if (type == EV_KEY && code == BTN_TOUCH) {
                if (boot_guard) continue;
                if (val == 1) { if (!g_tp_down) g_tp_pending_down = 1; }
                else if (val == 0) { if (g_tp_down) g_tp_pending_up = 1; }
                continue;
            }
            if (type != EV_KEY) continue;
            /* HOME「O」长按 = 设备端进入 WiFi 设置的入口（sair 对 HOME 长按无额外语义，
             * 音量键有连续调节、顶部键有唤醒 toggle，都不适合复用） */
            if (code == WIFI_ENTRY_KEY_CODE) {
                if (val == 1) {
                    if (!g_wifi_key_down) {
                        g_wifi_key_down = 1;
                        g_wifi_key_down_ms = now;
                        g_wifi_key_fired = 0;
                        LOG_I("HOME key down (long-press entry armed)");
                    }
                } else if (val == 0) {
                    g_wifi_key_down = 0;
                }
                continue;
            }
            if (code != TOP_TOUCH_KEY_CODE || val != 1) continue;
            if (now - g_top_last_ms < 500) continue;
            g_top_last_ms = now;
            if (screen_wake_gesture()) {
                g_key_evt = 1;
                wakeup_trigger_from_off();
                LOG_I("top touch wake from screen off (bl_power chain)");
            }
        }
    }
}

/* HOME 键长按时长检查：由 ui_thread 每 200ms 调一次，避免在主线程 get_msg 里做 */
static void wifi_entry_tick(void)
{
    if (!g_wifi_key_down || g_wifi_key_fired) return;
    if (mono_ms() - g_wifi_key_down_ms < WIFI_ENTRY_HOLD_MS) return;
    g_wifi_key_fired = 1;
    if (g_native_dialog_active) return; /* 覆盖层已开着，不重复打开 */
    settings_open();
    LOG_I("settings opened by HOME long press");
}

/* 熄屏态补唤醒：供 0x39 IPC 与 event2 顶部触摸共用 */
static void screen_off_wake_check(void)
{
    if (screen_wake_gesture()) {
        g_key_evt = 1;
        wakeup_trigger_from_off();
        LOG_I("wake trigger from screen off");
    }
}

/* 原厂 launcher_scene_poweroff 播完 shut_down.swf 后由 applib 退出、manager 断电；
 * 替换 launcher 后该链断掉，必须由 stub 自己完成最后的 /sbin/poweroff -f。
 * 直接走绝对路径绕过 /var/upgrade/poweroff 的伪低电拦截脚本。
 * P1 加固：设备 /etc/inittab 的 shutdown hook 已注释（无 safe_shutdown.sh），
 * -f 直接断电会跳过 VFAT 落盘，曾导致下次上电 /mnt/udisk 未挂载、launcher/sair
 * 未自启。先关掉仍持有 /mnt/udisk 日志 fd 的后台进程，再 sync + umount 后断电。 */
static void shutdown_execute_poweroff(void)
{
    g_poweroff_at_ms = 0;
    g_shutdown_until_ms = mono_ms() + 60000; /* 断电失败也保持关机画面 */
    LOG_I("shutdown clean unmount + /sbin/poweroff -f");
    system("killall xwebd sair_main xwplug-battery xwplug-files xwplug-procs xwplug-bat-c 2>/dev/null");
    sync();
    if (umount("/mnt/udisk") != 0)
        umount2("/mnt/udisk", MNT_DETACH); /* launcher 常驻字库 mmap 时退化为 lazy detach */
    sync();
    system("/sbin/poweroff -f");
    sleep(2);
}

static void shutdown_schedule_poweroff(uint64_t delay_ms)
{
    if (g_poweroff_at_ms) return;
    g_poweroff_at_ms = mono_ms() + delay_ms;
    LOG_I("shutdown poweroff scheduled in %llums", (unsigned long long)delay_ms);
}

static void fx_boot_start(void)
{
    g_boot_until_ms = mono_ms() + FX_BOOT_MS;
    char wav[128];
    int idx = rand() % 6;
    snprintf(wav, sizeof(wav), FX_BOOT_WAV_PATTERN, idx);
    int r = sound_fx_play_wav(wav);
    LOG_I("boot fx start wav=%s ret=%d", wav, r);
}

static void fx_shutdown_start(void)
{
    g_shutdown_until_ms = mono_ms() + FX_SHUTDOWN_MS;
    int r = sound_fx_play_wav(FX_QUIT_WAV);
    LOG_I("shutdown fx start wav=%s ret=%d", FX_QUIT_WAV, r);
    shutdown_schedule_poweroff(FX_SHUTDOWN_MS + FX_POWEROFF_EXTRA_MS);
}

static void fx_shutdown_screen_only(void)
{
    /* MCP 路径：云端 TTS 已在说"关机啦，晚安～"，不叠 quit.wav，仅常驻关机画面 */
    g_shutdown_until_ms = mono_ms() + FX_MCP_SHUTDOWN_MS;
    shutdown_schedule_poweroff(FX_MCP_SHUTDOWN_MS);
    LOG_I("mcp shutdown screen start (no wav)");
}

/* ---- T5.12-P3 查单词结果卡（有道 jsonapi + 矢量 IPA 音标 + 美/英音按钮） ----
 * 数据源：dict.youdao.com/jsonapi?q=<word>&dicts=... 一次返回
 *   usphone/ukphone（音标）+ usspeech/ukspeech（美/英音参数）。
 * 网络请求走 detached pthread + 状态文件，不阻塞 ui_thread（沿用 T5.10 模式）。 */
#define WORD_STATE_PATH "/var/upgrade/.word_state"
#define WORD_CARD_MS 30000
static uint64_t g_word_until_ms = 0;
static char g_word_text[40] = "";
static char g_word_us[64] = "";
static char g_word_uk[64] = "";
static char g_word_def[384] = "";
static char g_word_us_url[96] = "";
static char g_word_uk_url[96] = "";
static int g_word_busy = 0;
/* 美音/英音按钮热区（逻辑坐标，draw 时更新） */
static int g_word_us_x0=0,g_word_us_y0=0,g_word_us_x1=0,g_word_us_y1=0;
static int g_word_uk_x0=0,g_word_uk_y0=0,g_word_uk_x1=0,g_word_uk_y1=0;
static int g_word_close_x0=0,g_word_close_y0=0,g_word_close_x1=0,g_word_close_y1=0;

static void word_state_write(const char *s)
{
    int fd = open(WORD_STATE_PATH, O_WRONLY | O_CREAT | O_TRUNC, 0644);
    if (fd >= 0) { write(fd, s, strlen(s)); close(fd); }
}

/* 极简 JSON 字符串字段提取：找 "key":"value"，支持 \" 转义 */
static int json_str(const char *j, const char *key, char *out, int n)
{
    char pat[48];
    snprintf(pat, sizeof(pat), "\"%s\"", key);
    const char *p = strstr(j, pat);
    if (!p) return 0;
    p += strlen(pat);
    while (*p == ' ' || *p == ':' || *p == '\t') p++;
    if (*p == '[') p++; /* 兼容 "i":["..."] 数组首元素 */
    while (*p == ' ' || *p == '\t') p++;
    if (*p != '"') return 0;
    p++;
    int k = 0;
    while (*p && *p != '"' && k < n - 1) {
        if (*p == '\\' && p[1]) { p++; }
        /* 按 UTF-8 字符边界截断，避免半截多字节序列在渲染时变成 '?' */
        unsigned char c = (unsigned char)*p;
        int clen = (c < 0x80) ? 1 : ((c & 0xE0) == 0xC0) ? 2 : ((c & 0xF0) == 0xE0) ? 3 : 4;
        if (k + clen > n - 1) break;
        for (int j = 0; j < clen && p[j]; j++) out[k++] = p[j];
        p += clen;
    }
    out[k] = 0;
    return k > 0;
}

/* URL 编码（a-z0-9 原样，其它 %XX） */
static void url_encode(const char *s, char *out, int n)
{
    int k = 0;
    for (const unsigned char *p = (const unsigned char *)s; *p && k < n - 4; p++) {
        if ((*p >= 'a' && *p <= 'z') || (*p >= 'A' && *p <= 'Z') ||
            (*p >= '0' && *p <= '9') || *p == '-' || *p == '_') out[k++] = (char)*p;
        else { k += snprintf(out + k, n - k, "%%%02X", *p); }
    }
    out[k] = 0;
}

/* 中文语音查词：有道 suggest 返回首个英文释义（如「你好」→ "hello; hi"） */
static int suggest_to_english(const char *zh, char *out, size_t out_n)
{
    char enc[256], url[512], resp[4096] = "";
    url_encode(zh, enc, sizeof(enc));
    snprintf(url, sizeof(url),
             "http://dict.youdao.com/suggest?num=2&doctype=json&q=%s", enc);
    char cmd[640];
    snprintf(cmd, sizeof(cmd), "wget -q -O - -T 6 '%s' 2>/dev/null", url);
    FILE *fp = popen(cmd, "r");
    if (fp) {
        size_t n = fread(resp, 1, sizeof(resp) - 1, fp);
        resp[n] = 0;
        pclose(fp);
    }
    char explain[160] = "";
    if (!json_str(resp, "explain", explain, sizeof(explain))) return 0;
    /* 取 explain 里首个纯字母英文单词（跳过 "int." 等词性前缀） */
    const char *p = explain;
    while (*p) {
        if ((*p >= 'a' && *p <= 'z') || (*p >= 'A' && *p <= 'Z')) {
            size_t k = 0;
            while (p[k] && ((p[k] >= 'a' && p[k] <= 'z') || (p[k] >= 'A' && p[k] <= 'Z')) &&
                   k < out_n - 1) {
                out[k] = (char)((p[k] >= 'A' && p[k] <= 'Z') ? p[k] - 'A' + 'a' : p[k]);
                k++;
            }
            out[k] = 0;
            if (k >= 2) return 1;
            p += k;
        } else p++;
    }
    return 0;
}

static void *word_query_thread(void *arg)
{
    char *word = (char *)arg;
    char enc[256], url[512], resp[4096] = "";
    /* 含中文（UTF-8 >= 0x80）先经有道 suggest 翻成英文单词 */
    int has_zh = 0;
    for (const unsigned char *p = (const unsigned char *)word; *p; p++)
        if (*p >= 0x80) { has_zh = 1; break; }
    if (has_zh) {
        char en[64] = "";
        if (suggest_to_english(word, en, sizeof(en))) {
            LOG_I("word translated zh='%s' -> en='%s'", word, en);
            snprintf(g_word_query_src, sizeof(g_word_query_src), "%s", word);
            free(word);
            word = strdup(en);
            if (!word) { g_word_busy = 0; word_state_write("FAIL"); return NULL; }
        } else {
            LOG_W("word translate fail zh='%s'", word);
            snprintf(g_word_text, sizeof(g_word_text), "%s", word);
            snprintf(g_word_us, sizeof(g_word_us), "--");
            snprintf(g_word_uk, sizeof(g_word_uk), "--");
            g_word_def[0] = 0;
            word_state_write("FAIL");
            g_word_busy = 0;
            free(word);
            return NULL;
        }
    } else {
        g_word_query_src[0] = 0;
    }
    url_encode(word, enc, sizeof(enc));
    /* dicts 参数固定，URL-encode 后作为查询串 */
    snprintf(url, sizeof(url),
             "http://dict.youdao.com/jsonapi?q=%s&dicts=%%7B%%22count%%22%%3A1%%2C%%22dicts%%22%%3A%%5B%%5B%%22ec%%22%%5D%%5D%%7D",
             enc);
    char cmd[640];
    snprintf(cmd, sizeof(cmd), "wget -q -O - -T 6 '%s' 2>/dev/null", url);
    FILE *fp = popen(cmd, "r");
    if (fp) {
        size_t n = fread(resp, 1, sizeof(resp) - 1, fp);
        resp[n] = 0;
        pclose(fp);
    }
    char us[64] = "", uk[64] = "", uss[96] = "", uks[96] = "", def[384] = "";
    int ok = json_str(resp, "usphone", us, sizeof(us)) &&
             json_str(resp, "ukphone", uk, sizeof(uk));
    if (ok) {
        json_str(resp, "usspeech", uss, sizeof(uss));
        json_str(resp, "ukspeech", uks, sizeof(uks));
        json_str(resp, "i", def, sizeof(def)); /* 首条中文释义 */
        snprintf(g_word_us, sizeof(g_word_us), "%s", us);
        snprintf(g_word_uk, sizeof(g_word_uk), "%s", uk);
        snprintf(g_word_def, sizeof(g_word_def), "%s", def);
        snprintf(g_word_us_url, sizeof(g_word_us_url),
                 "http://dict.youdao.com/dictvoice?audio=%s", uss[0] ? uss : enc);
        snprintf(g_word_uk_url, sizeof(g_word_uk_url),
                 "http://dict.youdao.com/dictvoice?audio=%s", uks[0] ? uks : enc);
        snprintf(g_word_text, sizeof(g_word_text), "%s", word);
        word_state_write("OK");
        LOG_I("word query ok word=%s us=%s uk=%s", word, us, uk);
    } else {
        snprintf(g_word_text, sizeof(g_word_text), "%s", word);
        snprintf(g_word_us, sizeof(g_word_us), "--");
        snprintf(g_word_uk, sizeof(g_word_uk), "--");
        g_word_def[0] = 0;
        word_state_write("FAIL");
        LOG_W("word query fail word=%s resp_len=%d", word, (int)strlen(resp));
    }
    g_word_busy = 0;
    free(word);
    return NULL;
}

/* 与 sair 共享的语音查词模式开关：1=只说要查的词，不进语音助手对话 */
static void word_mode_file(int on)
{
    FILE *fp = fopen("/tmp/fx_word_mode", "w");
    if (fp) { fprintf(fp, "%d\n", on ? 1 : 0); fclose(fp); }
}

static void word_voice_start(void)
{
    g_word_active = 1;
    g_word_voice_wait = 1;
    g_word_input_active = 0;
    g_word_until_ms = mono_ms() + 60000; /* 等用户唤醒说话，给足 60s */
    g_native_dialog_active = 1;
    word_mode_file(1);
    word_state_write("VOICE_WAIT");
    LOG_I("word voice mode on (wait ASR)");
}

static void word_lookup_start(const char *word)
{
    /* NULL = 从 dashboard 查词图标打开，复用最近查过的词，默认 hello */
    if (!word || !word[0]) word = g_word_text[0] ? g_word_text : "hello";
    g_word_active = 1;
    g_word_voice_wait = 0;
    g_word_input_active = 0;
    word_mode_file(0);
    g_word_until_ms = mono_ms() + WORD_CARD_MS;
    g_native_dialog_active = 1; /* 视为活动，查词卡期间不熄屏 */
    snprintf(g_word_text, sizeof(g_word_text), "%s", word);
    g_word_us[0] = g_word_uk[0] = g_word_def[0] = 0;
    g_word_us_url[0] = g_word_uk_url[0] = 0;
    ipa_font_load(); /* 懒加载 24px IPA 字库，失败自动回退 5x7 字形 */
    if (g_word_busy) return;
    g_word_busy = 1;
    word_state_write("LOADING");
    char *copy = strdup(word);
    if (!copy) { g_word_busy = 0; word_state_write("FAIL"); return; }
    pthread_t tid;
    pthread_attr_t attr;
    pthread_attr_init(&attr);
    pthread_attr_setdetachstate(&attr, PTHREAD_CREATE_DETACHED);
    if (pthread_create(&tid, &attr, word_query_thread, copy) != 0) {
        g_word_busy = 0;
        free(copy);
        word_state_write("FAIL");
        LOG_E("word query thread create failed");
    }
    pthread_attr_destroy(&attr);
}

static void word_card_close(const char *why)
{
    if (!g_word_active) return;
    g_word_active = 0;
    g_word_input_active = 0;
    g_word_voice_wait = 0;
    g_word_until_ms = 0;
    g_native_dialog_active = 0;
    word_mode_file(0);
    word_state_write("CLOSED");
    LOG_I("word card close (%s)", why);
}

static void word_card_tick(void)
{
    /* 不设自动超时退出：仅短按 HOME 返回 dashboard */
    (void)0;
}

/* ---- 查词输入页：复用 QWERTY 键位热区数组，输入任意英文单词 ---- */
static void word_input_draw(void)
{
    uint16_t card = g_pal.card, edge = g_pal.edge, ink = g_pal.ink;
    uint16_t muted = g_pal.muted, accent = g_pal.accent;
    overlay_bg_init(OVERLAY_BG_WORD);
    settings_dim_region(0, 64, ov_dark() ? 205 : 24);
    fb_rect(0, 63, UI_W, 1, edge);
    const uint8_t *wic = (g_ui_theme == 2) ? g_dash_set_icon_word_dark : g_dash_set_icon_word;
    dash_blit_rgba(wic, DASH_SET_ICON_SZ, DASH_SET_ICON_SZ, 20, 8);
    dash_title_text(80, 14, "查单词", ov_title());
    /* 关闭统一用短按 HOME，不再绘制 X 按钮 */

    /* 输入框：42x50 抗锯齿大字显示真实大小写，长词回退 18px 小字 */
    settings_card(40, 84, 720, 60, card, accent);
    if (g_word_input_buf[0]) {
        if (dash_big_width(g_word_input_buf) <= 680)
            dash_big_center(400, 89, g_word_input_buf, ink, 0);
        else
            dash_text(60, 104, g_word_input_buf, ink, 0);
    } else {
        dash_text(60, 104, "输入英文单词", muted, 0);
    }
    dash_tiny_text(44, 152, "输入后点查询 查看音标与发音", muted);

    /* 三行字母：小写/大写切换 */
    static const char *rows[3] = {"QWERTYUIOP", "ASDFGHJKL", "ZXCVBNM"};
    const int kh = 52, gap = 6, kw = 68, ky0 = 176;
    g_kb_key_n = 0;
    for (int r = 0; r < 3; r++) {
        const char *rs = rows[r];
        int len = (int)strlen(rs);
        int total = len * kw + (len - 1) * gap;
        int ox = (UI_W - total) / 2;
        int ky = ky0 + r * (kh + gap);
        for (int c = 0; c < len; c++) {
            int kx = ox + c * (kw + gap);
            settings_card(kx, ky, kw, kh, card, edge);
            char lab[2] = {rs[c], 0};
            dash_text_center(kx + kw / 2, ky + (kh - DASH_SMALL_H) / 2, lab, ink, 0);
            int k = g_kb_key_n++;
            /* 热区外扩 3px（键间 gap=6 刚好接壤），手指偏移容错 */
            g_kb_key_x0[k]=kx-3; g_kb_key_y0[k]=ky-3;
            g_kb_key_x1[k]=kx+kw+3; g_kb_key_y1[k]=ky+kh+3;
            g_kb_key_ch[k] = g_word_input_upper ? rs[c] : (char)(rs[c] - 'A' + 'a');
        }
    }
    const int fy = ky0 + 3 * (kh + gap) + 4;
    struct { const char *lab; unsigned char fn; int w; } fkeys[] = {
        {"Del", KB_FN_DEL, 80}, {"Clr", KB_FN_CLR, 80}, {"Space", KB_FN_SPACE, 100},
        {"A/a", KB_FN_SHIFT, 80}, {"查询", KB_FN_OK, 130}, {"返回", KB_FN_BACK, 100},
    };
    int fx = (UI_W - 640) / 2;
    for (unsigned i = 0; i < sizeof(fkeys)/sizeof(fkeys[0]); i++) {
        overlay_btn(fx, fy, fkeys[i].w, kh, fkeys[i].lab,
                    fkeys[i].fn == KB_FN_OK ? accent : edge,
                    fkeys[i].fn == KB_FN_OK ? accent : ink);
        int k = g_kb_key_n++;
        g_kb_key_x0[k]=fx-3; g_kb_key_y0[k]=fy-3;
        g_kb_key_x1[k]=fx+fkeys[i].w+3; g_kb_key_y1[k]=fy+kh+3;
        g_kb_key_ch[k] = (char)fkeys[i].fn;
        fx += fkeys[i].w + 8;
    }
}

static void word_input_tap(int x, int y)
{
    g_word_until_ms = mono_ms() + WORD_CARD_MS;
    for (int i = 0; i < g_kb_key_n; i++) {
        if (x < g_kb_key_x0[i] || x > g_kb_key_x1[i] ||
            y < g_kb_key_y0[i] || y > g_kb_key_y1[i]) continue;
        unsigned char ch = (unsigned char)g_kb_key_ch[i];
        int len = (int)strlen(g_word_input_buf);
        if (ch >= 'a' && ch <= 'z' || ch >= 'A' && ch <= 'Z') {
            if (len < (int)sizeof(g_word_input_buf) - 1) {
                g_word_input_buf[len] = (char)ch;
                g_word_input_buf[len + 1] = 0;
            }
        } else if (ch == KB_FN_DEL && len > 0) {
            g_word_input_buf[len - 1] = 0;
        } else if (ch == KB_FN_CLR) {
            g_word_input_buf[0] = 0;
        } else if (ch == KB_FN_SPACE && len < (int)sizeof(g_word_input_buf) - 1) {
            g_word_input_buf[len] = ' ';
            g_word_input_buf[len + 1] = 0;
        } else if (ch == KB_FN_SHIFT) {
            g_word_input_upper = !g_word_input_upper;
        } else if (ch == KB_FN_OK) {
            if (g_word_input_buf[0]) {
                char q[40];
                snprintf(q, sizeof(q), "%s", g_word_input_buf);
                g_word_input_active = 0;
                word_lookup_start(q);
                LOG_I("word input query: %s", q);
            }
        } else if (ch == KB_FN_BACK) {
            g_word_input_active = 0;
            word_card_close("input-back");
        }
        return;
    }
}

/* 语音查词等待态：提示用户只说要查的内容（如「你好」），由 sair 拦截 ASR 后转发 */
static void word_voice_draw(void)
{
    uint16_t edge = g_pal.edge, accent = g_pal.accent;
    overlay_bg_init(OVERLAY_BG_WORD);
    const int X = 40, Y = 40, W = 720, H = 400;
    overlay_panel(X, Y, W, H);
    fb_round_rect(X + 1, Y + 1, W - 2, 3, 1, accent);
    const uint8_t *wic = (g_ui_theme == 2) ? g_dash_set_icon_word_dark : g_dash_set_icon_word;
    dash_blit_rgba(wic, DASH_SET_ICON_SZ, DASH_SET_ICON_SZ, X + 20, Y + 10);
    dash_title_text(X + 76, Y + 16, "查单词", ov_title());
    fb_rect(X + 30, Y + 66, W - 60, 1, edge);
    /* 热区 = 视觉框外扩 4px（相邻框间隙 8px，热区刚好接壤不重叠） */
    g_word_chg_x0 = X + W - 184; g_word_chg_y0 = Y + 2;
    g_word_chg_x1 = X + W - 72;  g_word_chg_y1 = Y + 66;
    overlay_btn(X + W - 180, Y + 6, 104, 56, "换词", accent, accent);

    const uint8_t *big_ic = (g_ui_theme == 2) ? g_dash_icon_word_dark : g_dash_icon_word;
    dash_blit_rgba(big_ic, DASH_ICON_SZ, DASH_ICON_SZ, UI_W / 2 - DASH_ICON_SZ / 2, Y + 160);
}

/* T5.24: 音标按词典惯例用 [] 围起；若数据源已带方括号则先剥离，避免 [[...]] */
static void word_wrap_ipa(const char *src, char *dst, size_t n)
{
    if (!dst || n < 3) return;
    dst[0] = 0;
    if (!src || !*src || src[0] == '-') return;
    while (*src == '[') src++;
    size_t len = strlen(src);
    while (len > 0 && (src[len - 1] == ']' || src[len - 1] == ' ')) len--;
    if (len == 0) return;
    snprintf(dst, n, "[%.*s]", (int)len, src);
}

/* 前向声明（抗锯齿 tint 混合定义在下方绘制区） */
static void dash_blit_tint(const uint8_t *alpha, int w, int h, int ox, int oy, uint16_t color);

/* 查词释义：18x20 抗锯齿中英点阵（GBFA），中文 +2px 字距、ASCII 按墨宽推进；最多三行。
 * 超出容量时先算后排，在末行留出「...」并回退半截字符，避免停在「<」这类残缺处。
 * 字库缺失时回退 16px GBF16 点阵 + 5x7 ASCII。 */
struct word_def_glyph { uint32_t cp; int x, y, adv; };
static int word_def_draw(int x0, int y0, int max_w, int max_lines, uint16_t color, const char *s)
{
    if (!g_fb || !s || !s[0]) return 0;
    aa_ensure(AA_MAIN);
    int px = g_gb_px ? g_gb_px : 16;
    int s_ascii = 2, line_h = AA_MAIN_H + 1;
    int x = x0, y = y0, line = 1;
    const unsigned char *p = (const unsigned char *)s;
    struct word_def_glyph gs[160];
    int n = 0, truncated = 0;
    const int dot_w = 3 * (6 * s_ascii + 1); /* "..." 预留宽度 */
    while (*p) {
        uint32_t cp = utf8_next(&p);
        if (cp == '\n') {
            if (line >= max_lines) { truncated = 1; break; }
            line++; x = x0; y += line_h; continue;
        }
        int adv = (cp >= 0x80) ? (px + 2) : (6 * s_ascii + 1);
        const uint8_t *g = aa_lookup(AA_MAIN, cp, &adv);
        if (g && adv == 0) adv = aa_ink_adv(g, AA_MAIN_W, AA_MAIN_H);
        if (g && adv > AA_MAIN_W + 2) adv = AA_MAIN_W + 2;
        if (x + adv > x0 + max_w) {
            if (line >= max_lines) { truncated = 1; break; }
            line++; x = x0; y += line_h;
        }
        if (n < (int)(sizeof(gs) / sizeof(gs[0]))) {
            gs[n].cp = cp; gs[n].x = x; gs[n].y = y; gs[n].adv = adv;
            n++;
        } else {
            truncated = 1;
            break;
        }
        x += adv;
    }
    /* 末行为「...」腾出空间，并丢弃因此溢出的末尾字形（不画半截字符） */
    while (truncated && n > 0 && gs[n - 1].y == y0 + (line - 1) * line_h &&
           gs[n - 1].x + gs[n - 1].adv > x0 + max_w - dot_w) {
        n--;
    }
    for (int i = 0; i < n; i++) {
        uint32_t cp = gs[i].cp;
        const uint8_t *g = aa_lookup(AA_MAIN, cp, NULL);
        if (g) {
            dash_blit_tint(g, AA_MAIN_W, AA_MAIN_H, gs[i].x, gs[i].y, color);
        } else if (cp < 0x80) {
            char tmp[2] = {(char)cp, 0};
            fb_ascii(gs[i].x, gs[i].y + 2, s_ascii, color, tmp);
        } else {
            const uint8_t *bg = gb_lookup(cp);
            if (bg) fb_glyph_n(gs[i].x, gs[i].y, color, bg, px);
            else fb_ascii(gs[i].x, gs[i].y + 2, s_ascii, color, "?");
        }
    }
    if (truncated) {
        int dx = x0 + max_w - dot_w;
        int dy = y0 + (line - 1) * line_h;
        for (int k = 0; k < 3; k++)
            fb_ascii(dx + k * (6 * s_ascii + 1), dy + 2, s_ascii, color, ".");
    }
    return line;
}

static void word_card_draw(void)
{
    if (g_word_input_active) { word_input_draw(); return; }
    if (g_word_voice_wait) { word_voice_draw(); return; }
    uint16_t edge = g_pal.edge, ink = g_pal.ink;
    uint16_t muted = g_pal.muted, accent = g_pal.accent;
    overlay_bg_init(OVERLAY_BG_WORD); /* 音标字形与背景直接混合，g_draw_shadow 已置 0 */

    /* 主卡片 720x400 居中（Y=40..440），层次：顶栏 / 单词 / 释义 / 音标 / 按钮 */
    const int X = 40, Y = 40, W = 720, H = 400;
    overlay_panel(X, Y, W, H);
    fb_round_rect(X + 1, Y + 1, W - 2, 3, 1, accent); /* 顶部强调条 */
    /* 顶栏：48px 彩色图标 + 36px 抗锯齿标题 + 分隔线 + 语音/换词/关闭 */
    const uint8_t *wic = (g_ui_theme == 2) ? g_dash_set_icon_word_dark : g_dash_set_icon_word;
    dash_blit_rgba(wic, DASH_SET_ICON_SZ, DASH_SET_ICON_SZ, X + 20, Y + 10);
    dash_title_text(X + 76, Y + 16, "查单词", ov_title());
    fb_rect(X + 30, Y + 66, W - 60, 1, edge);
    g_word_voice_x0 = X + W - 304; g_word_voice_y0 = Y + 2;
    g_word_voice_x1 = X + W - 184; g_word_voice_y1 = Y + 66;
    overlay_btn(X + W - 300, Y + 6, 112, 56, "语音", accent, accent);
    /* 热区 = 视觉框外扩 4px（相邻框间隙 8px，热区刚好接壤不重叠） */
    g_word_chg_x0 = X + W - 184; g_word_chg_y0 = Y + 2;
    g_word_chg_x1 = X + W - 72;  g_word_chg_y1 = Y + 66;
    overlay_btn(X + W - 180, Y + 6, 104, 56, "换词", accent, accent);

    /* 单词大字（42x50 SFNSRounded 抗锯齿居中，无深蓝阴影避免灰边发糊；长词自动缩 18px 小字） */
    if (dash_big_width(g_word_text) <= W - 80)
        dash_big_center(UI_W / 2, Y + 82, g_word_text, ink, 0);
    else
        dash_text_center(UI_W / 2, Y + 100, g_word_text, ink, 0);

    /* 中文释义（最多 3 行，18x20 抗锯齿中英点阵 + 深墨对比度，超长补「...」） */
    if (g_word_def[0])
        word_def_draw(X + 40, Y + 138, W - 80, 3, ov_def(), g_word_def);
    else
        word_def_draw(X + 40, Y + 138, W - 80, 1, ov_def(),
                      g_word_busy ? "正在查询..." : "");

    /* 音标两行：chip 标签「美」「英」+ 24px IPA 字库（[] 围起，符合词典惯例） */
    if (g_word_us[0] && g_word_us[0] != '-') {
        int ry[2] = {Y + 206, Y + 246};
        const char *tag[2] = {"美", "英"};
        char phon[2][80];
        word_wrap_ipa(g_word_us, phon[0], sizeof(phon[0]));
        word_wrap_ipa(g_word_uk, phon[1], sizeof(phon[1]));
        for (int k = 0; k < 2; k++) {
            /* 左侧圆角 chip */
            overlay_btn(X + 40, ry[k], 52, 34, tag[k], accent, accent);
            /* 24px 印刷体 IPA 音标 */
            if (phon[k][0]) fb_ipa_text(X + 108, ry[k] + 3, 4, ink, phon[k]);
        }
    } else if (!g_word_busy) {
        dash_text(X + 40, Y + 186, "未查到音标", muted, 0);
    }

    /* 两个发音按钮：热区覆盖整个框并向外扩 10px（两框间隙 20px，刚好不重叠） */
    const int BW = 300, BH = 68, BY = Y + 296, PAD = 10;
    int us_x = X + 50, uk_x = X + W - 50 - BW;
    g_word_us_x0 = us_x - PAD;        g_word_us_y0 = BY - PAD;
    g_word_us_x1 = us_x + BW + PAD;   g_word_us_y1 = BY + BH + PAD;
    settings_card(us_x, BY, BW, BH, g_pal.topbar, accent);
    dash_blit_rgba(g_dash_set_icon_volume, DASH_SET_ICON_SZ, DASH_SET_ICON_SZ, us_x + 18, BY + 10);
    dash_text(us_x + 78, BY + 22, "美音", accent, 0);

    g_word_uk_x0 = uk_x - PAD;        g_word_uk_y0 = BY - PAD;
    g_word_uk_x1 = uk_x + BW + PAD;   g_word_uk_y1 = BY + BH + PAD;
    settings_card(uk_x, BY, BW, BH, g_pal.topbar, accent);
    dash_blit_rgba(g_dash_set_icon_volume, DASH_SET_ICON_SZ, DASH_SET_ICON_SZ, uk_x + 18, BY + 10);
    dash_text(uk_x + 78, BY + 22, "英音", accent, 0);
    /* 底部提示 */
    dash_tiny_text(X + 40, Y + H - 28, "换词输入  查看音标与发音", muted);
}

/* ---- 发音播放：设备原生 libmusic_player_api（§2.4 已验证可播有道 MP3） ----
 * 缓存到 udisk /mnt/udisk/zhiban/tts_cache/（限 20 个文件，超出删最旧），
 * 播完用 mp_get_cur_time 停滞判定（沿用 sair platform_power.c 的实测结论）。 */
#define WORD_CACHE_DIR RES_ROOT "/tts_cache"
#define WORD_CACHE_MAX 20
typedef void *(*mp_open_fn)(void);
typedef int (*mp_handle_fn)(void *);
typedef int (*mp_set_file_fn)(void *, const char *);
typedef int (*mp_time_fn)(void *);

static void word_cache_prune(void)
{
    DIR *d = opendir(WORD_CACHE_DIR);
    if (!d) return;
    struct dirent *de;
    int n = 0;
    char oldest[128] = "";
    time_t oldest_t = 0;
    while ((de = readdir(d))) {
        if (de->d_name[0] == '.') continue;
        char p[160];
        snprintf(p, sizeof(p), "%s/%s", WORD_CACHE_DIR, de->d_name);
        struct stat st;
        if (stat(p, &st) != 0) continue;
        n++;
        if (!oldest[0] || st.st_mtime < oldest_t) {
            oldest_t = st.st_mtime;
            snprintf(oldest, sizeof(oldest), "%s", p);
        }
    }
    closedir(d);
    while (n > WORD_CACHE_MAX && oldest[0]) {
        unlink(oldest);
        n--;
        /* 简化：只删最旧一个，下次调用再继续 */
        break;
    }
}

static void *word_play_thread(void *arg)
{
    char *path = (char *)arg;
    void *lib = dlopen("libmusic_player_api.so", RTLD_NOW);
    if (!lib) {
        LOG_E("word play dlopen failed: %s", dlerror());
        free(path); return NULL;
    }
    mp_open_fn f_open = (mp_open_fn)dlsym(lib, "mp_open");
    mp_set_file_fn f_set = (mp_set_file_fn)dlsym(lib, "mp_set_file");
    mp_handle_fn f_play = (mp_handle_fn)dlsym(lib, "mp_play");
    mp_handle_fn f_stop = (mp_handle_fn)dlsym(lib, "mp_stop");
    mp_handle_fn f_close = (mp_handle_fn)dlsym(lib, "mp_close");
    mp_time_fn f_cur = (mp_time_fn)dlsym(lib, "mp_get_cur_time");
    if (!f_open || !f_set || !f_play || !f_stop || !f_close) {
        LOG_E("word play symbols missing");
        dlclose(lib); free(path); return NULL;
    }
    void *mp = f_open();
    if (!mp) {
        LOG_E("word play mp_open failed (music_player service?)");
        dlclose(lib); free(path); return NULL;
    }
    char url[256];
    snprintf(url, sizeof(url), "file://%s", path);
    if (f_set(mp, url) <= 0 || f_play(mp) < 0) {
        LOG_E("word play set/play failed: %s", path);
        f_close(mp); dlclose(lib); free(path); return NULL;
    }
    LOG_I("word play start: %s", path);
    /* 停滞判定播完（30s 兜底），与 sair platform_power.c 同款 */
    int prev = -1, stagnant = 0;
    for (int i = 0; i < 60; i++) {
        usleep(500 * 1000);
        int cur = f_cur ? f_cur(mp) : -1;
        stagnant = (cur == prev) ? stagnant + 1 : 0;
        prev = cur;
        if (stagnant >= 3 && (cur > 0 || i >= 6)) break;
    }
    f_stop(mp);
    f_close(mp);
    dlclose(lib);
    LOG_I("word play done: %s", path);
    free(path);
    return NULL;
}

static void word_play_url(const char *url, const char *tag)
{
    if (!url || !url[0]) return;
    mkdir(WORD_CACHE_DIR, 0755);
    char path[160];
    snprintf(path, sizeof(path), "%s/%s.mp3", WORD_CACHE_DIR, tag);
    /* 已缓存则直接播，否则下载（wget 失败则删残文件） */
    struct stat st;
    if (stat(path, &st) != 0 || st.st_size < 256) {
        char cmd[640];
        snprintf(cmd, sizeof(cmd), "wget -q -O '%s' -T 6 '%s' 2>/dev/null", path, url);
        if (system(cmd) != 0 || stat(path, &st) != 0 || st.st_size < 256) {
            unlink(path);
            LOG_W("word play download failed: %s", url);
            return;
        }
    }
    word_cache_prune();
    char *copy = strdup(path);
    if (!copy) return;
    pthread_t tid;
    pthread_attr_t attr;
    pthread_attr_init(&attr);
    pthread_attr_setdetachstate(&attr, PTHREAD_CREATE_DETACHED);
    if (pthread_create(&tid, &attr, word_play_thread, copy) != 0) {
        free(copy);
        LOG_E("word play thread create failed");
    }
    pthread_attr_destroy(&attr);
}

static void word_card_tap(int x, int y)
{
    g_word_until_ms = mono_ms() + WORD_CARD_MS; /* 有操作续期 */
    if (g_word_input_active) { word_input_tap(x, y); return; }
    if (x >= g_word_voice_x0 && x <= g_word_voice_x1 &&
        y >= g_word_voice_y0 && y <= g_word_voice_y1) {
        word_voice_start();
        return;
    }
    if (x >= g_word_chg_x0 && x <= g_word_chg_x1 &&
        y >= g_word_chg_y0 && y <= g_word_chg_y1) {
        g_word_voice_wait = 0;
        word_mode_file(0);
        g_word_input_active = 1;
        snprintf(g_word_input_buf, sizeof(g_word_input_buf), "%s", g_word_text);
        LOG_I("word input page opened (seed=%s)", g_word_input_buf);
        return;
    }
    if (x >= g_word_us_x0 && x <= g_word_us_x1 &&
        y >= g_word_us_y0 && y <= g_word_us_y1) {
        char tag[96];
        snprintf(tag, sizeof(tag), "%s_us", g_word_text);
        word_play_url(g_word_us_url[0] ? g_word_us_url : NULL, tag);
        return;
    }
    if (x >= g_word_uk_x0 && x <= g_word_uk_x1 &&
        y >= g_word_uk_y0 && y <= g_word_uk_y1) {
        char tag[96];
        snprintf(tag, sizeof(tag), "%s_uk", g_word_text);
        word_play_url(g_word_uk_url[0] ? g_word_uk_url : NULL, tag);
        return;
    }
}

static void fx_event_poll(void)
{
    char line[256];
    if (read_trim(FX_EVENT_PATH, line, sizeof(line)) <= 0) return;
    char ev[24] = "";
    unsigned long long ts = 0;
    if (sscanf(line, "%23s %llu", ev, &ts) != 2) return;
    if (ts == 0 || (uint64_t)ts <= g_fx_last_ts) return;
    uint64_t now = mono_ms();
    if ((uint64_t)ts > now || now - (uint64_t)ts > 3000) return; /* 重启残留/异常时间戳不毒化 g_fx_last_ts */
    g_fx_last_ts = (uint64_t)ts;
    if (strcmp(ev, "wake") == 0) {
        int r = sound_fx_play_wav(FX_WAKE_WAV);
        LOG_I("wake fx play wav=%s ret=%d", FX_WAKE_WAV, r);
    } else if (strcmp(ev, "shutdown") == 0) {
        fx_shutdown_start();
    } else if (strcmp(ev, "shutdown_screen") == 0) {
        fx_shutdown_screen_only();
    } else if (strcmp(ev, "boot") == 0) {
        fx_boot_start();
    } else if (strcmp(ev, "wifi_setup") == 0) {
        LOG_I("wifi_setup dialog requested");
        wifi_dlg_open(); /* 自绘卡片，在 ui_thread 里直接开，不受主线程 get_msg 阻塞影响 */
    } else if (strcmp(ev, "settings") == 0) {
        LOG_I("settings requested via fx_event");
        settings_open(); /* 面板/ADB 可稳定触发设置中心，便于自动化与无障碍入口 */
    } else if (strcmp(ev, "time_sync") == 0) {
        LOG_I("time sync requested via fx_event");
        time_sync_start();
    } else if (strcmp(ev, "time_set") == 0) {
        int yv = 0, mv = 0, dv = 0, hh = 0, mi = 0;
        if (sscanf(line, "%23s %llu %d %d %d %d %d", ev, &ts, &yv, &mv, &dv, &hh, &mi) == 7) {
            int r = time_manual_apply(yv, mv, dv, hh, mi);
            LOG_I("time_set via fx_event %04d-%02d-%02d %02d:%02d ret=%d",
                   yv, mv, dv, hh, mi, r);
        }
    } else if (strcmp(ev, "word") == 0) {
        /* T5.12-P2：sair 转发的查词 ASR 事件 "word <ts> <word>"，本阶段先打通通道 */
        char w[40] = "";
        if (sscanf(line, "%23s %llu %39s", ev, &ts, w) == 3) {
            LOG_I("word lookup requested via fx_event: %s", w);
            int fd = open("/var/upgrade/.word_req", O_WRONLY | O_CREAT | O_TRUNC, 0644);
            if (fd >= 0) { write(fd, w, strlen(w)); close(fd); }
            word_lookup_start(w); /* 启动异步查词 + 显示结果卡 */
        }
    } else if (strcmp(ev, "word_text") == 0) {
        /* T5.12-P8：sair 语音查词转发的 UTF-8 文本（「你好」或「你好用英语怎么说」提取后） */
        char *txt = strchr(line, ' ');
        if (txt) txt = strchr(txt + 1, ' ');
        if (txt && txt[1]) {
            txt++;
            /* 去掉尾部换行 */
            char *nl = strchr(txt, '\n'); if (nl) *nl = 0;
            LOG_I("voice word text: %s", txt);
            word_lookup_start(txt);
        }
    } else if (strcmp(ev, "sub_test") == 0) {
        /* 调试/回归入口：sub_test <ts> <UTF-8 文本> 注入字幕，验证 24px 中英混排 */
        char *txt = strchr(line, ' ');
        if (txt) txt = strchr(txt + 1, ' ');
        if (txt && txt[1]) {
            txt++;
            pthread_mutex_lock(&g_sub_lock);
            snprintf(g_sub, sizeof(g_sub), "%s", txt);
            snprintf(g_sub_lines[0], sizeof(g_sub_lines[0]), "%s", txt);
            g_sub_n = 1;
            g_sub_clear_pending = 0;
            g_sub_dirty = 1;
            pthread_mutex_unlock(&g_sub_lock);
            LOG_I("sub_test injected: %.80s", txt);
        }
    } else if (strcmp(ev, "wifi_test") == 0) {
        /* 测试/自动化入口：wifi_test <ts> <ssid>|<pwd>[|hidden]，绕过触摸跑控制层。
         * 第三段=1 表示隐藏网络（scan_ssid 1），用于验收 P5。 */
        char arg[160] = "";
        if (sscanf(line, "%23s %llu %159s", ev, &ts, arg) == 3) {
            char *bar = strchr(arg, '|');
            if (bar) {
                *bar = 0;
                char *bar2 = strchr(bar + 1, '|');
                if (bar2) { *bar2 = 0; g_wifi_hidden_net = (atoi(bar2 + 1) == 1); }
                else g_wifi_hidden_net = 0;
                snprintf(g_wifi_target_ssid, sizeof(g_wifi_target_ssid), "%s", arg);
                snprintf(g_wifi_kb_buf, sizeof(g_wifi_kb_buf), "%s", bar + 1);
                g_wifi_conn_mode = 0;
                g_wifi_target_band = 1;
                g_wifi_page = 3;
                g_wifi_dlg_until_ms = mono_ms() + 60000;
                g_native_dialog_active = 1;
                wifi_ctl_start();
                LOG_I("wifi_test start ssid=%s hidden=%d", g_wifi_target_ssid, g_wifi_hidden_net);
            }
        }
    }
}

/* 物理电源键(onoff)长按检测：补回原厂 launcher_scene_poweroff 的关机音效/动画触发。
 * 原厂 msg_server._onoff_key_proc 捕获 onoff 长按后广播给原厂 launcher；stub 替换
 * launcher 且不接 applib 消息循环，这条链断掉。evdev 支持多读者，故直接读
 * /dev/input/event0（32-bit input_event: timeval 8B + u16 type + u16 code + s32 value），
 * 兼容 KEY_POWER(116) 与驱动日志中的 keyval 244；按下持续 >=1200ms 即触发
 * fx_shutdown_start()（quit.wav + 自绘关机横幅），不等松手以免 manager 提前断电。 */
#define PWR_EV_KEY 1
#define PWR_KEY_CODE 116
#define PWR_KEY_CODE_VENDOR 244
#define PWR_LONG_MS 1200
static int g_pwr_fd = -1;
static int g_pwr_down = 0;
static uint64_t g_pwr_down_ms = 0;

static void power_key_poll(void)
{
    if (g_pwr_fd < 0) {
        g_pwr_fd = open("/dev/input/event0", O_RDONLY | O_NONBLOCK);
        if (g_pwr_fd < 0) return;
    }
    unsigned char ev[16 * 16];
    ssize_t n;
    while ((n = read(g_pwr_fd, ev, sizeof(ev))) >= 16) {
        for (ssize_t off = 0; off + 16 <= n; off += 16) {
            uint16_t type = (uint16_t)(ev[off + 8] | (ev[off + 9] << 8));
            uint16_t code = (uint16_t)(ev[off + 10] | (ev[off + 11] << 8));
            int32_t val = (int32_t)((uint32_t)ev[off + 12] |
                          ((uint32_t)ev[off + 13] << 8) |
                          ((uint32_t)ev[off + 14] << 16) |
                          ((uint32_t)ev[off + 15] << 24));
            if (type != PWR_EV_KEY) continue;
            if (code != PWR_KEY_CODE && code != PWR_KEY_CODE_VENDOR) continue;
            if (val == 1 && !g_pwr_down) {
                g_pwr_down = 1;
                g_pwr_down_ms = mono_ms();
                LOG_I("power key down code=%u", (unsigned)code);
            } else if (val == 0 && g_pwr_down) {
                g_pwr_down = 0;
            }
        }
        if ((size_t)n < sizeof(ev)) break;
    }
    if (g_pwr_down && !g_shutdown_until_ms &&
        mono_ms() - g_pwr_down_ms >= PWR_LONG_MS) {
        g_pwr_down = 0; /* 只触发一次，避免按住期间重复起播 */
        LOG_I("power key long press >=%dms -> shutdown fx", PWR_LONG_MS);
        fx_shutdown_start();
    }
}

/* 开机/关机覆盖层：深蓝紫渐变 + 居中标题 + 左右对称 7 柱声波 */
static void fx_draw_overlay(int is_shutdown)
{
    for (int y = 0; y < UI_H; y += 8) {
        int r = 10 + (y * 24) / UI_H;
        int g = 14 + (y * 28) / UI_H;
        int b = 46 + (y * 72) / UI_H;
        fb_rect(0, y, UI_W, 8, rgb565(r, g, b));
    }
    int phase = (int)((mono_ms() / 160) % 10);
    uint16_t col = is_shutdown ? rgb565(220, 140, 190) : rgb565(110, 210, 255);
    for (int side = 0; side < 2; side++) {
        for (int i = 0; i < 7; i++) {
            int idx = side == 0 ? i : (6 - i);
            int p = (phase + idx * 2) % 10;
            int amp = 6 + (p < 5 ? p * 4 : (9 - p) * 4); /* 6..22 */
            int x = side == 0 ? 150 + i * 18 : 530 + i * 18;
            fb_rect(x, 214 - amp, 10, amp * 2, col);
        }
    }
    gb_ensure(48);
    fb_text_center(140, 200, 0xFFFF, 48, is_shutdown ? "正在关机" : "智伴");
    gb_ensure(20);
    fb_text_center(260, 310, 0xC618, 20,
                   is_shutdown ? "再见" : "点按任意触摸区可跳过");
}

/* ---- Dashboard 倒计时：春节 + 上海中小学寒暑假（沪教委基〔2026〕14号校历）----
 * 2027 春节 2/6；2027 寒假 1/23~2/21、暑假 7/1~8/31，开学日 2/22、9/1。
 * 按当前日期自动切换「距放假 / 假期中距开学」，年后更新此处日期即可。 */
struct cd_item { char label[24]; char value[24]; };

/* 公历日期→连续天数（Howard Hinnant days_from_civil），不依赖 mktime/时区，
 * 规避设备 uClibc mktime 返回 -1 导致倒计时 INT_MAX 的坑。 */
static long long days_from_civil(int y, unsigned m, unsigned d)
{
    y -= m <= 2;
    long long era = (y >= 0 ? y : y - 399) / 400;
    unsigned yoe = (unsigned)(y - era * 400);
    unsigned doy = (153 * (m + (m > 2 ? -3 : 9)) + 2) / 5 + d - 1;
    unsigned doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
    return era * 146097 + (long long)doe - 719468;
}

static int days_until_ymd(int y, int m, int d, const struct tm *now)
{
    long long target = days_from_civil(y, (unsigned)m, (unsigned)d);
    long long today = days_from_civil(now->tm_year + 1900,
                                      (unsigned)(now->tm_mon + 1),
                                      (unsigned)now->tm_mday);
    return (int)(target - today);
}

static void countdown_compute(const struct tm *now, struct cd_item *spring, struct cd_item *school)
{
    int ds = days_until_ymd(2027, 2, 6, now); /* 2027 农历正月初一 */
    if (ds > 0)      { snprintf(spring->label, sizeof(spring->label), "距春节");
                       snprintf(spring->value, sizeof(spring->value), "%d 天", ds); }
    else if (ds == 0){ snprintf(spring->label, sizeof(spring->label), "今天");
                       snprintf(spring->value, sizeof(spring->value), "新春快乐"); }
    else             { snprintf(spring->label, sizeof(spring->label), "春节");
                       snprintf(spring->value, sizeof(spring->value), "已过"); }

    int dw = days_until_ymd(2027, 1, 23, now); /* 寒假开始 */
    int dw_end = days_until_ymd(2027, 2, 21, now);
    int ds_summer = days_until_ymd(2027, 7, 1, now);
    int ds_end = days_until_ymd(2027, 8, 31, now);
    if (dw > 0) {
        /* 寒假前：距放寒假 */
        snprintf(school->label, sizeof(school->label), "距放寒假");
        snprintf(school->value, sizeof(school->value), "%d 天", dw);
    } else if (dw_end >= 0) {
        /* 寒假中：距开学（2/22） */
        int open = days_until_ymd(2027, 2, 22, now);
        snprintf(school->label, sizeof(school->label), "寒假中 距开学");
        snprintf(school->value, sizeof(school->value), "%d 天", open > 0 ? open : 0);
    } else if (ds_summer > 0) {
        /* 春季学期：距放暑假 */
        snprintf(school->label, sizeof(school->label), "距放暑假");
        snprintf(school->value, sizeof(school->value), "%d 天", ds_summer);
    } else if (ds_end >= 0) {
        /* 暑假中：距开学（9/1） */
        int open = days_until_ymd(2027, 9, 1, now);
        snprintf(school->label, sizeof(school->label), "暑假中 距开学");
        snprintf(school->value, sizeof(school->value), "%d 天", open > 0 ? open : 0);
    } else {
        snprintf(school->label, sizeof(school->label), "新学年");
        snprintf(school->value, sizeof(school->value), "校历待公布");
    }
}

/* ---- T5.5 识字应用：CTIL 字形 + CTIS 笔顺 + CTIA 拼音自然拼读 ----
 * glyphs.bin : 20B 头 + 303×24B 索引 + 每字 200×200 1bit 楷体 + pw×ph 拼音位图
 * strokes.bin: 24B 头 + 303×12B 索引 + 逐笔中心线点列 + 303×24B 拼音拆分表
 * lit_audio.bin: 16B 头 + N×24B 索引 + 声母/带调韵母/整字 MP3（离线 TTS）
 * 解码由 scripts/gen_lit_strokes.py + gen_lit_audio.py 生成，stub 只读 mmap。 */
#define LIT_DATA_PATH   RES_ROOT "/data/glyphs.bin"
#define LIT_STROKES_PATH RES_ROOT "/data/strokes.bin"
#define LIT_AUDIO_PATH  RES_ROOT "/data/lit_audio.bin"
#define LIT_TMP_MP3     "/tmp/lit_seg.mp3"
#define LIT_COUNT_MAX 303
#define LIT_MS 300000
#define LIT_RED 0xF800                 /* RGB565 纯红笔顺 */
#define LIT_AUTO_STEP_MS 280           /* 动态模式每笔时长 */
#define LIT_MANUAL_STEP_MS 220         /* 单步模式当前笔动画时长 */
static uint8_t *g_lit_map = NULL;
static size_t g_lit_map_size = 0;
static uint32_t g_lit_count = 0;
static uint64_t g_lit_until_ms = 0;
static uint8_t *g_stroke_map = NULL;
static size_t g_stroke_map_size = 0;
static uint32_t g_stroke_count = 0, g_stroke_data_off = 0, g_stroke_pinyin_off = 0;
static uint8_t *g_audio_map = NULL;
static size_t g_audio_map_size = 0;
static uint32_t g_audio_count = 0, g_audio_data_off = 0;
static volatile int g_lit_dirty = 0;   /* 笔顺动画需要重绘 */
static volatile int g_lit_auto = 0;    /* 动态连续播放中 */
static volatile int g_lit_step_anim = 0; /* 单步当前笔渐进中 */
static volatile int g_lit_playing = 0; /* 音频播放中 */
static volatile int g_lit_abort_play = 0;
static uint64_t g_lit_stroke_start_ms = 0;
static int g_lit_done = 0;             /* 已完整画出的笔画数 */
static int g_lit_frac = 0;             /* 当前第 g_lit_done 笔的进度 0..100 */
static int g_lit_total = 0;
static int g_lit_close_x0=0, g_lit_close_y0=0, g_lit_close_x1=0, g_lit_close_y1=0;
static int g_lit_btn[6][4];            /* 6 个底部按钮热区（整框外扩 4px） */
/* T5.18 字库列表与拼音搜索：0=单字笔顺页，1=字库列表页，2=拼音搜索输入页 */
#define LIT_LIB_COLS 12
#define LIT_LIB_ROWS 5
#define LIT_LIB_PAGE_SZ (LIT_LIB_COLS * LIT_LIB_ROWS)
static int g_lit_lib = 0;
static int g_lit_lib_page = 0;
static char g_lit_query[24] = "";
static int g_lit_match[LIT_COUNT_MAX];
static int g_lit_match_n = 0;
static int g_lit_top_btn[3][4];        /* 单字页顶栏「字库」/列表页「搜索」「返回」 */
static int g_lit_grid_btn[LIT_LIB_PAGE_SZ][4];
static int g_lit_nav_btn[4][4];

struct lit_entry {
    uint32_t glyph_off, end_off, next_off;
    uint16_t pw, ph;
    char hanzi[8];
};

static int lit_load(void)
{
    if (g_lit_map) return 1;
    int fd = res_open("data/glyphs.bin");
    if (fd < 0) return 0;
    struct stat st;
    if (fstat(fd, &st) != 0 || st.st_size < 32) { close(fd); return 0; }
    void *m = mmap(NULL, (size_t)st.st_size, PROT_READ, MAP_PRIVATE, fd, 0);
    close(fd);
    if (m == MAP_FAILED) return 0;
    uint8_t *p = (uint8_t *)m;
    uint32_t ver = 0, count = 0;
    memcpy(&ver, p + 4, 4);
    memcpy(&count, p + 8, 4);
    if (memcmp(p, "CTIL", 4) != 0 || ver != 1 || count == 0 || count > LIT_COUNT_MAX ||
        (size_t)count * 24 + 20 > (size_t)st.st_size) {
        munmap(m, (size_t)st.st_size);
        return 0;
    }
    g_lit_map = p; g_lit_map_size = (size_t)st.st_size; g_lit_count = count;
    LOG_I("lit font loaded chars=%u size=%u", (unsigned)count, (unsigned)g_lit_map_size);
    return 1;
}

static int lit_stroke_load(void)
{
    if (g_stroke_map) return 1;
    int fd = res_open("data/strokes.bin");
    if (fd < 0) { LOG_W("lit strokes unavailable"); return 0; }
    struct stat st;
    if (fstat(fd, &st) != 0 || st.st_size < 64) { close(fd); return 0; }
    void *m = mmap(NULL, (size_t)st.st_size, PROT_READ, MAP_PRIVATE, fd, 0);
    close(fd);
    if (m == MAP_FAILED) return 0;
    uint8_t *p = (uint8_t *)m;
    uint32_t ver = 0, count = 0, data_off = 0, py_off = 0, py_cnt = 0;
    memcpy(&ver, p + 4, 4); memcpy(&count, p + 8, 4);
    memcpy(&data_off, p + 12, 4); memcpy(&py_off, p + 16, 4);
    memcpy(&py_cnt, p + 20, 4);
    if (memcmp(p, "CTIS", 4) != 0 || ver != 1 || count != g_lit_count ||
        data_off != 24 + count * 12 || py_cnt != count ||
        py_off + (size_t)count * 32 > (size_t)st.st_size || py_off < data_off) {
        munmap(m, (size_t)st.st_size);
        LOG_E("lit strokes bad header");
        return 0;
    }
    g_stroke_map = p; g_stroke_map_size = (size_t)st.st_size;
    g_stroke_count = count; g_stroke_data_off = data_off; g_stroke_pinyin_off = py_off;
    LOG_I("lit strokes loaded chars=%u size=%u", (unsigned)count, (unsigned)g_stroke_map_size);
    return 1;
}

static int lit_audio_load(void)
{
    if (g_audio_map) return 1;
    int fd = res_open("data/lit_audio.bin");
    if (fd < 0) { LOG_W("lit audio unavailable"); return 0; }
    struct stat st;
    if (fstat(fd, &st) != 0 || st.st_size < 64) { close(fd); return 0; }
    void *m = mmap(NULL, (size_t)st.st_size, PROT_READ, MAP_PRIVATE, fd, 0);
    close(fd);
    if (m == MAP_FAILED) return 0;
    uint8_t *p = (uint8_t *)m;
    uint32_t ver = 0, count = 0, data_off = 0;
    memcpy(&ver, p + 4, 4); memcpy(&count, p + 8, 4); memcpy(&data_off, p + 12, 4);
    if (memcmp(p, "CTIA", 4) != 0 || ver != 1 || count == 0 || count > 2048 ||
        data_off != 16 + count * 24 || data_off > (size_t)st.st_size) {
        munmap(m, (size_t)st.st_size);
        LOG_E("lit audio bad header");
        return 0;
    }
    g_audio_map = p; g_audio_map_size = (size_t)st.st_size;
    g_audio_count = count; g_audio_data_off = data_off;
    LOG_I("lit audio loaded entries=%u size=%u", (unsigned)count, (unsigned)g_audio_map_size);
    return 1;
}

static int lit_entry_get(int idx, struct lit_entry *e)
{
    if (!g_lit_map || idx < 0 || (uint32_t)idx >= g_lit_count) return 0;
    memset(e, 0, sizeof(*e));
    const uint8_t *p = g_lit_map + 20 + (size_t)idx * 24;
    memcpy(&e->glyph_off, p, 4);
    memcpy(&e->end_off, p + 4, 4);
    memcpy(&e->pw, p + 8, 2);
    memcpy(&e->ph, p + 10, 2);
    memcpy(e->hanzi, p + 12, 8);
    e->hanzi[7] = 0;
    uint32_t next = g_lit_map_size;
    if (idx + 1 < (int)g_lit_count)
        memcpy(&next, g_lit_map + 20 + (size_t)(idx + 1) * 24, 4);
    e->next_off = next;
    return (e->glyph_off <= e->end_off && e->end_off <= e->next_off &&
            e->next_off <= g_lit_map_size && e->pw <= 200 && e->ph <= 100);
}

static int lit_stroke_info(int idx, uint32_t *off, int *nstrokes)
{
    if (!g_stroke_map || idx < 0 || (uint32_t)idx >= g_stroke_count) return 0;
    const uint8_t *p = g_stroke_map + 24 + (size_t)idx * 12;
    memcpy(off, p, 4);
    *nstrokes = p[4];
    return (*off >= (int)g_stroke_data_off && *off < g_stroke_map_size);
}

static void lit_pinyin_get(int idx, char *ini, char *fin, char *plain)
{
    ini[0] = fin[0] = plain[0] = 0;
    if (!g_stroke_map || idx < 0 || (uint32_t)idx >= g_stroke_count) return;
    const uint8_t *p = g_stroke_map + g_stroke_pinyin_off + (size_t)idx * 32;
    memcpy(ini, p + 8, 8);   ini[7] = 0;
    memcpy(fin, p + 16, 8);  fin[7] = 0;
    memcpy(plain, p + 24, 8); plain[7] = 0;
}

/* 无调全拼（声母 + 无调韵母），用于列表标注与搜索匹配 */
static void lit_pinyin_plain(int idx, char *out, size_t sz)
{
    char ini[8], fin[8], plain[8];
    lit_pinyin_get(idx, ini, fin, plain);
    snprintf(out, sz, "%s%s", ini, plain);
}

/* 按拼音前缀/包含重建命中索引表；空查询=全部 303 字 */
static void lit_query_rebuild(void)
{
    g_lit_match_n = 0;
    int n = (int)g_lit_count;
    if (n > LIT_COUNT_MAX) n = LIT_COUNT_MAX;
    const char *q = g_lit_query;
    for (int i = 0; i < n; i++) {
        if (!q[0]) { g_lit_match[g_lit_match_n++] = i; continue; }
        char py[20];
        lit_pinyin_plain(i, py, sizeof(py));
        if (strncmp(py, q, strlen(q)) == 0 || strstr(py, q) != NULL)
            g_lit_match[g_lit_match_n++] = i;
    }
    int pages = (g_lit_match_n + LIT_LIB_PAGE_SZ - 1) / LIT_LIB_PAGE_SZ;
    if (pages < 1) pages = 1;
    if (g_lit_lib_page >= pages) g_lit_lib_page = pages - 1;
}

static int lit_audio_find(const char *key, uint32_t *off, uint32_t *len)
{
    if (!g_audio_map || !key || !key[0] || strlen(key) > 15) return 0;
    for (uint32_t i = 0; i < g_audio_count; i++) {
        const uint8_t *p = g_audio_map + 16 + (size_t)i * 24;
        const char *k = (const char *)(p + 8);
        if (strncmp(k, key, 16) == 0) {
            memcpy(off, p, 4);
            memcpy(len, p + 4, 4);
            return (*off >= g_audio_data_off &&
                    (uint64_t)*off + *len <= g_audio_map_size && *len > 256);
        }
    }
    return 0;
}

/* 1bit MSB-first 位图绘制（汉字 200x200，拼音 pw×ph） */
static void lit_bitmap_draw(const uint8_t *b, int bw, int ph, int ox, int oy, uint16_t color)
{
    int rb = (bw + 7) / 8;
    for (int row = 0; row < ph; row++) {
        const uint8_t *r = b + row * rb;
        for (int col = 0; col < bw; col++)
            if (r[col >> 3] & (0x80 >> (col & 7))) fb_px(ox + col, oy + row, color);
    }
}

/* T5.56 笔画轮廓 4x 超采样抗锯齿填充：
 * 灰底稿与已完成红笔共用同一轮廓与覆盖率缓冲 g_lit_cov（40KB BSS），
 * 逐笔取 alpha 并集（max）避免交叉处加深，最后一次性混合到 fb，
 * 保证红笔写完后 100% 覆盖灰底稿且斜边无 1bit 阶梯。 */
#define LIT_AA_SS 4
static uint8_t g_lit_cov[200 * 200];

static void lit_poly_accum(const uint8_t *pts, int n)
{
    if (n < 3) return;
    int xs[256];
    for (int y = 0; y < 200; y++) {
        uint8_t cov[200];
        memset(cov, 0, sizeof(cov));
        for (int sub = 0; sub < LIT_AA_SS; sub++) {
            uint8_t hit[200];
            memset(hit, 0, sizeof(hit));
            /* 子行中心用定点坐标 (0..200*4*255)，避免量化坐标取整造成纵向重复采样 */
            int sy = (y * LIT_AA_SS + sub) * 255 + 127;
            int cnt = 0;
            for (int i = 0, j = n - 1; i < n; j = i++) {
                int y0 = pts[j * 2 + 1] * 200 * LIT_AA_SS;
                int y1 = pts[i * 2 + 1] * 200 * LIT_AA_SS;
                if ((y0 > sy) == (y1 > sy)) continue;
                int x0 = pts[j * 2], x1 = pts[i * 2];
                if (cnt < 256)
                    xs[cnt++] = (x0 + (sy - y0) * (x1 - x0) / (y1 - y0)) * 200 * LIT_AA_SS / 255;
            }
            if (cnt < 2) continue;
            for (int a = 1; a < cnt; a++) {
                int v = xs[a], b = a - 1;
                while (b >= 0 && xs[b] > v) { xs[b + 1] = xs[b]; b--; }
                xs[b + 1] = v;
            }
            for (int a = 0; a + 1 < cnt; a += 2) {
                int x0 = xs[a], x1 = xs[a + 1];
                if (x1 < 0 || x0 >= 200 * LIT_AA_SS) continue;
                if (x0 < 0) x0 = 0;
                if (x1 > 200 * LIT_AA_SS) x1 = 200 * LIT_AA_SS;
                for (int x = x0; x < x1; x++) hit[x >> 2]++;
            }
            /* 4x4 共 16 子像素，每子像素 16 alpha；满覆盖 256 -> 255 */
            for (int x = 0; x < 200; x++) {
                int v = cov[x] + hit[x] * 16;
                cov[x] = v > 255 ? 255 : (uint8_t)v;
            }
        }
        uint8_t *row = g_lit_cov + y * 200;
        for (int x = 0; x < 200; x++)
            if (cov[x] > row[x]) row[x] = cov[x];
    }
}

static void lit_cov_flush(int ox, int oy, uint16_t color)
{
    for (int y = 0; y < 200; y++) {
        const uint8_t *row = g_lit_cov + y * 200;
        for (int x = 0; x < 200; x++)
            if (row[x]) fb_blend_px(ox + x, oy + y, color, row[x]);
    }
}

/* 同源灰色楷体底稿：按全部笔画轮廓填充，与红色笔顺像素级对齐 */
static void lit_outline_base_draw(int idx, int ox, int oy, uint16_t color)
{
    if (!g_stroke_map) return;
    uint32_t off = 0;
    int nstrokes = 0;
    if (!lit_stroke_info(idx, &off, &nstrokes)) return;
    memset(g_lit_cov, 0, sizeof(g_lit_cov));
    const uint8_t *p = g_stroke_map + off;
    for (int s = 0; s < nstrokes; s++) {
        int no = p[0];
        const uint8_t *op = p + 1;
        if ((size_t)(p - g_stroke_map) + 2 + (size_t)no * 2 > g_stroke_map_size) break;
        lit_poly_accum(op, no);
        p += 1 + (size_t)no * 2;
        int nm = p[0];
        if ((size_t)(p - g_stroke_map) + 1 + (size_t)nm * 2 > g_stroke_map_size) break;
        p += 1 + (size_t)nm * 2;
    }
    lit_cov_flush(ox, oy, color);
}

/* 红色笔顺粗线：9x9 方刷沿中心线插值，用于当前笔渐进动画 */
static void lit_thick_line(int x0, int y0, int x1, int y1, uint16_t color)
{
    int dx = x1 - x0, dy = y1 - y0;
    int n = (abs(dx) > abs(dy) ? abs(dx) : abs(dy));
    if (n < 1) n = 1;
    for (int i = 0; i <= n; i++) {
        int x = x0 + dx * i / n;
        int y = y0 + dy * i / n;
        fb_rect(x - 4, y - 4, 9, 9, color);
    }
}

/* 从 CTIS 点列绘制前 done 笔（轮廓填充，完全覆盖灰底稿）+ 第 done 笔的 frac% 渐进 */
static void lit_stroke_draw(int idx, int ox, int oy, int done, int frac)
{
    if (!g_stroke_map) return;
    uint32_t off = 0;
    int nstrokes = 0;
    if (!lit_stroke_info(idx, &off, &nstrokes)) return;
    if (done > nstrokes) done = nstrokes;
    const uint8_t *p = g_stroke_map + off;
    const uint8_t *cur_mp = NULL;
    int cur_nm = 0;
    memset(g_lit_cov, 0, sizeof(g_lit_cov));
    for (int s = 0; s < nstrokes; s++) {
        int no = p[0];
        const uint8_t *op = p + 1;
        if ((size_t)(p - g_stroke_map) + 2 + (size_t)no * 2 > g_stroke_map_size) break;
        p += 1 + (size_t)no * 2;
        int nm = p[0];
        const uint8_t *mp = p + 1;
        if ((size_t)(p - g_stroke_map) + 1 + (size_t)nm * 2 > g_stroke_map_size) break;
        p += 1 + (size_t)nm * 2;
        if (s < done) lit_poly_accum(op, no);
        else if (s == done) { cur_mp = mp; cur_nm = nm; }
    }
    lit_cov_flush(ox, oy, LIT_RED);
    if (frac > 0 && cur_mp && cur_nm >= 2) {
        /* 当前笔按中心线渐进书写，完成后由轮廓填充接管实现全覆盖 */
        int segs = (cur_nm - 1) * frac / 100;
        if (segs < 1) segs = 1;
        if (segs > cur_nm - 1) segs = cur_nm - 1;
        int rem = (cur_nm - 1) * frac - segs * 100;
        int last_x = ox + cur_mp[0] * 200 / 255;
        int last_y = oy + cur_mp[1] * 200 / 255;
        for (int k = 1; k <= segs; k++) {
            int nx = ox + cur_mp[k * 2] * 200 / 255;
            int ny = oy + cur_mp[k * 2 + 1] * 200 / 255;
            if (k == segs && rem > 0 && k < cur_nm - 1) {
                int tx = ox + cur_mp[(k + 1) * 2] * 200 / 255;
                int ty = oy + cur_mp[(k + 1) * 2 + 1] * 200 / 255;
                nx = nx + (tx - nx) * rem / 100;
                ny = ny + (ty - ny) * rem / 100;
            }
            lit_thick_line(last_x, last_y, nx, ny, LIT_RED);
            last_x = nx; last_y = ny;
        }
    }
}

/* 顺序播放 key 列表（'|' 分隔）：声母呼读音 → 带调韵母 → 整字标准读音 */
static void *lit_play_thread(void *arg)
{
    char *seq = (char *)arg;
    void *lib = dlopen("libmusic_player_api.so", RTLD_NOW);
    if (!lib) {
        LOG_E("lit audio dlopen failed: %s", dlerror());
        free(seq); g_lit_playing = 0; return NULL;
    }
    mp_open_fn f_open = (mp_open_fn)dlsym(lib, "mp_open");
    mp_set_file_fn f_set = (mp_set_file_fn)dlsym(lib, "mp_set_file");
    mp_handle_fn f_play = (mp_handle_fn)dlsym(lib, "mp_play");
    mp_handle_fn f_stop = (mp_handle_fn)dlsym(lib, "mp_stop");
    mp_handle_fn f_close = (mp_handle_fn)dlsym(lib, "mp_close");
    mp_time_fn f_cur = (mp_time_fn)dlsym(lib, "mp_get_cur_time");
    if (!f_open || !f_set || !f_play || !f_stop || !f_close || !lit_audio_load()) {
        LOG_E("lit audio symbols/data missing");
        dlclose(lib); free(seq); g_lit_playing = 0; return NULL;
    }
    void *mp = f_open();
    if (!mp) {
        LOG_E("lit audio mp_open failed");
        dlclose(lib); free(seq); g_lit_playing = 0; return NULL;
    }
    char *save = NULL;
    for (char *key = strtok_r(seq, "|", &save); key && !g_lit_abort_play;
         key = strtok_r(NULL, "|", &save)) {
        uint32_t off = 0, len = 0;
        if (!lit_audio_find(key, &off, &len)) {
            LOG_W("lit audio key missing: %s", key);
            continue;
        }
        int fd = open(LIT_TMP_MP3, O_WRONLY | O_CREAT | O_TRUNC, 0644);
        if (fd < 0) break;
        ssize_t wr = write(fd, g_audio_map + off, len);
        close(fd);
        if (wr != (ssize_t)len) break;
        if (f_set(mp, "file://" LIT_TMP_MP3) <= 0 || f_play(mp) < 0) {
            LOG_I("lit audio set/play failed: %s", key);
            break;
        }
        LOG_I("lit play seg=%s len=%u", key, (unsigned)len);
        int prev = -1, stagnant = 0;
        for (int i = 0; i < 40 && !g_lit_abort_play; i++) {
            usleep(500 * 1000);
            int cur = f_cur ? f_cur(mp) : -1;
            stagnant = (cur == prev) ? stagnant + 1 : 0;
            prev = cur;
            if (stagnant >= 3 && (cur > 0 || i >= 6)) break;
        }
        f_stop(mp);
        usleep(120 * 1000);
    }
    f_close(mp);
    dlclose(lib);
    unlink(LIT_TMP_MP3);
    LOG_I("lit play done");
    free(seq);
    g_lit_playing = 0;
    g_lit_dirty = 1;
    return NULL;
}

static void lit_play_keys(const char *seq)
{
    if (!seq || !seq[0] || g_lit_playing) return;
    if (!lit_audio_load()) return;
    char *copy = strdup(seq);
    if (!copy) return;
    g_lit_abort_play = 0;
    g_lit_playing = 1;
    pthread_t tid;
    pthread_attr_t attr;
    pthread_attr_init(&attr);
    pthread_attr_setdetachstate(&attr, PTHREAD_CREATE_DETACHED);
    if (pthread_create(&tid, &attr, lit_play_thread, copy) != 0) {
        free(copy); g_lit_playing = 0;
        LOG_I("lit play thread create failed");
    }
    pthread_attr_destroy(&attr);
}

static void lit_reset_strokes(void)
{
    uint32_t off = 0;
    g_lit_total = 0;
    g_lit_done = 0;
    g_lit_frac = 0;
    g_lit_auto = 0;
    g_lit_step_anim = 0;
    if (lit_stroke_info(g_lit_idx, &off, &g_lit_total)) {
        /* 数据正常 */
    } else {
        g_lit_total = 0;
    }
    g_lit_dirty = 1;
}

static void lit_open(void)
{
    if (!lit_load()) { LOG_I("lit data unavailable"); return; }
    lit_stroke_load();
    lit_audio_load();
    g_lit_active = 1;
    g_native_dialog_active = 1; /* 与其它覆盖层一致，避免长按 HOME/WiFi 弹窗并发 */
    g_lit_idx = 0;
    g_lit_until_ms = mono_ms() + LIT_MS;
    g_word_active = 0;
    g_word_input_active = 0;
    g_word_voice_wait = 0;
    word_mode_file(0);
    g_lit_lib = 0;
    g_lit_lib_page = 0;
    g_lit_query[0] = 0;
    lit_query_rebuild();
    lit_reset_strokes();
    LOG_I("lit app opened count=%u strokes=%u audio=%u",
           (unsigned)g_lit_count, (unsigned)g_stroke_count, (unsigned)g_audio_count);
}

static void lit_close(const char *why)
{
    if (!g_lit_active) return;
    g_lit_active = 0;
    g_native_dialog_active = 0;
    g_lit_until_ms = 0;
    g_lit_auto = 0;
    g_lit_step_anim = 0;
    g_lit_abort_play = 1;
    g_lit_dirty = 0;
    LOG_I("lit app close (%s)", why);
}

static void lit_card_tick(void)
{
    if (!g_lit_active || g_lit_lib) return;
    /* 不设自动超时退出：仅短按 HOME 返回 dashboard */
    if (!g_lit_auto && !g_lit_step_anim) return;
    uint64_t el = mono_ms() - g_lit_stroke_start_ms;
    if (g_lit_auto) {
        int step = (int)(el / LIT_AUTO_STEP_MS);
        if (step >= g_lit_total) {
            g_lit_done = g_lit_total; g_lit_frac = 0;
            g_lit_auto = 0; g_lit_dirty = 1;
            LOG_I("lit stroke auto done idx=%d", g_lit_idx);
        } else {
            g_lit_done = step;
            g_lit_frac = (int)((el % LIT_AUTO_STEP_MS) * 100 / LIT_AUTO_STEP_MS);
            g_lit_dirty = 1;
        }
    } else {
        if (el >= LIT_MANUAL_STEP_MS) {
            g_lit_done++; g_lit_frac = 0;
            g_lit_step_anim = 0; g_lit_dirty = 1;
        } else {
            g_lit_frac = (int)(el * 100 / LIT_MANUAL_STEP_MS);
            g_lit_dirty = 1;
        }
    }
}

/* 顶栏右侧按钮（热区外扩 4px），idx 0..2 */
static void lit_top_button(int idx, int x, int y, int w, int h, const char *label,
                           uint16_t edge, uint16_t tc)
{
    overlay_btn(x, y, w, h, label, edge, tc);
    g_lit_top_btn[idx][0] = x - 4; g_lit_top_btn[idx][1] = y - 4;
    g_lit_top_btn[idx][2] = x + w + 4; g_lit_top_btn[idx][3] = y + h + 4;
}

static int lit_in_rect(int x, int y, const int r[4])
{
    return x >= r[0] && x <= r[2] && y >= r[1] && y <= r[3];
}

/* 字库列表页：303 字网格（12×5/页）+ 拼音标注 + 搜索/分页 */
static void lit_lib_draw(void)
{
    uint16_t card = g_pal.card, edge = g_pal.edge, ink = g_pal.ink;
    uint16_t muted = g_pal.muted, accent = g_pal.accent;
    overlay_bg_init(OVERLAY_BG_LIT);
    overlay_topbar("识字", 6);
    lit_top_button(0, 540, 10, 110, 56, "搜索", accent, accent);
    lit_top_button(1, 660, 10, 110, 56, "返回", edge, ink);

    /* 搜索状态行 */
    settings_card(40, 84, 720, 46, card, edge);
    char lab[96];
    if (g_lit_query[0])
        snprintf(lab, sizeof(lab), "拼音: %s  匹配 %d 字", g_lit_query, g_lit_match_n);
    else
        snprintf(lab, sizeof(lab), "字库共 %u 字  点「搜索」按拼音查找", (unsigned)g_lit_count);
    dash_text(56, 97, lab, ink, 0);
    g_lit_nav_btn[3][0] = 656; g_lit_nav_btn[3][1] = 86;
    g_lit_nav_btn[3][2] = 752; g_lit_nav_btn[3][3] = 128;
    overlay_btn(660, 90, 92, 34, "清空", edge, muted);

    /* 汉字网格：12 列 × 5 行，26px 抗锯齿楷体（与田字格同源）+ 14px 无调拼音 */
    int start = g_lit_lib_page * LIT_LIB_PAGE_SZ;
    for (int k = 0; k < LIT_LIB_PAGE_SZ; k++) {
        int c = k % LIT_LIB_COLS, r = k / LIT_LIB_COLS;
        int gx = 40 + c * 60, gy = 140 + r * 52;
        struct lit_entry e;
        int idx = start + k;
        if (idx < g_lit_match_n && lit_entry_get(g_lit_match[idx], &e)) {
            int sel = (g_lit_match[idx] == g_lit_idx);
            fb_rect(gx, gy, 58, 50, sel ? accent : edge);
            fb_rect(gx + 1, gy + 1, 56, 48, sel ? (ov_dark() ? 0x11CA : 0xE7BF) : card);
            const unsigned char *hp = (const unsigned char *)e.hanzi;
            uint32_t cp = utf8_next(&hp);
            const uint8_t *aa = aa_lookup(AA_LIT, cp, NULL);
            if (aa) dash_blit_tint(aa, AA_LIT_W, AA_LIT_H,
                                   gx + (58 - AA_LIT_W) / 2, gy + 2, ink);
            else fb_subtitle(gx + 17, gy + 2, 28, 1, ink, 24, e.hanzi);
            char py[20];
            lit_pinyin_plain(g_lit_match[idx], py, sizeof(py));
            dash_tiny_center(gx + 29, gy + 30, py, muted);
        } else {
            fb_rect(gx, gy, 58, 50, edge);
            fb_rect(gx + 1, gy + 1, 56, 48, card);
        }
        g_lit_grid_btn[k][0] = gx;     g_lit_grid_btn[k][1] = gy;
        g_lit_grid_btn[k][2] = gx + 58; g_lit_grid_btn[k][3] = gy + 50;
    }

    /* 分页栏 */
    int pages = (g_lit_match_n + LIT_LIB_PAGE_SZ - 1) / LIT_LIB_PAGE_SZ;
    if (pages < 1) pages = 1;
    g_lit_nav_btn[0][0] = 36;  g_lit_nav_btn[0][1] = 410;
    g_lit_nav_btn[0][2] = 204; g_lit_nav_btn[0][3] = 466;
    overlay_btn(40, 414, 160, 48, "上一页", edge, ink);
    g_lit_nav_btn[1][0] = 216; g_lit_nav_btn[1][1] = 410;
    g_lit_nav_btn[1][2] = 584; g_lit_nav_btn[1][3] = 466;
    settings_card(220, 414, 360, 48, card, edge);
    char pinfo[64];
    snprintf(pinfo, sizeof(pinfo), "第 %d / %d 页   共 %d 字",
             g_lit_lib_page + 1, pages, g_lit_match_n);
    dash_text_center(400, 428, pinfo, muted, 0);
    g_lit_nav_btn[2][0] = 596; g_lit_nav_btn[2][1] = 410;
    g_lit_nav_btn[2][2] = 764; g_lit_nav_btn[2][3] = 466;
    overlay_btn(600, 414, 160, 48, "下一页", edge, ink);
}

/* 拼音搜索输入页：复用查词页 QWERTY 键位热区数组 g_kb_key_* */
static void lit_search_draw(void)
{
    uint16_t card = g_pal.card, edge = g_pal.edge, ink = g_pal.ink;
    uint16_t muted = g_pal.muted, accent = g_pal.accent;
    overlay_bg_init(OVERLAY_BG_LIT);
    overlay_topbar("识字", 6);
    lit_top_button(1, 660, 10, 110, 56, "返回", edge, ink);

    settings_card(40, 84, 720, 60, card, accent);
    if (g_lit_query[0]) dash_text(60, 104, g_lit_query, ink, 0);
    else dash_text(60, 104, "输入拼音搜索", muted, 0);
    char hint[64];
    snprintf(hint, sizeof(hint), "如 tian / hao   当前匹配 %d 字", g_lit_match_n);
    dash_tiny_text(44, 152, hint, muted);

    static const char *rows[3] = {"QWERTYUIOP", "ASDFGHJKL", "ZXCVBNM"};
    const int kh = 52, gap = 6, kw = 68, ky0 = 178;
    g_kb_key_n = 0;
    for (int r = 0; r < 3; r++) {
        const char *rs = rows[r];
        int len = (int)strlen(rs);
        int total = len * kw + (len - 1) * gap;
        int ox = (UI_W - total) / 2;
        int ky = ky0 + r * (kh + gap);
        for (int c = 0; c < len; c++) {
            int kx = ox + c * (kw + gap);
            settings_card(kx, ky, kw, kh, card, edge);
            char lab[2] = {rs[c], 0};
            dash_text_center(kx + kw / 2, ky + (kh - DASH_SMALL_H) / 2, lab, ink, 0);
            int k = g_kb_key_n++;
            g_kb_key_x0[k] = kx - 3; g_kb_key_y0[k] = ky - 3;
            g_kb_key_x1[k] = kx + kw + 3; g_kb_key_y1[k] = ky + kh + 3;
            g_kb_key_ch[k] = (char)(rs[c] - 'A' + 'a');
        }
    }
    const struct { const char *lab; int fn; } fkeys[4] = {
        {"删除", KB_FN_DEL}, {"清空", KB_FN_CLR},
        {"搜索", KB_FN_OK}, {"返回", KB_FN_BACK}
    };
    const int fy = 404, fw = 168, fh = 54;
    for (int i = 0; i < 4; i++) {
        int fx = 40 + i * (fw + 16);
        overlay_btn(fx, fy, fw, fh, fkeys[i].lab,
                    fkeys[i].fn == KB_FN_OK ? accent : edge,
                    fkeys[i].fn == KB_FN_OK ? accent : ink);
        int k = g_kb_key_n++;
        g_kb_key_x0[k] = fx - 3; g_kb_key_y0[k] = fy - 3;
        g_kb_key_x1[k] = fx + fw + 3; g_kb_key_y1[k] = fy + fh + 3;
        g_kb_key_ch[k] = (char)fkeys[i].fn;
    }
}

static void lit_lib_tap(int x, int y)
{
    if (lit_in_rect(x, y, g_lit_top_btn[0])) {
        g_lit_lib = 2; g_lit_dirty = 1;
        LOG_I("lit search open query=%s", g_lit_query);
        return;
    }
    if (lit_in_rect(x, y, g_lit_top_btn[1])) {
        g_lit_lib = 0; lit_reset_strokes();
        return;
    }
    if (lit_in_rect(x, y, g_lit_nav_btn[3])) {
        g_lit_query[0] = 0; g_lit_lib_page = 0;
        lit_query_rebuild(); g_lit_dirty = 1;
        return;
    }
    if (lit_in_rect(x, y, g_lit_nav_btn[0]) && g_lit_lib_page > 0) {
        g_lit_lib_page--; g_lit_dirty = 1; return;
    }
    if (lit_in_rect(x, y, g_lit_nav_btn[2])) {
        int pages = (g_lit_match_n + LIT_LIB_PAGE_SZ - 1) / LIT_LIB_PAGE_SZ;
        if (pages < 1) pages = 1;
        if (g_lit_lib_page + 1 < pages) { g_lit_lib_page++; g_lit_dirty = 1; }
        return;
    }
    int start = g_lit_lib_page * LIT_LIB_PAGE_SZ;
    for (int k = 0; k < LIT_LIB_PAGE_SZ; k++) {
        if (!lit_in_rect(x, y, g_lit_grid_btn[k])) continue;
        int idx = start + k;
        if (idx >= g_lit_match_n) return;
        g_lit_idx = g_lit_match[idx];
        lit_reset_strokes();
        g_lit_lib = 0;
        struct lit_entry e;
        if (lit_entry_get(g_lit_idx, &e))
            LOG_I("lit pick from lib idx=%d hanzi=%s query=%s", g_lit_idx, e.hanzi, g_lit_query);
        return;
    }
}

static void lit_search_tap(int x, int y)
{
    if (lit_in_rect(x, y, g_lit_top_btn[1])) {
        g_lit_lib = 1; g_lit_dirty = 1; return;
    }
    for (int i = 0; i < g_kb_key_n; i++) {
        if (x < g_kb_key_x0[i] || x > g_kb_key_x1[i] ||
            y < g_kb_key_y0[i] || y > g_kb_key_y1[i]) continue;
        int fn = (unsigned char)g_kb_key_ch[i];
        if (fn == KB_FN_BACK) {
            g_lit_lib = 1; g_lit_dirty = 1;
        } else if (fn == KB_FN_OK) {
            g_lit_lib = 1; g_lit_lib_page = 0; g_lit_dirty = 1;
            LOG_I("lit search submit q=%s hits=%d", g_lit_query, g_lit_match_n);
        } else if (fn == KB_FN_DEL) {
            int n = (int)strlen(g_lit_query);
            if (n > 0) g_lit_query[n - 1] = 0;
            lit_query_rebuild(); g_lit_dirty = 1;
        } else if (fn == KB_FN_CLR) {
            g_lit_query[0] = 0; lit_query_rebuild(); g_lit_dirty = 1;
        } else if (fn >= 'a' && fn <= 'z') {
            int n = (int)strlen(g_lit_query);
            if (n < (int)sizeof(g_lit_query) - 1) {
                g_lit_query[n] = (char)fn; g_lit_query[n + 1] = 0;
                lit_query_rebuild(); g_lit_dirty = 1;
            }
        }
        return;
    }
}

static void lit_card_draw(void)
{
    if (g_lit_lib == 1) { lit_lib_draw(); return; }
    if (g_lit_lib == 2) { lit_search_draw(); return; }
    uint16_t card = g_pal.card, edge = g_pal.edge, ink = g_pal.ink;
    uint16_t muted = g_pal.muted, accent = g_pal.accent;
    overlay_bg_init(OVERLAY_BG_LIT);

    /* 顶栏 76px：统一插画暗化顶栏 + 48px 识字图标 + 36px 抗锯齿标题 + 字库入口 */
    overlay_topbar("识字", 6); /* 关闭统一用短按 HOME，不再绘制 X 按钮 */
    lit_top_button(0, 660, 10, 110, 56, "字库", accent, accent);

    /* 中央大字卡：左侧田字格 200×200（灰色楷体底稿 + 红色笔顺），右侧拼音拆分 */
    const int CX = 60, CY = 84, CW = 680, CH = 270;
    const int OX = 110, OY = 100;
    settings_card(CX, CY, CW, CH, card, accent);
    struct lit_entry e;
    if (lit_entry_get(g_lit_idx, &e)) {
        char seq[40];
        snprintf(seq, sizeof(seq), "%d / %u   %s", g_lit_idx + 1, (unsigned)g_lit_count, e.hanzi);
        /* 汉字序号含动态字形，序号用抗锯齿 ASCII + 点阵汉字保持完整 */
        fb_subtitle(360, 96, 340, 1, muted, 14, seq);
        /* 田字格边框 + 虚线十字 */
        fb_rect(OX - 2, OY - 2, 204, 2, edge);
        fb_rect(OX - 2, OY + 200, 204, 2, edge);
        fb_rect(OX - 2, OY - 2, 2, 204, edge);
        fb_rect(OX + 200, OY - 2, 2, 204, edge);
        for (int k = 0; k < 200; k += 10) {
            fb_rect(OX + k, OY + 99, 5, 2, edge);
            fb_rect(OX + 99, OY + k, 2, 5, edge);
        }
        /* 灰色楷体底稿（与红色笔顺同源轮廓，保证完全覆盖） */
        lit_outline_base_draw(g_lit_idx, OX, OY, ov_dark() ? g_pal.muted : 0xC618);
        /* 红色笔顺：已完成 + 当前进度 */
        lit_stroke_draw(g_lit_idx, OX, OY, g_lit_done, g_lit_frac);
        /* 带声调拼音位图居中于田字格下方 */
        lit_bitmap_draw(g_lit_map + e.end_off, e.pw, e.ph,
                        OX + (200 - e.pw) / 2, OY + 206, accent);

        char ini[8], fin[8], plain[8];
        lit_pinyin_get(g_lit_idx, ini, fin, plain);
        if (ini[0] && plain[0]) {
            char split[32];
            snprintf(split, sizeof(split), "%s + %s", ini, plain);
            dash_text(360, 138, split, accent, 0);
        } else {
            dash_text(360, 136, "整体认读", accent, 0);
        }
        char pinfo[48];
        /* 初始 0/总笔画，写完第一笔才显示 1/总笔画 */
        snprintf(pinfo, sizeof(pinfo), "笔画 %d / %d", g_lit_done, g_lit_total);
        dash_tiny_text(360, 186, pinfo, ink);
        const char *st = g_lit_auto ? "动态笔顺中" :
                         (g_lit_step_anim ? "单步书写中" :
                          (g_lit_playing ? "拼读发音中" : "红色为笔顺"));
        dash_tiny_text(360, 224, st, g_lit_auto || g_lit_step_anim ? LIT_RED : muted);
        dash_tiny_text(360, 264, "点拼读听声母+韵母+整字", muted);
    } else {
        dash_text_center(CX + CW / 2, CY + 110, "字形数据不可用", muted, 0);
    }

    /* 底部两行 6 按钮：热区整框外扩 4px（行间 8px 不重叠） */
    const int BX[3] = { 40, 290, 540 }, BW = 220, BH = 46;
    const int BY[2] = { 362, 416 };
    const char *labels[6] = { "上一个", "下一个", "动态笔顺", "单步", "拼读", "整字" };
    for (int i = 0; i < 6; i++) {
        int c = i % 3, r = i / 3;
        int x = BX[c], y = BY[r];
        uint16_t ec = (i == 2 || i == 4 || i == 5) ? accent : edge;
        uint16_t tc = (i == 2 || i == 4 || i == 5) ? accent : ink;
        g_lit_btn[i][0] = x - 4; g_lit_btn[i][1] = y - 4;
        g_lit_btn[i][2] = x + BW + 4; g_lit_btn[i][3] = y + BH + 4;
        overlay_btn(x, y, BW, BH, labels[i], ec, tc);
    }
}

static void lit_card_tap(int x, int y)
{
    g_lit_until_ms = mono_ms() + LIT_MS;
    if (g_lit_lib == 1) { lit_lib_tap(x, y); return; }
    if (g_lit_lib == 2) { lit_search_tap(x, y); return; }
    if (lit_in_rect(x, y, g_lit_top_btn[0])) {
        g_lit_lib = 1; g_lit_lib_page = 0; g_lit_dirty = 1;
        LOG_I("lit library open query=%s hits=%d", g_lit_query, g_lit_match_n);
        return;
    }
    for (int i = 0; i < 6; i++) {
        if (x < g_lit_btn[i][0] || x > g_lit_btn[i][2] ||
            y < g_lit_btn[i][1] || y > g_lit_btn[i][3]) continue;
        struct lit_entry e;
        if (!lit_entry_get(g_lit_idx, &e)) return;
        if (i == 0) { /* 上一个 */
            if (g_lit_idx > 0) { g_lit_idx--; lit_reset_strokes(); }
        } else if (i == 1) { /* 下一个 */
            if (g_lit_idx + 1 < (int)g_lit_count) { g_lit_idx++; lit_reset_strokes(); }
        } else if (i == 2) { /* 动态笔顺（每次点从头播放） */
            g_lit_done = 0; g_lit_frac = 0;
            g_lit_step_anim = 0; g_lit_auto = (g_lit_total > 0);
            g_lit_stroke_start_ms = mono_ms();
            g_lit_dirty = 1;
            LOG_I("lit stroke auto start idx=%d total=%d", g_lit_idx, g_lit_total);
        } else if (i == 3) { /* 单步（下一笔渐进动画，写完整字后自动从头循环） */
            g_lit_auto = 0;
            if (g_lit_total <= 0) return;
            if (g_lit_done >= g_lit_total) g_lit_done = 0;
            g_lit_frac = 0; g_lit_step_anim = 1;
            g_lit_stroke_start_ms = mono_ms();
            g_lit_dirty = 1;
            LOG_I("lit stroke step idx=%d stroke=%d/%d",
                   g_lit_idx, g_lit_done, g_lit_total);
        } else if (i == 4 || i == 5) { /* 拼读 / 整字 */
            char ini[8], fin[8], plain[8], seq[64] = "";
            lit_pinyin_get(g_lit_idx, ini, fin, plain);
            if (i == 4) {
                if (ini[0]) { strcat(seq, ini); strcat(seq, "|"); }
                if (fin[0]) { strcat(seq, fin); strcat(seq, "|"); }
            }
            strcat(seq, e.hanzi);
            lit_play_keys(seq);
            g_lit_dirty = 1;
            LOG_I("lit speak mode=%s seq=%s", i == 4 ? "phonics" : "word", seq);
        }
        return;
    }
}

/* 单像素 alpha 混合到物理旋转 framebuffer */
static void dash_blend_px(int x, int y, uint16_t c, int a)
{
    if (!g_fb || a <= 0 || x < 0 || x >= UI_W || y < 0 || y >= UI_H) return;
    int idx = x * FB_PHYS_W + (FB_PHYS_W - 1 - y);
    if (a >= 255) { g_fb[idx] = c; return; }
    uint16_t dst = g_fb[idx];
    int dr = (dst >> 11) & 31, dg = (dst >> 5) & 63, db = dst & 31;
    int sr = (c >> 11) & 31, sg = (c >> 5) & 63, sb = c & 31;
    int nr = (sr * a + dr * (255 - a)) / 255;
    int ng = (sg * a + dg * (255 - a)) / 255;
    int nb = (sb * a + db * (255 - a)) / 255;
    g_fb[idx] = (uint16_t)((nr << 11) | (ng << 5) | nb);
}

/* 抗锯齿 RGBA 位图混合：每像素 3B = [RGB565 LE][alpha]，贴合任意插画背景 */
static void dash_blit_rgba(const uint8_t *rgba, int w, int h, int ox, int oy)
{
    if (!g_fb) return;
    for (int yy = 0; yy < h; yy++) {
        for (int xx = 0; xx < w; xx++) {
            const uint8_t *q = rgba + ((size_t)yy * w + xx) * 3;
            int a = q[2];
            if (a) dash_blend_px(ox + xx, oy + yy, (uint16_t)(q[0] | (q[1] << 8)), a);
        }
    }
}

/* 按单色着色字形（1B/像素 alpha，省 2/3 体积） */
static void dash_blit_tint(const uint8_t *alpha, int w, int h, int ox, int oy, uint16_t color)
{
    if (!g_fb) return;
    for (int yy = 0; yy < h; yy++) {
        const uint8_t *row = alpha + (size_t)yy * w;
        for (int xx = 0; xx < w; xx++) {
            int a = row[xx];
            if (a) dash_blend_px(ox + xx, oy + yy, color, a);
        }
    }
}

/* 36x36 抗锯齿大标题单字（设置/查单词/识字） */
static void dash_title_draw(int x, int y, uint32_t cp, uint16_t color)
{
    for (int i = 0; i < DASH_TITLE_N; i++) {
        if (g_dash_title_cp[i] == cp) {
            dash_blit_tint(g_dash_title_atlas + (size_t)i * DASH_TITLE_W * DASH_TITLE_H,
                           DASH_TITLE_W, DASH_TITLE_H, x, y, color);
            return;
        }
    }
}

static void dash_title_text(int x, int y, const char *s, uint16_t color)
{
    if (!s) return;
    const unsigned char *p = (const unsigned char *)s;
    while (*p) {
        uint32_t cp = utf8_next(&p);
        dash_title_draw(x, y, cp, color);
        x += DASH_TITLE_W + 2;
    }
}

static int dash_glyph_idx(uint32_t cp)
{
    for (int i = 0; i < DASH_SMALL_N; i++)
        if (g_dash_small_cp[i] == cp) return i;
    return -1;
}

/* T5.55: 统一走 GBFA 全字集抗锯齿字库，内嵌字库仅作字库文件缺失时回退 */
static int aa_adv_for(int id, uint32_t cp, const uint8_t *alpha)
{
    struct aa_font *f = &g_aa[id];
    if (cp == ' ') return (f->w == AA_MAIN_W) ? 5 : 3;
    if (cp == '.') return (f->w == AA_MAIN_W) ? 4 : 3;
    if (cp < 128) {
        int a = aa_ink_adv(alpha, f->w, f->h);
        return a < 4 ? 4 : (a > f->w - 1 ? f->w - 1 : a);
    }
    return f->w;
}

/* 变宽排版：ASCII 按实际字形宽度推进，中文保持全宽；'.' 窄推进贴紧数字 */
static int dash_text_width(const char *s)
{
    if (!s) return 0;
    int w = 0;
    const unsigned char *p = (const unsigned char *)s;
    while (*p) {
        uint32_t cp = utf8_next(&p);
        const uint8_t *g = aa_lookup(AA_MAIN, cp, NULL);
        if (g) { w += aa_adv_for(AA_MAIN, cp, g); continue; }
        int k = dash_glyph_idx(cp);
        w += k >= 0 ? g_dash_small_adv[k] : 10;
    }
    return w;
}

static void dash_text(int x, int y, const char *s, uint16_t color, int shadow)
{
    if (!g_fb || !s) return;
    int cx = x;
    const unsigned char *p = (const unsigned char *)s;
    while (*p) {
        uint32_t cp = utf8_next(&p);
        const uint8_t *g = aa_lookup(AA_MAIN, cp, NULL);
        if (g) {
            int adv = aa_adv_for(AA_MAIN, cp, g);
            if (shadow) dash_blit_tint(g, AA_MAIN_W, AA_MAIN_H, cx + 1, y + 1, 0x014A);
            dash_blit_tint(g, AA_MAIN_W, AA_MAIN_H, cx, y, color);
            cx += adv;
            continue;
        }
        int k = dash_glyph_idx(cp);
        int adv = 10;
        if (k >= 0) {
            adv = g_dash_small_adv[k];
            const uint8_t *bg = g_dash_small_font + (size_t)k * DASH_SMALL_W * DASH_SMALL_H;
            if (shadow) dash_blit_tint(bg, DASH_SMALL_W, DASH_SMALL_H, cx + 1, y + 1, 0x014A);
            dash_blit_tint(bg, DASH_SMALL_W, DASH_SMALL_H, cx, y, color);
        }
        cx += adv;
    }
}

static void dash_text_center(int center_x, int y, const char *s, uint16_t color, int shadow)
{
    dash_text(center_x - dash_text_width(s) / 2, y, s, color, shadow);
}

static int dash_tiny_width(const char *s)
{
    if (!s) return 0;
    int w = 0;
    const unsigned char *p = (const unsigned char *)s;
    while (*p) {
        uint32_t cp = utf8_next(&p);
        const uint8_t *g = aa_lookup(AA_SUB, cp, NULL);
        if (g) { w += aa_adv_for(AA_SUB, cp, g); continue; }
        int k = dash_glyph_idx(cp);
        w += k >= 0 ? g_dash_tiny_adv[k] : 6;
    }
    return w;
}

static void dash_tiny_text(int x, int y, const char *s, uint16_t color)
{
    if (!g_fb || !s) return;
    int cx = x;
    const unsigned char *p = (const unsigned char *)s;
    while (*p) {
        uint32_t cp = utf8_next(&p);
        const uint8_t *g = aa_lookup(AA_SUB, cp, NULL);
        if (g) {
            int adv = aa_adv_for(AA_SUB, cp, g);
            dash_blit_tint(g, AA_SUB_W, AA_SUB_H, cx, y, color);
            cx += adv;
            continue;
        }
        int k = dash_glyph_idx(cp);
        int adv = 6;
        if (k >= 0) {
            adv = g_dash_tiny_adv[k];
            const uint8_t *bg = g_dash_tiny_font + (size_t)k * DASH_TINY_W * DASH_TINY_H;
            dash_blit_tint(bg, DASH_TINY_W, DASH_TINY_H, cx, y, color);
        }
        cx += adv;
    }
}

static void dash_tiny_center(int cx, int y, const char *s, uint16_t color)
{
    dash_tiny_text(cx - dash_tiny_width(s) / 2, y, s, color);
}

/* 查词页单词大字排版宽度（42x50 抗锯齿 ASCII，缺失字符按 12px 计） */
static int dash_big_width(const char *s)
{
    int total = 0;
    for (const char *q = s; *q; q++) {
        const char *p = strchr(g_dash_big_cp, *q);
        total += p ? g_dash_big_adv[p - g_dash_big_cp] : 12;
    }
    return total;
}

/* 查词页单词大字（42x50 抗锯齿 ASCII，缺失字符回退 dash_text） */
static void dash_big_center(int cx, int y, const char *s, uint16_t color, int shadow)
{
    if (!g_fb || !s) return;
    int total = dash_big_width(s);
    int x = cx - total / 2;
    for (; *s; s++) {
        const char *p = strchr(g_dash_big_cp, *s);
        if (p) {
            int k = (int)(p - g_dash_big_cp);
            const uint8_t *g = g_dash_big_ascii + (size_t)k * DASH_BIG_W * DASH_BIG_H;
            if (shadow) dash_blit_tint(g, DASH_BIG_W, DASH_BIG_H, x + 1, y + 2, 0x014A);
            dash_blit_tint(g, DASH_BIG_W, DASH_BIG_H, x, y, color);
            x += g_dash_big_adv[k];
        } else {
            char tmp[2] = {*s, 0};
            dash_text(x, y + 12, tmp, color, shadow);
            x += 10;
        }
    }
}

/* 预渲染抗锯齿大时钟：HH:MM */
static void dash_clock_draw(int x, int y, const char *s)
{
    static const char keys[] = "0123456789:";
    int cx = x;
    for (; *s; s++) {
        const char *p = strchr(keys, *s);
        int k = p ? (int)(p - keys) : 0;
        int adv = (*s == ':') ? 22 : DASH_DIGIT_CW;
        int gx = cx - (DASH_DIGIT_CW - adv) / 2;
        const uint8_t *g = g_dash_digit_atlas + (size_t)k * DASH_DIGIT_CW * DASH_DIGIT_CH * 3;
        dash_blit_rgba(g, DASH_DIGIT_CW, DASH_DIGIT_CH, gx, y);
        cx += adv;
    }
}

/* T5.26: 音量 OSD 独立绘制，dashboard 与所有覆盖层（识字/查词/设置/WiFi）统一叠加，
 * 避免各覆盖层 goto present 时跳过 OSD 造成「按音量键没反应」的错觉。 */
static void vol_osd_draw(void)
{
    if (!g_fb || !g_osd_active || g_osd_vol < 0) return;
    char line[32];
    int bx = 300, by = 152, bw = 200, bh = 132;
    fb_rect(bx, by, bw, bh, 0x10A2);
    fb_rect(bx, by, bw, 2, 0x5AEB);
    fb_rect(bx, by + bh - 2, bw, 2, 0x5AEB);
    fb_rect(bx, by, 2, bh, 0x5AEB);
    fb_rect(bx + bw - 2, by, 2, bh, 0x5AEB);

    int os = zone_scale(Z_OSD);
    uint16_t oc = zone_color(Z_OSD);
    int ls = os / 3;
    if (ls < 1) ls = 1;
    if (ls > 2) ls = 2;
    zone_apply(Z_OSD);
    const char *vl = "VOLUME";
    int vlw = (int)strlen(vl) * 6 * ls - ls;
    fb_ascii(bx + (bw - vlw) / 2, by + 8, ls, oc, vl);

    snprintf(line, sizeof(line), "%d", g_osd_vol);
    int vw = (int)strlen(line) * 6 * os - os;
    int ny = by + 28 + (56 - 7 * os) / 2;
    fb_ascii(bx + (bw - vw) / 2, ny, os, oc, line);

    int bar_x = bx + 24, bar_w = bw - 48, bar_y = by + 102, bar_h = 8;
    fb_rect(bar_x, bar_y, bar_w, bar_h, 0x2945);
    int fill_w = g_osd_vol * bar_w / 40;
    if (fill_w > 0) fb_rect(bar_x, bar_y, fill_w, bar_h, 0x07FF);
}

static void dash_card_panel(int x, int y, int w, int h, int r,
                            uint16_t tint, int a, uint16_t edge);

/* T5.32: 语音唤醒动画 HUD —— 最小代价复用 hud_tick() 状态机与 g_hud.wave_phase，
 * 零新增磁盘资源；在 present_osd 处统一叠加到 dashboard 与全部覆盖层页面。 */
static void wake_hud_draw(void)
{
    if (!g_fb || !g_hud.active) return;
    uint16_t col;
    const char *tip;
    if (strcmp(g_hud_state, "STATE:LISTENING") == 0) {
        col = rgb565(60, 230, 140); tip = "正在聆听，请说话";
    } else if (strcmp(g_hud_state, "STATE:SPEAKING") == 0) {
        col = rgb565(210, 130, 255); tip = "小智正在回答";
    } else if (strcmp(g_hud_state, "STATE:CONNECTING") == 0) {
        col = rgb565(80, 200, 255); tip = "正在连接小智";
    } else {
        col = rgb565(110, 130, 155); tip = "对话结束";
    }

    int fade = 100;
    if (g_hud.hold_until_ms) {
        uint64_t now = mono_ms();
        fade = now < g_hud.hold_until_ms ? (int)((g_hud.hold_until_ms - now) * 100 / ZB_HUD_HOLD_MS) : 0;
        if (fade < 0) fade = 0;
    }

    int X = 180, Y = 148, W = 440, H = 184;
    uint16_t tint = g_ui_theme == 2 ? rgb565(10, 20, 36) : rgb565(255, 255, 255);
    dash_card_panel(X, Y, W, H, 18, tint, 255, col);
    fb_rect(X + 18, Y + 18, W - 36, 4, col);
    int tw = (int)strlen(tip) / 3 * 16; /* 全中文 UTF-8，字库 16px */
    fb_subtitle(X + (W - tw) / 2, Y + 42, W - 40, 1, col, 16, tip);

    int step = 22, bw = 14, wave_w = 7 * step - (step - bw);
    int wx = X + (W - wave_w) / 2, cy = Y + 132;
    for (int i = 0; i < 7; i++) {
        int p = (g_hud.wave_phase + i * 2) % ZB_HUD_PHASE_MAX;
        int amp = 6 + (p < 5 ? p * 3 : (9 - p) * 3); /* 6..18 */
        if (fade < 100) amp = 3 + (amp - 3) * fade / 100;
        fb_rect(wx + i * step, cy - amp, bw, amp * 2, col);
    }
}

/* T5.30/T5.59: 状态胶囊内 20x20 动态 WiFi 图标。
 * 旧版 1px 硬边同心弧在 20px 胶囊里过细、断续，与相邻电池图标视觉重量不匹配；
 * 改为 2px 弧线 + 4x4 子像素覆盖率抗锯齿（dash_blend_px 混合到胶囊背景），
 * 未激活弧用淡蓝 dim 保持层次，断连时叠橙红斜杠；占位不变，文字起点仍 x+34。 */
static void dash_wifi_icon(int x, int y, int bars, uint16_t col, uint16_t dim)
{
    static const int rad[3] = { 4, 8, 12 };  /* 1/4 像素单位见下方 R = rad[k]*4 */
    int cx4 = 10 * 4, cy4 = 16 * 4;          /* 20x20 图标内的局部圆心 */
    const uint16_t off_color = 0xE2C7;       /* 断连斜杠/圆点：橙红 */
    for (int py = 0; py < 20; py++) {
        for (int px = 0; px < 20; px++) {
            int cov[3] = { 0, 0, 0 }, dot = 0, slash = 0;
            for (int sy = 0; sy < 4; sy++) {
                for (int sx = 0; sx < 4; sx++) {
                    int X = (px * 4 + sx + 2) - cx4;
                    int Y = (py * 4 + sy + 2) - cy4;
                    int d2 = X * X + Y * Y;
                    /* 上半扇形 ±55°：与竖直向上夹角内才计弧 */
                    if (Y < 0 && abs(X) * 7 <= -Y * 10) {
                        for (int k = 0; k < 3; k++) {
                            int R = rad[k] * 4;
                            if (d2 >= (R - 4) * (R - 4) && d2 <= (R + 4) * (R + 4))
                                cov[k]++;
                        }
                    }
                    if (d2 <= 6 * 6) dot++;
                    if (bars == 0 && (px * 4 + sx + 2) >= 3 * 4 &&
                        (px * 4 + sx + 2) <= 17 * 4 && abs(X + Y) <= 4)
                        slash++;
                }
            }
            for (int k = 2; k >= 0; k--) {
                if (cov[k]) {
                    uint16_t layer = (k < bars) ? col : dim;
                    dash_blend_px(x + px, y + py, layer, cov[k] * 255 / 16);
                }
            }
            if (dot)
                dash_blend_px(x + px, y + py, bars ? col : off_color, dot * 255 / 16);
            if (slash)
                dash_blend_px(x + px, y + py, off_color, slash * 255 / 16);
        }
    }
}

/* T5.30/T5.44: 状态胶囊内 20x20 动态电池图标（按实际电量填充 0..4 格，低电量变橙/红；
 * 充电态电量格转绿并在右侧叠加闪电，文字起点 x+34 不受影响） */
static void dash_battery_icon(int x, int y, int pct, uint16_t col, int chg)
{
    if (chg) col = 0x1A63; /* 充电时外框统一绿色，不再按低电量报红 */
    fb_rect(x + 1, y + 4, 16, 1, col);
    fb_rect(x + 1, y + 14, 16, 1, col);
    fb_rect(x + 1, y + 4, 1, 11, col);
    fb_rect(x + 16, y + 4, 1, 11, col);
    fb_rect(x + 17, y + 7, 2, 5, col);
    int cells = (pct < 0) ? 0 : (pct + 24) / 25;
    if (cells > 4) cells = 4;
    uint16_t fill = chg ? 0x1A63 : ((pct >= 40) ? 0x1A63 : (pct >= 20) ? 0xFD20 : 0xF800);
    for (int k = 0; k < 4; k++)
        fb_rect(x + 3 + k * 3, y + 6, 2, 7, (k < cells) ? fill : (chg ? 0xD6BE : 0xBDF7));
    if (chg) {
        /* 闪电位于 x+20..x+24（胶囊 x+28..x+32），与 x+34 文字留 2px 间距 */
        uint16_t bolt = (chg == 2) ? 0x1A63 : 0x06DF;
        fb_rect(x + 22, y + 1, 3, 4, bolt);
        fb_rect(x + 20, y + 4, 4, 4, bolt);
        fb_rect(x + 21, y + 8, 4, 4, bolt);
        fb_rect(x + 20, y + 11, 3, 2, bolt);
        fb_px(x + 23, y + 2, 0xFFFF);
    }
}

/* 状态胶囊：icon_kind 1=WiFi 2=电池（左 8 + 图标 20 + 间距 6 = 文字起点 x+34）；
 * 0=纯文案（文字起点 x+11，左右 11px 内边距），四枚胶囊共享左边界 x=104 / 高 28 / 间距 8 网格 */
static int dash_status_pill(int x, int y, int icon_kind, const char *text,
                            uint16_t bg, uint16_t ink)
{
    int tw = dash_text_width(text);
    int w = (icon_kind ? 34 : 11) + tw + 10;
    fb_round_rect(x, y, w, 28, 14, 0xFFFF);
    fb_round_rect(x + 1, y + 1, w - 2, 26, 13, bg);
    if (icon_kind == 1) dash_wifi_icon(x + 8, y + 4, wifi_bars(), 0x1A5F, 0x859F);
    else if (icon_kind == 2) dash_battery_icon(x + 8, y + 4, battery_pct(), ink, battery_charge_state());
    dash_text(x + (icon_kind ? 34 : 11), y + 4, text, ink, 0);
    return w;
}

/* ---- T5.44 充电动画 ----
 * 调研：原厂 /usr/local/resource/swf/charging.swf（70帧@24fps，#081f2c 深青蓝 +
 * #ffffff / #00b5e2 矢量，applib 消息驱动）、charge_full.swf（37帧）；
 * 竞品 zhiban-ui 电池胶囊内加闪电 + 充电电压/电流，小花 OS 用 status/charge_type +
 * LED 节奏，均无全屏阻塞动画。方案：保留原厂「插线即提示、充满即提示、点按可跳过」
 * 交互，用纯 framebuffer 自绘（不加载 libeasy_swf.so，避免 applib GUI 与内存回退），
 * 动画结束回到 dashboard，充电态在电池胶囊常驻。 */
#define FX_CHARGE_MS 4200
#define FX_FULL_MS   3200
static uint64_t g_charge_until_ms = 0;
static uint64_t g_charge_start_ms = 0;
static int g_charge_anim_full = 0;
static int g_charge_state = -1;   /* -1=未初始化 0=未充电 1=充电中 2=已充满 */

static int charge_overlay_blocked(void)
{
    return g_lit_active || g_word_active || g_time_edit_active || g_about_active ||
           g_settings_active || g_native_dialog_active ||
           g_boot_until_ms || g_shutdown_until_ms || g_poweroff_at_ms ||
           g_screen_off || g_stby_state != 0;
}

static void fx_draw_charge_overlay(void)
{
    uint64_t now = mono_ms();
    int pct = battery_pct();
    if (pct < 0) pct = 0;
    if (pct > 100) pct = 100;
    int full = g_charge_anim_full;
    int elapsed = (int)(now - g_charge_start_ms);
    if (elapsed < 0) elapsed = 0;

    /* 原厂 charging.swf 背景色 #081f2c，渐变 + 呼吸光晕 */
    for (int y = 0; y < UI_H; y += 8) {
        int r = 8 + (y * 10) / UI_H;
        int g = 31 + (y * 26) / UI_H;
        int b = 44 + (y * 42) / UI_H;
        fb_rect(0, y, UI_W, 8, rgb565(r, g, b));
    }
    int pulse = (int)((now / 180) % 12);
    int glow = pulse < 6 ? pulse * 3 : (11 - pulse) * 3;
    uint16_t halo = rgb565(10 + glow, 60 + glow * 2, 95 + glow * 3);
    fb_rect(0, 0, UI_W, 2, halo);
    fb_rect(0, UI_H - 2, UI_W, 2, halo);

    /* 36px 抗锯齿标题：充电中 / 已充满 */
    const char *title = full ? "已充满" : "充电中";
    int title_w = 3 * (DASH_TITLE_W + 2) - 2;
    dash_title_text((UI_W - title_w) / 2, 44, title, full ? 0x1A63 : 0xFFFF);

    /* 居中大电池：圆角外框 + 正极 + 逐格填充（插线 1.2s 内由 0 涨到当前电量） */
    int bx = 305, by = 140, bw = 190, bh = 156;
    uint16_t edge = full ? 0x1A63 : 0xBDF7;
    uint16_t fill = full ? 0x1A63 : 0x06DF;
    fb_round_rect(bx - 4, by - 4, bw + 8, bh + 8, 20, rgb565(4, 18, 28));
    fb_round_rect(bx, by, bw, bh, 16, edge);
    fb_round_rect(bx + 4, by + 4, bw - 8, bh - 8, 12, rgb565(6, 25, 38));
    fb_round_rect(bx + bw + 2, by + 52, 12, 52, 5, edge);

    int target = full ? 100 : pct;
    int anim = elapsed < 1200 ? (target * elapsed) / 1200 : target;
    int inner_h = bh - 16;
    int fh = (inner_h * anim) / 100;
    if (fh > 0) {
        int y0 = by + bh - 8 - fh;
        for (int k = 0; k < 4; k++) {
            int top = by + bh - 8 - (k + 1) * (inner_h / 4) + 2;
            int bottom = top + (inner_h / 4 - 4);
            if (top < y0) top = y0;
            if (bottom > top) fb_round_rect(bx + 8, top, bw - 16, bottom - top, 4, fill);
        }
    }
    /* 流光扫过（仅充电中） */
    if (!full) {
        int sy = by + 8 + (int)(((now / 24) % (uint64_t)(bh - 24)));
        fb_rect(bx + 12, sy, bw - 24, 3, 0xFFFF);
    }
    /* 居中白/青闪电：随呼吸微亮 */
    uint16_t bolt = (pulse % 2) ? 0xFFFF : 0xE7FF;
    int cx = bx + bw / 2, cy = by + bh / 2;
    for (int dy = -34; dy <= 34; dy += 2) {
        int t = dy + 34;
        int off, w;
        if (t < 26)      { off = 10 - t * 2 / 5; w = 10; }
        else if (t < 34) { off = -1; w = 10 + (t - 26); }
        else             { off = -1 - (t - 34) / 3; w = 18 - (t - 34) * 2 / 5; }
        if (w < 3) w = 3;
        fb_rect(cx + off, cy + dy, w, 2, bolt);
    }

    /* 42x50 抗锯齿百分比大字 */
    char pstr[16];
    snprintf(pstr, sizeof(pstr), "%d%%", pct);
    dash_big_center(UI_W / 2, 320, pstr, full ? 0x1A63 : 0xBDF7, 1);

    gb_ensure(16);
    fb_text_center(398, 440, 0x9CD3, 16, "点按任意触摸区可跳过");
}

/* 每 ~330ms 采样充电状态；仅在状态跃迁时触发动画，动画期间 ~11fps 重绘 */
static int charge_state_poll(int key_evt, int ticks, int *active_out)
{
    int need = 0;
    /* 开机动画/熄屏期间延后状态采样，避免插线充电被开机动画吞掉且不补播 */
    if ((ticks % 10) == 0 && g_boot_until_ms == 0 && !g_screen_off) {
        int st = battery_charge_state();
        if (st != g_charge_state) {
            LOG_I("charge state %d -> %d pct=%d", g_charge_state, st, battery_pct());
            g_charge_state = st;
            if (st == 1 || st == 2) {
                *active_out = 1; /* 插线/充满视为活动，唤醒屏保并重置待机计时 */
                if (g_stby_state != 0) { g_stby_state = 0; need = 1; }
                if (!charge_overlay_blocked()) {
                    g_charge_anim_full = (st == 2);
                    g_charge_start_ms = mono_ms();
                    g_charge_until_ms = g_charge_start_ms + (st == 2 ? FX_FULL_MS : FX_CHARGE_MS);
                    need = 1;
                }
            } else {
                g_charge_until_ms = 0;
                need = 1;
            }
        }
    }
    if (g_charge_until_ms) {
        uint64_t now = mono_ms();
        if (charge_overlay_blocked() || key_evt) {
            g_charge_until_ms = 0;
            need = 1;
            LOG_I("charge fx skipped (key=%d)", key_evt);
        } else if (now >= g_charge_until_ms) {
            g_charge_until_ms = 0;
            need = 1;
            LOG_I("charge fx end");
        } else if ((ticks % 3) == 0) {
            need = 1; /* ~11fps 动画 */
        }
    }
    return need;
}

/* T5.60 低电保护：两级阈值（电压为主、容量为辅），仅放电且未充电时生效。
 * 预警：<=20% 或 <=3.55V -> dashboard 轻量提示条（滞回解除，避免边界抖动刷屏）；
 * 危急：<=5% 或 <=3.35V 连续 2s -> 写标记并复用 fx_shutdown_start() 自绘关机
 *       横幅 + /sbin/poweroff -f，不再依赖 /tmp/sair_cmd.json 与 applib 消息链。
 * 权威态 g_low_bat_guard 由 xwebd 持久化，与 xwplug_battery 底层兜底共用。 */
static int g_low_bat_warn = 0;
static int g_low_bat_crit_streak = 0;
static uint64_t g_low_bat_poll_ms = 0;

static void power_guard_tick(int ticks)
{
    if (g_boot_until_ms || g_poweroff_at_ms || g_shutdown_until_ms || g_charge_until_ms) return;
    uint64_t now = mono_ms();
    if (!g_settings_active && now - g_low_bat_poll_ms >= 5000) {
        g_low_bat_poll_ms = now;
        settings_led_poll(); /* 同步面板/底层插件改过的 low_bat_guard 与定时关机 */
    }
    /* T5.61 定时关机到期：复用已验收的自绘关机横幅 + /sbin/poweroff -f */
    if (g_timed_deadline > 0 && (long)time(NULL) >= g_timed_deadline) {
        LOG_I("timed shutdown due deadline=%ld min=%d", g_timed_deadline, g_timed_min);
        g_timed_deadline = 0;
        g_timed_min = 0;
        g_tsd_mode = 0;
        g_low_bat_warn = 0;
        fx_shutdown_start();
        g_tap_dirty = 1;
        return;
    }
    if (!g_low_bat_guard) {
        if (g_low_bat_warn) { g_low_bat_warn = 0; g_tap_dirty = 1; }
        g_low_bat_crit_streak = 0;
        return;
    }
    if ((ticks % 30) != 0) return; /* ~1s 采样 */

    char vb[16] = {0}, cb[16] = {0}, s[8] = {0};
    int volt = (read_trim("/sys/class/power_supply/battery/voltage_now", vb, sizeof(vb)) > 0) ? atoi(vb) : -1;
    int cap  = (read_trim("/sys/class/power_supply/battery/capacity", cb, sizeof(cb)) > 0) ? atoi(cb) : -1;
    int chg = battery_charge_state();
    int usb = (read_trim("/sys/class/power_supply/atc260x-usb/online", s, sizeof(s)) > 0) ? atoi(s) : 0;
    int wall = (read_trim("/sys/class/power_supply/atc260x-wall/online", s, sizeof(s)) > 0) ? atoi(s) : 0;
    if (chg > 0 || usb > 0 || wall > 0) {
        if (g_low_bat_warn) { g_low_bat_warn = 0; g_tap_dirty = 1; LOG_I("low bat warn cleared by charge"); }
        g_low_bat_crit_streak = 0;
        unlink("/tmp/.low_bat_shutting_down");
        return;
    }

    int warn = (cap >= 0 && cap <= 20) || (volt > 0 && volt <= 3550000);
    int crit = (cap >= 0 && cap <= 5)  || (volt > 0 && volt <= 3350000);
    if (warn && !g_low_bat_warn) {
        g_low_bat_warn = 1;
        g_tap_dirty = 1;
        LOG_I("low battery warn cap=%d volt=%d", cap, volt);
    } else if (g_low_bat_warn && cap > 25 && volt > 3650000) {
        g_low_bat_warn = 0; /* 滞回解除 */
        g_tap_dirty = 1;
    }
    if (crit) {
        if (++g_low_bat_crit_streak >= 2) {
            int fd = open("/tmp/.low_bat_shutting_down", O_WRONLY | O_CREAT | O_TRUNC, 0644);
            if (fd >= 0) close(fd);
            fd = open(RES_ROOT "/logs/lowbattery.log", O_WRONLY | O_CREAT | O_APPEND, 0644);
            if (fd >= 0) {
                char lbuf[128];
                int n = snprintf(lbuf, sizeof(lbuf), "LOWBAT launcher cap=%d v=%d -> self poweroff\n", cap, volt);
                if (n > 0) write(fd, lbuf, (size_t)n);
                close(fd);
            }
            LOG_E("low battery critical cap=%d volt=%d -> shutdown", cap, volt);
            g_low_bat_warn = 0;
            fx_shutdown_start();
            g_tap_dirty = 1;
        }
    } else {
        g_low_bat_crit_streak = 0;
    }
}

/* T5.31: 与状态胶囊同材质的圆角卡片（半透明底 + 1px 描边，透出插画） */
static void dash_card_panel(int x, int y, int w, int h, int r,
                            uint16_t tint, int a, uint16_t edge)
{
    if (!g_fb) return;
    int r2 = r * r;
    for (int yy = 0; yy < h; yy++) {
        int inset = 0;
        if (yy < r || yy >= h - r) {
            int dy = (yy < r) ? (r - yy) : (yy - (h - r - 1));
            int s = 0;
            while (s < r && (s + 1) * (s + 1) <= r2 - dy * dy) s++;
            inset = r - s;
        }
        for (int xx = inset; xx < w - inset; xx++) {
            if (yy == 0 || yy == h - 1 || xx == inset || xx == w - 1 - inset)
                fb_px(x + xx, y + yy, edge);
            else
                dash_blend_px(x + xx, y + yy, tint, a);
        }
    }
}

static void draw_ui(void)
{
    static int lcd_on = 0;
    int fd = open("/dev/fb0", O_RDWR);
    if (fd < 0) return;
    if (g_stby_state == 2) {
        if (!g_screen_off) {
            g_screen_off = 1;
            fb_black_all(fd);
            int cur = bl_get();
            if (cur > 0) g_bl_saved = cur;
            /* owner 占用时 sair 独占 bl_power，stub 不写 brightness，
             * 也不置 g_bl_off（避免 owner 释放后误恢复覆盖 sair 的亮度） */
            if (!owner_is_active()) {
                bl_set(0);
                g_bl_off = 1;
            }
            lcd_on = 0;
            LOG_I("screen off (bl saved=%d owner=%d)", g_bl_saved, owner_is_active());
        }
        close(fd);
        return;
    }
    if (g_screen_off) {
        int owner = owner_is_active();
        if (owner) {
            /* owner 占用（会话中/已 bl_power 断电/MCP 主动息屏）期间 sair 独占
             * bl_power，stub 不写 brightness。但必须保留 g_screen_off/g_bl_off
             * 标志，等 owner 释放后恢复：否则 owner 释放时 g_bl_off 已被清零，
             * 恢复条件 g_bl_off && !owner 永远不成立，brightness 永久停在 0
             * → 黑屏（2026-12-21 19:46 实测：待机熄屏后语音唤醒，会话结束黑屏）。 */
            /* 不清除标志、不写 brightness，等 owner 释放后的下一帧恢复 */
        } else {
            g_screen_off = 0;
            if (g_bl_off) {
                /* 仅当确实是 stub 自己熄的屏且 sair 已释放，才恢复亮度 */
                bl_set(g_bl_saved > 0 ? g_bl_saved : 200);
                g_bl_off = 0;
            }
            LOG_I("screen wake (owner=0, saved=%d)", g_bl_saved);
        }
    }
    if (!lcd_on) {
        ioctl(fd, FB_LCD_ENABLE_IOCTL, 0);
        lcd_on = 1;
    }
    /* fb0 双缓冲：virtual_size=480x1600，整幅映射两页，避免只映射一页 */
    void *m = mmap(NULL, FB_BYTES * 2, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
    if (m == MAP_FAILED) { close(fd); return; }

    /* 读当前显示页，画到不可见的另一页，画完整体 pan 切换，避免边画边扫出造成撕裂/闪烁 */
    unsigned int vi[40];
    memset(vi, 0, sizeof(vi));
    int cur_page = 0;
    if (ioctl(fd, FB_GET_VSCREENINFO_IOCTL, vi) == 0 && vi[5] >= (unsigned int)FB_PHYS_H)
        cur_page = 1;
    int next_page = 1 - cur_page;
    g_fb = (uint16_t *)((char *)m + next_page * FB_BYTES);

    /* 先清字幕脏标记，再检查主题：覆盖层期间也按时间自动切换，且不吞掉主题触发的重绘标记 */
    pthread_mutex_lock(&g_sub_lock);
    g_sub_dirty = 0;
    pthread_mutex_unlock(&g_sub_lock);
    theme_reload_if_changed();

    /* 覆盖层：识字页 / 查词结果卡 / 设置中心 / WiFi 子页
     * T5.26: 统一走 present_osd，保证音量 OSD 在覆盖层之上可见 */
    if (g_lit_active) {
        gb_ensure(16);
        lit_card_draw();
        goto present_osd;
    }
    if (g_word_active) {
        gb_ensure(16);
        word_card_draw();
        goto present_osd;
    }
    if (g_time_edit_active) {
        gb_ensure(16);
        time_page_draw();
        goto present_osd;
    }
    if (g_about_active) {
        gb_ensure(16);
        about_page_draw();
        goto present_osd;
    }
    if (g_settings_active) {
        gb_ensure(16);
        settings_draw();
        goto present_osd;
    }
    if (g_wifi_overlay_active) {
        gb_ensure(16);
        wifi_dlg_draw();
        goto present_osd;
    }
    uint64_t fx_now = mono_ms();
    if (g_poweroff_at_ms || (g_shutdown_until_ms && fx_now < g_shutdown_until_ms)) {
        fx_draw_overlay(1);
        goto present_osd;
    }
    if (g_boot_until_ms && fx_now < g_boot_until_ms) {
        fx_draw_overlay(0);
        goto present_osd;
    }
    if (g_charge_until_ms && fx_now < g_charge_until_ms) {
        fx_draw_charge_overlay();
        goto present_osd;
    }

#if DASH_SHOW_SUBTITLE
    char sub_lines[SUB_HIST][SUBTITLE_MAX + 1];
    int sub_n;
#endif
    pthread_mutex_lock(&g_sub_lock);
#if DASH_SHOW_SUBTITLE
    memcpy(sub_lines, g_sub_lines, sizeof(sub_lines));
    sub_n = g_sub_n;
#endif
    pthread_mutex_unlock(&g_sub_lock);

    const char *saver_path = NULL;
    if (g_stby_state == 1 && g_saver_count > 0) {
        snprintf(g_saver_path, sizeof(g_saver_path), "%s/%s", SAVER_DIR, g_saver_names[g_saver_idx]);
        saver_path = g_saver_path;
    }
    bg_reload_if_changed(saver_path);
    if (g_stby_state == 1) {
        draw_saver();
        goto present;
    }
    gb_ensure(16); /* 主字库固定 16px，供 18/20px UI 文字使用；字幕另有 24px 独立字库 */
    subf_ensure();
    bg_render();

    time_t now = time(NULL);
    struct tm tmv;
    localtime_r(&now, &tmv);
    char line[128];
    /* ---- B 方案卡片式 dashboard：bg.bmp 提供圆角插画卡片，此处只叠加文字/胶囊/入口 ---- */
    uint16_t txt = 0xFFFF;
    const uint16_t pill_bg = 0xF7FF, pill_ink = 0x1227;

    snprintf(line, sizeof(line), "%02d:%02d", tmv.tm_hour, tmv.tm_min);
    dash_clock_draw(104, 52, line);

    static const char *wk[7] = {"星期日", "星期一", "星期二", "星期三", "星期四", "星期五", "星期六"};
    char date[48];
    snprintf(date, sizeof(date), "%02d月%02d日  %s", tmv.tm_mon + 1, tmv.tm_mday, wk[tmv.tm_wday & 7]);
    dash_text(104, 128, date, txt, 1);

    char wifi[32], bat[24], vlab[16], st[36];
    status_wifi(wifi, sizeof(wifi));
    status_battery(bat, sizeof(bat));
    status_volume(vlab, sizeof(vlab));
    status_sair(st, sizeof(st));
    struct cd_item spring, school;
    countdown_compute(&tmv, &spring, &school);
    char cap[4][64];
    const char *wlabel = wifi + 5; /* 去 "WIFI:" */
    snprintf(cap[0], sizeof(cap[0]), "%s", wlabel[0] ? wlabel : "未连接");
    int chg_now = battery_charge_state();
    if (chg_now == 1)
        snprintf(cap[1], sizeof(cap[1]), "充电中 %d%%", battery_pct() < 0 ? 0 : battery_pct());
    else if (chg_now == 2)
        snprintf(cap[1], sizeof(cap[1]), "已充满 %d%%", battery_pct() < 0 ? 100 : battery_pct());
    else
        snprintf(cap[1], sizeof(cap[1]), "电量%s", bat + 4);
    snprintf(cap[2], sizeof(cap[2]), "%s%s", spring.label, spring.value);
    snprintf(cap[3], sizeof(cap[3]), "%s%s", school.label, school.value);
    /* T5.30: 2x2 状态胶囊网格，WiFi/电池图标与文案同胶囊并按实时值绘制，
     * 四枚胶囊共享左边界 x=104 与文字起点 x+34，避开右侧小熊插画 */
    const int row_y[2] = { 166, 202 };
    const int icon_kind[4] = { 1, 2, 0, 0 };
    for (int r = 0; r < 2; r++) {
        int x = 104;
        for (int c = 0; c < 2; c++) {
            int k = r * 2 + c;
            int w = dash_status_pill(x, row_y[r], icon_kind[k], cap[k], pill_bg, pill_ink);
            if (x + w > 470) break;
            x += w + 8;
        }
    }

    /* T5.31: 卡片化应用入口（识字 + 查单词），与状态胶囊同材质、整卡可点，对齐左栏网格并避开小熊插画 */
    {
        const int CY = 258, CW = 140, CH = 128;
        const int cx[2] = { 104, 254 };
        const uint8_t *icon_light[2] = { g_dash_icon_lit, g_dash_icon_word };
        const uint8_t *icon_dark[2]  = { g_dash_icon_lit_dark, g_dash_icon_word_dark };
        const char *lab[2] = { "识字", "查单词" };
        const char *meta[2] = { "303字 笔顺", "美音/英音" };
        for (int k = 0; k < 2; k++) {
            int x = cx[k], pressed = btn_pressed(x, CY, CW, CH);
            uint16_t tint = (g_ui_theme == 2)
                ? (pressed ? 0x1D55 : 0x0841)
                : (pressed ? 0xCF5E : 0xF7FF);
            uint16_t edge = pressed ? 0xFFFF : (g_ui_theme == 2 ? 0x5AEB : 0xFFFF);
            uint16_t ink = (g_ui_theme == 2) ? 0xFFFF : 0x1227;
            uint16_t mcol = (g_ui_theme == 2) ? 0xBDF7 : 0x4A69;
            dash_card_panel(x, CY, CW, CH, 16, tint, g_ui_theme == 2 ? 125 : 175, edge);
            const uint8_t *ic = (g_ui_theme == 2) ? icon_dark[k] : icon_light[k];
            dash_blit_rgba(ic, DASH_ICON_SZ, DASH_ICON_SZ,
                           x + (CW - DASH_ICON_SZ) / 2, CY + 8);
            dash_text_center(x + CW / 2, CY + 84, lab[k], ink, 0);
            dash_tiny_center(x + CW / 2, CY + 108, meta[k], mcol);
        }
        g_dash_lit_x0 = cx[0];      g_dash_lit_y0 = CY;
        g_dash_lit_x1 = cx[0] + CW; g_dash_lit_y1 = CY + CH;
        g_dash_word_x0 = cx[1];      g_dash_word_y0 = CY;
        g_dash_word_x1 = cx[1] + CW; g_dash_word_y1 = CY + CH;
    }

#if DASH_SHOW_SUBTITLE
    /* 字幕区：卡片下方黑底 y=424..470 居中圆角胶囊；固定 24px 避免旧 theme.txt sub=42 溢出 */
    if (sub_n > 0) {
        int px = 24;
        int s_ascii = (px + 3) / 7;
        if (s_ascii < 1) s_ascii = 1;
        int lh = sub_line_h(px);
        int top = 424 + (46 - lh) / 2, bottom = 470;
        int max_lines = (bottom - top) / lh;
        if (max_lines < 1) max_lines = 1;
        zone_apply(Z_SUB);
        uint16_t c = zone_color(Z_SUB);
        fb_round_rect(140, 424, 520, 46, 16, 0x3CBB);
        fb_round_rect(142, 426, 516, 42, 14, 0x1148);
        int total = 0;
        for (int i = 0; i < sub_n; i++)
            total += sub_flow_ex(160, top, UI_W - 320, bottom, lh, c, px, s_ascii, sub_lines[i], 0, 1 << 30, 1);
        int skip = total > max_lines ? total - max_lines : 0;
        int base = 0;
        for (int i = 0; i < sub_n; i++)
            base += sub_flow_ex(160, top, UI_W - 320, bottom, lh, c, px, s_ascii, sub_lines[i], base, skip, 1);
    }
#endif /* DASH_SHOW_SUBTITLE */

    /* T5.60/T5.61 电源提示条：应用卡片与字幕区之间，不遮挡字幕与卡片 */
    if (g_timed_deadline > 0) {
        long left = g_timed_deadline - (long)time(NULL);
        if (left > 0 && left <= 30) {
            char tip[48];
            snprintf(tip, sizeof(tip), "即将关机 %02ld:%02ld", left / 60, left % 60);
            fb_round_rect(104, 392, 290, 26, 12, 0xE2C7);
            dash_tiny_center(104 + 145, 397, tip, 0xFFFF);
        }
    } else if (g_low_bat_warn) {
        fb_round_rect(104, 392, 290, 26, 12, 0xE2C7);
        dash_tiny_center(104 + 145, 397, "电量低，请及时充电", 0xFFFF);
    }

present_osd:
    /* T5.32: 语音唤醒动画（全页叠加，零新增资源，状态结束 2s 渐隐） */
    wake_hud_draw();
    /* 音量 OSD（物理音量键/面板/语音调音量后显示约 2 秒） */
    vol_osd_draw();

present:
    munmap(m, FB_BYTES * 2);
    g_fb = NULL;
    ioctl(fd, FB_GET_VSCREENINFO_IOCTL, vi);
    vi[4] = 0; /* xoffset */
    vi[5] = next_page * FB_PHYS_H; /* 切到刚画好的页 */
    int pr = ioctl(fd, FB_PAN_DISPLAY_IOCTL, vi);
    if (pr < 0 && !g_pan_warned) {
        g_pan_warned = 1;
        LOG_E("FBIOPAN_DISPLAY failed errno=%d", errno);
    }
    ioctl(fd, FB_REFRESH_IOCTL, 0);
    close(fd);
}

/* sair 状态回到 IDLE 后执行挂起的清屏(回到等待提示) */
static void sub_clear_tick(void)
{
    int due = 0;
    if (!g_sair_idle) return;
    pthread_mutex_lock(&g_sub_lock);
    if (g_sub_clear_pending) {
        g_sub_clear_pending = 0;
        g_sub_n = 0;
        g_sub_lines[0][0] = 0;
        g_sub[0] = 0;
        g_sub_dirty = 1;
        due = 1;
    }
    pthread_mutex_unlock(&g_sub_lock);
    if (due) LOG_I("subtitle cleared (state idle)");
}

static void *ui_thread(void *arg)
{
    (void)arg;
    time_t last_sec = 0;
    int ticks = 0;
    time_t last_act = 0;
    char prev_state[36] = "";
    char prev_sub[SUBTITLE_MAX + 1] = "";
    while (g_run) {
        if ((ticks++ % 25) == 0) {
            bg_mkdir_if_card(); saver_rescan(); stub_log_level_reload();
            launcher_cmd_poll(); /* T5.52: 仅写 cmd.json 即可热更，与 sair 对齐 */
        }
        standby_reload_if_changed();
        /* 记录硬件熄屏态（含 bl_power/bl_onoff 链），点亮后靠 2s 记忆窗口补判 */
        screen_off_tick();
        if ((ticks % 5) == 0) owner_poll();   /* ~1s 轮询 sair 背光归属 */
        health_tick();
        sub_clear_tick();
        int vchg = vol_osd_poll();
        key_activity_poll();              /* T5.6: HOME 键等活动信号 */
        top_touch_poll();                 /* 熄屏顶部触摸区：点亮 + 唤醒助手 + HOME 长按 */
        wifi_entry_tick();                /* HOME 长按 0.5s → 设置中心 */
        fx_event_poll();                  /* T5.8: 唤醒/关机音效事件 + WiFi 弹窗触发 */
        /* T5.34: RTC 未对时时每分钟重试网络对时，联网即自动恢复日期时间 */
        if ((ticks % 1800) == 0 && !g_time_sync_busy &&
            time(NULL) < (time_t)TIME_UNSET_EPOCH &&
            mono_ms() - g_time_sync_done_ms > 60000) {
            LOG_W("rtc still unset, retry time sync");
            time_sync_start_ex(0);
        }
        power_key_poll();                 /* T5.8: 物理电源键长按触发关机音效/动画 */
        power_guard_tick(ticks);          /* T5.60: 低电两级保护（预警 + 危急关机） */
        int vol_evt = g_vol_evt; /* 仅新音量事件算操作，OSD 到期不算 */
        g_vol_evt = 0;
        int key_evt = g_key_evt; /* T5.6: 仅新按键活动算操作 */
        g_key_evt = 0;
        uint64_t fx_now = mono_ms();
        int hud_redraw = hud_tick(fx_now); /* T5.7: 声波相位/状态收尾 */
        int need = vchg || hud_redraw;   /* 音量 OSD 或声波动画需重绘 */
        if (g_boot_until_ms && key_evt) {
            g_boot_until_ms = 0;
            sound_fx_stop();
            need = 1;
            LOG_I("boot fx skipped by touch");
        }
        if (g_boot_until_ms && fx_now >= g_boot_until_ms) {
            g_boot_until_ms = 0;
            need = 1;
            LOG_I("boot fx end");
        }
        if (g_poweroff_at_ms && fx_now >= g_poweroff_at_ms) {
            shutdown_execute_poweroff();
            need = 1;
        }
        if (g_shutdown_until_ms && fx_now >= g_shutdown_until_ms) {
            g_shutdown_until_ms = 0;
            need = 1;
            LOG_I("shutdown fx end");
        }
        time_t now = time(NULL);
        if (!last_act) last_act = now;
        /* 原生设置弹窗期间视为活动：setting.so 的触摸/输入 stub 感知不到，
         * 否则 60s 后 stub 会自作主张熄屏把弹窗盖掉 */
        int charge_active = 0;
        int charge_need = charge_state_poll(key_evt, ticks, &charge_active);
        if (charge_need) need = 1;
        int active = vol_evt || key_evt || g_native_dialog_active || charge_active;
        /* T5.26: 音量键只算活动（防熄屏），不当关闭手势，否则 WiFi 页按音量键直接退出 */
        wifi_dlg_tick(key_evt);
        word_card_tick();           /* T5.12 查词卡：无自动超时，仅笔顺/状态维护 */
        lit_card_tick();            /* T5.5 识字页笔顺动画（无自动超时） */
        /* 识字/查词页：短按 HOME 直接返回 dashboard（去掉 X 按钮，与 HOME 不重叠） */
        if (key_evt && (g_lit_active || g_word_active)) {
            if (g_lit_active) lit_close("home");
            if (g_word_active) word_card_close("home");
        }
        settings_tick(key_evt); /* 设置中心音量回读与短按 HOME 返回（无自动超时） */
        if ((ticks % 5) == 0) {
            char curst[36];
            status_sair(curst, sizeof(curst));
            snprintf(g_hud_state, sizeof(g_hud_state), "%s", curst);
            g_sair_idle = (strcmp(curst, "STATE:IDLE") == 0 || strcmp(curst, "STATE:-") == 0);
            if (strcmp(curst, prev_state) != 0) {
                snprintf(prev_state, sizeof(prev_state), "%s", curst);
                active = 1;
            }
            /* 非空闲状态视为正在交互，不进入待机 */
            if (!g_sair_idle) active = 1;
            char cs[SUBTITLE_MAX + 1];
            int sub_pending;
            pthread_mutex_lock(&g_sub_lock);
            memcpy(cs, g_sub, sizeof(cs));
            pthread_mutex_unlock(&g_sub_lock);
            sub_pending = (g_sub_clear_pending != 0);
            if (strcmp(cs, prev_sub) != 0) {
                memcpy(prev_sub, cs, sizeof(cs));
                active = 1;
            }
            if (cs[0] || sub_pending) active = 1; /* 有字幕显示中不进入待机 */
        }
        /* sair 占用屏幕时（会话中 / 已 bl_power 断电 / MCP 主动息屏）：
         *  1) 视为活动，重置待机计时，不进入待机；
         *  2) 若 stub 已在待机态，退出到亮屏态（但 bl_off=1 时 draw_ui 不得写 brightness）；
         *  3) 绝不在这段时间用 stub 的 brightness 覆盖 sair 的背光管理。 */
        int owner = owner_is_active();
        if (owner) active = 1;
        if (active) {
            last_act = now;
            if (g_stby_state != 0) {
                g_stby_state = 0;
                need = 1;
                LOG_I("standby wake (activity%s)", owner ? "/owner" : "");
            }
        }
        /* owner 占用期间强制不进入待机（即使 idle 超时） */
        if (g_stby_mode == 0 || owner) {
            if (g_stby_state != 0 && owner) { g_stby_state = 0; need = 1; }
        } else {
            int idle = (int)(now - last_act);
            if (g_stby_state == 0) {
                if (idle >= g_stby_min * 60) {
                    g_stby_state = (g_stby_mode == 3) ? 2 : 1;
                    if (g_stby_state == 1) { saver_rescan(); g_saver_idx = saver_start_idx(); g_saver_last = now; }
                    LOG_I("standby enter state=%d idle=%d", g_stby_state, idle);
                    need = 1;
                }
            } else if (g_stby_state == 1) {
                if (g_stby_mode == 3) { g_stby_state = 2; need = 1; }
                else if (g_stby_mode == 2 && idle >= (g_stby_min + g_soff_min) * 60) {
                    g_stby_state = 2;
                    LOG_I("standby screen off idle=%d", idle);
                    need = 1;
                }
            } else if (g_stby_state == 2 && g_stby_mode == 1) {
                g_stby_state = 1; /* 模式改回仅屏保时从熄屏恢复屏保 */
                saver_rescan();
                g_saver_idx = saver_start_idx();
                g_saver_last = now;
                need = 1;
            }
        }
        /* 屏保照片轮播：每 saver_sec 秒切下一张 */
        if (g_stby_state == 1 && g_saver_count > 0 && now - g_saver_last >= g_saver_sec) {
            g_saver_last = now;
            g_saver_idx = saver_next_idx(g_saver_idx);
            LOG_I("saver next idx=%d/%d order=%s", g_saver_idx, g_saver_count, g_saver_rand ? "rand" : "seq");
            need = 1;
        }
        /* T5.27: 空 saver 目录时休眠界面环境动效（~450ms 一帧，仅亮屏待机态重绘） */
        if (g_stby_state == 1 && g_saver_count == 0 && (ticks % 15) == 0) need = 1;
        int tapped = g_tap_dirty;
        if (now != last_sec || g_sub_dirty || g_tap_dirty || need || g_lit_dirty) {
            uint64_t t_draw = mono_ms();
            last_sec = now;
            g_lit_dirty = 0;
            g_tap_dirty = 0;
            draw_ui(); /* 弹窗期间 draw_ui 内部走 wifi_dlg_draw 分支 */
            if (tapped) LOG_I("tap redraw ms=%u", (unsigned)(mono_ms() - t_draw));
        }
        usleep(30000); /* T5.20: 33Hz 轮询，触摸响应 ≤33ms；笔顺动画 220ms/笔约 7 帧 */
    }
    return NULL;
}

int main(int argc, char **argv)
{
    const char *name = getenv("STUB_NAME");
    if (!name || !name[0]) name = "launcher";
    stub_log_level_reload();

    /* 热更新启动识别：xwebd 在执行 execv 前写入目标 PID（与 sair 的 app_running_list 判定等价） */
    int hot_update = 0;
    {
        char mark[32] = {0};
        int mfd = open("/var/upgrade/.launcher_hot_update", O_RDONLY);
        if (mfd >= 0) {
            ssize_t n = read(mfd, mark, sizeof(mark) - 1);
            close(mfd);
            if (n > 0) mark[n] = '\0';
            char expected[32];
            snprintf(expected, sizeof(expected), "%d", (int)getpid());
            hot_update = (strncmp(mark, expected, sizeof(expected) - 1) == 0);
            unlink("/var/upgrade/.launcher_hot_update");
        }
    }
    /* 版本标记 + 状态文件（对齐 sair 的 .xiaozhi_version / sair_status.json） */
    launcher_version_init(hot_update);
    /* T5.34: 内核 RTC 存北京时间，TZ=UTC0 避免 libc 再做 +8h 偏移（与 zhiban-ui 一致） */
    setenv("TZ", "UTC0", 1);
    tzset();
    srand((unsigned)time(NULL) ^ ((unsigned)getpid() << 8));
    LOG_I("boot pid=%d ver=%s hot=%d argc=%d name=%s argv0=%s",
          (int)getpid(), LAUNCHER_VERSION, hot_update, argc, name, argc > 0 ? argv[0] : "(null)");
    mkdir("/dev/mqueue", 0755);
    mount("none", "/dev/mqueue", "mqueue", 0, NULL);

    signal(SIGTERM, on_term);
    signal(SIGINT, on_term);
    signal(SIGHUP, SIG_IGN);
    signal(SIGPIPE, SIG_IGN);
    stub_install_sigusr1(); /* applib_init 前先装，applib_init 后会再装一次并链式保留其 timer 处理器 */

    /* T5.35: /mnt/udisk 由原厂 manager 异步挂载，启动早期可能尚未就绪；
     * 最多等 3s 让资源目录可见，避免在旧副本清理后误判资源缺失。 */
    for (int i = 0; i < 15; i++) {
        if (access(RES_ROOT "/background/bg.bmp", R_OK) == 0 &&
            access(RES_ROOT "/data/glyphs.bin", R_OK) == 0) break;
        usleep(200000);
    }
    bg_mkdir_if_card();
    logs_migrate_once();
    if (bl_get() == 0) bl_set(200); /* 上次熄屏未恢复时兜底点亮 */
    gb_ensure(16);
    subf_ensure();
    aa_ensure_all(); /* T5.55: 预热两档 GBFA 抗锯齿字库 mmap */
    g_sub[0] = 0;
    /* T5.20: 预热识字资产 mmap，消除首次点击识字图标时的加载等待 */
    lit_load();
    lit_stroke_load();
    lit_audio_load();
    vol_osd_poll();
    g_boot_until_ms = mono_ms() + FX_BOOT_MS; /* T5.8: 首帧即展示开机动画 */
    draw_ui();
    LOG_I("ui drawn");

    pthread_t th;
    pthread_attr_t attr;
    pthread_attr_init(&attr);
    pthread_attr_setstacksize(&attr, 64 * 1024);
    int tr = pthread_create(&th, &attr, ui_thread, NULL);
    pthread_attr_destroy(&attr);
    LOG_I("ui thread create=%d", tr);
    /* T5.34: 拆机/断电后 RTC 复位（时间回到 2018），联网开机 6s 后自动对时并写回 RTC */
    if (time(NULL) < (time_t)TIME_UNSET_EPOCH) {
        LOG_W("rtc looks unset, auto time sync in 6s");
        time_sync_start_ex(6);
    }

    int ur = applib_unregister_app(name);
    LOG_I("pre applib_unregister_app(%s)=%d errno=%d", name, ur, errno);
    int reg = applib_register_app(name);
    LOG_I("pre applib_register_app(%s)=%d errno=%d", name, reg, errno);

    int ret = applib_init(argc, argv);
    LOG_I("applib_init(argc=%d argv0=%s)=%d errno=%d", argc, argc > 0 ? argv[0] : "(null)", ret, errno);
    stub_install_sigusr1(); /* applib_init 可能覆盖 SIGUSR1，重注册并链式调用旧处理器 */
    if (!ret) {
        LOG_E("applib_init failed, stay alive without applib");
        while (g_run) {
            if (g_hot_update_pending) { g_hot_update_pending = 0; do_launcher_hot_update(); }
            sleep(1);
        }
        return 0;
    }
    fx_boot_start(); /* T5.8: 开机问候语音（applib 就绪后起播） */

    unsigned char buf[2048];
    while (g_run) {
        if (g_hot_update_pending) {
            g_hot_update_pending = 0;
            do_launcher_hot_update();
        }
        int n = get_msg(buf);
        if (n > 0) {
            /* get_msg 返回 1=收到消息（非长度），buf 有效载荷 1032 字节 */
            handle_msg(buf, MSG_SIZE - 0x48);
            dispatch_msg(buf);
        } else {
            usleep(100000);
        }
    }

    if (g_bl_off) { /* 异常退出兜底：恢复背光 */
        bl_set(g_bl_saved > 0 ? g_bl_saved : 200);
        g_bl_off = 0;
    }
    applib_unregister_app(name);
    applib_quit();
    LOG_I("exit clean");
    return 0;
}
