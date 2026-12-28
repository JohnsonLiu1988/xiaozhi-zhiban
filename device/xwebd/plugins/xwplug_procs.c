/**
 * @file xwplug_procs.c
 * @brief 进程与资源只读诊断插件（《09 方案》B2，T5.56 全量 /proc 诊断）
 *
 * 端点(经 /api/plugin/procs/<sub> 或旧路径改写访问):
 *   GET  /list                      -> 全量 /proc 进程表 + 资源摘要(JSON)
 *   POST /control                   -> 403 只读拒绝(保留端点以明确告知旧客户端)
 *
 * 设计原则: 排障视图只观察、不干预；服务开关/部署/插件重启走各自专用入口。
 * 全量扫描 /proc(不按白名单过滤), 关键进程附带 category/desc 便于高亮。
 * 进程字段: name/pid/ppid/state/cpu/rss/threads/fd/etime_s/cmdline/key/running。
 * 资源摘要: MemFree/SUnreclaim/TCP slab/CLOSE_WAIT/总fd/load1/uptime/进程数/僵尸数。
 */

#include "xwplug_common.h"
#include <dirent.h>
#include <sys/stat.h>
#include <fcntl.h>

#define PROC_MAX  160
#define CMD_MAX   64

typedef struct {
    const char *name;
    const char *desc;
    const char *category;
} process_info_t;

/* 关键进程标注表(仅用于高亮/说明, 不再用于过滤) */
static const process_info_t k_known[] = {
    {"launcher",         "UI启动器，管理屏幕界面和音量条",      "核心"},
    {"sair_main",        "语音助手(自定义版)",                   "核心"},
    {"sair",             "语音助手(原生版)",                     "核心"},
    {"audio_service",    "音频服务，提供录音和播放接口",         "核心"},
    {"msg_server",       "消息总线，进程间通信",                 "核心"},
    {"wifiNetd",         "WiFi网络守护进程",                     "核心"},
    {"xwebd",            "面板内核HTTP服务",                     "核心"},
    {"manager",          "进程管理器，启动和管理系统服务",       "核心"},
    {"music_player",     "本地音乐播放器(原版sair依赖)",         "可选"},
    {"smart_player",     "智能播放器，整合sair/mqtt/在线音乐",   "可选"},
    {"olmedia_service",  "在线媒体服务(原版sair依赖)",           "可选"},
    {"mqtt_handle",      "MQTT消息处理(原版sair依赖)",           "可选"},
    {"mqtt_custom_server","MQTT自定义服务(原版sair依赖)",        "可选"},
    {"xwplug-battery",   "电池守护插件",                         "插件"},
    {"xwplug-bat-c",     "电池采样子进程",                       "插件"},
    {"xwplug-files",     "文件管理插件",                         "插件"},
    {"xwplug-procs",     "进程管理插件(自身)",                   "插件"},
    {"xwplug-usb",       "USB模式插件",                          "插件"},
    {"xwplug-demo",      "演示插件",                             "插件"},
    {"xwplug-lights",    "灯控插件(背光/呼吸灯/按键背光)",       "插件"},
    {"xwplug-lights-r",  "灯控插件呼吸灯恢复子进程",             "插件"},
    {"telnetd",          "Telnet终端服务",                       "插件"},
    {"boot_watchdog.sh", "开机看门狗",                           "排障"},
    {"reboot_reason.sh", "重启原因落盘",                         "排障"},
    {"slab_watch.sh",    "SUnreclaim/TCP slab 采样",            "排障"},
    {"power_policy.sh",  "电源策略",                             "排障"},
    {"wpa_supplicant",   "WiFi 认证守护",                        "系统"},
    {"udhcpc",           "DHCP 客户端",                          "系统"},
    {"adbd",             "ADB 守护",                             "系统"},
    {NULL, NULL, NULL}
};

typedef struct {
    int pid, ppid, rss, threads, fd, etime_s, key;
    char state;
    double cpu;
    unsigned long long t0;
    char name[32];
    char cmd[CMD_MAX];
    char category[16];
    char desc[96];
} proc_entry_t;

