# 智伴 1X（GS705B）替换原生 launcher 技术方案

> 调研日期：2026-12-20
> 目标仓库：`https://github.com/tojoevan/xiaozhi-zhiban-1x`（下称"1x fork"）
> 本地项目：`xiaozhi-zhiban`（JohnsonLiu1988 fork，develop/dev 分支）
> 结论先行：**建议采用「manager wrapper + mount --bind 注入 + 自研 launcher stub」的 B 方案**。1x fork 已经用 46 轮实机迭代把这条路走通并开源（`device/launcher-stub/` + `docs/launcher-replace-plan.md`），我们不需要从零逆向，直接移植+适配即可。核心收益：整机可用内存从 ~1MB 提升到 ~8–9MB（+15%），且语音/面板/电台链路不依赖 launcher 存活。

---

## 0. TL;DR（给决策者）

| 问题 | 结论 |
|------|------|
| 要不要换？ | 值得。原厂 launcher 实测 RSS 6896kB / PSS 6033kB（1x fork 另测 10.2/9.34MB，采样时点不同），VmPeak 高达 38948kB；只为显示时钟/表情/字幕，替换收益仍明确（基线详见 `docs/baseline-memory.txt`）。 |
| 换成什么？ | 一个几百 KB 的 C 程序（stub），注册进 applib 框架、常驻、自绘 framebuffer UI。 |
| 怎么注入？ | 不改只读 rootfs。利用 rcS 里 `PATH=/var/upgrade:$PATH`，在 `/var/upgrade/manager` 放 shell wrapper，`mount --bind` 覆盖 `/usr/bin/launcher`，再 exec 真 manager。 |
| 会不会变砖？ | 有四层兜底（零侵入 / 3 次短命启动自动回退 / DISABLE_B 手动开关 / 串口）。已经实机验证。 |
| 要不要重新逆向？ | 不用。系统交互点（rcS 顺序、manager 补丁点、applib 协议、fb 刷新链、mq 消息格式、音量档位）已全部逆向清楚，见 §2。 |
| 最大风险 | 屏幕功能退化：原厂开机/关机动画、设备端 WiFi 设置、系统弹窗会丢失，需接受由面板/xwebd 接管。 |
| 落地工作量 | 移植适配为主，1~2 周可完成 S0→S2 灰度；UI 精细化按面板需求迭代。 |
| 待拍板事项 | **2026-12-20 已全部定案**：接受屏幕退化 / 待机分层 / 远程构建 / 唤醒不重复做，见 §12。 |

---

## 1. 项目认知（读完文档后的理解）

### 1.1 本地项目定位

本项目是智伴教育机器人 1X（GS705B）的**开源语音助手替代方案**，只替换原生 `sair` 进程，其余原生进程链（manager / launcher / audio_service / msg_server / music_player / wifiNetd）保持不变。

- **三模块**：`assistant`(sair, C) + `xwebd`(C) + `panel`(Python)。sair 与 xwebd 通过 `/tmp/*.json` 文件 IPC，xwebd 与 panel 通过 HTTP API。
- **硬件**：Actions OWL (Cortex-A5 四核 900MHz)，56MB RAM，9.8MB 可写分区 `/var/upgrade`（vfat），uClibc 0.9.33.2，Linux 3.10.52，soft-float ABI。
- **原生进程树**（关键）：
  ```
  init(PID 1) → manager(PID 140) → launcher / audio_service / msg_server / sair / smart_player / music_player / wifiNetd ...
  ```
  `manager` 是主控，负责拉起并监管所有子进程；**子进程被信号异常退出时 manager 会 reboot 整机**——这是替换 launcher 的最大约束。

### 1.2 为什么研究 1x fork

本地仓库 `origin` 是 `JohnsonLiu1988/xiaozhi-zhiban`，而 1x fork (`tojoevan/xiaozhi-zhiban-1x`) 是**同源项目的另一个活跃分支**，其 `main` 分支 = 上游 develop + 本仓库工具，额外做了三件我们关心的事：

1. **launcher 替换**（`device/launcher-stub/` + `docs/launcher-replace-plan.md`）：完整 B 方案 + 46 轮实机迭代记录（从"注册+保活"到时钟/字幕/背景图/主题/屏保/待机/音量 OSD/内存水位监控）。
2. **唤醒修复**（`tools/wakeup-fix/`）：思必驰 DUI 云端授权关停导致 `libsair_asr.so` 的 `asr_engine_init` 在 `pre_auth` 失败返回 NULL，patch `0x2270` 的 `bne`→NOP + 恢复 `/tmp/saveprofile.txt` 解决。**注意：这与 launcher 替换是两个独立问题，不要混淆。**
3. **内存分析**（`docs/memory-analysis.md`）：证明 launcher 替换可省 8–9MB，且 sair 的 10MB 里 6.9MB 是厂商闭源 ASR 引擎固定成本（不可压）。

### 1.3 关键差异：字幕协议已经是兼容的

本地 `device/assistant/src/main.c` 的 `sair_subtitle_push()` 已经是：

```c
*(int *)buf = 0x233;          // 消息 ID
*(int *)(buf + 4) = 5;        // 事件 5 = 字幕文本
memcpy(buf + 8, text, ...);   // +8 = UTF-8 文本
send_async_msg("launcher", buf);
```

而 1x fork 的 launcher stub `handle_msg()` 正好解析 `0x233 + 5 + 文本`（以及 `0x231` 清屏）。**这意味着：sair 侧几乎不用改，字幕就能显示到自研 stub 上。** 这是本次方案能低风险落地的最重要前提。

> 补充：本地 README 写的是 0x23A 字幕推送，但代码已演进到 0x233（wiki.so `_play_flash` 分支），文档滞后于代码。以代码为准。

---

## 2. 逆向已获取的系统交互（本方案的技术地基）

这些是 1x fork 通过反汇编 `/usr/bin/manager`、`libapplib.so`、`libswcomposer.so`、`libgui.so` 得到的定论，我们直接复用，无需重复逆向。

### 2.1 启动注入点

| 项 | 逆向结论 |
|----|---------|
| rcS 关键行 | `/etc/init.d/rcS` 第 44–45 行 `export LD_LIBRARY_PATH=/var/upgrade`、`export PATH=/var/upgrade:$PATH`；第 68/74 行 `manager &>/dev/ttyprintk &`；第 77 行 `/etc/test.sh &` |
| 注入原理 | `PATH` 中 `/var/upgrade` 优先 → 在 `/var/upgrade/manager` 放同名 wrapper，rcS 先执行它 |
| bind 可行性 | busybox `mount --bind` 实测可用，**只读目标也能 bind**；`mount --bind /var/upgrade/launcher_new /usr/bin/launcher` |

### 2.2 manager 的 reboot 分支（替换 launcher 的核心约束）

