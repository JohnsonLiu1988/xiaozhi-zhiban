# WiFi 设置与表情交互：调研与设计

> 日期：2026-12-22　｜　触发：用户要求「表情交互规划、优先级放低；WiFi 设置提高优先级，先调研设计，在几个动画完成后开始」
> 调研对象：设备原生固件（`/usr/bin/wifiNetd`、`/usr/lib/libwifi_client.so`、`/tmp/wpa.cfg`、`/usr/local/resource/swf/`）、`xiaohua-os-8.17.0-gs705b-public`、`zhiban-ui`（`/tmp/zhiban-ui`）、本项目 `panel/`

---

## 一、WiFi 设置调研

### 1.1 设备原生链路（四层）

| 层 | 实体 | 说明 |
|---|---|---|
| 守护进程 | `wifiNetd`（`/usr/bin/wifiNetd`，实测 pid 2300） | 通过 `libapplib.so` 消息循环 + `libapconfig.so` 配置（`CFG_WIFI_MODE`）+ `libnetutils.so` 的 `ws_*` API 管理 station/softap；日志前缀 `[NETD]` |
| 客户端库 | `/usr/lib/libwifi_client.so`（22KB） | 导出 `send_service_cmd`、`wifi_start_scan`、`wifi_get_scan_results`、`wifi_get_configured_networks`、`wifi_add_network`、`wifi_update_network`、`wifi_remove_network`、`wifi_enable_network_by_netid`、`wifi_enable_network`、`wifi_get_wifi_info`、`wifi_get_work_mode`、`wifi_softap_mode_enable`、`wifi_set_softap_config`、`wifi_get_softap_config` |
| wpa 层 | `/usr/bin/wpa_supplicant -i wlan0 -D nl80211 -c /tmp/wpa.cfg` + `/usr/sbin/wpa_cli` | `/tmp/wpa.cfg` 由 `config.bin` 初始化，含 `ctrl_interface=/var/run/wpa_supplicant`、`update_config=1`；`udhcpc -s /etc/udhcpc.script -i wlan0 -b` 取 IP |
| 系统界面 | `/usr/local/resource/setting/`（`setting.desktop`，`Exec=setting`，`settings.res` 6.3MB + `settings.sty`） | 原厂「设置」应用，含 WiFi 配置；stub 替换 launcher 后无入口，但应用资产仍在设备 |

**实测证据**（2026-12-22 07:xx）：

```
/tmp/wpa.cfg:
  network 0: ssid="611",            psk="1234567890",  disabled=1
  network 1: ssid="wifi-children",  psk="…",           scan_ssid=1, [CURRENT]

wpa_cli status:      ssid=wifi-children  wpa_state=COMPLETED  ip_address=192.168.88.116
wpa_cli signal_poll: RSSI=-44  LINKSPEED=72
wpa_cli list_networks: 0 611 [DISABLED] / 1 wifi-children [CURRENT]
```

### 1.2 xiaohua-os 实现（最实用、可直接借鉴）

`payload/upgrade/xiaohua-ui` 内含 `wifi_setup` 模块，**完全绕开 `wifiNetd` 私有协议，直接驱动 `wpa_cli`**：

```
/usr/sbin/wpa_cli -i wlan0 -p /var/run/wpa_supplicant status
                                            scan_results / signal_poll / scan
                                            add_network
                                            set_network %d ssid %s
                                            set_network %d psk %s
                                            set_network %d key_mgmt NONE      (开放网络)
                                            set_network %d scan_ssid 1        (隐藏 SSID)
                                            enable_network %d / enable_network all
                                            select_network %d
                                            save_config
udhcpc -s /etc/udhcpc.script -i wlan0 -n -q -t 4
```

- 用户配置单独持久化到 `/var/upgrade/wifi_saved.cfg`（`uninstall.py`/`install.py` 把它列为保留数据，说明是跨系统重装不丢的用户数据）。
- **可行性已在本设备实测**：`wpa_cli status / signal_poll / list_networks` 全部正常返回，说明 wpa 控制套接字可用，这套命令序列不需要任何逆向即可落地。

