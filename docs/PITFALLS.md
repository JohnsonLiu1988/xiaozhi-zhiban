# 智伴 1X 开发踩坑手册（任务前必读）

> **用途**：每个任务动手前先扫一遍本文档，避免重复踩坑。这里只记录**实测验证过**的坑和"反直觉"事实——
> 凡是"看起来应该 X、实际是 Y"的，都在这里。新增坑请按统一格式追加，并标注日期与验证方式。
>
> **维护规则**：
> - 每条必须写明【现象】【根因】【正解】【验证方式】，可复现；
> - 推断未经实测的，标注 `⚠️ 推断，待实测`，实测后改为 `✅ 实测`；
> - 被实测推翻的旧结论也要保留（标注 `❌ 已作废`），防止后人重新走回老路。

---

## 0. 黄金法则（血泪总结）

1. **不要相信 fork 的常量值，只相信设备的原始事件。** 1x fork 的代码可以参考结构，但键码/地址/超时/寄存器值必须在本机实测。
   > 2026-12-21 音量键事故：照搬 fork 的 `GOODIX_KEY_VOLUP=242/243`，本机实际上报 `115/114`，白改一轮 + 一次 CI 构建。
2. **抓原始输入事件用 `cat /dev/input/eventX` + Python 解析 `input_event`，不要靠猜。** 设备无 `getevent`，但 `hexdump`/`cat` 可用。
3. **`xiaozhi.log` 是链路断裂定位的第一现场。** 按键有没有进 sair、走了哪条分支，日志里一目了然；"日志里没有"本身就是关键证据。
4. **屏幕显示值 ≠ 实际值。** 排查时同时看三处：`/tmp/sair_config.json`、`/tmp/volume_osd`、`/dev/fb0` 截图，三者不一致说明有环节没刷新。
5. **语音能调、按键不能调 → 问题一定在按键输入链路，不在 sound 库。** 善用"能工作的路径"做对照，快速缩小范围。
6. **本地 Mac 无法完整编译**：用桩头文件做语法验证，真构建一律走 GitHub Actions；产物必须核验 `e_flags=0x05000200`（soft-float）。
7. **"条件不满足而跳过动作"时，绝不要清除状态标志。** 标志 = "欠着一个待办"，清了就永远漏做。两种情况都要验证：动作发生时、以及"本该发生却被跳过"后条件重新满足时（见 §4.4 黑屏坑）。
8. **原地覆盖设备上的可执行文件：先停进程，再 `cat >`，最后 reboot。** 直接 `cat >` 报 `Text file busy`（进程映射中）；`adb shell nohup &` 起的后台进程会随会话被杀，别指望它恢复守护（见 §4.5/§4.6）。

---

## 1. 输入设备与按键

### 1.1 音量键真实键码是 115/114，不是 242/243 ✅ 实测（2026-12-21）

- **现象**：物理音量键按了屏幕 VOL 不变、OSD 不显示；语音助手调音量却正常。
- **错误推断链**（❌ 已作废，别再走）：
  1. 曾推断音量键走 `event0`（atc260x_onoff，msg_server 占用），需跨 sair/msg_server 改动——**错**。
  2. 修复 commit `ff5b50b` 照搬 1x fork 的 `GOODIX_KEY_VOLUP=242/VOLDOWN=243`——**错**，事件被 `touch_key.c` 全部过滤丢弃。
- **实测根因**：`cat /dev/input/event2` 抓原始事件，物理音量+上报 **`code=115` DOWN/UP**（音量-=114），与 `INJECT_KEY_VOLUP/DOWN` 同值。
- **正解**：`xiaozhi_config.h` 主键码改 `115/114`，保留 `GOODIX_KEY_VOL*_1X=242/243` 兼容；`touch_key.c` 过滤 + `main.c:on_key_event` 两组都放行。
- **验证**：重启后按 3 次音量+，日志出现 `code=115 → 音量键+ -> 16/20/24`，config 与 OSD 同步到 24。
- **顺带教训**：`/proc/bus/input/devices` 的 KEY 位掩码（`c0040` → 242/243）**不等于**驱动实际发出的键码，实测为准。

### 1.2 输入设备映射（GS705B 实测）

| 设备 | 名称 | 用途 | 备注 |
|------|------|------|------|
| event0 | atc260x_onoff | 电源键 | 由 `msg_server` 独占打开 |
| event1 | accelerometer | 加速度计 | EV_ABS |
| event2 | goodix-ts | 触摸屏 + 虚拟按键 | sair `touch_key.c` 监听此设备 |

- 顶部触摸键 HOME=`102`、BACK=`30`；音量+=`115`、音量-=`114`（见 1.1）。
- 顶层触摸键经 `msg_server` 另有 IPC `type=0x39`（唤醒按钮），与 goodix 键码是两条独立路径。

### 1.3 HOME 键在 Idle 态"无反应"是预期行为 ✅

- `main.c:process_pending_key` 对 HOME/BACK 的处理：只有 `Speaking/Connecting/Listening` 态才中止会话，`default`（Idle/待机）态直接 break。
- 所以待机时按 HOME 没反应**不是 bug**；HOME 键的语义是"打断会话"，不是"回桌面"。

### 1.5 HOME 键两态语义：会话态打断 vs 熄屏态点亮 ✅ 实测（2026-12-21，T5.6）

- **§1.3 只在"亮屏 Idle"下成立**：待机**亮屏**时按 HOME 没反应是预期（会话键语义）。但**熄屏**态（`brightness=0`）按 HOME 应点亮回主屏——原厂有此功能，用户反馈注入态失效。
- **根因（两头都不点亮）**：熄灭是 stub 自待机（`standby screen off`，owner 全 0），sair 的 `display_ctrl` 认为自己没息屏 → HOME 键的 `display_ctrl_notify_input()` 返回 0 不点亮；按键透传到 `process_pending_key` 的 Idle `default:break` 又无动作；stub 活动检测里**没有 HOME 信号**（音量有 OSD、触摸有 0x39 IPC→状态变化，唯独 HOME 什么都没产生）。
- **正解（T5.6）**：`on_key_event` 的 HOME 分支写 `/tmp/key_activity`（sair 侧 `key_activity_notify()`），stub 的 `key_activity_poll()` 轮询该文件并入 `active` 检测 → 复用已验证的 `active → 退出待机 → bl_set` 点亮链路。与音量 OSD 同构，不动会话打断语义。
- **验证**：待机熄屏后按 HOME「O」→ 屏幕点亮回主 UI；会话中按 HOME 仍能打断（回归 T4.x）。
- **教训**：判断"某键无反应是否 bug"必须先分清**屏幕状态**（亮屏 Idle / 熄屏待机 / 会话中）；同一个键在不同态语义不同，笼统写"无反应是预期"会漏掉熄屏场景。

### 1.4 抓按键事件的正确姿势

```bash
# 设备无 getevent/od/timeout，但有 cat/hexdump/busybox
adb shell 'cat /dev/input/event2'   # 配合本地 Python 解析 16 字节 input_event
# struct: <iiHHI> = tv_sec, tv_usec, type, code, value
# 只关心 type==1(EV_KEY) 且 value in (0,1,2)
```
- 注意：`cat` 会阻塞，抓取脚本要设超时并 kill 子进程，否则后台线程卡在 `read()` 退不出。

---

## 2. 音量 / OSD

### 2.1 音量是 11 档 {0,4,8,...,40}，步进必须 4 ✅

- 原生 sound 库会把音量量化到 4 的倍数，`±1/±2` 会被 `ceil(v/4)*4` 弹回原值，表现为"按键无效"。
- 物理键与 MCP 语音工具统一走 `volume_adjust(±VOLUME_STEP)`（`api_server.c`），写 `/tmp/volume_osd` 供 stub 显示。

### 2.2 音量显示的两个数据源（别混）

| 显示位置 | 数据源 | 读取函数 |
|---------|--------|---------|
| 状态栏 `VOL:N` | `/tmp/sair_config.json` 的 `"volume"` | `launcher_stub.c:status_volume()` |
| 音量 OSD 弹窗 | `/tmp/volume_osd`（内容 `"音量 单调时钟ms"`） | `launcher_stub.c:vol_osd_poll()` |

- 两者都应随 `volume_adjust()` 更新。只改一个会导致"屏幕显示旧值"的假象。

---

## 3. 构建与验证

### 3.1 本地 Mac 无法完整编译，语法验证靠桩头文件 ✅

- 缺 `mqueue.h` / `sys/prctl.h` / `linux/input.h`，桩在 `/tmp/stub-mock/`（临时，重建见下）。
- `main.c` 的 `uc_mcontext.arm_pc`/`arm_lr`/`arm_sp`、`sched_setscheduler`、`mount(5参数)` 报错是 **macOS/Linux 平台差异**，与业务改动无关，可忽略。
- 真构建只走 GitHub Actions（push `develop` 触发 `build-and-sync`）。

<details>
<summary>桩头文件最小内容（/tmp/stub-mock）</summary>

```c
// mqueue.h
typedef int mqd_t;
struct mq_attr { long mq_flags, mq_maxmsg, mq_msgsize, mq_curmsgs; };
// sys/prctl.h
#define PR_SET_NAME 15
int prctl(int, ...);
// linux/input.h
struct input_event { struct { long tv_sec; long tv_usec; } time;
                     unsigned short type, code; int value; };
#define EV_KEY 0x01
#define EV_ABS 0x03
#define BTN_TOUCH 0x14a
```
</details>

### 3.2 产物核验三件套 ✅

1. md5 与设备端一致（`md5sum` / macOS `md5 -q`）；
2. `e_flags=0x05000200`（Python 读 ELF 偏移 36:40）——**soft-float，错了会 hard fault**；
3. `strings` 确认新符号/日志串存在。

### 3.3 分支与 CI 流程 ✅

- 本地在 `dev` 分支开发，`origin/develop` 常有 CI 自动提交的产物 commit（领先）。
- 提交前标准动作：`git stash` → `git rebase origin/develop` → `git stash pop` → `git commit` → `git push origin dev:develop`。
- CI run 用 `gh run list --branch develop` 找 ID，`gh run view <id> --json status,conclusion` 查结果，产物用 `gh run download <id> -n firmware -D <dir>`（注意产物在 `assistant/build/sair` 子目录）。

---

## 4. 部署与运行

### 4.1 sair 被 kill 后不会自动拉起，必须整机 reboot ✅

- `resp` 只守护 launcher（stub），不守护 sair；sair 由 patched `manager` 在开机时拉起。
- 运行时 `killall sair` 后 manager 不会重拉 → 更新 sair 后必须 `adb shell reboot`，等 manager 按开机流程拉起新二进制。
- 更新前先备份当前 sair（如 `cp sair sair.bak-xxx`），并记录 md5。

### 4.2 部署通道与回退 ✅

- PATH 注入 `/var/upgrade` + manager wrapper + `mount --bind` 实现 launcher 替换。
- `DISABLE_B` 回退开关；完整备份在 `backup/device-snapshot-20261221-1835/`（含 `restore.sh` / `verify.sh`），出问题随时恢复。
- vfat 上文件必须 LF 换行，否则 `#!/bin/sh\r` 报 not found。

### 4.3 更新 launcher_new 必须原地覆盖 ✅

- 用 `cat tmp > launcher_new` 或重新 bind，否则 resp 拉起旧 inode。

### 4.4 待机熄屏后语音唤醒，会话结束永久黑屏 ✅ 实测（2026-12-21）

- **现象**：stub 待机熄屏后口播「智伴智伴」，语音/TTS 全程正常（`type=0` 唤醒、云端有响应），但屏幕一直黑，`brightness=0`。用户会误以为"唤醒没生效"。
- **根因**：sair 管 `bl_power`、stub 管 `brightness`，靠 `/var/upgrade/.display_owner` 互斥。时序：
  1. `19:45:56` stub 熄屏 → `bl_set(0)`、`g_bl_off=1`、`g_bl_saved=400`；
  2. `19:46:17` 语音唤醒，owner 仍占用（`session=1`）→ stub 的 `draw_ui()` 恢复块**故意跳过 `bl_set()`**（避免与 sair 的 bl_power 打架），
     却**无条件把 `g_bl_off=0` 清零**；
  3. `19:46:42` owner 释放 → 恢复条件 `g_bl_off && !owner_is_active()` 因 `g_bl_off=0` 永远不成立 → `brightness` 永久停在 0。
- **正解**：owner 占用期间**保留 `g_screen_off`/`g_bl_off` 标志不清零、不写 brightness**，等 owner 释放后下一帧 `draw_ui()` 才 `bl_set(g_bl_saved)`。改 `launcher_stub.c:draw_ui()` 恢复块（commit `443d8b7`）。
- **验证（2026-12-21 20:01 真机复现通过）**：
  - CI run `50794200684` 构建，launcher_new md5 `28d014e8...`（源码 md5 匹配）；19:51 resp 拉起新 stub（pid 447）。
  - 复现全过程（`/tmp/bl_monitor.log` 每 3s 采样）：`19:57:27 screen off (bl saved=200)` → `19:57:32 bl=0` → 口播 `20:00:48 检测到唤醒! type=0` + `screen wake (owner=0)` → `20:00:50 bl=200` → 会话结束 `20:01:07 owner session=0`，亮度保持 200 不再回 0。
  - **修复前对照**：`19:46:17 screen wake (owner=1)` → 亮度永久 0；**修复后**：`20:00:48 screen wake (owner=0)` → 亮度自动 0→200。
- **教训**：**"跳过动作"时不要顺手清掉状态标志** —— 标志代表"欠着一个待做的事"，清了就等于把欠账抹掉。互斥双方谁持有资源，就在释放方做恢复，且恢复条件必须完整保留到那一刻。

### 4.5 覆盖运行中的二进制报 `Text file busy`，必须先停进程 ✅ 实测（2026-12-21）

- **现象**：面板部署卡实测 `cat tmp > /var/upgrade/launcher_new` 报 `/bin/sh: can't create /var/upgrade/launcher_new: Text file busy`，覆盖失败。
- **根因**：运行中的进程已把该可执行文件映射进内存（mmap），Linux 禁止写入正被执行的 inode。fork 的 `deploy_manager.py::_swap_command` 会先 kill 进程再覆盖，照搬设计时漏掉这步就会踩坑。
- **正解**：原地覆盖前先停守护与进程：`kill -9 $(pidof resp); kill -9 $(pidof launcher); cat tmp > launcher_new`（`panel/launcher_deploy.py::_swap_command`）。resp 必须先停，否则 kill launcher 后它会立刻用旧 inode 重拉、仍占用文件。
- **⚠️ 2026-12-22 修订（❌ 旧写法 `sleep 1` 已作废）**：`sleep 1` 会留给 patched manager 重拉 launcher 的时间窗，导致 `Text file busy`（见 `launcher_deploy.py` 修复）；但不加 sleep 直接 `cat >` 又可能撞上进程退出/mmap 释放的异步窗口（T5.6 覆盖 sair、T5.7 覆盖 launcher 均实测复现）。**正确写法：同一 `adb shell` 内忙等 `pidof` 变空后立即覆盖**：
  ```sh
  adb shell 'kill -9 $(pidof resp) $(pidof launcher) 2>/dev/null; \
    while [ -n "$(pidof launcher)" ]; do :; done; \
    cat /var/upgrade/launcher_new.tmp > /var/upgrade/launcher_new && echo SWAPPED_OK'
  ```
  忙等为毫秒级，既保证 inode 释放，又不给守护重拉机会。覆盖后统一 reboot。
- **教训**：**"原地覆盖可执行文件"三要素缺一不可** —— 确认进程真正停了（不是发完 kill 就写）+ `cat >` 保留 inode + 覆盖后统一 reboot 恢复。

### 4.6 `adb shell` 里 `nohup &` 启动的后台进程会随会话退出被杀 ✅ 实测（2026-12-21）

- **现象**：部署覆盖后用 `nohup /var/upgrade/resp /dev/null >/dev/null 2>&1 &` 尝试恢复守护，`adb shell` 命令返回后 resp 随即消失，launcher 没被拉起（pid 空）。
- **根因**：通过 `adb shell` 启动的后台进程属于该 shell 会话的进程组，会话结束时被一并终止；`nohup` 只忽略 HUP，挡不住进程组清理。
- **正解**：部署/回滚覆盖后**不尝试从 adb shell 恢复守护**，统一 `reboot`，让 manager wrapper 按开机流程重新执行 S1/S2 bind 并拉起 launcher（本项目历次部署一直这样做）。此前 24h 监控脚本用 nohup 也是同样原因失败，改用 host 端后台任务才成功。
- **教训**：**设备端要长期存活的进程，交给开机流程/reboot，别指望 adb shell 的 `nohup &`**。

---


### 4.7 设备播 WAV 不能用 `tinyplay`，必须走 `audio_track_*` ✅ 实测（2026-12-22，T5.8）

- **现象**：`tinyplay /usr/local/resource/say_hi_wav/tts_hi_0.wav` 直接卡死不返回、无声音（2 分钟后台超时被杀）。
- **根因**：`audio_service` 已独占 ALSA PCM 设备，`tinyplay` 直开 `/dev/snd/pcmC0D0p` 阻塞。原厂 `libcommonui.so` 与各开源项目均通过 `libaudio_service_api.so` 的 `audio_track_create/init/play/write_data/flush/stop/delete` 送 PCM（s16le→s32le 数组，采样率 8000/16000/32000 均已实测 `PCM_OK/PCM_DONE`）。
- **正解**：`device/launcher-stub/sound_fx.c` 照搬 `zhiban-ui/mp_cli.c` 的 `audio_track_*` 链路，解析原厂 WAV（16/32-bit mono）后分块送 `audio_service`；与 sair TTS 共存，播放结果在 `dmesg` 可见 `FX_OK/FX_DONE`。
- **配套坑**：原生提示音是人声，无 AEC 的 ASR 会把它误判为唤醒并形成重播死循环（`xiaozhi-1x/use_limit.c` 2026-08-31 事故）。起播时写 `/tmp/fx_guard "<1|0> <CLOCK_MONOTONIC ms>"`，sair `on_wakeup_event()` 调 `fx_guard_active()` 在播放期 4.6s + 播完 1.2s 内静默拦截。

### 4.8 重启后 `/tmp` 下单调时钟文件残留会误触发开机动作 ✅ 实测（2026-12-22，T5.8）

