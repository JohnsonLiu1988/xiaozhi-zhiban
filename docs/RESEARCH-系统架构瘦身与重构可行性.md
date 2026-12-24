# 系统架构瘦身与推倒重来 · 可行性分析报告

> 日期：2026-12-24　|　基线设备：`launcher 2.3.49` / `sair 4.1.6-dev.538+1f35d24` / `xwebd` 在线
> 分析对象：智伴 1X（GS705B）当前定制系统 vs. 同硬件竞品 `zhiban-ui`、`xiaohua-os` 与上游 `xiaozhi-zhiban-1x`
> 结论先行：**不建议一次性推倒重来；建议先做「分区重排 + 资产外置 + 进程/守护收敛」的架构纠偏（路线 A），可用极低风险把 `/var/upgrade` 从 89% 降到约 17%，并彻底消除部署爆盘。若后续仍需单体化，再按路线 B 分阶段替换。**
>
> **实施状态（2026-12-24）**：路线 **A0 + A1 已落地并真机验收通过**（launcher 2.3.52）——`/var/upgrade` 从 8.99 MB（89%）降至 1.75 MB（17%），可用 8.33 MB，零 `.log` 文件；只读资源与**全量日志**（`xiaozhi.log`/`xwebd.log`/`xwplug.log`/`charge_log.csv`/`manager_wrapper.log`/`health_stub.log` 等）统一迁至 `/mnt/udisk/zhiban/`，保留 `/var/upgrade` 兜底与挂载就绪等待（核对 `/proc/mounts` + 最多 3s）。面板默认无线 IP `192.168.88.116` 启动即连。A2（部署原子化与备份式回退）与 A3（`pure_launcher` 裁撤原厂服务）待后续按观察结果推进。

---

## 1. 结论摘要（TL;DR）

| 问题 | 根因 | 可行性结论 |
|---|---|---|
| `/var/upgrade` 经常爆满（89%→100%） | **不是代码太大，而是分区放错了**：10MB 的 `UPGRADE` 分区承载了全部二进制 + 7.2MB 只读资源 + 日志 + 缓存；同期 57MB 的 `UDISK` 分区使用率 **0%** | ✅ 仅把只读资源外置到 `/mnt/udisk`，即可释放约 **7.2MB**，占用降到 ~17%，一次推送 `sair`+`launcher_new`（1.57MB）无需再清日志/`dd` |
| 进程多、内存紧（57MB  RAM，free 3.5MB） | 原厂 20+ 服务常驻，我方又叠了 `launcher_new` + `sair` + `xwebd` + 插件 + 4 套看门狗脚本 | ✅ 竞品小花 OS 已验证 `pure_launcher`（10KB）可安全断路 6 个原厂空转服务，省 6~8 进程、约 2.6MB RSS |
| 偶发服务丢失 / 面板 502 / 触摸粘滞 | 多套独立状态机与文件协议并存；`boot_watchdog` 紧急回退直接 `rm -f sair xwebd`；VFAT 上原地覆盖运行中可执行文件 | ✅ 收敛为单一回退守护 + 原子部署，可参考小花 OS 的 `MIN_HEADROOM_KB` 与 `.xiaohua-recovery` 备份式回退 |
| 「推倒重来」是否可行 | 技术上可行（小花 OS 即范本），但会重验音频链路、唤醒词、硬件看门狗、面板 `/api/*` 与设备 MCP 契约 | ⚠️ 工作量 3~5 周、回归面大，**不建议一步到位**；推荐 A→B 局部演进 |

---

## 2. 现状盘点（量化基线）

### 2.1 硬件与分区布局

`MemTotal: 57704 kB`，`MemFree: 3552 kB`，`Cached: 16672 kB`。NAND 共 6 个分区：

