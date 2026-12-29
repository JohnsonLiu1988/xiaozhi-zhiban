# BUGFIX：RTC alarm 断电唤醒进入 charger 模式，阻塞定时开机与首次重启恢复

- **日期**：2026-12-29
- **状态**：✅ 已解决（2026-12-29 方案 B 真机验收；原厂 `poweron` 等待未来 alarm 自动拉起桌面，另补 `rtc_poweron_boot.sh` 兜底真断电已到期场景；认知修正见 `PITFALLS.md` §4.50）
- **关联版本**：问题发现时 launcher `2.3.54-dev.849+e640df6` / xwebd `1.6.0-dev.845`；解决后 launcher `2.3.54-dev.884+dc653b1` / xwebd `1.6.0-dev.886+efb0a3c`
- **关联文档**：`PITFALLS.md` §4.45 / §4.46 / §4.50、`DESIGN-定时开关机指定时间点评估.md` §7、`RESEARCH-开关机链与开源参考项目逆向.md` §9.5

---

## 1. 现象

1. P1 定时关机到点断电后，设备首次重新上电时 `/mnt/udisk`（`/dev/nand0p6`）未挂载、`/tmp/launcher_status.json` 不存在，`launcher` 与 `sair` 未自启；`reboot_reason` 记 `abnormal_reboot ... launcher_missing`，dmesg 出现 `FAT-fs (nand0p5/nand0p6): Volume was not properly unmounted`。执行一次 `adb shell reboot` 软重启后全部恢复。
2. P2 裸机 2 分钟档定时开机实测（定时关机 deadline = now+120s，RTC `wakealarm = now+140s`、`wken_alarm=1`）：断电后约 20s 设备确实自动上电，但同样出现 `/mnt/udisk` 未挂载、launcher/sair 未自启，仅 `manager` + `xwebd` 存活。

## 2. 关键证据

RTC alarm 唤醒后的启动态：

```text
/proc/cmdline: ... androidboot.mode=charger  ...
dmesg: [    1.397916] atc260x-pm atc2603c-pm.0: _clear_status() no need to restore old alarm
dmesg: [    2.159140] atc260x-rtc atc2603c-rtc.0: RTC alarm IRQ num : 193
dmesg: [    3.660151] FAT-fs (nand0p5): Volume was not properly unmounted. Some data may be corrupt. Please run fsck.
/proc/mounts: 只有 /dev/nand0p5 /var/upgrade，无 /dev/nand0p6 /mnt/udisk
ps: manager(139) + xwebd(155/156)，无 launcher / sair_main
/sys/class/rtc/rtc0/wakealarm: 2145916800（闹钟已到期清零）
/sys/power/wakeups/wken_alarm: 0
```

软重启后的对照态：

```text
/proc/cmdline: 无 androidboot.mode=charger
/proc/mounts: /dev/nand0p6 /mnt/udisk vfat rw,...
ps: manager + xwebd + launcher(207) + sair_main(275)
/tmp/launcher_status.json: {"version":"2.3.54-dev.849+e640df6","pid":207,"hot_update":false}
```

## 3. 根因

**RTC alarm 断电唤醒后，bootloader 以 `androidboot.mode=charger`（charger 模式）启动内核**，而原厂 `manager` 在 charger 模式下只挂载 `/var/upgrade`（nand0p5）并运行充电动画，不挂载 `/mnt/udisk`（nand0p6）、不拉起 launcher/sair。`/var/upgrade/test.sh` 虽在 rcS 中被拉起（因此 `xwebd` 存活），但不会补挂 udisk 或启动桌面。

因此：
- **硬件层**：断电后 RTC alarm 保留且能唤醒上电（✅ 已验证）；
- **软件/启动模式层**：唤醒后进入 charger 模式，无法直接进入桌面（❌ 阻塞 P2）；
- P1 到点后「首次重启 udisk 缺失」属同类 charger 模式启动现象，此前误判为 `/sbin/poweroff -f` 跳过 VFAT umount 导致。

## 4. 已做的加固与澄清

- `shutdown_execute_poweroff()` 增加 `killall` 日志持有进程 → `sync()` → `umount("/mnt/udisk")` / `umount2(MNT_DETACH)` → `sync()` → `/sbin/poweroff -f`（`e640df6`，CI 52473623789 绿）。
- 复验：launcher 常驻字库 mmap 使普通 `umount` 返回 EBUSY、退化为 lazy detach，dmesg 仍有 `FAT-fs (nand0p6): Volume was not properly unmounted`；正常软重启下 udisk 挂载与服务均正常，说明 VFAT 脏位不是 udisk 缺失的决定性原因。
- 设备 `/etc/inittab` 中 `###::shutdown:/etc/safe_shutdown.sh` 已注释且 `/etc/safe_shutdown.sh` 不存在，单纯把 `/sbin/poweroff -f` 改为 `/sbin/poweroff` 不会自動 umount VFAT。

## 5. 影响与决策

| 功能 | 影响 |
|---|---|
| P0 低电保护 | 无影响（正常关机后再插电/开机由用户按电源键，属正常 charger 模式） |
| P1 定时关机 | 关机动作本身正常；断电后若被外部事件上电可能进入 charger 模式，软重启一次恢复 |
| P2 定时开机 | **阻塞**：硬件唤醒可用，但不能自动恢复桌面，故暂不开放 UI |

按「定时开机需要根据验证的情况来定」原则，**P2 保持不开放 UI**。

## 6. 后续若要做定时开机，需解决的 charger 模式引导

1. **唤醒来源区分**：在设定定时开机时写一次性标记（如 `/var/upgrade/.rtc_poweron_pending`），boot 时由 `/var/upgrade/test.sh` 或 `boot_watchdog.sh` 检测该标记 + `/sys/class/rtc/rtc0/wakealarm` 已清零，区分「RTC 唤醒」与「插充电器开机」，避免普通充电场景误启动桌面。
2. **charger 模式挂载与拉起**：挂载 `/dev/nand0p6` 到 `/mnt/udisk`（`vfat,utf8`），确认 `LD_LIBRARY_PATH` 包含 `/var/upgrade:/mnt/udisk`，再按正常启动链拉起 `launcher` 与 `sair`；须真机验证 fb/applib/音频在此模式下完全可用。
3. **清理与幂等**：引导成功后清除一次性标记与到期的 RTC alarm，防止重复触发；失败时回退到 charger 模式不反复重启。
4. **互斥与前置**：RTC alarm 与原厂语音闹钟（`libsystime.so`）共用同一路 alarm，须统一 owner；要求 RTC 已对时；拔市电且电池耗尽时 RTC 掉电无法唤醒。

在完成上述 1–3 并通过真机验收前，不开放定时开机 UI。
