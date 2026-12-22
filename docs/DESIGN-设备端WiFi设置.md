# 设备端自包含 WiFi 设置/切换：竞品分析与详细设计

> 日期：2026-12-22　｜　触发：用户要求「在当前设备完成 WiFi 的设置、切换等操作，不用借助面板；完成竞品分析 + 详细设计 + TODO，便于后续落地」
> 状态：**✅ 已实施（1.4.1）**——P1–P6 全部完成并真机验证，见文末 TODO 勾选与 `LAUNCHER_REPLACE_TODO.md` T5.10。实施记录保留供对照。
> 相关：`docs/RESEARCH-WiFi设置与表情交互规划.md`（wpa_cli 命令集调研）、`docs/PITFALLS.md` §4.12（原生 setting.so 不可用）、`docs/LAUNCHER_REPLACE_TODO.md` T5.3

---

## 0. 目标与边界

**目标**：设备脱离电脑/面板，在屏幕上独立完成 WiFi 的**扫描 → 选网 → 输密码 → 连接 → 切换 → 状态查看 → 失败回滚**。

**现状**（2026-12-22，launcher-stub 1.2.13）：

| 已有 | 缺什么 |
|---|---|
| 双击 HOME「O」或面板按钮可打开自绘 WiFi 弹窗（`wifi_dlg_draw()`） | 弹窗**只读**：显示当前 SSID/IP 与最多 4 个 AP，不能点击、不能输入 |
| dashboard 状态行显示真实 SSID（`status_wifi()` + `wpa_cli status`） | 没有列表/键盘/连接状态机 |
| 面板 T5.3 已验证完整 wpa_cli 命令集 + 失败回滚 | 只能经有线 ADB 调用，设备端无法复用 |
| stub 双缓冲 framebuffer（`draw_ui()` → `present`）与 200ms ui_thread | 只读 EV_KEY（顶部 167、HOME 长按），**不读 EV_ABS 触摸坐标** |

**硬约束**：

- stub 是单个 ARM/uClibc soft-float 进程，RSS ≈ 600KB，无 GUI 框架、无 webview、无 Python；
- 不能依赖 `applib_run_module("setting wifi_setup")` —— 实测 `applib_init` errno=17 秒退、`applib_quit` 制造僵尸、还引发过 manager 重启（PITFALLS §4.12）；
- 触摸输入来自 `/dev/input/event2`（goodix-ts），逻辑屏 800×480，fb0 物理 480×800 双缓冲旋转；
- 设备 RTL8189FTV **仅支持 2.4G**，5G AP 必须标注不可选；
- 连接过程不能阻塞 ui_thread（否则界面卡死 20s、看门狗/字幕/唤醒全受影响）。

---

## 1. 竞品分析

### 1.1 总览