| 分区 | 挂载点 | 类型 | 容量 | 已用 | 用途 |
|---|---|---|---|---|---|
| `nand0p1` | — | MISC | — | — | 开机 logo / 恢复参数 |
| `nand0p2` | — | RECOVERY | — | — | 恢复系统 |
| `nand0p3` | — | CONFIG | — | — | 原厂配置 |
| `nand0p4` | `/` | squashfs（只读） | — | — | 原厂系统（含 `/usr/bin/*`，含 3.0MB `cctv`） |
| **`nand0p5`** | **`/var/upgrade`** | **vfat** | **10,079 KB (~10MB)** | **8,986 KB (89%)** | **全部自定义二进制、资源、日志、缓存**；同时 bind mount 到 `/usr/bin/launcher` 和 `/usr/bin/manager` |
| **`nand0p6`** | **`/mnt/udisk`** | **vfat** | **57,324 KB (~57MB)** | **6 KB (0%)** | 原厂 U 盘/媒体分区，**几乎完全空闲** |

另有 `/tmp`、`/var`、`/dev/shm` 均为 tmpfs（27,828 KB，重启即失），`/mnt/card` 为易失卡挂载（历史上把背景放这里导致重启丢失，2026-12-22 才迁回 `/var/upgrade/background`）。

> **关键结论**：`/mnt/udisk` 是持久分区（nand0p6），不是 `/mnt/card`。小花 OS / zhiban-ui 都把大资产放在这里。

### 2.2 `/var/upgrade` 占用明细

| 路径 | 大小 | 类别 | 是否可外置到 `/mnt/udisk` |
|---|---:|---|---|
| `data/glyphs.bin` | 1,572 KB | 识字 303 字 200×200 位图 + 拼音 | ✅ 只读 mmap |
| `data/lit_audio.bin` | 2,939 KB | 识字离线 TTS（声母/韵母/整字 MP3） | ✅ 只读 mmap |
| `data/strokes.bin` | 261 KB | 笔顺中心线 + 拼音拆分 | ✅ 只读 mmap |
| `background/bg.bmp` + `bg_dark.bmp` | 750 KB × 2 | 明暗主题全屏背景 | ✅ 只读加载 |
| `background/bg_settings.bmp` + `bg_wifi.bmp` | 188 KB × 2 | 覆盖层背景 | ✅ 只读加载 |
| `background/bg_lit.bmp` + `bg_word.bmp` | 120 KB × 2 | 识字/查词背景 | ✅ 只读加载 |
| `background/ipa_24.bin` | 13 KB | IPA 音标字库 | ✅ 只读加载 |
| `background/theme.txt` | <1 KB | 主题配置 | ✅ 可外置（需启动兜底） |
| `gb2312_16.bin` | 291 KB | 字幕/释义点阵字库 | ✅ 只读加载（clib 路径已有 `/mnt/card/fonts` 优先） |
| `sair` | 959 KB | 语音助手 + MCP | ❌ 须在 PATH 覆盖位置 |
| `launcher_new` | 607 KB | 自研桌面（bind → `/usr/bin/launcher`） | ❌ 须在 `/var/upgrade`（bind mount 源） |
| `xwebd` | 70 KB | 面板 HTTP + 插件网关 | ❌ 须在 PATH 覆盖位置 |
| `xwplug-battery` / `xwplug-files`（根目录 + `plugins/` 各一份） | 19 KB × 2 | 插件，根目录副本为冗余 | ✅ 删根目录副本 |
| `use_limit_exhausted.mp3`、`litic.so`、`manager_patched`、`manager`、`resp`、`poweroff`、`hide_apps.sh` 等 | ~60 KB | 小二进制/脚本 | ❌ 启动链依赖 |
| `*.log` / `*.csv` / `tts_cache/` | ~30 KB 起，持续增长 | 运行时日志与缓存 | ✅ 迁 `/tmp` 或 `/mnt/udisk` |

**可外置只读资源合计 ≈ 7,211 KB（占当前已用 80%）**；外置 + 去重后 `/var/upgrade` 预计降至 **~1.75MB（17%）**，可用 **~8.2MB**。

### 2.3 进程与内存

常驻用户态进程（不含内核线程）约 25 个，RSS 前几位：

