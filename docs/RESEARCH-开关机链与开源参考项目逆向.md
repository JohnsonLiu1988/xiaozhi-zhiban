# 开机 / 关机链深度调研与开源参考项目逆向

> 建立日期：2026-12-22。目标：为 T5.7（唤醒动画）、T5.8（开关机动画音效）提供可落地的技术路径。  
> 调研对象：本设备原厂固件实测 dump、MCP `self.poweroff` 链、`zhiban-ui`、`xiaohua-os-8.17.0-gs705b-public`。

---

## 一、原生开机画面与声音加载流程（已实测 dump）

### 1.1 开机三阶段链

```
① uboot 阶段
   /dev/nand0p1 (MISC 分区, FAT16)
     └── BOOT_LOG.BMP  (gzip 压缩的 480×800 24bpp BMP, 304041 B)
   → 解压后直接刷到 framebuffer，显示「智伴」蓝紫渐变静态 LOGO
   → 与 Linux 用户态完全无关，stub 替换不影响这一阶段 ✅

② 系统启动阶段
   /var/upgrade/test.sh → boot_watchdog.sh --boot / manager / xwebd / sair
   → 原厂 launcher 启动，加载 /usr/local/resource/poweron/s800480_style_1/poweron.res
     与 /usr/local/resource/boot_push/boot_push.desktop（开机推送，IPC 0x174 触发）

③ 用户态开机动画 / 音效阶段
   /usr/local/resource/swf/start.swf (28711 B) + libeasy_swf.so + libgui.so
   音效：/usr/local/resource/say_hi_wav/tts_hi_0..5.wav（开机问候）
        /usr/local/resource/key_tones/keytone1.wav（按键音）
        /usr/local/resource/say_hi_wav/quit.wav（退出/关机音）
   → 播放主体是原厂 launcher；被 stub 替换后本阶段丢失 ❌
```

### 1.2 MISC 分区 FAT16 布局（本设备实测）

只读 dump 命令（可重复执行）：

```bash
adb shell "dd if=/dev/nand0p1 of=/tmp/.misc_hdr_dump bs=512 count=16384"
adb pull /tmp/.misc_hdr_dump /tmp/misc_hdr_dump.bin
```

解析结果（FAT16 `bps=512 spc=1 rsvd=1 nfats=1 nroot=512 spf=64`, `data_off=49664`）：

| 文件 | 起始簇 | 大小 (B) |
|---|---|---|
| RAMDISK.IMG | 2 | 1411333 |
| BATTERY_.BMP | 2759 | 302698 |
| KERNEL.DTB | 3351 | 26464 |
| UIMAGE | 3403 | 3558000 |
| UENV.TXT | 10353 | 107 |
| README.TXT | 10354 | 5 |
| **BOOT_LOG.BMP** | **10355** | **304041** |

- `BOOT_LOG.BMP` 起始扇区 = `49664/512 + (10355-2)×1 = 10450`，连续 594 扇区（304128 B）。
- 解压后：`BM` 头，480×800，24bpp，offset=54，1152054 B。
- **本设备原厂版 md5 = `0c0b089006b5ea2845ae9fd8170a4627`**；小花 OS 版 md5 = `31210b38fa313c84784f5982bfb26c04`。两者**同为 304041 B**，这是小花 OS 能原地替换的前提（长度校验严格相等）。

### 1.3 本地备份产物

| 文件 | 说明 |
|---|---|
| `backup/boot-logo/device_BOOT_LOG.BMP.gz` | 从设备 MISC dump 的原厂开机 LOGO（304041 B） |
| `backup/boot-logo/device_BOOT_LOG.bmp` / `.png` | 解压后的 480×800「智伴」蓝紫渐变画面 |
| `backup/boot-logo/xiaohua_BOOT_LOG.bmp` / `.png` | 小花 OS 版开机 LOGO（对照） |
| `backup/boot-logo/audio/keytone1.wav` | 8000 Hz / 16-bit / mono / 0.12 s |
| `backup/boot-logo/audio/quit.wav` | 16000 Hz / 32-bit / mono / 3.28 s |
| `backup/boot-logo/audio/tts_hi_0.wav` | 32000 Hz / 32-bit / mono / 0.84 s（共 0–5 六个） |
| `backup/boot-logo/audio/poweron.res` / `.sty` | 原厂开机资源包（头 `RES\x19\r\x00...`，1217685 B） |

> 结论：**开机静态 LOGO 由 uboot 负责，始终正常，无需修复**；需要补的是 ③ 阶段的开机动画与问候音。原厂开机音效素材已全部备份在本地，不再"素材缺失"。

---

## 二、关机链对比与 `self.poweroff` 参考

### 2.1 MCP `self.poweroff` 原生链（`device/assistant/src/mcp_handler.c` + `platform_power.c`）

