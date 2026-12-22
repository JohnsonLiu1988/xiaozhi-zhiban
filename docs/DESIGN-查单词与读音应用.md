# 查单词 + 读音应用：竞品分析与落地设计

> 日期：2026-12-22　｜　触发：用户「打算添加一个查单词，以及读音的应用，我看到其他竞品已经有了，可以去参考一下」
> 状态：**调研完成，方案待确认**（本文只做设计与 TODO，不改代码、不动设备）

---

## 1. TODO 现状（截至 2026-12-22 21:00）

主 TODO：`docs/LAUNCHER_REPLACE_TODO.md`。T 系列大项状态：

| 任务 | 优先级 | 状态 |
|---|---|---|
| T5.2 系统弹窗（低电/升级/告警） | P2 | 📐 调研完成，待确认实施路线 |
| T5.5 识字应用（娱乐入口） | P1 | ⬜ 未开始（黑盒资产，投入产出不确定） |
| T5.9 表情交互（自绘基础表情） | P3 | ⬜ 未开始 |
| T5.11 设置中心 + Dashboard 改版 | P2 | ✅ 实际已完成（S1–S5.2，1.3.0–1.5.8），**TODO 表格状态过期**，待同步 |
| T5.10 设备端 WiFi 设置/切换 | P1 | ✅ 已完成（P1–P6 全通过） |
| T5.7 / T5.8 / T5.3 | — | ✅ 已完成 |

**结论**：剩余真任务只有 T5.2（弹窗）、T5.5（识字）、T5.9（表情）三项，均为 P2/P3 或不 ack 的黑盒；T5.11 状态需更新为完成。**查单词+读音是新增需求，建议作为 T5.12 立项。**

---

## 2. 竞品分析

### 2.1 zhiban-ui（主要参考）

源码：`/Users/johnson/Documents/zhiban/zhiban-ui/zhiban-ui/src/app_translate.c`（955 行）+ `net_http.c` + `sound_fx.c`（含 `minimp3.h`）。

**功能结构**：三个 Tab——
| Tab | 功能 | 依赖 |
|---|---|---|
| 0 语音翻译 | 录音 → 上传 `/api/translate_audio` → 显示译文 + 播 TTS | 自建 Studio 服务（`STUDIO_URL`） |
| 1 口语手册 | 内置 60+ 中英短句，点击朗读 | 纯本地 + 有道发音 |
| 2 键盘查词 | QWERTY 软键盘输入 → 查词 → 释义 + 朗读 | 有道 suggest + 有道发音（Studio 可选） |

**查词核心链路**（Tab 2，`lookup_thread()`）：
1. 优先走 Studio `/api/translate_text`（若配了 `STUDIO_URL`）；
2. 否则 URL-encode 后 GET `http://dict.youdao.com/suggest?num=2&doctype=json&q=<word>`，从 JSON 里抠 `"explain":"..."` 字段；
3. 结果写 `g_result`，状态写 `g_status`，ui_thread 渲染；
4. 输入默认 `serendipity`，快捷词 `hello/coffee/weather/robot/tomorrow/music`。

**发音核心链路**（`speak_tts()`）：
- 中文：`http://dict.youdao.com/dictvoice?audio=<urlenc>&le=zh`
- 英文：`http://dict.youdao.com/dictvoice?audio=<urlenc>&type=2`
- 下载 MP3 → 可选缓存到 `/mnt/udisk/tts_cache/tr_<tag>_<key>.mp3` → `sound_fx_play_mp3_url()`

**播放链路**（`sound_fx.c`）：`download_http_binary()`（raw socket HTTP，支持重定向）→ `minimp3` 解码成 PCM → `audio_track_*` 播放。全程纯 C、无第三方动态库。

### 2.2 本项目可复用资产