### 1.3 zhiban-ui 实现（刷机期预置 WiFi 兜底，无运行时设置界面）

`zhiban-ui` 应用本身**没有设备端 WiFi 设置界面**：`app_settings.c` 仅显示本机 IP 与 Web 控制地址 `http://<IP>:9002`，`web_ctrl.c` 只做配置/控制文件读写。但刷机工具 `智伴1X-小智+ZhibanOS完整刷机包/flash_tool.py` 内含 `PREWIFI_SH`（`/var/upgrade/prewifi.sh`），是完整的**预置 WiFi 兜底脚本**：

- 写入 `/var/upgrade/prewifi.conf`（`PREWIFI_SSID` / `PREWIFI_PSK`，`chmod 600`），开机时由 `test.sh` 后台拉起；
- 先等 `/var/run/wpa_supplicant/wlan0` 控制 socket 就绪（最多 30s），再检查 `ifconfig wlan0` 是否已有 `inet addr:` —— **已有网络则直接退出，不干扰原厂已配好的 WiFi**；
- 未连网时 `wpa_cli add_network` → `set_network ssid/psk`（无密码走 `key_mgmt NONE`）→ `scan_ssid 1`（隐藏 SSID）→ `enable_network` → `select_network` → 轮询 `wpa_state=COMPLETED` → 缺 IP 时 `udhcpc -i wlan0 -n -q`；
- 刷机攻略明确强调智伴 1X **仅支持 2.4G WiFi**（RTL8189FTV，不支持纯 5G）。

### 1.4 本项目现状

| 通道 | 能力 | 能否承载配网 |
|---|---|---|
| 有线 ADB（`panel/adb_manager.py`） | 可执行任意 `adb shell` | ✅ 现成可用 |
| 无线 xwebd（`panel/device_api.py`） | `libwifi_client.so` 仅提供 `wifi_connected` / `wifi_ip` 状态查询 | ❌ 无配网 API |
| stub 屏幕 | 无网络设置界面、无输入键盘 | ❌ 需从零建 UI |

**结论**：TODO T5.3 原文「改走面板配网（xwebd `/api` 已支持）」**描述不准确**——xwebd 只支持状态读取，真正可行的路径是**面板有线 ADB 通道 + `wpa_cli`**（xiaohua-os 已验证方案）。

### 1.5 三参考项目与本项目对比（2026-12-22 补充）

用户将 `xiaohua-os-8.17.0-gs705b-public`、`xiaozhi-zhiban-1x`、`zhiban-ui` 全量拷贝到 `/Users/johnson/Documents/zhiban` 后，逐一核对了其中的 WiFi 实现：

| 项目 | 载体 | 能力 | 关键技术点 | 可借鉴处 |
|---|---|---|---|---|
| `xiaohua-os` | `xiaohua-ui` 二进制 `wifi_setup` 模块 | 设备端完整设置页（扫描/连接/开放/隐藏/信号） | `/usr/sbin/wpa_cli -i wlan0 -p /var/run/wpa_supplicant` 全套命令 + `udhcpc -s /etc/udhcpc.script -i wlan0 -n -q -t 4`；用户配置 `/var/upgrade/wifi_saved.cfg` 跨重装保留；无失败回滚 | **主方案同源**；显式 `-p` 控制目录 |
| `zhiban-ui` | `flash_tool.py` 的 `PREWIFI_SH` | 刷机期预置 2.4G WiFi 兜底 | 等 socket 就绪；仅未连网时补连；`prewifi.conf` chmod 600；`scan_ssid 1`；明确仅 2.4G | 2.4G 限制提示；启动兜底思路（未实施，现有面板已可配网） |
| `xiaozhi-zhiban-1x` | `xwebd.c` / `launcher_stub.c` / `adb_manager.py` | 只读状态与诊断 | `ioctl(SIOCGIFFLAGS/SIOCGIFADDR)` 优先、`ifconfig` 回退且启动探测一次避免重复 `popen`；诊断 `libwifi_client.so` 存在性；stub 读 `/sys/class/net/wlan0/operstate` | 状态查询无需依赖 wpa_cli 的兜底思路（当前状态接口已够用） |
| **本项目 T5.3** | `panel/wifi_setup.py` + 面板有线页 | 扫描/连接/开放/隐藏/已知网络管理/失败自动回滚 | 与 `xiaohua-ui` 命令集 100% 覆盖，**额外**增加 `/tmp/wpa.cfg` 备份+`reconfigure` 回滚、双层转义、结构化状态与信号百分比 | 已在真机完成三项验收 |

