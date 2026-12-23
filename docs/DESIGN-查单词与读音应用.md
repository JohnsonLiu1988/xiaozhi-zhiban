# 查单词 + 读音应用：竞品分析与落地设计

> 日期：2026-12-22　｜　触发：用户「打算添加一个查单词，以及读音的应用，看到其他竞品已经有了」→ 21:37 明确需求：**语音问词 → 显示单词+音标 → 美音/英音按钮 → 触摸重复播放**
> 状态：**✅ T5.12 全部完成（1.9.3）**——dashboard 查词应用图标 + 语音查词（查完即结束语音助手会话）+ 换词软键盘；全屏触摸热区系统性扩大；24px IPA/字幕字库；单词+音标+释义→美/英音按钮→触摸重复播放

> 🎯 **最终需求（12-23 P8 收敛）**：dashboard 独立「查单词」应用图标进入 → 结果卡提供三条查询路径：①「语音」按钮进入语音等待态，只说「你好」→ sair 拦截 ASR 并抑制云端 TTS → 有道 suggest 翻成 `hello` → jsonapi 取音标/释义/美英音；② 直接唤醒说「你好，用英语怎么说？」「你好，怎么用英语说？」→ 同样抑制本轮 LLM/TTS 并走同一查询链；③「换词」软键盘输入任意英文单词。语音查词用有道结构化接口翻译（而非 LLM 自由回答），避免识别/格式出错。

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

## 3. 落地方案（T5.12，主路径 = 语音问词）

### 3.1 完整交互链路（用户 21:37 需求）

```
用户唤醒「智伴智伴」→ 说「hello 怎么发音」
  ↓ ① sair ASR 识别 → stt_text="hello怎么发音"（main.c:1274-1284 已有）
  ↓ ② sair 转发 ASR 文本给 stub（★需新增通道，见 3.2）
  ↓ ③ stub 提取单词 "hello" → 异步 GET 有道 jsonapi
  ↓ ④ 解析 usphone/ukphone/usspeech/ukspeech（真机已验证字段，见 3.3）
  ↓ ⑤ dashboard 弹出「查词结果卡」：单词 + 美音音标 + 英音音标 + 两个触摸按钮
  ↓ ⑥ 点「美音」→ 下载/播放 type=2 MP3；点「英音」→ type=1 MP3（可反复点）
```

### 3.2 关键缺口：ASR 文本通道（★必须新增）

**现状**：sair 拿到 ASR 文本后只做 `subtitle_set(SUBTITLE_TYPE_ASR)`，而 ASR 分支（main.c:249-259）**只清屏不推文本**；屏幕字幕走 0x233 IPC 的是 TTS 回复文本。所以 stub 现在拿不到用户说的话。

**方案**：sair 在 `stt` 事件里把识别文本写到共享文件，`/tmp/fx_event` 已有成熟轮询机制（stub `fx_event_poll()` 每 200ms 读）：
- 新增事件 `word <ts> <text>`：sair 在 `main.c:1283` 处理 `stt_text` 时，若匹配查词意图（含"怎么读/怎么发音/发音"等关键词，或 sair 侧 LLM 已结构化），写 `/tmp/fx_event` = `word <ts> <提取的单词>`。
- stub `fx_event_poll()` 增加 `word` 分支 → 调 `word_lookup_open(word)` 启动查词。
- **意图识别**：优先由 sair 的 LLM 判断（云端已理解语义，可返回结构化 word）；降级用关键词匹配（"X怎么读"/"X的发音"）。需要与 sair 侧一起改（跨两个二进制）。

### 3.3 数据源：有道 jsonapi（真机已验证）

**请求**：`http://dict.youdao.com/jsonapi?q=<word>&dicts={"count":1,"dicts":[["ec"]]}`
**返回**（真机 hello 实测）：
| 字段 | 值 | 用途 |
|---|---|---|
| `usphone` | `həˈloʊ` | 美音音标 |
| `ukphone` | `həˈləʊ` | 英音音标 |
| `usspeech` | `hello&type=2` | 美音发音参数 |
| `ukspeech` | `hello&type=1` | 英音发音参数 |

**发音 URL**：`http://dict.youdao.com/dictvoice?audio=<word>&type=2`（美音，10605B）/ `type=1`（英音，11565B）——已真机下载验证。

### 3.4 音标显示（★需解决字库）