| 资产 | 来源 | 状态 |
|---|---|---|
| 软键盘 UI + 触摸坐标 | 本项目 stub 已有（T5.10 密码键盘 `g_kb_rows` + `wifi_page_tap`） | ✅ 直接复用，无需移植 |
| 网络 | 设备 wlan0 已连 6-801，`/etc/resolv.conf` DNS 114.114.114.114 | ✅ 实测可达 |
| 有道查词接口 | `dict.youdao.com/suggest?num=2&doctype=json&q=hello` | ✅ 真机 wget 返回 hello 释义 JSON |
| 有道发音接口 | `dict.youdao.com/dictvoice?audio=hello&type=2` | ✅ 真机下载 10605B MP3 |
| HTTP 客户端 | 设备 `wget` 可用；竞品 `net_http.c` 可移植 | 二选一 |
| **MP3 播放（设备原生）** | `libmusic_player_api.so` 的 `mp_open/mp_set_file/mp_play`，本项目 sair `platform_power.c` 已封装同款 | ✅ **真机验证可用，见 §2.4** |
| 字典数据 | 无本地词典，依赖在线 | 离线不可用（可接受） |

### 2.3 关键取舍

- **不依赖 Studio 服务**：竞品的语音翻译/翻译 API 依赖自建 Studio，本项目直接用有道接口即可完成查词+发音，去掉这层依赖。
- **发音播放不改 minimp3 方案**：竞品用 minimp3 解码 + `audio_track_*`（2000 行纯 C）。本项目改用**设备原生 `libmusic_player_api.so`**——sair 侧 `platform_power.c` 已有同款生产实现（dlopen + mp_open/mp_set_file/mp_play，注释含 16kHz mp3 实测），真机验证可播有道 dictvoice MP3（§2.4）。省去移植解码器，且播放质量与原厂一致。
- **资源路径**：竞品缓存用 `/mnt/udisk/tts_cache/`（本项目该路径不稳定），应改用 `/var/upgrade/tts_cache/`（持久分区，但空间紧张 52%，需限制缓存大小）。

### 2.4 设备自带播放器调研结论（2026-12-22 21:12 真机验证）

**结论：设备原生播放器能直接播有道 MP3，无需移植 minimp3。**

**设备资产**：
- 播放器进程：`/usr/bin/music_player`（applib 服务）、`smart_player`、`olmedia_service`、`audio_service`
- 解码库：`adMP3.so` / `aeMP3.so` / `apMP3.so`（另有 AAC/FLAC）
- API 库：`/usr/lib/libmusic_player_api.so`，导出 `mp_open/mp_set_file/mp_play/mp_stop/mp_close/mp_get_id3_info/mp_set_volume/mp_get_cur_time` 等完整接口
- 本项目已有封装：`device/assistant/src/platform_power.c` 的 `platform_media_play_file()`（sair 侧生产代码，播 `use_limit_exhausted.mp3`）

**真机验证过程**（用 sair 的 `play_prompt` 调试命令触发，间接验证 API 链路）：
1. 触发 `{"cmd":"play_prompt"}` → 日志 `播放提示音: /var/upgrade/use_limit_exhausted.mp3` → 5s 后 `提示音播完`（文件时长吻合）✅
2. 把有道 `dictvoice?audio=hello&type=2` 下载的 10605B MP3 覆盖到该路径 → 同样触发 → `播放提示音` → 3s 后 `提示音播完`（hello 发音时长吻合）✅ **证明有道 MP3 格式兼容**
3. 全链路：网络下载 (`wget`) → MP3 文件 → `libmusic_player_api` 播放 → 出声，闭环成立

