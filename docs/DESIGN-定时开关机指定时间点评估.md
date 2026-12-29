# 设计评估：定时关机 / 开机支持指定时间点（如 22:15）

- **日期**：2026-12-29
- **状态**：📐 评估完成，待确认实施范围
- **关联**：`PITFALLS.md` §4.45 / §4.46 / §4.47、`BUGFIX-charger模式启动阻塞定时开机-20261229.md`、`RESEARCH-开关机链与开源参考项目逆向.md` §9.5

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

## 3. 方案 B：定时开机支持指定时间点（需先解 charger 模式，中高风险）

### 3.1 前置阻塞（B0，必须先做）

实测已确认：断电后 RTC alarm 能唤醒上电，但 bootloader 以 `androidboot.mode=charger` 启动，原厂 `manager` 不挂 `/mnt/udisk`、不拉起 launcher/sair。**不做 B0，22:15 定时开机只会进入充电动画，无法进入桌面。**

B0 需在 `/var/upgrade/test.sh` 或 `boot_watchdog.sh` 增加 charger 模式引导：
1. 用一次性标记（如 `/var/upgrade/.rtc_poweron_pending`）+ `wakealarm` 到期状态区分「RTC 唤醒」与「插充电器开机」，避免普通充电误启动桌面；
2. 挂载 `/dev/nand0p6` 到 `/mnt/udisk`（`vfat,utf8`），确认 `LD_LIBRARY_PATH` 含 `/var/upgrade:/mnt/udisk`；
3. 按正常启动链拉起 `launcher` 与 `sair`，真机验证 fb / applib / 音频可用；
4. 成功后清标记与 alarm，失败不反复重启；详见 `BUGFIX-charger模式启动阻塞定时开机-20261229.md` §6。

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

## 5. 验收清单（若实施）

- [ ] 设定 `22:15` 一次性关机：当前 <22:15 显示今天，≥22:15 显示明天；deadline 落盘正确；重启 Still 有效；到期前 30s 提示；到点关机。
- [ ] 每日重复：触发后自动重算次日同一时间；面板与设备设置中心状态一致。
- [ ] 相对时长与指定时间点互斥，切换时清理旧 deadline。
- [ ] 系统时间手动修改 / 网络对时后 deadline 重算正确。
- [ ] 低电危急关机优先于定时关机，且不破坏 RTC alarm（若已启用定时开机）。
- [ ] B0 专项：RTC 唤醒进入 charger 模式后自动挂载 udisk、拉起 launcher/sair；插充电器开机不被误引导；唤醒失败可按键恢复。
