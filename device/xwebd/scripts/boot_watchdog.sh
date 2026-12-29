#!/bin/sh
# boot_watchdog.sh - 开机频率检测与自动回退（v2 - 不依赖时钟）
# 部署位置: /var/upgrade/boot_watchdog.sh
# 由 /var/upgrade/test.sh 调用 (rcS hook，manager启动sair之前执行)
#
# 两种循环重启场景：
#   场景1(快速): wrapper脚本崩溃/程序秒退，几秒内重启
#   场景2(慢速): 程序启动但未进入消息循环，看门狗50秒超时后重启
#
# 工作原理（不依赖系统时钟）：
#   1. 每次启动时，检查"存活标记"是否存在
#      - 存活标记在上次启动后由延迟任务创建（启动120秒后）
#      - 如果存活标记不存在，说明上次启动存活不到120秒 → 短命启动
#   2. 短命启动计数器累加
#   3. 计数器达到阈值(3次连续短命) → 触发回退
#   4. 正常启动（存活超过120秒）→ 计数器清零
#
# 优势：完全不依赖 date/RTC/uptime 时钟，只依赖文件是否存在

CRASH_COUNT_FILE="/var/upgrade/.boot_crash_count"
ALIVE_MARKER="/var/upgrade/.boot_alive_marker"
BOOT_HAPPENED="/var/upgrade/.boot_happened"
RECOVERY_LOG="/var/upgrade/.boot_recovery_log"
SAIR_WRAPPER="/var/upgrade/sair"
SAIR_BACKUP="/var/upgrade/sair_backup"
XWEBD_BIN="/var/upgrade/xwebd"
MARKER="/var/upgrade/.watchdog_triggered"
MAX_CRASHES=3
# 2026-12-22: 120s -> 8s，与 manager.wrapper.sh 的 4s 健康窗口对齐；
# 频繁重启调音效时 120s 窗口永不满足，3 次短启动即触发紧急回退删掉 /var/upgrade/sair。
ALIVE_SECONDS=8

log_msg() {
    echo "[BOOT_WATCHDOG] $1" > /dev/ttyprintk 2>/dev/null
}

# --- 第1步：判断上次启动是否短命 ---
# 三种情况：
#   A. ALIVE_MARKER存在 → 上次启动存活超过120秒 → 正常，计数器清零
#   B. ALIVE_MARKER不存在 + BOOT_HAPPENED存在 → 上次启动短命 → 计数器+1
#   C. ALIVE_MARKER不存在 + BOOT_HAPPENED不存在 → 首次启动 → 计数器不变

if [ -f "$ALIVE_MARKER" ]; then
    rm -f "$ALIVE_MARKER"
    count=0
    echo "$count" > "$CRASH_COUNT_FILE"
    log_msg "Last boot was healthy, crash counter reset to 0"
elif [ -f "$BOOT_HAPPENED" ]; then
    if [ -f "$CRASH_COUNT_FILE" ]; then
        count=$(cat "$CRASH_COUNT_FILE" 2>/dev/null)
        case "$count" in
            *[!0-9]*) count=0 ;;
        esac
    else
        count=0
    fi
    count=$((count + 1))
    echo "$count" > "$CRASH_COUNT_FILE"
    log_msg "Last boot was short-lived, crash counter: $count"
else
    count=0
    echo "$count" > "$CRASH_COUNT_FILE"
    log_msg "First boot detected, crash counter: 0"
fi

# 标记本次启动已发生（供下次启动判断）
touch "$BOOT_HAPPENED"

# --- 第1.5步：呼吸灯开机抑制（T5.65）---
# xwebd 的 /api/services 权威态 led=0 在持久配置里，但原厂 mqtt_custom_server
# 约开机 10s 才建好 /tmp/service/mqtt_custom_server 并默认点亮 /sys/class/leds/led-power；
# xwebd 只能等 socket 就绪后发 0x2cec enable=0，导致「已关灯却开机亮一段时间」。
# 这里在 test.sh 早期（约 4s）先把亮度压到 0，持续 30s 覆盖到 xwebd 接管，
# 不依赖 socket、不改写原厂配置，用户若开启呼吸灯则完全不介入。
LED_PERSIST="/var/upgrade/xwebd_persist.conf"
LED_BRIGHT="/sys/class/leds/led-power/brightness"
if [ -f "$LED_PERSIST" ] && [ -w "$LED_BRIGHT" ] && grep -q '^led=0$' "$LED_PERSIST"; then
    (
        # mqtt_custom_server 的呼吸线程在 socket 建好之后才启动，sleep 1 或按 socket
        # 判断退出都会留出闪亮窗口；按 uptime 固定压制 20s（约到 uptime 24s，
        # 覆盖 xwebd 下发 0x2cec enable=0 的 ~10s 时刻），之后不再介入。
        # 纯 shell 忙写（无外部命令 fork），保证亚毫秒级覆盖呼吸线程写入
        i=0
        while [ "$i" -lt 800000 ]; do
            echo 0 > "$LED_BRIGHT" 2>/dev/null
            i=$((i + 1))
        done
    ) &
