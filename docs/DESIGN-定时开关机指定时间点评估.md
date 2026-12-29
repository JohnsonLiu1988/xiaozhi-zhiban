# 设计评估：定时关机 / 开机支持指定时间点（如 22:15）

- **日期**：2026-12-29
- **状态**：✅ 方案 A + 方案 B 均已实施并真机验收（2026-12-29，launcher `2.3.54-dev.901+8ea9054` / xwebd `1.6.0-dev.886+efb0a3c`）
- **关联**：`PITFALLS.md` §4.45 / §4.46 / §4.49 / §4.50 / §4.51、`BUGFIX-charger模式启动阻塞定时开机-20261229.md`、`RESEARCH-开关机链与开源参考项目逆向.md` §9.5

---

## 1. 需求与现状

用户反馈：「定时开关机功能应该要支持某个时间点，比如 22:15 开机或者关机，请评估一下」。

| 维度 | 现状（`2.3.54-dev.854+ac8d291`） |
|---|---|
| 定时关机 | 仅**相对时长** `0/15/30/45/60` 分钟；xwebd `/var/upgrade/xwebd_persist.conf` 保存 `timed_shutdown_min` + `timed_shutdown_deadline`（epoch）；设备设置中心「电源与定时」子页整卡循环，面板下拉同步；到期前 30s dashboard 提示，到期走 `fx_shutdown_start()` → `/sbin/poweroff -f` |
| 定时开机 | **未开放 UI**。硬件 RTC alarm 断电唤醒已实测可用，但唤醒后 bootloader 进入 `androidboot.mode=charger`，`/mnt/udisk` 未挂载、launcher/sair 未自启（见 `BUGFIX-charger模式启动阻塞定时开机-20261229.md`） |
| 权威态 | xwebd `/api/services` + `/api/services/toggle` 统一管理，launcher 每 5s 轮询同步 |
| 时间设置 UI | 「日期与时间」子页已有 5 列（年/月/日/时/分）`settings_step_button` 步进器，可直接复用「时/分」两列模式 |

**关键点**：「22:15」是**绝对时间点**，与现有「15 分钟后」是两种不同语义；且关机与开机的可行性差异很大，应分开评估。

---

## 2. 方案 A：定时关机支持指定时间点（推荐实施，低风险）

### 2.1 语义与规则

- 支持两种模式互斥：`相对时长`（沿用 0/15/30/45/60 分钟）与 `指定时间点`（HH:MM，如 22:15）。
- 指定时间点按**设备本地时间**（与设置页时钟、`localtime_r` 一致）计算下一次触发的 epoch `deadline`：
  - 若当前时刻 < 目标 HH:MM → 取**今天** HH:MM；
  - 若当前时刻 ≥ 目标 HH:MM → 取**明天** HH:MM（避免立刻关机）；
- 支持「一次性 / 每日重复」：
  - 一次性：关机触发后自动清零配置；
  - 每日重复：触发后（或开机发现 deadline 已过期时）按当前日期重算次日同一 HH:MM。
- 修改系统时间（手动设置 / 网络对时 / RTC 复位）后必须**重算 deadline**，否则会出现「设了 22:15 却按旧 epoch 触发」或「RTC 未对时导致几十年后/立刻触发」。
- 与原逻辑共用到期链：到期前 30s dashboard 提示、到期复用 `fx_shutdown_start()`、关机前 umount 加固、重启未过期继续执行，均无需改动。

### 2.2 权威态扩展（xwebd `xwebd_persist.conf`）

新增键（保持向后兼容，缺键默认关闭/旧值）：

```text
timed_shutdown_mode=0|1|2          # 0=关闭 1=相对时长 2=指定时间点
timed_shutdown_at=HHMM             # 例如 2215，仅 mode=2 有效
timed_shutdown_repeat=0|1          # 0=一次性 1=每日重复
timed_shutdown_deadline=<epoch>    # 已有，统一作为唯一执行依据
```

`/api/services` 的 `power.timed_shutdown` 扩展返回 `mode`、`at`、`repeat`、`minutes`、`deadline`；`/api/services/toggle` 接受 `{"service":"timed_shutdown","action":"enable","mode":"at","at":"22:15","repeat":1}` 或 `{"mode":"duration","minutes":15}`，由 xwebd 统一计算并持久化 `deadline`。launcher 与面板都只读权威态，避免两处各自算时间。

