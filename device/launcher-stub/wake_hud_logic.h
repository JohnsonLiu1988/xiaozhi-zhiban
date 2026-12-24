/* 唤醒动画 HUD 纯逻辑层（固件与离线单测共用）
 *
 * 设计背景（T5.40）：
 * T5.38 将 sair 默认日志级别改为 ERROR 后，原先 PLOG_I("STATE", ...) 输出的状态行
 * 不再写入 xiaozhi.log，launcher_stub 仅从日志倒扫 [STATE] 导致唤醒动画消失。
 * 本文件把「状态来源解析」与「动画状态机」抽成不依赖 framebuffer/applib 的纯 C 逻辑：
 *   - 主状态源：/tmp/sair_status.json（sair 每次状态变化原子写，与日志级别完全解耦）
 *   - 回退状态源：xiaozhi.log 尾部倒扫 [STATE]（兼容旧版 sair）
 *   - 状态机：活跃态 160ms 相位推进，回到非活跃态后 2000ms 渐隐收尾
 *
 * 固件 launcher_stub.c 直接 include 本文件；scripts/test_wake_hud.py 用宿主 gcc
 * 编译同一份代码运行单元回归，避免测试副本与产品代码漂移。
 */
#ifndef ZB_WAKE_HUD_LOGIC_H
#define ZB_WAKE_HUD_LOGIC_H

#include <ctype.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#define ZB_HUD_HOLD_MS    2000
#define ZB_HUD_PHASE_MS   160
#define ZB_HUD_PHASE_MAX  10

static const char *const zb_sair_state_names[] = {
    "STARTING", "ACTIVATING", "IDLE", "CONNECTING", "LISTENING", "SPEAKING", "CLEANING"
};

static inline int zb_sair_state_is_valid(const char *s, int len)
{
    if (!s || len <= 0) return 0;
    for (int i = 0; i < (int)(sizeof(zb_sair_state_names) / sizeof(zb_sair_state_names[0])); i++) {
        if ((int)strlen(zb_sair_state_names[i]) == len &&
            strncmp(s, zb_sair_state_names[i], (size_t)len) == 0)
            return 1;
    }
    return 0;
}

/* 从 /tmp/sair_status.json 内容解析 "state":"Listening" → "STATE:LISTENING"
 * 返回 1 成功、0 未找到合法状态（调用方应回退到日志） */
static inline int zb_sair_state_from_json(const char *json, int len, char *out, int out_n)
{
    if (!json || !out || out_n < 12) return 0;
    char buf[2048];
    if (len < 0) len = (int)strlen(json);
    if (len > (int)sizeof(buf) - 1) len = (int)sizeof(buf) - 1;
    memcpy(buf, json, (size_t)len);
    buf[len] = '\0';
    for (int i = 0; i < len; i++) if (buf[i] == '\0') buf[i] = '\n';

    const char *p = buf;
    while ((p = strstr(p, "\"state\"")) != NULL) {
        p += 7;
        const char *q = p;
        while (*q == ' ' || *q == '\t' || *q == '\r' || *q == '\n') q++;
        if (*q != ':') continue;
        q++;
        while (*q == ' ' || *q == '\t' || *q == '\r' || *q == '\n') q++;
        if (*q != '"') continue;
        q++;
        char cand[32];
        int k = 0;
        while (*q && *q != '"' && k < (int)sizeof(cand) - 1) {
            unsigned char c = (unsigned char)*q++;
            if (!((c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z'))) { k = 0; break; }
            cand[k++] = (char)toupper(c);
        }
        if (k > 0 && *q == '"' && zb_sair_state_is_valid(cand, k)) {
            cand[k] = '\0';
            snprintf(out, (size_t)out_n, "STATE:%s", cand);
            return 1;
        }
        p = q;
    }
    return 0;
}

/* 读取状态文件并解析（原子写，不受日志级别影响） */
static inline int zb_sair_state_from_file(const char *path, char *out, int out_n)
{
    FILE *fp = fopen(path, "rb");
    if (!fp) return 0;
    char buf[2048];
    size_t n = fread(buf, 1, sizeof(buf) - 1, fp);
    fclose(fp);
    buf[n] = '\0';
    return zb_sair_state_from_json(buf, (int)n, out, out_n);
}

/* 从 xiaozhi.log 单个日志块中取最后一个合法 [STATE] 行 → "STATE:XXX"
 * 兼容历史问题：日志中偶发 NUL 字节会截断 strstr，先统一替换为 '\n'；
 * 只接受 7 个状态机状态名，跳过 [STATE] DEBUG: 等诊断行。 */
static inline int zb_sair_state_from_log(const char *buf, int len, char *out, int out_n)
{
    if (!buf || !out || out_n < 12 || len <= 0) return 0;
    char tmp[4096];
    if (len > (int)sizeof(tmp) - 1) len = (int)sizeof(tmp) - 1;
    memcpy(tmp, buf, (size_t)len);
    tmp[len] = '\0';
    for (int i = 0; i < len; i++) if (tmp[i] == '\0') tmp[i] = '\n';

    char found[32] = "";
    char *q = tmp;
    while ((q = strstr(q, "[STATE]")) != NULL) {
        char *s = q + 7;
        q += 7;
        while (*s == ' ' || *s == ']') s++;
        char cand[24];
        int k = 0;
        while (*s && *s != ':' && *s != '\r' && *s != '\n' && k < (int)sizeof(cand) - 1) {
            unsigned char c = (unsigned char)*s++;
            if (!((c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z'))) { k = 0; break; }
            cand[k++] = (char)toupper(c);
        }
        if (k > 0 && *s == ':' && zb_sair_state_is_valid(cand, k)) {
            cand[k] = '\0';
            strcpy(found, cand);
        }
    }
    if (!found[0]) return 0;
    snprintf(out, (size_t)out_n, "STATE:%s", found);
    return 1;
}

/* 动画活跃状态：CONNECTING / LISTENING / SPEAKING */
static inline int zb_hud_state_animated(const char *st)
{
    return st && (strcmp(st, "STATE:CONNECTING") == 0 ||
                  strcmp(st, "STATE:LISTENING") == 0 ||
                  strcmp(st, "STATE:SPEAKING") == 0);
}

typedef struct {
    int active;
    uint64_t hold_until_ms;
    uint64_t anim_ms;
    int wave_phase;
} zb_hud_state_t;

/* 返回 1 表示需要重绘；活跃态 160ms 推进相位，离开活跃态后 2000ms 渐隐收尾 */
static inline int zb_hud_tick(zb_hud_state_t *s, const char *state, uint64_t now_ms)
{
    int redraw = 0;
    int want = zb_hud_state_animated(state);
    if (want) {
        if (!s->active) {
            s->active = 1;
            redraw = 1;
        }
        s->hold_until_ms = 0;
    } else if (s->active) {
        if (!s->hold_until_ms) {
            s->hold_until_ms = now_ms + ZB_HUD_HOLD_MS;
        } else if (now_ms >= s->hold_until_ms) {
            s->active = 0;
            s->hold_until_ms = 0;
            redraw = 1;
        }
    }
    if (s->active && now_ms - s->anim_ms >= ZB_HUD_PHASE_MS) {
        s->anim_ms = now_ms;
        s->wave_phase = (s->wave_phase + 1) % ZB_HUD_PHASE_MAX;
        redraw = 1;
    }
    return redraw;
}

#endif /* ZB_WAKE_HUD_LOGIC_H */