| 项 | 逆向结论 |
|----|---------|
| 唯一 reboot 点 | `manager`（15256B）文件偏移 `0x2e04`（vaddr `0x12e04`）的 `bl system@plt`，位于 waitpid 线程 |
| 触发条件 | 子进程 `status & 0x7f != 0`（被信号杀死）→ 打印 `exited abnormally,so reboot system` → 全局标志(0x23728)为 0 → 执行 `system("reboot")`；正常 `exit 0` 不触发 |
| 最小补丁 | 把 `0x2e04` 的 `bl system` 改 NOP（`e1a00000`），或（更优）把 `.rodata` 偏移 `0x34af` 的 `reboot\0` 改成等长的 `resp &\0`，异常退出时改为拉起守护脚本自动重启 launcher |
| 喂狗线程 | `0x1149c` 的 `check_soft_watchdogs` + 写 `/dev/watchdog` **完全不动**，无喂狗交接空档 |
| 推论 | stub 常驻不退出 → 不打补丁也不重启；补丁只在 stub 崩溃/被 kill 时兜底 |

### 2.3 applib 框架协议（`include/reverse/applib_api.h` 已逆向）

关键定论（这些坑已经踩过，务必遵守）：

- `applib_init(argc, argv)` 返回非 0 = 成功（1=首次，>1=已初始化）；失败返回 0。
- `applib_register_app(name)` 需先于 `applib_init` 调用；异常退出后残留 mqueue 会让它返回 0/errno=17，但 `applib_init=1` 仍可正常主循环。
- `get_msg(buf)` 返回 **1 表示收到消息，不是长度**；它把 mq 消息 `+0x48` 起的 **1032 字节固定载荷**拷入 buf。必须按固定长度解析，不能把返回值当长度。
- `broadcast_msg`/`send_async_msg` 的消息格式是 `int msg[N]`（msg[0]=ID），不是 `applib_msg_t` 结构体。
- `applib_init` 会覆盖信号处理 → 之后必须用 `sigaction()` 重注册；uClibc 的 `signal()` 带 SA_RESTART，需中断阻塞调用时用 `sigaction(sa_flags=0)`。
- 软看门狗：`get_msg()` 循环里 `handle_timers()` 每 ~16.7s 自动续命；主线程在 `get_msg()` 外长时间操作会超时 reboot。

### 2.4 framebuffer 显示链（逆向 `libswcomposer.so` / `libgui.so`）

| 项 | 逆向结论 |
|----|---------|
| 物理屏 | fb0 = 480×800 RGB565，`virtual_size=480,1600`（双缓冲，每页 768000B，stride 960） |
| 逻辑画布 | `get_config("GUI_ROTATE")=90` → UI 按 800×480 横屏绘制，旋转写入竖屏 fb |
| 坐标映射 | `px = FB_PHYS_W-1-y = 479-y`，`py = x`（注意是物理宽 479 不是高 800，写错会行内越界绕行） |
| 开屏 | `ioctl(fd, 0x4611, 0)`（0=enable，4=disable）；**每帧重复调用会闪烁，只在首次绘制调一次** |
| 切页 | `FBIOGET_VSCREENINFO(0x4600)` 读 yoffset 判当前页 → 画到不可见页 → `FBIOPAN_DISPLAY(0x4606)` 切 `yoffset=next_page*800` → `ioctl(0xc0046625,0)` 刷新 |
| 防撕裂 | 必须整帧画到不可见页再 pan 切换；直接在当前可见页重画会撕裂/闪烁 |

### 2.5 其他系统交互定论

- **音量**：原生只有 11 档 `{0,4,8,...,40}`，步进必须 4（±1/±2 会被闭源库 `ceil(v/4)*4` 量化回原值，表现为按键无效）。
- **触摸键**：`goodix-ts` 实际键码 30/102/114/115（114/115=音量减/加）；顶部触摸键经 msg_server 发 IPC `type=0x39`。
- **唤醒词**：`智伴智伴`（不可自定义，本地 `libduilite_fespl.so`）。
- **mq 名称**：内核自动加 `/`，`mq_open` 传 `sair_mq`/`launcher_mq`（传 `/sair_mq` 会 EACCES）。
- **背光**：`/sys/class/backlight/owl_backlight/brightness`，实测值域 >255，`g_bl_saved` 默认 200。
- **部署坑**：运行中 `cp` 覆盖 launcher_new 会 unlink 换 inode，bind 仍指向旧 inode → 必须 `cat tmp > launcher_new` 原地覆盖或重新 bind。

---

## 3. 方案总体架构

### 3.1 目标架构

```
开机 rcS
  └─ /var/upgrade/manager (wrapper, shell)
       ├─ 兜底计数 / DISABLE_B 判断
       ├─ mount --bind /var/upgrade/launcher_new → /usr/bin/launcher   (S1)
       ├─ mount --bind /var/upgrade/manager_patched → /usr/bin/manager (S2)
       └─ exec /usr/bin/manager (真)
            └─ manager 拉起各子进程
                 ├─ launcher → 实际是 stub（注册 applib + 自绘 UI + 常驻）
                 │    ├─ 收 sair 的 0x233/0x231 字幕 → framebuffer 显示
                 │    ├─ 读 /tmp/sair_config.json → VOL/状态
                 │    ├─ 读 /mnt/card/background/{theme,standby}.txt → 主题/待机
                 │    └─ 每分钟写 health_stub.log → 内存水位监控
                 ├─ sair（本项目，几乎不改）
                 ├─ audio_service / msg_server / music_player ...（原生，不动）
                 └─ 异常退出时 → resp 守护脚本重新拉起 launcher（S2 补丁）
```

### 3.2 文件清单（全部放 `/var/upgrade`，零改 rootfs）

| 文件 | 作用 | 阶段 |
|------|------|------|
| `manager` | 开机 wrapper（shell）：兜底判断 → 注入 → exec 真 manager | S0 |
| `launcher_new` | 自研轻量 launcher（stub 二进制） | S1 |
| `manager_patched` | 打了 reboot→resp 补丁的 manager | S2 |
| `resp` | launcher 守护脚本（755），每 5s 检查并拉起 | S2 |
| `DISABLE_B` | 旗标：存在则 wrapper 跳过一切注入，直接跑原版 | 兜底 |
| `manager.orig` / `launcher.orig` | 原厂二进制备份（手动回退用，不参与启动） | 建议 |
| `gb2312_<px>.bin` / `gb2312_16.bin` | 中文点阵字库（16/24/32/42px） | UI |
| `.launcher_version` / `.b_boot_*` | 版本标记 / 启动计数 | 运维 |

---

## 4. 实施路径（S0 → S1 → S2 灰度）

### S0：验证 PATH 注入（零功能改动）

在 `/var/upgrade/manager` 放一个只写日志 + `exec /usr/bin/manager "$@"` 的 POSIX sh wrapper，含独立启动计数（`.b_boot_*`，阈值 3，与 `boot_watchdog.sh` 一致；健康存活窗口 4 秒，stub 启动 ~4s 即稳定）。干跑验证：`B_MANAGER_BIN=/bin/echo /var/upgrade/manager testarg` 应输出 `testarg`。重启后确认 `manager_wrapper.log` 出现启动行、各进程在线、`.b_boot_crash_count=0`、`uptime≈8s` 时 `.b_boot_alive` 已生成。（2026-12-22 修订：原阈值 2 + 120s 窗口会在连续快速重启调试音效时误触发 `DISABLE_B` 退回原厂 launcher，故调回 3 并将窗口缩短至 4s。）

