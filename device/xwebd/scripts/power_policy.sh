#!/bin/sh
# power_policy.sh - 待机 CPU 动态降频（T5.42）
# 部署位置: /var/upgrade/power_policy.sh（由 boot_watchdog.sh 开机拉起）
#
# 根因（2026-12-25 实测）:
#   sair 的 applib/duilite 唤醒引擎常驻运行（3 通道 16kHz + VAD/AEC 推理），
#   9 个内部线程以 ~1ms 周期轮询 + 50ms 帧推理，使 interactive governor
#   在熄屏 Idle 时仍锁在 900MHz（整机 CPU 36%，sair 贡献 22%）。
#   A/B 实测: 600MHz 上限下 CPU 47% 仍不饱和，动态功耗约降 40%；
#             480MHz/240MHz 下 CPU 100% 饱和，会丢唤醒帧，故取 600MHz。
# 策略:
#   sair Idle 且 30s 无按键/触摸活动 -> scaling_max_freq=600000
#   会话态或刚有交互             -> 恢复 900000，保证 TTS/网络/UI 响应
# 每 2s 检查一次，仅目标值变化时写 sysfs，自身开销可忽略。

FREQ=/sys/devices/system/cpu/cpu0/cpufreq/scaling_max_freq
STATUS=/tmp/sair_status.json
ACT=/tmp/key_activity
IDLE_MS=30000
LAST=""

[ -f "$FREQ" ] || exit 0

while :; do
    state=$(sed -n 's/.*"state":"\([^"]*\)".*/\1/p' "$STATUS" 2>/dev/null)
    now_ms=$(awk '{print int($1 * 1000)}' /proc/uptime 2>/dev/null)
    act_ms=$(awk '{print $2}' "$ACT" 2>/dev/null)
    want=900000
    if [ "$state" = "Idle" ]; then
        if [ -z "$act_ms" ] || [ $((now_ms - act_ms)) -ge "$IDLE_MS" ]; then
            want=600000
        fi
    fi
    if [ "$want" != "$LAST" ]; then
        echo "$want" > "$FREQ" 2>/dev/null
        LAST="$want"
    fi
    sleep 2
done
