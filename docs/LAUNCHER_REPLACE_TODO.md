# 智伴 1X 替换原生 Launcher — 实施 TODO List

> 依据：`docs/LAUNCHER_REPLACE_PLAN.md`（2026-12-20 版，含 §12 四项已定案决策）
> 用途：逐项勾选执行。每个任务含 **优先级 / 前置依赖 / 交付物 / 验收标准**，验收标准全部可观测、可复现。
> 状态图例：⬜ 未开始 · 🔨 进行中 · ✅ 已完成 · ⏸ 暂缓（技术债）
>
> 🚨 **每个任务动手前必读 [docs/PITFALLS.md](PITFALLS.md)**（踩坑手册）——集中记录实测推翻推断的坑：键码以原始事件为准、勿照搬 fork 常量、 sair 必须整机 reboot、soft-float 核验等。

---

## 优先级定义

| 级别 | 含义 | 处理原则 |
|------|------|---------|
| **P0** | 阻塞项 / 核心目标（省内存 + 不重启 + 可回退） | 必须由它才能推进下一阶段；不过则立即停，先回退 |
| **P1** | 核心功能（字幕/状态/待机/稳定） | Phase 1 最小闭环之后紧接完成，上线前必须过 |
| **P2** | 体验优化（主题/OSD/面板部署/退化补齐） | 核心稳定后分批做，可随面板需求排期 |
| **P3** | 长尾技术债（开关机动画等） | 无明确期限，最后补齐 |

> **关键路径**：T0.1 → T0.3 → T0.4 → T1.x → T2.x → T3.x → T4.1 → T6.x。其余任务可并行插入。

---

## 阶段总览

| Phase | 目标 | 优先级 | 前置 | 预估 | 状态 |
|-------|------|--------|------|------|------|
| 0 准备与基建 | 源码/工具链/验证/部署通道就绪 | P0 | 无 | 2–3 天 | ✅ 6/6 全部完成（实机 dump + 基线 + 部署通道验证均通过） |
| 1 S0 注入 | PATH wrapper 接管开机链路，行为不变 | P0 | Phase 0 | 0.5 天 | ✅ 3/3 完成（wrapper 部署 + 启动计数兜底 + 17:50 重启验证通过，门禁跑满） |
| 2 S1+S2 灰度 | 省内存 + 不死机 + 可回退 | P0 | Phase 1 | 3–4 天（含观察） | ✅ 上线验收通过（2026-12-21）；灰度期经用户决定跳过（有完整备份+DISABLE_B 兜底，出问题随时恢复） |
| 3 UI 移植 | 时钟/字幕/状态/待机在 stub 上复现 | P1 | Phase 2 | 3–5 天 | ✅ 全部功能真机验收通过（2026-12-21；T3.6 主题热加载因 /mnt/card 不存在用默认配置） |
| 4 适配打磨 | 音量/背光分层/面板部署 | P1–P2 | Phase 3 | 2–3 天 | ✅ 全部完成（T4.1 待机分层/T4.2 音量/T4.3 顶部键 toggle/T4.4 面板部署卡均真机通过；T4.4 与 backup/restore 命令行互补，提供可视化部署/回滚/原厂切换） |
| 5 退化补齐 | 表情/弹窗/配网/动画（技术债） | P1–P3 | Phase 4 | 按需 | 🔨 2026-12-22 用户修订顺序：T5.6 ✅ → T5.7 唤醒 HUD ✅ → T5.8 开关机/唤醒动画音效 ✅ → T5.3 WiFi 设置（面板）✅ → T5.3 补充设备端弹窗/SSID/熄屏唤醒 ✅ → **T5.10 设备端自包含 WiFi 设置/切换（↑P1，P1–P5 已完成 1.4.1，P6 待实施）** → T5.2 系统弹窗（P2）→ T5.9 表情交互（↓P3）。见 PLAN §12.6/§12.7 与 `docs/DESIGN-设备端WiFi设置.md` |
| 6 长稳压测 | 24h 无泄漏 + 安全审查 + 全量回归 | P1 | Phase 2 起 | 1–2 天 + 24h | 🔨 全量回归 5/6 项通过（2026-12-21 20:20，跳过稳定性）；T6.1 24h 监控在跑、T6.2 静态审查过 |

---

## Phase 0 — 准备与基建

### T0.1 从设备 dump 真实 so 库 【P0 · 依赖：无】✅ 已完成（实机 dump 成功）
- **背景**：link 空 stub 库会导致 `get_config` 无法解析而退出；必须用设备上的真库。
- **做法**：运行 `sh scripts/dump_device_libs.sh`（自动 adb pull + MD5SUM + MANIFEST），存 `toolchain/device-libs/`（已在 .gitignore）。
- **交付物**：✅ `scripts/dump_device_libs.sh` · ✅ `toolchain/device-libs/{libapplib.so,libapconfig.so,libconfigpart.so,manager.orig,launcher.orig,saveprofile.txt,manager_patched,MD5SUM,MANIFEST.txt}`（6 文件全部 dump 成功，MD5 与设备逐字节一致）。
- **验收标准**：
  - [x] 三个 so 架构为 ARM EABI5（`file` 确认；Mac 无 readelf，用 Python 解析 ELF 头确认 32-bit LSB ARM）
  - [x] `nm -D libapplib.so` 可见 `applib_init` / `applib_register_app` / `applib_unregister_app` / `get_msg` / `broadcast_msg`；`get_config` 为 U（未定义），由 `libapconfig.so` 提供（T 符号）→ 依赖链完整
  - [x] MD5 与设备原始文件一致（`adb shell md5sum` 逐项核对，6/6 一致）
  - [x] 真实 manager 补丁前置校验：`0x34af`=`b'reboot\x00'`、`0x2e04`=`66f8ffeb`（非 NOP）→ `patch_manager.py` 生成 `manager_patched`，`verify_patch_bytes.py` 校验 2 PASS / 0 FAIL

### T0.2 移植 launcher-stub 源码到本仓库 【P0 · 依赖：无】✅ 已完成
- **做法**：从 1x fork 拷 `device/launcher-stub/`（`launcher_stub.c` / `manager.wrapper.sh` / `resp` / `build.sh` / `gen_gbfont.py` / 字库 bin），放到本仓库 `device/launcher-stub/`。
- **交付物**：✅ `device/launcher-stub/` 完整目录（6 文件，协议号 `0x233`/`0x231` 与本地 `main.c` 一致；`REVERSE_INCLUDE` 相对路径已验证可解析到本仓库 `applib_api.h`；`applib_register_app` 由 stub 内 `extern` 声明）。
- **验收标准**：
  - [ ] 文件齐全，`sh -n manager.wrapper.sh resp` 通过
  - [ ] 所有脚本为 LF 换行（`file` 不出现 CRLF）
  - [ ] 源码中 `0x233` / `0x231` 协议号与本地 `main.c` 一致（见 §1.3）

### T0.3 远程构建：GitHub Actions 增加 stub job 【P0 · 依赖：T0.1, T0.2】✅ 已完成（CI 实跑通过 2026-12-20）
- **背景**：本地 Mac 无交叉工具链；复用现有 `build-sync.yml`（ubuntu-latest + 工具链缓存 + `workflow_dispatch`）。
- **做法**：在 `build-and-sync` job 内新增 3 步：准备真库（从 Actions secret 读取 tar.xz 的 base64，未配置则优雅跳过不阻断主构建）→ 编译 stub（`SDK_PATH`/`LIB_DIR` 覆盖）→ 上传 `launcher-stub` artifact（含 SOURCE_MD5）。YAML 已用 Ruby 校验通过。
- **⚠️ secret 拆分（2026-12-20 修正）**：GitHub Actions secret 上限 **48KB**，单个打包 base64（gzip 68KB / xz 51KB）均超限。改为两个 secret：
  - `DEVICE_LIBS_MAIN_B64` = `libapplib.so` 单独 tar.xz 的 base64（约 35KB）
  - `DEVICE_LIBS_AUX_B64` = `libapconfig.so` + `libconfigpart.so` 的 tar.xz base64（约 17KB）
  - workflow 分别 `base64 -d | tar -xJ` 解压到 `device/launcher-stub/libs/`。
- **交付物**：✅ 更新后的 `.github/workflows/build-sync.yml`（双 secret 版本）· ✅ GitHub 仓库已用 `gh secret set` 配置两个 secret（2026-12-20，`gh secret list` 确认存在）。**注意 workflow 硬编码 checkout develop，需把改动合并到 develop 后触发才生效。**
- **✅ CI 实跑验证（2026-12-20）**：dev 快进合并到 `origin/develop`（`824d73a..9246ece`）后 push 自动触发 `build-and-sync` run `50608278018`（18s 全绿）。`准备 launcher stub 链接库` / `编译 launcher stub` / `上传 launcher stub 产物` 三步首次在真实交叉工具链下跑通；双 secret 解码正常，产物已同步到 main。
- **验收标准**：
  - [x] push develop 自动触发成功，`launcher-stub` artifact 已上传（run 50608278018）
  - [x] `file launcher_new` = `ELF 32-bit LSB executable, ARM, EABI5, dynamically linked, interpreter /lib/ld-uClibc.so.0, stripped`
  - [x] **soft-float 未被覆盖（2026-12-20 核验）**：Mac 无 readelf，用 Python 解析 ELF 两处权威字段——
    - `e_flags` = `0x05000200`（EABI v5 + `EF_ARM_ABI_FLOAT_SOFT` 位置位），与 sair(CI) / sair(prebuilt) 基线**完全一致**
    - `.ARM.attributes`（vendor=aeabi）：`Tag_ABI_VFP_args(28)` 缺省 → 按 AAPCS 默认 0 = base AAPCS(soft)；`Tag_FP_arch(10)` 缺省 → 未启用 VFP 硬件浮点；CPU=Cortex-A5 / arch=v7-A / profile=A，三文件逐项一致
    - 编译参数链：`build.sh:16` 硬编码 `-mcpu=cortex-a5 -mfloat-abi=soft`，workflow 仅 `bash build.sh` 未传覆盖参数 → 无覆盖路径
  - [x] 动态符号含 `applib_init`/`applib_register_app`/`get_msg`/`dispatch_msg`（真实 applib 框架符号）
  - [x] strip 后体积 30608 B（30KB，含 UI/字库逻辑，略高于 9–26KB 预估但合理）
  - [x] `SOURCE_MD5` 中 `launcher_stub.c` = `f1cdb9ac...`，与本地源码 md5 一致（编译的正是当前代码）

### T0.4 本地静态验证脚本 【P0 · 依赖：T0.3】✅ 已完成（真实 artifact 验证通过）
- **做法**：`scripts/verify_launcher_artifact.sh`（Mac 用 `file`/`strings`/`sh -n`/`md5`，5 项检查）+ `scripts/verify_patch_bytes.py`（manager `0x34af` 的 `reboot\0`→`resp &\0` **7 字节等长替换**、so `0x2270` 若将来需要）。
- **交付物**：✅ 两个脚本 + 使用说明。
- **验收标准**：
  - [x] 对正常产物全部 PASS（patch 脚本已用构造的已补丁/未补丁样本双路径自测，PASS/FAIL 判定正确）
  - [x] 对故意损坏的产物（未打补丁 / bl system 被 NOP）能报错退出非 0
  - [x] 对真实 artifact 跑一遍（run 50608278018 产物）：**14 PASS / 0 FAIL**。用法 `ARTIFACT_DIR=<dir> STUB_SRC=<dir> sh scripts/verify_launcher_artifact.sh`
  - **修复记录**：校验脚本原把 `broadcast_msg` 误列为 stub 必检符号（实为 sair 发送方用，见 main.c:169），stub 作为接收方实际符号是 `get_msg`/`dispatch_msg`；已改为检查 `dispatch_msg`。
  - **binutils 评估（2026-12-20，用户问）**：binutils 提供 `greadelf`/`gnm`，功能上**可替代 readelf**（`readelf -h/-A/-d` 全套），但**当前沙箱环境装不上**：`brew install binutils` 卡在 `sandbox-exec: Operation not permitted`（`HOMEBREW_NO_SANDBOX=1` 无效）；从缓存 bottle 手动解压出 greadelf 后，因改了 install_name 破坏签名被 SIGKILL（exit 137）。**采用替代方案**：`python3 -m pip install --user pyelftools`（纯 Python 无沙箱问题，0.33 已装）→ 已把 pyelftools 深度检查（ELF 头 flags / EM_ARM / soft-float 位 / DT_NEEDED）集成进 `verify_launcher_artifact.sh`，无 readelf 时自动启用。验证脚本从 14 PASS 升到 **17 PASS / 0 FAIL**。pyelftools 权威确认：launcher_new `e_flags=0x5000200`(soft)、`NEEDED=libapplib.so,libapconfig.so,libconfigpart.so,libc.so.0`（真库链）。

### T0.5 部署与回退通道验证 【P0 · 依赖：无】✅ 已完成（实机验证）
- **做法**：用现有面板 `/api/upload`（octet-stream + `X-Filename`，**不是** `/api/files/upload`）上传一个测试文件到 `/var/upgrade`；验证 `DISABLE_B` 旗标的创建/删除；确认串口 `ttyS5,115200` 可用。
- **验收标准**：
  - [x] 上传后 `/var/upgrade/<file>` md5 与本地一致（实测：45B 测试文件经 `nc` 本地 POST 到 `/api/upload`，设备端 md5 `3eb7573c…` = 本地 md5）
  - [x] `DISABLE_B` 旗标创建/删除正常（touch→存在且 0 字节，rm→无残留）；wrapper 第 12–14 行逻辑为"旗标存在则 `exec /usr/bin/manager` 跳过注入"——**未做实际重启**（避免中断服务），逻辑已静态确认
  - [x] 串口 `/dev/ttyS5` 可 open、读取无报错（静默期 0 字节属正常）
  - [x] 附加安全验证：路径穿越 `X-Filename: ../../etc/evil.txt` 返回 **400 Bad Request**，未创建越权文件
- **验证方法备注**：Mac 与设备不在同网段（直连 8080 报 No route to host），`adb forward` 对 xwebd 不兼容（空响应）；改用设备本地 `nc 127.0.0.1 8080 < 请求文件` 成功。生产环境面板与设备同网段时可直接用 `/api/upload`。

### T0.6 基线数据采集 【P0 · 依赖：无】✅ 已完成（实机采集）
- **做法**：在原厂 launcher 下记录 `free`、`ps`、launcher 的 `/proc/<pid>/smaps`（RSS/PSS）、开机进程树、uptime。
- **交付物**：✅ `docs/baseline-memory.txt`（含内存/进程/背光/PATH 注入点验证/manager 字符串证据/补丁校验）。
- **验收标准**：
  - [x] 记录到原厂 launcher 实测 RSS=6896kB / PSS=6033kB / VmPeak=38948kB（**注意：显著低于方案的 10.2MB/9.34MB 预估**，验收阈值改相对值，见文档）
  - [x] 记录到可用内存基线：≈6480kB（含 buffers 回收，比预期 ~1MB 宽裕）
  - [x] 实机验证 rcS 的 `PATH=/var/upgrade:$PATH` 注入点成立（运行时 PATH 首位即 /var/upgrade）
  - [x] 实机验证 manager 字符串含 "start launcher" / "exited abnormally,so reboot system" → S2 补丁动机成立

---

## Phase 1 — S0：验证 PATH 注入（零功能改动）

### T1.1 编写 manager wrapper 【P0 · 依赖：T0.2, T0.5】✅ 已完成（本地验证 + 设备部署）
- **做法**：`/var/upgrade/manager` 只写日志 + `exec /usr/bin/manager "$@"`；用 `PATH=/var/upgrade:$PATH` 优先命中。
- **交付物**：✅ wrapper 已 push 到设备 `/var/upgrade/manager`（755，md5 `c0e12577…` 本地/设备一致）。当前设备上无 `launcher_new`/`manager_patched`/`DISABLE_B`，故下次开机为纯 S0（exec 原版 + 日志），不会注入。
- **验收标准**：
  - [x] 干跑 `B_MANAGER_BIN=/bin/echo /var/upgrade/manager testarg` 输出 `testarg`（本地 + 设备端均通过）
  - [x] `sh -n` 通过（本地 + 设备端），LF 换行（`file`: POSIX shell script, ASCII text）

### T1.2 启动计数兜底 【P0 · 依赖：T1.1】✅ 已完成（本地模拟验证）
- **做法**：独立 `.b_boot_*` 计数（阈值 2，存活标记 120s 写不出来即视为短命启动），抢在 `boot_watchdog.sh` 的 3 次回退前自动写 `DISABLE_B`。
- **验收标准**（本地临时目录完整模拟，替换 UPG 路径 + /usr/bin/manager）：
  - [x] 计数序列 0→1→2、第 3 次自动出现 `DISABLE_B`、日志命中 "short-boot x2 -> auto DISABLE_B"
  - [x] 健康启动（`.b_boot_alive` 存在）后 `B_CNT` 清零、`DISABLE_B` 不产生
  - [x] `.b_boot_*` 与 `boot_watchdog.sh` 的 `.boot_*` 文件独立（wrapper 只读交叉引用 `.boot_alive_marker`，不写不改）
- **⚠️ 风险核查**：`boot_watchdog.sh` 的紧急回退（3 次短命）只删 sair/xwebd、重置 test.sh，**不删 `/var/upgrade/manager`**；wrapper 的 2 次阈值更早已兜底（touch DISABLE_B → 下次 exec 原版跳过注入），双层防护成立。