设备 `gb2312_16.bin` 仅 7445 个 GB2312 汉字/ASCII，**不含 IPA 音标符号**（ə ˈ ʊ ɪ ɛ ɔ æ θ ð ʃ ʒ ŋ ʌ ɒ ɜ ɑ）。三选一：
| 方案 | 做法 | 评价 |
|---|---|---|
| A 矢量字形（推荐） | 给常见 ~30 个 IPA 符号手写 5×7 点阵，复用 stub `struct glyph` 机制 | 可控、无需新字库文件、适配现有 `fb_ascii` |
| B 扩充字库 | 用 `gen_gbfont.py` + `Arial Unicode.ttf` 生成含 IPA 的 16px 字库替换 | 字库文件变大、需重生成，但一劳永逸 |
| C ASCII 近似 | `həˈloʊ` → `ha-loU` | 失真，不推荐 |

竞品 zhiban-ui 用 `/ju.bik.wi.tus/` 点分式 ASCII 音标（本地字库可显示），但用户要的是标准音标，故选 A/B。

**✅ 最终落地（1.7.0/1.7.1）：引入独立 24px IPA 点阵字库**（选 A 的升级版，不动主字库）：
- `device/launcher-stub/gen_ipafont.py` 用 `Arial Unicode.ttf` 生成 GBF2 格式 `ipa_24.bin`（12.8KB、160 字形，覆盖 IPA + ASCII），部署到 `/var/upgrade/background/ipa_24.bin`，CI 产物同步上传；
- stub 独立加载 `g_ipaf_*`（mmap），`fb_ipa_text()` 优先查 24px 字库、按墨宽紧凑推进，失败回退 5×7 矢量字形；
- 真机效果：`həˈloʊ` / `prəˌnʌnsiˈeɪʃ(ə)n` 等 24px 印刷体清晰可辨，比 5×7 点阵大幅提升。

### 3.4.1 入口与 UI 升级（1.7.0/1.7.1）

**入口**（用户问「入口在哪里」）：
1. **主入口 = 语音问词**：唤醒说「XX 怎么发音」→ `word` 事件直达查词卡（无需手动点屏）；
2. **屏幕入口 = 设置中心顶栏右侧「查单词」按钮**（长按 HOME 进设置中心后可见）：点击打开最近查过的词（默认 hello），可试听美/英音；不占 dashboard（遵守 S5.2「dashboard 不放入口」约定）。

> **入口演进**：1.8.0 起按用户要求改为 dashboard 独立查词应用图标；1.9.4 移除设置中心顶栏「查单词」入口，dashboard 图标成为唯一屏幕入口（§3.8 P7/P9）。

**UI 改版**：卡片 720×400 分五层——顶部强调条+标题+关闭 / 单词大字 / 中文释义（有道 `ec.word[0].trs[0].tr[0].l.i[0]`，2 行折行）/「美」「英」chip + 24px IPA 音标 / 带矢量喇叭图标的美音·英音按钮 / 底部语音用法提示。
- **坑**：有道释义字段是 `"i":["..."]`（数组），`json_str()` 需兼容 `[`；主字库缺中文引号 `「」`，底部提示改用纯文字。
- **1.7.2 乱码修复（用户反馈 `INT` / `??`）**：
  - `??` 根因：`g_word_def[160]` 太小，hello 完整释义 237 字节被截在 159 字节，正好切断 `喂` 的 UTF-8 三字节序列 → `utf8_next()` 解析出 `?`。修复：缓冲区扩到 384 字节，`json_str()` 按 UTF-8 字符边界截断（单测 10/384 各档全部 utf8=OK）。
  - `INT.` 根因：5×7 `g_font` 只有大写 A-Z，`fb_ascii()` 强制 `ch -= 32` 把 `int.` 转大写。修复：补 26 个真实小写 5×7 字形 + `< > [ ]`，去掉强转大写；顺带单词大字与音标 ASCII 也恢复真实大小写（`hello` 而非 `HELLO`），`<非正式>` `<英，旧>` 完整显示。
  - 回归：P5 15/15 仍全通过，截图 `screenshots/T5.12-word-card.png` 已更新。

### 3.5 结果卡 UI（stub 自绘）

复用现有 `ui_card()` + 矢量图标引擎，在 dashboard 上层叠「查词结果卡」（类似 WiFi 弹窗的覆盖层）：
- 顶部：单词大字（ASCII 字库现有 5×7 放大）
- 中部两行：`美 [həˈloʊ]` / `英 [həˈləʊ]`（音标按 3.4 方案）
- 底部两个触摸按钮：`🔊 美音` / `🔊 英音`（点击重复播放，不关闭卡片）
- 右上角返回/超时自动关闭（沿用弹窗机制）

