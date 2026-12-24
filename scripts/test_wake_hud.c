/* 唤醒动画 HUD 离线单元测试桩（T5.40）
 * 直接 include 固件使用的 device/launcher-stub/wake_hud_logic.h，
 * 由 scripts/test_wake_hud.py --unit 用宿主 gcc 编译运行。
 * 保证测试代码与产品代码同源，杜绝「测试通过一个逻辑、固件跑另一个逻辑」。 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include <unistd.h>
#include "wake_hud_logic.h"

#define TEST_STATUS_FILE "/tmp/zb_test_wake_hud_status.json"

static int g_total = 0, g_failed = 0;

#define CHECK(cond, desc) do {                                            \
    g_total++;                                                            \
    if (!(cond)) { g_failed++; printf("FAIL | %s\n", desc); }             \
    else         { printf("PASS | %s\n", desc); }                         \
} while (0)

static void write_status(const char *content)
{
    FILE *fp = fopen(TEST_STATUS_FILE, "wb");
    if (fp) { fputs(content, fp); fclose(fp); }
}

int main(void)
{
    char out[36];

    /* ---- 1. /tmp/sair_status.json 状态解析（7 个合法状态 + 大小写） ---- */
    static const char *states[] = {
        "Starting", "Activating", "Idle", "Connecting", "Listening", "Speaking", "Cleaning"
    };
    static const char *expect[] = {
        "STATE:STARTING", "STATE:ACTIVATING", "STATE:IDLE", "STATE:CONNECTING",
        "STATE:LISTENING", "STATE:SPEAKING", "STATE:CLEANING"
    };
    for (int i = 0; i < 7; i++) {
        char json[256];
        snprintf(json, sizeof(json),
                 "{\"state\":\"%s\",\"version\":\"4.1.6\",\"activated\":true}\n", states[i]);
        int ok = zb_sair_state_from_json(json, -1, out, sizeof(out));
        CHECK(ok && strcmp(out, expect[i]) == 0, expect[i]);
    }
    out[0] = 0;
    CHECK(!zb_sair_state_from_json("{\"state\":\"Unknown\"}", -1, out, sizeof(out)) && out[0] == 0,
          "JSON 非白名单状态拒绝且不清空 out");
    CHECK(!zb_sair_state_from_json("not json at all", -1, out, sizeof(out)), "非法 JSON 安全返回 0");
    CHECK(!zb_sair_state_from_json("{\"activated\":true}", -1, out, sizeof(out)), "缺 state 字段安全返回 0");
    {
        static const char dirty[] = "{\"state\":\"Lis\0tening\"}";
        CHECK(zb_sair_state_from_json(dirty, (int)sizeof(dirty) - 1, out, sizeof(out)) == 0,
              "JSON 含 NUL 污染不误解析");
    }

    /* ---- 2. 核心回归：默认 ERROR 下日志无 [STATE]，状态文件仍能驱动动画 ---- */
    const char *error_only_log =
        "[19:02:00.123][E][WS] connect failed\n"
        "[19:02:01.000][E][ASR] timeout\n";
    CHECK(zb_sair_state_from_log(error_only_log, (int)strlen(error_only_log),
                                 out, sizeof(out)) == 0,
          "复现回归: ERROR-only 日志中无 [STATE] 行");
    unlink(TEST_STATUS_FILE);
    CHECK(zb_sair_state_from_file(TEST_STATUS_FILE, out, sizeof(out)) == 0,
          "状态文件缺失时安全返回 0（可回退日志）");
    write_status("{\"state\":\"Listening\",\"version\":\"4.1.6\"}\n");
    CHECK(zb_sair_state_from_file(TEST_STATUS_FILE, out, sizeof(out)) &&
          strcmp(out, "STATE:LISTENING") == 0,
          "T5.40 核心: 默认 ERROR 下由状态文件得到 STATE:LISTENING");
    CHECK(zb_hud_state_animated(out),
          "T5.40 核心: 唤醒动画状态机被激活（不再依赖日志级别）");
    write_status("{\"state\":\"Connecting\"}\n");
    CHECK(zb_sair_state_from_file(TEST_STATUS_FILE, out, sizeof(out)) &&
          zb_hud_state_animated(out), "Connecting 状态激活动画");
    write_status("{\"state\":\"Speaking\"}\n");
    CHECK(zb_sair_state_from_file(TEST_STATUS_FILE, out, sizeof(out)) &&
          zb_hud_state_animated(out), "Speaking 状态激活动画");
    write_status("{\"state\":\"Idle\"}\n");
    CHECK(zb_sair_state_from_file(TEST_STATUS_FILE, out, sizeof(out)) &&
          !zb_hud_state_animated(out), "Idle 状态不激活动画");
    unlink(TEST_STATUS_FILE);

    /* ---- 3. 日志回退（兼容旧版 sair / 状态文件未就绪） ---- */
    const char *state_log =
        "[19:00:00][I][STATE] Idle: 等待唤醒\n"
        "[19:00:01][I][STATE] DEBUG: precache排空完成, 发送了3帧\n"
        "[19:00:02][I][STATE] 唤醒冷却完成 (1519ms), 启动唤醒检测\n"
        "[19:00:03][I][STATE] Connecting: 建立云端连接\n"
        "[19:00:04][I][STATE] Listening: 等待用户语音\n";
    CHECK(zb_sair_state_from_log(state_log, (int)strlen(state_log), out, sizeof(out)) &&
          strcmp(out, "STATE:LISTENING") == 0,
          "日志回退: 跳过诊断/中文行并取最后一个合法 [STATE]");
    {
        char nul_log[256];
        const char *head = "[19:00:00][I][STATE] Idle: 等待唤醒\n[19:00:01][I][CFG] ws_token=";
        const char *tail = "[19:00:02][I][STATE] Speaking: 播放TTS语音\n";
        size_t hl = strlen(head), tl = strlen(tail);
        memcpy(nul_log, head, hl);
        nul_log[hl] = '\0'; /* 历史坑: sair 写 ws_token 时的 NUL 截断 */
        memcpy(nul_log + hl + 1, tail, tl + 1);
        CHECK(zb_sair_state_from_log(nul_log, (int)(hl + 1 + tl), out, sizeof(out)) &&
              strcmp(out, "STATE:SPEAKING") == 0,
              "日志回退: NUL 字节之后的新 [STATE] 不漏扫");
    }
    CHECK(zb_sair_state_from_log("no state here", 13, out, sizeof(out)) == 0,
          "无 [STATE] 日志返回 0");

    /* ---- 4. 动画状态机：激活 / 160ms 相位 / 2000ms 渐隐收尾 ---- */
    zb_hud_state_t h;
    memset(&h, 0, sizeof(h));
    CHECK(zb_hud_tick(&h, "STATE:IDLE", 0) == 0 && !h.active,
          "起始 Idle 不激活 HUD");
    CHECK(zb_hud_tick(&h, "STATE:CONNECTING", 1000) == 1 && h.active && h.wave_phase == 1,
          "进入 Connecting: 立即激活并置重绘");
    CHECK(zb_hud_tick(&h, "STATE:CONNECTING", 1100) == 0 && h.wave_phase == 1,
          "<160ms 不推进相位");
    CHECK(zb_hud_tick(&h, "STATE:LISTENING", 1160) == 1 && h.wave_phase == 2,
          "160ms 推进声波相位");
    CHECK(zb_hud_tick(&h, "STATE:SPEAKING", 1300) == 0 && h.active && h.hold_until_ms == 0,
          "Listening→Speaking 保持活跃且无收尾计时");
    CHECK(zb_hud_tick(&h, "STATE:IDLE", 1400) == 1 && h.active && h.hold_until_ms == 3400,
          "回到 Idle 启动 2000ms 渐隐收尾");
    CHECK(zb_hud_tick(&h, "STATE:IDLE", 1500) == 0 && h.active,
          "收尾窗口内 <160ms 不重绘");
    CHECK(zb_hud_tick(&h, "STATE:IDLE", 3399) == 1 && h.active,
          "收尾窗口内动画仍可见");
    CHECK(zb_hud_tick(&h, "STATE:IDLE", 3400) == 1 && !h.active && h.hold_until_ms == 0,
          "2000ms 到点 HUD 停止并请求重绘");
    {
        zb_hud_state_t w;
        memset(&w, 0, sizeof(w));
        w.active = 1; w.wave_phase = 9; w.anim_ms = 0;
        zb_hud_tick(&w, "STATE:LISTENING", 200);
        CHECK(w.wave_phase == 0, "声波相位 9→0 环绕");
    }

    printf("\nUNIT: %d/%d passed\n", g_total - g_failed, g_total);
    return g_failed ? 1 : 0;
}