| 进程 | RSS | 归属 | 说明 |
|---|---:|---|---|
| `sair_main` | 10,960 KB | 我方 | 语音 + WebSocket + TLS + Opus + MCP + 文件 IPC |
| `launcher` | 2,124 KB | 我方 | 自研桌面（双缓冲 framebuffer + 7 个应用模块） |
| `msg_server` | 1,308 KB | 原厂 | applib 消息总线，**launcher/sair 依赖** |
| `mqtt_handle` | 1,120 KB | 原厂 | 可评估断路 |
| `music_player` | 808 KB | 原厂 | 可评估断路 |
| `smart_player` | 784 KB | 原厂 | 可评估断路 |
| `audio_service` | 704 KB | 原厂 | 音频链路，**须保留** |
| `wifiNetd` / `wpa_supplicant` | 664 / 604 KB | 原厂 | Wi-Fi，**须保留** |
| `olmedia_service` | 552 KB | 原厂 | 可评估断路 |
| `manager` | 540 KB | 原厂 | 进程守护 + 看门狗，**须保留** |
| `mqtt_custom_server` | 492 KB | 原厂 | 可评估断路 |
| `xwebd` ×2 + `xwplug-*` ×3 | 252+252+64×3 KB | 我方 | 面板 HTTP 服务 + 插件 |

潜在可裁原厂空转服务合计 **~3.8MB RSS / 5~6 个进程**。

### 2.4 代码与接口复杂度

| 模块 | 规模 | 关键耦合 |
|---|---:|---|
| `device/launcher-stub/launcher_stub.c` | 6,989 行 / 510 个 static 函数 / 286 KB；另 `dash_assets.h` 2.6MB 静态表 | 编译进 607KB 二进制；直接读 `/var/upgrade/background/*`、`/var/upgrade/data/*`、`gb2312_16.bin`；经 `/tmp/fx_event`、`/tmp/key_activity`、`/tmp/volume_osd`、`/var/upgrade/.display_owner` 与 sair 通信 |
| `device/assistant/src/*.c` | ~13,000 行 / 21 个模块 | 文件 IPC（`api_server.c`：`/tmp/sair_status.json`、`/tmp/sair_config.json`、`/tmp/sair_cmd.json`、`/tmp/sair_diag.json`）+ 15 个 MCP 工具 |
| `device/xwebd/src/*.c` + `plugins/*.c` | ~4,700 行 / 45+ HTTP 路由 | 面板 47 处 `_requires_xwebd`；插件网关动态加载 `/var/upgrade/plugins/xwplug-*` |
| `panel/server.py` 等 | ~4,000 行 Python | 经 xwebd HTTP + 少量 ADB 管理设备 |
| 守护/回退脚本 | 5 套 | `manager` wrapper（S1/S2 bind + 独立计数 + `DISABLE_B`）、`resp`（拉起 launcher）、`boot_watchdog.sh`（3 次短命 `rm -f sair xwebd`）、`watchdog_guard.sh`（写 `/dev/shm/app_running_list` 关软看门狗）、`bl_watch.sh` |

---

## 3. 根因分析：为什么「经常爆满」

### R1. 分区错配（结构性根因）
10MB 的 `UPGRADE` 分区要同时装「可执行的持久代码」与「可任意膨胀的只读资源/缓存」，而 57MB 的 `UDISK` 完全闲置。一次正常部署需要 `launcher_new` 607KB + `sair` 959KB = **1,566KB**，超过 2026-12-24 部署前的 140KB 可用空间，直接造成 `adb push` 截断、FAT 孤儿簇（~4.6MB）、旧 `launcher_new` 被删、紧急回退误删 `xwebd` 导致面板 502。

### R2. 只读资源与小分区强耦合
`data/`（4.77MB）+ `background/`（2.13MB）+ 字库（0.3MB）几乎全部是 mmap/只读加载，却没有按「代码 vs 数据」分离。新增一页背景、一个字库、一个笔顺字，直接吃掉的都是可执行分区的余量。

### R3. 叠层进程与多套守护状态机
保留原厂全部服务的同时叠加我方 3 个进程 + 5 套守护脚本，带来三类历史问题：
- `boot_watchdog.sh` 在连续 3 次短命启动时**直接删除** `sair` / `xwebd`（不是备份），一旦发生即面板失联；
- manager wrapper、`boot_watchdog`、`resp`、`watchdog_guard` 各自维护计数与标记，互相不感知；
- 状态散落在 `/tmp/*` 与 `/var/upgrade/.*` 共 20+ 个点文件，出现过多起竞态（`0x39` 误关会话、顶部触摸状态丢失、HOME 入口冲突）。