static proc_entry_t g_procs[PROC_MAX];

static const process_info_t *find_info(const char *name, const char *cmd)
{
    for (int i = 0; k_known[i].name; i++) {
        if (strcmp(name, k_known[i].name) == 0) return &k_known[i];
        /* /proc/status 的 Name 被内核截断为 15 字符: 用前缀+cmdline 佐证 */
        if (strlen(k_known[i].name) >= 15 && strncmp(name, k_known[i].name, 15) == 0) {
            if (!cmd[0] || strstr(cmd, k_known[i].name)) return &k_known[i];
        }
    }
    return NULL;
}

static int cmp_pid(const void *a, const void *b)
{
    return ((const proc_entry_t *)a)->pid - ((const proc_entry_t *)b)->pid;
}

static void dbg_mark(const char *s)
{
    FILE *f = fopen("/tmp/procs_dbg.log", "a");
    if (f) { fputs(s, f); fputc('\n', f); fclose(f); }
}

static void json_escape(const char *src, char *dst, int dst_size)
{
    int j = 0;
    for (int i = 0; src[i] && j < dst_size - 6; i++) {
        unsigned char c = (unsigned char)src[i];
        if (c == '"' || c == '\\') { dst[j++] = '\\'; dst[j++] = c; }
        else if (c == '\n' || c == '\r' || c == '\t') { dst[j++] = ' '; }
        else if (c < 0x20) { j += snprintf(dst + j, dst_size - j, "\\u%04x", c); }
        else dst[j++] = c;
    }
    dst[j] = '\0';
}

/* 轻量整数扫描: 跳过前导空白/负号, 只处理数字; uClibc 下避免 strtoull 边界问题 */
static unsigned long long parse_u64(const char **pp)
{
    const char *p = *pp;
    while (*p == ' ' || *p == '\t') p++;
    if (*p == '-' || *p == '+') p++; /* /proc/<pid>/stat 的 tpgid 可能为 -1 */
    unsigned long long v = 0;
    int any = 0;
    while (*p >= '0' && *p <= '9') {
        v = v * 10ULL + (unsigned)(*p - '0');
        p++;
        any = 1;
    }
    *pp = p;
    return any ? v : 0;
}

/* 读取 /proc/stat 第一行 cpu 总 jiffies */
static unsigned long long read_cpu_total(void)
{
    FILE *f = fopen("/proc/stat", "r");
    if (!f) return 0;
    char line[512];
    if (!fgets(line, sizeof(line), f)) { fclose(f); return 0; }
    fclose(f);
    const char *p = line;
    while (*p && *p != ' ' && *p != '\t') p++;
    unsigned long long sum = 0;
    while (*p) {
        const char *before = p;
        unsigned long long v = parse_u64(&p);
        if (p == before) break;
        sum += v;
    }
    return sum;
}

/* 从 /proc/<pid>/stat 解析 utime/stime/starttime; comm 可能含空格/括号 */
static int read_stat_ticks(int pid, unsigned long long *ticks, unsigned long long *starttime)
{
    char path[64], buf[1024];
    snprintf(path, sizeof(path), "/proc/%d/stat", pid);
    FILE *f = fopen(path, "r");
    if (!f) return -1;
    if (!fgets(buf, sizeof(buf), f)) { fclose(f); return -1; }
    fclose(f);
    const char *p = strrchr(buf, ')');
    if (!p) return -1;
    p++;
    while (*p == ' ' || *p == '\t') p++;
    if (!*p) return -1;
    p++; /* field3: state 单字符 */
    /* 从 field4(ppid) 起: 11=utime, 12=stime, 19=starttime */
    unsigned long long vals[20] = {0};
    for (int i = 1; i < 20; i++) {
        const char *before = p;
        vals[i] = parse_u64(&p);
        if (p == before) return -1;
    }
    *ticks = vals[11] + vals[12];
    *starttime = vals[19];
    return 0;
}