**成功判据**：开机链路被 wrapper 接管但系统行为完全不变。

### S1：替换 launcher 为 stub（不改 manager）

- 移植 1x fork 的 `launcher_stub.c`（或从最小"注册+保活"版起步），用同一 arm-uclibc-softfloat 工具链编译。
- wrapper 的 S1 段为**文件存在即自动注入**：上传 `launcher_new`（755）到 `/var/upgrade` 后，下次开机 wrapper 执行 `mount --bind /var/upgrade/launcher_new /usr/bin/launcher`；删除该文件即回退（无需改 wrapper 脚本）。
- 验证：`pidof launcher` 是 stub，`free` 增加 ~8–9MB，`/proc/<pid>/smaps` 仅几百 KB。
- **风险**：此阶段 manager 仍是原版，stub 被信号杀死会 reboot。建议 S1 与 S2 一起上，或先在 S2 补丁到位后长稳跑 S1。

### S2：manager 补丁（防复位 + 自动拉起）

- 生成 `manager_patched`：把 `0x34af` 的 `reboot\0` 改成 `resp &\0`（保留 `bl system`），其余字节不变。
- 上传 `manager_patched` 到 `/var/upgrade` 后，下次开机 wrapper 的 S2 段（文件存在即自动注入）执行 `mount --bind /var/upgrade/manager_patched /usr/bin/manager`，随后 exec 真 manager；删除该文件即回退。
- 验证：`kill -9 <stub pid>` → 整机不重启，manager 触发 `resp` 在 2s 内拉起新 launcher，uptime 连续。

### 灰度顺序建议（稳妥版）

```
S0 单独跑 1 天 → S1+S2 一起上但保留 DISABLE_B → 观察 3 天 → 再逐步开启 UI 精细化
```

---

## 5. launcher stub 核心实现剖析（移植要点）

1x fork 的 `launcher_stub.c`（约 1600 行）已经实现了全部功能，建议**直接移植**而非重写。关键子系统：

### 5.1 主循环（`main`）

```
写版本号 → 挂 mqueue → 忽略 SIGHUP/SIGPIPE → 建 UI 线程 →
applib_unregister_app("launcher") → applib_register_app("launcher") →
applib_init(argc,argv) → while(g_run){ get_msg(buf); handle_msg(buf,1032); dispatch_msg(buf); }
```

- 起独立 `ui_thread`（64KB 栈）每 200ms 轮询时钟/字幕/主题/待机，避免阻塞 `get_msg()` 的消息循环。
- **内存安全**：`g_sub_lock` 互斥锁保护字幕缓冲（`g_sub_lines[8][241]`），UI 线程与消息循环都通过锁访问；日志用 `open(O_APPEND)+write+close` 单次写，避免多线程 stdio 竞争。

### 5.2 消息处理（`handle_msg`）

- 解析 `0x233 + sub==5 + UTF-8 文本`：打字机前缀扩展（新文本以旧文本开头→更新最后一行）合并，否则追加新行（最多 8 行）。
- 解析 `0x231` 或空文本：置 `g_sub_clear_pending`，**等 sair 状态回 IDLE 才清屏**（避免对话中文字被跳走）。
- 前缀扫描范围 `off <= 0x140`、步长 4，最大 2048 字节——按固定 1032 载荷解析，不依赖返回值长度。

### 5.3 字幕/status 渲染

- 中文字库 GBF16/GBF2 格式，mmap 只读加载，`gb_lookup` 二分查找含边界校验（`g_gb_bitmap + off + glyph_bytes > g_gb_size` 拒绝）。
- sair 状态从 `/var/upgrade/xiaozhi.log` 尾部倒扫 `[STATE]` 行，**只接受 7 个状态名**，并先把 NUL 字节替换为 `\n`（否则 strstr 在 NUL 截断会卡在旧状态 ACTIVATING——这是真实踩过的坑）。
- 字幕折行 `sub_flow()` 按字符宽度自动换行，取最近 max_lines 个视觉行，上一轮文字保留。

### 5.4 显示刷新（双缓冲）

`draw_ui()` 每次 open fb → mmap 双页 → 读当前页 → 画到不可见页 → munmap → `FBIOPAN_DISPLAY` 切页 → `0xc0046625` 刷新 → close。`0x4611` 只在首次绘制调用。熄屏时两页清黑 + 背光写 0。

### 5.5 配置热加载（面板驱动）

- `theme.txt`（8 区域颜色/字号/阴影 + 分隔线）、`standby.txt`（待机模式/时间/屏保照片轮播）、`/mnt/card/background/bg.bmp`（背景图）、`/tmp/volume_osd`（音量 OSD）——全部每秒内容比对热加载，面板写入即生效。
- 屏保照片 `/mnt/card/background/saver/*.bmp` 顺序/随机轮播。

### 5.6 守护脚本（`resp`）

由 manager 异常退出分支 `system("resp &")` 触发，`.resp.pid` 单例锁，每 5s `pidof launcher`，缺失则 `launcher &` 拉起。

---

## 6. 与本地项目的适配清单（我们真正要做的改动）

| 项 | 本地现状 | 需要做什么 | 优先级 |
|----|---------|-----------|--------|
| 字幕推送 | 已是 `0x233+5+文本` | 无需改（stub 直接兼容） | — |
| 状态显示 | `xiaozhi.log` 有 `[STATE]` | 无需改（stub 读日志） | — |
| 音量同步 | `/tmp/sair_config.json` 有 volume | 确认 sair 写 OSD：对比 1x fork 的 `volume_adjust`/`volume_osd_notify`（本地可能还没有 OSD 通知） | P1 |
| 音量步进 | 本地 config 未定义 VOLUME_STEP | 若本地音量键仍是 ±1/±2，需改为 ±4（否则无效）；检查 `touch_key.c` 放行 114/115 | P1 |
| 顶部触摸键关闭会话 | 本地可能未做 0x39 二次触摸关闭 | 从 1x fork 移植 `pending_key_top_close` 逻辑（可选，体验优化） | P2 |
| 唤醒修复 | 已于 commit `1d6ab0f` 修复（见 §12.4） | **无需重复做 wakeup-fix**：本地已实现档案恢复且更稳健；是否需补 patch so 以实机日志为准 | 已完成 |
| 背光管理冲突 | 本地 `display_ctrl.c` 用 `bl_power` 息屏；stub 用 `brightness=0` | **已决策（§12.2）**：系统待机由 stub 接管，会话内息屏保留在 sair，两者靠 `session_active` + 状态文件互斥 | P1 |
| 面板 UI | 本地 panel 无 launcher 部署卡 | 移植 1x fork 的 `deploy_manager.py` + 面板「启动器部署」卡（md5 校验+备份+回滚） | P2 |

---

## 7. 构建与工具链（本地 Mac 无法搭建 → 远程构建 + 本地验证，见 §12.3）