```c
/* mcp_handler.c:388 */
if (strcmp(name, "self.poweroff") == 0) {
    platform_power_shutdown_elegant();  // 不播预置语音（id=10 是低电提醒，曾误播）
}
/* platform_power.c:216 */
*(int *)msg = 63;        /* MSG_SHORTCUT_POWER */
*(int *)(msg + 4) = 200; /* 子码：定时关机到期 */
broadcast_msg(msg);
/* 12s 兜底线程：system("poweroff -f") */
```

**原厂行为**：launcher 收到 `63,200` → 弹「定时关机」提示 `msgbox(40,5,7)` → 进关机场景播 `shut_down.swf`(16073 B) → manager 杀应用 → 断电。12s 时窗是实测值（过短会在动画中途 `poweroff -f` 打断）。

**当前注入态问题**：`launcher_stub.c` **不接收 `broadcast_msg`**，这条广播发出去无人处理，只剩 12s 兜底硬关机 → **关机动画与提示音失效**。

### 2.2 三种关机实现路线对比

| 路线 | 代表 | 做法 | 动画/音效 |
|---|---|---|---|
| 原生广播 | MCP `self.poweroff` | `broadcast_msg(63,200)` 给原厂 launcher | 原厂有；stub 替换后失效 |
| **SIGSTOP 暂停** | **zhiban-ui `mp_cli`** | 不替换 `/usr/bin/launcher`，改 `app_running_list_set_app_info` 置 `msg_blocked=1`、清零 `wdt_deadline`、`kill(pid, SIGSTOP)`；退出时 `SIGCONT` + `msg_blocked=0` | **原厂 launcher 仍在，关机前 resume 即可恢复原生动画链** |
| 自绘直关 | xiaohua-ui / zhiban-ui `app_system_poweroff` | 显示「正在安全关机」横幅 → sync → 关背光 → `system("/sbin/poweroff \|\| poweroff -f \|\| sysrq")` | 自绘横幅，无 SWF |

> 🔑 **对 T5.8 的重要修订**：此前 PLAN §12.6.2 判断「关机动画受限于 manager 直接 reboot，不可达」。zhiban-ui 的 `mp_cli pause_launcher` 证明存在**第三条路**——保留原厂 launcher 进程但暂停它，需要原生动画时再 `SIGCONT` + 解除 `msg_blocked`。这比纯逆向 SWF 引擎成本低得多，值得作为 T5.8 的首选评估方向（但会改变当前 S1/S2 bind 替换架构，需重新评估风险）。

---

## 三、`zhiban-ui` 逆向分析

> 仓库：`https://github.com/JohnsonLiu1988/zhiban-ui`（作者「李明殊」），本地克隆在 `/tmp/zhiban-ui`。  
> 规模：`zhiban-ui/src` 约 22000 行 C（40+ 文件），ARM 静态二进制 423696 B。

### 3.1 架构与编译

- **纯 framebuffer 桌面**：`fb_gfx.c` 用 `mmap /dev/fb0`，物理 800×800，逻辑 800×480（rot=1），软件双缓冲 + `FBIOPAN_DISPLAY`，内置 stb_truetype 字形缓存（512 槽）。
- **交叉编译**：不走 buildroot，直接用 Zig 静态编译，避开了 uClibc soft-float 工具链问题：
  ```bash
  zig cc -target arm-linux-musleabihf -static -Os -s \
    -std=gnu11 -ffunction-sections -fdata-sections -Isrc -Ithird_party \
    -o build/zhiban_ui src/*.c -lm -lpthread -Wl,--gc-sections
  ```
- **部署**：`deploy.py` 生成 `run_ui.sh` + `boot_ui.sh`，追加到 `/var/upgrade/test.sh` 开机自启；等待 `goodix-ts` 与 `launcher` 就绪后再启动；把 `boot_watchdog.sh` 替换为只写存活标记的桩以禁用回退。

### 3.2 直接可复用的实现

| 模块 | 关键实现 | 对本项目价值 |
|---|---|---|
| `touch_input.c` | 直接读 `/dev/input/event2`：`KEY_HOME(102)` / `KEY_A(30)`，屏蔽 `value==2` 重复事件；`114/115/167` 交原生 msg_server | 印证我们的键码修正；`value==2` 过滤值得核对 |
| `main.c` 待机/唤醒 | 熄屏写 `brightness=0` + `bl_power=4` + `/sys/class/input/input2/bl_onoff=0`；唤醒反向恢复并**吞掉唤醒手势**防误触 | 我们 T5.6 只写了 brightness，**按键背光 `bl_onoff` 未处理**；唤醒手势吞掉也值得借鉴 |
| `main.c` 关机 | `show_power_banner` → `sync` → `usleep(800000)` → 关背光 → `/sbin/poweroff \|\| poweroff -f \|\| sysrq` | T5.8 自绘关机提示的现成模板 |
| `voice_hud.c` | **完整唤醒动画 HUD**：读 `/tmp/sair_status.json` 的 `state` + tail `/var/upgrade/xiaozhi.log` 的 `[SUB]` 字幕；7 态机（IDLE/PENDING_WAKEUP/CONNECTING/LISTENING/SPEAKING/CLEANING/POST_HOLD）；120ms 刷新的 **7 柱声波动画**；「打断并说话」「结束对话」按钮；写 `/tmp/sair_cmd.json` | **T5.7 唤醒动画可直接移植思路**（我们 stub 已有 `status_sair()` 和字幕，缺的是自绘波形 HUD 与按钮） |
| `sound_fx.c` | 纯数学生成 PCM（木鱼/叮/闹钟/骰子），经 pipe 喂给 `mp_cli pcm <sr>` 播放；另支持 HTTP MP3 下载与缓存 | 无需音频素材即可生成提示音，可用于 T5.8 音效兜底 |
| `mp_cli.c` | `vol` / `pcm` / `cap` / `pause_launcher` / `resume_launcher`；通过 `dlopen libapplib.so` 操作 `app_running_list_*` 实现 SIGSTOP 暂停 | 见 §2.2，关机链关键 |
| `ui_theme.c` | 令牌层（四套配色/间距/圆角/字号 + 5 个组合件），4×4 Bayer 抖动渐变壁纸 | 主题系统可参考，我们的 stub 走 theme.txt 热加载 |

