#!/bin/sh
# slab_watch.sh - 内核 SUnreclaim / slab 增长源采样（T5.45）
# 部署位置: /var/upgrade/slab_watch.sh
# 由 boot_watchdog.sh 开机拉起后台常驻，每 60s 采样一次。
#
# 背景（2026-12-25 22:18 卡死排查）：
#   health_stub.log 显示 SUnreclaim 从开机 4176KB 线性涨到 7424KB，
#   MemFree 随之跌到 1156KB 引发进程异常退出与整机重启；重启后仍观察到
#   SUnreclaim 约 60~110KB/min 的线性增长。本脚本定时对比 /proc/slabinfo，
#   直接输出增长最快的 slab 类型，用于定位具体内核对象来源。
#
# 输出：/mnt/udisk/zhiban/logs/slab_watch.log（>256KB 截断）；
#       udisk 未挂载时暂存 /var/upgrade/.slab_watch_pending，就绪后自动迁移。

UPG=/var/upgrade
UDISK_DIR=/mnt/udisk/zhiban/logs
UDISK_LOG="$UDISK_DIR/slab_watch.log"
PENDING="$UPG/.slab_watch_pending"
CUR=/tmp/slab_watch_cur
PREV=/tmp/slab_watch_prev
INTERVAL=${SLAB_WATCH_INTERVAL:-60}
MAX_LINES=4000

udisk_ready() {
    grep -q ' /mnt/udisk ' /proc/mounts 2>/dev/null &&
        mkdir -p "$UDISK_DIR" 2>/dev/null &&
        [ -w "$UDISK_DIR" ]
}

mem_field() {
    awk -v k="$1" '$1 == k {print $2; exit}' /proc/meminfo 2>/dev/null || echo -1
}

emit() {
    line="$1"
    if udisk_ready; then
        if [ -f "$PENDING" ]; then
            cat "$PENDING" >> "$UDISK_LOG" 2>/dev/null
            : > "$PENDING"
        fi
        echo "$line" >> "$UDISK_LOG" 2>/dev/null
        lines=$(wc -l < "$UDISK_LOG" 2>/dev/null || echo 0)
        case "$lines" in *[!0-9]*) lines=0 ;; esac
        if [ "$lines" -gt "$MAX_LINES" ]; then
            tail -n "$MAX_LINES" "$UDISK_LOG" > "$UDISK_LOG.tmp" 2>/dev/null &&
                mv -f "$UDISK_LOG.tmp" "$UDISK_LOG"
        fi
    else
        echo "$line" >> "$PENDING" 2>/dev/null
    fi
}

sample_once() {
    # 设备 busybox sort 的 -n 与 -k 联用不可靠，改用 8 位定长前导零数值做字典序降序
    awk 'NR>2 {kb=int($3*$4/1024); if(kb>0) printf "%08d %s\n", kb, $1}' /proc/slabinfo 2>/dev/null |
        sort -r > "$CUR"

    if [ -f "$PREV" ]; then
        inc=$(awk 'NR==FNR{prev[$2]=$1+0; next} {d=$1-(prev[$2]+0); if(d>0) printf "%08d %s\n", d, $2}' \
              "$PREV" "$CUR" | sort -r | head -5 |
              awk '{printf "%s:+%d ", $2, $1}')
    else
        inc="(first-sample)"
    fi
    [ -n "$inc" ] || inc="none"
    top=$(head -5 "$CUR" | awk '{printf "%s:%d ", $2, $1}')

    ts=$(date '+%Y-%m-%d %H:%M:%S' 2>/dev/null || echo 'unknown')
    up=$(awk '{print int($1)}' /proc/uptime 2>/dev/null || echo 0)
    free_kb=$(mem_field MemFree:)
    cached_kb=$(mem_field Cached:)
    slab_kb=$(mem_field Slab:)
    sunrec_kb=$(mem_field SUnreclaim:)
    anon_kb=$(mem_field AnonPages:)
    kstack_kb=$(mem_field KernelStack:)

    emit "$ts up=${up}s free=${free_kb} cached=${cached_kb} slab=${slab_kb} sunrec=${sunrec_kb} anon=${anon_kb} kstack=${kstack_kb} inc=[$inc] top=[$top]"
    mv -f "$CUR" "$PREV" 2>/dev/null
}

case "${1:-}" in
    once) sample_once ;;
    daemon)
        while :; do
            sample_once
            sleep "$INTERVAL"
        done
        ;;
    *)
        echo "Usage: $0 {once|daemon}" >&2
        exit 1
        ;;
esac