### 2.3 设备端 UI

- 「电源与定时」子页「定时关机」卡：
  - 当前显示 `OFF 点按设置 15/30/45/60 分钟` → 改为循环/进入模式选择：`关闭` → `相对时长` → `指定时间点`；
  - 相对时长仍可一键循环 `15/30/45/60`（保持现有习惯）；
  - 选「指定时间点」后进入新子页（复用 `time_page` 两列步进器）：「时」「分」`−/+`、`一次性 / 每日重复` 切换卡、`保存 / 取消`；预览行显示 `每天 22:15 关机 · 约 6 小时 25 分后` 或 `今天 22:15 关机`。
- 顶栏「返回」按既有层级返回电源子页（T5.62 已统一为次级导航样式）。
- dashboard 到期前 30s 提示沿用「即将关机 MM:SS」。

### 2.4 面板同步

「服务与功能」的定时关机控件从单一分钟下拉升级为「关闭 / 相对时长下拉 / 指定时间点（time input + 一次性|每日）」，提交到同一 `/api/services/toggle`。

### 2.5 风险与改动面

| 项 | 评估 |
|---|---|
| 风险 | **低**：仅新增时间计算与 UI，关机执行链已通过真机验收 |
| 涉及文件 | `device/xwebd/src/xwebd.c`、`device/launcher-stub/launcher_stub.c`、`panel/static/app.js`（+ `style.css`） |
| 主要边界 | 跨日计算、系统时间同步后重算、每日重复开机重算、RTC 未对时保护（`time(NULL) < 2020` 时拒绝按绝对时间点） |

---

## 3. 方案 B：定时开机支持指定时间点（已实施）

### 3.1 前置阻塞（B0，实施后修正认知）

最初实测看到「断电后 RTC alarm 唤醒进入 `androidboot.mode=charger`、udisk 未挂载、launcher/sair 未自启」，因此规划自行改写 charger 引导。**深入排查后修正**：原厂 `manager` 在 charger 模式会拉起 `/usr/bin/poweron`，该应用通过 `/dev/rtc0` 的 `RTC_ALM_READ` 读取未来 alarm 并等待，到点后 `touch /tmp/alarm_pending` 退出，manager 随即挂载 udisk、拉起完整服务链与桌面。此前 P2 裸机失败是因为 alarm 在**真正断电期间**已到期清零，boot 后 `poweron` 读不到未来闹钟，才停在充电动画。

因此最终 B0 拆为两条路径（详见 §7）：
1. **常规路径（USB/AC 常连）**：xwebd 武装 RTC alarm 到未来时间点；`poweroff -f` 后 PMIC 因 VBUS 立即进 charger，`poweron` 读到未来 alarm 并等到点自动进桌面，完全复用原厂链路；
2. **真断电兜底（B0）**：`/var/upgrade/rtc_poweron_boot.sh` 由 `boot_watchdog.sh` 延迟 6s 调用，仅在「charger 模式 + pending 标记已到期 + 桌面未拉起」时补挂 udisk 与拉起 launcher/sair；alarm 仍在未来或桌面已启动时直接退出，不干预原厂与正常充电。

### 3.2 B1 时间点与 RTC alarm 管理

- xwebd 权威态新增 `timed_poweron_enabled`、`timed_poweron_at=HHMM`、`timed_poweron_repeat`；由 xwebd 统一计算下一次 `wakealarm`（epoch）并写 `/sys/class/rtc/rtc0/wakealarm` + `/sys/power/wakeups/wken_alarm=1`，同时写一次性标记。
- 执行链：定时关机或低电关机前**不得清除** RTC alarm；唤醒后 charger 引导成功 → 清一次性标记与到期 alarm → 若每日重复则重算次日 alarm。
- 设备端 UI：电源子页「定时开机」卡从「未开放」升级为「指定开机时间」入口（同方案 A 的时/分步进器）；面板同步。

### 3.3 关键风险