- **现象**：首次开机动画启动瞬间日志出现 `boot fx skipped by touch`，3.5s 动画被跳过。
- **根因**：`/tmp/key_activity` 是上次开机 wrote 的 `CLOCK_MONOTONIC` 时间戳；重启后时钟归零，新 stub 进程 `g_key_last_ts=0` 读到旧时间戳 ≠ 0，误判为「新按键活动」，并入 `active` 后触发跳过开机动画。
- **正解**：`key_activity_poll()` / `fx_event_poll()` 对时间戳做新鲜度校验——`ts > now || now - ts > 3000` 视为重启残留，只记录 `g_*_last_ts` 不产生事件。
- **另**：`/var/upgrade` 仅 9.8M，多次部署后旧 `sair.bak-*` 会占满导致 `adb push` 报 `No space left on device`；把旧备份移到 `/tmp/zb_old_bak/`（tmpfs 24M）即可，本地已有完整 `backup/device-snapshot-20261221-1835/`。

### 4.9 `audio_track_flush()` 不等待播完 + 满幅 WAV 直推会爆音/刺耳 ✅ 实测（2026-12-22，T5.8 音质修订）

- **现象**：用户复听 T5.8 提示音反馈「声音很刺耳」。
- **根因（两条叠加）**：
  1. `audio_track_flush()` 只是把共享缓冲标记为结束并唤醒 `audio_service`，**并不等待剩余数据播完**；紧接 `audio_track_stop()` 直接发停止消息，尾音被硬切。实测 `tts_hi_5.wav` 27820 samples @32kHz = 0.869s，但 `FX_OK 4.381 → FX_DONE 4.970` 仅 0.589s；`tts_hi_0.wav` 0.836s 只播 0.692s。反汇编 `libaudio_service_api.so` 确认 `audio_track_get_samples_left()` 可查询剩余量，原厂 `/usr/bin/msg_server` 也导入了该符号。
  2. 原厂 WAV 是 32-bit S32_LE 满幅录音（rms≈-14dBFS、峰值 -2.2dBFS，`tts_hi_2/3/5` 有 1.75%–3.63% 采样 ≥2³⁰）。硬件 `SNDRV_PCM_FORMAT_S32_LE`，`shift_bits=0` 时 `audio_track_write_data()` 原样写入；无 track 音量/淡入淡出直推 + 系统音量 VOL 12/40，小喇叭易过驱削波。原厂 `msg_server` 另有 `audio_set_soft_volume_enable` / `audio_volume_enhance` / `audio_track_set_volume` 控制提示音音量。
- **正解**（`device/launcher-stub/sound_fx.c`）：
  1. `s_flush()` 后轮询 `audio_track_get_samples_left(h)` 到 0（超时 = 音频时长 + 1s，上限 8s）再 `s_stop()/s_delete()`；
  2. PCM 统一右移 1 位（-6dB）+ 起播 10ms 线性淡入、正常结束/abort 25ms 线性淡出（纯整数，适配 soft-float）；
  3. 检查 `audio_track_write_data()` 返回值，失败即中止并打 `FX_ERR:write`。
- **验证**：CI `50936008015`（launcher md5 `5493325d`），`dmesg` 三路均 `FX_DRAIN ... left=0` 且 `FX_OK→FX_DONE` 覆盖完整音频时长：开机 0.895s/0.869s、唤醒 0.994s/0.835s、关机 3.426s/3.276s，`written=全部采样`，无 `FX_ERR`。
- **顺带排除**：`mp_cli pcm <rate>` 实测 8000/16000/24000/32000/48000 耗时与 `samples/rate` 精确吻合，`audio_service` 按传入采样率播放、不重采样不变调；但用该命令做跨采样率对比时，非原始采样率的那几组本身就是刻意变速变调，别把它当正式音效判断依据。
- **最终结论（2026-12-22 08:40，取代上文自造 PCM 链路）**：上述 -6dB/淡入淡出/等排空仍刺耳，根因是 `audio_get_playback_sample_rate()` 实测 **48000**，而原厂 WAV 为 32000(`tts_hi_*`) / 16000(`quit.wav`)，自造 `audio_track_init(h,1,w->sr,1)` 触发 1.5×/3× 重采样产生混叠噪声。正解是复用原厂 `libcommonui.so` 的通道：`dlopen("libmsg_server_api.so")` → `sound_sys_tone_play(wav_path)`（`sound_fx.c` 精简到 ~90 行），用户复听确认不刺耳。

### 4.10 wrapper 短启动计数在连续快速重启调试时误触发回退 ✅ 实测（2026-12-22，T5.8）

- **现象**：开机变成原厂 launcher（`/usr/bin/launcher` md5 `53896a49`、RSS≈13MB），`.launcher_version` 仍是 `1.2.0`、设备上有 `DISABLE_B`。
- **根因**：`/var/upgrade/manager` wrapper 用「启动后 120s 生成 `.b_boot_alive`」作为健康判据，阈值设 2（早于 `boot_watchdog.sh` 的 3 次回退）。连续复听开机/关机音效时多次 reboot 且间隔 <120s，`.b_boot_crash_count` 累加到 2 → `touch DISABLE_B` → `exec /usr/bin/manager` 跳过 S1/S2 bind，直接起原厂 launcher。
- **正解**（`device/launcher-stub/manager.wrapper.sh`，md5 `6bbf0e94`，已同步设备）：阈值 `2 → 3`（与 `boot_watchdog.sh` 对齐），健康窗口 `sleep 120 → sleep 4`（stub 启动 ~4s 即稳定）。
- **恢复步骤**：`rm -f /var/upgrade/DISABLE_B; echo 0 > .b_boot_crash_count; echo 0 > .boot_crash_count; touch .b_boot_alive; reboot`；启动后确认 `S1/S2 bind OK`、`/usr/bin/launcher` md5 `bb8e569d`、`uptime>8` 时 `.b_boot_alive` 存在且 `.b_boot_crash_count=0`。
- **教训**：安全兜底阈值/窗口不能比正常调试节奏更激进；健康判据应匹配真实稳定时间（4s），而不是套用看门狗的 120s。
- **连带事故（09:18，同一根因的另一半）**：`boot_watchdog.sh` 仍是 `ALIVE_SECONDS=120` + `MAX_CRASHES=3`，连续短重启（含物理关机键测试）导致 3 次短启动 → 紧急回退**删除 `/var/upgrade/sair`、把 `test.sh` 重置为最小版**，manager 回退到 `/usr/bin/sair` 原厂二进制 → 语音助手未初始化、WebSocket/MCP 全断、设备不可用。恢复：`cat /var/upgrade/sair.tmp > /var/upgrade/sair; chmod 755`，还原 `test.sh`（备份在 `backup/device-snapshot-20261221-1835/var-upgrade/test.sh`），清 `.watchdog_triggered` / `.boot_*` 计数与标记后 reboot；仓库 `device/xwebd/scripts/boot_watchdog.sh` 同步 `ALIVE_SECONDS=8` 与 wrapper 4s 窗口配套。**两条看门狗必须一起改，只改 wrapper 会漏掉更致命的 sair 回退。**

### 4.11 关机链路最后一环：原厂 launcher 才是断电执行者 ✅ 实测（2026-12-22，T5.8.2）

- **现象**：① MCP `self.poweroff` 后闪一下关机画面就回 dashboard、不真正关机；② 长按物理电源键只有 `quit.wav` + 自绘横幅，不触发后续断电。
- **根因**：原厂 `launcher_scene_poweroff` 播完 `shut_down.swf` 后 `applib_quit()` 退出，由 manager 收到 `MSG_POWER_OFF` 后杀应用并 `poweroff -f`。替换 launcher 后：物理键广播无人执行断电；MCP 广播 `(63,200)` 反而让 manager 杀应用 / `resp` 拉起 stub，造成画面闪回 dashboard。
- **正解**：断电责任收归 stub 与 sair 自身——物理键长按在 `fx_shutdown_start()` 排定 `FX_SHUTDOWN_MS+200ms` 后 `/sbin/poweroff -f`；MCP 写 `/tmp/fx_event shutdown_screen`（仅常驻关机画面，不叠 `quit.wav` 与云端 TTS），`launcher_stub` 5s 后断电、sair 7s 兜底。用绝对路径 `/sbin/poweroff -f` 绕过 `/var/upgrade/poweroff` 伪低电拦截脚本；关机画面在断电排期内常驻，绝不回 dashboard。
- **注入 evdev 测试注意**：`/dev/input/event0`（`atc260x_onoff`）keybit 仅 `0x100000`（code 20），从用户态 `write()` 注入 code 116/244 会被内核 `input_inject_event` 过滤掉；电源键长按只能真机按键实测，不能靠脚本模拟。

### 4.12 设备端 WiFi 弹窗：复用原厂 `setting.so` 走不通 ✅ 三轮实测（2026-12-22，T5.3 补齐）

- **目标**：stub 替换 launcher 后，在设备屏幕上恢复一个 WiFi 设置弹窗，尽量复用原厂资产。
- **逆向结论（正确但不足以落地）**：`applib_run_module("setting wifi_setup")` 会把命令解析为 argv、`dlopen("/usr/lib/setting.so")` 再 `dlsym(handle,"main")` 调用 `main(argc,argv)`；`setting.so` 的 main 支持 `argv[1]` 的 `wifi_setup` / `bind_guide` / `lock_guide` 等，其中 `wifi_setup` 映射到 `settings_scene_wifi`（场景号 0xe），看似最小代价。
- **实测三条死路（1.2.3→1.2.5 各一轮 CI + 真机）**：
  1. 在 stub 主线程的 `get_msg` 循环里轮询请求标志：空闲时 `get_msg` 阻塞约 **30s**，弹窗触发极慢；`setting.so` 退出时 `applib_quit()` 把 launcher 主进程变成**僵尸**，而 `resp` 用 `pidof launcher` 判断存活，僵尸不会被重拉 → 设备半死。
  2. 改 fork+execl 独立 runner 进程：消除僵尸，但 `setting.so` 的 main 仍然秒退。用 `adb shell -t`（PTY 让 printf 行缓冲）抓到关键日志：`ERROR(errno=17)-pid:xxx-msg_loop.c,447,applib_init--- applib init failed!` / `settings_main.c,57,main--- applib_init failed` → **`applib_init` 返回 0（errno=17 EEXIST）**，整套 applib 应用框架（app_running_list / mq / dir_cfg）在 stub 替换 launcher 后已不成立；反复尝试还触发过 manager 重启设备。
  3. `-rdynamic` 会把 stub 自己的 `main` 导出成全局符号，与 `applib_run_module` 内部的 `dlsym(...,"main")` 抢符号；`build.sh` 已去掉 `-rdynamic`（stub 无需向 dlopen 模块导出符号）。
- **正解（1.2.6，采用）**：参考 `zhiban-ui` 纯 framebuffer 设置页 / `xiaohua-ui` 轮询式提示弹窗，在现有 `draw_ui()` 双缓冲链上叠一张自绘卡片（`wifi_dlg_draw()`），数据用与面板同源的 `wpa_cli status` / `scan_results`，显示当前 SSID/IP 与最多 4 个附近 AP（信号强度 + 2.4G 标注），引导到控制面板输密码连接；30s 或任意触摸键关闭，弹窗期间视为活动禁止 stub 熄屏。不接闭源 SWF、不碰 applib 消息循环。
- **1.2.7 补强**：`wakeup_trigger_from_off()` 在 `!owner_is_active() && bl_get()==0` 时补一次 `bl_set()`，覆盖「背光被别的路径置 0 但 stub 状态仍是亮屏态」时按顶部触摸键只唤醒不点亮的边角情况（sair 占用屏幕时不写 brightness）。
- **1.2.8 用户实测返工（关键）**：用户按「短按物理电源键 → 完全熄屏 → 触摸顶部」测试，仍然只亮屏不唤醒。原因是**熄屏有三条互不相干的链**：① stub 自待机写 `brightness=0`；② sair 会话域息屏写 `bl_power=1` 并更新 `.display_owner`；③ msg_server `_onoff_key_proc` 的 `enter_power_saving`（短按电源键）同样写 `bl_power=1` / `input2/bl_onoff=0`，但 `brightness` 仍是 200/400、`.display_owner` 不变、`g_stby_state` 仍是 0 → 1.2.7 的熄屏判据（`g_stby_state==2 || g_bl_off || g_owner_bl_off || bl_get()==0`）**全部落空**。此时 `display_ctrl_notify_input()` 只点亮并吞掉该次输入，0x39 到不了 sair，stub 也不补 trigger。
  - **正解**：`bl_hw_off()` 读 `bl_power`（'1'=熄）/ `bl_onoff`（'0'=熄），`screen_is_off()` 统一判据；`screen_off_tick()` 每 200ms 记录熄屏时间戳，`screen_wake_gesture()` 额外保留 **2s 记忆窗口**——因为触摸时 msg_server 会抢先把两个 sysfs 恢复成亮屏态，只靠"当下判据"仍会漏。`top_touch_poll()` 与 `screen_off_wake_check()` 共用它。stub 不碰 `bl_power`（职责归 sair/msg_server），`wakeup_trigger_from_off()` 的 `bl_set()` 仍只在 `brightness==0` 时执行。
  - **验收**：模拟 `echo 1 > bl_power; echo 0 > bl_onoff`（brightness 保持 400），再抢先恢复 sysfs 后注入 `.ev167.tmp`（key 167 down/syn/up/syn）→ `top touch wake from screen off (bl_power chain)` → `voice hud start STATE:CONNECTING` → sair `Listening`，trigger 文件被消费。
  - **教训**：手动 `echo 0 > brightness` 模拟熄屏会绕过真实链路；疑似"熄屏"必须先确认是哪个组件、写了哪个 sysfs，再定判据。
- **设备端入口（1.2.10–1.2.12）**：用户问「在 dashboard 怎么进入弹窗」——此前只有面板『设备端弹窗』按钮一条路。最终用 **sair 已验证的 `/tmp/key_activity "home <ts>"` 链路做双击 HOME（1s 内两次）**，stub 在 `key_activity_poll()` 里识别并调 `wifi_dlg_open()`；dashboard 等待提示同步加「双击 O 进 WiFi 设置」。
  - 为什么不直读 event2 的 HOME 长按：stub 虽已打开 `/dev/input/event2`，但调试时用户态 `write()` 注入 code 102 的 `value=1` 被内核 `input_inject_event` 过滤（只放过 `value=0`，且早前未配对的注入会让内核一直认为键处于按下态），无法可靠验证；而 `key_activity` 是 sair 真机按键已写好的信号。长按判断代码保留（带诊断日志），但交付入口以双击为准。
  - **双击自杀坑（1.2.11）**：第二下 HOME 的 `key_evt` 会被同一轮 `wifi_dlg_tick()` 当成关闭手势，弹窗 `opened` 和 `close (touch)` 同秒发生。修复：双击分支里 `g_key_evt = 0` 后再 `wifi_dlg_open()`。
  - **提示文字坑（1.2.12）**：`fb_text_center()` 按 ASCII `6*s_ascii` 估算宽度，与实际 16px 字库墨宽不一致，长提示会被屏幕右缘截断；`·`（U+00B7）字库没有显示成 `?`。提示改为更短的 ASCII 分隔符版本。
  - **教训**：「原厂有现成场景」不等于「替换 launcher 后还能用」——先看它的初始化前提（applib_init / 应用运行列表）是否还在；PTY 行缓冲是抓嵌入式进程 printf 的低成本手段。

### 4.13 设置中心音量设置不生效：sair 命令必须带 `cmd:set_config` ✅ 实测（2026-12-22，1.3.2）

- **用户实测**：设置中心点音量 `−/+`，界面数字变了，但 dashboard 的 `VOL:` 和真实音量都没变，怀疑「设置了没生效」。
- **根因**：`settings_set_volume()` 写 `/tmp/sair_cmd.json` 为 `{"volume":24}`。sair 的 `api_server.c` 里**所有配置处理（含 volume）都在 `if (strcmp(cmd,"set_config")==0)` 大分支内**；只写 `{"volume":N}` 时 `cmd` 解析为空，命令被读取、打印 `收到命令: {"volume":24}` 后**直接丢弃**，既不调 `sound_set_sys_volume()` 也不回写 `sair_config.json`。
  - 诊断关键：sair 日志只有 `[IPC] 收到命令: {"volume":24}`，**没有** `volume=24 已设置(原生音量)`；`sair_config.json` 的 `volume` 始终是旧值 → 与 dashboard 显示不一致。
  - 验证实验：手动写 `{"cmd":"set_config","volume":28}` → sair 立刻打印 `volume=28 已设置(原生音量)` 并把 config 改成 28。
- **正解（1.3.2）**：命令格式改为 `{"cmd":"set_config","volume":N}`。同时修「显示与权威源脱节」：
  - 点击后乐观更新 `g_set_vol` 供连续点击累加，记 `g_vol_cmd_ms`；
  - `settings_tick()` 每 300ms 从 `sair_config.json`（dashboard 同源）回读校准，命令发出 1.5s 保护窗口内跳过（避免 sair 未落地时把乐观值打回旧值）。
- **顺带修亮度**：`settings_set_brightness()` 写入后 `bl_get()` 回读 sysfs 校准（驱动可能限幅），日志 `settings brightness -> N (actual=M)`；避免本地缓存与真实背光脱节。
- **顺带修显示**：设置中心顶栏 `SETTINGS` 改中文「设置」（`fb_subtitle` 走 gb2312 点阵字库）；网络区右卡原为写死的 `launcher 1.3.0` 且与底部「关于本机」重复，改为「连接状态」读实时 SSID。
- **教训**：IPC 命令文件不是「写字段就生效」——必须先确认接收端按什么 `cmd` 分发；`收到命令` 日志不等于「执行成功」，要看具体的成功日志和权威状态文件是否变化。

### 4.14 dashboard WiFi 入口不可见：细框无图标 + 待机态不画状态行 ✅ 实测（2026-12-22，1.3.3）

- **用户反馈**：「wifi 设置时，点击了很久无法看到弹窗，能否加个图标更加友好」。
- **诊断**：点击响应本身正常（注入 tap 日志 `settings opened by status tap (299,134)`），问题在入口可见性：
  1. 原入口只是状态行里一个 20px 高的青色细框围着 `WIFI:xxx` 文字，**没有任何图标**，用户不知道这里可点；
  2. 待机 60s 后 `g_stby_state==1`，`draw_ui()` 走 `draw_saver()` 直接 `goto present`，**状态行和 WiFi 框都不画**（屏幕只有时钟/屏保），用户盯着原来位置点自然没反应；
  3. 提示文字「点按上方 WiFi 框进入设置」指向不明确。