### R4. VFAT 部署方式脆弱
`/var/upgrade` 是 VFAT 且 bind mount 到 `/usr/bin/launcher` 与 `/usr/bin/manager`，运行中 `adb push` 覆盖会截断可执行文件；历史只能通过 `dd conv=notrunc` 原地覆盖或杀进程后重写，一旦失败即 FAT 孤儿簇。

### R5. 日志/缓存缺少统一配额与落地位置
`launcher_stub.log`、`xiaozhi.log`、`xwebd.log`、`manager_wrapper.log`、`health_stub.log`、`charge_log.csv`、`rss_watch.csv` 与 `tts_cache/` 全部写在同一 10MB 分区，虽有单点截断逻辑，但没有全局配额，也没有与资源分区隔离。

---

## 4. 竞品架构对照

| 维度 | `xiaozhi-zhiban-1x`（上游基线） | `zhiban-ui`（ZhibanOS） | `xiaohua-os`（小花 OS 8.17） | 当前系统 |
|---|---|---|---|---|
| 桌面策略 | 原厂 launcher | **叠加** `zhiban_ui` + `mp_cli`，不杀原厂 launcher | `xiaohua-ui` 1.65MB，**`pure_launcher` 10KB 断路 6 个原厂服务** | `launcher_new` 607KB bind 替换原厂 launcher |
| 语音 | `sair` + `xwebd` | `sair` + `xwebd` | `sair` 1.67MB（自裁剪），**默认关 xwebd/telnetd** | `sair` 959KB + `xwebd` 70KB + 2 插件 |
| 大资产落点 | 少量 | **168 个离线 MP3、绘本、TTS 缓存 → `/mnt/udisk`** | **唤醒模型 5.87MB、动画 1.8MB、3 个应用 2.2MB×3 → `/mnt/udisk`** | **全部在 `/var/upgrade`** |
| `/var/upgrade` 核心占用 | 约 1MB | 约 2~3MB（4 个二进制） | 约 3.5MB（含 1.8MB `anime_char.anm`） | **8.99MB / 10MB** |
| 调试服务 | telnetd + xwebd 常开 | telnetd + xwebd 常开 | `.enable_telnet` / `.enable_xwebd` 开关文件 | telnetd + xwebd 常开 |
| 回退策略 | 无 | 简单文件覆盖 | **`.xiaohua-recovery` 备份式 mv + 一次性 pending 标记 + 重启**，绝不 `rm` | `boot_watchdog` 直接 `rm -f` |
| 安装安全 | 手动 | `flash_tool.py` 临时文件 + rename | `MIN_HEADROOM_KB=256`、校验 `/dev/nand0p5:vfat` 与 `/dev/nand0p6:vfat`、**禁止原地覆盖运行中 VFAT 文件** | 无空间预检，靠人工清日志 |
| 硬件看门狗兼容 | 原厂 | 不暂停原厂 launcher 以避开 60s 看门狗复位 | `pure_launcher` 注册 applib 消息循环保持心跳 | 保留 manager + applib 心跳 |

### 4.1 小花 OS 的三个可直接借鉴手法

1. **`pure_launcher`（10,764 B）一码多槽**：同一极简 applib 程序复制到 `launcher`、`music_player`、`smart_player`、`olmedia_service`、`mqtt_handle`、`mqtt_custom_server` 六个 PATH 位置，它只注册消息循环、不占屏、不播媒体，让原厂 manager 认为服务都在，同时把约 3.8MB RSS 降到近乎零。**这是不动只读 squashfs 的前提下最干净的进程裁撤方案。**
2. **按分区性质分层**：`/var/upgrade` 只放「必须被 PATH/bind 覆盖的可执行文件 + 极小启动脚本」；`/mnt/udisk` 放所有只读大资源与可选模块；`/dev/shm` 放易失状态。
3. **安全部署与回退**：安装器先 `df -k` 校验两分区余量并预留 256KB，检查运行中进程是否正映射到即将覆盖的 `/var/upgrade` 文件（禁止原地覆盖），回退时用 `mv` 保存到 `.xiaohua-recovery` 而非删除，且以 `pending` 标记保证只重启一次。