| 风险 | 说明与对策 |
|---|---|
| **RTC alarm 互斥** | 原厂 `libsystime.so` 语音闹钟使用同一路 `/dev/rtc0` alarm，定时开机与语音闹钟互相覆盖；须统一 owner（由 xwebd 接管 alarm 调度）或显式互斥并提示用户 |
| **时间可信度** | RTC 复位（2018-01-01）或设备未对时时，22:15 无意义；须要求 `time(NULL) >= 2020` 且完成网络对时才允许启用 |
| **完全掉电** | 拔市电且电池耗尽时 RTC 掉电，alarm 失效，无法唤醒 |
| **charger 模式副作用** | B0 若区分逻辑不严，插充电器开机会误进完整桌面，改变原厂充电体验 |
| **售后恢复** | 定时开机失败时设备可能停在 charger 模式，需现场按电源键恢复；必须充分真机长稳验证后再开放 UI |

---

## 4. 决策建议

1. **先做方案 A（定时关机指定时间点 + 一次性/每日重复）**：独立、低风险、可复用已验收关机链，直接解决「22:15 关机」诉求。
2. **方案 B 拆为 B0/B1 两阶段**：先单独立项完成 charger 模式引导并通过真机「断电 → 22:15 附近自动开机进桌面」验收，再开放定时开机时间点 UI；在此之前「定时开机」卡保持「未开放 · 待 charger 模式引导验证」。
3. 时间点语义统一为**设备本地时间 HH:MM**，单次/每日重复由 xwebd 权威态统一计算 deadline / wakealarm，launcher 与面板只做展示与命令下发。

---

## 5. 验收清单

### 方案 A（已验收）

- [x] 设定 `22:15` 一次性 / 每日重复：当前 <22:15 取今天、≥22:15 取明天；deadline 落盘 `/var/upgrade/xwebd_persist.conf` 并重启有效；非法 `25:00` 返回 `400 Invalid at`。
- [x] 每日重复：过期重启后由 xwebd 自动重算次日同一 HH:MM；面板与设备设置中心状态一致。
- [x] 相对时长与指定时间点互斥，切换时清理旧 deadline；旧请求仅传 `minutes` 自动转为 `mode=1`。
- [x] 系统时间手动修改 / 网络对时后：launcher 检测到时间跳变 >120s 时通过 `/api/services/toggle` 重算 deadline；`time(NULL) < 2020` 拒绝按绝对时间点调度。
- [x] 到期前 30s dashboard 提示、到期复用 `fx_shutdown_start()` 已由 P1 真机到点断电验证；低电危急关机优先，不破坏 RTC alarm。

### 方案 B（已验收）

- [x] B0 专项：实测发现原厂 `/usr/bin/poweron` 已实现 charger 模式等待 RTC alarm → `touch /tmp/alarm_pending` → manager 挂载 udisk 并拉起完整桌面链；无需改写 manager/charger 引导。另补 `rtc_poweron_boot.sh` 兜底真断电（USB/AC 拔除）后 RTC 唤醒但 alarm 已到期的场景。
- [x] 22:15 类绝对时间点定时开机：xwebd 权威态武装 `/sys/class/rtc/rtc0/wakealarm` + `wken_alarm=1` + 一次性 pending 标记；一次性/每日重复、跨日与未对时保护；面板与设备设置中心同步。
- [x] RTC alarm 互斥说明：与原厂 `libsystime.so` 语音闹钟共用同一路 `/dev/rtc0` alarm，以定时开机设置为准（UI 与面板提示）；完全掉电且电池耗尽时 RTC 掉电无法唤醒。

---

## 6. 方案 A 实施与验收记录（T5.64）

