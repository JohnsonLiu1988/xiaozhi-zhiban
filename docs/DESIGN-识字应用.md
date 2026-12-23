# 识字应用（T5.5）：资产解析与落地设计

> 日期：2026-12-23　｜　触发：用户「请更新相关的 todo 文档，然后开始着手识字应用吧」
> 状态：**✅ 已完成（2.1.1）**——stub 自绘识字应用，复用 `glyphs.bin` 303 汉字 + 带声调拼音；`strokes.bin` 同源轮廓灰底稿 + 红色笔顺完全覆盖、动态/单步（含单步循环）；`lit_audio.bin` 拼音自然拼读/整字双模式发音；dashboard 与查单词并排入口，真机验收通过

---

## 1. 设备资产调研结论

设备识字资产齐全（原厂「娱乐→识字」槽位）：

| 文件 | 大小 | 说明 |
|---|---|---|
| `/var/upgrade/data/glyphs.bin` | 1,609,678 B | **核心字形数据**：303 个常用汉字，200×200 字形 + 拼音位图 |
| `/var/upgrade/litic.so` | 9,028 B | ARM ET_DYN 共享库，需 applib 加载；`/lib/ld-uClibc.so.0 litic.so` 明确报 `Standalone execution is not enabled`，直接 exec 段错误 |
| `/var/upgrade/litic_dbg` | 11,704 B | ARM ET_EXEC 静态可执行，能加载 303 字并绘制一帧（`pin draw`），但约 0.5s 后 `idle exit` 且**退出时 Segmentation fault** |
| `/var/upgrade/apps/amuse/amuse.desktop` | 643 B | `Exec=amuse`，`Name[zh_CN]=识字` |
| `/var/upgrade/litic_install.sh` | — | 原厂通过 bind mount 把 `litic.so` 覆盖到 `/usr/lib/amuse.so` |

**原厂链路不可用（已实测）**：
- `setting.so` 同源的 applib 框架已失效（`applib_init errno=17`）；
- `litic.so` 禁用独立运行；
- `litic_dbg` 退出段错误，若 dlopen 进 stub 进程会直接带崩 launcher，fork 子进程隔离也不能解决 0.5s idle exit 与 fb0/event2 竞争。

**决定性发现：`glyphs.bin` 格式完全解析，可绕开所有二进制黑盒直接自绘。**

---

## 2. `glyphs.bin`（CTIL）格式规范

文件头 20 字节：`"CTIL"` + `version=1` + `count=303` + `w=200` + `h=200`（均为小端 uint32）。

索引表自偏移 20 起，303 项 × 24 B：

| 偏移 | 类型 | 含义 |
|---|---|---|
| +0 | uint32 | 字形位图起点 `glyph_off` |
| +4 | uint32 | 字形位图终点 `end_off`（`end_off - glyph_off = 5000 = 200×200/8`） |
| +8 | uint16 | 拼音位图宽 `pw` |
| +10 | uint16 | 拼音位图高 `ph` |
| +12 | char[8] | UTF-8 汉字（如 `天` `地` `人` `你`） |
| +20 | uint32 | 保留 0 |

**拼音位图**紧跟在字形位图之后（到下一个字形的 `glyph_off`），大小 `psize = ceil(pw/8) × ph`，1bit 位图，MSB 优先：

```
字 i:  [glyph_off, end_off)            200×200 1bit 汉字字形
       [end_off, next_glyph_off)       pw×ph 1bit 拼音（含声调）
```

303 字按最常用顺序排列：天地人你我他一二……

本地渲染验证：汉字 200×200 楷体笔画清晰；拼音 `tiān dì rén nǐ` 带声调完整可辨。

---

## 3. 落地方案（stub 自绘）

### 3.1 入口
- dashboard 查单词图标旁增加「识字」应用图标（两个应用图标并排居中，风格一致），点击进入识字页
- 遵守既有约定：dashboard 四状态卡纯展示，设置中心唯一入口仍为长按 HOME

### 3.2 识字页 UI（800×480）
- 顶栏 76px：「识字」标题 + 序号 `N / 303` + 右上角 X 关闭
- 中央大字卡：200×200 汉字字形原尺寸居中（深墨色，浅色主题自适应），下方拼音位图（青色强调）
- 底部三个大按钮：「上一个」「下一个」「返回」，触摸热区整框外扩
- 汉字下方显示对应 UTF-8 汉字小字（16px 主字库）