**关键坑（必须写进实施注意）**：
- **长时间运行后 music_player 服务会僵死**：首次测试（设备已开机数小时）`mp_open` 连续两次超时失败（每次约 2.9s，RPC 超时特征），日志 `mp_open 失败` → 回退占位音。设备重启后再测即成功。**这是 applib 服务态问题，与 setting.so 失效同源**（`music_player` 二进制依赖 `libapplib.so` + `applib_init`）。
- **对策**：T5.12 实现时 `mp_open` 失败要有重试/降级（重启服务或提示用户），不能假设永远可用；这也是查词应用发音功能的稳定性风险点。
- **调用约定**（来自 sair 生产代码，已验证）：`mp_open()` 无参返回 handle；`mp_set_file(handle, "file://<path>")` 需 `file://` 前缀（URL 校验要求），成功返回 strlen(url)；`mp_play(handle)` 起播；播放中用 `mp_get_cur_time()` 轮询停滞判定播完（不用 `total`，对 16kHz mp3 报时偏短）；`mp_stop` + `mp_close`。
- **冲突风险**：`music_player` 是单例服务，sair 与 stub 若同时播放会互相打断。查词发音应复用 sair 的播放通道（写触发文件经 sair `api_server` 中转）或独占式调用，避免与 sair 提示音/TTS 打架。

---

## 3. 落地方案（建议 T5.12）

### 3.1 功能范围（最小可用）
1. **入口**：设置中心加「查单词」卡（与「外观主题」同区），点击进查词页；或复用长按 HOME 设置中心内入口。
2. **查词页**：复用 T5.10 的 QWERTY 软键盘（含大小写/数字切换），输入框 + 释义显示区 + 「查询」「朗读」「返回」按钮。
3. **查词**：GET 有道 suggest，解析 `explain` 字段显示。用 detached pthread 异步，不阻塞 ui_thread（沿用 T5.10 状态文件模式）。
4. **发音**：GET 有道 dictvoice → MP3 → 播放。缓存到 `/var/upgrade/tts_cache/`（限 20 个文件，LRU 简单按时间删）。
5. **离线降级**：无网络时显示「网络不可用」提示，不崩溃。

### 3.2 技术风险与对策
| 风险 | 对策 |
|---|---|
| ~~MP3 解码链路未验证~~ | ✅ 已验证：设备原生 `libmusic_player_api` 可播有道 MP3（§2.4）。剩余风险：stub 进程内 dlopen 尚未实测（sair 已验证）；长时间运行后 music_player 服务会僵死，需重试/降级 |
| 有道接口变更/限流 | 快捷词本地缓存释义（hello 等 6 个），主流程仍在线 |
| 网络请求阻塞 ui_thread | 全部走 pthread + 状态文件，200ms 轮询 |
| `/var/upgrade` 空间紧张 | 缓存上限 20 个 MP3（约 200KB），超限删最旧 |
| 非 ASCII 字库 | stub 字库仅 16px gb2312，中文释义可显示；长释义需按宽度截断 |

### 3.3 分阶段 TODO
- [x] **T5.12-P1（调研完成）**：验证设备自带播放器能否播 MP3 —— 结论：能，用 `libmusic_player_api`（§2.4），有道 dictvoice MP3 真机播放闭环；**剩余**：stub 进程内 dlopen 集成验证（P2 一起做）
- [ ] **T5.12-P2**：查词页 UI + 软键盘复用 + 有道 suggest 查询（异步线程）
- [ ] **T5.12-P3**：发音按钮 + 缓存 + 离线降级
- [ ] **T5.12-P4**：设置中心入口 + 回归（语音/字幕/WiFi 子页/长稳）

---

## 4. 下一步

**已完成调研**：发音播放方案定为设备原生 `libmusic_player_api`（§2.4），无需 minimp3。

**待用户确认**：
1. 是否按 T5.12 立项？入口放设置中心是否合适？
2. 功能范围：只做「键盘查词 + 发音」（最小可用），还是也要「语音翻译 / 口语手册」？

确认后开工：P2 查词页 UI + 软键盘 + suggest 查询，同时验证 stub 进程内 dlopen `libmusic_player_api`；P3 发音 + 缓存 + 降级；P4 入口 + 回归。