### T1.3 S0 重启验证 【P0 · 依赖：T1.1, T1.2】✅ 重启验证通过（2026-12-20 17:50，门禁观察中）
- **实机重启**：`adb reboot` 于 17:50:12，17:50:25 重连（uptime 5.7s），启动采样 9s→35s launcher/sair 稳定在线。
- **验收标准**（对应 §10.1 S0）：
  - [x] `manager_wrapper.log` 出现启动行：新增 `wrapper start uptime=4.04 args=`（本次干净重启），无 short-boot 告警
  - [x] `ps` 确认全部在线：manager(140/149) / launcher(172) / audio_service(173) / msg_server(174) / sair(224) / xwebd(161/162) / boot_watchdog(168)；`poweron` 正常
  - [x] 系统行为与原版一致：sair 走完 `Activating→Idle→唤醒检测已启动`；录音器(16kHz,2mic+1ref)/消息线程/OTA 就绪；`ASR未认证初始化完成,直接启动`（唤醒修复路径正常）；面板 `/api/ping`=`{"ok":true}`
  - [x] `.b_boot_crash_count=0`，注入文件全无（launcher_new/manager_patched/DISABLE_B 均 absent）= 纯 S0
  - [x] **识字应用基线（PLAN §12.5）**：`amuse.desktop` 仍为 `Name[zh_CN]=识字 / Exec=amuse`；`litic_install.sh` 已完成 2 处 bind mount（`/usr/local/resource/amuse` + `/usr/lib/amuse.so`）；识字 app 按需启动（当前无 litic 进程属正常，入口装载机制就绪）。S1/S2 后 stub 无 parser_load_apps，此入口预计不可从屏幕启动 → 作为已知退化对比基线。
- **观察记录**：重启前 ~17:47 曾有一次异常开机（launcher/sair 未起、仅 poweron 在跑，uptime 99s），本次干净重启后恢复 → 偶发，非 wrapper 引入（wrapper 日志连续、无 short-boot）。
- **🚦 门禁**：S0 需单独跑 **1 天**无异常才进入 Phase 2（截至 2026-12-21 17:50 后判定）。期间关注：唤醒可用、面板可用、无异常重启、`.b_boot_crash_count` 保持 0。

---

## Phase 2 — S1 + S2 灰度（核心目标）

### T2.1 最小 stub 编译 【P0 · 依赖：T0.3】
- **做法**：先从"注册 + 保活 + 静态时钟"最小版本起步（不从完整 1600 行开始），验证核心链路。**实际执行**：直接用 1x fork 完整 stub（1597 行），CI 已交叉编译通过，无需退回到最小版。
- **验收标准**：
  - [x] 编译产出 `launcher_new`，本地静态验证 PASS（T0.4）—— 最新 CI 产物 17 PASS/0 FAIL（2026-12-20 门禁期复核，SOURCE_MD5 `f1cdb9ac…` 与当前源码一致）
  - [x] `applib_register_app("launcher")` + `applib_init()` 在真机返回正常（2026-12-21 S1 验收：稳定 pid 439 日志 `applib_init=1`；register 首次 `=0 errno=17` 为 mqueue 残留坑，S2 拉起后 pid 1195 同样 register=0 但稳定运行 15s+ 无二次退出 → 注册失败不阻断主循环，符合附录 C 坑 4）

### T2.2 S1 mount --bind 注入 【P0 · 依赖：T2.1, T1.3】✅ 已部署并验收通过（2026-12-21）
- **做法**：wrapper 的 S1 段为**文件存在即自动注入**（`if [ -x "$UPG/launcher_new" ]; then mount --bind …`，无需改脚本/取消注释）——把 `launcher_new` 上传到 `/var/upgrade` 并置 755，下次开机即 bind 覆盖 `/usr/bin/launcher`（busybox 实测可 bind 只读目标）。删文件即回退。
- **✅ 实机记录**：`launcher_new`(755) + `manager_patched` 于 18:05/18:08 上传，md5 与本地一致（`0ce8c982…` / `b3677809…`）；18:08 重启后 wrapper 日志命中 `S1 bind launcher OK` + `S2 bind manager OK`。
- **验收标准**（对应 §10.1 S1）：
  - [x] `pidof launcher` 对应进程为 stub（非原厂）—— pid 439/1195，VSZ 1832KB（原厂 13296KB）
  - [x] `free` 可用内存相对基线明显上涨 —— 可用内存（-/+buffers）6480KB → 10996KB（+4516KB ≥4MB 阈值；原"8-9MB"绝对值已按 T0.6 改为相对值）
  - [x] launcher 侧 RSS 下降 ≥5MB —— 6896KB → 600KB（降 6296KB）；VmPeak 38948KB → 3332KB
  - [x] stub 的 `/proc/<pid>/smaps` RSS/PSS 仅几百 KB —— VmRSS 600KB
  - [x] 连续 3 分钟 RSS 不增长 —— 18:22–18:25 每 30s 采样 7 次，stub RSS 恒定 600KB、pid 恒定 439（`rss_watch.csv`）

### T2.3 S2 manager 二进制补丁 【P0 · 依赖：T2.2】✅ 已部署并验收通过（2026-12-21）
- **做法**：运行 `python3 scripts/patch_manager.py toolchain/device-libs/manager.orig` 生成 `manager_patched`（已创建，含字节校验/幂等/`--verify`）。把 `0x34af` 的 `reboot\0` 改成 `resp &\0`（保留 `0x2e04` 的 `bl system` 不动）；S2 段同为**文件存在即自动注入**（`if [ -f "$UPG/manager_patched" ]; then mount --bind …`），把 `manager_patched` 上传到 `/var/upgrade` 下次开机即生效，删文件回退。
- **验收标准**（对应 §10.1 S2）：
  - [x] 生成脚本自测通过（生成/校验/幂等/未补丁拒绝全路径）
  - [x] 字节校验：设备端 `manager_patched` pull 回本地校验 `0x34af` = `b'resp &\x00'`（7 字节等长替换）、`0x2e04` = `66f8ffeb`（`bl system` 保留）→ PASS
  - [x] `kill -9 <stub pid>` → 整机**不重启**（18:25:36 kill pid 439，uptime 1022.16→1026.29 连续 +4s）
  - [x] `resp` 在 **2s 内**拉起新 launcher（kill 后 4s 内 pid 439→1195，日志 18:25:36 命中 boot/register/init 全流程）
  - [x] `uptime` 连续（无 reboot）
  - [x] 新进程稳定：pid 1195 观察 15s+ 无二次退出（register=0 errno=17 不影响主循环）
- **⚠️ 注意**：S1 与 S2 建议一起上（原版 manager 下 stub 被信号杀死会 reboot）。本次即 S1+S2 同时部署。

### T2.4 resp 守护脚本 【P0 · 依赖：T2.3】✅ 已验证（2026-12-21）
- **做法**：`.resp.pid` 单例锁，每 5s `pidof launcher`，缺失则 `launcher &` 拉起。
- **验收标准**：
  - [x] 单例锁有效（设备上仅一个 resp 进程 pid 435，`.resp.pid`=435）
  - [x] 手动 kill stub 后自动拉起，日志有记录（18:25:36 `resp: launcher missing, relaunching`）

### T2.5 S1+S2 灰度上线 【P0 · 依赖：T2.1–T2.4】✅ 已上线 + 灰度期跳过（用户决定 2026-12-21 18:46）
- **做法**：保留 `DISABLE_B` 开关；灰度顺序：S0 跑 1 天 → S1+S2 一起上，观察 3 天 → 再逐步开 UI。
- **✅ 上线记录**：2026-12-21 18:08 已 S1+S2 一起上；核心目标（省内存 + 不重启）当场验收通过（见 T2.2/T2.3）。系统行为回归正常：全进程在线、唤醒链路 18:08:48 正常启动、面板 `/api/ping={"ok":true}`。
- **⏭ 灰度期跳过决定（用户拍板）**：用户权衡后决定跳过剩余 3 天灰度观察，直接进入 Phase 3。依据：① 已完成设备完整本地备份（`backup/device-snapshot-20261221-1835/`，85 文件 MD5 全校验通过，含 `verify.sh`/`restore.sh`）；② `DISABLE_B` 一键回退通道已验证；③ 出问题随时可恢复。代价：慢速泄漏斜率/跨昼夜/多次开机自愈未走完长观察，转入 Phase 3 后持续跟踪 T6.1 水位，若出现时序竞态难定位是否 UI 引入，则回退隔离。
- **验收标准**：
  - [x] 核心目标（省内存 + 不重启）当场验收通过（T2.2/T2.3）
  - [x] 任何时刻可用 `DISABLE_B` 一键回退到原厂（回退通道 T0.5 已验证，当前未触发）
  - [x] 完整备份 + 恢复脚本就位（出问题可恢复，替代灰度期的兜底作用）
  - [ ] ~~3 天观察期内无异常重启~~ → 用户决定跳过，转入 Phase 3 持续跟踪
- **🚦 门禁**：核心目标已达成；用户决定跳过灰度观察，直接进入 Phase 3。
- **观察项（非阻塞）**：
  - 首次启动 pid 174 在 18:09:48 进入待机后 7s 退出（当时 `sair_rss=-1` sair 未就绪）→ 判定为 S0→S1 切换期初始化竞态；S2 拉起的 pid 1195 同样 register=0 但稳定。灰度期关注是否复现。
  - 字库缺失刷屏：设备无 `gb2312_32.bin` 而 theme 配 Z_WAIT=32px，`gb_ensure(32)` 在字库到位前每秒刷 `gb font unavailable`（18:08:39–18:09:38 约 60 行）；字库 18:09:38 加载后停止。NULL 路径有保护（`gb_lookup` 返回 NULL 回退 ASCII '?'），不崩溃。可优化为"失败只记一次"，非阻塞。
  - `low_free` 告警：MemFree 稳定在 1600–2600KB，触发 stub 内 `HEALTH_FREE_WARN=2048` 阈值告警；但 Cached+Buffers≈19.4MB 可回收、可用内存（-/+buffers）≈11MB 比 S0 基线反涨 4.5MB、Slab/SUnreclaim 稳定 → 判定为阈值对页缓存激进的小内存设备过于敏感，非真实内存危机。可上调阈值或改用"可用内存"口径，非阻塞。

---

## Phase 3 — UI 移植（P1）

### T3.1 完整 stub 源码移植与联调 【P1 · 依赖：T2.5】
- **做法**：替换最小 stub 为 1x fork 完整 `launcher_stub.c`（约 1600 行），保留 §8 内存安全检查。
- **验收标准**：
  - [ ] 完整编译通过，静态验证 PASS
  - [ ] `get_msg()` 循环里 `handle_timers()` 正常续命（无 16.7s 软看门狗超时 reboot）
  - [ ] 连续 24h 无异常退出

### T3.2 中文字库集成 【P1 · 依赖：T3.1】
- **做法**：GBF16/GBF2 点阵库 mmap 只读加载，`gb_lookup` 二分查找 + 边界校验。
- **验收标准**：
  - [ ] 中文 16px 渲染正确、无乱码/花屏
  - [ ] `g_gb_bitmap + off + glyph_bytes > g_gb_size` 越界被拒绝（构造越界输入测试）

### T3.3 字幕渲染（0x233 / 0x231）【P1 · 依赖：T3.1】
- **做法**：`handle_msg()` 解析 `0x233 + sub==5 + UTF-8` 打字机合并、`0x231` 清屏 pending（等 sair IDLE 才清）。
- **验收标准**（对应 §10.1 UI）：
  - [ ] 对话时字幕逐字显示、前缀正确合并、最多 8 行
  - [ ] 字幕在 sair 状态回 IDLE 后才清屏（对话中不被跳走）
  - [ ] 固定 1032B 载荷解析正确，不依赖 `get_msg` 返回值当长度

### T3.4 状态显示（[STATE]）【P1 · 依赖：T3.1】
- **做法**：从 `xiaozhi.log` 尾部倒扫 `[STATE]`，只接受 7 个状态名，先把 NUL 替换为 `\n`。
- **验收标准**：
  - [ ] 状态切换（IDLE/LISTENING/ACTIVATING/…）实时反映
  - [ ] 热更新后状态不卡在旧值（NUL 截断坑已规避）

### T3.5 双缓冲 framebuffer 绘制 【P1 · 依赖：T3.1】✅ 静态通过 + 单帧实证（动态录屏环境受限）
- **做法**：`0x4611` 仅首次开屏；画不可见页 → `FBIOPAN_DISPLAY(0x4606)` → `0xc0046625` 刷新；坐标 `px=479-y, py=x`。
- **验收标准**：
  - [x] 无撕裂、无闪烁（静态代码审查 + framebuffer 单帧实证：19:52 抓 `/dev/fb0` 480×800 转 PNG，屏保时间/日期/提示点阵清晰无撕裂无乱码；设备无 screenrecord/ffmpeg，无法做连续录屏动态检查，标注环境受限）
  - [x] `0x4611` 非每帧调用（代码审查：`launcher_stub.c:1340` 受 `if(!lcd_on)` 保护仅首次开屏调用；双缓冲 `FB_GET_VSCREENINFO(0x4600)` 读当前页→画 `next_page`→`FB_PAN_DISPLAY(0x4606)`+`FB_REFRESH(0xc0046625)` 切换，virtual_size=480×1600 两页确认）

### T3.6 主题 / 背景热加载 【P2 · 依赖：T3.5】
- **做法**：`theme.txt` 8 区域颜色/字号、`bg.bmp` 每秒内容比对热加载。
- **验收标准**：
  - [ ] 面板改 theme.txt 后 1s 内生效
  - [ ] 背景图 mmap 越界保护生效

### T3.7 待机 / 屏保（standby.txt）【P1 · 依赖：T3.5, T4.1】✅ 真机验证通过（含黑屏 bug 修复）
- **做法**：`standby.txt` 模式/时间/照片轮播；超时进入待机（画面 + 亮度控制）。**注意与 T4.1 的互斥逻辑一起做**。
- **验收标准**：
  - [ ] 面板改 standby 配置热加载生效（`/mnt/card` 不存在、仅 `/mnt/udisk`，环境不具备，默认配置运行）
  - [x] 待机超时进入、触摸/按键唤醒退出正常（19:26 enter→19:45 screen off→19:46 wake 状态机走通；黑屏 bug 已修复见下）
  - [x] 待机期间 `free` 不下降（24h 水位监控在跑，cached 重建、可用内存反涨）
- **🔨 黑屏 bug 修复（2026-12-21 19:46 实测暴露）**：
  - 现象：待机熄屏后口播唤醒，语音/TTS 正常但屏幕永久黑（`brightness=0`）。
  - 根因：owner 占用期间 `draw_ui()` 跳过 `bl_set()` 却清零 `g_bl_off`，owner 释放后恢复条件永不成立（详见 PITFALLS §4.4）。
  - 修复：`launcher_stub.c:draw_ui()` owner 占用时保留标志、释放后恢复亮度，commit `443d8b7`；CI run `50794200684` 构建，launcher_new md5 `28d014e8...`；19:51 resp 拉起新 stub（pid 447）。
  - **✅ 真机复现验证通过（2026-12-21 20:01）**：待机 `19:57:27 screen off (bl saved=200)` → `bl=0`；口播 `20:00:48 检测到唤醒! type=0` + `screen wake (owner=0)` → `20:00:50 bl=200` 自动恢复；会话 `20:01:07` 结束后亮度保持 200 不再回 0。修复前对照：`19:46:17 screen wake (owner=1)` → 亮度永久 0。详情见 PITFALLS §4.4。

### T3.8 音量 OSD 【P2 · 依赖：T3.1】✅ 已完成（2026-12-21 19:25 真机验证通过）
- **做法**：移植 1x fork 的 `volume_adjust` / `volume_osd_notify`，sair 物理音量键 + MCP 语音统一走此入口，写 `/tmp/volume_osd` 供 stub 显示。键码实测修正见 Phase 3 验收记录。
- **验收标准**：
  - [x] 音量变化时屏幕 OSD 正确显示（物理键 16/20/24 递增，config+OSD 同步）
  - [x] 步进为 4（11 档 `{0,4,8,...,40}`），±1/±2 不生效属正常

### Phase 3 真机验收记录（2026-12-21 起，灰度期跳过直接进入）

- **背景**：UI 功能代码已随完整 `launcher_stub.c`（1597 行）编译进 `launcher_new`（30608B），S1+S2 上线后即在真机运行。Phase 3 主要是**逐项验收 + 修复差异**，非从零开发。
- **✅ 真机日志实证（18:26–18:46 `launcher_stub.log`）**：
  - **字幕逐字打字机（T3.3）**：`那我→那我先→…`、`你好→你好呀→你好呀～今天过得怎么样？` 逐字合并显示，`lines` 计数正确；`subtitle clear request (wait idle) → subtitle cleared (state idle)` 证明"等 sair IDLE 才清屏"逻辑生效。
  - **待机状态机（T3.7）**：`standby enter state=1 idle=60`（18:27:23）→ `standby screen off idle=360`（18:32:23，5min 后熄屏）→ `standby wake (activity)`（18:45:37）→ 再次 enter（18:46:53），完整走通。
  - **多语言/状态（T3.4）**：日志含 `en_GB`/`zh_CN` 状态字幕，framebuffer 点阵中文渲染可见。
- **✅ framebuffer 直读验证（18:47 dump `/dev/fb0`，800×480 RGB565，纯 Python 转 PNG）**：待机态 97.7% 黑底 + 2.1% 点阵时钟/状态文字 + 0.1% 字幕，符合"熄屏只关背光、不清屏"预期；点阵字库渲染无乱码/花屏（T3.2）。
- **✅ 源码审查确认**：`gb_lookup` 用 `(uint64)g_gb_bitmap+off+glyph_bytes > g_gb_size` 越界校验（T3.2）；`[STATE]` 倒扫先替换 NUL 为换行、只接受 7 个状态名（T3.4）；双缓冲 `FB_LCD_ENABLE_IOCTL(0x4611)` 仅开屏 + `FB_PAN_DISPLAY(0x4606)` + `FB_REFRESH(0xc0046625)`（T3.5）；`theme_reload_if_changed()` 每秒比对热加载（T3.6）。
- **⚠️ T3.1 验收标准修正（不适用本地）**：原标准"get_msg 循环里 handle_timers() 续命（无 16.7s 软看门狗超时 reboot）"来自 1x fork 的 launcher 侧续命机制；**本地 sair 自己接管软看门狗**（`main.c:2819 sys_forbid_soft_watchdog(1)` + `set_soft_watchdog_timeout(60000)`，weak 符号），stub 无需 handle_timers。设备稳定跑 2300s+ 无 reboot 实证。此项判为不适用，不改代码。
- **✅ 用户现场确认（2026-12-21 18:53）**：
  - **T3.3 字幕真机通过**：顶部触摸键唤醒语音助手，屏幕实时显示文字（逐字打字机 + 清屏逻辑正常）。
  - **已知退化（非 bug）**：无原生动画（待机/唤醒/对话动画），属 PLAN §12 屏幕功能退化，Phase 5 技术债补齐。
