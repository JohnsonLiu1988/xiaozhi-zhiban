# 文档索引

> 建立日期：2026-12-22　｜　用途：一页看清所有文档的分类、状态与用途，避免遗漏或重复踩坑。
> 设备当前版本：**launcher 2.3.54-dev.901+8ea9054 / sair 4.1.6-dev / xwebd 1.6.0-dev.886+efb0a3c**（详见 `PITFALLS.md` §4.45/§4.46/§4.49/§4.50/§4.51）。

---

## 快速入口（任务前必读）

| 文档 | 何时读 |
|---|---|
| [PITFALLS.md](PITFALLS.md) | **每次动手改代码/部署前**——只记实测验证过的坑，能省掉重复踩坑 |
| [LAUNCHER_REPLACE_TODO.md](LAUNCHER_REPLACE_TODO.md) | 想知道还剩什么任务、优先级、验收标准 |
| [1X-外观与按键功能速查.md](1X-外观与按键功能速查.md) | 做 UI / 按键 / 交互时的第一查阅文档 |

---

## 一、总纲与规划

| 文档 | 日期 | 状态 | 一句话摘要 |
|---|---|---|---|
| [LAUNCHER_REPLACE_PLAN.md](LAUNCHER_REPLACE_PLAN.md) | 12-20 | 📐 技术方案（基线） | 替换原生 launcher 的总体技术方案，含 §12 四项已定案决策 |
| [LAUNCHER_REPLACE_TODO.md](LAUNCHER_REPLACE_TODO.md) | 12-22 更新 | 🔨 持续更新 | 逐项 TODO：T0–T5 全系列，含优先级/依赖/交付物/验收标准；当前剩 T5.2/T5.5/T5.9 |
| [baseline-memory.txt](baseline-memory.txt) | 12-20 | 📌 基线数据 | 替换前设备基线记录（内存/进程/功能） |

## 二、踩坑与复盘

| 文档 | 日期 | 状态 | 一句话摘要 |
|---|---|---|---|
| [PITFALLS.md](PITFALLS.md) | 12-29 更新 | 🔨 持续追加 | 实测坑集：键码、applib 失效、构建、部署、回退、音效、电源链、低电保护/定时关机（§4.45）、charger 模式（§4.46）、方案 A（§4.49）、方案 B/呼吸灯瞬闪（§4.50）与定时设置步进延时优化（§4.51） |
| [BUGFIX-待机唤醒黑屏-20261221.md](BUGFIX-待机唤醒黑屏-20261221.md) | 12-21 | ✅ 已修复验证 | 待机唤醒后永久黑屏的复盘（背光归属问题，commit 443d8b7） |
| [BUGFIX-charger模式启动阻塞定时开机-20261229.md](BUGFIX-charger模式启动阻塞定时开机-20261229.md) | 12-29 | ✅ 已由原厂 poweron 链路解决（认知见 §4.50） | RTC alarm 断电唤醒进入 `androidboot.mode=charger` 的证据链；后续发现原厂 `poweron` 等待未来 alarm 后自动拉起桌面，另补 `rtc_poweron_boot.sh` 真断电兜底 |

## 三、设计文档（竞品分析 + 详细设计 + TODO）