- 工具链：`arm-buildroot-linux-uclibcgnueabi-gcc`（soft-float，`-mcpu=cortex-a5 -mfloat-abi=soft`），与 sair 一致。
- 依赖：链接真实 `libapplib.so` / `libapconfig.so` / `libconfigpart.so`（**从设备 dump**，stub 空库会导致 `get_config` 无法解析而退出），`-Wl,--allow-shlib-undefined -lapplib -lapconfig -lconfigpart -lpthread -lrt -rdynamic`。
- 编译选项：`-Wall -Os -g0 -no-pie -D_GNU_SOURCE`，strip 后产物约 9–26KB（含 UI 后）。

**构建落地方式**：本地 Mac 不装交叉工具链，采用「远程构建 + 本地静态验证 + 真机部署验证」三段式。详见 §12.3。要点：

- **远程构建**：1x fork 用远程构建机（`root@<host>:/opt/zb-build/`）；本仓库已有 GitHub Actions（`build-sync.yml`，ubuntu-latest + 缓存工具链 + `workflow_dispatch`），可复用为远程构建入口，增加 launcher stub 的编译步骤 + artifact 上传即可。
- **本地验证**：Mac 用 `file`/`readelf`/`strings`/`nm` 做 ELF 静态检查（架构、ABI、动态依赖、符号、代码外字节补丁），用 `sh -n` 检查 wrapper 语法，用 Python 做字节级补丁校验与 `smaps` 日志分析——无需工具链。
- **真机验证**：通过面板 `/api/upload`（octet-stream + `X-Filename`）上传产物，S0→S2 每阶段按 §10.1 判据验收。

---

## 8. 内存安全与并发审查（移植时逐项核对）

按强制清单，stub 涉及指针/数组/动态缓冲/线程共享，移植前逐项确认：

| 项 | 状态 | 说明 |
|----|------|------|
| 缓冲区溢出 | ✅ 已校验 | `SUBTITLE_MAX 240`、`g_sub_lines[8][241]` 拷贝前 clamp 长度；`handle_msg` `n>2048` 截断；`snprintf` 带 sizeof；字库 `gb_lookup` 边界校验 |
| 空指针/野指针 | ✅ 已校验 | mmap `MAP_FAILED` 检查、open fd<0 返回、`g_fb`/`g_bg_map` 用前判空 |
| 内存泄漏 | ✅ | 背景/字库 `munmap` 后重载；日志轮转；无裸 malloc 循环 |
| 越界访问 | ✅ | `fb_px` 做 `x/y` 范围检查；`fb_rect` 逐点调用受保护；`vi[40]` 足够容纳 `fb_var_screeninfo` |
| 并发安全 | ⚠️ 注意 | 字幕用 `g_sub_lock` 互斥；`g_osd_active`/`g_vol_evt`/`g_sub_dirty` 等用 `volatile sig_atomic_t`/volatile int 跨线程传递——**移植时确认这些标志的读写是原子的（ARM 上 int 对齐读写原子），复杂结构必须加锁**；`logmsg` 用单次 write 避免 stdio 竞争 |
| 资源释放 | ✅ | 所有 open 配对 close，线程退出恢复背光 |
| 未定义行为 | ⚠️ 注意 | uClibc 的 `__malloc_lock` 非递归锁——**子线程禁止 cJSON_PrintUnformatted**（1x fork 已用手动 JSON 规避）；`g_this_app_info` 指针算术必须 `(char*)` 转换；对齐/字节序用 `memcpy` 而非直接 cast |

> 编译期建议加 `-fsanitize=undefined`（若工具链支持）做一次本地验证；实机靠 `health_stub.log` 水位监控 + 长时间 stubs RSS 横盘验证无泄漏。

---

## 9. 风险与兜底

### 9.1 四层兜底（照搬 1x fork）

1. **零侵入**：rootfs 一个字节不改，回退 = 建 `DISABLE_B` 或删 `/var/upgrade/manager` 重启。
2. **自动回退**：3 次短命启动（存活标记 120s 写不出来）→ wrapper 自动写 `DISABLE_B` 走原版。用独立 `.b_boot_*` 计数，避免与 `boot_watchdog.sh` 的 `.boot_*` 互相清掉。
3. **手动开关**：`DISABLE_B` 经 xwebd `/api/upload` 上传创建，经 DELETE 删除恢复。
4. **物理兜底**：串口 `ttyS5,115200`，inittab 开 shell，可删旗标/改名 manager。

### 9.2 功能退化（需产品确认接受）

- 丢失：原厂开机/关机动画、设备端 WiFi 设置界面、部分系统弹窗、表情动画（除非自绘）。
- 保留：语音对话、面板控制、电台/音乐、WiFi（已连状态下）、音量、时钟/字幕/状态（stub 自绘）。
- 建议：开关机动画若必需，可从 1x fork 的 `swf`/`libgui` 路径补，但优先级低。

### 9.3 已知坑（务必规避）

- `DISABLE_B` 上传用 `/api/upload`（octet-stream + X-Filename），不是 `/api/files/upload`（multipart）。
- vfat 上文件必须 LF 换行，否则 `#!/bin/sh\r` 报 not found。
- 更新 launcher_new 必须原地覆盖（`cat tmp > launcher_new`）或重新 bind，否则 resp 拉起旧 inode。
- 注入后 `applib_register_app` 可能因残留 mqueue 返回 errno=17，但 `applib_init=1` 不影响主循环；如需干净启动可清 `/dev/mqueue/launcher_mq`。
- `subtitle` 清屏不能定时执行，必须与 sair 状态联动（IDLE 才清），否则打断阅读。

---

## 10. 落地建议与验收标准

### 10.1 分阶段验收

| 阶段 | 验收标准 |
|------|---------|
| S0 | wrapper 日志命中、各进程在线、系统行为不变 |
| S1 | stub 在线、`free` 相对基线明显上涨（实测基线 launcher RSS 6896kB/PSS 6033kB，比原预估 10.2/9.34MB 低，故用相对值：launcher 侧下降 ≥5MB 或 MemFree 上涨 ≥4MB）、stub smaps 几百 KB、3 分钟不涨（基线详见 `docs/baseline-memory.txt`） |
| S2 | kill stub 不重启、resp 2s 内拉起、uptime 连续 |
| UI | 时钟逐秒刷新、中文 16px 渲染正确、字幕随对话显示且 IDLE 才清、双缓冲无撕裂、背景/主题/待机热加载生效 |
| 稳定性 | 24h 连续运行 MemFree/sair RSS/stub RSS 横盘无泄漏 |

### 10.2 建议的移植顺序

1. **Phase 1（最小闭环）**：S0 + S1 + S2 + 最小 stub（注册+保活+静态时钟），先验证"省内存 + 不重启"两个核心目标。
2. **Phase 2（UI 移植）**：整体移植 1x fork 的 `launcher_stub.c` + 字库 + `theme.txt`/`standby.txt` 解析 + 面板部署卡。
3. **Phase 3（适配打磨）**：处理 §6 的适配清单（音量 OSD、背光冲突、面板部署/回滚、唤醒修复按需）。
4. **Phase 4（长稳压测）**：24h 水位监控 + 内存安全审查（§8）逐项过。