| 项目/资产 | 载体 | 扫描 | 密码输入 | 连接/切换 | 回滚 | 可移植性 |
|---|---|---|---|---|---|---|
| **原厂 `setting.so`** | `/usr/lib/setting.so` + `settings.res`（6.3MB） | ✅ `settings_scene_wifi` | ✅ `libcommonui.so` 的 `softkeyboard_*` / `input_dialog_*` | ✅ 原生 `libwifi_client.so` | 原生 | ❌ **不可用**：`applib_init` 依赖已失效的 applib 应用框架（PITFALLS §4.12） |
| **xiaohua-os** | `xiaohua-ui` 静态二进制 `wifi_setup` 模块 | ✅ 完整 `wpa_cli scan/scan_results` | ⚠️ 内嵌 Web 输入（strings 命中 `<input type="password">`），非 framebuffer 键盘 | ✅ 完整 wpa_cli 命令序列 + `udhcpc` | ❌ 无 | 命令集**可直接借鉴**（本项目面板已同源实现并增强） |
| **zhiban-ui** | `zhiban-ui/zhiban-ui/src/app_translate.c` | — | ✅ **纯 framebuffer 软键盘** `g_kb_rows[3]`（qwerty）+ 空格/删除/清空 | — | — | ✅ **键盘与触摸坐标层可直接移植**（几百行 C，无闭源依赖） |
| **zhiban-ui 刷机兜底** | `flash_tool.py` 的 `PREWIFI_SH` | ❌ | 预置 `prewifi.conf`（chmod 600） | ✅ 开机未连网时 `wpa_cli` + `udhcpc` | ❌ | 仅借鉴「仅 2.4G」「等 socket 就绪」「不干扰已连网」 |
| **xiaozhi-zhiban-1x** | `xwebd.c` / `launcher_stub.c` | ❌ | ❌ | ❌ 只读 `wifi_connected`/`wifi_ip` | — | 仅状态查询兜底思路 |
| **本项目面板 T5.3** | `panel/wifi_setup.py` | ✅ | Web 表单 | ✅ 同源命令集 + 已知网络管理 | ✅ 备份 `/tmp/wpa.cfg` + `reconfigure`，兜底 `select_network <old_id>` | 命令序列与回滚逻辑**直接搬进设备端** |

### 1.2 关键结论

**没有任何一个项目能整体照搬**，但三块可组合资产已经齐全：

1. **连接与回滚逻辑** ← xiaohua-ui + 本项目面板（真机三次验收通过，含错误密码回滚、5 分钟不被 `wifiNetd` 覆盖）；
2. **软键盘与触摸坐标** ← zhiban-ui 的 `app_translate.c` + `touch_input.c`（真机用于翻译查词，纯 C、无闭源库）；
3. **UI 骨架** ← 本项目 stub 现有 `wifi_dlg_*` + `draw_ui()` 双缓冲（已验收弹窗可见、自动关闭、双击入口）。

原厂 `libcommonui.so` 虽有现成 `softkeyboard_create` / `input_dialog_create`，但它依赖 `libgui.so` widget 树、消息循环与资源组，引入等于重建整套 GUI 框架——与放弃 `setting.so` 的理由相同，**不采用**。

### 1.3 软键盘可移植性细读（zhiban-ui）

`app_translate.c` 的相关实现：

```c
static const char *g_kb_rows[3] = {
    "QWERTYUIOP",
    "ASDFGHJKL",
    "ZXCVBNM"
};
static char g_input[48];
```

- 三行按键，每键 `68×48`、间距 6，第三行右侧接「空格 / 删除 / 清空」；
- 点击判定 `rect_contains()`，字母统一转小写，删除截末尾、清空置 `'\0'`；
- 触摸坐标由 `touch_input.c` 从 `EV_ABS` 读取：`goodix-ts` 原生上报 800×480（横屏），经 `map_raw_to_logical()` 映射到 fb0 物理 480×800 再按旋转还原到逻辑 800×480。

**要补的缺口**：WiFi 密码常含数字与符号，而 zhiban-ui 键盘只有小写字母；需增加「数字/符号」切换页、大小写切换、密码掩码显示/隐藏，输入缓冲从 48 扩到 64（WPA2 PSK 上限 63 字符）。

---

## 2. 总体架构

```
┌──────────────────────────────────────────────────────────┐
│ ui_thread（200ms）                                       │
│  ├─ touch_pos_poll()    EV_ABS → 逻辑 (x,y) → TAP 事件    │  ← 移植 zhiban-ui
│  ├─ wifi_ui_dispatch()  按当前页面分发点击                │
│  ├─ wifi_ui_draw()      在 draw_ui() 双缓冲链上叠页面    │  ← 复用 wifi_dlg_draw
│  └─ wifi_ctl_tick()     读连接工作线程写回的状态文件     │
├──────────────────────────────────────────────────────────┤
│ wifi_ctl 工作线程（按需 fork/pthread）                   │
│  └─ wpa_cli 命令序列 / udhcpc / 备份回滚 → 状态文件      │  ← 搬 panel/wifi_setup.py
└──────────────────────────────────────────────────────────┘
        │
        ▼
wpa_supplicant(/var/run/wpa_supplicant/wlan0) + /tmp/wpa.cfg + wifiNetd
```