| 层 | 落地内容 |
|---|---|
| xwebd 权威态 | `xwebd_persist.conf` 新增 `timed_shutdown_mode` / `timed_shutdown_at` / `timed_shutdown_repeat`；`/api/services` 返回 `mode/minutes/at/repeat/deadline`；`/api/services/toggle` 接受 `mode=0\|1\|2`（或 `off\|duration\|at`）、`at="HH:MM"` 或 `HHMM`、`repeat=0\|1`；`timed_shutdown_compute_at()` 统一跨日/日历计算，`TSD_TIME_TRUST_EPOCH=1577836800L` 保护未对时 RTC；旧配置无 `mode` 且 `min>0` 自动兼容为 `mode=1` |
| 设备端 UI | 设置中心第三层 `SET_CAT_TSD` 弹窗：模式三选一（关闭/相对时长/指定时间点）、相对时长四档 15/30/45/60、时/分步进器、一次性/每日重复、预览与保存；`settings_back_one_level()` 实现三级→二级→一级逐层返回；一级目录摘要与电源弹窗均按 `g_tsd_mode` 判定并展示 `HH:MM:SS` 精确倒计时 |
| 面板 | `panel/static/app.js` 定时关机控件升级为模式选择 + 分钟下拉 + `<input type="time">` + 一次性/每日重复，`postTimedShutdown()` / `setTimedShutdownMode()` / `setTimedShutdown()` / `setTimedShutdownAt()` 共用 `/api/services/toggle` |

**真机验收**：xwebd API 边界（`mode=2,at="22:15",repeat=0` → `deadline=1798582500`；`25:00` → 400；`mode=1,minutes=30` 互斥；旧 `minutes=15` → `mode=1`）全通过；CI `52481907656` / `52482379920` / `52483164066` / `52483933546` / `52484393337` 全绿；热更后 PID 207 连续、`.launcher_version` 与源码 SHA 一致；真机截图 `T5.64-home.png`（一级目录「定时ON」）、`T5.64-power-daily.png`（`ON 每天 22:15 关机 · 剩余 05:31:26 点按`）、`T5.64-tsd-at.png`（第三层每日 22:15 与预览）。过程踩坑详见 `PITFALLS.md` §4.49。

---

## 7. 方案 B 实施与验收记录（T5.65）

| 层 | 落地内容 |
|---|---|
| xwebd 权威态 | 新增 `timed_poweron_enabled/at/repeat/deadline` 并持久化到 `/var/upgrade/xwebd_persist.conf`；`/api/services` 返回 `power.timed_poweron`；`/api/services/toggle` 的 `timed_poweron` 支持 `enable/disable`、`at="HH:MM"` 或 `HHMM`、`repeat=0|1`；`timed_poweron_arm()` 写 `/sys/class/rtc/rtc0/wakealarm` + `wken_alarm=1` + `/var/upgrade/.rtc_poweron_pending`；`timed_poweron_resync()` 在开机与每 30s 自愈（过期每日重复重算次日、一次性触发后清零、alarm 被覆盖时重武装），并在 `charger 模式且桌面未拉起` 时跳过以免破坏 `poweron` 等待；关闭/到期清空 config 与 pending |
| B0 兜底 | `device/xwebd/scripts/rtc_poweron_boot.sh`（由 `boot_watchdog.sh` 延迟 6s 调用）处理「真断电 → RTC 唤醒进 charger 且 alarm 已到期」的边缘场景；仅补挂 udisk 与拉起 launcher/sair，不启动 base 服务、不触碰原厂 `poweron`；`panel/adb_manager.py` 在 `init_device` 同步该脚本及最新版 `boot_watchdog.sh` |
| 设备端 UI | 电源弹窗「定时开机」卡从「未开放」升级为 `OFF 点按设置开机时间` / `ON 每天 HH:MM 开机 · 点按修改`；新增第三层 `SET_CAT_TSP`（关闭/指定时间点、时/分步进器、一次性/每日重复、预览、保存），`settings_back_one_level()` 纳入三级返回；`settings_led_poll()` 同步权威态并放大 resp 缓冲到 1400B |
| 面板 | `panel/static/app.js` 新增定时开机开关 + `<input type="time">` + 一次性/每日重复 + 保存按钮，共用 `/api/services/toggle` |
| 呼吸灯开机抑制（附带修复） | 用户反馈「呼吸灯已关但开机会亮一段时间」：`boot_watchdog.sh` 在 `led=0` 时开机忙写 `/sys/class/leds/led-power/brightness=0` 覆盖 800000 次（约到 uptime 24s），等 xwebd 在 `mqtt_custom_server` 就绪后下发 `0x2cec enable=0`；xwebd 重试间隔 3s/5s/10s 缩短为 1s/2s/3s |

**真机验收**：