- **正解（1.3.3）**：新增 `fb_icon_scaled()`（12×12 点阵图标放大 N 倍），把状态行 WiFi 字段改成醒目按钮——**36px 放大 WiFi 图标 + SSID + 圆角亮边卡片**，热区覆盖整卡（`g_wifi_hot_*` 从卡片边界取）；提示文字改「点按上方 WiFi 图标进入设置」。电量/音量移到按钮右侧照常显示。
- **验收**：抓帧确认 WiFi 弧线图标清晰可见；注入点击卡片中心 (269,135) → `settings opened by status tap` → 设置中心 WiFi 卡正常。
- **教训**：「功能能用」不等于「用户找得到」——嵌入式 UI 的入口必须有明确图标/大热区，且要检查待机/屏保态是否隐藏了入口；用户说「点了很久没反应」先分清是响应问题还是可见性问题（看日志有无 tap/open 记录即可判定）。

### 4.15 设备端切网后 5 分钟不被 wifiNetd 覆盖 ✅ 实测（2026-12-22，1.4.1）

- **背景**：设计阶段最大风险是 `wifiNetd` 定时状态机覆盖 `wpa_cli` 写入的 `/tmp/wpa.cfg`（两者共享配置），备选方案是切 `libwifi_client.so` 的 `send_service_cmd`。
- **验证方法**：走设备端「已保存网络→切换 6-801」完整命令序列（`select_network`+`enable_network`+`save_config`），之后每 30s 采样 SSID/id/IP/`wpa_state`/`/tmp/wpa.cfg` md5，共 11 点覆盖 T+0~T+300s。
- **结果**：SSID 恒 `6-801`、id=2、IP `192.168.88.116`、`COMPLETED`、cfg md5 恒 `95f7e520…`，全程无变化 → **wifiNetd 未反向覆盖**，与面板侧实测结论一致。
- **结论**：设备端沿用 `wpa_cli` + `save_config` 命令序列即可，**不启用** `libwifi_client.so` 备选方案。
- **教训**：共享配置文件的多守护进程协同，最可靠的验证是「写完后长时采样配置哈希 + 连接状态」，比看守护进程日志更直接（本设备 dmesg 无 `[netd] last_netid` 输出）。

### 4.16 重启后 WiFi 配置保留：wifiNetd 内部持久化，不必同步 `/etc` ✅ 实测（2026-12-22，1.4.1）

- **疑点**：`/tmp` 是 tmpfs（重启清空），`/etc/init.d/rcS:61` 开机 `cp /etc/wpa_supplicant.conf /tmp/wpa.cfg`；而 `/etc/wpa_supplicant.conf` 是出厂单网络 `611`（md5 `75a204e6`），`/tmp/wpa.cfg` 是设备端切网后的 3 网络（md5 `95f7e520`）。按 rcS 逻辑，重启后应该退回单网络 611 → 疑似"切网配置重启丢失"。
- **实测**：切网到 6-801 后 reboot，重启前/后 `/tmp/wpa.cfg` md5 均 `95f7e520…`、3 网络完整、自动重连 6-801 拿到 IP；`/etc/wpa_supplicant.conf` 仍是旧的 `75a204e6`。`/var/upgrade` 下脚本无引用 `.wifi_cfg_bak`，说明不是本项目脚本恢复的。
- **结论**：**wifiNetd 有闭源内部持久化机制**，开机后把网络列表恢复进 `/tmp/wpa.cfg`（覆盖 rcS 的出厂拷贝）。设备端 `wpa_cli` + `save_config` 序列足够，**不需要**同步写 `/etc/wpa_supplicant.conf`；面板侧"重启后保留"实测也源于同一机制。
- **删除同样实测通过**：新建测试网络 `DELTEST_P6`（id=3）→ `remove_network`+`save_config` → reboot → 未复活、cfg md5 回基线、6-801 正常。说明 wifiNetd 的持久化会跟随 wpa 配置的删除，不会把已删网络重新写回。
- **教训**：多组件共管配置时，别只看启动脚本的字面逻辑就下"会丢配置"的结论——先实测；闭源守护进程可能在启动脚本之后悄悄恢复状态。

### 4.17 P6 长稳/回滚极端/交叉回归实测要点 ✅（2026-12-22，1.4.1）

- **长稳 20 次**：循环扫描+切换（fx_event 触发），第 5/10/15/20 次采样 RSS 恒 864kB（<1MB）、crash=0、`/var/upgrade` 可用 2.6M/73% 不变、网络稳定 → detached pthread + 状态文件方案无泄漏。
- **回滚极端分支**：把 `.wifi_cfg_bak` 换成目录使 `cp` 备份失败 → 错误密码连接 → `rolled=1` 走 `select_network old_id` 兜底，原网络/IP 保持。**reconfigure 失败与备份失败共用同一 `if(!rolled && old_id_n>=0)` 兜底分支，逻辑等价**，不必重复破坏 wpa 验证。
- **测试残留**：备份失败兜底不删除新建的失败网络（EXTREME_TEST 残留 DISABLED），需手工 `remove_network` 清理；正常回滚（备份成功）则完整恢复、无残留。测试后务必核对网络列表与 cfg/备份 md5 一致。
- **交叉回归**：连接线程运行中注入 wake 事件 → `wake fx play ... ret=0`，get_msg 未阻塞；弹窗期间 75s 背光仍 400/bl_power=0 不熄屏。
- **教训**：制造"备份失败"用目录占位比 chmod 可靠（root 无视权限）；破坏性测试后必须清理残留并核对配置哈希，否则污染后续验证。

### 4.18 语音助手"失效"：0x39 连续消息风暴 toggle 会话 + 唤醒冷却 ✅（2026-12-24）

- **现象**：用户反馈语音助手已失效。设备日志显示 10:15:16 唤醒后成功 `Connecting -> Listening`，但 10:15:17.214 起连续 9 条 `0x39`（间隔 200–500ms，持续到 20.134），第一条在 Listening 态立即关闭会话，随后 10:15:18.575 的再唤醒落在 `wakeup_cooldown=3000ms` 冷却窗内被忽略，表现为"唤不醒"。
- **根因**：`device/assistant/src/main.c` 的 `case 0x39` 从 1x fork 移植了「会话态再按 = 立即关闭、不受 2s 冷却限制」的 toggle 语义，但**没有连续消息防抖**；顶部触摸区手指停留/抖动连续广播 0x39 就会反复开关并把刚建立的会话掐死。叠加 `/var/upgrade` 被 CI 同步产物占满（仅余 6.5 KB）加剧不稳定。
- **修复**：`case 0x39` 关闭分支增加 `g_last_039_close_ms` 防抖——唤醒后 <1s 或上次关闭后 <1.5s 的重复 0x39 忽略（`PLOG_D`），正常按一次顶部键关闭仍生效。另先备份 `/tmp/backup_var_upgrade/` 再清理 `launcher_stub.log.old` 与 `tts_cache/*`，空间恢复 139.5 KB（重启后 520.5 KB）。
- **验收**：CI 51490321813，部署 sair `4.1.6-dev.518+11f577e`；`/tmp/xiaozhi_wakeup_trigger` 干净唤醒稳定 `Connecting -> Listening`（session=80cc365a），crash 0，launcher 2.3.43 在线。
- **教训**：toggle 型按键 IPC 必须防抖，否则硬件抖动/手指停留会伪装成"服务失效"；诊断先查 `[STATE]` 与 `0x39` 时间线，别急着重启核心服务。

### 4.19 无线面板连接被拒（8080 Connection refused）：紧急回退删了 xwebd ✅（2026-12-24）

- **现象**：面板无线连接 `192.168.88.116` 报 `GET /api/system: [Errno 61] Connection refused`、`POST /api/connect 502`。
- **根因**：WiFi 本身正常（6-801，-46 dBm），但 `/var/upgrade/xwebd` 文件不存在、8080 无监听。查 `.boot_recovery_log` 有两次 `RECOVERY: crash_count=3, uptime=4.10/4.15`——`boot_watchdog.sh` 在连续 3 次短命启动时触发紧急回退，**同时删除 `/var/upgrade/sair` 与 `/var/upgrade/xwebd`** 并把 `test.sh` 重置为最小版；后续只恢复了 sair，漏补了 xwebd。`test.sh` 里 `if [ -x /var/upgrade/xwebd ]; then cd /var/upgrade && ./xwebd -d; fi` 仍在，但文件缺失故静默跳过。
- **修复**：从 CI `firmware` 产物恢复 `/var/upgrade/xwebd`（71644 B）与 6 个插件 `xwplug-{battery,demo,files,lights,procs,usb}` 到 `/var/upgrade/plugins/`，`chmod 755`，`cd /var/upgrade && ./xwebd -d` 启动。
- **验收**：重启后 `test.sh` 自动拉起 xwebd（pid 156/155）、8080 监听（`:1F90`），Mac 侧 `GET /api/system`、`GET /api/assistant/status`（`running=true`，sair 4.1.6-dev.518）、`GET /api/plugins`（6 插件全 online）均正常；`/var/upgrade` 剩余 219 KB（98%）。
- **教训**：紧急回退会连 sair 带 xwebd 一起删；补回 sair 后必须核对 `xwebd` 与 `plugins/` 是否完整，并重启验证自动拉起。空间紧张（<250 KB）时也更容易触发异常，注意先备份再清缓存。

### 4.20 拆机后时间复位、RTC 写入延迟与 `/var/upgrade` 空间卡部署 ✅（2026-12-24，2.3.49）

- **现象**：拆机后 RTC 掉电，设备与屏保时间回到 `2018-01-01 00:15 UTC`；同时 `/var/upgrade` 仅剩 140 KB，`adb push launcher_new`（612 KB）直接报 `No space left on device` 并**先 unlink 掉旧 `launcher_new`**，运行中的进程还在内存、一重启就丢 launcher。
- **时区约定（关键，参照 `zhiban-ui/src/main.c` 与 `/usr/lib/libsystime_api.so`）**：本机内核 RTC 存**北京时间语义 epoch**，全局 `TZ=UTC0` 避免 libc 再做 +8h 双重偏移；网络对时取 HTTP `Date` 头 UTC epoch 后 `+28800` 写入 `clock_settime(CLOCK_REALTIME)`，再 `hwclock -w` 写回 RTC。**不要**用 `date -u` 或 `TZ=CST-8` 混写，否则会出现 8 小时跳变。
- **ATC2603C RTC 写入延迟**：`hwclock -w` 返回 0 后立刻 `hwclock -r` 仍可能读到 1–2s 前的旧值，但随后会落地（重启验证保持）。三处写入统一改为 `hwclock -w; sleep 1; hwclock -w` 二次补写，避免 `date -s` 后立刻 reboot 丢对时。
- **开机自动对时时机**：launcher 启动后 `time(NULL) < 1577836800`（2020-01-01）判定 RTC 未对时，6s 后后台 HTTP Date 对时（等 WiFi 就绪）；`ui_thread` 每分钟重试直至成功。开机 6s 那次常因 WiFi 未连上而失败，属正常，靠重试兜底。
- **空间与部署**：`df` 显示可用 555 KB 时实际还有 603 KB 未释放，原因是 launcher 进程仍 mmap 着已删除的 `background/gb2312_24.bin`（当前字幕已隐藏 `DASH_SHOW_SUBTITLE 0`，`subf_ensure()` 找不到会优雅回退 16px）；停掉 launcher 后簇释放到 1.1 MB。空间紧张时优先 `adb push` 新二进制到 `/tmp`（tmpfs 27 MB），再 `dd conv=notrunc` 原地覆盖 `/var/upgrade/sair`（只增几 KB）；若报 `Text file busy` 先 `kill -9 resp` + `kill -9 launcher` 再 push。`dosfsck -n` 只读检查可区分孤儿簇与未释放映射。
- **字库覆盖**：`dash_assets.h` 是固定字符子集的编译进二进制字库，新增中文文案必须同步补 `scripts/gen_dash_assets.py` 的 `SMALL_CP` / `TITLE_CHARS` 并重生成，否则渲染为空格（首次验收「日期与 间」缺「时」即由此而来）。
- **教训**：拆机/断电场景要同时验「系统时间」与 `hwclock -r` 与**重启后保持**三处；空间 <1 MB 的设备上 `adb push` 不是原子操作，先清可再生的日志/映射并检查 `df`，再停进程部署。

### 4.21 T5.35 资源外置到 UDISK：挂载时序竞态与 VFAT 映射释放
- **分区事实**：`/var/upgrade` = `/dev/nand0p5`（10MB VFAT，bind 到 `/usr/bin/launcher` 与 `/usr/bin/manager`），`/mnt/udisk` = `/dev/nand0p6`（57MB VFAT，持久、掉电不丢，真机写入探针重启后保留）；`/etc/init.d/rcS` 只在 `UPGRADE` 挂载失败时 `mkfs`，不会格式化 `UDISK`。`/mnt/card` 与 `/tmp` 才是易失的。
- **时序坑（实测）**：`/mnt/udisk` 由原厂 manager 异步挂载，launcher 启动早期可能尚未挂载完成。2.3.50 在 `main()` 预热 `lit_load()/lit_stroke_load()/lit_audio_load()` 与 `gb_ensure(16)` 时走了 `/var/upgrade` 兜底路径，虽未白屏，但随后删除旧副本时这 4 个映射仍以 `(deleted)` 形态占着约 4.7MB VFAT 簇，`df` 只从 89% 降到 68%。**修复**：在 `bg_mkdir_if_card()` 与资源预加载前轮询等待 `access(RES_ROOT "/background/bg.bmp")` 与 `access(RES_ROOT "/data/glyphs.bin")` 最多 3s（15×200ms），2.3.51 重启后 `maps` 为 `udisk:10 old:0`，`/var/upgrade` 稳定 18%。
- **部署顺序**：先 `cp -a` 资源到 udisk（保留 `/var/upgrade` 旧副本兜底）→ 部署新 launcher 并重启 → 确认 `background loaded /mnt/udisk/...` 与 `lit app opened` → 再删旧副本与根目录重复插件；一旦 udisk 未挂载，代码仍自动回退旧路径。
- **日志契约**：`launcher_stub.log` / `health_stub.log` 已迁 `/mnt/udisk/zhiban/logs/`；`xiaozhi.log` / `xwebd.log` 在 T5.36 进一步完成迁移（见 §4.22）。

### 4.22 T5.36 全量日志迁移与面板无线连接
- **「面板无法无线连接」排查结论**：先查设备事实而非直接补文件——`/var/upgrade/xwebd` 存在、`./xwebd -d` 双进程在线、`/proc/net/tcp` 监听 `00000000:1F90`（0.0.0.0:8080）、主机 `curl http://192.168.88.116:8080/api/system` 200；面板 `/api/connect` 也返回 `xwebd_connected: true`。真正原因是 `panel/config.py` 的 `DEFAULT_DEVICE_HOST` 默认为空，`create_server()` 只在 `device_host` 非空时 `check_connection()`，面板重启后处于未连接态。改默认 `192.168.88.116` 后启动即自动连上，设备重启后亦自动恢复。
- **挂载判定不能只看目录存在**：原厂 manager 异步挂载 `/mnt/udisk`，未挂载时 `/mnt/udisk` 目录本身可能存在，直接 `mkdir -p /mnt/udisk/zhiban/logs` 会写到 rootfs。公共头 `device/common/zb_log_paths.h` 先核对 `/proc/mounts` 中的 ` /mnt/udisk ` 行，再建目录；最多等 3s，仍不可用回退 `/var/upgrade`。sair `plog_init()`、xwebd `xlog_init()`、插件网关与电池插件均走该解析，避免启动时序竞态。
- **公共头 include 路径**：`device/common/` 相对各组件目录是 `../common` 而非 `../../common`（首次 CI 报 `zb_log_paths.h: No such file or directory`）；四个 `build.sh` 已统一修正。
- **xwebd 日志清理的两个坑**：① `/api/logs/clean?source=1` 原来按 `names[1]="sair"` 拼成 `sair.log`，而真实文件名是 `xiaozhi.log`；现用独立 `files[] = {"", "xiaozhi.log", "xwebd.log"}` 映射。② 设备 busybox 无 `truncate` 命令，且 VFAT 上同进程另一个 `O_APPEND` fd 持有时外部 `truncate()`/`O_TRUNC` 会导致原 fd 后续写入不再落盘；改为清理自身 `xwebd.log` 前先 `close(g_plog_fd)`，再 `open(O_TRUNC)`，最后 `xlog_init(NULL)` 重开。sair 的 `xiaozhi.log` 由另一进程持有，外部 `O_TRUNC` 后仍可继续写。
- **迁移与回退**：`launcher_stub.c` 的 `logs_migrate_once()` 在 udisk 就绪后把 `/var/upgrade` 旧日志追加到 `RES_ROOT/logs/` 并删除旧文件（实测自动迁移 5 个共 50KB）；`boot_watchdog.sh` 紧急回退与面板卸载/刷机接口同步清理新旧两处日志。最终 `/var/upgrade` 零 `.log` 文件，占用 17%（可用 8.3MB）。