**模块划分**（建议新增 3 个文件，`launcher_stub.c` 只留触发与绘制入口）：

| 文件 | 职责 | 来源 |
|---|---|---|
| `device/launcher-stub/wifi_touch.c/.h` | EV_ABS 坐标解析、点击/滑动判定、旋转映射 | 移植 `zhiban-ui/src/touch_input.c` |
| `device/launcher-stub/wifi_kb.c/.h` | 软键盘布局、绘制、字符输入、掩码 | 参考 `zhiban-ui/src/app_translate.c`，扩数字/符号 |
| `device/launcher-stub/wifi_ctl.c/.h` | wpa_cli 封装、扫描解析、连接/切换/回滚、后台线程 | 搬 `panel/wifi_setup.py` 的命令序列 |
| `launcher_stub.c` | 页面状态机 + 在 `draw_ui()` 里叠加页面 | 复用现有 `wifi_dlg_*` 通道 |

**线程模型**：连接/切换最长 20s，必须异步。工作线程把进度与结果写到 `/var/upgrade/.wifi_ctl_state`（格式 `STATE <phase> <detail>`，每行全量重写 + O_TRUNC，沿用 `/tmp/fx_event` 的成熟模式），ui_thread 每 200ms 读一次并刷新「连接中」页面；线程结束后自行退出，不驻留。

---

## 3. 交互设计

### 3.1 入口与返回

- **进入**：dashboard 双击 HOME「O」（已实现）；保留面板按钮与 `/tmp/fx_event "wifi_setup <ts>"` 通道便于自动化。
- **返回**：页面内「返回」按钮 / 单击 HOME；30s 无操作自动退回 dashboard（现有 `wifi_dlg_close("timeout")` 逻辑扩展）。

### 3.2 页面状态机

```
       双击 HOME
          │
          ▼
     ┌─────────┐   [扫描]   ┌──────────┐  选 AP   ┌──────────┐
     │ 状态页  │──────────▶│ 扫描结果 │─────────▶│ 密码输入 │
     └────┬────┘            └────┬─────┘          └────┬─────┘
          │ [已保存网络]          │ [手动输入SSID]       │ [连接]
          ▼                       ▼                      ▼
   ┌────────────┐          ┌──────────┐          ┌──────────┐
   │ 已保存网络 │          │ SSID输入 │          │ 连接中   │
   │ 切换/删除  │          │ (同键盘) │          └────┬─────┘
   └────────────┘          └──────────┘               ▼
                                              ┌──────────────┐
                                              │ 成功/失败页  │
                                              │ (失败含回滚) │
                                              └──────────────┘
```

| 页面 | 内容 | 关键交互 |
|---|---|---|
| 状态页 | 当前 SSID、IP、RSSI%、加密方式、信号条；按钮「扫描」「已保存网络」「返回」 | 触摸按钮 |
| 扫描结果 | 最多 6 个 AP，按 RSSI 降序；每行 SSID / 信号格 / 锁图标 / 频段；5G 行灰显并标「仅支持 2.4G」 | 点击可选；下拉/翻页按钮 |
| 密码输入 | 输入框（`*` 掩码，可切明文）、软键盘、「连接」「返回」；开放网络自动跳过 | 键盘点击；确认 |
| 手动 SSID | 隐藏网络用：SSID 输入 + 密码输入（同一键盘） | 键盘点击 |
| 已保存网络 | `list_networks` 列表；每行「切换」「删除」 | 触摸；删除需二次确认 |
| 连接中 | 进度文字 + 动画（复用 `hud_draw_wave()` 相位或简单滚动条）、阶段提示 | 不可中断；超时自动进结果页 |
| 结果 | 成功：新 SSID/IP；失败：原因 + 「已回滚到原网络」提示；按钮「返回」 | 触摸返回 |