### 3.3 无关/不选部分

ZhibanOS 自带 19 个应用页（时钟、天气、FM、绘本、电子书、老年模式、智能家居等，2.2 万行）远超本项目「替换 launcher + 识字应用」的范围；仅需抽取上述基础模块。

---

## 四、`xiaohua-os-8.17.0` 逆向分析

> 路径：`/Users/johnson/Downloads/xiaohua-os-8.17.0-gs705b-public`（小花 OS 8.17.0 分享版，目标 GS705B）。  
> 主体是**闭源二进制**（`xiaohua-ui` 1652788 B、`sair` 1666592 B、`pure_launcher` 10764 B），但安装器 `install.py`（71 KB）与 `manifest.json` 完全开放，包含大量高价值工程细节。

### 4.1 开机画面与动画（直接回答"如何获取原生开机画面和声音加载流程"）

小花 OS 把开机拆成**两段**，与 §1.1 完全吻合：

1. **静态首屏**：`payload/boot_logo/boot_logo.bmp.gz`（304041 B）→ `install.py::patch_misc_boot_logo()` 原地替换 `/dev/nand0p1` 的 `BOOT_LOG.BMP`。
   - `parse_misc_boot_logo_slot()` 严格校验 FAT16 头、文件长度必须相等、簇链必须连续、扇区不得与其他文件重叠。
   - 写前从 MISC 读回当前 LOGO 备份到 `/mnt/udisk/.stock_boot_logo.bmp.gz`，写后 md5 回读校验。
   - **这套解析算法已在本设备实测通过**（见 §1.2），我们若需定制开机 LOGO 可直接复用。
2. **开机动画**：`payload/udisk/xiaohua_boot.mp4`（1491312 B）→ `/mnt/udisk/xiaohua_boot.mp4`，由 `xiaohua-ui` 播放。**使用指南**原文：「开机时先显示原厂智伴标志，随后小花全屏播放约 5 秒的动画，结束后淡入首页。触屏就绪后轻点一下即可跳过，松手也不会误点首页。闹钟响起或唤醒小花时，动画会提前结束。夜间安静模式下动画不出声。」
3. **音效**：`payload/upgrade/say_hi_wav/tts_hi.wav`（53804 B，安装时复制为 `tts_hi_0..5.wav`）与 `quit.wav`（28204 B）→ `test.sh` 用 `mount --bind /var/upgrade/say_hi_wav /usr/local/resource/say_hi_wav` 覆盖原厂问候/退出音。

> 💡 **关键启示**：不需要逆向闭源 SWF 引擎也能做出可跳过的开机动画——放一个 MP4 + 自绘淡入首页即可；声音用 `mount --bind` 替换 `say_hi_wav` 目录即可复用原厂播放链。

### 4.2 启动与守护链

| 文件 | 机制 |
|---|---|
| `test.sh` | 开机入口：可选 telnetd → `boot_watchdog.sh --boot` → bind `say_hi_wav` → 可选 xwebd → `sleep 16` 后拉起 `xiaohua-ui -d` |
| `boot_watchdog.sh` | 崩溃计数 `.boot_crash_count`，3 次失败自动把注入文件移到 `.xiaohua-recovery` 并重启回原厂；开机 120s 后写 `.boot_alive_marker` 视为健康 |
| `pure_launcher` | 极小的 launcher 替身（10764 B，zig clang 19 编译），消息循环 + `execv /usr/bin/launcher`，含 `Clean poweroff requested -> waiting key release & powering off`（真正恢复 `/usr/bin/launcher` 后 `poweroff -f`） |
| `install.py` | 完整 ADB 装机器：机型指纹校验、manifest sha256/md5 校验、原子安装、备份/还原原厂、MISC LOGO 安全替换 |

### 4.3 与本项目方案对比