**吸收结论**：现有 T5.3 与 `xiaohua-ui` 同源且更完善，无需大改；仅吸收两处低风险改进——① `WPA_CLI` 显式加 `-p /var/run/wpa_supplicant`；② 扫描结果标注 `band`/`supported`，前端对 5G AP 禁用「连接」并提示「仅支持 2.4G」，避免用户误选 5G 后空等 20s 超时。`xiaohua-ui` 的 `enable_network all` 未照搬（会误启用已禁用网络）；`zhiban-ui` 的预置 WiFi 兜底记为可选增强，暂不排期。

---

## 二、WiFi 设置设计方案（T5.3，提优先级至 P1）

> **执行时机**：按用户要求，排在 T5.7（唤醒动画）、T5.8（开关机动画音效）**完成之后的下一项**；本轮仅完成调研与设计，不改代码。

### 2.1 方案选型

| 方案 | 思路 | 优点 | 风险 | 结论 |
|---|---|---|---|---|
| **A（推荐）** | 面板有线 ADB 卡片 + `wpa_cli` 命令序列 | 不改 stub/不碰 bind 架构；xiaohua-os 已验证链路；本设备实测 wpa_cli 可用 | 需处理与 `wifiNetd` 协同 | ✅ 采用 |
| B | 通过 `libwifi_client.so` 的 `send_service_cmd` 走原生 `wifiNetd` 协议 | 与守护状态机完全一致，最「原生」 | 需 applib 初始化 + 消息 ID 逆向；ADB 里独立进程调用不便 | 备选（A 遇守护覆盖时再评估） |
| C | stub 屏幕端配网 UI（列 AP + 虚拟键盘） | 脱离电脑也能换网 | 800×480 软渲染键盘 + 中文 SSID 输入 + 与字幕/状态共存，工作量大 | 低优先，不排期 |
| D | 无线 xwebd 通道配网 | 不用插线 | xwebd 无此 API，需替换设备端服务 | 不可行 |

### 2.2 功能设计（面板「WiFi 设置」卡，位于有线页）

1. **状态区**：当前 SSID、连接状态（`wpa_state`）、IP、RSSI、信号强度、MAC、当前网络 id；只读查询可同时支持无线页显示。
2. **扫描**：`wpa_cli scan` → 轮询 `scan_results`（约 3–5s）→ 列表展示 SSID / 信号 / 加密方式（WPA2 / WPA / 开放 / WEP）。
3. **连接**：选网络 → 输密码（开放网络免输）→ 后端组装 `wpa_cli` 命令序列：
   - `add_network` 取 netid
   - `set_network <id> ssid "<ssid>"`（特殊字符转义）
   - 有密码：`set_network <id> psk "<pass>"`；开放：`set_network <id> key_mgmt NONE`
   - 隐藏网络可选 `set_network <id> scan_ssid 1`
   - `select_network <id>` → `enable_network <id>` → `save_config`
   - 轮询 `status` 直到 `wpa_state=COMPLETED` 或超时（~20s），再确认 `wlan0` 有 IP
4. **已知网络管理**：`list_networks` 展示已保存网络，支持「切换 / 禁用 / 删除」（`select_network` / `disable_network` / `remove_network` + `save_config`）。
5. **失败回滚**：记录原 `CURRENT` netid；新网连接超时或密码错误时恢复 `select_network <old_id>`，避免把设备弄断网。