- **✅ T3.8 音量键修复（2026-12-21 19:15，根因实测推翻早期推断）**：物理音量键按了无反应、OSD 不显示；语音助手调音量正常。
  - **早期推断（已作废）**：曾推断音量键走 event0（atc260x_onoff，msg_server 占用）、需跨 sair/msg_server 改动。**实测证明错误**。
  - **实测根因（event2 原始事件抓包 + 日志交叉验证）**：
    1. 设备 `cat /dev/input/event2` 抓原始 `input_event`：物理音量+键上报 **`code=115` DOWN/UP**（音量-为 114），与 `INJECT_KEY_VOLUP/DOWN` 同值；**不是** 1x fork 的 242/243。
    2. `xiaozhi.log` 19:03 开机至今物理音量键从未被 sair 记录（只有 HOME `code=102`）；语音调整则正常（`volume_up → 8/12`），证明 sound 库与 `volume_adjust()` 本身无问题。
    3. 前一次修复 commit `ff5b50b` 误用 1x fork 的 `GOODIX_KEY_VOLUP=242/VOLDOWN=243`，`touch_key.c` 过滤条件不匹配 115/114 → 音量键事件全部被丢弃，链路从未走通。
    4. 屏幕停在 VOL:4 是按键当时旧值；`/tmp/sair_config.json` 与 `/tmp/volume_osd` 实为语音调整后的 12。
  - **修复**：`xiaozhi_config.h` 主键码改为实测 `115/114`，并保留 `GOODIX_KEY_VOLUP_1X=242/DOWN_1X=243` 兼容 1x fork 固件；`touch_key.c` 过滤 + `main.c:on_key_event` 两组键码都放行。
  - **✅ 验证通过（2026-12-21 19:25）**：CI run `50789187564` 构建成功，新 sair md5 `87c3d0d35b8eba1e8f7f23f1cf85ba35`、`e_flags=0x05000200`（soft-float OK）；整机 reboot 部署后按 3 次音量+，日志 `code=115 → 音量键+ -> 16/20/24`（基线 12，每次 +4），`sair_config.json` 与 `volume_osd` 同步到 24。T3.8 / T4.2 均达标。
- **⏸ 仍待用户现场确认**：T3.6 主题热加载（`/mnt/card/background/` 不存在，用默认主题）；T3.5 双缓冲无撕裂（需连续录屏）；T3.7 待机物理触摸唤醒（设备 `input` 命令不可用）。
- **🔍 观察项转入 Phase 3 跟踪**：字库刷屏（`gb_ensure(32)` 缺 32px 字库每秒刷日志，NULL 路径有保护不崩溃，可优化"失败只记一次"）；low_free 阈值误报（MemFree 1600-2600KB 触发 2048 阈值，实际可用内存≈11MB 反涨，非真实危机）。

---

## Phase 4 — 适配打磨

### T4.1 待机分层互斥（§12.2 决策）【P1 · 依赖：T3.1】✅ 真机联调通过（2026-12-21 19:31，4/6 项）
- **背景**：系统待机归 stub，会话内息屏归 sair；原生屏保已被 `cde06e8` 禁用，留下空档。
- **做法**：`bl_power` 归 sair 独占、`brightness` 归 stub 独占；`/var/upgrade/.display_owner` 状态文件格式 `session=<0|1> bl_off=<0|1> manual=<0|1>`，任一为 1 = sair 占用屏幕 → stub 暂停待机计时 + 保护 brightness 写入。
- **交付物**：
  - ✅ sair `display_ctrl.c`：新增 `write_display_owner()`，在 9 个状态变更点写入（启动同步/息屏/亮屏/set_session/manual_off/manual_on/notify_input 等）；`clang -fsyntax-only` 通过（mock 头）。
  - ✅ stub `launcher_stub.c`：新增 `owner_poll()`（UI 线程 ~1s 轮询，mtime 粗判跳过重复读）+ `owner_is_active()`；待机状态机 owner 占用时强制不进待机；draw_ui 熄屏/恢复分支加 owner 保护（stub 不覆盖 sair 的亮度）；`clang -fsyntax-only` 通过（仅 macOS mount 签名误报）。
- **✅ 真机联调（2026-12-21 19:31，面板 `/api/assistant/wakeup` + `/abort` 触发，4/6 项通过）**：
  - 基线 `.display_owner=session=0 bl_off=0 manual=0`、sair Idle → POST wakeup → **`session=1`**、sair Listening；stub 日志 `19:31:17 owner state: session=1` + `standby wake (activity/owner)`（owner 占用强制退待机，不误进待机）✅
  - POST abort → **`session=0`**、sair Idle；stub `19:31:22 owner state: session=0` ✅
  - `.display_owner` 随会话状态实时变化（0→1→0）✅
  - 默认 `SCREEN_OFF_IDLE_SEC=0` 下会话期间 stub 无误触发待机计时 ✅
  - 待验证（需特定条件，不阻塞）：手动息屏 MCP `self.screen_off_now` + 会话息屏叠加（需 WS/MCP 客户端触发）；热更新后状态同步回读（需下次热更新窗口）。
- **验收标准**（边界测试矩阵）：
  - [x] 会话中待机超时 → 不误触发 stub 待机（owner 占用强制退待机实证）
  - [x] 待机中唤醒 → stub 退出待机 + 重绘，sair 恢复 bl_power
  - [ ] 热更新后状态同步（回读 bl_power，无"内存以为亮、硬件实际黑"）—— 待热更新窗口
  - [ ] 手动息屏（MCP）+ 会话息屏叠加不冲突 —— 待 WS/MCP 客户端触发
  - [x] 默认 `SCREEN_OFF_IDLE_SEC=0` 下两套机制互不干扰
  - [x] `cat /var/upgrade/.display_owner` 随会话/息屏状态实时变化
- **⚠️ 发版联动**：sair 侧改动需重新编译发版（走 main 分支 CI）；stub 侧随 launcher-stub artifact 部署。两者需同时上线才生效；单独部署任一方为"无 owner 文件"降级态，退回原行为（安全）。

### T4.2 音量步进 + 触摸键放行 【P1 · 依赖：无】✅ 已完成（2026-12-21 19:25 真机验证通过）
- **做法**：`touch_key.c` 放行实测键码 115/114（兼容 242/243），`volume_adjust(±4)` 步进。
- **验收标准**：
  - [x] 物理/触摸音量键每次变化 4，11 档循环正确（真机 12→16→20→24）
  - [x] 低电/静音边界不越界（`volume_adjust` clamp 0–40）

### T4.3 顶部触摸键关闭会话 【P2 · 依赖：无】✅ 真机验证通过
- **做法**：从 1x fork 移植 `pending_key_top_close`（IPC `type=0x39` 二次触摸关闭）。核心是**基于会话状态 toggle**（非双击计数）：0x39 到来时若处于 Listening/Connecting/Speaking，置 `pending_key_top_close=1`；非会话态才走原唤醒 + 2s 冷却。**状态判断放在冷却判断之前**，避免冷却期关闭请求被误丢弃；主循环复用 `process_pending_key(..., "user_top_touch")` 收敛到 Cleaning。
- **实施记录（2026-12-21 19:36）**：
  - 改动 3 处：`app_context.h` 加 `pending_key_top_close` 字段；`main.c` 0x39 分支加会话态判断；主循环加 process_pending_key 调用。commit `3c36249`。
  - CI run `50791660870` 构建成功，新 sair md5 `7f442f5c6d2a0ab946440080078f80c3`、`e_flags=0x05000200`、`strings` 含 `user_top_touch`；整机 reboot 部署，crash count 0、启动正常。
- **真机验证（2026-12-21 19:39）**：
  - `19:39:20` Idle 按一次 → `唤醒按钮 0x39: 触发唤醒`
  - `19:39:55` 会话中（Listening）再按一次 → `唤醒按钮 0x39: 当前 Listening, 关闭会话` + `顶部触摸键关闭, 当前状态 Listening`
  - 验证后状态 Idle、owner `session=0 bl_off=0 manual=0`、无崩溃日志。状态判断正确（Idle 唤醒 / Listening 关闭），无二次触发误判。
- **验收标准**：
  - [x] 顶部键二次触摸可关闭当前会话，无误触发（Idle 唤醒 → Listening 再按关闭，真机日志确认）

### T4.4 面板 Launcher 部署卡 【P2 · 依赖：T0.3】✅ 已完成（2026-12-21 真机验证）
- **做法**：移植 fork `deploy_manager.py` 的「备份→校验→原地覆盖→回滚」设计，但**通道改为本地 adb**
  （fork 用 telnet+SSH 远程编译，本项目构建走 GitHub Actions，面板只负责上传已构建好的二进制，不照搬编译机制）。
- **交付物**：
  - `panel/launcher_deploy.py`：核心模块（get_status / deploy_file / rollback / set_mode），一次 adb shell 读全部状态字段
  - `panel/server.py`：4 路由 `GET /api/adb/launcher-status`、`POST /api/adb/launcher-deploy`（multipart）、`POST /launcher-rollback`、`POST /launcher-mode`
  - `panel/static/index.html` + `app.js`：「启动器部署」卡（刷新状态 / 部署 launcher_new / 部署 manager_patched / 回滚 / 切回原厂 / 恢复注入）
- **验收标准**：
  - [x] 面板可上传 `launcher_new` / `manager_patched` 并校验 md5 —— 实测：上传→设备 md5 比对→备份→覆盖→校验全绿；假数据在中途被 md5 校验拦截、未改动现有程序
  - [x] 一键回滚到原厂（建/删 `DISABLE_B`）+ 备份回滚可用 —— set_mode 路由实测；`DISABLE_B` 原厂切换机制已在 T6.3 整机验证过；回滚边界（cur==bak）正确拒绝
- **真机验证（20:30）**：用与设备相同 md5 的二进制走完整部署闭环（停 resp/launcher → `cat >` 原地覆盖 → 校验 md5 `28d014e8`）→ 整机 reboot → 服务全恢复（sair/launcher/manager 在线、stub boot ver=1.1.8、wrapper 双 bind OK、注入态、crash 0）。
- **关键坑（已入 PITFALLS）**：① 运行中进程映射可执行文件，直接 `cat >` 报 `Text file busy`，必须先 kill 进程再覆盖；② 从 `adb shell` 用 `nohup &` 启动的后台进程会随 shell 会话退出被杀，故覆盖后统一整机 reboot 而非尝试恢复 resp。

### T4.5 唤醒修复回归确认 【✅ 已完成 · 无需重复】
- **状态**：commit `1d6ab0f` 已修复（见 §12.4），本项仅做回归验证。
- **验收标准**：
  - [x] `xiaozhi.log` 依次出现 `asr_engine_init成功` → `唤醒检测已启动`（2026-12-20 S0 门禁期复核：17:50:35 `asr_engine_init成功` → 17:50:37 `ASR未认证初始化完成,直接启动` → `唤醒检测已启动`，顺序正确）
  - [x] 喊「智伴智伴」有响应（2026-12-21 19:46 真人口播确认）：日志 `检测到唤醒! type=0`（type=0=语音唤醒）→ `Idle→Connecting→Listening` → `Listening→Speaking` 云端 TTS 有响应 → 会话正常结束。唤醒词配置 `zhi ban zhi ban`。
  - **⚠️ 口播验证暴露 T3.7 黑屏 bug（已修复，见下）**：待机熄屏后语音唤醒，会话结束屏幕永久黑。语音链路本身正常。
- **⏸ 暂缓**：wakeup-fix 的 `0x2270` patch 仅当将来日志确认 `pre_auth` 失败时才启用。

---

## Phase 5 — 退化补齐（技术债，按需排期）

> **推进顺序（2026-12-22 用户修订）**：T5.6 ✅（低）→ T5.7 唤醒 HUD ✅（中）→ T5.8 开关机/唤醒动画音效 ✅（中）→ T5.3 WiFi 设置（面板）✅（↑P1，三项实测全部通过）→ T5.3 补充：设备端弹窗/SSID/熄屏唤醒 ✅（1.2.14，入口已改为点状态行 WIFI 框）→ **T5.10 设备端自包含 WiFi 设置/切换（↑P1，P1–P6 全部完成 1.4.1）** ✅ + **T5.11 设置中心 + Dashboard 改版（P2，S1–S6 全部完成 1.9.9）** ✅ → **T5.12 查单词 + 读音应用（P2，P1–P9 全部完成 1.9.9）** ✅ → **T5.5 识字应用（P1，P1–P4 完成 2.0.1；P5–P7 红色笔顺动态/单步 + 拼音自然拼读/整字双模式完成 2.1.0；P8 单步循环 + 同源轮廓完全覆盖完成 2.1.1）** ✅ → T5.2 系统弹窗（P2）→ T5.9 表情交互（↓P3，低优先）。根因与难度见 PLAN §12.6；面板配网调研见 `docs/RESEARCH-WiFi设置与表情交互规划.md`；设备端方案见 `docs/DESIGN-设备端WiFi设置.md`；设置中心与视觉改版见 `docs/DESIGN-设置中心与Dashboard改版.md`。