| 维度 | 本项目（stub） | zhiban-ui | xiaohua-os |
|---|---|---|---|
| 替换方式 | `mount --bind` 覆盖 `/usr/bin/launcher` | `SIGSTOP` 暂停原厂 launcher | `pure_launcher` 替身 + 恢复原厂 launcher 关机 |
| 崩溃回退 | `.boot_crash_count` + wrapper `DISABLE_B` | 禁用 watchdog | `boot_watchdog.sh` 自动恢复 |
| 开机动画 | 无（只有 uboot LOGO） | 无专门动画 | `/mnt/udisk/xiaohua_boot.mp4` (~5s 可跳过) |
| 关机 | 12s 兜底 `poweroff -f` | 自绘横幅 + poweroff | 恢复原厂 launcher 后 `poweroff -f` |
| 唤醒动画 | 文字状态 | `voice_hud.c` 自绘 7 柱波形 | 内置（闭源） |

---

## 五、结论与对 T5.7 / T5.8 的修订建议

### 5.1 素材不再缺失（修正此前评估）

此前 PLAN §12.6.2 记「音效素材缺失（poweron/、poweroff/ 目录为空）」，实测已推翻：
- `poweron` 目录并非空，含 `poweron.res`(1.2 MB) + `poweron.sty`；
- 设备上有 `key_tones/keytone1.wav`、`say_hi_wav/quit.wav`、`say_hi_wav/tts_hi_0..5.wav`；
- 小花 OS 另有 `xiaohua_boot.mp4`、`tts_hi.wav`、`quit.wav`。
以上均已备份在 `backup/boot-logo/`。

### 5.2 T5.7 唤醒动画（中难度）— 建议直接移植 `voice_hud.c` 思路

stub 已有 `status_sair()` 和字幕渲染，只需在 `draw_ui()` 增加：
1. 状态细分（PENDING_WAKEUP / CONNECTING / LISTENING / SPEAKING / POST_HOLD）；
2. 120ms 周期刷新的 7 柱正弦声波自绘；
3. 「打断」「结束对话」触摸区域（复用现有触摸坐标解析）。
不需接 SWF 引擎，成本可控、观感为自绘降级但功能完整。

### 5.3 T5.8 开关机动画音效（高→中难度，重新评估）

新增三条比「逆向 SWF 引擎」更廉价的可选路径：

| 方案 | 开机 | 关机 | 风险 |
|---|---|---|---|
| **A：最小可用（推荐先做）** | uboot LOGO 已正常；stub 启动后自绘 3–5s 静态/帧动画 + 播已备份 `tts_hi_0.wav`（经 `platform_media_play_file`） | 收到 `63,200` 或 poweroff 前自绘「正在关机」横幅 + 播 `quit.wav` + 关背光 | 低，不改 bind 架构；但需给 stub 加消息接收或由 sair 写触发文件 |
| **B：复用 MCP 关机链** | — | 让 stub 监听 sair 写 `/tmp/shutdown_req`（由 `platform_power_shutdown_elegant` 附带），播完动画再 `poweroff -f` | 中，需改 sair + stub，与 12s 兜底线程时序对齐 |
| **C：切 SIGSTOP 暂停架构** | resume 原厂 launcher 播 `start.swf` | resume 原厂 launcher 播 `shut_down.swf` | 高，推翻 S1/S2 bind 架构，需重跑 Phase 6 全量回归 |

**建议顺序**：先 A（+t5.7 复用同一套自绘波形/横幅框架），再视效果决定是否做 B；C 仅在用户强烈要求「100% 原厂动画」且愿意承担架构变更时才考虑。

### 5.4 顺手可补的 T5.6 增强

zhiban-ui 实证熄屏还写 `/sys/class/input/input2/bl_onoff`（按键背光），并在唤醒时吞掉唤醒手势防误触。当前 stub 的 T5.6 只恢复 LCD 背光，后续可补上按键背光与手势吞掉（低风险）。

---

## 六、参考文件索引

- 本设备：`/dev/nand0p1` (MISC FAT16)、`/usr/local/resource/poweron/`、`/usr/local/resource/say_hi_wav/`、`/usr/local/resource/key_tones/`、`/usr/local/resource/swf/`
- 本项目：`device/assistant/src/mcp_handler.c`、`platform_power.c`、`device/launcher-stub/launcher_stub.c`
- zhiban-ui：`src/main.c`、`src/touch_input.c`、`src/voice_hud.c`、`src/sound_fx.c`、`src/fb_gfx.c`、`mp_cli/mp_cli.c`、`deploy.py`
- xiaohua-os：`install.py`、`manifest.json`、`payload/upgrade/test.sh`、`payload/upgrade/boot_watchdog.sh`、`payload/upgrade/pure_launcher`、`使用指南.md`

---

## 七、T5.8 落地：三开源项目借鉴对照（2026-12-22）

用户要求「借鉴提供过的三个开源产品的实现」，对齐如下：