### 3.3 软键盘布局（800×480 逻辑坐标）

```
┌──────────────────────────────────────────────────────────┐
│ 密码: **********                          [显示] [返回]  │  y=96..150
├──────────────────────────────────────────────────────────┤
│ Q  W  E  R  T  Y  U  I  O  P                              │  y=180
│  A  S  D  F  G  H  J  K  L                                │  y=236
│   Z  X  C  V  B  N  M   [⌫]                               │  y=292
│ [123] [符号] [空格] [大小写] [连接]                       │  y=348
└──────────────────────────────────────────────────────────┘
```

- 字母页 / 数字页 / 符号页三套 `kb_rows`，底部功能键共用；
- 每键 `68×48`（与 zhiban-ui 一致），行距 56；点击命中用矩形判定；
- 输入缓冲 `char kb_buf[64]`，密码掩码显示 `strlen(buf)` 个 `*`；
- 「大小写」「123」「符号」切换当前键盘页，不改已输入内容；
- 中文 SSID 不提供拼音输入：列表里按现有 `wifi_dlg_ascii()` 以 `?` 代替非 ASCII，避免引入拼音/中文输入这一独立大工程（P3 可后续做）。

### 3.4 触摸坐标映射要点

- 从 `touch_input.c` 移植 `map_raw_to_logical()`：goodix-ts 原生 X=[0..800]、Y=[0..480]；先映射到 fb0 物理 480×800，再按 `rot=1` 还原到逻辑 800×480；
- stub 的 `fb_px()` 是 `px = 479 - y; py = x`（逻辑 → 物理），与 zhiban-ui 的 rot=1 定义一致，**可直接复用其映射**；
- 只取 `BTN_TOUCH` 的 down/up 与 `ABS_X/ABS_Y` 最终值，过滤 move 抖动（阈值 8px）；触摸页有效时禁止该次触摸被 `key_activity_poll()` 当成普通活动去关弹窗（复用 1.2.11 的「本次输入已消费」思路）。

---

## 4. 设备端控制层设计

### 4.1 wpa_cli 命令序列（搬自 panel，已真机验证）

统一前缀：`wpa_cli -i wlan0 -p /var/run/wpa_supplicant`

| 操作 | 命令 |
|---|---|
| 扫描 | `scan` → 等 1s → `scan_results`（最多轮询 8s） |
| 状态 | `status`（解析 `ssid=` `wpa_state=` `ip_address=` `id=`） |
| 已保存网络 | `list_networks` |
| 连接新网 | `add_network` → `set_network <id> ssid "<ssid>"` → `set_network <id> psk "<pwd>"` → `key_mgmt WPA-PSK` →（隐藏网 `scan_ssid 1`）→ `select_network <id>` → `enable_network <id>` → `save_config` |
| 连接开放网 | 同上但 `key_mgmt NONE` + `set_network <id> psk '""'` |
| 切换已保存网 | `select_network <id>` → `enable_network <id>` → `save_config` |
| 删除网络 | `remove_network <id>` → `save_config`（二次确认后） |
| 取 IP | 轮询到 `COMPLETED` 但无 IP 时 `udhcpc -s /etc/udhcpc.script -i wlan0 -n -q -t 4` |

**转义**：沿用 `panel/wifi_setup.py` 的双层转义——wpa_cli 层双引号包裹并转义 `\` 与 `"`，shell 层单引号包裹并用 `'\''` 转义内部单引号。C 侧在 `wifi_ctl.c` 内实现同等等价函数（不使用 `system()` 拼接裸字符串）。

### 4.2 失败回滚（必须）