### 3.3 实现要点
- `mmap("/var/upgrade/data/glyphs.bin")` 只读加载，二分/顺序查索引表
- 1bit 位图绘制：`fb_px(x + col, y + row, color)`，200×200 与 pw×ph 均整数遍历，无需缩放
- 读文件时注意 `GBF2` 主字库不受影响；`glyphs.bin` 1.6MB 由 mmap 按需分页，不占常驻堆
- 状态变量：`g_lit_active`、`g_lit_idx`、`g_lit_close_*`、`g_lit_prev_*`、`g_lit_next_*` 热区

### 3.4 取舍
- **不朗读**：有道 dictvoice 不支持中文单字（实测返回 0 字节）；后续如需要可接设备云端 TTS
- **不引入 litic.so / litic_dbg**：applib 失效 + 退出段错误，自绘更稳且 UI 与现有风格统一

---

## 4. TODO

- [x] **T5.5-P1（2.0.0）**：dashboard 添加「识字」应用图标（田字格 `IC_HANZI` + 标签，与查单词并排居中）+ 外扩热区
- [x] **T5.5-P2（2.0.0）**：`lit_load()` mmap `glyphs.bin`，解析 CTIL 索引表与 200×200 汉字 / pw×ph 拼音 1bit 位图，`lit_bitmap_draw()` 直绘 framebuffer
- [x] **T5.5-P3（2.0.0/2.0.1）**：识字页 UI（顶栏+序号+大字卡+拼音+上下翻页/关闭大按钮），覆盖层互斥与 `wifi_dlg_tick` 守卫
- [x] **T5.5-P4（2.0.1）**：CI 编译部署、真机抓帧与 P5 回归 15/15
- [x] **T5.5-P5（2.1.0）**：`strokes.bin` 红色笔顺动态/单步显示（田字格 + 灰色楷体底稿 + 红色逐笔中心线）
- [x] **T5.5-P6（2.1.0）**：`lit_audio.bin` 拼音自然拼读（声母呼读音 → 带调韵母 → 整字）与整字标准读音双模式
- [x] **T5.5-P7（2.1.0）**：CI 资产上传、真机抓帧/发音日志与交叉回归
- [x] **T5.5-P8（2.1.1）**：单步笔顺写完整字后自动从头循环；灰底稿改同源笔画轮廓、红色完成笔轮廓填充，实现 100% 覆盖原字

---

## 5. 笔顺与拼音自然拼读扩展（2.1.0，2026-12-23）

> 用户需求：① 动态 + 单步显示笔顺（红色笔顺）；② 支持类似英语自然拼读的发音。
> 方案经确认：**灰底稿 + 红色逐笔**、**拼读 + 整字双模式**。

### 5.1 设备端能力核查
- 设备 `/usr/local/resource/amuse/` 与 `litic.so/litic_dbg` 均**无笔顺数据**，`glyphs.bin` 仅含 200×200 静态楷体 + 拼音位图；
- 设备在线中文 TTS 不可用（有道 `dictvoice` 中文单字 HTTP 500，HTTPS 端点缺 `openssl`）；
- 结论：笔顺数据与拼读音频均**离线预生成**，部署为 `/var/upgrade/data/` 下两个只读 mmap 资产，设备端不依赖网络。

### 5.2 资产格式

| 文件 | 大小 | 来源 / 生成脚本 | 格式 |
|---|---|---|---|
| `strokes.bin` | 267,126 B | `scripts/gen_lit_strokes.py`（hanzi-writer-data@2.0 `strokes` 轮廓 + `medians` 中心线，303/303 全覆盖） | `CTIS` 24B 头 + 303×12B 索引 + 2004 笔「轮廓+中心线」点列 + 303×32B 拼音映射 |
| `lit_audio.bin` | 3,010,264 B | `scripts/gen_lit_audio.py`（pypinyin + edge-tts `zh-CN-XiaoxiaoNeural`，423 条 MP3） | `CTIA` 16B 头 + 423×24B 索引（`<off><len><key[16]>`）+ 连续 MP3 |