### 3.6 发音播放与缓存

- 播放：设备原生 `libmusic_player_api`（§2.4），stub 进程内 dlopen 复用 sair 封装（待 P2 实测）；或经 sair `api_server` 中转（避免与 sair TTS 抢单例服务）。
- 缓存：`/var/upgrade/tts_cache/`（持久分区），按 `<word>_us.mp3` / `<word>_uk.mp3` 命名，上限 20 个文件（约 200KB），超限删最旧。
- 重复播放：每次点按钮重新 `mp_open` → `mp_set_file` → `mp_play`（或复用 handle 只 `mp_play`），实现"点击重复听"。

### 3.7 技术风险与对策
| 风险 | 对策 |
|---|---|
| ~~MP3 解码链路未验证~~ | ✅ 已验证：设备原生可播有道 MP3（§2.4）；剩余：stub 内 dlopen 待实测、music_player 长跑僵死需重试/降级 |
| **ASR 文本通道缺失** | sair 侧新增 `word` 事件写 fx_event，需跨二进制改 sair+stub（主要工作量） |
| **IPA 音标字库缺失** | 方案 A 矢量 IPA 字形（推荐）或 B 扩字库，见 3.4 |
| 有道 jsonapi 变更/限流 | 缓存常见词结果；失败降级到 suggest 接口（有释义无音标） |
| 网络请求阻塞 ui_thread | 全部走 pthread + 状态文件，200ms 轮询 |
| `/var/upgrade` 空间紧张 | 缓存上限 20 个 MP3（约 200KB），超限删最旧 |
| 单例 music_player 冲突 | 查词发音与 sair TTS/提示音错峰，或统一经 sair 播放队列 |

### 3.8 分阶段 TODO
- [x] **T5.12-P1（调研完成）**：设备播放器 + 有道数据接口验证 —— 结论：原生 `libmusic_player_api` 可播有道美/英音 MP3；jsonapi 返回音标+发音参数（§2.4/3.3）
- [x] **T5.12-P2（已实施，1.5.10）**：sair 侧 `extract_pronounce_word()`（main.c）+ `fx_event_notify_word()`（api_server.c）写 `word <ts> <word>`；stub 侧 `fx_event_poll()` `word` 分支解析。意图识别单测 10/10；**用户口播「hello 怎么发音」真机端到端验证通过**（sair `查词意图命中: word='hello' (stt='hello,怎么发音？')` → stub `word lookup requested` 同秒到达）
- [x] **T5.12-P3（已实施，1.6.0）**：有道 jsonapi 异步查询（detached pthread + `wget`，解析 usphone/ukphone/usspeech/ukspeech，状态文件 `.word_state`）+ 结果卡 UI（单词大字/美英音标/两按钮/关闭/30s 超时）
- [x] **T5.12-P4（已实施，1.6.1/1.6.2）**：方案 A 矢量 IPA 字形（24 个 5×7 字形，UTF-8 解码，复用 `fb_ascii_glyph`）；stub 内 dlopen `libmusic_player_api.so` 播放美/英音 MP3，缓存 `/var/upgrade/tts_cache/`（限 20 个），停滞判定播完。**真机验证**：`hello` 查询得 `us=həˈloʊ / uk=həˈləʊ`；点美音/英音各播 3s 完成；重复点美音再次起播；截图 `screenshots/T5.12-word-card.png`
- [x] **T5.12-P5（已实施，1.6.3）**：回归 15/15 全通过——
  - 多词查询 6 个：`hello` / `serendipity` / `ubiquitous` / `pronunciation` / `work` / `the`，均 1s 内 OK 且音标正确（含 `ˌ` 次重音、`(ə)n` 括号、`ð` 等符号）
  - 降级：不存在词 `zzzzqqqqxxyy` → `state=FAIL`，显示「未查到音标」不崩溃
  - 交叉回归：wake fx、长按 HOME 进设置、WiFi 子页打开、查词卡优先于 WiFi 子页（互斥无冲突）
  - 长稳 20 次查词卡开关：RSS 1984→1984 kB 零增长、crash 0
  - 缓存 2 个文件≤20、空间 48%（5.2M 可用）
  - 补 4 个音标标点字形 `() ; ,`（1.6.3），避免长音标括号/分号被跳过