fi

# --- 第2步：判断是否触发紧急回退 ---
if [ "$count" -ge "$MAX_CRASHES" ]; then
    log_msg "EMERGENCY: $count consecutive short-lived boots (threshold: $MAX_CRASHES)"

    if [ -f "$SAIR_WRAPPER" ]; then
        log_msg "Removing $SAIR_WRAPPER"
        rm -f "$SAIR_WRAPPER"
    fi

    if [ -f "$SAIR_BACKUP" ]; then
        log_msg "Removing $SAIR_BACKUP"
        rm -f "$SAIR_BACKUP"
    fi

    if [ -f "$XWEBD_BIN" ]; then
        log_msg "Removing $XWEBD_BIN"
        rm -f "$XWEBD_BIN"
    fi

    rm -f /var/upgrade/sair 2>/dev/null
    log_msg "Removed custom sair, Manager will fall back to /usr/bin/sair via PATH"

    rm -f /var/upgrade/xwebd_old /var/upgrade/xwebd_new 2>/dev/null
    rm -f /var/upgrade/sair_old /var/upgrade/sair_new 2>/dev/null
    rm -f /var/upgrade/xwebd_persist.conf 2>/dev/null
    rm -f /var/upgrade/sair_boot.log /var/upgrade/xiaozhi.log /var/upgrade/xwebd.log 2>/dev/null
    if grep -q ' /mnt/udisk ' /proc/mounts 2>/dev/null; then
        rm -f /mnt/udisk/zhiban/logs/xiaozhi.log /mnt/udisk/zhiban/logs/xwebd.log 2>/dev/null
    fi
    rm -rf /dev/shm/sair* /dev/shm/xwebd* 2>/dev/null

    printf '#!/bin/sh\nbusybox telnetd -p 23 -l /bin/sh\nif [ -x /var/upgrade/xwebd ]; then cd /var/upgrade && ./xwebd -d; fi\n/var/upgrade/boot_watchdog.sh\n' > /var/upgrade/test.sh
    chmod 755 /var/upgrade/test.sh
    log_msg "test.sh reset to safe minimal version"

    echo "triggered" > "$MARKER"

    uptime_str=$(cat /proc/uptime 2>/dev/null | awk '{print $1}')
    echo "RECOVERY: crash_count=$count, uptime=$uptime_str" >> "$RECOVERY_LOG"

    count=0
    echo "$count" > "$CRASH_COUNT_FILE"

    log_msg "Recovery complete, will boot with original firmware"
fi

# --- 第3步：设置延迟存活标记 ---
# 在后台等待 ALIVE_SECONDS 秒后创建存活标记
# 如果设备在 ALIVE_SECONDS 内重启，标记不会被创建 → 下次启动检测到短命
# 快速重启场景：几秒内重启 → 标记不会创建 → 计数器+1
# 慢速重启场景：50秒后看门狗重启 → 50 < 120 → 标记不会创建 → 计数器+1
# 正常运行：超过120秒 → 标记创建 → 下次启动时计数器清零
(sleep "$ALIVE_SECONDS" && touch "$ALIVE_MARKER") &

# --- 第4步：待机 CPU 动态降频（T5.42，见 power_policy.sh）---
# 防止唤醒引擎 1ms 轮询把 interactive governor 锁死在 900MHz 空耗电；
# 仅 Idle 且无活动时降到 600MHz，会话/交互时自动恢复 900MHz。
if [ -f /var/upgrade/power_policy.sh ] && ! pgrep -f '^/bin/sh /var/upgrade/power_policy.sh' >/dev/null 2>&1; then
    /var/upgrade/power_policy.sh >/dev/null 2>&1 &
fi

# --- 第5步：重启原因落盘 + 内核 slab 增长源采样（T5.45）---
# 心跳常驻 /var/upgrade，开机时推断上次重启类别并迁移到 udisk 持久日志；
# slab_watch 每 60s 对比 /proc/slabinfo 差分，定位 SUnreclaim 增长源。
if [ -f /var/upgrade/reboot_reason.sh ]; then
    /var/upgrade/reboot_reason.sh boot
    if ! pgrep -f 'reboot_reason.sh daemon' >/dev/null 2>&1; then
        /var/upgrade/reboot_reason.sh daemon >/dev/null 2>&1 &
    fi
fi
if [ -f /var/upgrade/slab_watch.sh ] && ! pgrep -f 'slab_watch.sh daemon' >/dev/null 2>&1; then
    /var/upgrade/slab_watch.sh daemon >/dev/null 2>&1 &
fi

# --- 第6步：定时开机 B0 兜底（真断电 RTC 唤醒进 charger 且 alarm 已到期）---
# 延迟 6s 等 manager/poweron 启动；若 alarm 仍在未来则原厂链路接管，本脚本直接退出。
if [ -f /var/upgrade/rtc_poweron_boot.sh ]; then
    ( sleep 6; /var/upgrade/rtc_poweron_boot.sh ) >/dev/null 2>&1 &
fi