| 项目 | 借鉴点 | 本项目落地 |
|---|---|---|
| **xiaozhi-zhiban-1x** | ① 原厂音效素材 `say_hi_wav/tts_hi_0..5.wav`、`quit.wav`、`keytone1.wav`；② `use_limit.c` 2026-08-31 提示音人声被无 AEC ASR 误判唤醒的死循环教训 | 全部 8 个 WAV 补备到 `backup/boot-logo/audio/`；`sound_fx.c` 起播写 `/tmp/fx_guard`，sair `fx_guard_active()` 在播放 4.6s + 播后 1.2s 内静默拦截唤醒 |
| **zhiban-ui** | `mp_cli.c` 的 `libaudio_service_api!audio_track_create/init/play/write_data/flush/stop/delete` 链路；自绘 framebuffer 关机横幅 | 新增 `device/launcher-stub/sound_fx.c/.h`（PCM 16/32-bit mono 解析 + int32 分块送 audio_service）；stub `fx_draw_overlay()` 自绘开机/关机横幅与 7 柱声波 |
| **xiaohua-os** | `test.sh` 复用原厂 `say_hi_wav` 问候/告别音 + `xiaohua_boot.mp4` 约 5s 可跳过开机动画 | stub 3.5s 可跳过开机动画（点按任一触摸区跳过）+ 随机 `tts_hi_0..5.wav` 开机问候；不替换 `/usr/local/resource`，不动 bind 架构 |

### 7.1 事件与音频链路

```
sair 新会话 ── fx_event_notify("wake") ──┐
sair 优雅关机 ─ fx_event_notify("shutdown")┼─> /tmp/fx_event ─> stub fx_event_poll()
sair 启动 ───── 无（stub 自主 boot）      │                    ├─ wake: tts_hi_0.wav (0.84s)
                                         └────────────────────├─ shutdown: 横幅 + quit.wav (3.28s)
                                                              └─ boot: 3.5s 动画 + 随机 tts_hi_0..5.wav
stub sound_fx.c ── audio_track_* ──> audio_service (pid 176) ──> speaker
                └── /tmp/fx_guard ──> sair on_wakeup_event() 静默拦截
```

### 7.2 实测结论

- `tinyplay` 直占 ALSA 会阻塞（audio_service 已占用）；`audio_track_*` 实测 8000/16000/32000 Hz 全部 `FX_OK/FX_DONE`，与 TTS 共存。
- `start.swf` 含内嵌流音频（SoundStreamBlock，106 帧 @24fps ≈ 4.4s）；**修订（2026-12-22 09:05 实测 SWF tag 解析）**：`shut_down.swf` 同样带 SoundStreamHead/Block（111 帧 ≈ 4.6s），并非旧结论所称"无音轨"，告别音另由 `quit.wav` 提供；`recognize.swf` 80 帧 ≈ 3.3s 无音频。
- 原厂 `libcommonui.so` 引用 `/usr/local/resource/say_hi_wav/tts_hi_%d.wav`、`SAY_HI`、`/usr/local/resource/key_tones/keytone1.wav`，调用 `sound_sys_tone_play`（定义于 `libmsg_server_api.so`）。
- 未采用方案 C（SIGSTOP 恢复原厂 SWF）：需推翻 S1/S2 bind 架构并重跑全量回归，成本高；当前自绘降级已覆盖可见/可闻体验。
- **原厂 SWF 对齐决策（2026-12-22 09:10，用户确认）**：原厂动画链为 `libeasy_swf.so`(5KB) → `flash_control_init` → `dlopen("libmmmfp.so")`(1.4MB swfdec) → `swfdec_open/cmd/push_event`，依赖 `libapplib.so` timer/`quit_app` 与 `libgui.so` 画布；原厂 launcher 在 `.text` `0x150c0/0x150d8`（poweroff）与 `0x15750/0x15768`（poweron）调 `easy_swf_open/play`，`0x15924` 轮询 `easy_swf_get_status()==1`。**决定不对齐**：libmmmfp 1.4MB + 解码缓冲会破坏 stub ~568KB 内存优势；需引入 applib/gui 消息循环且 `easy_swf_play` 失败会调 `quit_app` 杀进程；SWF 内嵌音轨会与已校准的原厂 `sound_sys_tone_play` 通道叠加。保留并增强自绘动画。
- **物理关机键链路**：`msg_server._onoff_key_proc` 捕获 onoff 长按（dmesg `_key_get_input_event_drv_keyval 244 1/2`、`onoff long pressed`）并广播给原厂 launcher；stub 替换 launcher 后链路断，改为 stub 直读 `/dev/input/event0` 检测 KEY_POWER(116)/244 长按 ≥1.2s 触发 `fx_shutdown_start()`。MCP 关机路径则去掉 `fx_event_notify("shutdown")`，只保留 sair TTS 告别语，消除与 `quit.wav` 重叠。
- **§7.1 示意更新（T5.8.2 后）**：物理键走 `quit.wav` + 3.8s 后 `/sbin/poweroff -f`；MCP 走 `shutdown_screen`（无 `quit.wav`）+ 5s 后 `/sbin/poweroff -f`，物理键与 MCP 两路实测均闭环。

