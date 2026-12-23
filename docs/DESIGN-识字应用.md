# 识字应用（T5.5）：资产解析与落地设计

> 日期：2026-12-23　｜　触发：用户「请更新相关的 todo 文档，然后开始着手识字应用吧」
> 状态：**✅ 已完成（2.0.1）**——stub 自绘识字应用，复用 `glyphs.bin` 303 汉字 + 带声调拼音；dashboard 与查单词并排入口，真机验收通过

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

---

## 5. 验收结果（设备 2.0.1）

| 项目 | 结果 |
|---|---|
| 真机点「识字」图标 | ✅ `lit font loaded chars=303 size=1609678`，显示 `1 / 303 天` + `tiān`（200×200 楷体 + 带声调拼音） |
| 翻页 | ✅「下一个」→ `2 / 303 地` + `dì`，「上一个」回退正常；第 1 字点上一个不越界 |
| 关闭 | ✅ 右上角 X 返回 dashboard |
| 主题 | ✅ 石墨/纸白下深墨字形 + 青色拼音对比度均清晰 |
| 覆盖层互斥 | ✅ 识字页接管 `g_native_dialog_active`，`wifi_dlg_tick` 加守卫，不与长按 HOME/WiFi 并发 |
| 回归 | ✅ P5 15/15，crash 0，空间 61% |

截图：`docs/screenshots/T5.5-dashboard-lit-icon.png`、`T5.5-lit-tian.png`、`T5.5-lit-paper.png`。