static int count_fd(int pid)
{
    char path[64];
    snprintf(path, sizeof(path), "/proc/%d/fd", pid);
    DIR *d = opendir(path);
    if (!d) return 0;
    int n = 0;
    struct dirent *e;
    while ((e = readdir(d)) != NULL) {
        if (e->d_name[0] == '.') continue;
        n++;
    }
    closedir(d);
    return n;
}

static void read_cmdline(int pid, char *out, int out_size)
{
    char path[64], buf[512];
    snprintf(path, sizeof(path), "/proc/%d/cmdline", pid);
    int fd = open(path, O_RDONLY);
    if (fd < 0) { out[0] = '\0'; return; }
    int n = read(fd, buf, sizeof(buf) - 1);
    close(fd);
    if (n <= 0) { out[0] = '\0'; return; }
    buf[n] = '\0';
    int j = 0, last_space = 1;
    for (int i = 0; i < n && j < out_size - 1; i++) {
        char c = buf[i] ? buf[i] : ' ';
        if (c == ' ' || c == '\t' || c == '\n') {
            if (!last_space) out[j++] = ' ';
            last_space = 1;
        } else {
            out[j++] = c;
            last_space = 0;
        }
    }
    while (j > 0 && out[j - 1] == ' ') j--;
    out[j] = '\0';
}

static int read_status(int pid, proc_entry_t *e)
{
    char path[64], line[256];
    snprintf(path, sizeof(path), "/proc/%d/status", pid);
    FILE *f = fopen(path, "r");
    if (!f) return -1;
    while (fgets(line, sizeof(line), f)) {
        if (strncmp(line, "Name:", 5) == 0) {
            char *p = line + 5;
            while (*p == ' ' || *p == '\t') p++;
            sscanf(p, "%31s", e->name);
        } else if (strncmp(line, "State:", 6) == 0) {
            char *p = line + 6;
            while (*p == ' ' || *p == '\t') p++;
            e->state = *p ? *p : '?';
        } else if (strncmp(line, "PPid:", 5) == 0) {
            e->ppid = atoi(line + 5);
        } else if (strncmp(line, "VmRSS:", 6) == 0) {
            e->rss = atoi(line + 6);
        } else if (strncmp(line, "Threads:", 8) == 0) {
            e->threads = atoi(line + 8);
        }
    }
    fclose(f);
    return e->name[0] ? 0 : -1;
}

static void parse_meminfo(long *total, long *free, long *avail, long *sunreclaim, long *slab)
{
    *total = *free = *avail = *sunreclaim = *slab = 0;
    FILE *f = fopen("/proc/meminfo", "r");
    if (!f) return;
    char line[256];
    while (fgets(line, sizeof(line), f)) {
        long v = 0;
        if (sscanf(line, "MemTotal: %ld", &v) == 1) *total = v;
        else if (sscanf(line, "MemFree: %ld", &v) == 1) *free = v;
        else if (sscanf(line, "MemAvailable: %ld", &v) == 1) *avail = v;
        else if (sscanf(line, "SUnreclaim: %ld", &v) == 1) *sunreclaim = v;
        else if (sscanf(line, "Slab: %ld", &v) == 1) *slab = v;
    }
    fclose(f);
}

static int read_tcp_slab_kb(void)
{
    FILE *f = fopen("/proc/slabinfo", "r");
    if (!f) return 0;
    char line[256];
    int kb = 0;
    while (fgets(line, sizeof(line), f)) {
        int active = 0, num = 0, objsize = 0;
        if (sscanf(line, "TCP %d %d %d", &active, &num, &objsize) == 3) {
            kb = (num * objsize) / 1024;
            break;
        }
    }
    fclose(f);
    return kb;
}

static int count_close_wait(void)
{
    int n = 0;
    const char *files[] = {"/proc/net/tcp", "/proc/net/tcp6", NULL};
    for (int i = 0; files[i]; i++) {
        FILE *f = fopen(files[i], "r");
        if (!f) continue;
        char line[512];
        int header = 1;
        while (fgets(line, sizeof(line), f)) {
            if (header) { header = 0; continue; }
            unsigned int st = 0;
            if (sscanf(line, "%*d %*s %*s %x", &st) == 1 && st == 0x0A) n++;
        }
        fclose(f);
    }
    return n;
}