### 10.3 需拍板问题 → 已全部定案（2026-12-20）

| # | 问题 | 决议 | 详见 |
|---|------|------|------|
| 1 | 是否接受屏幕功能退化 | **接受**，退化项登记为技术债，后续补 | §12.1 |
| 2 | 待机（屏保/熄屏）由谁管 | **系统待机归 stub；会话内息屏归 sair**，按职责分层 | §12.2 |
| 3 | 构建机（Mac 无法搭建） | **远程构建 + 本地静态验证 + 真机部署验证** | §12.3 |
| 4 | 唤醒修复是否与 wakeup-fix 重复 | **不重复做**，本地已修复且方案更稳健 | §12.4 |

---

## 12. 决策记录（2026-12-20 用户拍板 + 技术分析）

### 12.1 决策 1：接受屏幕功能退化，后续补

用户确认接受 stub 替换带来的屏幕功能退化，要求登记为待办、后续补齐。

**退化的功能清单（技术债）**：

| 退化项 | 原厂实现 | 后续补齐思路 | 优先级 |
|--------|---------|-------------|--------|
| 开机/关机动画 | 原厂 launcher 播放 SWF/动画 | 从 1x fork 的 `swf`/`libgui` 路径补，或开机自检后用 stub 自绘静态 LOGO；关机动画受限于 manager 直接 reboot，优先级最低 | P3 |
| 设备端 WiFi 设置界面 | 原厂 launcher 的配网 UI | 走面板端配网（xwebd `/api` 已提供网络配置），设备端不再需要触控配网界面 | P2 |
| 系统弹窗（低电/升级/告警） | 原厂 launcher 绘制 | stub 增加 `0x233` 扩展事件渲染弹窗，或面板推送 | P2 |
| 表情动画 | 原厂 launcher 表情序列 | stub 自绘（1x fork 已有主题/背景图框架，扩展帧动画即可） | P2 |
| 识字应用（娱乐入口） | 原厂 launcher 扫描 `/var/upgrade/apps/` 加载 `.desktop` 应用 | 见 §12.5 干扰因素专项分析 | P1（因已指向半成品，优先评估） |

**约束**：补齐期间保持"退化项不影响语音/面板/字幕主链路"的底线；每次补齐需回归 §10.1 验收标准。

### 12.2 决策 2：待机接管方 —— 从系统模块职责判断的结论

**结论：系统待机（无人交互时的熄屏/屏保）由 stub 接管；会话内息屏由 sair 的 `display_ctrl.c` 保留。二者按职责分层，不做全局二选一。**

判断依据（从系统模块定位出发，而非代码行数多少）：

| 维度 | sair `display_ctrl.c` | stub standby |
|------|----------------------|--------------|
| 模块职责 | 语音助手会话域：管"对话进行中"的屏幕行为 | 系统 UI 域：管"整机常驻"的屏幕行为（时钟/字幕/屏保） |
| 状态依据 | `session_active`（会话中）+ `SCREEN_OFF_IDLE_SEC` | `standby.txt`（待机超时/模式/照片轮播）+ 全局无活动 |
| 生命周期 | 随 sair 启停；热更新 `execvp` 会重置内存状态（commit `10504bf` 专门修过这个） | 常驻进程，与整机同生命周期 |
| 背光手段 | `bl_power`（硬件级断电，1=off） | `brightness=0`（软件级调零） |
| 亮屏触发 | 触摸/按键/唤醒词 → `display_ctrl_notify_input()` | 待机超时轮询 → 主动重绘 + 恢复亮度 |
| 配置来源 | `/tmp/sair_config.json` 的 `SCREEN_OFF_IDLE_SEC`（面板可热更新） | `/mnt/card/background/standby.txt`（面板可热更新） |

**为什么这样分**（关键论证）：

1. **原生屏保已被 sair 禁用**：commit `cde06e8` 用 `systime_forbid_screensaver(1)` 关掉了 msg_server/libsystime 按 `BACKLIGHT_DURATION`（默认 30s）关背光的原生屏保。这留下一个"系统级长时空闲熄屏"的空档——sair 的 `display_ctrl` 只在 `session_active=1` 时计时，无法覆盖"开机后无人对话"的场景。**这个空档正是 stub 待机该填的**，而不是把 sair 的会话息屏扩大。
2. **职责边界清晰**：sair 的息屏语义是"会话内用户 N 秒不说话 → 省电"，且要与会话结束联动（`display_ctrl_set_session(0)` 自动亮屏）；stub 的待机语义是"整机长时间无人操作 → 时钟/照片轮播/熄屏"。前者是会话状态机的一部分，后者是 UI 常驻服务。合并到任何一方都会让它承担不属于自己的状态。
3. **生命周期匹配**：sair 会因热更新 `execvp` 重置内存状态（所以才有 `10504bf` 回读 bl_power 的补丁）；stub 常驻不重置。系统待机这种"跨会话持久"的状态放 stub 更自然，放 sair 会在每次热更新后丢失待机上下文。

**冲突规避（必须落地，否则两套背光打架）**：

- **写权限互斥**：约定 `bl_power` 归 sair 独占、`brightness` 归 stub 独占；任一方写之前先读对方状态文件。
- **状态文件**：新增 `/var/upgrade/.display_owner` 或复用 `standby.txt` 的 `mode` 字段。sair 进入会话时写 `session=1` 并通知 stub 暂停待机计时；会话结束写 `session=0` 并 `display_ctrl_set_session(0)` 恢复亮度；stub 轮询该文件，`session=1` 时不触发待机熄屏。
- **双层叠加场景**：若会话中用户长时间不动（`SCREEN_OFF_IDLE_SEC>0` 触发），sair 写 `bl_power=1` 熄屏；此时 stub 即使进入待机也只动 `brightness`，不会与 `bl_power` 冲突；唤醒时 sair 写 `bl_power=0` 并恢复 brightness，stub 检测到活动后退出待机重绘。
- **默认配置规避**：本地 `SCREEN_OFF_IDLE_SEC` 默认 **0（不息屏）**，面板默认也是 0。因此默认部署下 sair 的会话息屏根本不触发，冲突面进一步缩小——只有用户在面板显式开启会话息屏时才需要上述互斥逻辑。

**落地清单**：
- P1：在 stub 增加 `.display_owner` 状态文件轮询 + `session=1` 时暂停待机计时（移植时一并做，约 20 行）。
- P1：sair 侧 `display_ctrl_set_session()` 增加写状态文件（约 5 行，需发版 sair）。
- P2：边界测试矩阵（会话中待机超时 / 待机中唤醒 / 热更新后状态同步 / 手动息屏 + 会话息屏叠加）。

### 12.3 决策 3：本地 Mac 无法搭建构建环境 → 远程构建 + 本地验证

**结论**：构建放远程（复用现有 GitHub Actions 或 1x fork 的远程构建机），本地 Mac 做静态验证 + 逻辑验证，真机部署做运行时验证。三层验证分工如下：