### 2.3 后端实现要点

- 新增 `panel/wifi_setup.py`，封装 `adb shell` 调用 `wpa_cli`，返回结构化 JSON；`panel/server.py` 增加 `/api/adb/wifi-status|scan|connect|networks|remove` 路由；前端 `index.html` 有线页加卡片、`app.js` 加对应函数。
- **密码转义**：`wpa_cli` 的 `ssid`/`psk` 参数需双引号包裹并转义 `"` `\` `$` `` ` ``，避免 shell 注入与特殊字符截断；优先用 `adb shell` 参数数组而非拼接字符串。
- **与 `wifiNetd` 协同**（最大风险）：
  - `/tmp/wpa.cfg` 有 `update_config=1`，`save_config` 会写回该文件，与 `wifiNetd` 共享同一份 wpa 配置；
  - `wifiNetd` 有定时扫描/重连状态机，直接用 `wpa_cli` 改配置时可能被它的下一次 `select_network`/重连覆盖；
  - **缓解策略**：实现后先做「切到测试 SSID → 等 5 分钟 → 查是否仍连在测试 SSID」的实测；若被覆盖，改用 `libwifi_client.so` 的 `send_service_cmd` 通知 `wifiNetd`，或同步更新 `config.bin` 中 `CFG_WIFI_MODE`。
- **断网约束**：换 WiFi 时 **必须保持 USB 有线 ADB 连接**，否则无线 ADB/xwebd 会随 IP 变更断开；UI 上需明确提示。
- **不改设备二进制**：全程用 shell 命令，无需 CI 编译、无需重启 launcher。

### 2.4 验收标准

1. 面板扫描能列出周边 AP（含本设备当前 `wifi-children`）；
2. 输入正确密码切换到测试 SSID 后 `wpa_cli status` 显示 `COMPLETED` 且 `wlan0` 获取新 IP；
3. 5 分钟后仍保持新连接（`wifiNetd` 未覆盖）；
4. 错误密码能超时失败并自动回滚到原网络，设备不失联；
5. 删除/禁用已知网络生效，`save_config` 后重启设备仍保留配置；
6. 不影响 stub 运行、语音链路、面板其他功能（回归 Phase 6.3）。

### 2.5 实测验收结果（2026-12-22 10:xx）

用户按 2.4 中三项关键方法在面板实测**全部通过**：① 正确密码切换 AP 并获取新 IP；② 5 分钟后仍保持新连接（`dmesg` `[netd] last_netid` 跟随 wpa 状态，`wifiNetd` 未反向覆盖）；③ 错误密码超时失败并自动回滚到原网络、设备不失联。

随后按 §1.5 吸收两处微调（`WPA_CLI` 显式 `-p`、扫描结果 `band`/`supported` 与前端 2.4G 提示），实测 `/api/adb/wifi-status` 返回 `6-801 / COMPLETED / 192.168.88.116`，`/api/adb/wifi-scan` 返回 5 个 AP 均正确标注 `band=2.4G, supported=true`。**T5.3 收口完成**。

---

## 三、表情交互调研

### 3.1 设备原生资源（成套存在，但播放主体缺失）

`/usr/local/resource/swf/` 下共有 **60+ 个表情/状态 SWF**：

| 目录/文件 | 数量 | 内容 |
|---|---|---|
| `cmd_emotion/` | 8 | `angry` `cry` `fear` `grim` `happy` `sad` `serious` `shy`（口令表情） |
| `sentiment/` | 25 | `an_xin` `hai_xiu` `kai_xin` `sheng_qi` `jing_ya` `wei_qu` `zhu_fu` …（情绪语义表情，拼音命名） |
| `idle/` | 5 | `hit_mouth` `hit_nose` `poke_eye_angry` `touch_face_cute` `touch_forehead`（触摸部位交互） |
| `gsensor/` | 3 | `dizziness` `fear` `pitiful`（摇晃传感器） |
| `weather/` | 9 | `sunny` `rain` `snowing` `storm` … |
| 顶层 | 20+ | `recognize.swf`(23KB) `start.swf`(28KB) `shut_down.swf`(16KB) `happy.swf` `sad.swf` `sleep.swf` `charging.swf` `low_power_*.swf` `music_play.swf` … |