### 4.2 zhiban-ui 的可借鉴与不可照搬

- ✅ 借鉴：不破坏原厂启动链与 60s 看门狗；大体积离线音频/缓存一律放 `/mnt/udisk`。
- ❌ 不可照搬：其「叠加桌面」模式比我们的 bind 替换多一个常驻进程且与原厂 UI 争抢 framebuffer/触摸，已在我方早期验证中造成顶部触摸关闭等问题；其 Studio 电脑端依赖也不适合我们的「设备端自包含」目标。

### 4.3 不可直接照搬的部分

- 小花 OS 默认关闭 xwebd：我方面板无线连接、MCP 时间客户端、`/api/time`、`/api/system` 全部依赖 xwebd 8080，关闭会破坏已验收能力，除非先完成面板契约迁移。
- 小花 OS 的唤醒模型在 `/mnt/udisk`：我方 `sair` 使用原厂唤醒链路，未使用独立模型，无需搬运。

---

## 5. 可行性路线设计

### 路线 A：渐进式架构纠偏（推荐，低风险 / 高收益）

**目标**：不改进程职责、不改面板/MCP 契约，只修正「分区布局 + 资源加载 + 部署/回退机制」，并可选裁撤原厂空转服务。

| 阶段 | 动作 | 收益 | 风险 | 验收口径 |
|---|---|---|---|---|
| **A0 空间止血（立即可做）** | ① 删除根目录重复的 `xwplug-battery`/`xwplug-files`（19KB）；② CI 停止打包已删除的 `gb2312_24.bin`；③ 日志统一写入 `/tmp` 或 `/mnt/udisk/logs/`，`tts_cache/` 迁 `/mnt/udisk/tts_cache/` | ~0.1MB + 杜绝日志再涨 | 极低 | 重启后日志/缓存正常，面板 `/api/logs` 路径同步 |
| **A1 资源外置（核心，收益最大）** | ① `BG_DIR` 改为 `/mnt/udisk/zhiban/background`（保留 `/var/upgrade/background` 兜底读取）；② `LIT_DATA_PATH`/`LIT_STROKES_PATH`/`LIT_AUDIO_PATH` 改为 `/mnt/udisk/zhiban/data/`（保留旧路径兜底）；③ `gb2312_16.bin`、`ipa_24.bin` 同规则；④ 启动时若 udisk 缺失则从 `/var/upgrade` 回退并记录日志 | **释放 ~7.2MB**，占用 89% → ~17% | 低；须处理 USB LUN 模式下 udisk 被 PC 占用/卸载 | 明暗主题、识字/查词/音标/屏保在真机全部正常；拔掉 USB 数据线后重启仍正常 |
| **A2 部署与回退机制加固** | ① 借鉴小花 OS 安装器：`verify_launcher_artifact.sh` 增加 `/var/upgrade` 余量预检（≥1.8MB）与 udisk 资产校验；② 部署脚本改为「停进程 → 临时文件 → rename」，禁止 `dd conv=notrunc` 与运行中直接 push；③ `boot_watchdog.sh` 紧急回退改为 `mv` 到 `/var/upgrade/.recovery/` 而非 `rm -f` | 彻底消除爆盘与误删 xwebd | 低 | 模拟连续短命启动 3 次，确认 sair/xwebd 被备份而非删除，面板 8080 不中断 |
| **A3 原厂空转服务裁撤（可选）** | 参照 `pure_launcher`，用 10KB 空转程序替换 5~6 个原厂服务 PATH 槽位；先逐一验证 `applib` 消息总线与音频链路依赖 | 省 5~6 进程、~3.8MB RSS | 中；需逐项验证原厂 manager 软看门狗与 `msg_server` 依赖 | 连续 2h 无异常重启，唤醒/播放/音量/触摸/Wi-Fi 全正常 |
| **A4 静态资产瘦身（可选）** | `bg*.bmp` 转 RLE/PNG 解码或按 800×480 RGB565 直存（6 张 BMP 2.13MB → 约 1.5MB）；`dash_assets.h` 中重复图标槽去重；`lit_audio.bin` MP3 帧率/码率评估 | 再省 0.5~1MB（主要在 udisk） | 中；影响解码路径 | 视觉/音质无回退 |