- **CTIS 笔顺**：每笔先存轮廓闭合多边形 `uint8 no + uint8 ox[no] + uint8 oy[no]`，再存中心线 `uint8 nm + uint8 mx[nm] + uint8 my[nm]`。源坐标 0..1024 原点左下、y 向上 → 翻转 y 后量化到 0..255；绘制时 `x = ox + q*200/255`。**灰底稿与各笔红色完成态均用同一轮廓扫描线填充**，因此红色笔顺写完后 100% 覆盖灰底稿，且笔画形状标准、不糊不溢出（早期试过 5/9/11px 中心粗刷，因 `glyphs.bin` 楷体与手写中心线存在横画斜度差，始终盖不住灰底稿）。拼音映射 32B/字：`hanzi[8] + initial[8] + final_tone[8] + final_plain[8]`（带调用于音频 key，无调用于 5×7 ASCII 显示）。
- **CTIA 音频 key**：23 个声母呼读音（b→「玻」、t→「特」…）、303 字实际用到的带调韵母、299 个去重整字；Edge TTS 对裸带调 i/u/ü 单韵母补隔音 y/w（如 `ì`→`yì`），保证读音准确。
- 生成脚本共用 `scripts/lit_pinyin.py` 的拆分逻辑：整体认读音节（zhi/chi/shi/ri/zi/ci/si/yi/wu/yu/...）不拆，直接播整字。

### 5.3 设备端实现
- **笔顺绘制**：`lit_stroke_load()` mmap CTIS；田字格虚线十字 + `lit_outline_base_draw()` 同源轮廓灰色底稿 + `lit_stroke_draw()` 红色（`0xF800`）；已完成笔用 `lit_poly_fill()` 轮廓填充（完全覆盖灰底稿），当前笔用 9×9 方刷沿中心线渐进书写，完成后切换轮廓填充；
  - 「动态笔顺」：280ms/笔，点击即从头播放，播完保持全红；
  - 「单步」：220ms 渐进绘制下一笔，**写完整字后再点自动重置到第 1 笔循环**；
  - 识字页主循环节拍 200ms→80ms（12.5fps），`g_lit_dirty` 驱动重绘，退出后恢复 200ms。
- **发音**：`lit_play_thread()` 一次 `dlopen("libmusic_player_api.so")`，按 `|` 分隔的 key 列表把 MP3 片段写到 `/tmp/lit_seg.mp3` 顺序播放（停滞判定播完 + 120ms 间隔）：
  - 「拼读」：`t|iān|天` = 声母呼读音「特」→ 带调韵母「iān」→ 整字「天」；
  - 「整字」：`天` = 只播标准整字读音。
- **UI（800×480）**：顶栏 76px；中央卡 680×270 左侧田字格 200×200 + 下方带调拼音位图，右侧序号、`t + ian` 拆分、笔画进度、状态提示；底部两行 6 按钮（上一个/下一个/动态笔顺 · 单步/拼读/整字），热区整框外扩 4px。
- **健壮性**：`g_lit_abort_play` 关闭页面即中断播放；`fx_event_poll()` 异常时间戳不再毒化 `g_fx_last_ts`。

### 5.4 验收结果（设备 2.1.0 / 2.1.1）

| 项目 | 结果 |
|---|---|
| 打开识字页 | ✅ `lit font loaded chars=303` / 2.1.1 `lit strokes loaded chars=303 size=267126` / `lit audio loaded entries=423 size=3010264` |
| 动态笔顺 | ✅ `lit stroke auto start idx=0 total=4` → 中间帧红色第 1 笔渐进 → `lit stroke auto done idx=0`；2.1.1 抓帧红色「天」100% 覆盖灰底稿，无灰色残留 |
| 单步笔顺 + 循环 | ✅ 2.1.1 连续 6 次点击 `stroke=1/4 → 2/4 → 3/4 → 4/4 → 1/4 → 2/4`，写完整字后自动从头循环；中间帧前 2 笔红色轮廓填充、后 2 笔灰色底稿对齐精准 |
| 拼音拼读 | ✅ `lit speak mode=phonics seq=t\|iān\|天` → 三段依次 `lit play seg=t / iān / 天` → `lit play done` |
| 整字发音 | ✅ `lit speak mode=word seq=天` → `lit play seg=天` |
| 关闭与残留 | ✅ `lit app close (close)` 后当前段播完自动退出，无残留进程/临时文件 |
| 交叉回归 | ✅ wake fx / word / settings / wifi_setup 事件与识字页覆盖层互斥正常；crash 0、`.b_boot_crash_count=0`；`/var/upgrade` 85%（1.5M 可用） |

截图：`docs/screenshots/T5.5-lit-stroke-part.png`、`T5.5-lit-stroke-full.png`、`T5.5-lit-stroke-v2.png`、`T5.5-lit-stroke-cover.png`（2.1.1 完全覆盖）、`T5.5-lit-stroke-step-loop.png`（单步循环中间帧）。

**已知限制**：多音字采用 pypinyin 默认读音（与 ASCII 拼音位图可能存在个别差异，可在 `scripts/lit_pinyin.py` 单字修正）；暂未播报「横/竖/撇/捺」笔画名称。