### 4.23 T5.37 三路日志级别统一默认 WARN 与持久化 ✅（2026-12-24，2.3.53）
- **三处根因**：xwebd `g_plog_level` 硬编码 2(INFO)，`PUT /api/config` 只改内存，`save_persist_conf()` 不写 `log_level`；sair `plog.c` 默认 INFO 且 `main.c` 启动强制 `plog_set_level(PLOG_LEVEL_INFO)`，`set_config` 只写易失的 `/tmp/sair_config.json`；launcher_stub 的 `logmsg()` 完全无级别概念，所有 trace 无条件落盘。面板「恢复默认值」还把 xwebd/助手设成 DEBUG。
- **统一方案**：新增 `device/common/zb_log_level.h`（ERROR=0 < WARN=1 < INFO=2 < DEBUG=3，默认 WARN；解析 DEBUG/INFO/WARN(WARNING)/ERROR 或 0-3；`zb_log_level_save()` 走 tmp+rename 原子写）。xwebd 级别写进 `xwebd_persist.conf`，启动时 `load_persist_conf()` 恢复；sair 级别写 `/var/upgrade/.sair_log_level`，`plog_init()` 加载，新增 `plog_set_level_persist()`，`main.c` 去掉启动强制 INFO（版本变更临时 DEBUG 后恢复 `prev_level`）；launcher_stub `logmsg()` 改为 `logmsg_lv()`+`LOG_E/W/I/D`，启动与 33Hz 主循环热重载 `/var/upgrade/.launcher_log_level`，输出带 `[E]/[W]/[I]/[D]`，与 `/api/logs` 的级别过滤格式对齐。三个持久文件均加入 `XWEBD_PROTECT_FILES`。
- **面板与日志查看**：`GET/PUT /api/config`、`/api/xwebd/config` 透传 `launcher_log_level`；xwebd `/api/logs` 与 `/api/logs/clean` 增加 `source=3`（`launcher_stub.log`），面板新增「启动器」日志面板与「启动器日志级别」下拉，三路「恢复默认值」统一 WARN。
- **CI 踩坑**：`handle_put_config()` 在第 643 行调用定义在第 1142 行的 `static void save_persist_conf()`，C 语言隐式声明后与 static 定义冲突导致编译失败（CI 51557830131）；补一条前向声明即修复（CI 51558069900 绿）。
- **部署踩坑**：`cat tmp > launcher_new` 报 `Text file busy` 时，除了 `kill -9 resp/launcher`， patched manager 也会抢先重拉 launcher；实测应先确认 `pidof launcher` 为空（必要时重复 kill resp+launcher），再在同一条 `adb shell` 内立即 `cat >` 原地覆盖并 reboot。
- **验收**：三路默认 WARN；设置 xwebd=INFO、sair=DEBUG、launcher=DEBUG 后重启全部保持，`launcher_stub.log` 出现 `[D]` 行；`/api/logs?source=3` 与 `clean?source=3` 正常；恢复 WARN 重启后 launcher 日志保持空（不写 INFO/DEBUG），`/var/upgrade` 17%、`/mnt/udisk` 13%。

### 4.24 T5.38 默认 ERROR、面板日志参数与无线面板模块化重构 ✅（2026-12-24，2.3.54）
- **默认级别收敛**：`zb_log_level.h` 的 `ZB_LL_DEFAULT` 改为 `ERROR`，xwebd / sair / launcher_stub 三路无配置时全部 ERROR；面板 `log_config.py` 默认 `ERROR` 并改为 `RotatingFileHandler`（1MB×3，此前 `panel.log` 单文件已涨到 10.4MB），`control_panel.py` 新增 `--log-level`（DEBUG/INFO/WARN/ERROR，环境变量 `XIAOZHI_PANEL_LOG_LEVEL` 可覆盖）；三路「恢复默认值」统一 ERROR。
- **无线面板信息架构**：无线模式由 7 排平铺改为 6 模块 tab（概览 / 设置 / 日志 / 部署 / 插件 / 系统），有线模式保持不变。启动器从「面板内核管理」拆出独立「启动器管理」与「启动器部署」卡，与语音助手平级；概览增加三路服务摘要与快捷入口。
- **日志与性能**：无线模式彻底移除「面板」本地日志，`connectPanelSSE()` 仅在有线模式启动；设备日志 SSE 与 `/api/logs?lines=200` 仅在「日志」tab 激活时拉取（懒加载）。日志搜索为前端视图状态（空格多词 AND、命中 `<mark>` 高亮、日志源范围、级别过滤），自动刷新重绘保持搜索词与过滤一致。
- **启动器无线更新**：xwebd 新增 `GET /api/launcher/status` 与 `POST /api/launcher/update`（校验 `\x7fELF` 魔数 + 大小 >4096 → 备份 `launcher_new.bak` → 原子替换 `launcher_new` → 重启生效；连续 3 次启动异常由 `manager.wrapper.sh` 的 `DISABLE_B` 兜底），面板透传同名接口并提供选择文件→上传→更新流程；`launcher_new`、`launcher_new.bak` 加入 `XWEBD_PROTECT_FILES`。
- **面板上传两处历史 bug（本次真机暴露）**：① `_parse_multipart()` 把整个 header 多行按 `;` 切分，`filename` 混入 `\r\nContent-Type: ...`，导致 `X-Filename` 头非法；现只解析 `Content-Disposition` 单行。② `_api_files_upload()` 转发给 xwebd 时误用 `/api/files/upload`（要求 multipart），而实际发的是 `application/octet-stream` + `X-Filename`，应转发 `/api/upload`。两处修复后经面板上传 624KB 启动器二进制成功。
- **部署踩坑**：覆盖 `launcher_new` 时若 `cat tmp > launcher_new` 报 `Text file busy`，该重定向已先把目标截断为 0 字节；必须先确认覆盖成功再 `rm -f *.tmp`，否则要重新 push tmp 恢复（本次已恢复并核对 md5 一致）。
- **验收**：CI 51563374991 绿；清空三个持久级别文件后重启三路默认 ERROR，设 INFO/DEBUG 后重启全部保持，恢复 ERROR 生效；`GET /api/launcher/status` 与非法 ELF 拒绝（400）、正常上传+更新+重启+备份闭环均通过；面板 `--log-level DEBUG` 输出 DEBUG 访问日志，默认启动无 DEBUG；`panel.log` 轮转为 `panel.log.1`（10MB）与 `panel.log`（<1KB）。

### 4.25 T5.39 launcher 版本命名/路径/热更新与语音助手对齐 ✅（2026-12-24，2.3.54-dev.701）
- **版本命名**：新增 `device/launcher-stub/.version`（2.3.54），`build.sh` 复用 `scripts/version.sh` 生成 `build/version.h` 与 `prebuilt/version.h`（`#define LAUNCHER_VERSION "X.Y.Z-dev.N+SHA"`，与 `XIAOZHI_VERSION`/`XWEBD_VERSION` 同规则），`launcher_stub.c` 去掉硬编码 `STUB_VERSION`；`scripts/release.sh` 与 `release.yml` 支持 `launcher-vX.Y.Z`，`build-sync.yml` 同步 launcher 预编译产物到 main。
- **路径对齐**：`/var/upgrade/launcher`（运行，对齐 sair）、`launcher_new`（待更新包/CI 产物名，对齐 sair_new）、`launcher_backup`（备份，对齐 sair_backup）、`.launcher_version`（版本标记，对齐 .xiaozhi_version）、`/tmp/launcher_cmd.json` 与 `/tmp/launcher_status.json`（对齐 sair 同名机制）；面板 `launcher_deploy.py` 与无线部署同步改路径。
- **热更新逻辑对齐**：xwebd 新增 `POST /api/launcher/upgrade`（默认 hot，可传 `method=cold`；旧 `/api/launcher/update` 保留为冷更新兼容别名），流程为 ELF 校验 → rename 备份 → rename 替换 → 写 cmd.json + .launcher_hot_update → SIGUSR1；launcher 在 SIGUSR1 处理器中检测到 upgrade 直接 `execv("/var/upgrade/launcher")`（async-signal-safe），PID 不变、不重启设备；非升级命令链式调用 applib 旧 SIGUSR1 处理器维持定时器。
- **坑 1 · get_msg 阻塞 30s**：仅在主循环置标志等 `get_msg` 返回会导致热更新延迟约 30s（注释「get_msg 空闲阻塞约 30s」）；改在信号上下文直接 execv 后耗时 ≤1s。
- **坑 2 · 叠加 bind mount 引发 EBUSY（关键）**：最初沿用「rename 替换 + 每次 `mount --bind /var/upgrade/launcher /usr/bin/launcher` 叠加覆盖」，第一次热更新成功、第二次备份即报 `Device or resource busy`——叠加 bind 使旧 inode（已改名为 `launcher_backup`）仍被 mount 表引用，且运行进程映射 launcher 本身。正解是新增固定启动入口 `/var/upgrade/launcher_entry`（`exec /var/upgrade/launcher "$@"`），wrapper 开机只 bind 一次到 `/usr/bin/launcher`；运行期不再叠加 mount，`/var/upgrade/launcher` 可像 sair 一样自由 rename，resp/manager 重拉经固定入口自动加载新版本。
- **坑 3 · 编译顺序**：热更新函数中使用 `LOG_I/W/E` 宏，若放在 `launcher_stub.c` 第 231 行 `#define LOG_*` 之前会被当成隐式函数声明，链接报 `undefined reference to LOG_I`；相关函数须放在宏定义之后。
- **验收**：CI 51569686019 绿、产物静态验证 20 PASS/0 FAIL；设备迁移后 `/proc/mounts` 仅 1 条 `/usr/bin/launcher` bind（源 launcher_entry）；连续 2 次 + 面板透传 1 次热更新均 ≤1s、PID 168 不变、uptime 连续、`/tmp/launcher_status.json` 显示 `hot_update:true`；新版→旧版→新版冷/热切换与非法 ELF 拒绝（400）均通过；`/var/upgrade` 24%。

### 4.26 T5.40 默认 ERROR 吞掉唤醒动画：状态源与日志级别解耦 + 回归测试 ✅（2026-12-24，2.3.54-dev.704）
- **现象**：T5.38 将 sair 默认日志级别改为 ERROR 后，用户反馈语音助手唤醒后动画消失（语音/TTS 正常，屏幕无声波卡片）。
- **根因（架构耦合）**：`main.c` 的 7 个状态转移行用 `PLOG_I("STATE", "Listening: ...")` 输出（INFO 级），ERROR 默认级别下 `plog_vwrite()` 直接过滤；而 `launcher_stub.c` 的 `status_sair()` 仅从 `/mnt/udisk/zhiban/logs/xiaozhi.log` 倒扫 `[STATE]` 行，因此永远返回 `STATE:-`，`hud_state_animated()` 恒假、`wake_hud_draw()` 早退。**把日志当状态总线，日志级别一收敛就静默丢功能**。
- **修复（双保险解耦）**：
  1. `launcher_stub.c` 的 `status_sair()` 改为优先读 `/tmp/sair_status.json`（`api_server_write_status()` 在每次状态转移入口原子写，与日志级别无关），仅当状态文件缺失/不可解析时回退 `xiaozhi.log` `[STATE]` 倒扫；
  2. ~~sair 新增 `PLOG_LEVEL_STATE(-1)` / `PLOG_STATE()` 状态广播，ERROR 级别下仍落盘~~ **（T5.41 已撤销：用户反馈 ERROR 下仍出现 `[S][STATE]` 行，状态广播并入 `PLOG_I`，完全服从级别过滤；状态传递只依赖 `/tmp/sair_status.json`）**。
- **可测性改造**：新增 `device/launcher-stub/wake_hud_logic.h`（纯 C，零 framebuffer/applib 依赖），集中 JSON/日志状态解析、7 状态白名单、NUL 污染清理与 `zb_hud_tick()` 状态机；固件与单测共用同一份源码，避免测试副本漂移。
- **回归测试**：新增 `scripts/test_wake_hud.c` + `scripts/test_wake_hud.py`（`--unit` / `--device` / `--all`）：离线 31 项断言（含「ERROR-only 日志无 [STATE] → 状态文件仍激活动画」核心回归、日志回退、160ms 相位、2000ms 渐隐）+ 静态护栏（防止状态源改回日志、移除 HUD 调用点、改回非 ERROR 默认；T5.41 后共 7 项）；真机 11 项闭环（默认 ERROR 下抓 `/dev/fb0` 验证 HUD 状态色出现/声波帧间变化/收尾消失、ERROR 下 `xiaozhi.log` 无状态行新增、INFO 下状态机日志）。CI `build-sync.yml` 每次构建必跑 `--unit`。
- **踩坑**：① 真机无 `/data/local/tmp`，framebuffer 快照写 `/tmp/zb_test_fb.raw`（480×1600×2=1536000B，双页，逻辑坐标 (x,y)→物理页内 (479-y, x)）；② 基线帧 HUD 区域本身含背景插画的高饱和色（约 544 采样点），判定须用「相对基线增量 >600」而非绝对阈值；③ 真机第二轮 abort 需等 sair 进入 Listening 后再发，避免与 wakeup 命令竞争；④ `tail -n +(n0-2)` 会包含上轮旧日志造成假阳性，应从新行号起读。
- **验收**：CI 51572027953 绿（含单元测试步骤）、产物静态验证 20 PASS/0 FAIL；sair 与 launcher 热更新 PID 216/168 不变、uptime 连续，版本 `4.1.6-dev.573+6e65647` / `2.3.54-dev.704+6e65647.dirty`；`python3 scripts/test_wake_hud.py --all` 离线 31/31 + 静态护栏 5/5 + 真机 11/11 全通过（默认 ERROR 下 blue=2854 / green=2940、声波帧间差 1449 像素、收尾回落基线 276 ≤ 544）。

### 4.27 T5.41 「ERROR 级别仍出 INFO」系统性复盘：级别语义、生效时序、产物一致性 ✅（2026-12-24，sair 4.1.6-dev.579+135dd16 / launcher 2.3.54-dev.710+135dd16.dirty）
- **现象**：T5.40 后用户连续贴出 `[S][STATE]`、`[I][BOOT] 版本变更`、DEBUG 下 `[I] ui drawn` 等日志，质疑「默认 ERROR 为何仍输出 INFO」。逐层排查发现并非单点 bug，而是三类共性缺口叠加。
- **第 1 层：日志级别被当作「功能开关」绕过（代码层）**：
  - `PLOG_LEVEL_STATE(-1)` / `PLOG_STATE()`：T5.40 为保唤醒动画在 `plog_vwrite()` 加 `level != PLOG_LEVEL_STATE` 例外，ERROR 下仍输出 `[S][STATE]`；面板 `renderLogLine()` 不识别 `[S]`，按默认 `log-info` 灰色展示，看上去就是 INFO 日志。
  - 版本变更临时提级：sair `main.c` 的 `plog_set_level(PLOG_LEVEL_DEBUG)` 与 launcher `launcher_version_init()` 的 `g_stub_log_level = ZB_LL_DEBUG`，仅为输出一条「版本变更，已清除旧日志」而临时提级后恢复。
  - **共性根因**：需要「可靠传递状态/审计信息」时改了日志层，而非走独立通道。修复：撤销 `PLOG_LEVEL_STATE` 与两处临时提级，7 个状态行回 `PLOG_I`，状态传递只依赖 `/tmp/sair_status.json`（原子写，与日志级别无关）；版本变更仍清空旧日志并更新 `.xiaozhi_version`/`.launcher_version`。
  - **原则**：日志无条件服从级别；状态走状态文件，审计走独立文件/API，绝不为「确保落盘」在日志层开后门。
- **第 2 层：三路级别配置与生效机制不统一（架构层）**：`xwebd_persist.conf` 与 `.sair_log_level` 用 `log_level=NAME`，`.launcher_log_level` 习惯写裸 `NAME`；xwebd 即时生效、sair 仅 API 即时生效但不热重载文件、launcher 主循环每 25 tick 热重载；`PUT /api/config` 的 `log_level` 只改 xwebd 自己，sair 需另调接口。结果：改一个文件或一个接口，可能只有一路生效，易产生「设了 ERROR 却还有 INFO」的错觉。后续统一方向：三路统一 `zb_log_level_load/save` 格式与热重载，面板一次设置三路并回读实际生效级别。
- **第 3 层：CI 产物回写与本地部署的时序竞争（流程层，本次直接原因）**：CI 51575166968 在 push 后异步回写 `19344b7`（产物 `+135dd16`），但本地在回写前 `git pull` 拿到 `135dd16`（旧产物 `+9de80b6`），并用旧 `prebuilt/launcher_new` 部署到设备。于是「源码已删临时提级、设备仍跑旧二进制」，ERROR 下版本变更依旧输出 `[I] version changed`。**教训**：部署前必须核对「源码 HEAD ↔ 产物版本 ↔ 设备版本」三方一致，不能只验本地 md5 == 设备 md5。
- **防线**：
  1. `scripts/test_wake_hud.py` 静态护栏扩至 **7 项**：7 状态行 `PLOG_I`、plog 无 `PLOG_LEVEL_STATE`、版本变更无临时提级、三路过滤均为纯 `if (level > g_*_level) return;`、状态文件主源、HUD 调用点、默认 ERROR；
  2. `scripts/verify_launcher_artifact.sh` 新增 **[6/6] 源码 HEAD ↔ 三路预编译产物版本一致性**（比对 `prebuilt/version.h` 中 `+SHA` 与最近一次非 `[skip ci]` 代码提交），不一致直接 FAIL 禁止部署；
  3. 真机闭环 D8 改为「ERROR 下 `xiaozhi.log` 无状态行新增」，与 D6/D7 动画可见同时断言，确保「静默」和「动画正常」不互相牺牲。
- **验收**：CI 51575166968 绿；同步 `19344b7` 后三路产物 `+135dd16`；热更新 sair/launcher 触发版本变更时 `xiaozhi.log` 与 `launcher_stub.log` 均 **0 行**，PID 216/168 不变、uptime 连续；`python3 scripts/test_wake_hud.py --all` **18/18 全通过**（31 单元断言 + 7 静态护栏 + 11 真机）；`sh scripts/verify_launcher_artifact.sh` **22 PASS / 0 FAIL**。