| 文档 | 日期 | 状态 | 一句话摘要 |
|---|---|---|---|
| [DESIGN-设备端WiFi设置.md](DESIGN-设备端WiFi设置.md) | 12-22 | ✅ **已实施（1.4.1）** | 设备端自包含 WiFi 扫描/密码/切换/隐藏网络/回滚，P1–P6 全通过 |
| [DESIGN-设置中心与Dashboard改版.md](DESIGN-设置中心与Dashboard改版.md) | 12-24 | ✅ **已实施（2.3.49）** | 长按 HOME 设置中心 + Dashboard 四卡/日期放大/春节与寒暑假倒计时 + 主题切换 + 实时图标 + 入口收敛 + 热区外扩 + 日期时间设置/网络对时 |
| [DESIGN-查单词与读音应用.md](DESIGN-查单词与读音应用.md) | 12-23 | ✅ **已完成（P1–P9）** | T5.12 dashboard 查词图标 + 语音查词（查完结束会话）+ 换词键盘 + 全屏热区扩大；24px IPA/字幕字库；回归 15/15（1.9.9） |
| [DESIGN-识字应用.md](DESIGN-识字应用.md) | 12-23 | ✅ **已完成（P1–P4）** | T5.5 stub 自绘识字应用，复用 `glyphs.bin` 303 汉字 200×200 楷体 + 带声调拼音；CTIL 格式规范与验收（2.0.1） |
| [DESIGN-设置中心层级重构.md](DESIGN-设置中心层级重构.md) | 12-29 | ✅ **已实施（2.3.54-dev.862+2cda916）** | T5.63 一级分类（2×3 网格，电源与网络/灯光平级）+ 二级模态弹窗 + 单一 `g_settings_cat` 状态机；方案 A 的前置重构 |
| [DESIGN-定时开关机指定时间点评估.md](DESIGN-定时开关机指定时间点评估.md) | 12-29 | ✅ 方案 A + 方案 B 均已实施（2.3.54-dev.901+8ea9054 / xwebd 1.6.0-dev.886+efb0a3c） | 22:15 类绝对时间点关机与开机：xwebd 权威态 + RTC alarm 武装 + 第三层弹窗 + 面板同步，原厂 `poweron` 链路、B0 兜底与设备端 UI 逐层点击均已真机验收 |

## 四、调研资料

| 文档 | 日期 | 状态 | 一句话摘要 |
|---|---|---|---|
| [RESEARCH-开关机链与开源参考项目逆向.md](RESEARCH-开关机链与开源参考项目逆向.md) | 12-29 更新 | 📐 调研完成 | 开关机链 + zhiban-ui / xiaohua-os 逆向，§9.5 为 P0 低电保护/P1 定时关机/P2 定时开机优先级方案与 charger 阻塞结论 |
| [RESEARCH-WiFi设置与表情交互规划.md](RESEARCH-WiFi设置与表情交互规划.md) | 12-22 | 📐 调研完成 | 原生 WiFi 固件 + 表情 SWF 资产调研（WiFi 已转 DESIGN，表情转 T5.9） |
| [RESEARCH-系统架构瘦身与重构可行性.md](RESEARCH-系统架构瘦身与重构可行性.md) | 12-24 | 📐 调研完成 | 分区错配根因量化、zhiban-ui / 小花 OS 对照、路线 A（渐进纠偏）与路线 B（推倒重来）可行性评估 |

## 五、运维记录

| 文档 | 日期 | 状态 | 一句话摘要 |
|---|---|---|---|
| [DEVICE-CLEANUP-var-upgrade-20261222.md](DEVICE-CLEANUP-var-upgrade-20261222.md) | 12-22 | ✅ 已执行验证 | `/var/upgrade` 从 87% 清到 52%：备份/清单/保留项/重启验证/恢复方法 |

---

## 截图归档（[docs/screenshots/](screenshots/)）

