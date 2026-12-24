#!/bin/sh
# /var/upgrade/manager - B plan wrapper (S0: log + exec original manager)
UPG=/var/upgrade
LOG_DIR=$UPG
# T5.36: udisk 挂载就绪后统一写 /mnt/udisk/zhiban/logs（早期未挂载则回退旧路径）
if grep -q ' /mnt/udisk ' /proc/mounts 2>/dev/null; then
    mkdir -p /mnt/udisk/zhiban/logs 2>/dev/null
    [ -w /mnt/udisk/zhiban/logs ] && LOG_DIR=/mnt/udisk/zhiban/logs
fi
LOG=$LOG_DIR/manager_wrapper.log
echo "wrapper start uptime=$(cut -d' ' -f1 /proc/uptime 2>/dev/null) args=$*" >> "$LOG" 2>/dev/null

# dry-run support: B_MANAGER_BIN=/bin/echo /var/upgrade/manager foo
if [ -n "$B_MANAGER_BIN" ]; then
    exec "$B_MANAGER_BIN" "$@"
fi

if [ -f "$UPG/DISABLE_B" ]; then
    echo "DISABLE_B present -> bypass injection" >> "$LOG" 2>/dev/null
    exec /usr/bin/manager "$@"
fi

# independent boot counter (separate from boot_watchdog.sh .boot_* files)
# threshold=3 aligned with boot_watchdog.sh; alive window=4s (stub is stable by ~4s)
# avoiding false DISABLE_B during rapid reboot cycles while tuning boot/shutdown FX
B_ALIVE="$UPG/.b_boot_alive"
B_HAPPEN="$UPG/.b_boot_happened"
B_CNT="$UPG/.b_boot_crash_count"
healthy=0
if [ -f "$B_ALIVE" ]; then
    rm -f "$B_ALIVE"
    healthy=1
fi
if [ -f "$UPG/.boot_alive_marker" ]; then
    healthy=1
fi
if [ "$healthy" = "1" ]; then
    echo 0 > "$B_CNT"
elif [ -f "$B_HAPPEN" ]; then
    c=$(cat "$B_CNT" 2>/dev/null || echo 0)
    case "$c" in *[!0-9]*) c=0 ;; esac
    c=$((c + 1))
    echo "$c" > "$B_CNT"
    if [ "$c" -ge 3 ]; then
        echo "short-boot x$c -> auto DISABLE_B, exec original manager" >> "$LOG" 2>/dev/null
        touch "$UPG/DISABLE_B"
        exec /usr/bin/manager "$@"
    fi
else
    echo 0 > "$B_CNT"
fi
touch "$B_HAPPEN"
( sleep 4 && touch "$B_ALIVE" ) >/dev/null 2>&1 &

# ===== S1 injection point =====
# T5.39: 路径与语音助手对齐 —— /var/upgrade/launcher(运行) / launcher_new(待更新包) / launcher_backup(备份)
# 开机只 bind 一次固定入口 launcher_entry（它 exec /var/upgrade/launcher）；
# 运行期间 /var/upgrade/launcher 无 bind 引用，可像 sair 一样 rename 热替换，不叠加 mount。
# 兼容旧部署：launcher_entry 尚不存在时回退到 launcher / 旧 launcher_new。
LAUNCHER_BIN="$UPG/launcher_entry"
if [ ! -x "$LAUNCHER_BIN" ]; then
    LAUNCHER_BIN="$UPG/launcher"
    [ -x "$LAUNCHER_BIN" ] || LAUNCHER_BIN="$UPG/launcher_new"
fi
if [ -x "$LAUNCHER_BIN" ]; then
    mount --bind "$LAUNCHER_BIN" /usr/bin/launcher && echo "S1 bind launcher OK ($LAUNCHER_BIN)" >> "$LOG" || echo "S1 bind launcher FAILED" >> "$LOG"
fi
# ===== S2 injection point =====
if [ -f "$UPG/manager_patched" ]; then
    mount --bind "$UPG/manager_patched" /usr/bin/manager && echo "S2 bind manager OK" >> "$LOG" || echo "S2 bind manager FAILED" >> "$LOG"
fi

exec /usr/bin/manager "$@"