### 4.28 T5.46 反复卡死重启的真正根因：xwebd client_fd 泄漏 → TCP slab / SUnreclaim 侵蚀 ✅（2026-12-26，xwebd 1.6.0-dev.726+725a615.dirty）
- **现象**：12-26 18:36:47 整机冻结，18:38:03 硬件看门狗复位（`reboot_reason.log`: `abnormal_reboot last_heartbeat_76s_ago last_uptime=6920s last_free=3204KB last_sunrec=7212KB last_load=5.05`）。心跳、`health_stub.log`、`charge_log.csv`、`slab_watch.log` 四路采样同步断档；dmesg 无 OOM/panic。此前 16:41 那次 `last_free=3120KB / last_sunrec=7140KB`、12-25 22:18 那次 `sunrec=7424KB`，水位高度一致。
- **定位链**：`slab_watch.sh` 显示稳态 `TCP` slab 每分钟 +9~15KB（17:56 885KB → 18:35 1257KB），`sunrec` 6684→7284KB；`sair_rss` 1480→1080KB、`Cached` 6360→1544KB，内存回收风暴。`reboot_reason.sh` + `slab_watch.sh`（T5.45 落地）是定位本次问题的关键可观测性基础。
- **根因（返回值语义二义性）**：`worker_loop()` 用 `if (ret != 1) close(client_fd);` 决定关闭，把返回值 `1` 当成「已移交所有权给上传子进程」；但 `plugin_gateway.c` 的 `xwplug_forward()` 对**所有插件转发成功**也返回 `1`（表示 HTTP 响应已发送），`handle_upload*` 同样返回 `1`。于是每次面板轮询插件接口（`/api/plugin/*`、`/api/files`、`/api/processes` 等）和每次上传都在 worker 中永久泄漏一个 `client_fd`。实测 worker 持有 **738 个 fd（720 个 socket）**，其中 12 个 CLOSE_WAIT，7xx 个 socketpair/未入 /proc/net 表的残留 socket；`TCP` slab 与 `SUnreclaim` 随请求数线性上涨，最终 64MB 内存被侵蚀到回收风暴 → 60s 看门狗复位。
- **修复**：`worker_loop()` 改为 `(void)handle_request(client_fd); close(client_fd);` 无条件关闭 accept 得到的 fd，并对 `client_fd` 置 `FD_CLOEXEC`；上传子进程 fork 时已持有独立 fd 副本，父进程关闭不影响其响应。去掉 `handle_upload*` 中的额外 `close()`，避免双 close。
- **踩坑**：① 第一轮只给 `handle_upload`/`handle_upload_raw` 父进程补 `close(client_fd)`，压测 8 次上传虽正常，但设备运行两小时后 fd 仍涨到 738 —— 因为主因是**插件转发的返回 1**，不是上传；② 排查 fd 归属时 busybox 的 `${s#socket:[}` 会把 `[` 当 glob 字符类，须用 `sed 's/.*\[//;s/\]//'`；③ `/proc/net/tcp` 与 `/proc/net/unix` 只列出部分 socket inode，大量泄漏 fd 的 inode 不在其中，不能仅凭 CLOSE_WAIT 计数判断泄漏规模，要看 `/proc/<pid>/fd` 总数与类型分布。
- **验收**：CI 51948944951 绿，`device/xwebd/prebuilt/xwebd` 版本 `1.6.0-dev.726+725a615.dirty`；部署后 `CLOSE_WAIT` 12→0、worker fd 738→26、`TCP` slab 951KB→4KB（TOP5 消失）、`MemFree` 4048→22936KB、`SUnreclaim` 6640→5464KB；28 次混合请求（20 次插件路由 + 5 次 raw 上传 + 3 次 multipart）后 fd 仍 26、CW=0、TCP slab 1.4KB；70s 后稳态采样 `inc=[]` 不再出现 `TCP`。**原则：accept 得到的 fd 一律由 accept 方无条件 close，绝不用 handler 返回值兼表「成功」与「所有权移交」。**

### 4.29 T5.47 顶部呼吸灯三入口统一：面板常驻、设备端设置中心、语音 + 夜间定时 ✅（2026-12-28，sair 4.1.6-dev.598+f56a1d1 / xwebd 1.6.0-dev.729+f56a1d1.dirty / launcher 2.3.54-dev.729+f56a1d1.dirty）
- **背景**：设备顶部「精灵触角」呼吸灯对应 `/sys/class/leds/led-power`（`max_brightness=1000`，亮度周期起伏）。原厂 `mqtt_custom_server` 有 `led_ctrl`/`close_led_ctrl`（Unix socket `0x2cec`）和 `setting.so` 的 `led_shut_down` 符号，但原厂设置菜单**没有**呼吸灯开关；竞品（小爱音箱、牛听听、火火兔）均已把顶部/耳部状态灯做成独立开关 + 夜间定时，关灯不影响语音交互。本项目底层 `POST /api/services/toggle {"service":"led","action":"disable"}` 早已打通，但开关嵌在 `lights` 插件条目内，而设备默认未安装 `lights` 插件，导致用户根本看不到入口。
- **落地（单一权威状态源）**：三入口全部读写 xwebd `/api/services` 与 `/api/services/toggle`，不另存第二份配置，避免面板/设置中心/语音/夜间定时状态分裂。
  1. 面板常驻：`panel/static/app.js` 的 `refreshXwebdServices()` 常驻「顶部呼吸灯（精灵触角）」与「夜间定时熄灯（22:00–07:00）」两项；`lights` 插件条目内移除呼吸灯开关，只留屏幕背光与按键背光；文案由「设备正面的呼吸灯」更正为顶部触角灯。
  2. 设备端设置中心：`launcher_stub.c` 设置页重排为 4 行（网络 / 声音与显示 / 语音与灯光 / 外观与关于），新增「呼吸灯」胶囊开关卡；通过内嵌 `127.0.0.1:8080` 轻量 HTTP GET/POST 与 xwebd 同源（busybox wget **不支持 POST**，故不能用 `wget --post-data`），打开时与每 1s 回读权威态，点击后 `g_tap_dirty=1` 立即重绘；`scripts/gen_dash_assets.py` 的 `SMALL_CP` 补「呼吸灯光顶触角夜间定时熄亮精灵」字，`settings_draw` 与 `dash_text`/`dash_tiny_text` 共用该字库，缺字会变成 10px 空白步进。
  3. 语音与夜间定时：sair 新增 4 个 MCP 工具 `self.led_off`/`self.led_on`/`self.led_night_on`/`self.led_night_off`（描述含中文触发词，tools/list 19 项、3297B < 8192B 熔断阈值），经 loopback POST 统一落地；xwebd 新增持久键 `led_night`（默认 0），`led_night_in_window()` 用 `localtime_r` 判 22:00–07:00，主循环每 30s 检查并在窗口跃迁时应用；夜间窗口内用户手动开灯会清 `g_led_night_enforced`，手动优先于定时；`/api/services` 的 `led` 对象增加 `night_mode` 字段。
- **踩坑**：① `g_led_last_poll_ms` 定义在 `settings_open`/`settings_tick` 之后导致 CI 编译失败，状态变量必须放在首次引用之前；② 部署 xwebd 时 `ps -w | awk '/[x]webd/'` 匹配到了 adb shell 自己命令行里的 "xwebd" 字样，把当前 shell 一并 kill 导致后续命令没跑，须只按进程 comm 精确匹配；③ `fx_event` 触发设置中心要求格式 `"settings <mono_ms>"`（`mono_ms ≈ /proc/uptime×1000`），单独写 `settings` 会被 `sscanf != 2` 静默忽略；④ 模拟 goodix-ts 触摸注入 `ABS_MT_TRACKING_ID=-1` 时 `struct input_event` 的 value 为 `uint32`，需 `& 0xFFFFFFFF`；⑤ MQTT 控制消息经 `/tmp/service/mqtt_custom_server` 异步生效，亮度采样要等 2–3s 再看稳态，不能只看紧邻的一条读数。
- **验收**：CI 52200367579 绿（首次 52200222751 因变量顺序失败）；三路热更新 PID 213/263 连续、uptime 连续；真机触摸注入点击设置中心呼吸灯卡，`brightness` 降至 0、`led=0`、`/api/services` `led.enabled=false`，两页 framebuffer 截图 ON/OFF 胶囊与字库均正确；面板 API 关/开与 `led_night` 开关持久化通过；临时将系统时间调至 22:30 实测夜间定时开启后亮度稳态归 0、恢复时间并关闭定时后呼吸曲线回来（`led=1` 手动态保留）；sair 二进制 strings 确认 4 个工具入库。

### 4.30 T5.48 设置页布局重排 + 夜间熄灯开关 + 关于本机版本弹窗 ✅（2026-12-28，launcher 2.3.54-dev.733+03bf84d.dirty）
- **用户反馈**：①「关于本机」版本号在卡片内超框截断；②设备端设置中心缺少「呼吸灯夜间熄灭」开关；③整体布局不合理，如顶栏右上角孤立的「自动 明亮」、WiFi 与「日期与时间」同在「网络」分区一行。
- **落地**：
  1. **语义重排为 5 组**：`网络`（WiFi 独立整行 752px，右侧「已连接」状态）/ `声音与显示`（系统音量 + 屏幕亮度）/ `灯光`（呼吸灯 + 夜间熄灯）/ `语音与外观`（语音唤醒 + 外观主题）/ `时间与关于`（日期与时间 + 关于本机）。卡片高 68→54、行距 80，顶栏右上角主题文字移除，主题状态只在「外观主题」卡副标题展示。
  2. **夜间熄灯开关**：`settings_led_poll()` 同时解析 `/api/services` 的 `led.night_mode`，新增 `settings_toggle_led_night()` POST `{"service":"led_night","action":"enable|disable"}`，与面板/语音共用 xwebd 权威态；设置中心打开时与每 1s 同步，点击立即重绘。
  3. **关于本机弹窗**：新增 `g_about_active` 独立子页状态机（`about_page_open/close/draw/tap`），卡片副标题改为「点按查看详情版本信息」，弹窗以 752px 宽卡片完整显示 `launcher` / `sair` 全版本串、IP、电量与充电态、系统时间，点按任意处返回设置中心；同步接入 `settings_tick`、`owner_is_active()`、tap/draw 分发。
- **踩坑**：① `scripts/gen_dash_assets.py` 的 `TITLE_CHARS` 与 `SMALL_CP` 是**两套独立字库**——弹窗标题走 `dash_title_text`（`TITLE_CHARS`），补了 `SMALL_CP` 后顶栏「关于本机」仍整串空白，必须补 `TITLE_CHARS`；② 原 `SMALL_CP` 缺「屏」「幕」「启」，导致旧版「屏幕亮度」实际只显示「亮度」、夜间开关副标题「开启」缺字，本次一并补齐；③ 新增子页状态须同时接入 draw/tap/`settings_tick`/`owner_is_active()` 四处，否则会与充电动画或按键活动打架；④ `settings_section(y)` 标签占 `y-2..y+22`，卡片 y 需 ≥ `y+22` 才不重叠，最终取 `section y = 卡片 y - 22`。
- **验收**：CI 52203670001 绿；真机触摸注入点击「夜间熄灯」卡，`led_night` 0→1、`night_mode` false→true 且持久配置同步；点击「关于本机」卡弹出完整版本 `2.3.54-dev.733+03bf84d.dirty` / `4.1.6-dev.600+3412aab`，双页 framebuffer 截图确认无超框、点按返回正常；launcher PID 213 连续、三路 ERROR、两份日志 0 行。

### 4.31 T5.49 英文/数字小字模糊与边缘粗糙：去除 ASCII 1px 描边 + 8x 超采样 ✅（2026-12-28，launcher 2.3.54-dev.737+b764d87.dirty）
- **用户反馈**：「个人觉得英文和数字的显示很模糊，边缘很粗糙，能否优化一下」——设置页 `WIFI 6-801`、`IP 192.168.8.116 2.4G`、`20 / 40`、`OFF` 与「关于本机」版本串（`launcher 2.3.54-dev.735+0a6674c.dirty` 等）笔画粘连发糊，尤以小字为甚；中文与 dashboard 48x68 大时钟则清晰。
- **根因**：`scripts/gen_dash_assets.py` 的 `make_font()` 对 ASCII 统一加 `stroke_width = SS`（4x 超采样下即 **1 逻辑像素描边**），且使用圆头粗重的 `SFNSRounded.ttf`，16pt 在 18x20、12pt 在 12x14 格子里加粗后笔画互相粘连；`'.'` 还被单独画成 4px 直径圆点，advance 仅 4px，与数字贴死。而 `dash_blit_tint()` 的 alpha 混合本身是正确的抗锯齿，问题在**字库生成阶段已把笔画糊死**，非设备端混合 bug。
- **落地**：
  1. `FONT_SMALL_ASCII` 从 `SFNSRounded.ttf` 改为 `SFNS.ttf`（非圆头、笔画利落），`make_font()` ASCII `stroke_width = 0`，中文仍用 Hiragino Sans GB；ASCII 垂直中心对齐（去掉原 `+1*SS` 下移），与中文基线协调。
  2. 超采样 `SS` 4→8；`pack_alpha()` 增加 `crisp_alpha()` 轻度收敛低 alpha 灰边（`a<=8→0`、其余 `(a-8)*255/235`），让 RGB565 屏上边缘更利落而不产生硬锯齿。
  3. `'.'` 直接用字体渲染并按数字底对齐（`digit_bot - bbox[3]`），不再手绘大圆点；`glyph_metrics()` ASCII 左对齐 `x_left=0`、advance = 字宽 + 2px（上限 `w-1`），避免右侧裁切。
- **验证方法**：从新旧 `dash_assets.h` 提取 `g_dash_small_font`/`g_dash_tiny_font` + advance 表，按设备 `dash_blit_tint` 的 alpha 混合公式在浅色卡片上模拟渲染对比；`WIFI 6-801` 宽度 130→108px、`launcher 2.3.54-dev.735+0a6674c.dirty` 484→386px，英文更清爽且不会超框。

### 4.32 T5.50 休眠屏保时钟模糊：原生 60×85 数字字形取代 1.25× 双线性放大 ✅（2026-12-28，launcher 2.3.54-dev.739+c9a3ed5.dirty）
- **用户反馈**：「休眠面板上时钟显示也很模糊，请优化一下」——屏保 `21:18` 边缘出现明显红/绿/蓝彩边与锯齿，而 dashboard 48×68 大时钟 `09:55` 清晰。
- **根因**：`saver_clock_draw()` 为沿用 T5.28 的 60px 紧凑推进，把 `g_dash_digit_atlas`（48×68）做 **1.25× 双线性放大**到 60×85，并对 RGB565 颜色与 alpha 逐像素重新插值。位图放大后白主体与深蓝阴影在亚像素边缘混合，再经 RGB565 量化即产生彩色毛边与二次模糊；dashboard 用 1:1 直绘故无此问题。
- **修复**：`scripts/gen_dash_assets.py` 重构 `make_digit_atlas(w,h,pt,stroke,sx,sy)`，新增 `g_dash_saver_digit_atlas`（60×85、70pt、8× 超采样 + LANCZOS，与 dashboard 同风格），`saver_clock_draw()` 改为 `dash_blit_rgba()` 1:1 直绘，保留数字 60px / 冒号 30px 推进与冒号居中偏移。字库 +168KB（`/var/upgrade` 6.4MB 可用，影响可忽略）。
- **原则**：预渲染位图切忌非整数倍软件插值放大；需要更大字号时直接以目标像素尺寸重新超采样生成，1:1 输出。
- **验证方法**：从新旧 `dash_assets.h` 提取数字图集，按设备 `dash_blend_px` 混合公式在深色背景上模拟 `21:18`，旧版边缘可见红绿彩边与阶梯，新版边缘平滑、阴影柔和；真机进入屏保抓帧确认。

### 4.33 CI 构建版本号误带 `.dirty`：dirty 判定排除构建产物 ✅（2026-12-28）
- **用户反馈**：「设置是在 launcher_stub 里面吗？」「如果是 ci 触发的话，为何版本号后缀有.dirty」「所有 dirty 的定义到底是怎样的？ci 生成的是否应该加 dirty，如果源码没改的话」。
- **根因**：`scripts/version.sh` 用 `git status --porcelain --untracked-files=no` 判定 `.dirty`，范围包含所有已跟踪文件，而 `device/*/prebuilt/*` 也是被 git 跟踪的。CI 顺序编译 `assistant → xwebd → launcher`，每个 `build.sh` 都会把二进制与 `version.h` 覆盖回 `prebuilt/`，因此第一个模块干净（`4.1.6-dev.608+c9a3ed5`）、后两个模块在计算版本时必然看到前序产物变更而误报 `1.6.0-dev.739+c9a3ed5.dirty` / `2.3.54-dev.739+c9a3ed5.dirty`，违背 `README.md`「同一提交重复构建版本一致」的约定。
- **修复**：`version.sh` 的 dirty 判定加 pathspec `-- . ':!*/prebuilt/*' ':!*/build/*'`，仅统计源码/资源改动；本地改源码未提交仍带 `.dirty`，CI 纯提交构建与 tag 发布均不带。
- **原则**：`.dirty` 语义是「源码含未提交变更、不可由 commit 复现」，构建脚本自身回写的产物不能算作源码脏；版本后缀只由提交与源码状态决定，与构建顺序无关。
- **验收**：CI 52209319852 绿，三端版本全部无 `.dirty` 且同一 SHA `4f57d32`（sair `4.1.6-dev.611+4f57d32` / xwebd `1.6.0-dev.742+4f57d32` / launcher `2.3.54-dev.742+4f57d32`）；`verify_launcher_artifact.sh` 20 PASS/0 FAIL；临时仓库模拟确认「仅产物变更→不 dirty、源码变更→dirty」，本地改源码后 `build.sh` 输出 `...+32e8ebb.dirty` 亦确认生效。

### 4.34 launcher 热更新机制与 sair 对齐：cmd.json 自轮询 + 自写热更新标记 ✅（2026-12-28）
- **用户反馈**：「热更吧，同时注意一下，启动器的热更新似乎与其他的方法不一致，请顺便调整一下」。
- **不一致点**：① sair 只需写 `/tmp/sair_cmd.json` 就会由 `api_server` 轮询后自行 execvp，而 launcher 必须额外 `kill -SIGUSR1` 才能绕过 `get_msg()` 30s 阻塞；② launcher 的 `hot_update:true` 识别依赖 xwebd `/api/launcher/upgrade` 预先写 `.launcher_hot_update` 标记，adb 手动热更不写该标记时状态文件误报 `hot_update:false`（sair 则通过 `app_running_list` 共享内存自识别）；③ applib 定时器 SIGUSR1 触发 `do_launcher_hot_update()` 时 cmd.json 不存在仍打 WARN `no upgrade cmd ... ignored`。
- **修复**（`device/launcher-stub/launcher_stub.c`）：新增 `launcher_cmd_poll()` 在 `ui_thread` 约 0.75s 低频节拍检查 `/tmp/launcher_cmd.json`，发现 `upgrade` 即向自身发 SIGUSR1 走原有快速 execv 路径——从此仅写 cmd.json 即可热更，外部 SIGUSR1 保留兼容；新增 async-signal-safe 的 `pid_to_dec()` / `launcher_write_hot_mark()`，在 execv 前由 launcher 自己写 `.launcher_hot_update`（当前 PID），不再依赖调用方；`do_launcher_hot_update()` 仅在 cmd.json 存在但内容不符时打 WARN，applib 定时器信号静默返回。
- **原则**：同类进程的热更新语义应统一为「写命令文件即触发、进程自识别热更新态」，外部信号只作加速兼容而非必要条件。
- **验收**：CI 52210164006 绿，三端版本全部无 `.dirty` 且同一 SHA `395e93a`（sair `4.1.6-dev.614+395e93a` / xwebd `1.6.0-dev.745+395e93a` / launcher `2.3.54-dev.745+395e93a`）；`verify_launcher_artifact.sh` 20 PASS/0 FAIL；先用旧信号载入新 launcher，再仅原子写 `/tmp/launcher_cmd.json`（不发 SIGUSR1），3s 内自动 execv、`hot_update:true`、PID 213 连续、uptime 未中断；sair 仅写 cmd.json 生效；xwebd 冷重启后 `/api/version` 正确、fd 26/27、CLOSE_WAIT 0；三路 ERROR、两份日志 0 行。