| 截图 | 对应功能 |
|---|---|
| `T4.4-launcher-card.png` / `T4.4-panel-full.png` | T4.4 launcher 卡片与面板全屏 |
| `T5.7-voice-hud-listening.png` / `T5.7-voice-hud-after.png` | T5.7 语音声波 HUD |
| `T5.8-boot-animation.png` / `T5.8-shutdown-banner.png` | T5.8 开机动画 / 关机横幅 |
| `S5-theme-graphite-dashboard.png` / `S5-theme-paper-dashboard.png` | S5 石墨 / 纸白主题四卡 |
| `S5-dynamic-icons-dashboard.png` / `S5-settings-clean-topbar.png` | S5.1 实时图标 / 精简顶栏 |
| `S5-dashboard-countdown.png` | S6 日期放大 + 春节/上海寒暑假倒计时布局（1.9.7） |
| `S5-wifi-subpage-graphite.png` | S5 WiFi 子页 |
| `T5.12-dashboard-word-icon.png` / `T5.12-subtitle-mixed-font.png` | dashboard 查单词应用图标 / 24px 中英混排字幕 |
| `T5.12-word-card.png` / `T5.12-word-input.png` | 查词结果卡（语音+换词+音标+释义+美英音）/ 换词软键盘输入页 |
| `T5.12-voice-word-wait.png` / `T5.12-voice-word-result.png` | 语音查词等待态 / 中文「你好」→ `hello` 结果卡 |
| `T5.12-settings-hotspots.png` | 扩大热区后的设置中心（无查词入口） |
| `T5.5-dashboard-lit-icon.png` / `T5.5-lit-tian.png` / `T5.5-lit-paper.png` | 识字应用入口 / 「天 tiān」石墨 / 纸白主题 |
| `T5.34-settings-clock-card.png` / `T5.34-time-page-light.png` / `T5.34-time-page-dark.png` / `T5.34-time-synced.png` | T5.34 设置页「日期与时间」卡 / 明暗主题时间设置子页 / 网络对时结果 |
| `T5.35-dashboard-udisk.png` / `T5.35-dashboard-dark-udisk.png` / `T5.35-settings-udisk.png` / `T5.35-settings-dark-udisk.png` / `T5.35-time-udisk.png` / `T5.35-lit-udisk.png` / `T5.35-word-result-udisk.png` | T5.35 资源外置到 `/mnt/udisk/zhiban` 后明暗 dashboard、设置页、时间子页、识字与查词音标真机验收 |
| `T5.36-dashboard-logs-udisk.png` | T5.36 全量日志外置与面板自动无线连接后 dashboard 真机验收 |
| `T5.59-dash-wifi-aa.png` | T5.59 dashboard WiFi 图标 4×4 子像素抗锯齿 |
| `T5.60-power-lowbat-guard.png` / `T5.61-power-timed-shutdown.png` / `T5.61-dash-countdown.png` | T5.60/T5.61 电源与定时子页低电保护、定时关机档位与 dashboard 到期前提示条 |
| `T5.62-settings-power-hierarchy.png` / `T5.62-power-subpage-hierarchy.png` | T5.62 设置页「电源与定时」内容入口与次级「返回」层级区分及子页验收 |
| `T5.63-settings-home.png` / `T5.63-{power,display,lightvoice,network,time,about}.png` / `T5.63-back-by-mask.png` / `T5.63-power-final.png` | T5.63 一级 6 分类目录、六类二级弹窗、遮罩返回与最终弹窗视觉验收 |
| `T5.64-home.png` / `T5.64-power-daily.png` / `T5.64-tsd-at.png` / `T5.64-tsd-back-to-power.png` | T5.64 指定时间点定时关机：一级目录「定时ON」、电源弹窗每日 22:15 精确倒计时、第三层时间点设置与逐级返回 |
| `T5.65-power-tpo.png` / `T5.65-tsp-at.png` / `T5.65-tpo-desktop.png` / `T5.65-b0-charger-desktop.png` / `T5.65-tsp-fixed-at.png` / `T5.65-tsp-2215-daily.png` / `T5.65-power-tpo-on.png` | T5.65 指定时间点定时开机：电源弹窗「定时开机」卡、第三层时间点设置、18:03 到点自动开机桌面、真断电 B0 兜底桌面，以及热区修复后逐层点击保存 22:15 每日重复的验收截图 |
| [`design-src/`](screenshots/design-src/) | 设计稿源文件 `.miora`（非截图，供对照） |

---

## 归档约定

- **命名**：`DESIGN-` 设计方案、`RESEARCH-` 调研资料、`BUGFIX-` 复盘、`DEVICE-` 运维记录、`INDEX` 本索引。
- **状态标记**：📐 调研/设计中 · 🔨 进行中/持续更新 · ✅ 已完成 · ⏸ 暂缓。
- **新增文档**：写完后在本文对应分类补一行，并更新顶部设备版本。
- **过期状态**：设计文档实施完成后，把头部「状态：设计定案，待实施」改为「✅ 已实施（版本号）」。
