#!/bin/sh
# 固定启动入口：wrapper 在开机时把本文件一次性 bind 到 /usr/bin/launcher。
# 运行期间不再改动 /usr/bin/launcher 的 bind 源，/var/upgrade/launcher 因此可像
# /var/upgrade/sair 一样自由 rename 备份/替换，热更新无需叠加 mount（PITFALLS §4.24）。
exec /var/upgrade/launcher "$@"