- API：`at="18:03",repeat=0` → `deadline=1798567380`、`wakealarm=1798567380`、`wken_alarm=1`、pending 落盘；`25:00` → `400 Invalid at`；`at="00:01",repeat=1` → 跨日取明天 `00:01`；禁用后 alarm/pending/config 全清。
- **定时开机全链路**：18:00:30 设 `18:03` 一次性开机后 `poweroff -f` → 立即进 charger 模式，dmesg `[U] Alarm time: 2026-12-29 18:03:00`，`poweron` 等待；18:03:00 `[U] [manager]app <poweron> exit`，manager 自动挂载 `/mnt/udisk` 并拉起 `launcher(898) + msg_server(900) + sair(974)`，18:03 桌面正常显示，xwebd 自动清理一次性配置与 pending。
- **呼吸灯**：重启后每 0.3s 采样 `/sys/class/leds/led-power/brightness` 共 67 次（uptime 0–31s），`max=0`、0 次非零闪亮。
- CI：`52495911181`（failed，辅助函数前移导致隐式声明）→ `52496105401`（`dc653b1` 绿）→ `52497954411`（`efb0a3c` 绿，禁用态清理与呼吸灯忙写压制）。
- **真断电 B0 兜底专项（2026-12-29 18:38–18:48）**：设 `18:43` 一次性定时开机（`deadline=1798569780`、`wakealarm` 同步、`wken_alarm=1`、`pending=PENDING=1798569780`）后执行 `poweroff -f`，物理拔除 USB 与电源适配器；`reboot_reason.log` 记 `power_cycle_or_shutdown gap=510s last_uptime=4s last_launcher_pid=0`，18:43:00 alarm 在完全断电期间到期清零。18:47 插回 USB 后 `/proc/cmdline` 含 `androidboot.mode=charger`，dmesg `[4.307784] [U] Alarm time: 2038-1-1 00:00:00.`、`[8.052653] [U] [manager]app <(null)> exit`，`/tmp/alarm_pending` 不存在（原厂 `poweron` 未触发）；`boot_watchdog.sh` 延迟 6s 调 `rtc_poweron_boot.sh`，launcher(274) / sair(278) 分别在开机 10.27s / 11.27s 拉起，`pending` 清除、呼吸灯 0、一次性配置全清零，抓帧 `T5.65-b0-charger-desktop.png` 桌面正常。**实测结论**：USB/AC 全拔时硬件 RTC 不会独立上电，但插回电后 B0 兜底可识别已到期 `pending` 并进入桌面，避免停在充电动画；兜底路径只拉 launcher/sair，base 服务与 loopback 未初始化，故验收后软重启恢复完整服务链（`manager + xwebd + launcher + audio_service + msg_server + wifiNetd + sair`，`/api/services` 全正常）。`rtc_poweron_boot.sh` 后续补充 `.rtc_poweron_boot.log` 落盘日志便于追溯（提交 `1fccba7`）。
- **设备端 UI 逐层点击复验（19:15–19:25）**：用户反馈「定时开机的设置根本无法使用」，定位为 `tsd_btn()` 把第三层按钮热区写死到 `g_tsd_rx`（定时关机数组），而 `settings_tsp_tap()` 读 `g_tsp_rx`，导致「关闭/指定时间点/一次性/每日重复/保存」全部不可点；修复为 `tsd_btn_rx(int *rx, ...)` 并分别传入两套数组（`b6352c8`，CI `52509062459` 绿，热更 `2.3.54-dev.895+c41a80f` PID 205 连续）。逐层真实触摸点击验收：设置中心 → 电源与定时 → 定时开机 → 指定时间点 → 步进 22:15 + 每日重复 → 保存定时开机，二级弹窗显示 `ON 每天 22:15 开机 · 点按修改`，`/api/services`、`wakealarm`、`wken_alarm`、`pending` 同步；再次进入点「关闭」后全部清零。此前仅用 API 武装后截图，未点击按钮，是验收疏漏。
- UI 截图：`T5.65-power-tpo.png`、`T5.65-tsp-at.png`、`T5.65-tpo-desktop.png`、`T5.65-b0-charger-desktop.png`、`T5.65-tsp-fixed-at.png`、`T5.65-tsp-2215-daily.png`、`T5.65-power-tpo-on.png`。
- 过程踩坑与设备疑似死机排查详见 `PITFALLS.md` §4.50。