1. 连接前记录 `status` 的 `id`（原网络）并 `cp /tmp/wpa.cfg /var/upgrade/.wifi_cfg_bak`；
2. 连接超时（20s）/ 密码错误 / `FAIL` 响应 → `cp` 恢复备份 + `wpa_cli reconfigure`；
3. 若备份恢复失败 → 兜底 `select_network <old_id>` + `enable_network <old_id>` + `save_config`；
4. 结果页明确显示「连接失败，已回滚到 <原 SSID>」，不留用户裸断网。

### 4.3 状态文件协议

`/var/upgrade/.wifi_ctl_state`，单行全量重写（O_TRUNC），ui_thread 轮询：

```
CONNECT <step 1/5> <中文阶段提示>      # 扫描/配置/选网/DHCP/完成
OK <ssid> <ip>
FAIL <原因码> <原ssid>
SCAN_DONE <n>                          # 扫描结果另写 /var/upgrade/.wifi_scan.json（简单文本行）
```

扫描结果文件格式（每行一条，纯 ASCII，避免 JSON 解析依赖）：`<netid>|<ssid>|<rssi>|<flags>|<band>`；SSID 非 ASCII 用 `?` 替换。

### 4.4 与 wifiNetd 协同

- `/tmp/wpa.cfg` 有 `update_config=1`，`save_config` 会写回，`wifiNetd` 与 wpa 共享该文件；
- 面板侧已实测「切网后 5 分钟仍保持新连接」，`wifiNetd` 未反向覆盖；
- **设备端 1.4.1 已实测（2026-12-22）**：经「已保存网络→切换」（`select_network`+`save_config`）后连续 5 分钟采样，SSID/IP/wpa.cfg md5 全程不变，wifiNetd 未覆盖 → 与面板侧结论一致；
- 设备端沿用同一命令序列，**不新增** `libwifi_client.so` / `send_service_cmd` 依赖；
- 若后续（如长时间待机/重启后）实测出现覆盖，再按既有备选方案切到 `libwifi_client.so`（P2 风险项）。

---

## 5. 安全与资源约束

| 项 | 要求 |
|---|---|
| 密码 | 不写任何日志（`logmsg()` 只记 SSID 与结果）；输入缓冲页面退出时 `memset(...,0,...)`；不落盘明文（wpa 配置中的 psk 由 wpa_supplicant 自行管理） |
| 转义 | 所有 SSID/密码双层转义，禁止裸 `system()` 拼接 |
| 5G | `scan_results` 里 `freq >= 5000` 标记不可选，灰显并提示「仅支持 2.4G」 |
| 隐藏网络 | 提供「手动输入 SSID」入口，`scan_ssid 1` |
| 断网保护 | 连接期间保留原网络配置备份；失败必回滚 |
| 内存 | 新增代码目标让 stub RSS 仍 < 1MB（当前 ≈600KB）；扫描结果上限 6 条、字符串定长 |
| 超时 | 扫描 8s、连接 20s、无操作 30s；任何等待都不得阻塞 ui_thread |
| 并发 | 连接工作线程与 ui_thread 只通过状态文件通信；同一时刻只允许一个连接线程（标志位保护） |

---

## 6. 验证标准（设备端独立完成）

1. 双击 HOME 打开弹窗 → 点「扫描」→ 列出周边 AP（含当前 `6-801`），5G AP 灰显；
2. 选一个 2.4G AP → 软键盘输入正确密码 → 「连接」→ 状态页显示新 SSID 与新 IP；
3. 5 分钟后仍保持新连接（`wifiNetd` 未覆盖）；
4. 输入错误密码 → 20s 内提示失败并自动回滚到原 SSID，设备不失联；
5. 「已保存网络」里切换回旧网络成功；删除网络后 `save_config` 生效，重启后不残留（切换类重启保留、删除类重启不残留均已实测通过）；
6. 整个过程字幕/语音唤醒/待机不发生冲突（弹窗期间继续视为活动、不熄屏）；
7. 拔掉 USB 后重复 1–5，确认完全不依赖面板。