---

## 八、T5.2 系统弹窗：只读调研与路线建议（2026-12-22）

> 触发：T5.3 三项面板实测通过后，按 TODO 顺序推进下一项 P2「系统弹窗（低电/升级/告警）」。本轮仅调研，不改设备二进制。

### 8.1 原厂弹窗链路（静态逆向证据）

| 环节 | 实体 | 证据 |
|---|---|---|
| 数据源 | `/sys/class/power_supply/battery/{capacity,status,voltage_now,current_now,charge_type,temp}`、`/sys/monitor/usb_port/status/charger_connected` | 实测 `capacity=100`、`status=Full`、`voltage_now=4177000`、`charger_connected=1` |
| 广播者 | `/usr/bin/msg_server` | 含 `[msg_server] MSG_LOW_VOLTAGE vol:%d`、`cnt:%d vol:%d`、上述 sysfs 路径与 `_broadcast_msg`；`broadcast_msg` PLT `0x11f14`，5 处调用中消息号常量 `0x1a9` 多次出现（具体 MSG_LOW_VOLTAGE 编号尚未最终确认） |
| 弹窗渲染 | `/usr/lib/libcommonui.so` | 符号 `msgbox_proc_sys` / `msgbox_create` / `msgbox_load_style` / `msgbox_paint` / `g_msgbox`；字符串 `MSG_LOW_VOLTAGE to create obj`、`get resource group MSGBOX_RESGROUP failed!`、`power_get_battery_voltage/cap`、`power_get_charge_status`；`msgbox_proc_sys` 处理 `msg63/子码200` → `msgbox(40,5,7)`（定时关机弹窗，已由 T5.8 绕开） |
| 接收者 | 原厂 `/usr/bin/launcher` | 由 `applib_init` + `get_msg` 消息循环调用 `msgbox_proc_sys`；stub 替换后弹窗主体消失 |

**关键架构事实**：stub **已经具备 `applib_init(argc, argv)` + `get_msg(buf)` 消息循环**（`launcher_stub.c` 行 1971/1982，`handle_msg` 处理 `0x233` 字幕与 `0x231` 清屏）。因此接入 applib 广播**不需要重建消息循环**，只需扩展 `handle_msg`；难度由「高」降为「中」。

### 8.2 三参考项目做法对比

| 项目 | 实现 | 可借鉴点 |
|---|---|---|
| `xiaohua-os` / `xiaohua-ui` | 直接轮询 sysfs（`capacity` / `voltage_now` / `current_now` / `status` / `charge_type` / `temp` / `real_capacity`），持久化 `/var/upgrade/ui_power.json`；`standby` 含 `low_bat_guard`、`low_bat_warned`、`crit_countdown_sec`、`auto_poweroff_min`、`bat_off_sec`/`ac_off_sec`；Web UI 显示电量与充电状态 | **低风险折中范本**：不依赖 applib 消息号，用 `low_bat_warned` 防重复告警 + 临界倒计时 |
| `zhiban-ui` | `app_sysmon.c` 仅绘制电池电量条，`app_settings.c` 提供安全关机/睡眠按钮，无系统弹窗 | 状态区展示即可，不做弹窗 |
| `xiaozhi-zhiban-1x` | `xwebd.c` 诊断项读电量/电池电压，无弹窗 | 无 |

### 8.3 路线对比与推荐

| 路线 | 做法 | 优点 | 风险/成本 | 结论 |
|---|---|---|---|---|
| **A 低风险折中（推荐）** | 参照 `xiaohua-ui`：stub `ui_thread` 1s 轮询 sysfs，低电（如 ≤20% 且未充电）或充电状态变化时自绘顶部提示条（避开字幕区），`low_bat_warned` 去重、临界倒计时；面板侧显示电量/升级提醒 | 不改消息循环、不需逆向资源组、无 CI 之外风险；参考项目已验证 | 与原厂弹窗文案/样式不完全一致 | ✅ 建议采用 |
| **B 完整逆向对齐** | 在 `handle_msg` 扩展 `MSG_LOW_VOLTAGE` 等消息号，复现 `msgbox_proc_sys` + `MSGBOX_RESGROUP` 文案与样式 | 观感与原生一致 | 需先抓包确认消息号与弹窗资源文案，引入 libcommonui 样式/资源组依赖；可能重新引入 applib 弹窗与字幕争抢 | 备选，工作量中等 |

**待用户决策**：是否按路线 A 实施 T5.2（需 CI 编译 + 部署一版，重启验证）；或先保持现状待有明确弹窗触发场景再做。

---

## 九、定时开关机：原厂与竞品调研及可行性评估（2026-12-29）

> 触发：用户要求支持定时开关机，实现前先评估竞品与原厂实现。本节仅调研与方案评估，不含设备二进制改动。

### 9.1 原厂实现（智伴 1X 固件实测）

