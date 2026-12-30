# Changelog

本项目按 [SemVer](https://semver.org/lang/zh-CN/) 管理版本，条目由 `scripts/release.sh` 自动生成，最新版本在最上方。

> `assistant v4.1.5` 与 `xwebd v1.6.0` 之前的历史版本请查阅 git 提交记录。

## launcher v2.4.0 (2026-12-30)

- feat(settings): 设置中心层级重构——一级 2×3 分类目录 + 二级模态弹窗 + 单一 `g_settings_cat` 状态机，电源与网络/灯光平级，支持逐层返回
- feat(power): 设备端低电保护开关、定时关机与定时开机第三层弹窗（指定时间点 HH:MM、时/分步进、一次性/每日重复、实时预览、保存/关闭），与 xwebd 权威态和面板三端同步
- feat(font): 18×20 抗锯齿中文点阵字库统一设置页与识字页次要中文；识字田字格 200px 4× 超采样、字库表 26×26 同源楷体字形；查词大字/IPA 8× 超采样、释义扩至 3 行补省略号
- feat(dash): dashboard WiFi 图标 2px 抗锯齿弧线与断连橙红斜杠；休眠面板大时钟 60×85 原生字形 1:1 直绘
- fix(power): 修复定时开机第三层按钮热区错写导致无法设置（拆出 `tsd_btn_rx()` 参数化热区数组）
- fix(settings): 一级目录定时摘要按 `g_tsd_mode != 0` 判定；倒计时与第三层预览统一按秒计算，消除单位混算与分钟级跳变
- fix(wifi): WiFi 覆盖层使用独立激活标志隔离设置中心状态机
- perf(settings): `settings_dim_region()` RGB565 查表 + 第三层整帧底图缓存（复用可见页），时/分步进重绘 647–775ms → 45–74ms，进入第三层 581ms → 126–136ms

## assistant v4.1.7 (2026-12-30)

- chore(release): 版本对齐维护发布 v4.1.7；`device/assistant/` 源码自 v4.1.6 起无功能或缺陷变更，sair 二进制能力与 4.1.6 一致

## xwebd v1.7.0 (2026-12-30)

- feat(power): P0 低电保护两级预警/自动关机与权威态同步（20%/3.55V 预警、5%/3.35V 危急关机，`power.low_bat_guard`）
- feat(power): P1 定时关机（相对时长 + 指定时间点 HH:MM、一次性/每日重复、跨日 deadline 与未对时保护）
- feat(power): 方案 B 定时开机指定时间点（`/api/services` 返回 `power.timed_poweron`，统一武装 RTC wakealarm / `wken_alarm` / pending，开机与周期自愈）
- feat(boot): `boot_watchdog.sh` 重启原因落盘、SUnreclaim 采样、呼吸灯开机忙写压制与 B0 兜底触发；`rtc_poweron_boot.sh` 真断电已到期兜底与 `.rtc_poweron_boot.log` 追溯
- feat(deploy): `init_device()` 每次同步最新版启动脚本，避免旧设备残留过期脚本
- fix(power): 禁用定时开机与一次性到期后清零 at/repeat/deadline、alarm 与 pending，消除禁用态残留
- fix(led): 呼吸灯恢复重试间隔缩至 1s/2s/3s，配合纯 shell 忙写压制原厂开机约 10s 误亮（67 次采样 max=0）
- fix(power): 辅助函数顺序调整消除 CI 隐式声明/static 冲突；关机前清理 udisk 日志句柄并 umount
- docs(power): 归档方案 A/B、B0 真断电兜底与 T5.66 性能修复的验收记录（PITFALLS §4.45–§4.51、DESIGN §7）

## assistant v4.1.6 (2026-12-17)

- fix:  "asr_engine_init失败" (1d6ab0f)
- feat: auto committed (c708cb4)
- feat: auto committed (dc572db)