---

## 7. 落地 TODO（分阶段，可逐阶段验收）

> 每项对应一次 CI 编译（GitHub Actions `build-and-sync`，macOS 本地无工具链）+ 真机部署验证（PITFALLS §4.3/§4.5 原地覆盖 + reboot）+ 抓帧/日志证据。

### P1 — 触摸坐标层（基础，必须先做）✅ 已提前落地（1.2.14）

- [x] `top_touch_poll()` 同 fd 上扩展读取 EV_ABS / BTN_TOUCH / ABS_MT_TRACKING_ID（不开第二个 fd 抢事件），`ioctl(EVIOCGABS)` 取范围（实测 `x=[0,800] y=[0,480]`），`tp_map_logical()` 映射回逻辑 800×480，位移 ≤24px 视为 TAP
- [x] dashboard 状态行 WIFI 字段画青色可点击框（`g_wifi_hot_*`），点按直接 `wifi_dlg_open()`；双击 HOME / 面板按钮保留作备选入口
- [x] 真机验证：注入 raw (300,135) → 逻辑 (299,134)，日志 `wifi dialog opened by status tap (299,134)`，弹窗抓帧可见
- [ ] 后续 P4 做软键盘时，把 TAP 事件从 `wifi_hot_tap()` 扩展为通用 `wifi_ui_dispatch(x,y)` 分发到各页面按钮
- **验收**：点按状态行 WIFI 框进入设置弹窗、坐标映射正确、不误触发顶部 167 / HOME 逻辑 —— ✅ 已通过（1.2.14）

### P2 — 软键盘 ✅ 已落地（1.4.0，单文件实现）

- [x] 在 `launcher_stub.c` 内实现（不新建 .c/.h，避免改 build.sh）：`kb_rows[3]` 字母页 + 数字页 + 符号页，`g_wifi_kb_buf[64]`，显示/隐藏掩码
- [x] `wifi_page_keyboard()` 绘制（复用 `fb_rect`/`fb_subtitle`/`fb_ascii`/新增 `fb_text_box` 框内居中）、`wifi_page_tap()` 矩形判定分发
- [x] 功能键：Del/Clr/Space/Aa 大小写/123/Sym/连接/返回/显示隐藏；点击命中记入 `g_kb_key_*[]`
- [x] 页面退出清零 `kb_buf`，日志不打印密码（只打印 ssid）
- **验收**：抓帧确认三套键盘布局清晰无重叠（修过功能键行超界、按钮文字全屏居中导致的重叠）；注入点击 Q → 密码框显示掩码 `*` → 点「显示」→ 明文 `Q` ✅

### P3 — WiFi 控制层与后台线程 ✅ 已落地（1.4.0，单文件实现）

- [x] 在 `launcher_stub.c` 内实现 `wpa_quote()`/`sh_quote()` 双层转义、`wpa_cmd()` FAIL 检测、`wpa_status_get()`、`wifi_scan_fill()`、`wifi_connect_thread()`（含备份+reconfigure 回滚、old_id 兜底）
- [x] 连接跑 detached pthread，写 `/var/upgrade/.wifi_ctl_state`（`CONNECT n`/`OK`/`FAIL`）；ui_thread 只读状态文件刷新连接页/结果页
- [x] `g_wifi_ctl_busy` 标志位防并发连接；线程结束自动回收
- [x] 测试入口 `wifi_test <ts> <ssid>|<pwd>` 经 fx_event 触发（验收用，面板/ADB 可复用）
- **验收**：`wifi_test FAKE_NETWORK_XYZ|wrongpass123` → 状态文件 `CONNECT 4 等待连接` → 20s 超时 → `FAIL 2 rollback` → 结果页「连接失败，已回滚」；网络数 4→3（备份恢复），IP 保持，无裸断网，日志无密码 ✅

