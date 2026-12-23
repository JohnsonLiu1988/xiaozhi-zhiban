# 设备 /var/upgrade 清理记录（2026-12-23）

> 目的：为设置页 / WiFi / 识字 / 查单词四页专属背景腾出空间。**先全量备份到本地，再按明确路径删除**，清理后 reboot 与功能回归通过。

## 1. 背景

- 部署 2.3.11 后 `/var/upgrade`（9.8M vfat）仅剩 **246.5KB（98%）**，放不下任何新的全屏 16bit BMP（750KB/张）。
- 扫描确认大量历史日志、可重建缓存、失效原厂资源与诊断残留，可安全清理约 1MB。

## 2. 备份（删除前必做）

```bash
cd /Users/johnson/Documents/zhiban/xiaozhi-zhiban
BK=.workbuddy/backup/var_upgrade_20261223
mkdir -p "$BK/apps" "$BK/probe" "$BK/tts_cache"
adb pull /var/upgrade/apps "$BK/"
adb pull /var/upgrade/probe "$BK/"
adb pull /var/upgrade/tts_cache "$BK/"
adb pull /var/upgrade/xiaozhi.log "$BK/xiaozhi.log"
adb pull /var/upgrade/launcher_stub.log.old "$BK/launcher_stub.log.old"
adb pull /var/upgrade/charge_log.csv "$BK/charge_log.csv"
```

- 备份结果：**1.0MB**（`apps/` 7 文件、`probe/` 9 文件、`tts_cache/` 10 文件 + 3 日志）。

## 3. 清理清单

| 项 | 大小 | 原因 |
|---|---|---|
| `apps/amuse/`（含 `amuse.res` 371KB） | 386KB | 原厂娱乐资源；applib 已 `errno=17` 失效、`litic.so` 禁用独立运行，已由 stub 自绘替代 |
| `xiaozhi.log` | 323KB | sair 运行日志，可重建 |
| `tts_cache/`（10 个查词 MP3） | 123KB | 查词音频缓存，联网查询时自动重建 |
| `launcher_stub.log.old` | 65KB | 旧 stub 日志 |
| `probe/`（c1–c8.so、probe） | 55KB | 早期诊断残留 |
| `charge_log.csv` | 23KB | 充电日志 |

删除命令（BusyBox `find` 不支持 `-delete`，用 `-exec`）：

```sh
find /var/upgrade/apps /var/upgrade/probe /var/upgrade/tts_cache -type f -exec rm -f {} \;
rm -f /var/upgrade/xiaozhi.log /var/upgrade/launcher_stub.log.old /var/upgrade/charge_log.csv
```

## 4. 保留清单（勿删）

- **核心二进制**：`launcher_new`、`sair/`、`manager`、`manager_patched`、`resp`、`boot_watchdog.sh`、`watchdog_guard.sh`、`hide_apps.sh`
- **核心数据**：`data/lit_audio.bin`（2.9MB 拼读音频）、`data/glyphs.bin`（1.5MB 303 汉字字形）、`data/strokes.bin`（261KB 笔顺）、`gb2312_16.bin`、`background/gb2312_24.bin`、`background/ipa_24.bin`
- **背景**：`background/bg.bmp`、`bg_dark.bmp` 与 2.3.13 起的 4 张专属背景
- **诊断 ELF**：`xwplug-*`（用途未确认，保留）、`use_limit_exhausted.mp3`、`litic.so`、`apps/amuse/amuse.so`

## 5. 结果

- 空间：**246.5KB（98%）→ 893.5KB（91%）**，净释放 647KB。
- 随后部署 4 张专属背景（188+188+120+120 = 616KB）与 2.3.14，当前剩余 **546.5KB（95%）**；crash 0、`.b_boot_crash_count=0`。