---

## 6. 验收结果（设备 2.0.1）

| 项目 | 结果 |
|---|---|
| 真机点「识字」图标 | ✅ `lit font loaded chars=303 size=1609678`，显示 `1 / 303 天` + `tiān`（200×200 楷体 + 带声调拼音） |
| 翻页 | ✅「下一个」→ `2 / 303 地` + `dì`，「上一个」回退正常；第 1 字点上一个不越界 |
| 关闭 | ✅ 右上角 X 返回 dashboard |
| 主题 | ✅ 石墨/纸白下深墨字形 + 青色拼音对比度均清晰 |
| 覆盖层互斥 | ✅ 识字页接管 `g_native_dialog_active`，`wifi_dlg_tick` 加守卫，不与长按 HOME/WiFi 并发 |
| 回归 | ✅ P5 15/15，crash 0，空间 61% |

截图：`docs/screenshots/T5.5-dashboard-lit-icon.png`、`T5.5-lit-tian.png`、`T5.5-lit-paper.png`。

---

## 7. 字库列表与拼音搜索（T5.18，2.3.19–2.3.21）

**需求**：在识字应用内提供 303 字字库的列表展示与搜索功能，方便按拼音快速定位任意汉字进入笔顺/拼读学习。

### 7.1 三态结构
在 `g_lit_active` 内新增子态 `g_lit_lib`：`0=单字笔顺页`（原功能不变）、`1=字库列表页`、`2=拼音搜索输入页`。短按 HOME 在任一子态均直接关闭回 dashboard；无自动超时退出。

- **入口**：单字笔顺页顶栏右侧「字库」按钮（热区 x=656..774, y=6..70）。
- **列表页**：顶栏「搜索 / 返回」，搜索状态行（显示当前拼音与命中数 + 「清空」），12 列 × 5 行 = 60 字/页网格（24px 汉字点阵 + 12px 无调拼音，当前字浅青高亮），底部「上一页 / 第 n/m 页 共 N 字 / 下一页」。点任意格即 `g_lit_idx = g_lit_match[...]` 并 `lit_reset_strokes()` 回单字笔顺页。
- **搜索页**：复用查词输入页的 QWERTY 三行键位与 `g_kb_key_*` 热区数组；功能键「删除 / 清空 / 搜索 / 返回」。输入小写拼音时实时 `lit_query_rebuild()` 更新命中数；`strokes.bin` 的 `initial + final_plain` 拼接无调全拼，匹配规则为前缀优先、包含兜底（如 `tian` → 天、田；`yi` → 一、以、衣…）。
- **字库与配色**：`SMALL_CP` 补「库列表搜索清空第共匹找页」共 9 字；列表/搜索页复用 `overlay_bg_init(OVERLAY_BG_LIT)`、`overlay_topbar`、`settings_card`、`overlay_btn` 与 `g_pal`，light/dark 两档自动适配。

### 7.2 顺带修复的数据缺陷
- `gen_lit_strokes.py` 原对整体认读字（一/四/五/十/字/词/语/音…）把 `ini/fin/fin_plain` 全留空，导致列表拼音空白、搜索不到这些字；现补写 `plain_all`（如 `yi/si/wu/shi/zi/ci/yu/yin`），拼读音频仍只播整字（单字页改 `if (ini[0] && plain[0])` 才显示「声母 + 韵母」，否则显示「整体认读」）。
- 修正 `ov_field()` 与列表选中格误写的 RGB565 值 `0xE8F4`（实为品红）→ `0xEFBF` / `0xE7BF`（浅青白），同步惠及 light 档 WiFi 输入字段。

### 7.3 验收（设备 2.3.21）
- 真机日志：`lit library open query= hits=303` → `lit search open` → `lit search submit q=tian hits=2` → `lit pick from lib idx=26 hanzi=田 query=tian` → `lit app close (home)`；初始 27/303「田」笔顺页显示 `笔画 0 / 5`、`tián`、`t + ian`。
- 翻页、清空、删除键与 light/dark 两档均抓帧确认；CI 51286422649 / 51287591045 / 51288874666，静态验证 17 PASS / 0 FAIL；crash 0、`.b_boot_crash_count=0`，空间 96%（399KB 可用）。
- 截图：`T5.18-lib-light.png`、`T5.18-search.png`、`T5.18-search-hit.png`、`T5.18-pick-tian.png`、`T5.18-lib-dark.png`。