### P4 — 页面状态机与集成 ◐ 部分落地（1.4.0，5 页已做）

- [x] 在 `launcher_stub.c` 内实现 5 个页面（信息/列表/密码键盘/连接中/结果）与 `wifi_page_tap()` 按钮分发，在 `draw_ui()` 双缓冲链上叠加（复用 present 路径）
- [x] 信息页数据接 `status_wifi()` 缓存；连接页/结果页读 `wifi_ctl` 状态文件
- [x] 扫描结果 `wifi_scan_fill()` 填列表，5G 灰显不可选；列表项/功能键矩形判定
- [x] 结果页展示成功/失败与回滚信息；30s 无操作退回 dashboard（每次点击续期，避免打字被打断）
- [x] 保留双击 HOME / 点状态行 WiFi 图标 / 面板 `/tmp/fx_event` 三个入口
- [ ] 已保存网络页、手动 SSID 页（7 页中的 2 页）→ 归 P5
- **验收**：抓帧覆盖信息/列表/键盘/连接中/结果 5 页；列表选网→键盘输入→连接→结果闭环 ✅；完整切网（已保存网络切换）待 P5

### P5 — 切换、删除与回滚加固 ✅ 已落地（1.4.1）

- [x] 已保存网络页（page 5）接 `list_networks`：解析 id/ssid/current，点选「切换」走 `select_network <id>`+`enable_network`+`save_config`（`g_wifi_conn_mode=1` 跳过重设密码）；「删除」二次确认（第一次点击变红色「确认删除?」，第二次才 `remove_network`+`save_config`）
- [x] 信息页加「已保存网络」入口按钮（与「扫描选网」并排）
- [x] 隐藏网络手动 SSID 页（page 6）：复用键盘输入 SSID →「下一步」进密码页 → 连接线程加 `set_network <id> scan_ssid 1`（`g_wifi_hidden_net=1`）；从已保存页「手动加网」进入
- [x] 连接模式区分：0=新建/复用设密码、1=切换已保存、2=隐藏网络（用 0+hidden 标志）；`wifi_test <ts> <ssid>|<pwd>[|hidden]` 测试入口支持隐藏网络验收
- [x] 回滚链路：备份 `/tmp/wpa.cfg` + `reconfigure`，失败兜底 `select_network <old_id>`；切换/隐藏网络失败均实测回滚
- [ ] 回滚三分支的极端测试（备份失败、reconfigure 失败同时发生）→ 归 P6
- **验收**：切换已保存网络触发正确（`wifi switch to saved id=1`）；删除二次确认态抓帧正确；隐藏网络 `scan_ssid` 日志 `val=1` 且 `get_network` 回读 1；隐藏网络失败 20s 超时回滚（网络数 4→3、IP 保持、无裸断网、日志无密码）✅；5 分钟保持/重启保留/拔 USB 回归待 P6

### P6 — 真机回归与文档收口 ◐ 部分落地（1.4.1）