| 能力 | 证据 | 交互形态 |
|---|---|---|
| **定时关机** | `/usr/lib/setting.so` `settings_scene_timed_shutdown.c`、`systime_set_timed_shutdown_time`；`/usr/local/resource/setting/s800480_style_1/settings_zh_CN.str` | 设置菜单独立项「定时关机」，选项为 `15分钟 / 30分钟 / 45分钟 / 1小时`；到期经 `libsystime_api.so` 广播 `MSG_SHORTCUT_POWER(63,200)`，由原厂 launcher 弹 `msgbox(40,5,7)` 并播 `shut_down.swf` → manager 断电 |
| **空闲关机 / 屏保时间** | `settings_scene_idle_shutdown.c`、`systime_set_auto_standby_idle_time` | 选项 `10秒 / 30秒 / 1分钟 / 5分钟`，属无操作息屏/待机，非整机断电 |
| **闹钟（RTC 硬件唤醒）** | `/usr/lib/libsystime.so` `alarm.c`：`/dev/rtc0` + `RTC_ALM_SET`/`RTC_AIE_ON`、`/sys/power/wakeups/wken_alarm`、`/sys/class/rtc/rtc0/alrm_pending`；`/usr/bin/mqtt_custom_server` `AI_SetAlarm_json` | APP/语音设闹钟，由 ATC2603C RTC alarm 在关机态唤醒系统；`libsystime.so` 还提供了 `systime_forbid_timed_shutdown`、`/tmp/alarm` 持久化 |
| **定时开机** | 全量字符串检索 `setting.so` / `libsystime_api.so` / `mqtt_custom_server` | **原厂无用户可见的定时开机 UI**，RTC alarm 仅服务于闹钟/定时关机链路 |

### 9.2 竞品实现

| 项目 | 定时关机 | 定时开机 | 备注 |
|---|---|---|---|
| **小花 OS 8.17.0**（同硬件） | 无整机定时关机；仅「睡眠定时」5s–12h 停止播放（重启清除）、「一分钟后自动息屏」；`xiaohua-ui` 有 `bat_auto_poweroff_min` 低电自动关机保护 | 无 | 闹钟响铃可提前结束开机动画；关机/重启须 20s 内二次确认，防语音误触 |
| **zhiban-ui**（开源） | 无；`app_settings.c` 仅安全关机/睡眠按钮 | 无 | `app_sysmon.c` 仅展示电量条 |
| **行业同类**（小爱/牛听听/火火兔） | 普遍提供睡前定时关机（15/30/60 分钟） | 少数支持，依赖 RTC alarm 唤醒 | 关灯/定时关机不影响语音唤醒是常见诉求 |

### 9.3 本设备硬件与现有链路可行性（实测）

- `/sys/class/rtc/rtc0/wakealarm` 可读写（当前 `2145916800`，2038 哨兵值），`/proc/driver/rtc` 报 `alarm_IRQ: yes`；
- `/proc/interrupts` 有 `193: atc2603c RTC alarm`，`/sys/class/rtc/rtc0/device/power/wakeup = enabled`；
- `/sys/power/wakeups/wken_alarm` 存在且当前为 `0`（原厂 `libsystime.so` 设闹钟时会置 1）；
- 时间语义沿用已验收约定：内核 RTC 存北京时间语义 epoch、`TZ=UTC0`、`hwclock -w` 二次补写；
- 关机链已闭环：stub `fx_shutdown_start()` 自绘关机横幅 + 3.8s 后 `/sbin/poweroff -f`，不经过已失效的原厂 `63,200` 广播。

**结论**：定时关机属纯软件轮询，低风险；定时开机在硬件/内核层具备条件，但必须真机验证 `poweroff -f` 后 RTC alarm 是否保留并在到点时唤醒开机，才能开放 UI。

### 9.4 推荐落地方案（分两步，待确认）

1. **第一步：定时关机**
   - 设备端设置中心新增「定时关机」卡，选项对齐原厂 `关闭 / 15 / 30 / 45 / 60 分钟`；面板侧可同步提供同一状态源。
   - 状态持久化到 `/var/upgrade/.power_schedule.json`（或 xwebd 持久键），重启不丢；由 launcher `ui_thread` 低频检查到期，复用 `fx_shutdown_start()` 走已验收的关机流程。
   - 到期前 30s 在 dashboard 显示倒计时提示；用户可随时选「关闭」取消；OTA/升级期间推迟执行。
2. **第二步：定时开机（先做 RTC 实测）**
   - 先做一次「2 分钟后自动开机」裸机实验：`echo 1 > /sys/power/wakeups/wken_alarm` + 写 `/sys/class/rtc/rtc0/wakealarm` + `hwclock -w` + `/sbin/poweroff -f`，观察是否自动上电、开机后 `alrm_pending` 与 `wakealarm` 状态。
   - 通过后再在设置页提供「每日定时开机」时间设置；开机后清除一次性 alarm 防重复唤醒，并要求 RTC 已对时（`time(NULL) >= 2020`）才允许启用。
   - **互斥约束**：原厂 `libsystime.so` 的语音闹钟也占用同一个 RTC alarm，定时开机与闹钟须统一由单一 owner 管理或显式互斥，避免互相覆盖。