### 4.35 面板部署页启动器需手选文件：接入本地产物自动上传流程 ✅（2026-12-28）
- **用户反馈**：「在部署页面，启动器部署是选择文件并更新，但是其他两个直接更新就行，请再次解决一下更新方式的不一致」。
- **根因**：无线部署模块 `wlMod-deploy` 中，面板内核 `doXwebdUpdate()` 与语音助手 `doHotUpdate()` 均先查 `/api/local-versions`，由后端 `_local_artifact()` + `_find_xwebd_binary()` / `_find_sair_binary()` 自动取仓库 `prebuilt/` 最新产物并经 `/api/upload` 推到设备；唯独启动器走 `launcherUpdatePick()` → `<input type="file">` → 前端 multipart 上传到 `/api/files/upload` → `/api/launcher/upgrade`，多了「选择文件」一步。设备端 T5.52 已对齐热更新机制，不一致残留在面板层。
- **修复**：
  - `panel/adb_manager.py`：新增 `_find_launcher_binary()`（prebuilt/build 候选顺序与其他两路一致）。
  - `panel/server.py`：`_local_artifact()` 支持 `launcher`（宏 `LAUNCHER_VERSION`、源码目录 `launcher-stub`），`/api/local-versions` 增加 `launcher*` 字段；`/api/launcher/upgrade`（及兼容别名 `/api/launcher/update`）改走 `_launcher_upgrade_common()`，与 `/api/assistant/upgrade` 同构：本地版本与设备一致时返回 409「无可更新版本」，否则自动读取本地产物经 `/api/upload`（`X-Filename: launcher_new`）上传后调用设备端 `/api/launcher/upgrade`；显式传 `path` 时保留兼容。
  - `panel/static/index.html` / `app.js`：启动器部署卡改为「更新」按钮（`doLauncherUpdate()`，与 `btnXwebdUpdate` 同样式），移除隐藏 file input 与 `launcherUpdatePick()`；按钮逻辑对齐 `doHotUpdate()`（版本对比、确认框、热更新轮询、冷更新重连）。帮助文案同步。
- **原则**：同类三路部署应共用「本地产物发现 → 版本比对 → 自动上传 → 执行更新」同一条链路；仅特殊产物（如有线注入模式的 `manager_patched`）才保留手动选文件。
- **验收**：CI 52215084093 绿、`verify_launcher_artifact.sh` 20 PASS/0 FAIL；新 `/api/local-versions` 返回 `launcher_available:true` 与 `2.3.54-dev.748+147fb79`；版本一致时 POST `/api/launcher/upgrade` 返回 409「无可更新版本」；临时将设备状态版本改为 `2.3.54-dev.744-test` 后经面板一键更新，自动上传 826KB 并热更新回 `2.3.54-dev.745+395e93a`；随后 CI 新产物生效，经面板一键更新真实升级 `2.3.54-dev.745+395e93a` → `2.3.54-dev.748+147fb79`，`hot_update:true`、PID 213 连续、uptime 未中断、两份日志 0 行。

### 4.36 Safari 无线连接不记 IP：前端无持久化 + 增加自动搜索设备 ✅（2026-12-28）
- **用户反馈**：「请分析一下为何在 safari 浏览器里，面板无线登陆的方式，无法记住输入的 ip 地址」「可以按照你的方案来改，同时请设计增加自动搜索的方式来连接，这个更加方便」。
- **根因**：`index.html` 的 `#deviceHost` 是 `<input type="text" value="">` 且无 `name`/`autocomplete`，`connectDevice()` 只把 host 写入内存 `S.wl.host`，全文件 0 处 `localStorage`/cookie/URL 持久化；Chrome 靠启发式表单自动填充看似"记住了"，Safari 自动填充更保守故不回填。服务端 `/api/info` 虽有 `xwebd_host`，前端也未消费。
- **修复**（`panel/server.py`、`panel/static/{index.html,app.js,style.css}`）：
  - IP 记忆优先级：`URL ?host=` > `localStorage['zb_panel_host']` > `/api/info` 的 `xwebd_host` / `default_host`；连接成功后 `saveHost()` 同时写 localStorage 并 `history.replaceState` 更新 URL（try/catch 兼容 Safari 隐私模式）；`#deviceHost` 补 `name="deviceHost" autocomplete="off"` 避免原生自动填充与脚本回填冲突。
  - 自动搜索：`GET /api/discover` 多源发现——ADB 设备 `get_device_ip()` + `arp -an` 活跃主机 + ARP 不足时补扫本机最可能命中的 `/24`，过滤本机/组播/广播/保留地址，64 线程并发请求 `http://<ip>:8080/api/version` 验证并取版本号；前端「搜索设备」按钮展示候选（含 USB `localhost` 快捷项、来源标签、xwebd 版本、上次连接标记），仅发现 1 台且未连接时自动填入并直连，多台点击候选即连。
- **原则**：浏览器对裸文本框的自动填充策略不可依赖，需要"记住"的状态必须由页面显式持久化；局域网设备发现放在后端执行，规避前端跨域限制。
- **验收**：`GET /api/info` 返回 `xwebd_host` 与 `default_host`；`GET /api/discover` 约 0.5s 发现 `192.168.88.116`（`source=adb`、`version=1.6.0-dev.745+395e93a`、`subnet=192.168.88.0/24`），不再探测组播地址；`py_compile` 与 `node --check` 通过。

### 4.37 服务概览三行信息不对称：统一「状态点 + 运行状态 + 版本号」 ✅（2026-12-28）
- **用户反馈**：「面板中的概览，三个信息显示不对称，状态有已注入和已运行，还有 pid，日志级别，个人觉得显示已运行，版本号即可」。
- **根因**：`app.js` 三处分别硬编码——xwebd 为 `运行中 · v…`，sair 额外拼 `PID`，launcher 用安装态「已注入」并额外拼「日志 ERROR」；`/api/launcher/status` 实际已返回 `running`（`/proc/<pid>/exe` 校验）却未使用。另 `refreshXwebdStatus()` 误用 `sr.telnet` 判断 xwebd 运行，而 `/api/services` 中 `telnet` 是对象 `{"running":...}`，恒为 truthy。
- **修复**（`panel/static/app.js`、`index.html`、`style.css`）：新增 `setSvcOverview(id, state, version, detail)` 统一渲染 `<span class="conn-dot svc-overview-dot …></span>已运行 · v<版本>`；状态值统一按进程运行态（`running`/`native`/`stopped`/`not_installed` → 已运行/原生运行中/未运行/未安装）；PID 与日志级别下沉为 meta 的 `title` 悬浮提示，设置页原字段不变；xwebd 判据改为 `sr.xwebd.running`；三行「配置」按钮改 `openServiceSettings()` 直达各自设置卡片。
- **原则**：同一列表内的多行摘要必须同构（相同字段、相同状态语义、相同文案）；调试细节放悬浮提示或专页，不混入概览正文。
- **验收**：面板服务重启后以真实设备响应执行三处刷新函数，三行输出分别为 `已运行 · v1.6.0-dev.745+395e93a`、`已运行 · v4.1.6-dev.614+395e93a`（`title="PID 263 · 日志 ERROR"`）、`已运行 · v2.3.54-dev.748+147fb79`（`title="PID 213 · 日志 ERROR"`）；四种异常状态与 `openServiceSettings()` 单测通过；`py_compile`/`node --check` 通过。

### 4.38 T5.53 查词页字体模糊：大字去阴影 + IPA 抗锯齿字库 + 释义增字距 ✅（2026-12-28，launcher 2.3.54-dev.804+68c88f6）
- **用户反馈**：「查单词页面的字体也需要优化一下，现在看起来有点模糊」——T5.49 已优化小字，但查词结果卡仍由三套粗糙渲染叠加：单词大字（36x46 SFNSRounded + `dash_big_center(..., shadow=1)` 深蓝偏移阴影）、中文释义（16px 1bit 点阵、`muted` 浅灰、零字距）、IPA 音标（24px 1bit 点阵 + `[]`/ASCII 走 5x7 放大 4 倍）。
- **根因**：① 大字阴影先以 `0x014A` 画在 `(x+1,y+2)` 再叠主体，抗锯齿边缘与深色混合出灰边发糊；② 1bit 点阵在 RGB565 屏上锯齿明显，方括号与重音符号尤其粗糙；③ 释义 16px 中文按 `px` 无间距推进，长释义笔画粘连、颜色偏浅。
- **落地**：
  1. `scripts/gen_dash_assets.py`：`BW/BH` 36x46 → 42x50，大字 `SFNSRounded 38pt + 8x 超采样 + crisp_alpha`，`dash_big_center` 调用改 `shadow=0`；新增 160 字形 `g_dash_ipa_atlas`（Arial Unicode 26pt、20x28、8x 超采样 + 0.25px 微描边 + 软 alpha），按墨迹左对齐、推进宽度 = 真实墨宽 + 2px，`[]` 沿用 T5.25 上移 3px；`fb_ipa_text()` 优先 `dash_ipa_lookup()` + `dash_blit_tint()`，保留 `ipa_24.bin` / 5x7 回退。
  2. `launcher_stub.c`：新增 `dash_big_width()` 用于长词降级判断与输入框大字排版；新增 `ov_def()`（深墨/浅青）与 `word_def_draw()`（中文推进 `px+2`、行高 `px+10`），释义不再用 `fb_subtitle()` 的零字距与浅灰；充电动画百分比同步受益于 42x50 大字。
- **踩坑（两轮真机返工）**：① 首版 IPA 用 26x28 居中锚点却以「最右墨迹列 +2」推进，字距比墨宽大近一倍且 `crisp_alpha` 使细笔画发虚；② 第二版改左对齐时误写 `dx = SS - left` 再 paste 已裁剪的图，导致负坐标裁剪、`[]` 与 `ˈ` 等窄字形整字丢失——正确做法是 `paste(crop(left..right+1), (SS, 0))`；③ 触摸注入排查期间发现 `/dev/input/event2` 的 ABS 注入在热更后不可靠，改用 `/tmp/fx_event` 的 `word <ts> <word>` 入口可稳定触发查词卡验收。
- **验收**：CI 52252881959 → 52253262209 → 52254174172 绿，`test_wake_hud.py --unit` 31/31 + 静态护栏 8/8；真机热更 `2.3.54-dev.804+68c88f6`、PID 213 连续、`hot_update:true`，`/dev/fb0` 抓取 `hello` 与 `infrastructure` 两张结果卡：`infrastructure` 大字边缘利落无灰边、释义深墨透气、`[ˈɪnfrəstrʌktʃər]` / `[ˈɪnfrəstrʌktʃə(r)]` 平滑饱满；三路日志仍 ERROR，`launcher_stub.log`/`xiaozhi.log` 均 0 行，`/var/upgrade` 41%。
### 4.39 T5.54 抗锯齿中文点阵字库：GBFA 18x20 全字集 + 查词释义接入 ✅（2026-12-28，launcher 2.3.54-dev.810+423999a）
- **用户反馈**：「继续，把抗锯齿中文点阵字库也做出来」——T5.53 后查词页大字与 IPA 已抗锯齿，中文释义仍是 16px 1bit 点阵，且 `n.` 等英文走 5x7 放大 2 倍，锯齿与马赛克明显。
- **方案**：释义内容是词典动态返回（384B 任意汉字），不能只扩 `dash_assets.h` 的固定文案字表；改为独立 mmap 只读全字集字库，避免占用仅 57MB 设备内存中的堆空间。
- **落地**：
  1. `device/launcher-stub/gen_aa_gbfont.py`：复用 `gb2312_16.bin` 的 7445 字并补齐 ASCII 0x20-0x7E（7540 字形升序），Hiragino Sans GB / SFNS 16pt + 8x 超采样 + LANCZOS + 1 超采样像素（0.125px）微描边 + soft alpha（去 <=3 灰边），输出 `gb2312_aa18.bin`（18x20、1B/px alpha、2.65MB）。格式 `GBFA` 与 `GBF2` 同布局（magic + count/idx/bmp + w/h + 8B 索引项），便于设备端复用二分查找。
  2. `launcher_stub.c`：新增 `aa_ensure()` / `aa_lookup()` / `aa_ink_adv()`（`res_open("background/gb2312_aa18.bin")` 优先 udisk，mmap 只读，不命中或格式不符回退 16px GBF16）；`word_def_draw()` 改用 `dash_blit_tint()` 混合抗锯齿 alpha，中文 +2px 字距、ASCII 按真实墨宽推进、行高 22px；`dash_blit_tint` 补前向声明。
  3. `.github/workflows/build-sync.yml`：字库纳入 CI 产物拷贝、artifact 与 `SOURCE_MD5`。
- **踩坑**：本地模拟初版用 `STROKE=2`（0.25px）导致 18x20 细笔画粘连；四行严格对照后确定 `STROKE=1`（0.125px）+ soft alpha 最饱满且不糊。另注意 `word_def_draw()` 定义位置早于 `dash_blit_tint()`，需前向声明。
- **验收**：CI 52255549922 → 52255829175 绿；字库 `adb push` 到 `/mnt/udisk/zhiban/background/gb2312_aa18.bin` 后 MD5 一致（`01471994e7cd4db9ebee1f032745b36c`）；热更 `2.3.54-dev.810+423999a`，PID 213 连续、`hot_update:true`；`/dev/fb0` 真机抓取 `infrastructure` 与长释义 `hello`：`n.` 平滑无马赛克、中文笔画边缘利落、两行释义行高 22px 与音标 chip 不重叠；三路日志仍 ERROR，`launcher_stub.log`/`xiaozhi.log` 0 行，`/mnt/udisk` 占用 19%。

### 4.40 T5.55 设置页与识字页次要中文统一 GBFA：两档全字集 + 排版零跳变 ✅（2026-12-28，launcher 2.3.54-dev.814+7632efd）
- **用户反馈**：「把设置页和识字页的次要中文也统一到这套字库」。
- **现状**：两页次要中文全部经 `dash_text()`（18x20）与 `dash_tiny_text()`（12x14）绘制，已是 8x 超采样抗锯齿，但字形内嵌于 `dash_assets.h`，仅覆盖 345 个固定文案字；动态文本（WiFi SSID、拼音提示、页码等）一旦出现表外汉字就会缺字跳过。
- **落地**：
  1. `gen_aa_gbfont.py` 参数化为两档配置，18x20 档字节完全不变（MD5 `01471994…`），新增 `gb2312_aa14.bin`（14x16、13pt、无描边 + `crisp_alpha`，1.67MB）供次级小字/拼音/提示行；原 12x14 中文笔画过密发糊，放大到 14x16 后卡片剩余高度（y+30..y+46）与 58px 网格拼音仍可容纳。
  2. `launcher_stub.c`：`aa_*` 改为 `g_aa[2]` 两档结构，`aa_ensure(id)` / `aa_lookup(id, cp, adv)` / `aa_ink_adv()` 按档加载 mmap；新增 `aa_adv_for()` 对齐内嵌 `glyph_metrics()` 的推进规则（`.` 4/3、空格 5/3、ASCII 墨宽 clamp、中文全宽）；`dash_text` / `dash_text_width` 优先 18x20 GBFA，`dash_tiny_text` / `dash_tiny_width` 优先 14x16 GBFA，内嵌字库仅作字库文件缺失回退；启动时 `aa_ensure_all()` 预热，识字主网格 24px 汉字（内容主体）与查词释义保持原有路径。
  3. `.github/workflows/build-sync.yml`：`gb2312_aa14.bin` 纳入 CI 产物、artifact 与 `SOURCE_MD5`。
- **踩坑**：验收期间连续抓图把设备 `/tmp` tmpfs（27MB）写满，导致 `dd if=/dev/fb0` 写 0 字节、`fx_event` 写入失败；清理 `/tmp/zb_fb_*.raw` 与 `/tmp/tap_*.bin` 后恢复。另后台任务执行 `git push` 被沙箱拦截读取 `~/.ssh/id_ed25519`，前台重试即成功。
- **验收**：CI 52257880318 绿，单测 8/8 + 静态护栏全通过；`gb2312_aa14.bin` MD5 设备端一致（`af4161bd9a4c728e1c95ddb36261f667`）；热更 `2.3.54-dev.814+7632efd`，PID 213 连续；真机抓取设置中心、识字主卡、识字字库列表三页：SSID/状态行/开关说明/拼音/分页全部抗锯齿清晰、无溢出与缺字；三路日志仍 ERROR，`launcher_stub.log`/`xiaozhi.log` 0 行，`/tmp` 余 27.1MB，`/mnt/udisk` 22%。

### 4.41 T5.56 识字字库字体评估与田字格 200px 抗锯齿 ✅（2026-12-28，launcher 2.3.54-dev.822+451ac5d）
- **用户反馈**：「字库的字体可以优化吗？」→ 澄清为「识字应用中的字库的字体」。
- **实测结论（与直觉相反）**：
  1. 识字字库列表的 24px 汉字走 `gb2312_24.bin` 1bit 楷体点阵；拿 Hiragino W6 / Heiti SC Medium / Songti SC Bold·Black 等 5 种 24×24 抗锯齿候选对比，当前 1bit 点阵反而笔画最扎实清晰，抗锯齿候选笔画变细发虚，故**网格不换字体**。
  2. 田字格 200×200 大字的字形源是 `hanzi-writer-data@2.0`（Arphic UKai 楷体派生）笔画轮廓，灰底稿与红色笔顺共用同一轮廓扫描线填充；**不可直接换另一套字体**（会与笔顺中心线错位，红笔盖不住灰底稿，见 DESIGN-识字应用.md §踩坑）。真正可见的锯齿来自 1bit 扫描线填充。