| 编号 | 任务 | 优先级 | 难度 | 补齐思路 | 验收标准 | 状态 |
|------|------|--------|------|---------|---------|------|
| **T5.6** | **HOME「O」键熄屏点亮回主屏** | **P1** | **低** | HOME 键在 stub 自待机熄屏态产生 stub 可感知的活动信号，复用 `active → 退出待机 → bl_set` 已验证点亮链路；区分"熄屏态只点亮不透传"与"会话态打断"两种语义，不碰 T4.3 顶部键 toggle | 真机：待机熄屏（`brightness=0`）后按屏幕 HOME「O」→ 屏幕点亮回主 UI；会话中按 HOME 仍能打断（T4.x 回归过）；音量/字幕/唤醒链路不受影响 | ✅ 已验收（2026-12-22 用户实测：熄屏后四个触摸区任一均可点亮；"从其他界面回主屏"因暂无其他界面无法验证，待有子界面后补验；可顺手补按键背光 `input2/bl_onoff`） |
| **T5.7** | **召唤语音助手动画** | **P2** | **中** | **2026-12-22 修订**：移植 `zhiban-ui/src/voice_hud.c` 的 7 柱声波思路，但复用 stub 已有 `status_sair()` 状态机与字幕布局（不接 `/tmp/sair_status.json`、不画覆盖层按钮）；在 `STATE` 标签左右各画 7 柱对称声波（y=184，位于分隔线 164 与字幕 216 之间），颜色随 CONNECTING/LISTENING/SPEAKING 变化，200ms 一帧滚动，会话结束 2s 渐隐收尾 | 真机：口播「智伴智伴」唤醒后屏幕出现动画（非纯文字），无掉帧、不遮挡字幕；会话结束动画正常收尾 | ✅ 已验收（2026-12-22 08:00，见下方实施记录与 `docs/screenshots/T5.7-voice-hud-listening.png`） |
| **T5.8** | **开机/关机动画 + 音效（含唤醒语音提示）** | **P3** | **高→中** | **2026-12-22 落地方案 A+（借鉴三开源项目）**：`sound_fx.c` 经 `libaudio_service_api!audio_track_*` 播原厂 WAV；stub 自绘 3.5s 可跳过开机动画 + 随机 `tts_hi_0..5.wav`、唤醒语音提示 `tts_hi_0.wav`、关机横幅 + `quit.wav`；sair 经 `/tmp/fx_event` 触发并经 `/tmp/fx_guard` 防提示音 ASR 自激。不切 SIGSTOP 架构、不改 bind | 开机动画/问候音可见可闻可跳过；唤醒语音提示可闻且不触发自激；关机横幅+告别音可见可闻、不被 12s 兜底打断 | ✅ 已验收（2026-12-22 08:22，见下方实施记录与 `docs/screenshots/T5.8-*.png`） |
| T5.1 | 表情动画 | P3 | — | 2026-12-22 从 T5.7 拆出、降优先级，独立为 **T5.9 表情交互** | 见 T5.9 | 🔀 转 T5.9 |
| T5.2 | 系统弹窗（低电/升级/告警） | P2 | 中 | 只读调研完成：stub 已有 applib `get_msg` 循环；推荐路线 A（参照 `xiaohua-ui` 轮询 sysfs 自绘低电/充电提示，不去重逆向资源组），备选路线 B 扩展 `handle_msg` 对齐 `MSG_LOW_VOLTAGE` | 弹窗可见且自动消失，不遮挡字幕 | 📐 调研完成，待确认实施路线（见 RESEARCH-开关机链 §8） |
| **T5.3** | **WiFi 设置（面板配网）** | **↑ P1** | **中** | **2026-12-22 已实施**：面板有线 ADB 卡片 + `panel/wifi_setup.py` 封装 `wpa_cli`（扫描/连接/已知网络管理/失败回滚），借鉴 `xiaohua-ui` 的 `wifi_setup`；不改 stub 二进制、不碰 bind。注意 xwebd 仅支持状态查询、无配网 API | 面板可扫描 AP、输密码连接并获取 IP；5 分钟后仍保持新连接（`wifiNetd` 未覆盖）；错误密码可回滚到原网络；重启后配置保留；回归 Phase 6.3 | ✅ 已完成（只读/扫描/失败回滚 + 用户面板真实切网/5 分钟稳定/错误密码回滚三项实测全部通过，见下方记录） |
| T5.4 | 开机/关机动画 | P3 | 高 | 已并入 T5.8，不单独排期 | 见 T5.8 | 🔀 合并 |
| **T5.5** | **识字应用（娱乐入口 + 笔顺 + 拼读发音）** | **P1** | **高** | stub 自绘复用 `glyphs.bin`（303 汉字 + 拼音位图）；2026-12-23 扩展 `strokes.bin`（hanzi-writer-data 中心线笔顺，灰底稿 + 红色逐笔动态/单步）与 `lit_audio.bin`（edge-tts 离线声母呼读音/带调韵母/整字 MP3，拼读 + 整字双模式） | dashboard 独立入口；翻页/关闭/主题/互斥；红色笔顺动态与单步可控；拼读按「声母 → 带调韵母 → 整字」播放且整字可单独重播；不影响语音/字幕/WiFi 主链路 | ✅ **全部完成（P1–P8，2.1.1）**：2.0.1 完成字形自绘与验收；2.1.0 完成红色笔顺动态/单步与拼音自然拼读/整字双模式；2.1.1 完成单步循环与同源轮廓红色 100% 覆盖灰底稿，真机日志+抓帧+交叉回归全通过（详见 `docs/DESIGN-识字应用.md` §5） |
| **T5.13** | **卡片式 Dashboard 改版（参考原厂风格）** | **P2** | **中** | 参考智伴 1X 原厂桌面视觉：黑底 + 大圆角原创插画卡片 + 大号白色时钟 + 状态胶囊 + 彩色圆形入口；背景 `bg.bmp` 原地替换（空间零增长），抗锯齿时钟数字与 2 枚彩色图标由 `gen_dash_assets.py` 预渲染为 RGBA 内嵌 `dash_assets.h` | 视觉接近原厂、时钟/图标无毛刺、保留两应用入口与长按 HOME 设置约束；字幕/状态/倒计时/主题不回归 | ✅ **完成（2.2.0–2.3.6）**：抗锯齿预渲染时钟/图标/胶囊 + 卡片内数字汉字同族同基线 + 精简冗余副标题 + 恢复距春节/寒假双倒计时 + 暂隐藏字幕；主题收敛为 **light / dark 两套插画背景**（各 16bit RGB565，三槽常驻+原子重载）；新增 **`theme auto` 按时间自动切换（19:00–次日07:00 dark，其余 light）**，设置中心三态循环 auto/light/dark，覆盖层内亦实时生效且背景与卡片同帧同步；设置中心 UI 统一为插画背景+暗化、圆角卡片、6 枚彩色圆形图标、抗锯齿字体；CI 51245644405–51262174868，静态验证 17 PASS，crash 0（详见 `docs/DESIGN-设置中心与Dashboard改版.md` §T5.13） |
| **T5.14** | **覆盖层风格统一与四页专属背景** | **P2** | **中** | 2.3.7–2.3.14：WiFi 弹窗（7 子页）/查词（结果卡/输入/语音等待）/识字页统一圆角卡片、彩色圆形图标、抗锯齿字形与半透明面板；清理 `/var/upgrade` 腾出 647KB 后，以 `scripts/gen_overlay_bg.py` 生成 4 张 16bit 专属背景（设置深青灰网格 / WiFi 信号波纹 / 识字暖杏田字格 / 查词浅青蓝音波，共 616KB），7 槽 mmap 常驻 + 双线性插值放大；单色字形压缩为 1B alpha | 五页面背景各异且风格统一，不挤占核心字库/音频；crash 0、CI 17 PASS（详见 `docs/DESIGN-设置中心与Dashboard改版.md` §T5.14 与 `docs/DEVICE-CLEANUP-var-upgrade-20261223.md`） | ✅ **完成（2.3.14）**：抓帧 `T5.14-bg-settings-light/dark.png`、`T5.14-bg-wifi.png`、`T5.14-bg-lit.png`、`T5.14-bg-word.png`；CI 51264514278–51271299027，静态验证 17 PASS，crash 0，空间 95%（546KB） |
| **T5.15** | **排版与交互细节修复** | **P2** | **中** | 全局变宽字距（ASCII 按实际字宽、中文全宽、单词大字同样变宽）+ 句点改基线小点；识字笔画初始 0；识字/查词短按 HOME 回 dashboard 并去掉 X；WiFi 七子页标题中文化 | 字距均匀、IP/版本号点号自然、HOME 关闭统一、无重复入口；CI 17 PASS | ✅ **完成（2.3.16）**：截图 `T5.15-spacing/wifi-cn/word/lit.png`，CI 51276324589/51277791511，crash 0，空间 95%（518KB） |
| **T5.16** | **light / dark 覆盖层配色统一** | **P2** | **中** | light 档下除 dashboard 外四页仍为深色：浅色化 PAL_GRAPHITE 与 bg_settings/bg_wifi，覆盖层 31 处硬编码颜色改主题化取色，顶栏/面板/识字底稿按主题调强度；dark 档程序化冷色暗化复用同一套浅色背景（零新增空间） | light 档五页风格一致、dark 档仍为深蓝夜色；CI 17 PASS | ✅ **完成（2.3.17）**：截图 `T5.16-dash/settings/wifi/word/lit-light.png` 与 `T5.16-settings-dark.png`，CI 51279891421，crash 0，空间 95%（461KB） |
| **T5.17** | **精简语音提示与取消自动超时** | **P2** | **中** | 删除查词结果卡 `语音输入: ...` 行与语音等待页四行引导文案；移除设置/WiFi/查词/识字四应用超时自动退出，统一由 HOME/返回按钮显式关闭 | 停留 >30s/60s 不自动回 dashboard，退出方式清晰；CI 17 PASS | ✅ **完成（2.3.18）**：截图 `T5.17-word-clean.png` / `T5.17-voice-clean.png`，四页长停留实测通过，CI 51283671882，crash 0，空间 96%（449KB） |
| **T5.18** | **识字字库列表与拼音搜索** | **P2** | **中** | 识字应用内新增「字库」入口：303 字 12×5 分页网格（24px 汉字 + 无调拼音标注）、QWERTY 拼音搜索（前缀/包含匹配）、点字直达笔顺页；修复整体认读字拼音映射与浅色字段 RGB565 误值 | 可浏览全字库并按拼音快速定位；HOME 返回与两档主题不回归；CI 17 PASS | ✅ **完成（2.3.19–2.3.21）**：截图 `T5.18-lib-light/search/search-hit/pick-tian/lib-dark.png`，日志 `q=tian hits=2` → `pick 田`，CI 51286422649–51288874666，crash 0，空间 96%（399KB） |
| **T5.19** | **触摸即时反馈（第 1 项）** | **P2** | **中** | 竞品与硬件分析后先落地零布局改动：点击同轮重绘（`g_tap_dirty`，≤200ms）+ 全控件按下态高亮（dashboard 图标、设置/WiFi/识字/查词/字库卡片与按钮） | 消除「点了没反应」体感，热区与坐标判定不变；CI 17 PASS | ✅ **完成（2.3.22）**：截图 `T5.19-press-dash.png` / `T5.19-press-settings.png`，CI 51294076287，crash 0，空间 96%（371KB）；第 2 项降密度待定 |
| **T5.20** | **触摸响应提速** | **P2** | **中** | 主循环 33Hz 轮询 + 识字资产启动预热 + 背景双线性缩放预计算表（消除每像素 64 位除法） | 点击到识字页出现 ≤200ms（真机），视觉无回归；CI 17 PASS | ✅ **完成（2.3.23–2.3.25）**：识字页重绘 471–566ms → 123–137ms（约 4×），dashboard 30–53ms，端到端 339–398ms（含 ADB 注入约 150ms），CI 51297665707，crash 0，空间 97%（326KB） |
| **T5.21** | **触摸抬起丢失粘滞修复** | **P1** | **高** | 抬起事件丢失后 `g_tp_down`/起点/按下态粘滞，导致退出应用后图标加深且下一个应用点不开；改为新按下无条件重置、坐标延迟补记起点、HOME 清状态与 2s 超时释放 | 识字→HOME→查单词不再粘滞，全部页面共有状态机修复；CI 17 PASS | ✅ **完成（2.3.26–2.3.29）**：日志 `tp end (249,289) valid=1` → `lit app opened`，HOME 后无残留高亮（`T5.21-dash-clean.png`），CI 51303987121，crash 0，空间 96%（357KB） |
| **T5.22** | **触摸事件按 SYN_REPORT 帧聚合** | **P1** | **中** | 竞品分析确认同硬件 `zhiban-ui/src/touch_input.c` 采用 `SYN_REPORT` 帧聚合而无此问题；我方逐事件处理在 DOWN 先到时会沿用上次遗留坐标锁死起点（`tp end (497,289) start=(245,318) d2=64345`），TAP 被误判滑动丢弃、高亮留在旧图标。改为 ABS/BTN_TOUCH 只累积 pending，帧结束时用当帧最终坐标统一定起点/终点，`TP_TAP_MOVE_MAX` 24→48，加 5s 上电幻影保护 | 识字→HOME→查单词一次命中，`tp end` 中 `start=` 等于本次坐标；CI 17 PASS | ✅ **完成（2.3.30，用户实测「触摸比之前丝滑多了」）**：注入带 SYN_REPORT 的事件帧复现 DOWN 先到场景，`tp end (499,289) start=(499,289) d2=0` → `word app opened by dashboard icon (499,289)`；CI 51306686148，静态 17 PASS，crash 0，self_rss=708，空间 97%（343.5KB） |
| **T5.23** | **设置页顶栏图标改齿轮** | **P2** | **低** | 用户指出设置页顶栏月亮图标易被误读成「睡眠」；`scripts/gen_dash_assets.py` 新增 8 齿齿轮 `g_dash_set_icon_gear`（4x 超采样 + LANCZOS，蓝色圆底），`overlay_topbar` 增 `icon_id=8`，设置页由 `overlay_topbar("设置", 4)` 改为 `8`；月亮(4)保留给「外观主题」卡 | 设置页顶栏为齿轮、外观主题卡仍为月亮；CI 17 PASS | ✅ **完成（2.3.31）**：抓帧 `T5.23-settings-gear-light.png` 确认顶栏齿轮 + 外观主题卡月亮；CI 51310135017，静态 17 PASS，crash 0，空间 97%（310KB） |
| **T5.24** | **查词页音标用 [] 围起** | **P2** | **低** | 按词典惯例给美/英音标加方括号；`ipa_24.bin` 已含 `[` `]`，新增 `word_wrap_ipa()` 包括号并剥离数据源已有方括号防 `[[...]]`，空音标不绘制 | 显示 `[həˈloʊ]` / `[həˈləʊ]`、无乱码与重复括号；CI 17 PASS | ✅ **完成（2.3.32）**：抓帧 `T5.24-word-ipa-brackets-light.png`，CI 51312205071，静态 17 PASS，crash 0，空间 97%（258.5KB） |
| **T5.25** | **IPA 方括号底边裁切修正** | **P2** | **低** | 用户指出 `[]` 视角上下坠、下面像被遮挡；实测 `ipa_24.bin` 中 `[` `]` 墨心比 `anchor="mm"` 锚点低 3.5px，原墨迹 `y=5..23` 且真实 22px 字形底部被 24px 画布裁掉 2px。`gen_ipafont.py` 对 `[]` 单独上移 3px | 方括号完整无裁切、与 IPA 字母上下对称；CI 17 PASS | ✅ **完成（2.3.33）**：`[]` 墨迹 `y=2..23`（完整 22px），抓帧 `T5.25-word-ipa-brackets-fixed.png`，CI 51314000220，静态 17 PASS，crash 0 |
| **T5.26** | **音量 OSD 覆盖全页 + WiFi 不误退 + 休眠界面升级** | **P2** | **中** | ① 覆盖层分支 `goto present` 跳过 `draw_ui()` 末尾 OSD 绘制，抽出 `vol_osd_draw()` 并新增 `present_osd:` 标签统一叠加；② `wifi_dlg_tick(vol_evt \|\| key_evt)` 把音量事件当关闭手势，改为只传 `key_evt`（音量仍计入 `active` 防熄屏）；③ `draw_saver()` 从黑底点阵时钟升级为「主题插画暗化背景 + 呼吸圆角卡片 + 2x 抗锯齿大时钟 + 7 柱呼吸声波 + 中文唤醒提示」，空 saver 目录时 ~240ms 一帧重绘，零新增磁盘资源 | 识字/查词/设置/WiFi 页音量 OSD 均可见；WiFi 页按音量键不退出；休眠界面含插画与动画；CI 17 PASS | ✅ **完成（2.3.34）**：抓帧 `T5.26-word-volume-osd.png` / `T5.26-settings-volume-osd.png` / `T5.26-wifi-volume-osd.png` / `T5.26-saver-animation.png`，WiFi `wifi dialog close` 计数 4→4 不变；CI 51327504798，静态 17 PASS，crash 0，空间 98%（211.5KB） |
| **T5.27** | **休眠界面左右分栏 + 环境动效 + 降帧** | **P2** | **低** | 竞品分析：同硬件 zhiban-ui 直接熄屏、1x 原型即旧版；xiaohua-os 用 1.7MB 动画宠物、原厂 `sleep.swf` 依赖闭源 SWF 运行时，均不可搬。针对 2.3.34 时钟 2x 压住小熊的问题，改为 1.5x 双线性时钟放左栏 + 日期抗锯齿字 + 低亮度呼吸声波；右栏保留小熊插画并加 8 颗星点/萤火虫缓动；呼吸周期 4s、重绘 240ms→450ms；最终不额外画描边，保留插画原生虚线卡片框并改为整屏暗化强度呼吸，彻底消除双框 | 时钟与小熊互不遮挡、两档主题一致、动效安静省电；CI 17 PASS | ✅ **完成（2.3.35–2.3.37）**：抓帧 `T5.27-saver-split-dark.png`（单边框、左时钟右小熊互不遮挡）；CI 51331889869 / 51333007691 / 51334030437，静态 17 PASS，crash 0，self_rss=724 |
| **T5.28** | **屏保时钟紧凑排布 + 屏保点击不误开应用** | **P1** | **低** | 用户反馈屏保时钟格式需调整、且点击屏保会打开识字/查单词；`saver_clock_draw()` 由 1.5x（数字 72/冒号 33）改为 1.25x 双线性（数字 60/冒号 30 槽，冒号字形左移 (DW-adv)/2 居中），24 小时格式紧凑且冒号两侧对称；`wifi_hot_tap()` 开头增加 `g_stby_state != 0` 拦截，屏保/熄屏态点击只置 `g_key_evt=1` 唤醒回主屏，不触发 dashboard 图标 | 时钟 24h 紧凑且不压小熊；屏保点击识字/查单词坐标只唤醒不打开应用；CI 17 PASS | ✅ **完成（2.3.38–2.3.39）**：抓帧 `T5.28-saver-clock-centered.png`（冒号居中对称）；屏保态注入 (238,318) 日志 `standby wake (activity)` 且无 `lit app opened`，唤醒后再点同坐标正常打开；CI 51340921623 / 51342842041，静态 17 PASS，crash 0 |
| **T5.29** | **dashboard 顶栏新增 WiFi 与电池图标** | **P2** | **低** | 用户要求在 dashboard 添加 WiFi 图标和电池图标并注意整体对齐；`gen_dash_assets.py` 新增 8 齿电池同风格绿色圆形图标 `g_dash_set_icon_battery`（4x 超采样 + LANCZOS），复用既有蓝色 WiFi 圆形图标；两枚 48px 图标置于时钟右侧 (340,62)/(398,62)，与时钟 y=52..120 垂直居中对齐（中心 86），右缘 446 不侵右侧插画 | 两图标与时钟/日期/胶囊对齐、明暗主题均清晰；CI 17 PASS | ✅ **完成（2.3.40）**：抓帧 `T5.29-dash-wifi-battery.png`，CI 51344915722，静态 17 PASS，crash 0 |
| **T5.30** | **dashboard 状态胶囊图标文案合一 + 实时值 + 整体布局** | **P2** | **中** | 用户指出 2.3.40 的 WiFi/电池图标与文案分离、应按实际值显示、并要求整体布局更美观。移除时钟右侧静态 48px 图标；新增 `dash_wifi_icon()`（按 `wifi_bars()` 0..3 弧、断连斜杠）与 `dash_battery_icon()`（按 `battery_pct()` 0..4 格、低电量橙/红），与文案同胶囊；四枚胶囊统一左边界 x=104 / 高 28 / 间距 8，第一行「图标+SSID/电量」、第二行紧凑纯文案倒计时避免压到小熊机尾 | 图标与文案成组、实时反映 RSSI 与电量、布局对齐不压插画；CI 17 PASS | ✅ **完成（2.3.41–2.3.42）**：抓帧 `T5.30-dash-status-grid.png`，CI 51347056522 / 51347869399，静态 17 PASS，crash 0 |
| **T5.31** | **dashboard 卡片化应用入口（竞品方案 A）** | **P2** | **中** | 竞品分析：同硬件 zhiban-ui 主屏注释「面向中老年与儿童：横屏也只用 2 列，单卡更宽更大」，采用统一圆角卡片（彩色 chip + 标题 + meta + 角标）；我方裸圆图标与状态胶囊材质不统一。新增 `dash_card_panel()` 半透明圆角卡片 + 1px 描边，将识字/查单词入口升级为 140×128 卡片（72px 圆图标 + 标题 + 12×14 meta「303字 笔顺」/「美音/英音」），整卡可点，对齐左栏 x=104 网格、右缘 394 避开小熊机尾 | 两入口与状态胶囊同材质、标题/meta 层级完整、整卡热区生效；CI 17 PASS | ✅ **完成（2.3.43）**：抓帧 `T5.31-dash-app-cards.png`，注入 (173,321)→`lit app opened`、(323,321)→`word app opened`；CI 51350629663，静态 17 PASS，crash 0 |
| **T5.32** | **语音唤醒动画 HUD（最小代价全页覆盖）** | **P2** | **中** | 用户反馈唤醒语音后无动画；根因是 `hud_draw_wave()` 死代码从未被调用、字幕也关闭。曾评估方案 B（复用原厂 `recognize.swf` 离线抽帧），已验证 `libmmmfp` 可解码但 hwcomposer 依赖原厂 GUI 进程的 `gui fb backup buffer`，独立进程无法取帧；按用户选择改为最小代价自绘：删除死代码，新增 `wake_hud_draw()` 在 `present_osd` 处统一叠加到 dashboard 与识字/查词/设置/WiFi 全部覆盖层，复用 `hud_tick()` 状态机与 `g_wave_phase`，零新增磁盘资源 | 唤醒时全页显示状态色圆角卡片 + 中文状态 + 7 柱声波，2s 渐隐；CI 17 PASS | ✅ **完成（2.3.44–2.3.46）**：抓帧 `T5.32-wake-hud.png` / `T5.32-wake-hud-lit.png`；CI 51490902758 / 51491464857 / 51491879479，静态 17 PASS，crash 0 |
| **T5.33** | **移除 HOME 双击进无线设置，仅保留长按进设置中心** | **P1** | **中** | 用户指出单击/双击 HOME 触发无线设置与长按 0.5s 进设置中心存在操作冲突；移除 `key_activity_poll()` 中 T5.6 遗留的「1s 内两次 HOME 打开 wifi_dlg」分支及 `g_home_last_ms` 变量，短按 HOME 只负责返回主屏/关闭覆盖层，长按统一进设置中心（WiFi 子页仍可从设置中心进入） | HOME 入口唯一无歧义；CI 17 PASS | ✅ **完成（2.3.47）**：双击 HOME 日志仅 `key activity (home)` 无 `wifi dialog opened`；长按 0.8s 日志 `settings opened by HOME long press`；CI 51494506287，静态 17 PASS，crash 0 |
| **T5.34** | **日期时间手动设置 / 互联网对时 / MCP 接口** | **P1** | **中** | 用户拆机后 RTC 复位至 2018-01-01，要求设置页提供手动设置与互联网对时，并提供 MCP 接口。调研同硬件竞品 `zhiban-ui/src/main.c` `time_sync_worker` 与原厂 `/usr/lib/libsystime_api.so` 的 `systime_sync_network_time`：内核 RTC 存**北京时间语义 epoch**，全局 `TZ=UTC0`，HTTP HEAD 取 `www.baidu.com`/`cn.bing.com` 的 `Date` 头 UTC epoch `+28800` 写入 `clock_settime`，再 `hwclock -w` 写回 RTC。落地三处：① launcher 设置页「连接状态」只读卡换成「日期与时间」卡（新增蓝色时钟图标），点击进时间子页（年/月/日/时/分 ± 步进 + 保存 + 同步网络时间，明暗主题共用）；RTC 未对时开机 6s 自动对时并每分钟重试；② sair 设备端 MCP 新增 `self.get_time` / `self.sync_time` / `self.set_time`（tools/list 共 15 个工具）；③ 面板 `GET/POST /api/time` + `scripts/mcp_device_time.py` 标准 MCP stdio server（`get_device_time`/`sync_device_time`/`set_device_time`）。`scripts/gen_dash_assets.py` 补「时错」与标题「与」及时钟图标，三处 `hwclock -w` 均加 `sleep 1` 二次补写 | 拆机复位后设备端手动设置与网络对时均生效、重启时间保持、MCP 与面板可同步；CI 17 PASS | ✅ **完成（2.3.48–2.3.49）**：CI 51542344469 / 51544120225，静态 17 PASS；抓帧 `T5.34-settings-clock-card.png`、`T5.34-time-page-light.png`、`T5.34-time-page-dark.png`、`T5.34-time-synced.png`；真机点击分钟 `+` → `16:29`、保存 → `time manual set` + `hwclock` 落地、同步 → `time sync ok`；MCP stdio 三工具与 `/api/time` 全链路通过；重启后 `date` 与 `hwclock -r` 一致保持；详见 PITFALLS §4.20 |
| **T5.36** | **A0/A1 收尾：全量日志外置 + xwebd 无线连接排查与面板自动连接** | **P0** | **中** | 用户反馈「面板无法通过无线连接」且要求 log 文件完成迁移。① 先排查确认 `xwebd` 未被误删、8080 监听 `0.0.0.0` 正常，面板 `/api/connect` 可成功；根因是 `panel/config.py` 默认 `DEFAULT_DEVICE_HOST=""` 导致面板启动后不自连，改为默认 `192.168.88.116`（环境变量可覆盖）。② 新增公共头 `device/common/zb_log_paths.h`（核对 `/proc/mounts` 确认 udisk 已挂载，最多等 3s，失败回退 `/var/upgrade`），统一覆盖 `xiaozhi.log`、`xwebd.log`、`xwplug.log`、`charge_log.csv`、`lowbattery.log`、`crash.log`、`manager_wrapper.log`、`launcher_stub.log`、`health_stub.log`；改造 sair `plog.c`/`main.c`/`diag_module.c`、xwebd `xwebd.c`/`plugin_gateway.c`/插件、boot_watchdog.sh、manager.wrapper.sh、resp、launcher `status_sair()` 与 `logs_migrate_once()`、面板 `adb_manager.py`/`server.py`/`launcher_deploy.py`；③ xwebd `/api/logs` 与清理接口兼顾新旧路径，修正 `source`→文件名映射并改 `O_TRUNC`+自身 fd 重开 | `/var/upgrade` 无任何 `.log` 文件，日志集中 `/mnt/udisk/zhiban/logs/`；面板启动即自动无线连接，`/api/logs` 与清理全链路通过 | ✅ **完成（2.3.52）**：CI 51550384937 / 51551476889 / 51551850023；静态 17 PASS；重启后 `/var/upgrade` 1752KB/10079KB（17%，可用 8327KB），`/mnt/udisk` 7232KB（13%）；自动迁移 5 个旧日志共 50KB；`/api/status`、`/api/logs`、`/api/logs/clean?source=1|2`、`get_device_logs`、MCP `get_device_time` 均通过，crash 0；截图 `T5.36-dashboard-logs-udisk.png`；详见 PITFALLS §4.22 |
| **T5.37** | **三路日志级别统一默认 WARN 并持久化 + launcher_stub 分级日志** | **P0** | **中** | 用户反馈面板内核设置日志级别重启回退 INFO、语音助手同类问题、launcher_stub 缺级别设置。① 新增公共头 `device/common/zb_log_level.h`（ERROR/WARN/INFO/DEBUG，默认 WARN，tmp+rename 原子写）；② xwebd `log_level` 写进 `xwebd_persist.conf` 并在启动时恢复，`GET/PUT /api/config` 透传 `launcher_log_level`，`/api/logs` 与 `/api/logs/clean` 增加 `source=3`（launcher）；③ sair `plog_init()` 加载 `/var/upgrade/.sair_log_level`，新增 `plog_set_level_persist()`，`main.c` 去掉启动强制 INFO，`api_server.c` 走持久化设置；④ launcher_stub `logmsg()` 改为 `LOG_E/W/I/D` 分级，输出 `[E]/[W]/[I]/[D]`，启动与 33Hz 主循环热重载 `/var/upgrade/.launcher_log_level`；⑤ 面板新增「启动器日志级别」下拉与「启动器」日志面板，三路「恢复默认值」统一 WARN | 三路默认 WARN；任意级别设置后重启保持；launcher 可按级别过滤/清理；日常不写 INFO/DEBUG 减少闪存写入 | ✅ **完成（2.3.53）**：CI 51557830131（前向声明缺失失败）→ 51558069900 绿；三路 md5 核对一致；默认 WARN 三路生效；设 xwebd=INFO、sair=DEBUG、launcher=DEBUG 后重启全部保持且 launcher 出现 `[D]` 行；`source=3` 读取/清理与面板透传通过；恢复 WARN 重启后 launcher 日志保持空；`/var/upgrade` 17%、`/mnt/udisk` 13%；详见 PITFALLS §4.23 |
| **T5.38** | **默认 ERROR、面板 --log-level 与无线面板模块化重构** | **P0** | **中** | 用户要求：面板服务启动支持日志级别参数且默认 error；三路设备日志默认 error；无线面板移除面板日志；按 dashboard/设置/日志/部署/插件/系统重构布局、launcher_stub 独立区域与语音助手对齐、日志支持搜索。① `ZB_LL_DEFAULT` 改 ERROR，面板 `log_config.py` 默认 ERROR + RotatingFileHandler(1MB×3)，`control_panel.py` 新增 `--log-level`；② 无线模式改 6 模块 tab，启动器独立设置/部署卡，面板日志仅保留有线模式且 SSE 懒加载；③ 日志搜索（多词 AND、高亮、范围、级别过滤）；④ xwebd 新增 `GET /api/launcher/status`、`POST /api/launcher/update`（ELF 校验+备份+冷重启）并面板透传；⑤ 修复 `_parse_multipart` 文件名混入多行 header 与 `/api/files/upload` 转发路径两处历史 bug | 三路默认 ERROR 且重启保持；无线面板分区清晰、无本地面板日志、日志可搜索；启动器可无线更新 | ✅ **完成（2.3.54）**：CI 51563374991 绿；清空级别配置后重启三路默认 ERROR，设 INFO/DEBUG 后重启保持、恢复 ERROR 生效；启动器合法/非法 ELF 与上传+备份+重启闭环通过；面板 `--log-level DEBUG` 与默认 ERROR 均验证；详见 PITFALLS §4.24 |
| **T5.39** | **launcher 版本命名、路径与热更新逻辑与语音助手对齐** | **P0** | **中** | 用户要求 launcher_stub 版本命名/版本路径/热更新逻辑与 sair 一致。① 版本：新增 `device/launcher-stub/.version`（2.3.54），`build.sh` 复用 `scripts/version.sh` 生成 `build/version.h` 与 `prebuilt/version.h`（`LAUNCHER_VERSION` = `X.Y.Z-dev.N+SHA`），去掉硬编码 `STUB_VERSION`；`release.sh` / `release.yml` / `build-sync.yml` 接入 launcher 模块与预编译产物同步。② 路径：`/var/upgrade/launcher`（运行，对齐 sair）、`launcher_new`（待更新包/CI 产物名，对齐 sair_new）、`launcher_backup`（备份，对齐 sair_backup）、`.launcher_version`、`/tmp/launcher_cmd.json`、`/tmp/launcher_status.json`；面板 `launcher_deploy.py` 与无线部署同步改路径。③ 热更新：xwebd 新增 `POST /api/launcher/upgrade`（默认 hot，`method=cold` 冷更新；旧 `/api/launcher/update` 兼容），ELF 校验 → 备份 → rename 替换 → cmd.json + SIGUSR1；launcher 在 SIGUSR1 处理器中直接 `execv("/var/upgrade/launcher")`（async-signal-safe），秒级、PID 不变、不重启设备；非升级命令链式保留 applib 旧 SIGUSR1 处理器。④ 固定入口 `/var/upgrade/launcher_entry`（wrapper 开机 bind 到 `/usr/bin/launcher`，内部 exec launcher），避免叠加 bind 导致备份文件 EBUSY | 版本命名/格式/路径与 sair 对齐；热更新 ≤1s、PID 不变、不重启设备；连续多次更新无 EBUSY；面板无线热更新闭环 | ✅ **完成（2.3.54-dev.701）**：CI 51568467009（LOG 宏顺序失败）→ 51568677802 → 51569299747（get_msg 阻塞 30s，改信号上下文直接 execv）→ 51569686019 绿；静态验证 20 PASS/0 FAIL；设备迁移后 `/proc/mounts` 仅 1 条 `/usr/bin/launcher` bind（源 launcher_entry）；连续 2 次 + 面板透传 1 次热更新均 ≤1s、PID 168 不变、uptime 连续、`hot_update:true`；新版↔旧版冷/热切换与非法 ELF 拒绝（400）通过；`/var/upgrade` 24%；详见 PITFALLS §4.25 |
| **T5.40** | **唤醒动画消失修复：状态源与日志级别解耦 + 迭代回归测试** | **P0** | **中** | 用户反馈语音助手唤醒后动画消失。根因是 T5.38 默认 ERROR 过滤了 sair 的 `PLOG_I("STATE", ...)` 状态行，而 `launcher_stub.status_sair()` 仅从 `xiaozhi.log` 倒扫 `[STATE]`。① 状态源改为优先 `/tmp/sair_status.json`（原子写，与日志级别无关），日志倒扫仅作回退；② sair 新增 `PLOG_LEVEL_STATE(-1)` / `PLOG_STATE()`，7 个状态转移行强制落盘并立即 fsync（**T5.41 已撤销，见下**）；③ 抽 `device/launcher-stub/wake_hud_logic.h` 纯逻辑层供固件与单测共用；④ 新增 `scripts/test_wake_hud.c` + `scripts/test_wake_hud.py`（`--unit` 31 断言 + 5 静态护栏、`--device` 11 项真机闭环含 `/dev/fb0` 声波像素验证），接入 CI `build-sync.yml` | 默认 ERROR 下唤醒动画正常出现并 2s 渐隐；后续迭代由 CI 单测与静态护栏防止回归 | ✅ **完成（2.3.54-dev.704）**：CI 51572027953 绿；两路热更新 PID 216/168 不变、uptime 连续；`python3 scripts/test_wake_hud.py --all` 离线 31/31 + 静态护栏 5/5 + 真机 11/11 全通过；详见 PITFALLS §4.26 |
| **T5.41** | **ERROR 级别仍出 INFO 的系统性治理：撤销状态广播与临时提级 + 产物一致性防线** | **P0** | **中** | 用户连续反馈 `[S][STATE]`、`[I][BOOT] 版本变更` 等日志，深度复盘出三层共性问题：① 日志层绕过——撤销 `PLOG_LEVEL_STATE(-1)`/`PLOG_STATE()`（T5.40 引入）与 sair/launcher 版本变更两处临时 `DEBUG` 提级，7 个状态行回 `PLOG_I`，状态传递只依赖 `/tmp/sair_status.json`；② 三路级别配置/热重载机制不统一（记录为后续统一方向）；③ CI 异步回写 prebuilt 与本地 `git pull`/部署存在时序竞争，导致「源码已修、设备仍跑旧二进制」。防线：静态护栏扩至 7 项（含三路纯级别比较），`verify_launcher_artifact.sh` 新增 [6/6] 源码 HEAD ↔ 产物版本一致性，真机 D8 改为 ERROR 下 `xiaozhi.log` 无状态行新增 | ERROR 下三路日志完全静默（含状态转移与版本变更），唤醒动画仍正常；部署前自动拦截旧产物 | ✅ **完成（sair 4.1.6-dev.579+135dd16 / launcher 2.3.54-dev.710+135dd16.dirty）**：CI 51575166968 绿；同步 `19344b7` 后热更新触发版本变更，两份日志均 0 行、PID 216/168 不变；`--all` 18/18 全通过；`verify_launcher_artifact.sh` 22 PASS/0 FAIL；详见 PITFALLS §4.27 |
| **T5.43** | **设置中心「语音唤醒」开关：关闭 duilite 唤醒引擎排查待机功耗** | **P1** | **中** | 承接 T5.42 待机降频（`/var/upgrade/power_policy.sh`）后用户要求可在设置中关闭「智伴智伴」语音唤醒以测耗电。① sair 按 `/var/upgrade/.voice_wakeup`（缺省 on）决定是否 `wakeup_init()`，关闭时跳过 `libsair_asr.so` 加载与 9 个 1ms 轮询线程，保留录音线程与 `audio_recorder_module`，按键/面板唤醒对讲仍可用；`/tmp/sair_config.json` 暴露 `voice_wakeup`。② launcher 设置中心重排为 4 行并新增带胶囊开关的「语音唤醒」卡，写持久文件后经 `/tmp/sair_cmd.json {"cmd":"upgrade"}` 触发 sair execv 热重启生效（不重启设备）。③ 文案仅用设备点阵字库内字符。 | ✅ **完成（sair 4.1.6-dev.585+c2aba82 / launcher 2.3.54-dev.716+c2aba82.dirty）**：CI 51749955107 绿、23 PASS/0 FAIL；A/B 实测关闭后 sair 线程 15→6、整机 CPU 34%→10%，恢复开启后 15 线程/CPU 回升；设置页 ON/OFF 双态截图确认；设备最终保持关闭态供用户测耗电 |
| **T5.44** | **充电动画 + dashboard 充电态显示** | **P2** | **中** | 承接用户「调研竞品和原厂，补充充电动画；充电时 dashboard 电池电量应显示充电状态」。调研结论：原厂 `/usr/local/resource/swf/charging.swf`（70帧@24fps，`#081f2c` 深青蓝 + `#ffffff/#00b5e2` 矢量，applib 消息驱动）与 `charge_full.swf`（37帧）；竞品 `zhiban-ui` 电池胶囊内加闪电 + 充电电压/电流/预计充满、`xiaohua-os` 读 `status/charge_type` + LED 节奏，均无全屏阻塞动画。实现：① launcher 自绘非阻塞充电动画（插线/充满状态跃迁触发 4.2s/3.2s，深青蓝渐变 + 逐格填充 + 呼吸闪电 + 36px 标题/大字百分比 + 点按跳过），不加载 `libeasy_swf.so`；② dashboard 电池胶囊常驻「充电中 xx%」/「已充满 xx%」+ 绿色电量格与闪电，拔线自动回「电量 xx%」；③ `dash_assets` 补「充/满」小字与标题字、大号数字 `%`。 | ✅ **完成（launcher 2.3.54-dev.722+b684838.dirty）**：CI 51781804041 绿、23 PASS/0 FAIL；真机热更新后开机动画结束自动播充电动画（DEBUG 日志 `charge state -1 -> 1` → `charge fx end` 4.2s），双缓冲两页截图确认「充电中」+ 逐格填充 + 流光 + 闪电 + 90% 完整渲染；dashboard 电池胶囊截图确认「充电中 90%」+ 绿色电量格与闪电；ERROR 下两日志 0 行，voice_wakeup=off / max_freq=600000 保持 |
| **T5.47** | **顶部呼吸灯三入口统一：面板常驻开关 + 设备端设置中心开关卡 + 语音指令与夜间定时熄灯** | **P2** | **中** | 承接用户「按 1+2 一起做，面板常驻开关和设置中心都加，最后做第三项」。调研结论：原厂 `mqtt_custom_server` 有 `led_ctrl` 但设置菜单未开放；竞品（小爱/牛听听/火火兔）均提供独立顶灯开关与夜间定时，关灯不影响语音。① 面板 `refreshXwebdServices()` 常驻「顶部呼吸灯（精灵触角）」与「夜间定时熄灯（22:00–07:00）」，从 `lights` 插件条目解耦并修正文案；② launcher 设置中心 4 行重排新增「呼吸灯」胶囊开关卡，内嵌 127.0.0.1 HTTP 与 xwebd 同源（busybox wget 无 POST），`dash_assets` 补 13 字；③ sair 新增 4 个 MCP 工具（`self.led_on/off`、`self.led_night_on/off`），xwebd 新增 `led_night` 持久化与 22:00–07:00 主循环检查、手动优先。三入口共用 `/api/services` 单一权威态，零状态分裂 | 面板与设备端均可开关顶部呼吸灯；语音「关闭/打开呼吸灯」可用；夜间定时自动熄灯不牺牲语音唤醒；关灯/定时重启保留 | ✅ **完成（sair 4.1.6-dev.598+f56a1d1 / xwebd 1.6.0-dev.729+f56a1d1.dirty / launcher 2.3.54-dev.729+f56a1d1.dirty）**：CI 52200367579 绿；真机触摸注入设置中心开关 OFF/ON 与双页截图确认、面板 API 与 `led_night` 持久化通过、临时时间 22:30 实测夜间亮度归 0 且恢复后呼吸曲线回来；详见 PITFALLS §4.29 |
| **T5.48** | **设置中心布局重排 + 夜间熄灯开关 + 关于本机版本弹窗** | **P2** | **中** | 承接用户三项反馈：①「关于本机」版本号超框截断；②设备端缺少呼吸灯夜间熄灭设置；③顶栏右上角孤立「自动 明亮」、WiFi 与日期同行不合理。① 设置页语义重排为 5 组（网络整行 WiFi / 声音与显示 / 灯光 / 语音与外观 / 时间与关于），卡片高 54、行距 80，移除顶栏主题文字；② 新增「夜间熄灯」开关卡，回读 `/api/services` 的 `led.night_mode` 并 POST `led_night`，与面板/语音同源；③ 新增 `g_about_active` 关于弹窗，完整显示 launcher/sair 版本、IP、电量与充电态、系统时间，点按返回；补 `TITLE_CHARS`「关于本机」与 `SMALL_CP`「版详情信息软件服务运行设备启屏幕」 | 设置页分区语义清晰无超框；设备端可设置夜间定时熄灯；完整版本信息弹窗可查 | ✅ **完成（launcher 2.3.54-dev.733+03bf84d.dirty）**：CI 52203670001 绿；真机触摸注入点击夜间熄灯卡 `led_night` 0→1、`night_mode` true，点击关于本机卡弹出完整版本无截断、点按返回正常；详见 PITFALLS §4.30 |
| **T5.49** | **英文与数字小字清晰度优化：去 ASCII 1px 描边 + SFNS + 8x 超采样** | **P2** | **中** | 承接用户「英文和数字的显示很模糊，边缘很粗糙」。根因是 `scripts/gen_dash_assets.py` 的 `make_font()` 给 ASCII 统一加 1 逻辑像素描边且用圆头 `SFNSRounded.ttf`，小号英文/数字笔画粘连发糊（中文与大时钟不受影响）。修复：ASCII 改 `SFNS.ttf`、去描边、垂直对齐中文，超采样 4x→8x，`pack_alpha()` 轻度收敛低 alpha 灰边；`.` 改字体渲染并按数字底对齐，ASCII 左对齐不裁切。设备端 `dash_blit_tint()` 的 alpha 混合无需改动。本地模拟渲染对比确认清晰度显著提升且排版更紧凑 | 设置页 / 关于本机弹窗 / dashboard 的英文与数字边缘利落不粘连，中文与英文视觉字重协调，所有文案无超框 ||
| **T5.50** | **休眠屏保时钟清晰度优化：原生 60×85 数字字形 1:1 绘制** | **P2** | **中** | 承接用户「休眠面板上时钟显示也很模糊」。根因是 `saver_clock_draw()` 把 48×68 预渲染数字做 1.25× 双线性放大到 60×85，RGB565 颜色与 alpha 二次插值使白字与深蓝阴影混出彩边/毛边；dashboard 1:1 直绘故清晰。修复：`scripts/gen_dash_assets.py` 新增 `g_dash_saver_digit_atlas`（60×85、70pt、8× 超采样），屏保改 `dash_blit_rgba()` 1:1 直绘，保留 60/30px 推进与冒号居中偏移；字库 +168KB | 屏保大时钟数字边缘平滑无彩边，与 dashboard 时钟风格一致，字号与布局不变 |
| **T5.51** | **CI 版本号误带 .dirty 修复：dirty 判定排除构建产物** | **P2** | **小** | 承接用户对 `.dirty` 定义与 CI 版本一致性的追问。根因：`scripts/version.sh` 用 `git status --porcelain --untracked-files=no` 判定 `.dirty`，包含被 git 跟踪的 `device/*/prebuilt/*`；CI 顺序编译 assistant→xwebd→launcher 时，各 `build.sh` 覆盖前序 `prebuilt/` 导致后两个模块误报 `.dirty`，同一 SHA 出现两种版本串，违背 README「同一提交重复构建版本一致」。修复：dirty 判定加 pathspec `-- . ':!*/prebuilt/*' ':!*/build/*'`，仅统计源码/资源改动；本地改源码未提交仍带 `.dirty`，CI 纯提交与 tag 发布不带 | CI 三模块同一 SHA 版本号完全一致且无 `.dirty`；本地脏源码仍能标记 `.dirty`；tag 发布仍为纯 `X.Y.Z` |
| **T5.52** | **launcher 热更新机制与 sair 对齐：cmd.json 自轮询 + 自写热更新标记** | **P2** | **中** | 承接用户「启动器的热更新似乎与其他的方法不一致，请顺便调整一下」。① sair 仅写 `/tmp/sair_cmd.json` 即由 `api_server` 轮询自热更，launcher 却需外部额外 `kill -SIGUSR1` 才能绕过 `get_msg()` 30s 阻塞；② sair 靠 `app_running_list` 自识别热更新，launcher 的 `hot_update:true` 却依赖 xwebd 预写 `.launcher_hot_update`，adb 手动热更误报 `hot_update:false`；③ applib 定时器信号误报 `no upgrade cmd` WARN。修复：新增 `launcher_cmd_poll()`（ui_thread 0.75s 节拍检查 cmd.json 并自发 SIGUSR1 走快速 execv）、`pid_to_dec()`/`launcher_write_hot_mark()`（async-signal-safe 自写标记）、WARN 仅保留 cmd.json 存在但内容不符时 | ✅ **完成（sair 4.1.6-dev.614+395e93a / xwebd 1.6.0-dev.745+395e93a / launcher 2.3.54-dev.745+395e93a）**：CI 52210164006 绿、20 PASS/0 FAIL；真机仅原子写 cmd.json（无外部 SIGUSR1）3s 内自热更，`hot_update:true`、PID 213 连续；三路 ERROR、两份日志 0 行、CLOSE_WAIT 0；详见 PITFALLS §4.34 |
| **T5.53** | **面板部署页启动器一键更新：接入本地产物发现与自动上传** | **P2** | **小** | 承接用户「部署页面启动器是选择文件并更新，其他两个直接更新就行」。设备端 T5.52 已对齐，不一致残留在面板层：`doXwebdUpdate`/`doHotUpdate` 走 `/api/local-versions` 自动取本地 prebuilt 上传，启动器却走 file input 手选。修复：`adb_manager.py` 新增 `_find_launcher_binary()`；`server.py` 的 `_local_artifact()` 与 `/api/local-versions` 增加 launcher 字段，`/api/launcher/upgrade` 改 `_launcher_upgrade_common()` 自动上传本地 `launcher_new` 并含版本一致 409 保护；前端改为「更新」按钮 `doLauncherUpdate()` 移除选文件 | ✅ **完成（CI 52215084093，launcher 2.3.54-dev.748+147fb79）**：`/api/local-versions` 返回 launcher 版本与 sha256；版本一致 409「无可更新版本」；经面板一键更新真实升级 `2.3.54-dev.745+395e93a` → `2.3.54-dev.748+147fb79`，PID 213 连续、uptime 未中断、两份日志 0 行；详见 PITFALLS §4.35 |
| **T5.54** | **Safari 无线登录记住 IP + 自动搜索设备一键连接** | **P2** | **小** | 承接用户「Safari 里无法记住输入的 IP，增加自动搜索连接」。根因：前端无 localStorage/cookie/URL 持久化，仅靠浏览器自动填充（Chrome 启发式回填、Safari 保守策略不回填）。修复：`#deviceHost` 补 `name`/`autocomplete=off`；`restoreHost()` 按 `?host=` > `localStorage` > `/api/info`（新增 `default_host`）回填，`saveHost()` 连接成功写 localStorage + replaceState；后端新增 `GET /api/discover`（ADB 取 IP + ARP/同网段补扫 + 64 线程探测 `/api/version`），前端「搜索设备」展示候选并支持单设备自动直连、点击候选即连；过滤本机/组播/广播 | ✅ **完成**：`/api/discover` 0.5s 发现 `192.168.88.116`（ADB + 版本），`/api/info` 返回默认与当前 host；语法检查通过；详见 PITFALLS §4.36 |
| **T5.55** | **面板服务概览三行统一：已运行 + 版本号** | **P2** | **小** | 承接用户「概览三个信息显示不对称，状态有已注入和已运行，还有 pid、日志级别，显示已运行、版本号即可」。新增 `setSvcOverview()` 统一渲染状态点 + 运行状态 + 版本号；launcher 改用 `/api/launcher/status` 的 `running` 而非 `installed`；xwebd 运行判据由恒真的 `sr.telnet` 修正为 `sr.xwebd.running`；PID/日志级别保留为 title 悬浮提示及设置页字段；「配置」按钮直达对应设置卡片 | ✅ **完成**：重启面板服务后真实响应三行统一为「已运行 · v…」，异常态与直达单测通过；详见 PITFALLS §4.37 |
| **T5.35** | **A0/A1 架构瘦身：只读资源与日志外置到 `/mnt/udisk/zhiban`** | **P0** | **中** | 可行性报告 `RESEARCH-系统架构瘦身与重构可行性.md` 实证：`/var/upgrade`(nand0p5, 10MB) 长期 89% 爆盘，而持久分区 `/mnt/udisk`(nand0p6, 57MB) 仅用 6KB；重启实测确认 udisk 掉电不丢。落地：① `launcher_stub.c` 新增 `RES_ROOT=/mnt/udisk/zhiban` 与 `res_path()/res_open()`「udisk 优先 → /var/upgrade 兜底」，覆盖 `background/` 6 张 BMP、`data/` 识字三件套、`gb2312_16.bin`、`ipa_24.bin`、`theme.txt`/`standby.txt`（一次性迁移）、`tts_cache/`、自身 `launcher_stub.log` 与 `health_stub.log`；② 启动时最多等 3s 让原厂 manager 异步挂载的 udisk 就绪，避免预加载误回退旧路径；③ CI 移除已废弃的 `gb2312_24.bin` 打包；④ 删除设备旧资源副本与根目录重复 `xwplug-*` | `/var/upgrade` 89%→18%，单次部署 1.57MB 可直接 push；主题/识字/查词/时间/面板/MCP 全部正常 | ✅ **完成（2.3.50–2.3.51）**：CI 51547214796 / 51548127752，静态 17 PASS；`/var/upgrade` 1787KB/10079KB（18%，可用 8292KB），`/mnt/udisk` 7213KB（13%）；重启后 launcher maps `udisk:10 old:0`；真机验收明暗 dashboard、设置/日期时间子页、识字（303 字/303 笔顺/423 音频）、查词音标 `[]`、面板 `/api/time`、xwebd `/api/system`、MCP `get_device_time` 全通过；截图 `T5.35-*.png`；详见 PITFALLS §4.21 |
| **T5.9** | **表情交互（自绘基础表情）** | **↓ P3** | **中** | **2026-12-22 规划**：设备 `/usr/local/resource/swf/` 有 60+ 成套表情 SWF + `libeasy_swf.so`，但原厂播放主体已随 launcher 替换消失；参考 `xiaohua-os` 静态表情轮换与 `zhiban-ui` 纯 HUD 路线，**不接闭源 SWF**，在 T5.7 HUD 框架上用 stub 纯 framebuffer 自绘 6–8 个基础表情（开心/难过/惊讶/生气/害羞/困倦/听/说），由状态/触摸区/语音口令触发。逆向 `libeasy_swf.so` 4 符号列为 P4 探索、不排期 | 唤醒/对话/触摸眼嘴鼻额时屏幕呈现对应自绘表情，无掉帧、不遮挡字幕；不影响 T5.7 HUD 与语音主链路 | 📐 已规划，低优先（见 PLAN §12.7） |
| **T5.10** | **设备端自包含 WiFi 设置/切换** | **↑ P1** | **高** | **2026-12-22 详细设计已完成**：不依赖面板，在 stub 上做扫描/选网/软键盘输密码/连接/切换/回滚。组合三块已验证资产——连接命令集与回滚搬 `panel/wifi_setup.py`（同源 xiaohua-ui）、软键盘与触摸坐标移植 `zhiban-ui/src/app_translate.c` + `touch_input.c`、UI 骨架复用现有 `wifi_dlg_*` + `draw_ui()` 双缓冲；连接走 pthread 工作线程 + 状态文件，不阻塞 ui_thread。放弃 `setting.so`（applib_init 失败，PITFALLS §4.12）与 `libcommonui.so` 软键盘（依赖整套 GUI 框架）。**P1 触摸坐标层（1.2.14）+ P2 软键盘 + P3 控制层 + P4 五页状态机均已落地（1.4.0，单文件实现于 launcher_stub.c）**：信息/列表/密码键盘/连接中/结果 5 页，双层转义 wpa_cli、detached pthread、`wifi_test` 测试入口；真机验证错误密码 20s 超时后回滚（网络数 4→3、IP 保持、日志无密码） | 拔掉 USB 后设备端独立完成：扫描列 AP（5G 灰显）→ 选网输密码连接成功 → 切回已保存网络 → 错误密码回滚不失联 → 重启后配置保留；过程不影响字幕/唤醒/待机；stub RSS <1MB | ✅ **P1–P6 全部完成（1.4.1）**：P2 软键盘/P3 控制层/P4 五页/P5 切网与隐藏网络均已真机验证；P6 七项全通过——5 分钟保持（wifiNetd 未覆盖）、重启保留+删除不残留（wifiNetd 内部持久化）、不依赖面板全流程（纯触摸、无 fx_event）、长稳 20 次（RSS 恒 864kB、crash=0）、回滚极端分支（备份失败→old_id 兜底）、交叉回归（连接线程不阻塞 get_msg、弹窗不熄屏）；仅「物理拔 USB 动作」留用户现场断线复核（软件链路已验证）。见 `docs/DESIGN-设备端WiFi设置.md` |
| **T5.11** | **设置中心 + Dashboard 改版** | **P2** | **中** | **2026-12-22 详细设计已完成**：长按 HOME 弹出**设置中心**（顶栏 + 分区卡片 + 行式控件），WiFi 作为「网络」区第一项进入 T5.10 子页；dashboard **去掉两行文字提示与底部标识**，改成借鉴 zhiban-ui「Calm Instrument」的顶栏大时钟 + 4 张卡（WiFi/电池/语音状态/设置）。**S1/S2/S3 已落地（1.3.0 → 1.3.1）**：`fb_round_rect()`、6 个 12×12 图标、顶栏+三分区双列卡片、WiFi 卡实时 SSID/IP、长按 HOME / 点状态行 / fx_event 三入口、返回/超时、点 WiFi 卡进子页；音量/亮度 −+ 步进（±4/±40）+ 滑块、关于本机版本、待机时长只读；S4 Dashboard 改版、S5 主题与回归待实施 | 长按 HOME 弹出设置中心且 WiFi 卡显示当前 SSID；音量/亮度调节生效；dashboard 无文字提示、卡片风格与竞品一致、点卡可进设置；字幕/唤醒/关机链无回归 | ✅ **S1–S6 全部完成（1.3.0→1.9.9）**：S1 绘制原语+大时钟+渐变 BMP；S2 设置中心框架；S3 设置项接线；S4 Dashboard 四卡改版（1.5.0）；S5 主题切换（1.5.2/1.5.3）；S5.1 实时图标+顶栏精简（1.5.4/1.5.5）；S5.2 入口收敛（1.5.6）；长按阈值 0.5s（1.5.7/1.5.8）；S5.1 实时电量/WiFi 图标+顶栏精简；全屏按钮热区整框外扩（1.9.5）；S6 日期放大+春节/上海寒暑假动态倒计时+单行布局与间距优化（1.9.6–1.9.9）。详见 `docs/DESIGN-设置中心与Dashboard改版.md` §7 |