- [x] **T5.12-P6（1.7.0–1.7.2）**：引入 24px 独立 IPA 字库 `ipa_24.bin`（12.8KB / 160 字形，Arial Unicode 生成）、查词卡 UI 五层改版（释义+喇叭按钮+语音提示）、设置中心顶栏「查单词」入口；修复 `INT`/`??` 乱码（UTF-8 边界截断 + 补 26 个小写字形与 `< >`）
- [x] **T5.12-P7（1.8.0–1.8.3，入口收敛与字幕字库）**：
  - **用户反馈**：语音问词入口与语音助手 TTS 并发打架；字幕英文单词过大且偶尔乱码
  - **字幕根因**：设备只有 16px 主字库（无 ASCII），`SUB_PX_DEFAULT=42` 回退后中文画 16px、英文走 5×7 放大 6 倍（30×42px 马赛克）→ 中英字号差 2.6 倍且锯齿严重
  - **修复**：`gen_gbfont.py` 生成 24px GB2312+ASCII 混排字库 `gb2312_24.bin`（603KB / 7540 字形），部署 `/var/upgrade/background/`；字幕独立加载 `g_subf_*`（主字库仍固定 16px 给 18/20px UI 用，避免溢出）；`SUB_PX_DEFAULT 42→24`，`sub_char_w`/`sub_draw_cp` 按墨宽推进同字号渲染；字幕区下移至 y=378..470
  - **dashboard 独立入口**：四卡下方居中「查单词」应用图标（`IC_WORD` 矢量 A+声波，青色描边圆角底座 + 标签），点击进入查词卡；纯状态四卡与长按 HOME 设置入口保持不变
  - **交互冲突消除**：sair `main.c` stt 分支停用 `extract_pronounce_word()` 自动触发，查词不再混入语音助手对话；`fx_event word` 自动化通道保留
  - **换词软键盘**：结果卡顶栏加「换词」按钮 → QWERTY 输入页（复用 `g_kb_key_*` 热区，2x 键帽、大小写切换、Del/Clr/Space/查询/返回），支持查任意英文单词
  - **调试入口**：`fx_event sub_test <ts> <UTF-8 文本>` 注入字幕，便于回归中英混排
  - **验证**：dashboard 图标点击→结果卡→换词→输入 `word`→查询得 `us=wɜːrd / uk=wɜːd`；`sub_test` 注入中英混排字幕抓帧确认同高无乱码；P5 回归 15/15 全通过；设备 1.8.3 / crash 0 / 空间 61%

---

- [x] **T5.12-P8（1.9.0/1.9.1，语音查词结合语音助手）**：
  - **用户诉求**：只靠键盘查词不便，希望语音输入「你好」后由应用拼接问题、借语音助手拿到发音并显示；也支持「你好，用英语怎么说？」等问句
  - **sair 侧**：`api_server.c` 新增 `fx_event_notify_word_text()` 写 `word_text <ts> <UTF-8 文本>`；`main.c` 新增 `/tmp/fx_word_mode` 模式开关 + `extract_word_query()`（UTF-8 标点过滤/语气词剥离/问句关键词提取，单测 9/9）；`on_proto_json` 在查词模式或问句命中时抑制本轮 `llm`/`tts` 消息并置 `ignore_tts_audio=1`，避免语音助手 TTS 与查词卡并发
  - **stub 侧**：结果卡顶栏加「语音」按钮 → 语音等待态（麦克风图标 +「请说出要查的内容 / 例如：你好」，60s 超时）；`fx_event word_text` 分支异步调有道 `suggest`（中文→首个英文释义，如「你好」→`hello; hi`→`hello`）+ `jsonapi` 拿音标/释义/美英音；结果卡显示「语音输入: 你好 -> hello」
  - **取舍**：翻译走有道 `suggest` 结构化接口而非 LLM 自由回答，避免回答格式不稳定；语音助手负责 ASR 识别与模式隔离
  - **验证**：`word_text 你好` → 0.8s 内 `word translated zh='你好' -> en='hello'` → `us=həˈloʊ / uk=həˈləʊ`；模式文件自动清零；P5 回归 15/15 通过；设备 1.9.1 / crash 0 / 空间 61%

