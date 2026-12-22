# 设备 /var/upgrade 清理记录（2026-12-22）

> 目的：腾出 9.8M 小分区的空间（1MB 渐变背景 BMP 部署后占用达 87%）。**先全量备份到本地，再删除**，清理后 reboot 验证通过。

## 1. 背景

- 设备 `/var/upgrade` 是 `/dev/nand0p5` vfat 分区，总容量仅 **9.8M**。
- 部署 1.4.4 的渐变背景（`/var/upgrade/background/bg.bmp`，1.1MB）后占用 **87%**（8.5M 用 / 1.3M 可用），空间紧张。
- 分区内积累了多轮调试的临时文件、旧备份、重复资源，需要清理。

## 2. 备份（删除前必做）

```bash
mkdir -p backup/device-upgrade-20261222
adb pull /var/upgrade backup/device-upgrade-20261222/
```

- 结果：**81 个文件、8.7MB** 拉取成功。
- 关键文件核对：`launcher_new`(55356) / `sair`(973532) / `manager`(1931) / `background/bg.bmp`(1152054) / `background/theme.txt`(15) / `data/glyphs.bin`(1609678) 均在。

## 3. 删除前确认

```bash
mount | grep cardbg        # 无 bind，确认旧资源目录不再被挂载
ls -l /proc/$(pidof launcher)/fd | grep fb.raw   # 无进程占用
```

## 4. 清理清单

| 项 | 大小 | 原因 |
|---|---|---|
| `.fb.raw` | 1.5MB | 抓帧调试留下的临时帧缓冲文件 |
| `cardbg/` | 1.1MB | 旧 bind mount 资源目录，主题/背景已迁到 `background/`，完全重复 |
| `sair.bak-t58` | 680KB | 旧 sair 备份（t58 版本） |
| `launcher_new.bak` / `launcher_new.bak-t58` | 64KB | 旧 launcher 备份 |
| `launcher_stub.log.old` / `xwebd.log` / `litic.log` | ~220KB | 历史日志 |

删除命令（在 `adb shell` 内）：

```sh
rm -f /var/upgrade/.fb.raw
rm -rf /var/upgrade/cardbg
rm -f /var/upgrade/sair.bak-t58
rm -f /var/upgrade/launcher_new.bak /var/upgrade/launcher_new.bak-t58
rm -f /var/upgrade/launcher_stub.log.old /var/upgrade/xwebd.log /var/upgrade/litic.log
```

## 5. 保留清单（勿删）

- **运行二进制**：`launcher_new`（当前 1.4.4）、`sair`、`manager`、`resp`、`msg_server` 相关
- **配置/资源**：`background/`（bg.bmp + theme.txt + saver/）、`data/glyphs.bin`（字库 1.6M）、`gb2312_16.bin`
- **`apps/`、`probe/`**：应用与探测 so
- **当前日志**：`launcher_stub.log`、`xiaozhi.log`、`health_stub.log`、`manager_wrapper.log`（排查用，可后续单独轮转）
- **工作/状态文件**：`.launcher_version`、`.b_boot_*`、`.wifi_cfg_bak`、`.wifi_ctl_state` 等

## 6. 前后对比

| 指标 | 清理前 | 清理后 |
|---|---|---|
| 已用 | 8.5M | 5.1M |
| 可用 | 1.3M | 4.8M |
| 占比 | 87% | 52% |
| 腾出 | — | **3.4M** |

## 7. 重启验证（2026-12-22 18:42）

`adb reboot` 后等待稳定，逐项确认：

| 检查项 | 结果 |
|---|---|
| launcher 版本 / crash | `1.4.4` / `0` |
| 进程 | manager(140) / launcher(168) / msg_server(170) / sair(206) 齐全 |
| 空间 | 5.1M 用 / 4.7M 可用 / 52%（与清理后一致，无异常增长） |
| 关键文件 | 6 项全部在位、大小正确 |
| WiFi | `6-801` / `COMPLETED` / `192.168.88.116`（自动重连） |
| 主题/背景 | `background loaded /var/upgrade/background/bg.bmp w=800 h=480 bpp=24` + `theme loaded ... clock=13/1` |
| 画面 | 抓帧确认大时钟 + 渐变背景 + 中文提示正常 |

**结论：清理未影响任何功能，全部通过。**

## 8. 恢复方法

本地备份在 `backup/device-upgrade-20261222/upgrade/`。如需恢复某个文件：

```bash
adb push backup/device-upgrade-20261222/upgrade/<文件名> /var/upgrade/<文件名>
adb reboot
```

整目录恢复（谨慎，会覆盖当前配置）：

```bash
adb push backup/device-upgrade-20261222/upgrade/. /var/upgrade/
adb reboot
```

## 9. 教训

1. **先备份后删除**：小分区操作不可逆，`adb pull` 全量备份是底线。
2. **确认无引用**：`cardbg` 曾 bind 到 `/mnt/card`，删除前必须确认 mount 已解除，否则删的是活数据。
3. **保留字库与运行二进制**：`data/glyphs.bin`（1.6M）、`sair`、`launcher_new` 是设备正常工作的硬依赖。
4. **日志可轮转不可全删**：当前日志用于排障，历史日志（`.old`）才是清理对象。
5. **清理后必须 reboot 验证**：确认进程、配置、网络、主题背景全部正常，才算清理完成。