| 层 | 环境 | 能验证什么 | 不能验证什么 |
|----|------|-----------|-------------|
| ① 远程构建 | GitHub Actions `ubuntu-latest`（已有工具链缓存 + `workflow_dispatch`）或远程构建机 | 编译通过、产物正确生成、版本号、artifact 归档 | 运行时行为 |
| ② 本地静态验证（Mac） | macOS 自带 `file`/`strings`/`nm`/`sh` + `brew install binutils`（`readelf`/`objdump`）或 Python `pyelftools` | ELF 架构（ARM/EABI/soft-float）、动态依赖表、符号导出、二进制补丁字节、wrapper 语法、脚本 LF 换行、产物 MD5 | 消息循环、framebuffer 绘制、背光、IPC |
| ③ 真机部署验证 | 设备 + 面板 `/api/upload`（octet-stream + `X-Filename`） | 全部运行时行为：启动、IPC、字幕、待机、内存、`kill -9` 不重启 | — |

**Mac 本地可执行的具体检查（无需交叉工具链）**：

```bash
# 架构/ABI 检查（确认是 ARM EABI soft-float，不是 x86）
file launcher_new manager_patched

# 动态依赖（确认链接的是真实 applib 等，而非 stub 空库）
arm-linux-gnueabi-readelf -d launcher_new | grep NEEDED   # 或 pyelftools

# 符号表（确认 applib_init/register_app/get_msg 等已解析）
arm-linux-gnueabi-nm -D launcher_new | grep -E 'applib|get_msg|broadcast'

# 字符串（确认版本号、协议号 0x233/0x231、日志 tag 存在）
strings launcher_new | grep -E 'LAUNCHER|0x233|subtitle|standby|VERSION'

# wrapper 脚本语法 + LF 换行（vfat 上 CRLF 会报 not found）
sh -n manager.wrapper.sh
file manager.wrapper.sh   # 必须显示 "ASCII text"，不能是 "with CRLF line terminators"

# 二进制补丁字节校验（manager 0x34af 的 reboot\0 → resp &\0）
python3 -c "d=open('manager_patched','rb').read(); print(hex(0x34af), d[0x34af:0x34af+7])"   # 7 字节等长替换

# 产物校验和（与远程构建 artifact 比对）
md5 -q launcher_new
```

**纯逻辑的本地验证（可选增强）**：把 stub 中与硬件无关的函数（`sub_flow` 折行、`gb_lookup` 字库查找、字幕前缀合并、`handle_msg` 的 `0x233` 解析）抽成独立测试文件，Mac 上用 clang 编译 + mock `applib`/framebuffer，跑单元测试。这样消息协议和文本渲染逻辑在 Mac 就能回归，不必等真机。

**远程构建改造清单**（复用现有 CI）：
1. 在 `build-sync.yml` 增加 `build-launcher-stub` job：检出 1x fork 移植来的 `device/launcher-stub/` → 用已缓存的工具链编译 → `upload-artifact`。
2. stub 依赖的真实 so（`libapplib.so` 等）从设备 dump 后作为 git-lfs 或 CI secret 提供（1x fork 已验证过这条路径）。
3. 本地 Mac 通过 `gh run download` 拉取 artifact → 跑上述静态检查 → 通过后经面板上传真机。

**验证闭环**：source → GitHub Actions 构建 → artifact → Mac 静态检查（拦截 80% 的构建/注入错误）→ 面板上传 → S0/S1/S2 真机验收（拦截剩余运行时问题）。真机不可省，但本地能挡住绝大多数低级错误，减少真机往返次数。

### 12.4 决策 4：唤醒修复 —— 本地已修复，不重复做 wakeup-fix

**结论：不重复做 wakeup-fix。** 用户确认唤醒已修复，且经核对已提交 commit `1d6ab0f`，本地实现与 wakeup-fix 目标一致、且方案更稳健。

**本地已提交的相关 commit**：

| Commit | 内容 | 与唤醒的关系 |
|--------|------|-------------|
| `1d6ab0f` | `fix: "asr_engine_init失败"`：`wakeup_module.c` 新增 `ensure_save_profile()`，在 `wakeup_init()` 中把 `/usr/local/resource/duilite/saveprofile.txt`（或 `/var/upgrade/saveprofile.txt` 兜底）拷到 `/tmp/saveprofile.txt` 并 `chmod 0666` | **核心修复**，见下方对比 |
| `10504bf` | 热更新后回读 `bl_power`，修复唤醒不亮屏 | 亮屏侧配套 |
| `5435446` | 唤醒 feed 自愈（会话竞态导致 Idle 下收不到音频） | 唤醒稳定性配套 |
| `cde06e8` | 禁用原生屏保（开机黑屏根因） | 屏幕侧配套 |
| `afcef82` | DNS 缓存 + 握手超时放宽，修复唤醒后连接劣化 | 连接侧配套 |

**与 wakeup-fix 的功能对比**：

| 修复要素 | wakeup-fix（1x fork） | 本地 `1d6ab0f` | 判定 |
|---------|----------------------|----------------|------|
| ① 恢复 `/tmp/saveprofile.txt` | 开机脚本 `boot-script.sh`（`/var/upgrade/test.sh`）中 `cp` | sair 源码 `wakeup_init()` 内 `ensure_save_profile()`，双源兜底 + `chmod 0666` 允许引擎回写 | **本地更优**：不依赖开机脚本、随进程热更新自动重做、有日志和错误处理 |
| ② patch `libsair_asr.so` 0x2270 `bne`→`NOP` | 独立 Python 脚本 + `LD_LIBRARY_PATH=/var/upgrade` 优先加载 patched so | **未做** | 见下方分析——本地大概率不需要 |

**为什么本地不需要 patch so（关键分析）**：

- wakeup-fix 的 patch 针对的是 `get_service_license` 云端授权失败导致 `asr_engine_init` 直接 `return NULL` 的场景。它只在**云端授权服务关停且 saveprofile 也不生效**时才必需。
- 本地 `1d6ab0f` 的 commit message 明确是修复 `asr_engine_init失败`，且用户确认唤醒已恢复——说明**补齐 `/tmp/saveprofile.txt` 后本地引擎就能初始化成功**，厂商自带的 saveprofile 凭据在本机仍有效，无需绕过云端授权校验。
- 佐证：本地 `wakeup_module.c:505` 有 `ASR未认证初始化完成, 直接启动 (DUI认证不影响唤醒词功能)` 的设计——本地代码本就按"认证失败不阻断唤醒"的思路实现，唤醒词检测是本地能力（wakeup.bin + VAD），不依赖云端授权。
- 结论：① 已实现且更优；② 的前置条件（云端授权关停导致 init 失败）在本地不成立。**保持现状，不引入 wakeup-fix**，避免给闭源 so 打补丁带来的版本绑定风险（wakeup-fix 脚本强校验 so 大小 19300 字节 + 0x2270 原字节，换固件即失效）。

**保留的兜底预案**（不现在做，仅记录）：若将来设备固件升级或更换后 `asr_engine_init` 再次失败，且日志确认是 `pre_auth` 失败（而非 saveprofile 缺失），再套用 wakeup-fix 的 0x2270 patch；届时按 `tools/wakeup-fix/patch_libsair_asr.py` 的字节校验流程操作。