- **落地**：`launcher_stub.c` 新增 `fb_blend_px()`（复用横屏→竖屏映射）与 `g_lit_cov[200*200]`（40KB BSS）；`lit_poly_fill()` 升级为 `lit_poly_accum()` + `lit_cov_flush()`：4×4 子像素超采样（子行中心用定点坐标 `0..200*4*255` 与顶点 `*200*4` 比较，避免量化取整重复采样），每子像素 16 alpha，逐笔取 max 并集避免交叉处加深，灰底稿与已完成笔各自一次性混合到 fb；`lit_stroke_draw()` 拆分「已完成笔轮廓 mask」与「当前笔渐进粗刷」两段，保证红笔 100% 覆盖灰底稿。
- **踩坑**：首版把覆盖率写成逐行标量 `cov`，导致整块田字格被填成灰色/红色矩形；改为逐像素 `cov[200]` + 子行 `hit[200]` 后正常。定点坐标 `(y*4+sub)*255+127` 与 `pts_y*200*4` 同源，勿退回整数量化坐标。
- **验收**：CI 52261331054 绿，单测 8/8 + 静态护栏通过；热更 `2.3.54-dev.822+451ac5d`，PID 213 连续、`hot_update:true`；`/dev/fb0` 真机抓取「天」与 15 笔「影」的灰底稿及动态笔顺完成态：斜边阶梯消失、笔画交叉无加深、红笔完全覆盖灰底稿且无灰边；三路日志仍 ERROR，`launcher_stub.log`/`xiaozhi.log` 0 行，`/tmp` 余 27.1MB，`/mnt/udisk` 22%。

### 4.42 T5.57 识字字库表汉字：纠正 16px 点阵误判 + 26x26 同源楷体抗锯齿 ✅（2026-12-28，launcher 2.3.54-dev.826+52f88d4）
- **用户反馈**：「识字应用中的字库表中显示的汉字可以优化吗？」
- **纠正 §4.41 的误判**：§4.41 曾认为字库表 24px 汉字走 `gb2312_24.bin` 1bit 点阵并据此判定「网格不换字体」。复核代码发现 `lit_lib_draw()` 调用的是 `fb_subtitle(..., 24, e.hanzi)`，而 `fb_subtitle()` 内部走 `gb_lookup()`（主字库固定 `gb_ensure(16)`），即网格汉字实际是 **16×16 1bit 硬边点阵**（`gb2312_16.bin`），`px=24` 只影响推进宽度与坐标；CI 自 T5.35 起已停止打包 `gb2312_24.bin`，设备 `/mnt/udisk/zhiban/background/` 也没有该文件。因此格子里的字偏小、偏左上、锯齿明显，与周围已抗锯齿的拼音/状态行/分页栏反差很大。
- **对比实测**：并排比较当前 16px GBF16、24px GBF2 点阵、Hiragino W6 24×26、以及田字格 `glyphs.bin` 200×200 楷体 BOX 降采样到 26×26 + 3×3 膨胀混合 0.35/0.55 + gamma 0.78。UKai 加粗 0.35 笔画浓度与 Hiragino W6 接近、楷体同源、复杂字（影/森/学）不粘连；0.55 过粗略糊。
- **落地**：
  1. 新增 `device/launcher-stub/gen_lit_lib_font.py`：从 `data/glyphs.bin`（与田字格 200px 大字同源 Arphic UKai 轮廓）降采样生成 `lit_lib_aa.bin`（GBFA、26×26、299 去重汉字按 cp 升序、204,540B ≈ 200KB），不增加全字集体积。
  2. `launcher_stub.c`：`g_aa[3]` 新增 `AA_LIT=2`（26×26），`aa_ensure_all()` 预热；`lit_lib_draw()` 取 `e.hanzi` 的 codepoint 走 `aa_lookup(AA_LIT, cp)` + `dash_blit_tint` 居中绘制于 `gx+16, gy+2`（26px 占 gy+2..gy+27，与 gy+30 起的拼音留 2px 间隙），字库缺失回退原 `fb_subtitle`。
  3. `.github/workflows/build-sync.yml`：`lit_lib_aa.bin` 纳入拷贝、artifact 与 `SOURCE_MD5`。
- **验收**：CI 52262743906 绿，静态验证 23 PASS / 0 FAIL；MD5 设备端一致（`793d012e7647fd0ae0c681545bc7f94d`）；热更 `2.3.54-dev.826+52f88d4`，PID 213 连续、`hot_update:true`；真机抓图 `docs/screenshots/T5.57-lit-lib-aa.png` 对比 `T5.18-lib-light.png`：汉字更大更饱满、边缘平滑、格内居中、与田字格字形风格一致，无重叠或溢出；三路日志仍 ERROR，`launcher_stub.log`/`xiaozhi.log` 0 行，`/tmp` 余 27.1MB，`/mnt/udisk` 22%。

### 4.43 T5.58 查词中文释义被 2 行硬截断：扩至 3 行 + 省略号兜底 ✅（2026-12-28，launcher 2.3.54-dev.830+45f5f45）
- **用户反馈**：「查单词应用中，中文释义是否有可能被截断？我正在看 hello，感觉被截断了」。
- **根因**：`word_card_draw()` 调用 `word_def_draw(X+40, Y+140, W-80, 2, ...)`，最多 2 行（每行 640px ÷ 20px ≈ 32 汉字，合计约 64 字），超出直接 `break` 丢弃且无任何提示。有道 `hello` 首条释义完整为「int. 喂，你好（用于问候或打招呼）；喂，你好（打电话时的招呼语）；喂，你好（引起别人注意的招呼语）；<非正式>喂，嘿 (认为别人说了蠢话或分心)；<英，旧>嘿（表示惊讶）」，真机第二行末尾恰好停在 `<`。数据层 `json_str(resp,"i",def,384)` 与 `g_word_def[384]` 容量均足够，**截断只发生在绘制层**。
- **落地**：
  1. `word_def_draw()` 改为「先算后排」：缓存最多 160 个字形位置，行高 `AA_MAIN_H+1`（21px），`max_lines=3`；超容量时在末行预留 `...` 宽度（39px）并回退末尾会溢出的字形，再绘制 `...`，杜绝停在 `<` 这类残缺处。
  2. `word_card_draw()`：释义起点 `Y+138`、`max_lines=3`（末行底 Y+200）；音标两行 chip 下移至 `Y+206` / `Y+246`（底 Y+280），发音按钮 `Y+296` 不变，仍留 16px 间隙。
- **验收**：CI 52264862397 绿，静态验证 23 PASS / 0 FAIL；热更 `2.3.54-dev.830+45f5f45`，PID 213 连续；真机抓图 `T5.58-word-hello-def3.png`（hello 完整显示到「<英，旧>嘿（表示惊讶）」）、`T5.58-word-go-ellipsis.png`（go 386 字符超长，末行补 `...` 无残字/重叠）、`set` 3 行完整；三路日志仍 ERROR、0 行，`/tmp` 余 27.1MB，`/mnt/udisk` 22%。

### 4.44 T5.59 dashboard WiFi 图标过细：2px 弧线 + 4×4 子像素抗锯齿 ✅（2026-12-29，launcher 2.3.54-dev.836+a07ef2e）
- **用户反馈**：「dashboard都无线图标不够清楚，请优化一下」。
- **根因**：`dash_wifi_icon()` 在 20×20 状态胶囊内用 1px 硬边同心弧（半径 4/8/12、线宽 1px、扇区 `abs(dx) <= -dy*5/4`），未激活弧 `0xBDF7` 近白灰对比极低；与同排 `dash_battery_icon()` 的 2px 填充格视觉重量不匹配，弧线在真机上碎成细线。
- **落地**：`device/launcher-stub/launcher_stub.c` 改为 4×4 子像素覆盖率 + `dash_blend_px()` 混合到胶囊背景：2px 弧线（半宽 1px，±55° 扇形）、1.5px 实心圆点；激活 `0x1A5F`、未激活改淡蓝 `0x859F`、断连叠橙红 `0xE2C7` 斜杠；保持 20×20 占位与 `dash_status_pill()` 的 x+34 文字起点不变。
- **踩坑**：首版用局部 1/4 像素坐标 `X=(px*4+sx+2)-cx4` 却把圆心写成全局偏移 `(x+10)*4 / (y+16)*4`，距离场全部越界，真机抓帧发现 WiFi 图标整个消失。改为局部圆心 `cx4=40, cy4=64`、斜杠局部范围 `3*4..17*4` 后恢复。**教训**：SDF/子像素覆盖率绘制必须统一局部/全局坐标系，且必须真机抓帧验收，编译通过不代表画得出来。
- **验收**：CI 52465869579 绿，静态验证 23 PASS / 0 FAIL；热更 `2.3.54-dev.836+a07ef2e`，PID 207 连续、`hot_update:true`；`docs/screenshots/T5.59-dash-wifi-aa.png` 对比 `T5.49-font-dashboard.png`：弧线平滑饱满、层次分明、与电池图标协调；三路日志仍 ERROR、0 行，`/tmp` 余 25.7MB，`/mnt/udisk` 23%。

### 4.45 T5.60/T5.61 低电保护与定时关机：权威态统一 + 分级电源管理 ✅（2026-12-29，launcher 2.3.54-dev.845+b7b8ab0 / xwebd 1.6.0-dev.845）
- **用户要求**：「再补充一个低电保护的功能，请细化一下方案，然后开始按照优先级，先做低电保护，定时关机，定时开机需要根据验证的情况来定」。
- **统一架构**：xwebd `/var/upgrade/xwebd_persist.conf` 作为唯一权威态，新增 `low_bat_guard`、`timed_shutdown_min`、`timed_shutdown_deadline`；经 `/api/services`（`power` 对象）与 `/api/services/toggle` 暴露，launcher 设置中心、面板服务页、底层 `xwplug_battery` 插件三方共用，避免多处状态分裂。
- **P0 低电保护**：
  - 两级阈值（仅放电且未充电生效，开机/关机/充电动画期跳过，插线立即解除）：预警 `≤20% 或 ≤3.55V` → dashboard 应用卡片与字幕区之间显示橙红提示条「电量低，请及时充电」（滞回 >25% 且 >3.65V 解除）；危急 `≤5% 或 ≤3.35V` 连续 2s → 写 `/tmp/.low_bat_shutting_down` 与 `lowbattery.log`，调用 `fx_shutdown_start()` 自绘关机横幅 + `/sbin/poweroff -f`，不再依赖 `/tmp/sair_cmd.json` 与 applib 消息链。
  - `xwplug_battery.c` 读同一 `low_bat_guard`（缺键默认 1）；关闭时完全停发关机命令，检测到 launcher 接管标记时跳过重复写 `sair_cmd`；`/var/upgrade/poweroff` 伪低电拦截脚本保留。
  - 主设置页顶栏新增「电源」入口 → 「电源与定时」子页：电池实时状态（百分比/电压/充放电）+「低电保护」开关；面板「服务与功能」同步开关。
- **P1 定时关机**：同一子页「定时关机」卡整卡循环 `关闭 → 15 → 30 → 45 → 60 → 关闭`（对齐原厂菜单），deadline（epoch 秒）持久化、重启未过期继续执行、过期自动复位；到期前 30s dashboard 显示「即将关机 MM:SS」；到期复用 `fx_shutdown_start()`；面板增加 0/15/30/45/60 下拉同步。
- **踩坑**：
  1. `g_settings_page=2` 切换成功且日志有 `settings -> power subpage`，但 `draw_ui()` 仍固定调 `settings_draw()`，画面不变且热区错乱。教训：新增设置子页必须同时改绘制分发（`settings_draw()` 开头按 `g_settings_page` 分发）与点击分发。
  2. 顶栏 `dash_title_text()` 的 36px 大字集仅含「设置/查单词/识字」，写「电源与定时」会缺「源」「定」两字，显示为「电 与 时」。改用 18px 抗锯齿 `dash_text(80, 28, ...)` 自行绘制顶栏标题。
  3. 定时关机到点触发 `/sbin/poweroff -f` 后，首次重启 `/mnt/udisk`（`/dev/nand0p6` VFAT）未挂载、launcher/sair 未自启，`reboot_reason` 记 `abnormal_reboot`、dmesg 有 `Volume was not properly unmounted`；软重启一次后恢复正常。最初怀疑 `-f` 跳过 umount，遂在 `shutdown_execute_poweroff()` 增加「`killall` 日志持有进程 → `sync()` → `umount("/mnt/udisk")` / `umount2(MNT_DETACH)` → `sync()` → `/sbin/poweroff -f`」（`e640df6`，CI 52473623789 绿、热更 `2.3.54-dev.849+e640df6` PID 203 连续）。复验发现 dmesg 仍有 `FAT-fs (nand0p6): Volume was not properly unmounted`（launcher 常驻字库 mmap 导致普通 umount EBUSY，退化为 lazy detach），且**真正根因是 bootloader 以 `androidboot.mode=charger` 启动**（见下条），并非单纯 VFAT 脏位；设备 `/etc/inittab` 的 shutdown hook 亦已注释且 `/etc/safe_shutdown.sh` 不存在，单纯去掉 `-f` 不会改善。
  4. 设备侧 busybox `wget` 不支持 POST 传 JSON，取消定时关机须用 `nc` 并精确计算 `Content-Length`。
- **验收**：CI 52468426967 / 52469510092 / 52471261328 / 52473623789 绿、静态 23 PASS / 0 FAIL；热更 `2.3.54-dev.845+b7b8ab0` → `2.3.54-dev.849+e640df6`；真机 `T5.60-power-lowbat-guard.png`（低电保护 ON/OFF 切换与 `/api/services`、`xwebd_persist.conf` 一致）、`T5.61-power-timed-shutdown.png`（15 分钟档 14:48 倒计时）、`T5.61-dash-countdown.png`（到期前 30s「即将关机 00:18」提示条）；档位循环 15→30→45→60→0 全通过，到点确已断电并重新上电；三路日志仍 ERROR、0 行。
- **P2 定时开机验证（2026-12-29 裸机 2 分钟档，结论：暂不开放 UI）**：
  - 开机态预检：`/sys/class/rtc/rtc0/wakealarm` 设 `now+10s` + `wken_alarm=1`，10s 后 `/proc/interrupts` 的 `193: atc2603c RTC alarm` 由 0 增至 1、到期自动清零 → 开机态 RTC alarm 中断可用。
  - 断电实测：定时关机 deadline = now+120s，RTC `wakealarm = now+140s`、`wken_alarm=1`；断电后约 20s 设备**确实自动上电**，`wakealarm` 到期清零、`wken_alarm` 归 0 → **断电后 RTC alarm 唤醒上电可用**。
  - **阻塞点**：该次上电 `/proc/cmdline` 含 `androidboot.mode=charger`（dmesg `owl bootmode: charger`），`/mnt/udisk` 未挂载、`/tmp/launcher_status.json` 不存在、launcher/sair 未自启，仅 `manager` + `xwebd` 存活；`adb shell reboot` 软重启后 `/proc/cmdline` 无 charger 参数、`/mnt/udisk` 正常挂载、launcher/sair 恢复。这也解释了此前 P1 到点后「首次重启 udisk 缺失」的同类现象。
  - 结论：要交付定时开机，还需 charger 模式引导（挂载 udisk + 拉起 launcher/sair，并区分 RTC 唤醒与插充电器开机），改动面与风险超出当前范围，按「验证驱动」原则暂不开放定时开机 UI；详见 `docs/RESEARCH-开关机链与开源参考项目逆向.md` §9.5。

### 4.46 RTC alarm 断电唤醒进入 charger 模式（定时开机阻塞点，2026-12-29）

- **一句话**：RTC alarm 断电唤醒上电可用，但 bootloader 以 `androidboot.mode=charger` 启动，原厂 `manager` 只挂 `/var/upgrade`、不挂 `/mnt/udisk` 且不拉起 launcher/sair，因此定时开机无法进入桌面；这也是 P1 到点后「首次重启 udisk 缺失」的真正根因，不是 VFAT 脏位或 `-f` 单独导致。
- **证据链、对照实验、后续 charger 引导方案**：见独立复盘 `docs/BUGFIX-charger模式启动阻塞定时开机-20261229.md`。
- **教训**：判断「重启后服务缺失」必须先读 `/proc/cmdline` 的 `androidboot.mode` 与 `dmesg` 的 bootmode，再谈文件系统脏位；`poweroff -f` 后的上电路径与普通开机不是同一条链。

### 4.47 T5.62 设置页「电源」与「返回」层级混淆（2026-12-29，2.3.54-dev.854+ac8d291）

- **问题**：主设置页顶栏「电源」按钮（`settings_step_button(536,12,112,48)`）与「返回」按钮（`overlay_back_btn(660,12,116,48)`）同尺寸、同描边、同字号并排，视觉上同级，容易把内容入口误读为导航动作。
- **修复**：`overlay_back_btn()` 统一改为次级导航样式（`g_pal.muted` 弱化的 ‹ 与文字、顶栏底 + 细描边）；新增 `settings_power_entry_btn()` 作为内容入口（强调色淡底 + 电池图标 + `>` 箭头，文字 `电源与定时`，热区 `452..648, 12..60` 外扩 4/6px）。
- **验收**：CI 52475998446 绿，热更 `2.3.54-dev.854+ac8d291` PID 207 连续；真机抓帧 `T5.62-settings-power-hierarchy.png`（主设置页层级清晰）与 `T5.62-power-subpage-hierarchy.png`（点新入口正常进入电源子页，返回按钮为弱化导航样式）。

### 4.48 T5.63 设置中心层级重构：一级分类 + 二级模态弹窗（2026-12-29，2.3.54-dev.862+2cda916）

- **根因**：800×480 逻辑画布原本塞 5 分区 9 控件，末行 `418+54=472` 距底仅 8px，扁平页无余量；T5.62 顶栏电源入口只是补丁，「电源」仍与「网络/灯光」不在同一信息层级。
- **重构**：删除顶栏电源入口与 `g_settings_page`，改单一 `g_settings_cat` 枚举（`NONE/HOME/NETWORK/DISPLAY/LIGHT_VOICE/POWER/TIME/ABOUT`）+ `settings_cat_open()` / `settings_back_to_home()`。一级目录 6 分类 2×3 同权重网格（364×96，x=24/412，y=100/216/332，热区外扩 6px）；二级「声音与显示 / 灯光与语音 / 电源与定时」走统一居中模态弹窗（x=40,y=52,720×404，暗化一级目录作底），「网络 / 日期与时间 / 关于本机」复用原绘制函数但统一由同一状态机调度返回。
- **踩坑**：
  1. 首次抓帧抓到双缓冲 pan 进行中的半暗化中间帧，或设备 busybox `sleep` 不支持小数导致注入后抓帧过早；改为 `sleep 1` 后再抓帧，避免误判 UI 故障。
  2. modal 底图复用 `settings_home_draw()` 时，一级目录右上返回按钮会与弹窗返回按钮在右上角上下紧贴；给 `settings_home_draw(int with_back)` 加参数，弹窗底图传 0 隐藏背景返回。
  3. `wifi_page_tap()` 复用 `g_set_wifi_x0..` 热区，一级目录不要直接覆写该变量，单独使用 `g_shome_*` 数组以免串扰。