**A1 完成后单次部署空间测算**：`/var/upgrade` 已用 ≈ 1.75MB，可用 ≈ 8.2MB > `sair` 959KB + `launcher_new` 607KB = 1.57MB，**可常规 `adb push` 一次成功，无需临时清理**。

### 路线 B：推倒重来 / 单体化（高风险 / 最大收益）

**目标架构（参照小花 OS + 我方能力集）**：

```
/var/upgrade  (~1.5MB，仅可执行与启动脚本)
  ├── zhiban_core      # 单进程：framebuffer UI + 触摸 + 7 个应用 + 时间/NTP + 语音 HUD
  ├── sair             # 仅保留语音/唤醒/WebSocket/MCP（可裁剪 xwebd 依赖）
  ├── pure_launcher    # 10KB，断路 6 个原厂空转服务
  ├── test.sh / boot_watchdog.sh / .recovery
/mnt/udisk/zhiban  (~7.2MB，只读资产)
  ├── background/  data/  fonts/  tts_cache/  logs/
/tmp (tmpfs)
  ├── 状态文件与进程间 IPC（重启即清，无残留竞态）
面板
  ├── 方案 B1：保留 xwebd（仅 70KB，改动最小）
  └── 方案 B2：取消 xwebd，面板改走 sair 文件 IPC + 极简 HTTP（需迁移 47 处 _requires_xwebd）
```

**收益**：`/var/upgrade` < 2MB（20%）、常驻用户进程减少 6~8 个、内存释放 ~3~4MB、状态协议收敛为单一入口、无历史脚本包袱。

**代价与风险**：
1. `launcher_stub.c` 6989 行与 `sair` 13000 行功能高度定制（WiFi 设置、笔顺/自然拼读、查词、TTS、时间/MCP、触摸帧聚合、音量 OSD、屏保、唤醒 HUD），重写并追平全部 34 轮迭代约需 **3~5 周**；
2. 硬件看门狗（60s）与 `applib` 消息总线是原厂黑盒，进程模型大改容易触发复位；
3. `sair` 音频链路（AEC/唤醒/opus/TLS）与面板 `/api/*`、设备 MCP 15 个工具均需全量回归；
4. 拆机 RTC 复位自愈、网络对时、MCP 时间接口为刚验收项，不可破坏。

### 路线对比矩阵

| 维度 | 路线 A（渐进纠偏） | 路线 B（推倒重来） | 推荐组合 A→B局部 |
|---|---|---|---|
| 释放 `/var/upgrade` | **~7.2MB（89%→17%）** | ~8MB（89%→10%） | ✅ 同上 |
| 进程/内存收益 | 0 ~ 3.8MB（A3 可选） | 6~8 进程 / 3~4MB | ✅ A3 单列验证后启用 |
| 改动文件数 | 3~5 个（路径宏 + 部署脚本 + CI） | 20+ 个，含面板协议 | ✅ 最小 |
| 回归范围 | 主题/识字/查词/音标 + 部署 | 全功能含音频/唤醒/面板/MCP | ✅ 可控 |
| 实施周期 | 1~2 天 | 3~5 周 | ✅ 先 1~2 天止血 |
| 回退成本 | 极低（保留旧路径兜底） | 高（需整包回滚） | ✅ 低 |
| 解决「经常爆满」 | ✅ **完全解决** | ✅ 完全解决 | ✅ |

---

## 6. 关键风险与红线