**验证建议**（确认当前修复真实有效，非必需）：查看 `xiaozhi.log` 是否依次出现 `asr_engine_init成功` → `唤醒检测已启动` → 喊「智伴智伴」（非"小智小智"，唤醒词不可自定义）有响应。

---

### 12.5 干扰因素：dev 分支半成品识字应用（娱乐入口已指向）

**背景**：用户告知 dev 分支上有一个半成品的识字应用，且"娱乐"入口已经指向它。这是 launcher 替换的**额外干扰因素**，须在灰度前评估清楚，避免替换后行为不一致或误判为 bug。

**实机证据（2026-12-20 从设备 dump 确认）**：
- 设备 `/var/upgrade/apps/` 下只有一个应用 `amuse/`（amuse = 娱乐插槽）：
  - `amuse.desktop`：`Name=shizi`、`Name[zh_CN]=识字`、`Exec=amuse`、`Path=/system/bin` —— 即娱乐入口已指向识字应用（用户所述属实）。
  - 资源：`amuse.so`(9028B) + `s800480_style_1/`（`amuse.res` 379525B、`.sty`、多语言 `.str`）。
  - 注意：这个 `.desktop` 是 UTF-8 BOM 开头（`\xEF\xBB\xBF`），且多语言 Name 有一处 `Name[se_FI]`（疑似笔误，应为 `fi_FI`）——半成品特征明显。
- **加载方是原厂 launcher**：`strings /usr/bin/launcher` 命中 `parser_load_apps` / `_parser_read_desktop` / `%s/%s/%s.desktop` / `applib_run_module` / `launcher_scene_desktop` —— 原厂 launcher 负责扫描 apps 目录、解析 `.desktop`、提供桌面入口并启动应用。
- **stub 无应用加载逻辑**：`launcher_stub.c` 只有 `applib_register_app/unregister_app`（注册/注销自身），**没有** `parser_load_apps` / `applib_run_module` / desktop scene 逻辑（grep 确认）。

**干扰机制与影响**：
1. **S0（wrapper 阶段）**：不替换 launcher，识字应用行为不变，无干扰。可放心做 S0。
2. **S1/S2（stub 替换 launcher 后）**：原厂桌面与应用启动器被 stub 取代 → **娱乐入口的识字应用将无法从屏幕启动**（与开关机动画同属"屏幕功能退化"）。这不是 bug，是预期退化。
3. **潜在风险点**：识字应用 `amuse.so` 若通过 `applib_register_app("amuse")` 参与消息总线，stub 的 `applib_register_app("launcher")` 与 sair 的 `("sair")` 并存——需确认 1x fork 的消息分发是否按 appname 过滤，避免识字应用的残留注册干扰 `0x233` 消息分发。
4. **无关性确认**：识字应用在**用户工作区仓库里搜不到**（全分支/全历史无"识字/shizi"字样，`.desktop` 与 `amuse.so` 只存在于设备 `/var/upgrade/apps/`），说明它是设备侧部署的资产，不随本仓库发版——stub 替换不会影响它的文件本身，只影响"从屏幕启动"的能力。

**处置建议**：
- **灰度前**：S0 阶段实测一次"娱乐→识字"入口仍可用（作为基线），确认替换前功能正常，便于替换后对比。
- **S1/S2 验收**：明确把"识字应用不可从屏幕启动"列为**已知退化**，不计入 bug；若要保留，走下方补齐路径。
- **补齐路径（技术债 T5.5，P1）**：三选一——① stub 内实现 `parser_load_apps` + `.desktop` 解析 + `applib_run_module("amuse")` 的最小启动器（工作量最大但最接近原厂）；② 把识字入口改到面板端（xwebd 提供启动 API，通过 MCP 拉起）；③ 专用物理按键/语音指令直接 `exec amuse`（绕过桌面）。
- **注意半成品风险**：补齐前先确认识字应用本身是否可用（`.desktop` 的 BOM、`Name[se_FI]` 笔误、`amuse.so` 是否为可运行成品）；若它本身是半成品，不宜在此时投入补齐，保持"已知退化"即可。

---

## 12.6 屏幕功能退化深度评估（2026-12-21，用户反馈三项失效）

> 背景：用户反馈原厂固件的三项屏幕功能在注入态下失效——① 按屏幕 HOME「O」键点亮回主屏；② 开机/关机动画音效；③ 召唤语音助手的动画。
> 本节把"退化"从一句笼统结论拆成可执行的根因 + 难度 + 方案，供 Phase 5 排期。所有结论均基于真机日志与文件系统实测，非推断。

### 12.6.1 根因分层：三类失效性质不同

| 功能 | 失效性质 | 根因（实测证据） |
|------|---------|-----------------|
| HOME「O」点亮回主屏 | **控制链路断**（非资源缺失） | 当前熄屏是 stub 自待机 (`21:38:45 standby screen off` / `screen off (bl saved=400 owner=0)`)，owner 全 0 说明 sair 未接管。HOME 键 `code=102` 在 `touch_key.c` 先调 sair 的 `display_ctrl_notify_input()`，但 sair 的 `g_dc.screen_off=0`（它没息屏）→ 返回 0 不点亮；按键继续透传到 `process_pending_key`，Idle 态 `default: break` 无动作。日志一长串 `HOME键, 当前状态 Idle` 即此死循环。**点亮链路本身是通的**（音量/状态/字幕变化都能通过 stub 主循环 `active → 退出待机 → bl_set` 点亮，黑屏修复后已验证）。 |
| 开机/关机动画 + 音效 | **渲染主体缺失** | 资源**全在设备上**：`start.swf`(28KB)、`shut_down.swf`(16KB)、`boot_push.res`(3.2MB)、引擎 `libeasy_swf.so` + `libgui.so`（均在 `/usr/lib`）。但播放主体是**原厂 launcher**，已被 stub 替换。开机侧 `boot_push.so` 靠 IPC `0x174` 广播触发，sair 的 `boot_push_disable_enabled()` 还主动抑制它；关机侧 `platform_power_shutdown_elegant()` 广播 `MSG_SHORTCUT_POWER(63,200)`，代码注释明确"launcher 收到后播 shut_down.swf"，而 stub 不接收该消息也无权播 SWF。~~音效素材未找到~~ **2026-12-22 修正**：`poweron/` 含 `poweron.res`(1.2MB)+`poweron.sty`，设备上另有 `say_hi_wav/quit.wav`(3.28s)、`tts_hi_0..5.wav`、`key_tones/keytone1.wav`，均已备份至 `backup/boot-logo/`；开机静态 LOGO 由 uboot 从 MISC 分区 `/dev/nand0p1` 的 `BOOT_LOG.BMP`(304041B, gzip+480×800 BMP) 显示，不受 stub 影响。详见 `docs/RESEARCH-开关机链与开源参考项目逆向.md`。 |
| 召唤语音助手动画 | **渲染主体缺失 + 触发点已具备** | `recognize.swf`(23KB) 及全套表情 SWF 在，原厂由 launcher 在唤醒时播放；stub 唤醒时只显示文字状态（`STATE:xxx` + 字幕）。**触发时机不是问题**——stub 已能通过 `status_sair()` 检测状态变化置 `active`。 |

