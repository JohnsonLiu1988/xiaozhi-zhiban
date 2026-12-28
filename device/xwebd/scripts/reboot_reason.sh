#!/bin/sh
# reboot_reason.sh - 重启原因落盘与运行期心跳（T5.45）
# 部署位置: /var/upgrade/reboot_reason.sh
# 由 boot_watchdog.sh 开机调用 `boot`，随后拉起 `daemon` 常驻。
#
# 背景（2026-12-25 22:18 卡死排查）：
#   - 内核 dmesg 在重启后清零，boot_watchdog.sh 的 8s 存活标记把运行 2 小时后
#     卡死重启判为"上次健康"，.boot_crash_count 归零，导致重启原因完全不可追溯。
#   - 三路日志默认 ERROR，关键生命周期 INFO 被过滤，无法判断 sair/launcher 退出原因。
#
# 设计：
#   - /var/upgrade 是持久 VFAT，开机早期即可写；/mnt/udisk 由 manager 异步挂载。
#   - daemon 每 10s 原子覆盖写 /var/upgrade/.last_heartbeat（单行 7 字段）。
#   - boot 在开机早期读取上次心跳，按「墙钟间隔 + 上次 uptime + 内存水位 + sair 存活」
#     推断重启类别，写入 /var/upgrade/reboot_reason.log 并置 pending 标记。
#   - daemon 检测到 /mnt/udisk/zhiban/logs 可写后，把 pending 追加迁移到持久日志。
#   - 本脚本只做可观测性，不改变任何看门狗回退策略。

UPG=/var/upgrade
HEARTBEAT="$UPG/.last_heartbeat"
PENDING_LOG="$UPG/reboot_reason.log"
PENDING_FLAG="$UPG/.reboot_reason_pending"
UDISK_LOG_DIR=/mnt/udisk/zhiban/logs
UDISK_LOG="$UDISK_LOG_DIR/reboot_reason.log"
MAX_LINES=200

udisk_ready() {
    grep -q ' /mnt/udisk ' /proc/mounts 2>/dev/null &&
        mkdir -p "$UDISK_LOG_DIR" 2>/dev/null &&
        [ -w "$UDISK_LOG_DIR" ]
}

log_line() {
    echo "$1" >> "$PENDING_LOG" 2>/dev/null
    # 简易轮转，避免长期占用 10MB /var/upgrade
    lines=$(wc -l < "$PENDING_LOG" 2>/dev/null || echo 0)
    case "$lines" in
        *[!0-9]*) lines=0 ;;
    esac
    if [ "$lines" -gt "$MAX_LINES" ]; then
        tail -n "$MAX_LINES" "$PENDING_LOG" > "$PENDING_LOG.tmp" 2>/dev/null &&
            mv -f "$PENDING_LOG.tmp" "$PENDING_LOG"
    fi
    touch "$PENDING_FLAG"
}

heartbeat_write() {
    now=$(date +%s 2>/dev/null || echo 0)
    up=$(awk '{print int($1)}' /proc/uptime 2>/dev/null || echo 0)
    free_kb=$(awk '/^MemFree:/{print $2}' /proc/meminfo 2>/dev/null || echo -1)
    sunrec_kb=$(awk '/^SUnreclaim:/{print $2}' /proc/meminfo 2>/dev/null || echo -1)
    sair_pid=$(cat "$UPG/sair.pid" 2>/dev/null || echo 0)
    case "$sair_pid" in *[!0-9]*) sair_pid=0 ;; esac
    launcher_pid=$(sed -n 's/.*"pid":\([0-9][0-9]*\).*/\1/p' /tmp/launcher_status.json 2>/dev/null || echo 0)
    case "$launcher_pid" in *[!0-9]*) launcher_pid=0 ;; esac
    load1=$(awk '{print $1}' /proc/loadavg 2>/dev/null || echo 0)
    echo "$now $up $free_kb $sunrec_kb $sair_pid $launcher_pid $load1" > "$HEARTBEAT.tmp" 2>/dev/null &&
        mv -f "$HEARTBEAT.tmp" "$HEARTBEAT" 2>/dev/null
}

flush_to_udisk() {
    [ -f "$PENDING_FLAG" ] || return 0
    if udisk_ready; then
        cat "$PENDING_LOG" >> "$UDISK_LOG" 2>/dev/null
        : > "$PENDING_LOG" 2>/dev/null
        rm -f "$PENDING_FLAG"
    fi
}

do_boot() {
    now=$(date +%s 2>/dev/null || echo 0)
    ts=$(date '+%Y-%m-%d %H:%M:%S' 2>/dev/null || echo 'unknown')

    if [ -f "$HEARTBEAT" ]; then
        set -- $(cat "$HEARTBEAT" 2>/dev/null)
        last_epoch=${1:-0}
        last_up=${2:-0}
        last_free=${3:--1}
        last_sunrec=${4:--1}
        last_sair=${5:-0}
        last_launcher=${6:-0}
        last_load=${7:-0}

        gap=$((now - last_epoch))
        if [ "$gap" -ge 0 ] && [ "$gap" -le 120 ]; then
            reason="abnormal_reboot"
            detail="last_heartbeat_${gap}s_ago last_uptime=${last_up}s"
            [ "$last_up" -lt 300 ] 2>/dev/null && detail="$detail short_run"
            [ "$last_free" -ge 0 ] && [ "$last_free" -lt 2048 ] 2>/dev/null && detail="$detail low_mem"
            [ "$last_sair" = "0" ] && detail="$detail sair_missing"
            [ "$last_launcher" = "0" ] && detail="$detail launcher_missing"
        elif [ "$gap" -gt 120 ]; then
            reason="power_cycle_or_shutdown"
            detail="gap=${gap}s last_uptime=${last_up}s"
        else
            reason="rtc_reset_or_clock_jump"
            detail="gap=${gap}s last_uptime=${last_up}s"
        fi
        log_line "$ts [REBOOT_REASON] $reason $detail last_free=${last_free}KB last_sunrec=${last_sunrec}KB last_load=${last_load} last_sair_pid=${last_sair} last_launcher_pid=${last_launcher}"
        rm -f "$HEARTBEAT"
    else
        log_line "$ts [REBOOT_REASON] no_previous_heartbeat (first boot or heartbeat not deployed yet)"
    fi
    flush_to_udisk
}

do_daemon() {
    while :; do
        heartbeat_write
        flush_to_udisk
        sleep 10
    done
}

case "${1:-}" in
    boot) do_boot ;;
    daemon) do_daemon ;;
    heartbeat) heartbeat_write; flush_to_udisk ;;
    flush) flush_to_udisk ;;
    *)
        echo "Usage: $0 {boot|daemon|heartbeat|flush}" >&2
        exit 1
        ;;
esac