- [x] **§6 第 3 项：5 分钟保持不被 wifiNetd 覆盖** —— 设备端「已保存网络→切换 6-801」走完整 `select_network`+`enable_network`+`save_config` 序列后，T+0/T+30/…/T+300s 共 11 个采样点：SSID 恒为 `6-801`、id=2、IP `192.168.88.116`、`wpa_state=COMPLETED`、`/tmp/wpa.cfg` md5 全程 `95f7e520…` 不变 → **wifiNetd 未反向覆盖，无需切 `libwifi_client.so`（§4.4 备选方案不启用）**
- [x] **§6 第 5 项：重启后配置保留 + 删除不残留** —— ① 切网到 6-801 后 reboot：重启前/后 `/tmp/wpa.cfg` md5 均 `95f7e520…`、3 个网络（611 disabled / wifi-children disabled / 6-801）完整保留、自动重连 6-801 拿到 IP `192.168.88.116`。注意 `/etc/wpa_supplicant.conf` 仍是出厂单网络 `611`（md5 `75a204e6`），rcS 开机虽 `cp` 它到 `/tmp`，但重启后 `/tmp` 仍是 3 网络 → **wifiNetd 有内部持久化机制在开机后恢复网络列表**（设备端无需额外同步 `/etc`）。② 删除不残留：新建测试网络 `DELTEST_P6`（id=3，cfg md5 `adb6f889`）→ `remove_network 3`+`save_config`（cfg 回 `95f7e520`）→ reboot → 列表仍 3 个、DELTEST 未复活、cfg md5 不变、6-801 正常；T+30s 复核稳定
- [x] **§6 第 7 项：不依赖面板的全流程（软件链路验证）** —— 面板服务未运行（host 3000 无响应）、设备无 xwebd 的情况下，纯靠触摸注入（等价物理手指点屏，走 `/dev/input/event2`，全程不写 `/tmp/fx_event`）走通两条完整路径：① dashboard WiFi 图标→设置中心→已保存网络→选 6-801→切换→`wifi ctl connected`→结果页 OK；② dashboard→设置中心→WiFi 子页→扫描选网（5 AP）→选网→密码页→输密码→连接→结果页 OK。日志 17:41 段无任何 fx_event 事件，证明设备端自包含。**严格物理拔 USB 动作需用户现场执行**（脚本无法物理断线）
- [x] **交叉回归** —— 连接线程运行中注入 wake 事件 → stub 日志 `wake fx play wav=... ret=0`，get_msg 未阻塞；弹窗打开后 75s 背光仍 400、bl_power=0（不熄屏），30s 超时关闭后再 39s 未待机熄屏；crash=0。字幕链无文件测试通道，历次部署字幕正常滚动
- [x] **长稳 20 次** —— 循环 20 次扫描+切换，第 5/10/15/20 次采样：RSS 恒 864kB（<1MB）、crash=0、`/var/upgrade` 可用 2.6M/73% 不变、6-801 保持
- [x] **回滚极端分支** —— 备份失败（把 `.wifi_cfg_bak` 换成目录使 cp 失败）→ 错误密码连接 → `rolled=1` 走 old_id 兜底，6-801/IP 保持、无断网；reconfigure 失败与备份失败共用同一 `if(!rolled && old_id_n>=0)` 兜底分支，逻辑等价不重复破坏验证。测试后已清理残留测试网络并重建备份文件（md5 与 cfg 一致）
- [x] 更新 `docs/PITFALLS.md`、`docs/LAUNCHER_REPLACE_TODO.md`，同步 README 设备端能力说明
- **验收**：P6 全部脚本可跑项通过 ✅ —— 5 分钟保持、重启保留、删除不残留、不依赖面板全流程、长稳 20 次、回滚极端分支、交叉回归；仅「严格物理拔 USB 动作」需用户现场断线手点（软件链路已验证）。版本号 1.2.13 → 1.4.1，CI 产物 md5 与源码一致

---

## 8. 排期建议与依赖

```
P1 触摸坐标 ──▶ P2 软键盘 ──┐
                            ├──▶ P4 页面状态机 ──▶ P5 切换/回滚 ──▶ P6 回归
P3 控制层/线程 ────────────┘
```

- P1/P2 可与 P3 并行设计但**合并一次 CI 部署验证**更省时间；
- P3 的命令序列可直接从 `panel/wifi_setup.py` 复制，不需要重新逆向；
- 最大风险仍是触摸坐标映射（P1）与连接线程阻塞（P3），建议各留一次真机校准迭代；
- 若 P1 触摸层在真机上不稳定，降级方案：用四个物理触摸键（−/O/△/+）做「上下选择 + 确认 + 返回」的键盘输入（数字/字母按多次循环选择），功能完整但体验下降，作为 P3 的备选交互。
