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
| MP3 解码播放 | 本项目 `sound_fx.c` 目前只播 WAV（经 `sound_sys_tone_play`） | ⚠️ 需新增 MP3 链路 |
| 字典数据 | 无本地词典，依赖在线 | 离线不可用（可接受） |

### 2.3 关键取舍

- **不依赖 Studio 服务**：竞品的语音翻译/翻译 API 依赖自建 Studio，本项目直接用有道接口即可完成查词+发音，去掉这层依赖。
- **发音播放**：竞品用 minimp3 解码 + `audio_track_*`。本项目 `sound_fx.c` 已验证 `audio_track_*` 可播 WAV（PITFALLS §4.11 踩坑后定案用 `sound_sys_tone_play` 播 WAV）。MP3 需引入 minimp3（纯 C 单文件，约 2000 行）或改用设备自带播放器（待调研）。
- **资源路径**：竞品缓存用 `/mnt/udisk/tts_cache/`（本项目该路径不稳定），应改用 `/var/upgrade/tts_cache/`（持久分区，但空间紧张 52%，需限制缓存大小）。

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
| MP3 解码链路未验证 | 先单独验证 minimp3 + audio_track 能否在本设备播 MP3；不行则退而用设备播放器或预转 WAV |
| 有道接口变更/限流 | 快捷词本地缓存释义（hello 等 6 个），主流程仍在线 |
| 网络请求阻塞 ui_thread | 全部走 pthread + 状态文件，200ms 轮询 |
| `/var/upgrade` 空间紧张 | 缓存上限 20 个 MP3（约 200KB），超限删最旧 |
| 非 ASCII 字库 | stub 字库仅 16px gb2312，中文释义可显示；长释义需按宽度截断 |

### 3.3 分阶段 TODO
- [ ] **T5.12-P1**：验证 MP3 播放链路（minimp3 移植 + audio_track），真机播 hello 发音
- [ ] **T5.12-P2**：查词页 UI + 软键盘复用 + 有道 suggest 查询（异步线程）
- [ ] **T5.12-P3**：发音按钮 + 缓存 + 离线降级
- [ ] **T5.12-P4**：设置中心入口 + 回归（语音/字幕/WiFi 子页/长稳）

---

## 4. 下一步

**待用户确认**：
1. 是否按 T5.12 立项？入口放设置中心是否合适？
2. 功能范围：只做「键盘查词 + 发音」（最小可用），还是也要「语音翻译 / 口语手册」？
3. 发音播放：接受引入 minimp3（纯 C ~2000 行）的方案，还是先调研设备自带播放器？

确认后再开工，先做 P1 验证 MP3 链路（技术可行性决定后续范围）。