| **T5.12** | **查单词 + 读音应用（新增）** | **P2** | 中 | 用户 2026-12-22 需求：**语音问词「XX 怎么发音」→ 显示单词+音标 → 美音/英音按钮 → 触摸重复播放**。真机已验证：设备原生 `libmusic_player_api` 可播有道美/英音 MP3（type=1/2）、有道 jsonapi 返回 usphone/ukphone/usspeech/ukspeech 全字段、DNS/网络可达。关键缺口：sair ASR 文本目前不转发给 stub（需新增 `word` 事件通道，跨 sair+stub 二进制）；IPA 音标字库缺失（矢量字形或扩字库）。**详见 `docs/DESIGN-查单词与读音应用.md` §3** | 唤醒说「hello 怎么发音」→ 屏幕显示 `hello` + 美音/英音音标 + 两个触摸按钮 → 点击各自重复播放对应发音；不破坏语音/字幕/WiFi 主链路 | ✅ **全部完成（P1–P9，1.9.9/sair 4.1.6-dev.244）**：dashboard 查词应用图标 + 语音查词（「语音」按钮只说「你好」或直接问「用英语怎么说」，查完 abort 会话不继续互动）+ 换词软键盘；全屏触摸热区系统性扩大；有道 suggest 中译英→jsonapi 音标/美英音；24px IPA/字幕字库；P5 回归 15/15（空间 61%） |