| 风险 | 说明 | 规避措施 |
|---|---|---|
| **VFAT 运行中覆盖** | `/var/upgrade` 同时 bind 到 `/usr/bin/launcher` 与 `/usr/bin/manager`；运行中 push 会截断可执行文件并产生孤儿簇 | 停进程 → 写临时文件 → `mv`/`rename`；部署前预检余量；参考小花 OS 禁止覆盖运行中映射文件 |
| **`/mnt/udisk` 持久性与 USB LUN** | `xwebd_persist.conf` 中 `usb_lun=1`，PC 可能挂载 U 盘分区；若 udisk 未挂载，外置资源会读不到 | 启动时检查 `mountpoint -q /mnt/udisk`；资源加载失败回退 `/var/upgrade`（或保留一份最小字库）；面板提示 USB LUN 与资源分区的关系 |
| **原厂 60s 软/硬看门狗** | `manager` 通过 `/dev/shm/app_running_list` 监控进程；无心跳即重启 | 裁撤任何原厂服务前先核对 `applib`/`msg_server` 依赖；用 `pure_launcher` 保持注册而非直接 kill |
| **紧急回退误删** | 现 `boot_watchdog.sh` 3 次短命即 `rm -f sair xwebd`，已造成一次面板 502 | 改为 `mv` 到 `.recovery/` + 单次 `pending` 标记，参照小花 OS |
| **面板与 MCP 契约** | 面板 47 处 `_requires_xwebd`；本地 MCP stdio server 经 `/api/time` 访问；设备 MCP 15 工具在 `sair` 内 | 路线 A 不动契约；路线 B 若取消 xwebd，须先做契约兼容层并全量验收 |
| **拆机 RTC 复位自愈** | 刚验收的 `time(NULL) < 2020` 自动对时 + `hwclock -w` 二次补写 | 重构时保留时间模块与 MCP `self.get_time/sync_time/set_time` 回归用例 |

---

## 7. 决策建议与下一步

1. **立即执行路线 A0 + A1**（1~2 天）：把 `data/`、`background/`、字库、`tts_cache/`、日志迁到 `/mnt/udisk/zhiban/`，保留旧路径兜底。这一项就解决「磁盘经常爆满」的全部症状，且不动任何进程与接口契约。
2. **随后执行 A2**（半天）：部署预检 + 原子替换 + 备份式回退，消除部署事故与误删 xwebd。
3. **观察 1~2 周稳定后再评估 A3**：用 `pure_launcher` 裁撤原厂空转服务，逐项验证音频/唤醒/看门狗。
4. **暂不启动路线 B**：当前功能集（自研桌面 7 个应用 + 语音 MCP + 面板）已稳定，推倒重来的收益（额外 ~8MB 在 udisk 上并不稀缺）不足以覆盖 3~5 周回归风险。若未来需要把桌面与语音合并成单进程、彻底摆脱原厂 `applib`，再单独立项。

> 一句话总结：**当前问题不是「系统写得太臃肿」，而是「把数据放进了只有 10MB 的代码分区，旁边 57MB 的持久分区空着」；先纠错分区职责，再谈重写。**

---

## 附：证据来源

- 设备实测：`df -k /var/upgrade /mnt/udisk`、`du -sk /var/upgrade/*`、`/proc/meminfo`、`/sys/block/nand0/uevent`、`ps -w`、`/proc/*/status` VmRSS（2026-12-24 16:28）
- 设备启动链：`/etc/init.d/rcS`、`/var/upgrade/test.sh`、`/var/upgrade/manager`、`/var/upgrade/boot_watchdog.sh`、`/var/upgrade/watchdog_guard.sh`、`/var/upgrade/resp`
- 竞品源码：`/Users/johnson/Documents/zhiban/zhiban-ui/`（README、`flash_tool.py`）、`/Users/johnson/Documents/zhiban/xiaohua-os-8.17.0-gs705b-public/`（`manifest.json`、`install.py`、`payload/upgrade/test.sh`、`boot_watchdog.sh`、`pure_launcher`）、`/Users/johnson/Documents/zhiban/xiaozhi-zhiban-1x/`
- 本仓：`device/launcher-stub/launcher_stub.c`、`device/assistant/src/api_server.c`、`device/xwebd/src/xwebd.c`、`panel/server.py`、`.github/workflows/build-sync.yml`
- 历史踩坑：`docs/PITFALLS.md` §4.19 / §4.20（误删 xwebd、VFAT 孤儿簇与部署爆盘）