### 9.5 优先级实施方案（2026-12-29 确定）

按用户确认的优先级：**P0 低电保护 → P1 定时关机 → P2 定时开机（验证驱动）**。

#### P0 低电保护（已落地，2.3.54-dev.845+b7b8ab0）

| 维度 | 设计 |
|---|---|
| 权威态 | xwebd `/var/upgrade/xwebd_persist.conf` 新增 `low_bat_guard`（默认 1），经 `/api/services`（`power.low_bat_guard.enabled`）与 `/api/services/toggle` 暴露；设备设置中心、面板服务页、底层 `xwplug_battery` 插件共用同一开关 |
| 生效条件 | 仅放电且未充电（`status` 非 Charging/Full 且 USB/Wall online 均为 0）；开机动画、关机流程、充电动画期间跳过；插线立即解除预警与危急计数 |
| 预警级 | `capacity ≤ 20%` 或 `voltage_now ≤ 3.55V` → dashboard 应用卡片与字幕区之间显示轻量橙红提示条「电量低，请及时充电」，滞回解除（>25% 且 >3.65V）避免边界抖动刷屏 |
| 危急级 | `capacity ≤ 5%` 或 `voltage_now ≤ 3.35V` 连续 2 次（≈2s 防抖）→ 写 `/tmp/.low_bat_shutting_down` + `lowbattery.log`，调用 `fx_shutdown_start()` 自绘关机横幅 + `quit.wav` + `/sbin/poweroff -f`（绝对路径绕过 `/var/upgrade/poweroff` 伪低电拦截脚本） |
| 底层兜底 | `xwplug_battery` 保留原 `≤3.35V` 连续 2×30s 写 `/tmp/sair_cmd.json`、150s 裸关机兜底；读同一 `low_bat_guard`，关闭时完全停发关机命令；检测到 `/tmp/.low_bat_shutting_down` 时跳过重复命令 |
| 入口 | 主设置页顶栏「电源」按钮 → 「电源与定时」子页：电池实时状态（百分比/电压/充放电）+「低电保护」开关；面板「服务与功能」同步开关 |

#### P1 定时关机（已落地，2.3.54-dev.849+e640df6）

- 与 P0 同一「电源与定时」子页，选项对齐原厂 `关闭 / 15 / 30 / 45 / 60 分钟`；
- deadline（epoch 秒）持久化到 xwebd，重启仍在倒计时内则继续执行，过期自动复位；
- 到期前 30s 在 dashboard 显示倒计时提示，到期复用 `fx_shutdown_start()`；升级/开机动画期间推迟；随时可选「关闭」取消；面板同步展示与取消；
- 关机前先 `killall` 持有 `/mnt/udisk` 日志 fd 的后台进程并 `sync()` + `umount`/lazy detach，再走 `/sbin/poweroff -f`。

#### P2 定时开机（裸机实测：硬件 RTC 唤醒成功，但进入 charger 模式，暂不开放 UI）

2026-12-29 2 分钟档实测（定时关机 deadline = now+120s，RTC `wakealarm = now+140s`、`wken_alarm=1`）：

| 观测项 | 结果 |
|---|---|
| 断电后自动上电 | ✅ 成功：定时关机断电后约 20s 设备自动上电，`wakealarm` 到期自动清零、`wken_alarm` 归 0 |
| 启动模式 | ❌ `/proc/cmdline` 出现 `androidboot.mode=charger`，dmesg `owl bootmode: charger`；正常软重启无该参数 |
| 文件系统与服务 | ❌ `/mnt/udisk`（nand0p6）未挂载、`/tmp/launcher_status.json` 不存在，launcher/sair 未自启，仅 `manager` + `xwebd` 存活 |
| 结论 | 硬件 RTC alarm 在断电后仍可唤醒上电，但 bootloader 以 **charger 模式**启动，原厂不会正常进入桌面；要交付定时开机必须额外做 charger 模式引导（挂载 udisk + 拉起 launcher/sair，且需区分「RTC 唤醒」与「插充电器开机」），风险与改动面超出当前验证范围，故按「验证驱动」原则暂不开放 UI |

后续「指定时间点（如 22:15）」定时关机/开机的分阶段设计见 `docs/DESIGN-定时开关机指定时间点评估.md`。

### 9.6 主要风险

- 设备完全断电（拔市电且电池耗尽）时 RTC alarm 无法触发定时开机；
- RTC 复位（2018-01-01）后定时开机时间不可信，须先完成网络对时；
- **RTC alarm 唤醒上电进入 `androidboot.mode=charger`**，需 charger 模式引导才能恢复桌面，是 P2 当前阻塞点；
- 关机动作若与热更新/升级重叠会破坏产物，必须加升级期守卫。

---
