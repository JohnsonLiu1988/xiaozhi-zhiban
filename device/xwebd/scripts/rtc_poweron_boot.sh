#!/bin/sh
# rtc_poweron_boot.sh - T5.65 方案 B / B0 兜底引导
# 部署位置: /var/upgrade/rtc_poweron_boot.sh（由 boot_watchdog.sh 延迟 6s 调用）
#
# 场景：设备真断电（USB/AC 拔除）后由 RTC alarm 唤醒上电，bootloader 以
# androidboot.mode=charger 启动；此时 alarm 已到期清零，原厂 poweron 应用读不到
# 未来闹钟，会一直停在充电动画。若 /var/upgrade/.rtc_poweron_pending 存在且
# 已到期、桌面尚未拉起，则补挂 /mnt/udisk 并拉起 launcher + sair。
#
# 注：USB/AC 常连的常规场景由原厂 poweron 应用自己完成（读到未来 alarm →
# 等到点 → touch /tmp/alarm_pending → manager 挂载 udisk 并拉起完整服务链），
# 本脚本在该场景下检测到 now < target 会直接退出，不干预原厂链路。

PENDING=/var/upgrade/.rtc_poweron_pending
LOG=/var/upgrade/.rtc_poweron_boot.log
log_msg() {
    echo "$(date -u '+%Y-%m-%d %H:%M:%S') [RTC_BOOT] $1" >> "$LOG" 2>/dev/null
}

[ -f "$PENDING" ] || exit 0

if ! grep -q 'androidboot.mode=charger' /proc/cmdline 2>/dev/null; then
    log_msg "not charger mode, drop pending"
    rm -f "$PENDING"
    exit 0
fi
if pidof launcher >/dev/null 2>&1; then
    log_msg "desktop already running, drop pending"
    rm -f "$PENDING"
    exit 0
fi

target=$(sed -n 's/^PENDING=\([0-9][0-9]*\).*/\1/p' "$PENDING" 2>/dev/null)
[ -n "$target" ] || exit 0
now=$(date -u +%s 2>/dev/null)
[ -n "$now" ] || exit 0
if [ "$now" -lt "$target" ]; then
    # alarm 仍在未来，交给原厂 poweron 应用按点拉起桌面
    log_msg "alarm still in future (now=$now target=$target), leave to poweron"
    exit 0
fi

log_msg "charger + expired pending (now=$now target=$target), starting desktop fallback"
mkdir -p /mnt/udisk 2>/dev/null
if ! grep -q ' /mnt/udisk ' /proc/mounts 2>/dev/null; then
    mount -t vfat -o utf8,relatime /dev/nand0p6 /mnt/udisk 2>/dev/null
fi
export LD_LIBRARY_PATH=/tmp:/mnt/udisk:/mnt/card:/var/upgrade:/lib:/usr/lib:/usr/local/lib
export PATH=/tmp:/mnt/udisk:/mnt/card:/var/upgrade:$PATH

/usr/bin/launcher >/dev/null 2>&1 &
sleep 1
/var/upgrade/sair >/dev/null 2>&1 &
rm -f "$PENDING"
log_msg "desktop fallback launched (launcher + sair), pending cleared"