- 播放引擎：`/usr/lib/libeasy_swf.so`（仅 5264B）+ `/usr/lib/libgui.so`（220KB）。
- 原厂 `toolchain/device-libs/launcher.orig` 直接引用 `easy_swf_open` / `easy_swf_play` / `easy_swf_close` / `easy_swf_get_status` 四个符号，并播放 `start.swf`、`shut_down.swf`。
- 触发渠道：语音口令、触摸眼/嘴/鼻/额/脸、重力传感器、情绪识别结果、系统状态（充电/低电/天气/音乐）。
- **当前状态**：stub 替换 launcher 后，这些资源与引擎仍在设备，但无人调用，属已知退化。

### 3.2 参考项目做法

| 项目 | 表情交互实现 | 可借鉴点 |
|---|---|---|
| **原厂固件** | SWF 表情 + applib 消息驱动，60+ 素材，状态/触摸/语音全覆盖 | 素材与分类体系完整，可当「表情清单」 |
| **xiaohua-os** | 「表情秀」：每次点按钮换一个表情图（`使用指南.md`「来个表情」）；另有 `anime_pet` 宠物资源与手机遥控 | 低复杂度：静态图轮换 + 口令/按钮触发，不接 SWF |
| **zhiban-ui** | **完全不做表情动画**，只做 `voice_hud.c` 的 7 态机 + 120ms 7 柱声波 HUD（纯 framebuffer 几何绘制） | 用「声波 HUD」替代表情，成本最低、观感稳定 |

### 3.3 规划（优先级放低 P3）

| 阶段 | 内容 | 触发 | 依赖 | 优先级 |
|---|---|---|---|---|
| **阶段 1（随 T5.7）** | 7 态声波 HUD（`voice_hud.c` 移植） | 语音状态变化 | 无 | P2（已在 T5.7 排期） |
| **阶段 2（独立任务 T5.9）** | stub 纯 framebuffer 自绘 6–8 个基础表情（开心/难过/惊讶/生气/害羞/困倦/听/说），圆形脸 + 眼/嘴几何参数变化 | 状态变化 + 触摸区（眼/嘴/鼻/额）+ 语音口令 | T5.7 HUD 框架 | **P3（低）** |
| **阶段 3（技术探索，不排期）** | 逆向 `libeasy_swf.so` 的 4 个 `easy_swf_*` 符号，评估直接复用原厂 SWF 素材 | — | 无（仅 5KB 库，符号少，成本可能低于预期，但需实测） | P4 |

**原则**：表情交互不阻塞主线，也不与 T5.7/T5.8/T5.3 争抢资源；阶段 2 在 T5.3 WiFi 设置之后视意愿启动。

---

## 四、修订后的推进顺序（2026-12-22 用户拍板）

| 顺序 | 任务 | 优先级 | 难度 | 状态 |
|---|---|---|---|---|
| 1 | T5.6 HOME 点亮 | P1 | 低 | ✅ 已验收 |
| 2 | **T5.7 唤醒声波 HUD** | P2 | 中 | ⬜ 下一项（参考实现 `zhiban-ui/src/voice_hud.c`） |
| 3 | **T5.8 开机/关机动画 + 音效** | P3 | 中 | ⬜ 方案 A 已定 |
| 4 | **T5.3 WiFi 设置（面板 ADB + wpa_cli）** | **↑ P1** | 中 | 📐 **调研与设计完成，动画后开始实施**（见本文 §二） |
| 5 | T5.2 系统弹窗 | P2 | 中 | ⬜ 未开始 |
| 6 | T5.9 表情交互（自绘表情） | **↓ P3** | 中 | 📐 已规划，见本文 §3.3 |
| 7 | T5.5 识字应用 | P1 | 高 | ⬜ 黑盒资产，待定 |