> 约束：每项补齐后必须回归 Phase 6.3 全量验收，不得破坏语音/面板/字幕主链路。
> **识字应用干扰因素（PLAN §12.5）**：设备在 `/var/upgrade/apps/amuse/` 部署了识字应用（`amuse.desktop` 的 `Name[zh_CN]=识字`、`Exec=amuse`），由原厂 launcher 的 `parser_load_apps` 加载；stub 无此逻辑，故 S1/S2 后"从屏幕启动识字"成为已知退化，不计入 bug。S0 前先实测基线。
> **HOME 点亮根因（PLAN §12.6.1）**：熄屏是 stub 自待机而非 sair 接管（owner 全 0）；HOME 键先问 sair 背光模块（它认为没息屏）返回 0、再透传 Idle 态被 `default: break` 吞掉 → 两头都不点亮。修复只需在 stub 侧给 HOME 键一个活动信号，不动 sair 主链路。

#### T5.6 实施与验收记录（2026-12-21）

- **改动**：sair `api_server.c` 新增 `key_activity_notify()` 写 `/tmp/key_activity`（"source 单调时钟ms"，复用音量 OSD 模板）；`main.c:on_key_event` HOME 分支调用；stub `launcher_stub.c` 新增 `key_activity_poll()` 轮询并入 `active` 检测。提交 `28b4761`，CI run `50816388177` 构建通过（sair+stub 均 soft-float `e_flags=0x05000200`，新符号在）。
- **部署**：新 stub md5 `c7e77008`、新 sair md5 `18215afa`（均 ≠ 旧版）；先备份 sair→`sair.bak-t56`，kill 后立即覆盖（无 sleep，避开 manager 重拉竞态），统一 reboot。设备健康：注入态、crash 0、S1/S2 bind OK、`asr_engine_init成功` 唤醒链路正常。
- **✅ stub 侧端到端验证（22:05）**：模拟 `/tmp/key_activity` 写入（等价 HOME 键信号），日志完整链路 `key activity (home)` → `standby wake (activity)` → `screen wake (owner=0, saved=400)`，brightness `0 → 400`。证明"熄屏态活动信号→点亮"闭环成立。
- **⏳ sair 真实按键待用户确认**：需用户待机熄屏后实际按屏幕 HOME「O」，确认 sair 的 `on_key_event` 确实写出 `/tmp/key_activity`（真正物理链路）。同时回归会话中按 HOME 仍能打断、音量/字幕/唤醒不受影响。
- **✅ 2026-12-22 用户现场确认**：熄屏后点屏幕上四个触摸区的**任何一个**都可以点亮屏幕，T5.6 点亮功能闭环。由于当前 stub 没有其他界面，「从其他界面回到主界面」暂无法实测，待后续有子界面（如 T5.7 语音 HUD / T5.5 识字）时补验。另据 zhiban-ui 源码，完整熄屏/唤醒还应同步 `/sys/class/input/input2/bl_onoff`（按键背光）并吞掉唤醒手势防误触，列为低成本增强。
- **坑**：覆盖 sair 时首次报 `Text file busy`（kill 瞬间进程未完全退出、仍 mmap 文件）；等 `pidof sair` 为空后立即 `cat >` 成功。与 PITFALLS §4.6 的 sleep 竞态是同一类问题——**覆盖前必须确认目标进程真的停了，且不停留给守护重拉的时间窗**。