/* 只解析非负小数的整数+小数部分, 避免 uClibc 浮点 fscanf/printf */
static double parse_double_prefix(const char *p)
{
    double v = 0;
    while (*p >= '0' && *p <= '9') { v = v * 10.0 + (double)(*p - '0'); p++; }
    if (*p == '.') {
        p++;
        double frac = 0.1;
        while (*p >= '0' && *p <= '9') { v += (double)(*p - '0') * frac; frac /= 10.0; p++; }
    }
    return v;
}

static double read_load1(void)
{
    FILE *f = fopen("/proc/loadavg", "r");
    if (!f) return 0;
    char line[128] = "";
    if (!fgets(line, sizeof(line), f)) { fclose(f); return 0; }
    fclose(f);
    return parse_double_prefix(line);
}

static double read_uptime(void)
{
    FILE *f = fopen("/proc/uptime", "r");
    if (!f) return 0;
    char line[128] = "";
    if (!fgets(line, sizeof(line), f)) { fclose(f); return 0; }
    fclose(f);
    return parse_double_prefix(line);
}

static int ep_list(const xwplug_req_t *req, char *resp, int resp_size)
{
    (void)req;
    dbg_mark("enter");
    memset(g_procs, 0, sizeof(g_procs));
    int count = 0;
    unsigned long long cpu0 = read_cpu_total();
    dbg_mark("cpu0");

    DIR *d = opendir("/proc");
    if (!d) { snprintf(resp, resp_size, "{\"error\":\"cannot open proc\"}"); return 500; }
    dbg_mark("opendir");
    struct dirent *e;
    while ((e = readdir(d)) != NULL && count < PROC_MAX) {
        char *end;
        long pid = strtol(e->d_name, &end, 10);
        if (*end != '\0' || pid <= 0) continue;
        proc_entry_t *p = &g_procs[count];
        p->pid = (int)pid;
        char mark[32];
        snprintf(mark, sizeof(mark), "p%d", p->pid);
        dbg_mark(mark);
        if (read_status(p->pid, p) != 0) continue;
        dbg_mark("status");
        read_cmdline(p->pid, p->cmd, sizeof(p->cmd));
        dbg_mark("cmd");
        if (read_stat_ticks(p->pid, &p->t0, NULL) != 0) p->t0 = 0;
        dbg_mark("stat");
        p->fd = count_fd(p->pid);
        dbg_mark("fd");
        const process_info_t *info = find_info(p->name, p->cmd);
        if (info) {
            p->key = 1;
            snprintf(p->category, sizeof(p->category), "%s", info->category);
            snprintf(p->desc, sizeof(p->desc), "%s", info->desc);
        }
        dbg_mark("info");
        count++;
    }
    closedir(d);
    dbg_mark("scan_done");

    /* 短间隔二次采样, 计算瞬时 CPU%(相对全机总 jiffies) 与运行时长 */
    usleep(120000);
    unsigned long long cpu1 = read_cpu_total();
    double uptime1 = read_uptime();
    unsigned long long cpu_delta = cpu1 > cpu0 ? (cpu1 - cpu0) : 1;
    for (int i = 0; i < count; i++) {
        unsigned long long t1 = 0, starttime = 0;
        if (read_stat_ticks(g_procs[i].pid, &t1, &starttime) == 0) {
            if (t1 >= g_procs[i].t0) {
                g_procs[i].cpu = (double)(t1 - g_procs[i].t0) * 100.0 / (double)cpu_delta;
                if (g_procs[i].cpu > 100.0) g_procs[i].cpu = 100.0;
            }
            double etime = uptime1 - (double)starttime / 100.0;
            g_procs[i].etime_s = etime > 0 ? (int)etime : 0;
        }
    }
    qsort(g_procs, count, sizeof(g_procs[0]), cmp_pid);
    dbg_mark("sampled");

    long mem_total = 0, mem_free = 0, mem_avail = 0, sunreclaim = 0, slab = 0;
    parse_meminfo(&mem_total, &mem_free, &mem_avail, &sunreclaim, &slab);
    int total_fd = 0, zombie = 0;
    for (int i = 0; i < count; i++) {
        total_fd += g_procs[i].fd;
        if (g_procs[i].state == 'Z') zombie++;
    }

    int pos = 0;
    int load1_100 = (int)(read_load1() * 100.0 + 0.5);
    if (load1_100 < 0) load1_100 = 0;
    APPEND_PRINTF(resp, pos, resp_size,
        "{\"summary\":{"
        "\"mem_total_kb\":%ld,\"mem_free_kb\":%ld,\"mem_avail_kb\":%ld,"
        "\"sunreclaim_kb\":%ld,\"slab_kb\":%ld,\"tcp_slab_kb\":%d,"
        "\"close_wait\":%d,\"total_fd\":%d,\"load1\":%d.%02d,\"uptime_s\":%d,"
        "\"process_count\":%d,\"zombie_count\":%d},"
        "\"processes\":[",
        mem_total, mem_free, mem_avail, sunreclaim, slab, read_tcp_slab_kb(),
        count_close_wait(), total_fd, load1_100 / 100, load1_100 % 100, (int)uptime1,
        count, zombie);
    dbg_mark("head_done");

    for (int i = 0; i < count; i++) {
        proc_entry_t *p = &g_procs[i];
        char ename[64], ecmd[CMD_MAX * 3], ecat[32], edesc[192];
        json_escape(p->name, ename, sizeof(ename));
        json_escape(p->cmd, ecmd, sizeof(ecmd));
        json_escape(p->category, ecat, sizeof(ecat));
        json_escape(p->desc, edesc, sizeof(edesc));
        int cpu10 = (int)(p->cpu * 10.0 + 0.5);
        if (cpu10 < 0) cpu10 = 0;
        if (cpu10 > 1000) cpu10 = 1000;
        APPEND_PRINTF(resp, pos, resp_size, "%s", i ? "," : "");
        APPEND_PRINTF(resp, pos, resp_size,
            "{\"name\":\"%s\",\"pid\":%d,\"ppid\":%d,\"state\":\"%c\","
            "\"cpu\":%d.%d,\"rss\":%d,\"threads\":%d,\"fd\":%d,\"etime_s\":%d,"
            "\"cmdline\":\"%s\",\"key\":%s,\"running\":true,"
            "\"category\":\"%s\",\"desc\":\"%s\"}",
            ename, p->pid, p->ppid, p->state, cpu10 / 10, cpu10 % 10,
            p->rss, p->threads, p->fd, p->etime_s, ecmd,
            p->key ? "true" : "false", ecat, edesc);
        if (pos >= resp_size - 512) break; /* 留出闭合括号空间, 防破坏 JSON */
    }
    APPEND_PRINTF(resp, pos, resp_size, "]}");
    dbg_mark("done");
    return 200;
}

int plug_handle(const xwplug_req_t *req, char *resp, int resp_size)
{
    if (strcmp(req->path, "/list") == 0 && strcmp(req->method, "GET") == 0)
        return ep_list(req, resp, resp_size);
    if (strcmp(req->path, "/control") == 0 && strcmp(req->method, "POST") == 0) {
        snprintf(resp, resp_size, "{\"error\":\"read-only: process control removed\"}");
        return 403;
    }
    snprintf(resp, resp_size, "{\"error\":\"not found\",\"path\":\"%s\"}", req->path);
    return 404;
}

/* 全量 /proc 响应可达 20KB+, 覆盖骨架默认缓冲但低于网关 32KB 读缓冲 */
#undef XWPLUG_RESP_MAX
#define XWPLUG_RESP_MAX 28672
XWPLUG_MAIN("procs")