- [x] **T5.12-P9（1.9.2/1.9.3，会话收尾 + 热区扩大）**：
  - **用户反馈**：顶部触摸唤醒语音助手查词后，查询完助手仍在继续互动；屏幕上独立应用/功能触摸区太小，要点多次才碰巧命中
  - **会话收尾**：sair `on_proto_json` 查词命中时立即 `protocol_handler_send_abort(&app->proto, "word_query_done")` + `app->pending_stop_request=1`，主循环收敛到 `kStateCleaning`→`kStateIdle`，彻底结束云端 listening 与本地会话
  - **热区系统性扩大**（视觉与热区同步放大）：
    - dashboard 查词图标底座 56→68，热区 234×68→300×80
    - 查词卡顶栏 64→76px：「语音」96×42→112×56、「换词」94×42→104×56、「X」52×42→60×56
    - 设置中心顶栏 64→76px：「查单词」184×44→206×56、隐形返回 48×48→140×76；± 按钮 52×44→64×56
    - 输入页/WiFi 子页键盘键帽 62×44→68×52（输入页），热区各外扩 3px（键间 gap=6 刚好接壤）
    - 顺手修掉设置中心主题卡副标题 `·` 显示 `?` → ASCII `-`
  - **验证**：边缘偏移点击（dashboard 图标 (270,305)、语音 (465,50)、关闭 (748,100)）全部一次命中；输入页偏移点 W 键生效；P5 回归 15/15；设备 1.9.3 / crash 0 / 空间 61%
  - **1.9.4 入口收敛**：按用户要求移除设置中心顶栏「查单词」入口（按钮绘制/热区/分发全删），dashboard 图标成为唯一屏幕入口；点击原位置不再触发查词，P5 回归 15/15

## 4. 交付状态

T5.12 全部完成（P1–P9），设备 1.9.5 / sair 4.1.6-dev.244。截图归档于 `docs/screenshots/T5.12-*.png`：
- `T5.12-dashboard-word-icon.png`：dashboard 独立查词应用图标
- `T5.12-subtitle-mixed-font.png`：24px 中英混排字幕
- `T5.12-word-card.png`：查词结果卡（单词/释义/音标/换词/美英音按钮）
- `T5.12-word-input.png`：换词软键盘输入页
- `T5.12-voice-word-wait.png` / `T5.12-voice-word-result.png`：语音查词等待态 / 中文「你好」→ `hello` 结果卡
- `T5.12-settings-hotspots.png`：扩大热区后的设置中心（1.9.4 已移除查词入口，仅留标题）

---

## §T5.24 音标按词典惯例用 [] 围起（2.3.32）

**需求**：用户指出音标应以 `[...]` 围起，更符合词典排版习惯。

**改动**：`ipa_24.bin`（GBF2 24px，160 字形）已覆盖 ASCII 0x20–0x7E，包含 `[` `]`，无需扩字库。`word_card_draw()` 新增 `word_wrap_ipa()`：对 `g_word_us` / `g_word_uk` 剥离首尾已有方括号与空格后统一输出 `[%s]`，空音标不绘制（避免出现裸 `[]`），再交给 `fb_ipa_text()` 用 24px 印刷体渲染。

**验收（设备 2.3.32）**：`/tmp/fx_event "word <ts> hello"` 触发查词，日志 `word query ok word=hello us=həˈloʊ uk=həˈləʊ`；抓帧 `docs/screenshots/T5.24-word-ipa-brackets-light.png` 确认显示 `[həˈloʊ]` 与 `[həˈləʊ]`，方括号与 IPA 字形同族、无乱码与重叠。CI 51312205071，静态 17 PASS / 0 FAIL；crash 0，空间 97%（258.5KB 可用）。

---

## §T5.25 IPA 方括号底边裁切修正（2.3.33）

**现象**：T5.24 上线后用户指出 `[]` 视角上下坠、下面一点像被遮挡。放大真机抓帧并实测 `ipa_24.bin` 位图边界确认：`[` `]` 墨迹 `y=5..23`，而字母 `h/l` 为 `y=5..21`、`ə/o/ʊ` 为 `y=10..21`；Arial Unicode 方括号在 `anchor="mm"` 下墨心比锚点低 3.5px，真实 22px 字形底部被 24px 画布裁掉 2px（底边贴死 y=23）。

**改动**：`device/launcher-stub/gen_ipafont.py` 对 `[` `]` 单独 `dy=-3`，重新生成 `ipa_24.bin`（12824 B / 160 字形，md5 `50399ceb`），同步部署至 `/var/upgrade/background/ipa_24.bin`。修正后方括号完整 22px 落在 `y=2..23`，相对字母顶(5)/底(21)上下各伸出 3px/2px，对称且无裁切。

**验收（设备 2.3.33）**：抓帧 `docs/screenshots/T5.25-word-ipa-brackets-fixed.png` 确认 `[həˈloʊ]` / `[həˈləʊ]` 上下横勾完整、与 IPA 字母基线一致；CI 51314000220，静态 17 PASS / 0 FAIL；crash 0。