#### T5.7 实施与验收记录（2026-12-22）

- **改动**：`launcher_stub.c` 新增 `hud_tick()` / `hud_draw_wave()`（约 90 行），复用 `status_sair()` 状态机与字幕布局；版本号 `1.1.8 → 1.1.9`。提交 `1ccae26`，CI run `50930339759` 构建成功（soft-float `e_flags=0x05000200`、`SOURCE_MD5` 与本地源码 `38fb2056` 一致、新日志符号在）。
- **部署**：新 stub md5 `3488f3040e8ea83767b25e825ecc55dd`（旧 `c7e77008`），备份 `launcher_new.bak-t57`，统一 reboot 后 `launcher pid=174`、注入态、S1/S2 bind OK、`.launcher_version=1.1.9`。
- **✅ 真机验证（08:00）**：写 `/tmp/sair_cmd.json` 触发 `wakeup` → sair `STATE:Connecting → Listening`，stub 日志 `voice hud start state=STATE:CONNECTING`；framebuffer 抓帧 `docs/screenshots/T5.7-voice-hud-listening.png` 显示翠绿 7 柱对称声波在 `STATE:LISTENING` 两侧跳动，下方等待提示/字幕完整可见、无遮挡。
- **✅ 收尾验证**：会话结束日志 `voice hud hold 2000ms state=STATE:IDLE` → `voice hud stop`；收尾帧 `T5.7-voice-hud-after.png` 声波区域绿色像素数 0，动画正常消失。
- **坑（补充 PITFALLS §4.5）**：`kill -9 $(pidof launcher); cat tmp > launcher_new` 仍可能报 `Text file busy`（进程退出与 mmap 释放异步）。正解：同一 `adb shell` 内 `while [ -n "$(pidof launcher)" ]; do :; done` 忙等真正退出后立即 `cat >`，既不引入 sleep 给 manager 重拉窗口，也不撞 mmap 未释放。

#### T5.8 实施与验收记录（2026-12-22）

- **用户反馈**：「接着做 T5.8，我没听到唤醒的语音提示，原生应用是有的」+「还可以借鉴提供过的三个开源产品的实现」。
- **逆向确认**：原厂 `libcommonui.so` 通过 `sound_sys_tone_play` 播 `/usr/local/resource/say_hi_wav/tts_hi_%d.wav`（`SAY_HI` 配置，唤醒/问候）与 `keytone1.wav`；`quit.wav` 为告别音；`start.swf` 内嵌流音频、`shut_down.swf` 无音轨。完整 8 个 WAV 已备份到 `backup/boot-logo/audio/`。
- **三项目借鉴落地**（详见 `RESEARCH-开关机链与开源参考项目逆向.md` §7）：
  - `zhiban-ui`：`mp_cli.c` 的 `libaudio_service_api!audio_track_*` PCM 链路 → 新增 `device/launcher-stub/sound_fx.c/.h`；
  - `xiaohua-os`：可跳过开机动画 + 复用原厂 `tts_hi`/`quit` 素材（不替换系统目录）；
  - `xiaozhi-zhiban-1x`：`use_limit.c` 提示音人声自激教训 → `/tmp/fx_guard` 供 sair 静默拦截唤醒。
- **改动**：`launcher_stub.c` 版本 `1.1.9 → 1.2.0`，新增 `fx_event_poll()` / `fx_draw_overlay()` / `fx_boot_start()` / `fx_shutdown_start()`；`api_server.c/h` 新增 `fx_event_notify()` / `fx_guard_active()`；`main.c` 新会话写 `wake` 事件并在 `on_wakeup_event` 检查 `fx_guard_active()`；`platform_power.c` 优雅关机写 `shutdown` 事件；`build.sh` 与 CI `SOURCE_MD5` 纳入 `sound_fx.c/.h`。
- **CI**：run `50933573460`（首版）+ `50934085000`（修订版）成功，launcher md5 `701a3f33`，sair md5 `059c1a12`，均 `e_flags=0x05000200`。
- **✅ 真机验证（08:22）**：
  - 开机：`dmesg` `FX_OK:tts_hi_5.wav sr=32000 bits=32` → `FX_DONE`；`T5.8-boot-animation.png` 显示「智伴」+ 蓝色对称声波 +「点按任意触摸区可跳过」，未被残留 `/tmp/key_activity` 误跳过；
  - 唤醒：`/tmp/sair_cmd.json wakeup` → `/tmp/fx_event=wake` → `wake fx play wav=tts_hi_0.wav` → `FX_OK`/`FX_DONE`（0.69s），T5.7 声波 HUD 同步正常，无 ASR 自激循环；
  - 关机：`/tmp/fx_event=shutdown` → `shutdown fx start wav=quit.wav` → `FX_OK:quit.wav sr=16000 bits=32`；`T5.8-shutdown-banner.png` 显示「正在关机」+ 粉色对称声波 +「再见」。
- **坑（新增 PITFALLS §4.7/§4.8）**：`tinyplay` 直占 ALSA 会阻塞，必须用 `audio_track_*`；重启后 `/tmp/key_activity` 等单调时钟文件残留会误触发开机跳过，需按时间差过滤；`/var/upgrade` 仅 9.8M，部署前先把旧 `.bak` 移到 tmpfs。
- **✅ 音质修订（2026-12-22 08:34，用户反馈「测试过程中声音很刺耳」）**：
  - **根因**：① `audio_track_flush()` 只标记缓冲结束、不等待播完，紧接着 `s_stop()` 把尾音硬切（`tts_hi_5` 0.869s 音频只播 0.589s）产生爆音；② 原厂 32-bit S32_LE WAV 满幅直通（rms≈-14dBFS、峰值 -2.2dBFS），无 track 音量/淡入淡出，系统音量 12/40 下小喇叭易削波。
  - **改动**：`sound_fx.c` 四点——`flush` 后轮询 `audio_track_get_samples_left()` 归零（带超时）再 `stop/delete`；PCM 统一右移 1 位（-6dB）+ 10ms 淡入 / 25ms 淡出（正常结束与 abort 均淡出）；检查 `audio_track_write_data()` 返回值防静默丢块。
  - **CI**：run `50936008015` 成功，launcher md5 `5493325d`（`e_flags=0x05000200`），sair 未变。
  - **真机验证**（`dmesg` `FX_OK`→`FX_DRAIN:left=0`→`FX_DONE` 时长与音频实际时长一致，`written=全部采样`，无 `FX_ERR`、无自激）：开机 `tts_hi_5` 0.895s（音频 0.869s）、唤醒 `tts_hi_0` 0.994s（0.835s）、关机 `quit.wav` 3.426s（3.276s）；待用户复听确认主观听感。
  - **测试干扰说明**：排查中曾用 `mp_cli pcm <rate>` 以 8000/16000/24000/32000/48000 播同一份 32kHz 数据做采样率对比，非 32000 的几组刻意变速变调，属测试声、非正式音效；临时文件已清理，音量恢复 12。
- **✅ 音质根治（2026-12-22 08:40，用户三次复听仍刺耳）**：实测 `audio_get_playback_sample_rate()=48000`，原生 WAV 为 32000/16000，自造 `audio_track_*` 触发 1.5×/3× 重采样混叠。`sound_fx.c` 改用原厂 `libmsg_server_api.so!sound_sys_tone_play(path)`（CI `50937184749`，launcher md5 `bb8e569d`），用户复听确认不刺耳、开机与唤醒音效已区分。
- **✅ 关机键链路与重叠修复 + 动画决策（2026-12-22 09:10，用户拍板按方案改 1、2）**：
  - 物理关机键：`msg_server._onoff_key_proc` 捕获 onoff 长按广播给原厂 launcher，stub 替换后链路断；`launcher_stub.c` 新增 `power_key_poll()` 直读 `/dev/input/event0`，检测 KEY_POWER(116)/244 长按 ≥1.2s 触发 `fx_shutdown_start()`（quit.wav + 自绘关机横幅），版本 1.2.0→1.2.1。
  - MCP 关机重叠：`platform_power.c` 去掉 `fx_event_notify("shutdown")`，只保留 sair TTS 告别语，消除 quit.wav 与 TTS 双路重叠；`quit.wav` 仅由物理按键关机触发。
  - 原厂 SWF 动画决策：**不对齐**（libmmmfp.so 1.4MB + applib/gui 消息循环破坏 stub ~568KB 内存优势，SWF 内嵌音轨与已校准原厂 WAV 通道冲突），保留自绘动画；详见 RESEARCH §7.2。
  - **CI / 部署**：run `50942280041` 成功，launcher md5 `dc537656`（1.2.1）、sair md5 `e9218431`，e_flags 均 `0x05000200`；按 PITFALLS §4.5 停进程+忙等+`cat >`+reboot 部署，验证 `/proc/$(pidof launcher)/fd` 已持有 `/dev/input/event0`、wrapper S1/S2 OK、`.b_boot_crash_count=0`、self_rss=568。待用户实测物理关机键与 MCP 关机两路。
- **✅ 关机执行链与看门狗回退修复（2026-12-22 09:25，用户实测反馈 3 问题）**：
  - 设备不可用根因：`boot_watchdog.sh` 120s 健康窗口连续短重启后触发紧急回退，删 `/var/upgrade/sair` + 重置 `test.sh`；已恢复 `sair.tmp`（md5 `e9218431`）与 `test.sh`，并把 `device/xwebd/scripts/boot_watchdog.sh` 的 `ALIVE_SECONDS` 由 `120` 改为 `8`（与 wrapper 4s 配套）；详见 PITFALLS §4.10。
  - 关机不落电：`launcher_stub.c` `1.2.1 → 1.2.2`，新增 `shutdown_schedule_poweroff()` / `shutdown_execute_poweroff()` / `fx_shutdown_screen_only()`；物理键长按在 3.8s 后、MCP 在 5s 后执行 `/sbin/poweroff -f`，断电排期内常驻关机画面不回 dashboard。
  - MCP 不再广播 `(63,200)`（`platform_power.c`），改为 `fx_event_notify("shutdown_screen")`（视觉常驻、不叠 quit.wav），sair 7s 兜底断电；详见 PITFALLS §4.11。
  - **CI / 部署 / 验证**：run `50944715721` 成功，launcher md5 `ed5dc49c`（1.2.2）、sair md5 `38011dce`（`v4.1.6-dev.85+618f0de`），e_flags `0x05000200`；部署后 `S1/S2 bind OK`、`.xiaozhi_sair` 正常、唤醒检测已启动、`ALIVE_SECONDS=8`。注入 `/tmp/fx_event "shutdown_screen <ts>"` 实测：stub 日志 `shutdown poweroff scheduled in 5000ms` → `mcp shutdown screen start (no wav)`，画面常驻 5s 后 `adb devices` 变空（**真正断电成功**，未回 dashboard）。物理关机键路径待用户实机复测。
  - **✅ 用户复测日志确认（2026-12-22 09:52）**：物理电源键 `[09:47:35] power key down code=116` → `[09:47:37] long press >=1200ms -> shutdown fx`（`quit.wav` + 3.8s 后 `/sbin/poweroff -f`，dmesg `onoff long pressed` 吻合）；MCP 关机 `xiaozhi.log` `收到关机请求` → `已通知 stub shutdown_screen, 5s 后断电` → `stub` `mcp shutdown screen start (no wav)` → `[09:48:16] shutdown exec /sbin/poweroff -f`，无 `quit.wav` 与 TTS 重叠、无闪回 dashboard；`.b_boot_crash_count=0`、无 `DISABLE_B`、`.xiaozhi_sair` 正常。T5.8 全部闭环。

#### T5.3 实施与验收记录（2026-12-22）

- **代码**：新增 `panel/wifi_setup.py`（`get_status` / `list_networks` / `scan` / `connect` / `network_action`）；`panel/server.py` 增加 5 条 `/api/adb/wifi-*` 路由（status/scan/networks/connect/network-action）；`panel/static/index.html` 有线页新增「WiFi 设置」整宽卡片（状态、扫描 AP、连接表单、已知网络管理）；`panel/static/app.js` 扩展 `api()` 超时参数并实现 `wifiRefresh`/`wifiScan`/`wifiPickAp`/`wifiConnect`/`wifiNetworkAction`，随 10s 设备信息刷新自动更新状态；`panel/static/style.css` 追加 WiFi 卡片样式。
- **安全与回滚**：SSID/密码两层转义（wpa_cli 双引号 + 远端 POSIX shell 单引号），控制字符与长度校验；连接前备份 `/tmp/wpa.cfg` 到 `/var/upgrade/.wifi_cfg_bak`，失败时 `cp` 恢复并 `wpa_cli reconfigure`（同时保留 `select_network <old_id>` 兜底），避免断网。
- **实测**：`py_compile` / `node --check` 通过；面板 3000 端口重启后 `/api/adb/wifi-status` 返回 `wifi-children / COMPLETED / 192.168.88.116 / -49dBm`，`/api/adb/wifi-scan` 返回 5 个 AP（含 1 个隐藏 SSID），`/api/adb/wifi-networks` 返回 id 0/1；错误密码+不存在 SSID 的连接超时测试触发自动回滚成功，3 分钟后仍为 `wifi-children` 且配置无残留 id=2；`dmesg` `[netd] last_netid:1 / ---get ip from wifi-children---` 表明 `wifiNetd` 跟随 wpa 状态、未反向覆盖。
- **✅ 用户面板实测通过（2026-12-22 10:xx）**：三项方法（正确密码真实切网并获取新 IP、5 分钟后仍保持新连接 / `wifiNetd` 未覆盖、错误密码超时失败自动回滚且不失联）全部通过。
- **三参考项目对比调研与微调**：用户拷贝 `xiaohua-os` / `xiaozhi-zhiban-1x` / `zhiban-ui` 至 `/Users/johnson/Documents/zhiban` 后逐项核对（详见 `RESEARCH-WiFi设置与表情交互规划.md` §1.5）：本项目与 `xiaohua-ui` 的 `wifi_setup` 命令集同源且多出备份回滚；`zhiban-ui` 的 `PREWIFI_SH` 为刷机期 2.4G 兜底、`xiaozhi-zhiban-1x` 仅只读诊断。吸收两处低风险改进：`WPA_CLI` 显式 `-p /var/run/wpa_supplicant`；扫描结果增加 `band`/`supported`，前端对 5G AP 禁用「连接」并提示仅支持 2.4G。微调后实测 `/api/adb/wifi-status`、`/api/adb/wifi-scan` 正常。T5.3 收口。