### 12.6.2 难度分级与方案

| 功能 | 难度 | 方案 | 优先级 |
|------|------|------|--------|
| HOME「O」点亮回主屏 | **低** | HOME 键在 stub 自待机熄屏态产生一个 stub 可感知的活动信号（复用 `active → 退出待机 → bl_set` 已验证链路），区分"熄屏态只点亮"与"会话态打断"两种语义，不碰 T4.3 顶部键 toggle | P1 |
| 召唤语音助手动画 | **中** | 不接闭源 SWF 引擎（无头文件、需逆向 API），用 stub 纯 framebuffer 自绘帧动画（呼吸/波形/表情）；触发点现成，素材需新画，观感较原厂降级 | P2 |
| 开机/关机动画 + 音效 | **高** | 闭源 SWF 引擎逆向成本高、关机受 manager 直接 reboot 时序限制（12s 兜底线程注释记有"动画中途 poweroff -f 打断"教训）、音效素材缺失。折中：开机自绘静态 LOGO（低难度），关机动画维持技术债 | P3 |

### 12.6.3 推进顺序（按难度）

1. **先做 HOME 点亮**（低）：高频、复用已验证链路、风险低、可当场真机验证。
2. **再做唤醒动画自绘**（中）：T5.1 已有思路，触发点具备。
3. **最后开关机动画音效**（高）：仅做开机静态 LOGO，关机维持技术债 T5.4。

> 三项均属 Phase 5 退化补齐（技术债），不在"替换 launcher"主线内——主线 Phase 0–4 已完成。每项落地后必须回归 Phase 6.3 全量验收，不得破坏语音/面板/字幕主链路。对应 TODO：T5.6（HOME 点亮）、T5.7（唤醒动画）、T5.8（开关机动画音效）。

### 12.6.4 2026-12-22 深入调研后的修订（重要）

基于 `docs/1X-外观与按键功能速查.md` 与 `docs/RESEARCH-开关机链与开源参考项目逆向.md`（含原厂 MISC LOGO dump、MCP `self.poweroff` 链、zhiban-ui / xiaohua-os 逆向），对上述评估作三点修订：

1. **音效素材不缺失**：原厂 `poweron.res`、`say_hi_wav/*`、`key_tones/keytone1.wav` 全部已备份本地；开机静态 LOGO 由 uboot 显示，始终正常。
2. **关机动画并非绝对不可达**：`zhiban-ui/mp_cli` 用 `SIGSTOP` + `msg_blocked=1` + 清零 `wdt_deadline` **暂停**原厂 launcher（而非 bind 替换），保留进程，关机前 `SIGCONT` 即可恢复 `63,200` 原生关机动画链。这是比逆向 SWF 引擎更廉价的第三条路，但需变更 S1/S2 bind 架构并重跑 Phase 6 全量回归。
3. **T5.8 推荐降级方案**：不改架构的前提下，stub 自绘「正在关机」横幅 + 播已备份 `quit.wav`，开机自绘 3–5s 动画 + 播 `tts_hi_0.wav`（参考 xiaohua-os 的 `/mnt/udisk/xiaohua_boot.mp4` ~5s 可跳过模式）。T5.7 可直接移植 `zhiban-ui/src/voice_hud.c` 的 7 态机 + 120ms 7 柱声波 HUD 思路。

### 12.7 WiFi 设置与表情交互：调研与设计（2026-12-22 用户拍板）

用户决策：**WiFi 设置提高优先级（P1），先调研设计、在几个动画完成后开始；表情交互做规划、优先级放低（P3）**。完整调研与设计方案见 `docs/RESEARCH-WiFi设置与表情交互规划.md`，要点：

1. **WiFi 链路实证**：设备原生为 `wifiNetd` + `libwifi_client.so`（`ws_*` / `send_service_cmd`）+ `wpa_supplicant -c /tmp/wpa.cfg` + `udhcpc`；`xiaohua-ui` 的 `wifi_setup` 直接驱动 `wpa_cli` 全套命令并用 `/var/upgrade/wifi_saved.cfg` 持久化。已在本设备实测 `wpa_cli status / signal_poll / list_networks` 正常返回，证明该方案无需逆向即可落地。
2. **T5.3 方案定型并落地（2026-12-22）**：面板有线 ADB 通道新增「WiFi 设置」卡片，后端 `panel/wifi_setup.py` 封装 `wpa_cli`（扫描/连接/已知网络管理/失败回滚），不改 stub 二进制、不碰 bind 架构。原 TODO「xwebd `/api` 已支持配网」有误——xwebd 仅支持状态查询。实测状态/扫描/错误密码自动回滚均通过，`wifiNetd` 日志显示跟随 wpa 状态未反向覆盖；用户面板实测真实切网、5 分钟稳定、错误密码回滚三项全部通过，无需改走 `libwifi_client.so`。后续对照 `xiaohua-os` / `zhiban-ui` / `xiaozhi-zhiban-1x` 三项目完成对比调研并吸收两处低风险改进（显式 `-p` 控制目录、2.4G 频段标注与 5G 禁用），详见 RESEARCH §1.5/§2.5。
3. **表情交互降级规划**：设备 `/usr/local/resource/swf/` 有 60+ 个成套表情 SWF（`cmd_emotion` 8 / `sentiment` 25 / `idle` 5 / `gsensor` 3 / `weather` 9 + 顶层）与 `libeasy_swf.so` 播放库，但原厂播放主体已随 launcher 替换消失。`xiaohua-os` 用静态表情图轮换（「表情秀」），`zhiban-ui` 干脆不做表情只做声波 HUD。故 T5.7 只移植声波 HUD，表情自绘拆为独立任务 **T5.9（P3，低优先）**，不接闭源 SWF；逆向 `libeasy_swf.so` 4 个符号列为 P4 技术探索、不排期。
4. **修订后顺序**：T5.6 ✅ → T5.7（HUD）→ T5.8（开关机动画音效）→ T5.3（WiFi 设置，P1）✅ → **T5.2（系统弹窗，下一项）** → T5.9（表情，P3）。

---

## 13. 参考（1x fork 关键文件，移植时直接对照）

- `docs/launcher-replace-plan.md` — B 方案完整手册 + 46 轮实施记录（**最重要**）
- `device/launcher-stub/launcher_stub.c` — stub 完整源码（约 1600 行）
- `device/launcher-stub/manager.wrapper.sh` — wrapper 脚本
- `device/launcher-stub/resp` — 守护脚本
- `device/launcher-stub/build.sh` / `gen_gbfont.py` / `gb2312_16.bin` — 构建与字库
- `docs/memory-analysis.md` — 内存分析（为什么换、省多少）
- `docs/update-notes-2026-12-16.md` — 当日全部改动（UI 精细化细节）
- `tools/wakeup-fix/README.md` — 唤醒修复（独立问题）
- 本地 `device/assistant/include/reverse/applib_api.h` — applib 逆向接口（已具备）