- **验收**：CI `52478447692` 全绿，热更 `2.3.54-dev.862+2cda916` PID 207 连续；真机抓帧 `T5.63-settings-home.png`、六个分类弹窗 `T5.63-{power,display,lightvoice,network,time,about}.png`、`T5.63-back-by-mask.png` 全通过；电源弹窗定时关机 15→30 分钟循环与 `/api/services` 同步、遮罩返回一级目录、目录摘要同步刷新，验收后已恢复 `timed_shutdown=0`。设计详见 `docs/DESIGN-设置中心层级重构.md`。

### 4.49 T5.64 方案 A：指定时间点定时关机（22:15、一次性/每日重复）✅（2026-12-29，launcher 2.3.54-dev.878+bd536f8 / xwebd 1.6.0-dev.869+c48e0ac）

- **需求**：「定时开关机功能应该要支持某个时间点，比如22:15开机或者关机」，经 `docs/DESIGN-定时开关机指定时间点评估.md` 拆分后先落地低风险的方案 A（指定时间点关机）；方案 B（开机）受 charger 模式阻塞暂不开放。
- **落地**：
  1. xwebd `xwebd_persist.conf` 新增 `timed_shutdown_mode`（0 关闭 / 1 相对时长 / 2 指定时间点）、`timed_shutdown_at=HHMM`、`timed_shutdown_repeat`；`/api/services` 返回 `mode/minutes/at/repeat/deadline`，`/api/services/toggle` 统一计算并持久化 `deadline`（`timed_shutdown_compute_at()` 跨日取今天或明天、`TSD_TIME_TRUST_EPOCH 1577836800L` 拒绝未对时 RTC、过期每日重复自动重算次日、缺 `mode` 且 `min>0` 兼容旧配置为 `mode=1`）。
  2. launcher 新增第三层 `SET_CAT_TSD` 弹窗：关闭/相对时长/指定时间点三选一、15/30/45/60 四档、时/分步进器、一次性/每日重复、预览与保存；`settings_back_one_level()` 实现三级→二级→一级逐层返回；`settings_led_poll()` 每 5s 同步权威态，并在系统时间跳变 >120s 时请求 xwebd 重算 deadline。
  3. 面板 `panel/static/app.js` 定时关机控件升级为模式 + 分钟下拉 + `<input type="time">` + 一次性/每日重复，共用 `/api/services/toggle`。
- **踩坑（真机抓帧发现 4 处）**：
  1. **`settings_back_one_level()` 前向声明缺失**：CI `52481745737` failed（`implicit declaration` + `static declaration follows non-static declaration`）。补齐声明后 `52481907656` 绿。
  2. **权威态 `mode` 解析偏移阈值过小**：launcher 用 `md - ts <= 16` 判断 `"mode":` 是否在 `"timed_shutdown":` 之后，但后者本身 17 字节，导致 `mode` 永远解析不到、UI 显示 OFF 而 `/api/services` 已是 `mode=2`。改为 `<= 24` 后 `52482379920` 绿，UI 正常同步。
  3. **预览与倒计时把「分钟」当「秒」换算**：`left` 单位为分钟却按 `left/3600, (left%3600)/60` 输出，22:15 显示「约 0 小时 05 分后」。改用 `left/60, left%60` 并把电源弹窗统一为 `HH:MM:SS`。清理旧热区时 Python 按行删除误删 `static void stub_log_level_reload(void)` 函数头导致 CI `52482849330` failed；从父提交 `ee1582b` 恢复 `launcher_stub.c` 再用精确 `Edit` 重放修复，提交 `d2429da`（CI `52483164066` 绿）。
  4. **预览分钟内剧烈跳变 + 一级目录摘要误显示「定时OFF」**：真机连续抓帧发现预览在 1 分钟内由「约 4 小时 41 分后」跳到「约 4 小时 50 分后」，根因是 `left` 以分钟为单位却减去 `tm.tm_sec`（0..59 秒被当作 0..59 分钟扣减）；改为统一按秒计算再除 3600/60。同时一级目录摘要仍用 `g_timed_min > 0` 判断定时开关，导致 `mode=2` 下显示「定时OFF」，改为 `g_tsd_mode != 0`，并在到期执行时清本地 `g_tsd_mode`。
- **验收**：xwebd API 边界（`mode=2,at="22:15"` → `deadline=1798582500`；`25:00` → `400 Invalid at`；相对时长互斥；旧 `minutes=15` → `mode=1`）全通过；CI `52481907656` / `52482379920` / `52483164066` / `52483933546` / `52484393337` 全绿；热更 PID 207 连续，`/api/launcher/status` 与源码 SHA 一致；真机抓帧 `T5.64-home.png`（一级目录「定时ON」）、`T5.64-power-daily.png`（`ON 每天 22:15 关机 · 剩余 05:31:26 点按`）、`T5.64-tsd-at.png`（第三层每日 22:15 + 预览与权威 deadline 一致）。
- **教训**：① 权威态 JSON 新增字段时，字符串偏移阈值要按「键名实际长度」留余量，不能沿用旧长度；② 分钟/秒/小时混算必须统一到同一量纲再格式化，且真机连续抓帧比单次截图更能发现时间跳变；③ 批量按行删除代码后用 `git diff` 校验函数头完整性，避免误删签名。

### 4.50 T5.65 方案 B：指定时间点定时开机、原厂 `poweron` 认知修正与呼吸灯开机瞬闪 ✅（2026-12-29，launcher 2.3.54-dev.895+c41a80f / xwebd 1.6.0-dev.886+efb0a3c）

- **需求与反馈**：用户确认「可以，按方案 B 开始做」；设备离线物理恢复后反馈「已恢复，似乎是死机状态，请一并检查一下。同时还发现，虽然呼吸灯是关闭，但是开机会亮一段时间，请一起修复」。
- **charger 模式认知修正（关键）**：此前 §4.45/§4.46 认为 RTC 断电唤醒进 `androidboot.mode=charger` 后必须自行改写 charger 引导。深挖原厂 `/usr/bin/manager` 发现其在 charger 模式会拉起 `/usr/bin/poweron`，后者通过 `/dev/rtc0` 的 `RTC_ALM_READ` 读取**未来** alarm 并等待到点，随后 `touch /tmp/alarm_pending` 退出，manager 随即挂载 `/mnt/udisk` 并拉起完整服务链与桌面。P2 裸机失败的根因是 alarm 在**真正断电期间**已到期清零，boot 后 `poweron` 读不到未来闹钟才停在充电动画；**常规 USB/AC 常连路径完全可复用原厂链路**。故 B0 收敛为 `device/xwebd/scripts/rtc_poweron_boot.sh`（`boot_watchdog.sh` 延迟 6s 调用），仅在「charger 模式 + pending 标记已到期 + launcher 未运行」时补挂 `/dev/nand0p6` 到 `/mnt/udisk` 并拉起 launcher/sair；alarm 仍在未来或桌面已启动时直接退出，不干预原厂 `poweron` 与正常插充。
- **B1 落地**：xwebd 权威态新增 `timed_poweron_enabled/at/repeat/deadline`，`timed_poweron_arm()` 统一武装 `/sys/class/rtc/rtc0/wakealarm` + `/sys/power/wakeups/wken_alarm=1` + `/var/upgrade/.rtc_poweron_pending`，`timed_poweron_resync()` 在开机与每 30s 自愈（过期每日重复重算次日、一次性触发后清零、alarm 被外部覆盖重武装），charger 且桌面未起时跳过以免破坏 `poweron` 等待；launcher 电源弹窗「定时开机」卡 + 第三层 `SET_CAT_TSP`；面板 `panel/static/app.js` 定时开机控件；`panel/adb_manager.py` 的 `init_device()` 每次同步最新版 `boot_watchdog.sh` 与 `rtc_poweron_boot.sh`。
- **踩坑**：
  1. **CI 隐式声明与 static 冲突**：`52495911181` failed（`implicit declaration of 'XLOG_W'/'XLOG_I'/'read_file_string'/'find_pid_by_name'`、`static declaration of 'save_persist_conf' follows non-static declaration`）——新增定时开机辅助函数插在日志宏与前向声明之前。将辅助函数整体移到 `read_file_string()` 定义之后，`dc653b1` / `52496105401` 绿。
  2. **呼吸灯 `led=0` 开机仍亮约 10s**：原厂 `mqtt_custom_server` 约开机 10s 才创建 `/tmp/service/mqtt_custom_server` 并默认点亮 `/sys/class/leds/led-power/brightness`，xwebd 只能等 socket 就绪后发 `0x2cec enable=0`。前两轮 `boot_watchdog.sh` 用 `sleep 1` 或 socket 存在判断退出，均留出呼吸线程写回窗口；改用 shell 循环调外部 `cut` 又因频繁 fork 过慢而压不住。最终改为 `800000` 次**纯 shell 忙写** `echo 0 > "$LED_BRIGHT"`（无外部命令 fork，覆盖到 uptime ≈24s），并把 xwebd 重试由 5s/10s 缩至 1s/2s/3s；重启后每 0.3s 采样 67 次（uptime 0–31s），`max=0`、0 次非零闪亮。
  3. **charger 模式人工补拉 base 服务导致设备离线**：为排查曾手动挂载 udisk 并补拉 `msg_server`/`audio_service`/`wifiNetd`，设备随后断电离线、USB 枚举消失。用户物理恢复后 `/api/ping` 与全部核心服务均正常，`reboot_reason.log` 记 `abnormal_reboot last_uptime=64s short_run`，属人工干预导致的异常而非定时开机代码死机。**决策**：绝不在 charger 模式手动补拉 base 服务；B0 兜底脚本保守只拉 launcher/sair。
  4. **充电/VBUS 唤醒干扰**：`wken_vbus=1`/`wken_wall=1` 时 `poweroff -f` 会迅速因 USB/AC 唤醒进 charger；常规场景无需关闭这两项，原厂 `poweron` 会等到未来 alarm 到点。
  5. **禁用态 `at/repeat` 残留**：禁用 `timed_poweron` 后 `/api/services` 仍显示 `at:"00:01", repeat:1, deadline:0`。`efb0a3c` 在禁用与一次性到期分支均清零 `g_persist_tpo_at`、`g_persist_tpo_repeat`。
  6. **RTC alarm 互斥**：定时开机与原厂 `libsystime.so` 语音闹钟共用同一路 `/dev/rtc0` alarm，UI/面板以定时开机设置为准；完全掉电且电池耗尽时 RTC 掉电无法唤醒。
  7. **第三层定时开机按钮全部不可点（用户实机反馈「定时开机的设置根本无法使用」）**：`tsd_btn()` 把按钮热区写死到 `g_tsd_rx`（定时关机数组），而 `settings_tsp_tap()` 读取的是 `g_tsp_rx`（全 0），导致「关闭 / 指定时间点 / 一次性 / 每日重复 / 保存定时开机」全部没有热区；只有时/分步进按钮因直接传 `&g_tsp_rx[...]` 指针才生效。修复：拆出 `tsd_btn_rx(int *rx, ...)`，TSD 传 `g_tsd_rx[idx]`、TSP 传 `g_tsp_rx[TSP_R_*]`（`b6352c8`，CI `52509062459` 绿）。**为什么此前误判通过**：之前只用 API 武装后直接打开第三层截图（编辑态由权威态驱动显示），从未逐层点击「指定时间点」「保存定时开机」，只验了 API 与自动开机链路。**教训**：新增可点击 UI 必须走「入口 → 模式选择 → 参数调整 → 保存 → 权威态/持久化回读」全链路真实触摸点击验收，编译通过与静态截图不能替代点击验证；两套相似弹窗共用绘制 helper 时，热区数组必须作为参数传入，不能硬编码全局数组。
- **验收**：API 边界（`at="18:03",repeat=0` → `deadline=1798567380`、`wakealarm` 同步、`wken_alarm=1`、pending 落盘；`25:00` → 400；`00:01` 跨日取明天；禁用后 alarm/pending/config 全清）全通过；定时开机全链路 18:00:30 设 `18:03` 一次性后 `poweroff -f` → charger 模式 dmesg `[U] Alarm time: 2026-12-29 18:03:00` → 18:03:00 `[U] [manager]app <poweron> exit` → manager 拉起 `launcher(898)+msg_server(900)+sair(974)` 与桌面；CI `52496105401` / `52497954411` 绿；截图 `T5.65-power-tpo.png`、`T5.65-tsp-at.png`、`T5.65-tpo-desktop.png`。
- **真断电 B0 兜底专项（18:38–18:48）**：设 `18:43` 一次性开机后 `poweroff -f` 并物理拔除 USB/AC，`reboot_reason.log` 记 `gap=510s last_uptime=4s last_launcher_pid=0`，断电期间 alarm 到期清零；18:47 插回 USB 后 `androidboot.mode=charger`、dmesg `Alarm time: 2038-1-1 00:00:00.`、`/tmp/alarm_pending` 不存在（原厂 `poweron` 未触发），`rtc_poweron_boot.sh` 在开机 ~10s 补拉 launcher(274)/sair(278)、清 pending，桌面正常（`T5.65-b0-charger-desktop.png`）。**关键实测**：USB/AC 全拔时硬件 RTC 不会独立上电，插回电后靠 pending 到期判断进入桌面；兜底态 base 服务与 loopback（`lo` 无地址）未初始化，`/api/services` 本地回环不可达，须软重启恢复完整服务链。故兜底脚本补 `.rtc_poweron_boot.log` 落盘日志（`1fccba7`）便于现场追溯，且明确不作为「完整语音/联网可用」交付路径。
- **设备端 UI 逐层点击复验（19:15–19:25，2.3.54-dev.895+c41a80f）**：从设置中心一级目录点「电源与定时」→ 点「定时开机」卡 → 点「指定时间点」→ 时/分步进调到 `22:15`、点「每日重复」→ 点「保存定时开机」，返回二级弹窗显示 `ON 每天 22:15 开机 · 点按修改`，`/api/services` 返回 `enabled=true, at="22:15", repeat=1, deadline=1798582500`，`wakealarm=1798582500`、`wken_alarm=1`、`pending` 一致；再次进入第三层点「关闭」后 `enabled=false, at="--:--", repeat=0, deadline=0` 且 alarm/pending 清除。截图 `T5.65-tsp-fixed-at.png`、`T5.65-tsp-2215-daily.png`、`T5.65-power-tpo-on.png`。
- **教训**：① 先读完原厂启动链再决定要不要自己改引导，原厂 `poweron` 已覆盖「未来 alarm 等待」；② 按「真正断电期间 alarm 是否到期」区分两类失败，别把时序问题误判为引导缺失；③ 开机抑制高频写回的 sysfs 必须用无 fork 的纯 shell 忙写覆盖到上游进程就绪，任何 `sleep` 窗口都会被呼吸线程抢占；④ 不在 charger 模式补拉 base 服务，避免破坏原厂 manager 的服务链与电源状态。

### 4.51 T5.66 定时设置时/分步进数字变化延时（647–775ms → 45–74ms）✅（2026-12-29，launcher 2.3.54-dev.901+8ea9054）

- **用户反馈**：「为何调整时间，数字变化感觉有延时，定时关机设置也有同样的现象」。
- **定量定位**：临时把 `/var/upgrade/.launcher_log_level` 设为 `log_level=INFO`，利用 `ui_thread` 的 `LOG_I("tap redraw ms=%u")` 实测：点一次时/分 `+` 后 `tap redraw ms=647 / 775 / 753 / 704`（稳定 0.65–0.78s），同步确认 `g_tap_dirty` 在同一轮 30ms 轮询内已触发重绘，**不是触摸上报延迟，而是 `draw_ui()` 单帧绘制太慢**。
- **根因**：第三层 `settings_tsd_draw()` / `settings_tsp_draw()` 每帧都先 `settings_modal_draw(SET_CAT_POWER)`（内部含 `settings_home_draw(0)` 画一级目录 6 卡 + 6 个 RGBA 图标 + 全部文字），再连续做**两次全屏 800×480 逐像素暗化** `settings_dim_region()`，每像素 3 次整数除法（384k×2×3 ≈ 230 万次除法），叠加整帧点阵渲染，在 ARM9 上耗时 ~700ms；定时关机与定时开机共用同一绘制模式，故两者症状相同。
- **修复（`device/launcher-stub/launcher_stub.c`）**：
  1. `settings_dim_region()` 按 alpha 预计算 RGB565 三通道查表 `s_dim_r[32]/s_dim_g[64]/s_dim_b[32]`，每像素由 3 次整数除法降为 3 次查表，数值结果与原公式完全一致；
  2. 新增 `g_tier3_bg` 整帧缓存（768KB）与 `settings_tier3_bg_prepare()`：从电源弹窗切入第三层时直接复用当前可见页（`FB_GET_VSCREENINFO_IOCTL` 读 `vi[5]` 判页 + `mmap` 拷贝），再叠一次暗化后缓存；编辑数字时命中缓存仅一次 `memcpy` + 画第三层卡片；
  3. 失效时机：`settings_cat_open()` 进入第三层、`settings_close()`、主题/自动时段切换 `theme_reload_if_changed()` / `theme_apply_effective()`、xwebd 权威态变化；主题或权威态变化时兜底走完整 `settings_modal_draw()` 重建，保证一致性。
- **实测**：CI `52510681891` / `52510998982` 全绿，热更 `2.3.54-dev.899+63a1ef3` → `2.3.54-dev.901+8ea9054`（PID 205 连续）。定时开机进入第三层 `581ms → 126ms`、时/分步进 `647–775ms → 45–67ms`；定时关机进入第三层 `136ms`、步进 `54–74ms`。设备恢复 `timed_shutdown.mode=0`、`timed_poweron.enabled=false`、`wakealarm=0`、`log_level=ERROR`。
- **教训**：双缓冲整帧重绘的 UI 里，「点击后数字慢半拍」应先查 `tap redraw ms` 区分输入链路与绘制耗时；静态底图（弹窗背景/图标/文字）必须缓存复用，且全屏 alpha 混合绝不能在每像素做整数除法。

---

## 附：本次音量键修复的教训一句话版

> **照搬 fork 常量 = 白干一轮。设备原始事件 + 日志才是真相；语音能调按键不能调，问题必在输入链路；改完必须实测确认，不能只看编译通过。**