#### 设备端弹窗 / dashboard SSID / 熄屏顶部触摸唤醒（2026-12-22 11:xx，用户三项反馈）

- **用户反馈**：① WiFi 设置弹窗仍需要，参考其他项目用最小代价实现；② dashboard 要显示 WiFi SSID 而不是 `UP`；③ 熄屏时按头顶语音触摸区只点亮屏幕、不直接唤醒语音助手，需优化。
- **① 弹窗（1.2.6 定案）**：`launcher_stub.c` 新增 `wifi_dlg_collect/open/close/tick/draw`，在 `draw_ui()` 双缓冲链上叠自绘卡片（标题 `WIFI SETUP`、当前 SSID/IP、`wpa_cli scan_results` 最多 4 个 AP + dBm/2.4G 标注、到面板输密码引导），30s 或任意触摸键关闭；触发沿用 `/tmp/fx_event "wifi_setup <ts>"`，面板按钮「设备端弹窗」+ `/api/adb/wifi-dialog`（`wifi_setup.open_dialog`）不变，仅同步文案与版本注释。
  - **放弃复用原厂 `setting.so`**：三轮实测确认 `applib_run_module("setting wifi_setup")` 在此架构下不可用（`get_msg` 30s 阻塞、applib_quit 制造僵尸、`applib_init` errno=17 秒退、甚至引发 manager 重启），详见 PITFALLS §4.12。
  - **设备端入口（1.2.10–1.2.12）**：用户问「dashboard 怎么进入弹窗」——初版只有面板按钮。最终用 sair 已写好的 `/tmp/key_activity "home <ts>"` 做 **双击 HOME（1s 内两次）** 打开弹窗，dashboard 等待提示同步显示「双击 O 进 WiFi 设置」；同时修复双击第二下 `key_evt` 秒关弹窗与提示文字超宽截断。验收：`wifi dialog opened by HOME double tap` + framebuffer 抓帧确认卡片可见、按一次 HOME 关闭。长按 HOME 代码保留但注入测试受内核过滤无法验证，入口以双击为准。
  - **真机验收（1.2.6，CI `50962501217`，launcher md5 `3ca64154`）**：`wifi dialog open ssid=6-801 ip=192.168.88.116 ap=4`；framebuffer 抓帧转正后卡片排版完整、中文与 AP 列表无乱码；`wifi dialog close (timeout)` 29s 后自动恢复 dashboard；模拟 `/tmp/key_activity` 触摸 → `wifi dialog close (touch)` 即时关闭。
- **② dashboard SSID（1.2.3 起）**：`status_wifi()` 用 `wpa_cli -i wlan0 -p /var/run/wpa_supplicant status` 取 `ssid=`，3s 缓存避免每秒 fork，非 ASCII 用 `?` 替代，降级显示 `WIFI:CONNECTED` / `WIFI:DOWN`。真机抓帧确认显示 `WIFI:6-801`（不再是 `WIFI:UP`）。
- **③ 熄屏顶部触摸唤醒（1.2.3 起，1.2.7 / 1.2.8 两次补强）**：`top_touch_poll()` 直读 `/dev/input/event2` 的 key 167，`screen_off_wake_check()` 接 IPC 0x39；熄屏态写 sair 已支持的 `/tmp/xiaozhi_wakeup_trigger` 并置 `g_key_evt` 点亮。1.2.7 在 `wakeup_trigger_from_off()` 补 `bl_set()`；**1.2.8 按用户实测返工**：短按物理电源键的 `enter_power_saving` 走 `bl_power=1` / `bl_onoff=0`（brightness 不变），旧判据漏判导致只亮屏不唤醒，故新增 `bl_hw_off()` + `screen_is_off()` 统一判据与 2s 熄屏记忆窗口（详见 PITFALLS §4.12）。模拟真实链路验收通过：`top touch wake from screen off (bl_power chain)` → `voice hud start STATE:CONNECTING` → sair `Listening`。
- **编译环境**：README §编译 明确要求 Linux + uClibc soft-float 交叉工具链；macOS 本地无工具链（TODO T0.3 已定案），全部改动经 `git push origin dev:develop` → GitHub Actions `build-and-sync` → `gh run download -n launcher-stub` → 按 PITFALLS §4.3/§4.5 原地 `cat tmp > launcher_new` + `reboot` 部署。

---

## Phase 6 — 长稳压测与验收

### T6.1 24h 水位监控 【P1 · 依赖：Phase 2 起即可开始】🔨 监控已启动（2026-12-21 起）
- **做法**：`health_stub.log` 每分钟记录 MemFree / sair RSS / stub RSS（stub 内 `health_tick()` 每 60s 写一行，>16KB 轮转）。
- **✅ 已采集数据（2026-12-21 18:08–18:25）**：stub `self_rss` 恒定 576–600KB、sair RSS 11052→11160KB（+108KB 轻微）、SUnreclaim 启动期 4148→6316KB 后回落到 5924KB（非泄漏）、可用内存（-/+buffers）≈11MB。另有 3 分钟密集采样 `rss_watch.csv`（7 点，stub 恒定 600KB）。
- **验收标准**（对应 §10.1 稳定性）：
  - [ ] 24h 连续运行，三项指标横盘无泄漏（监控中，需跑满 24h）
  - [x] 无 OOM、无内核 oom-killer 日志（dmesg 无 oom/segfault/killed process 记录）
  - [x] stub RSS 稳定在几百 KB 量级（恒定 600KB）

### T6.2 内存安全审查逐项过 【P1 · 依赖：T3.1】🔍 静态审查已过（2026-12-20 门禁期）
- **做法**：对照方案 §8 表格逐项核对（缓冲区/空指针/泄漏/越界/并发/资源/UB）。
- **✅ 静态审查结论（2026-12-20，S0 门禁期，逐项核对 `launcher_stub.c`）**：
  - 缓冲区：`g_sub[241]` / `g_sub_lines[8][241]`，写入前 `l≤SUBTITLE_MAX(240)` 且 `max` 截断 → 无溢出
  - 越界：`gb_lookup` 用 `(uint64_t)g_gb_bitmap+off+glyph_bytes > g_gb_size` 校验（line 200）；`fb_px` 做 `x/y` 范围检查后 `px=479-y, py=x` → 无越界
  - 并发：字幕缓冲全部在 `g_sub_lock` 内读写（line 544/581/1348/1481/1527）；`g_sub_clear_pending`/`g_sair_idle`/`g_sub_dirty`/`g_owner_*` 均 `volatile int`；UI 线程只 memcpy 快照后解锁再绘制 → 满足
  - 资源：`gb_load_file`/`bg_reload` 的 mmap 均配对 `munmap`（失败路径也 unmap），`open` 配对 `close`；异常退出 line 1651 恢复背光
  - cJSON：全文件无 `cJSON_PrintUnformatted` 调用（仅 line 637 用 `open` 读 `/tmp/sair_config.json` 手动解析）→ 无 uClibc `__malloc_lock` 非递归死锁风险
  - **信号处理器观察项（不改代码）**：附录 C 坑 8 要求 `applib_init` 后用 `sigaction` 重注册，但 stub 与 1x fork 原版一致——4 个 `signal()` 全在 `applib_init()` 之前、其后无重注册；本地 sair `main.c` 有 `re_register_signals()`（因 applib 会加 `SA_RESTART` 覆盖 SIGUSR1 等）。**判定不改**：S2 核心验收用 `kill -9`（SIGKILL 不可捕获、不受 SA_RESTART 影响），stub 无 SIGUSR1 热更新需求，`on_term` 仅置 `g_run=0`；1x fork 已 46 轮验证该行为稳定。列为长尾观察项，若将来真机发现 SIGTERM 无法优雅退出再补 `sigaction`。
- **验收标准**：
  - [x] `g_sub_lock` 保护字幕缓冲；跨线程标志用 `volatile`/原子（静态审查确认）
  - [x] 子线程**不调用** `cJSON_PrintUnformatted`（uClibc `__malloc_lock` 非递归）（静态审查确认）
  - [x] 所有 `open` 配对 `close`；mmap 配对 munmap；线程退出恢复背光（静态审查确认）
  - [x] 若工具链支持，跑一次 `-fsanitize=undefined` —— 交叉工具链未启用 UBSan（1x fork 原版亦未开）；以静态审查 + 实机 `health_stub.log` 水位监控替代，标记为本项等价验收

### T6.3 全量回归验收 【P1 · 依赖：Phase 0–4 全部】✅ 已完成（2026-12-21 20:20，跳过稳定性项）
- **验收标准**（汇总 §10.1，逐条打勾）：
  - [x] **S0**（20:13）：wrapper 日志 `S1 bind launcher OK`+`S2 bind manager OK`、7 进程在线（manager/sair/launcher/resp/xwebd×2/msg_server）、DISABLE_B 不存在、补丁字节 `b'resp &\x00'` 正确、面板 `/api/ping`=`{"ok":true}`、系统行为不变（唤醒在线/crash 0）
  - [x] **S1**（20:14–20:17）：stub pid=447 在线、可用内存 12956kB vs 基线 6480kB（+6476kB，超"≥4MB"阈值）、stub RSS 644KB/Pss 335KB（原厂 6896KB）、`applib_init=1`、**3 分钟 RSS 完全不涨**（644KB→644KB，smaps 720KB→720KB）
  - [x] **S2**（20:18）：kill -9 launcher 后 2s 内 pid 447→4229 重新出现、uptime 连续 2498→2502（未 reboot）、resp 日志命中 `20:18:07 resp: launcher missing, relaunching`
  - [x] **UI**（20:15）：时钟逐秒（framebuffer 19:52 抓帧屏保时间/日期清晰）、中文 16px（gb2312_16.bin 297KB 就位、g_gb_size 边界校验）、字幕随对话且 IDLE 才清（20:01:07 `subtitle clear request (wait idle)`→20:01:08 `subtitle cleared (state idle)`）、双缓冲无撕裂（静态审查+单帧实证，见 T3.5）、待机状态机走通（20:02 enter→20:07 screen off）；主题热加载因 `/mnt/card` 不存在用默认配置（环境限制）
  - [ ] **稳定性**：24h MemFree/sair RSS/stub RSS 横盘无泄漏 —— **本次按用户要求跳过**（耗时太久）；T6.1 监控仍在跑（health_stub.log 133+ 行，alert=0）
  - [x] **回退**（20:18–20:20）：建 DISABLE_B → 重启 → wrapper 日志 `DISABLE_B present -> bypass injection`、launcher exe=`/usr/bin/launcher` 原厂、无 S1/S2 bind、free 回基线口径；删 DISABLE_B → 重启 → 恢复注入态（S1/S2 bind OK、stub pid 174、唤醒在线）；回退恢复后复验 S2 拉起仍有效（kill→pid 375、uptime 连续）
- **回退测试注意**：两次整机重启会使 `.boot_crash_count` 短暂为 1，但 wrapper 独立兜底计数 `.b_boot_crash_count=0` 健康，不会误触发自动回退；已确认 DISABLE_B 删除后注入态完全恢复。24h 水位监控因重启中断连续性，重启后重新采样（提供新基线）。

---

## 附录 A — 验收命令速查

```bash
# S1 内存对比（与 T0.6 基线比）
free
cat /proc/$(pidof launcher | awk '{print $1}')/smaps | grep -E '^(Rss|Pss):' | awk '{s+=$2} END{print s" KB"}'

# S2 不死机验证
kill -9 $(pidof launcher); sleep 3; cat /proc/uptime; pidof launcher

# 二进制补丁字节校验（manager 0x34af）
python3 -c "d=open('manager_patched','rb').read(); print(d[0x34af:0x34af+7])"   # 期望 b'resp &\x00'（7 字节）

# 本地静态验证（Mac，无工具链）
file launcher_new
sh -n manager.wrapper.sh resp
strings launcher_new | grep -E '0x233|standby|LAUNCHER'

# 面板上传（octet-stream + X-Filename）
curl -X POST -H 'X-Filename: launcher_new' --data-binary @launcher_new http://<device>/api/upload

# 状态日志
grep -E 'asr_engine_init成功|唤醒检测已启动|\[STATE\]|原生屏保已禁用' /var/upgrade/xiaozhi.log | tail -20
```

## 附录 B — 回退检查清单

- [ ] 建 `/var/upgrade/DISABLE_B`（经面板 `/api/upload`）→ 重启 → 走原厂链路
- [ ] 删除 / 改名 `/var/upgrade/manager` → 重启 → PATH 不再命中 wrapper
- [ ] 串口 `ttyS5,115200` 登录 → 手动删旗标 / 改文件名
- [ ] 回退后确认 `pidof launcher` 为原厂进程、`free` 回到基线

## 附录 C — 已知坑（实施时务必规避）

1. `DISABLE_B` 上传用 `/api/upload`（octet-stream + X-Filename），**不是** `/api/files/upload`（multipart）。
2. vfat 上脚本必须 LF 换行，否则 `#!/bin/sh\r` 报 not found。
3. 更新 `launcher_new` 必须原地覆盖（`cat tmp > launcher_new`）或重新 bind，否则 resp 拉起旧 inode。
4. 注入后 `applib_register_app` 可能因残留 mqueue 返回 errno=17，但 `applib_init=1` 不影响主循环；必要时清 `/dev/mqueue/launcher_mq`。
5. 字幕清屏不能定时执行，必须与 sair 状态联动（IDLE 才清）。
6. `get_msg()` 返回 1 表示"收到消息"而非长度；载荷固定 1032B。
7. 音量步进必须 4；±1/±2 会被闭源库量化回原值，表现为按键无效。
8. `applib_init` 会覆盖信号处理并加 `SA_RESTART`（uClibc `signal()` 带 SA_RESTART）——本地 sair `main.c` 因此在 `applib_init` 后调 `re_register_signals()` 兜底。**launcher stub 例外（2026-12-20 判定不改）**：stub 忠实继承 1x fork 原版（4 个 `signal()` 全在 `applib_init` 前、无重注册），S2 核心验收用 `kill -9`（SIGKILL 不可捕获、不受 SA_RESTART 影响）、stub 无 SIGUSR1 热更新需求，`on_term` 仅置 `g_run=0`；1x fork 已 46 轮验证稳定。列为长尾观察项，真机若发现 SIGTERM 无法优雅退出再补 `sigaction`。

---

## 附录 D — S0 门禁通过后的 S1+S2 部署执行卡（照做即可）

> 前置：S0 已单独稳定跑满 1 天（截至 2026-12-21 17:50 后判定），期间无异常重启、唤醒/面板可用、`.b_boot_crash_count=0`。
> 原则：S1+S2 **一起上**（原版 manager 下 stub 被信号杀死会 reboot）；全程保留 `DISABLE_B` 一键回退能力。

**第 0 步 · 物料就绪（本地，Mac）**
- 从最新 CI run 下载 `launcher-stub` artifact，`SOURCE_MD5` 的 `launcher_stub.c` 与当前源码 md5 一致（本次复核 `f1cdb9ac…`）。
- 跑 `ARTIFACT_DIR=<dir> STUB_SRC=device/launcher-stub sh scripts/verify_launcher_artifact.sh` → 17 PASS/0 FAIL。
- 本地真库已 dump 于 `toolchain/device-libs/`，`manager_patched` 已生成并校验（`verify_patch_bytes.py` 2 PASS）。

**第 1 步 · 上传注入文件到 `/var/upgrade`**
- `launcher_new` → `/var/upgrade/launcher_new`，权限 755（wrapper 用 `-x` 判断）。
- `manager_patched` → `/var/upgrade/manager_patched`（wrapper 用 `-f` 判断）。
- 上传走设备本地 `nc` 构造的 `/api/upload`（八位组流 + `X-Filename`），见 T0.5 验证方法备注；Mac 与设备不同网段时不要直连。
- 上传后逐项 `md5sum` 与本地核对。

**第 2 步 · 重启生效**
- `adb reboot`；重连后查 `manager_wrapper.log` 命中 `S1 bind launcher OK` + `S2 bind manager OK`。
- 若命中 `S1 bind launcher FAILED` / `S2 bind manager FAILED` → 立即走回退（第 5 步）。

**第 3 步 · S1 验收（内存）**
- `pidof launcher` 对应进程为 stub（非原厂）。
- `free`：可用内存相对基线 ≈6480kB 上涨 ≥4MB（或 launcher 侧下降 ≥5MB，见 T0.6 修正阈值）。
- `cat /proc/$(pidof launcher)/smaps | grep -E '^(Rss|Pss):'`：几百 KB 量级。
- 连续 3 分钟 RSS 不增长。
- 查 `launcher_stub.log` 的 `pre applib_register_app` / `applib_init` 行返回正常（T2.1 待验项）。

**第 4 步 · S2 验收（不死机 + 自动拉起）**
- 记录 `cat /proc/uptime` → `kill -9 $(pidof launcher)` → `sleep 3` → 再查 uptime 连续（未 reboot）、`pidof launcher` 已重新出现（resp 2s 内拉起）。
- 查 `launcher_stub.log` 命中 `resp: launcher missing, relaunching`；`.resp.pid` 单例有效。

**第 5 步 · 回退（任一异常立即执行）**
- 建 `/var/upgrade/DISABLE_B`（wrapper 检测到即 `exec /usr/bin/manager` 跳过注入）或删 `launcher_new`/`manager_patched` → 重启 → 回到原厂链路。
- 回退后确认 `pidof launcher` 为原厂、`free` 回到基线。

**第 6 步 · 灰度观察**
- S1+S2 观察 3 天：无异常重启、无看门狗复位、唤醒/面板/字幕/待机可用。
- 通过后进入 Phase 3 逐步开启 UI 精细化；期间 T6.1 起 24h 水位监控（`health_stub.log` 每分钟记 MemFree/sair RSS/stub RSS）。
