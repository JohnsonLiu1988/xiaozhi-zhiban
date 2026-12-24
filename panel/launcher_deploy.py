"""
launcher_deploy.py — 启动器（launcher-stub）部署 / 回滚 / 原厂切换

设计移植自 1x fork 的 panel/deploy_manager.py（备份 → 校验 → 原地覆盖 → 失败自动回滚
+ 状态查询），但**通道改为本地 adb**：
  - fork 用 telnet + SSH 远程编译；本项目构建走 GitHub Actions，面板不负责编译，
    只负责把已构建好的二进制「上传 + 校验 + 部署」。故不照搬 fork 的编译/通道机制。
  - 设备文件操作（md5/cp/cat/kill）复用 adb_manager._adb 走 adb shell。

设备路径约定（T5.39 与语音助手对齐，见 docs/LAUNCHER_REPLACE_TODO.md）：
  /var/upgrade/launcher_entry      固定启动入口（开机 bind 到 /usr/bin/launcher，内部 exec /var/upgrade/launcher）
  /var/upgrade/launcher            当前 launcher 二进制（对齐 /var/upgrade/sair，运行期可自由 rename 热替换）
  /var/upgrade/launcher_new        CI 构建产物 / 待更新包（对齐 /var/upgrade/sair_new）
  /var/upgrade/launcher.tmp        上传暂存
  /var/upgrade/launcher_backup     旧版备份（回滚用，对齐 /var/upgrade/sair_backup）
  /var/upgrade/manager_patched      patched manager（wrapper bind 到 /usr/bin/manager）
  /var/upgrade/manager_patched.tmp  上传暂存
  /var/upgrade/manager_patched.bak  旧版备份
  /var/upgrade/DISABLE_B            存在 → wrapper 跳过注入走原厂；删除 → 恢复注入
  /var/upgrade/.launcher_version    版本标记（对齐 /var/upgrade/.xiaozhi_version）
  /var/upgrade/.b_boot_crash_count  wrapper 兜底短命启动计数（0=健康）

!!! 关键（PITFALLS §4.3）：launcher / manager_patched 是 bind mount 的源文件，
    有线 ADB 更新必须 `cat tmp > bin` 原地覆盖以保留 inode，绝不能 mv/rm 后重建，
    否则 /usr/bin/launcher 仍指向旧 inode，重启后仍是旧程序。
    （无线热更新走 xwebd /api/launcher/upgrade：rename 替换 + 重新 bind + cmd.json/SIGUSR1/execv）

!!! 更新二进制后必须整机 reboot 才生效：正在运行的进程已把旧代码映射进内存；
    整机重启也让 manager wrapper 重新执行 S1/S2 bind，确保注入态一致。
"""

import hashlib
import logging
import os
import re
import shutil
import tempfile

from adb_manager import _adb

logger = logging.getLogger("panel.launcher_deploy")

# 设备端路径
DEV_LAUNCHER = "/var/upgrade/launcher"
DEV_LAUNCHER_TMP = "/var/upgrade/launcher.tmp"
DEV_LAUNCHER_BAK = "/var/upgrade/launcher_backup"
DEV_MANAGER_PATCHED = "/var/upgrade/manager_patched"
DEV_MANAGER_PATCHED_TMP = "/var/upgrade/manager_patched.tmp"
DEV_MANAGER_PATCHED_BAK = "/var/upgrade/manager_patched.bak"
DEV_DISABLE_B = "/var/upgrade/DISABLE_B"
DEV_VER = "/var/upgrade/.launcher_version"
DEV_WRAPPER_LOG = "/mnt/udisk/zhiban/logs/manager_wrapper.log"
DEV_STUB_LOG = "/mnt/udisk/zhiban/logs/launcher_stub.log"
DEV_BOOT_CRASH = "/var/upgrade/.b_boot_crash_count"

# 可部署目标
TARGETS = {
    "launcher": {"bin": DEV_LAUNCHER, "tmp": DEV_LAUNCHER_TMP, "bak": DEV_LAUNCHER_BAK},
    "manager": {"bin": DEV_MANAGER_PATCHED, "tmp": DEV_MANAGER_PATCHED_TMP,
                "bak": DEV_MANAGER_PATCHED_BAK},
}

_DEPLOY_LOCK = __import__("threading").Lock()


def _md5(data):
    return hashlib.md5(data).hexdigest()


def _parse_md5(out):
    m = re.search(r"\b([0-9a-f]{32})\b", out or "")
    return m.group(1) if m else ""


def _shell(cmd, serial=None, timeout=20):
    return _adb(["shell", cmd], serial=serial, timeout=timeout)


def _device_md5(path, serial=None):
    r = _shell("md5sum %s 2>/dev/null" % path, serial)
    return _parse_md5(r.get("stdout", ""))


def _device_exists(path, serial=None):
    r = _shell("test -f %s && echo yes || echo no" % path, serial)
    return "yes" in r.get("stdout", "")


def _swap_command(src_name, bin_path):
    """生成原地覆盖命令：停进程释放 inode → cat 覆盖（保留 inode）。

    !!! 必须停进程再覆盖：运行中的进程已把可执行文件映射进内存，Linux 下
        直接 `cat > bin` 会报 `Text file busy`（实测确认）。
    !!!必须先停 resp：否则 kill launcher 后 resp 会立刻用旧 inode 重拉，仍占用文件。
    !!!用 cat > 原地保留 inode：/usr/bin/launcher 开机 bind 到该 inode，mv/rm 会断开 bind。

    !!!严禁在 kill 与 cat 之间 sleep（2026-12-21 实测踩坑）：
        patched manager 收到 MSG_LAUNCHER_HAS_EXITED 会执行 `resp &`（补丁点 0x34af），
        新 resp 立即把 launcher 重拉、重新 mmap 旧 inode。若 kill 后 sleep 1，
        这 1 秒足够 manager→resp→launcher 完成重拉，cat 仍报 Text file busy。
        正解：kill 后立刻 cat，压缩重拉窗口；实测无 sleep 时 SWAP_OK 稳定成功。
        为稳妥，杀完用 `while pidof ...; do kill -9 ...; done` 短循环压制重拉，
        但必须在同一条 adb shell 内、cat 之前完成，不能 sleep 让出时间。

    覆盖后不在此处拉起进程：从 adb shell 启动的后台进程（nohup &）会随 shell
    会话退出被杀（实测确认），无法可靠恢复 resp。统一由调用方整机 reboot，
    让 manager wrapper 按开机流程重新执行 S1/S2 bind 并拉起 launcher —— 这也是
    本项目历次部署一直采用的方式（见 docs/LAUNCHER_REPLACE_PLAN.md 附录 D）。
    """
    return (
        "cd /var/upgrade && "
        "kill -9 $(pidof resp) 2>/dev/null; "
        "kill -9 $(pidof launcher) 2>/dev/null; "
        "cat %s > %s && echo SWAPPED_OK && md5sum %s" % (src_name, bin_path, bin_path)
    )


def _local_tmp_file(data, name):
    tmpd = tempfile.mkdtemp(prefix="launcher_deploy_")
    path = os.path.join(tmpd, name)
    with open(path, "wb") as f:
        f.write(data)
    return path, tmpd


def get_status(serial=None):
    """只读查询：启动器/管理器 md5、进程、版本、注入/原厂模式、备份状态。

    一次 adb shell 拿全部字段（用 ===SEC=== 分隔），减少往返。
    """
    if not _device_exists(DEV_LAUNCHER, serial) and not _device_exists(DEV_MANAGER_PATCHED, serial):
        return {"ok": False, "error": "设备上未找到 launcher / manager_patched，可能尚未注入或仍为旧路径 launcher_new（需迁移）"}

    script = (
        "echo ===L===; md5sum %s 2>/dev/null; "
        "echo ===LB===; md5sum %s 2>/dev/null; "
        "echo ===LT===; md5sum %s 2>/dev/null; "
        "echo ===V===; cat %s 2>/dev/null; "
        "echo ===P===; pidof launcher 2>/dev/null; "
        "echo ===M===; md5sum %s 2>/dev/null; "
        "echo ===MB===; md5sum %s 2>/dev/null; "
        "echo ===D===; test -f %s && echo FACTORY || echo INJECTED; "
        "echo ===C===; cat %s 2>/dev/null; "
        "echo ===W===; tail -4 %s 2>/dev/null"
    ) % (DEV_LAUNCHER, DEV_LAUNCHER_BAK, DEV_LAUNCHER_TMP, DEV_VER,
         DEV_MANAGER_PATCHED, DEV_MANAGER_PATCHED_BAK, DEV_DISABLE_B,
         DEV_BOOT_CRASH, DEV_WRAPPER_LOG)

    r = _shell(script, serial, timeout=25)
    out = r.get("stdout", "")
    if not out:
        return {"ok": False, "error": "设备 shell 无响应: %s" % r.get("stderr", "")}

    secs = {}
    parts = re.split(r"===([A-Z]+)===", out)
    for i in range(1, len(parts) - 1, 2):
        secs[parts[i]] = parts[i + 1].strip()

    launcher = {
        "md5": _parse_md5(secs.get("L", "")),
        "backup_md5": _parse_md5(secs.get("LB", "")),
        "tmp_md5": _parse_md5(secs.get("LT", "")),
        "version": secs.get("V", "").splitlines()[0].strip() if secs.get("V", "") else "",
        "pid": secs.get("P", "").split()[0] if secs.get("P", "").strip() else "",
    }
    manager = {
        "md5": _parse_md5(secs.get("M", "")),
        "backup_md5": _parse_md5(secs.get("MB", "")),
    }
    mode = "factory" if "FACTORY" in secs.get("D", "") else "injected"

    return {
        "ok": True,
        "launcher": launcher,
        "manager": manager,
        "mode": mode,
        "boot_crash": secs.get("C", "").strip() or "0",
        "wrapper_log": [ln for ln in secs.get("W", "").splitlines() if ln.strip()],
    }


def deploy_file(data, target, serial=None, filename=None):
    """上传 + 校验 + 备份 + 原地覆盖部署。

    Args:
        data: 二进制 bytes
        target: "launcher" 或 "manager"
        serial: adb 设备序列号
        filename: 仅用于日志

    Returns:
        dict: {ok, steps:[{name,ok,detail}], md5, backup_md5, reboot_required, error}
    """
    cfg = TARGETS.get(target)
    if not cfg:
        return {"ok": False, "error": "未知部署目标: %s" % target}
    if not data:
        return {"ok": False, "error": "上传数据为空"}

    if not _DEPLOY_LOCK.acquire(blocking=False):
        return {"ok": False, "error": "已有部署/回滚正在进行，请稍候"}

    md5_new = _md5(data)
    steps = []
    tmp_local = None
    tmpd = None
    try:
        # 1) 上传本地字节 → 设备 tmp
        tmp_local, tmpd = _local_tmp_file(data, os.path.basename(cfg["tmp"]))
        r = _adb(["push", tmp_local, cfg["tmp"]], serial=serial, timeout=60)
        if not r.get("ok"):
            steps.append({"name": "上传", "ok": False, "detail": r.get("stderr", "")[:160]})
            return {"ok": False, "error": "上传失败", "steps": steps}
        _shell("chmod 755 %s" % cfg["tmp"], serial)
        steps.append({"name": "上传", "ok": True,
                      "detail": "%s → %s (%dB)" % (filename or "二进制", cfg["tmp"], len(data))})

        # 2) 上传后 md5 校验
        tmp_md5 = _device_md5(cfg["tmp"], serial)
        if tmp_md5 != md5_new:
            _shell("rm -f %s" % cfg["tmp"], serial)
            steps.append({"name": "上传校验", "ok": False,
                          "detail": "设备 %s ≠ 本地 %s" % (tmp_md5[:8] or "无", md5_new[:8])})
            return {"ok": False, "error": "上传后 md5 校验不一致，未改动现有程序", "steps": steps}
        steps.append({"name": "上传校验", "ok": True, "detail": "md5 %s 一致" % md5_new[:8]})

        # 3) 备份当前二进制（原地保留旧 md5 供回滚）
        cur_md5 = _device_md5(cfg["bin"], serial)
        if cur_md5:
            r = _shell("cp %s %s && md5sum %s" % (cfg["bin"], cfg["bak"], cfg["bak"]), serial)
            bak_md5 = _parse_md5(r.get("stdout", ""))
            if bak_md5 != cur_md5:
                steps.append({"name": "备份", "ok": False,
                              "detail": "备份 md5 %s ≠ 当前 %s" % (bak_md5[:8] or "无", cur_md5[:8])})
                return {"ok": False, "error": "备份校验失败，已中止（未改动现有程序）", "steps": steps}
            steps.append({"name": "备份", "ok": True, "detail": "%s (md5 %s)" % (cfg["bak"], bak_md5[:8])})
        else:
            bak_md5 = ""
            steps.append({"name": "备份", "ok": True, "detail": "设备上无旧版，跳过备份"})

        # 4) 原地覆盖（停进程释放 inode → cat > 保留 inode）+ 校验
        r = _shell(_swap_command(cfg["tmp"], cfg["bin"]), serial, timeout=40)
        out = r.get("stdout", "")
        if "SWAPPED_OK" not in out:
            steps.append({"name": "覆盖", "ok": False, "detail": out[-160:] or r.get("stderr", "")[:160]})
            return {"ok": False, "error": "覆盖命令未确认成功，请检查设备", "steps": steps}
        if _parse_md5(out.split("SWAPPED_OK")[-1]) != md5_new:
            # 覆盖后 md5 不符：立即用备份回滚（进程已被 swap 命令停掉，可安全写）
            if bak_md5:
                _shell(_swap_command(cfg["bak"], cfg["bin"]), serial, timeout=40)
                steps.append({"name": "覆盖校验", "ok": False, "detail": "md5 不符，已自动回滚"})
                return {"ok": False, "error": "覆盖后 md5 不符，已自动回滚旧版", "steps": steps}
            steps.append({"name": "覆盖校验", "ok": False, "detail": "md5 不符且无备份"})
            return {"ok": False, "error": "覆盖后 md5 不符且无备份，请人工检查", "steps": steps}
        steps.append({"name": "覆盖校验", "ok": True,
                      "detail": "%s md5 %s" % (cfg["bin"], md5_new[:8])})

        # 5) 清理上传暂存
        _shell("rm -f %s" % cfg["tmp"], serial)

        # 覆盖后进程已停、后台 resp 无法从 adb shell 可靠恢复 → 统一要求整机 reboot
        return {
            "ok": True,
            "steps": steps,
            "md5": md5_new,
            "backup_md5": bak_md5,
            "target": target,
            "reboot_required": True,
            "message": "部署成功，需整机重启生效（wrapper 按开机流程拉起新程序）",
        }
    finally:
        if tmpd:
            shutil.rmtree(tmpd, ignore_errors=True)
        _DEPLOY_LOCK.release()


def rollback(target, serial=None, expected_md5=None):
    """从设备 .bak 原地恢复旧版。

    Returns: dict {ok, steps, md5, reboot_required, error}
    """
    cfg = TARGETS.get(target)
    if not cfg:
        return {"ok": False, "error": "未知回滚目标: %s" % target}
    if not _DEPLOY_LOCK.acquire(blocking=False):
        return {"ok": False, "error": "已有部署/回滚正在进行，请稍候"}

    steps = []
    try:
        cur_md5 = _device_md5(cfg["bin"], serial)
        bak_md5 = _device_md5(cfg["bak"], serial)
        if not bak_md5:
            return {"ok": False, "error": "设备上没有 %s（尚无部署备份）" % cfg["bak"]}
        if expected_md5 and bak_md5 != expected_md5:
            return {"ok": False, "error": "备份 md5 与预期不符: %s != %s" %
                    (bak_md5[:8], expected_md5[:8])}
        if cur_md5 == bak_md5:
            return {"ok": False, "error": "当前版本已与备份一致，无需回滚"}

        steps.append({"name": "当前", "ok": True, "detail": "md5 %s" % (cur_md5[:8] or "无")})
        steps.append({"name": "目标备份", "ok": True, "detail": "md5 %s" % bak_md5[:8]})

        r = _shell(_swap_command(cfg["bak"], cfg["bin"]), serial, timeout=40)
        out = r.get("stdout", "")
        if "SWAPPED_OK" not in out or _parse_md5(out.split("SWAPPED_OK")[-1]) != bak_md5:
            steps.append({"name": "回滚覆盖", "ok": False, "detail": out[-160:]})
            return {"ok": False, "error": "回滚覆盖失败或校验不符", "steps": steps}
        steps.append({"name": "回滚覆盖", "ok": True, "detail": "md5 %s 已恢复" % bak_md5[:8]})

        return {
            "ok": True, "steps": steps, "md5": bak_md5, "target": target,
            "reboot_required": True, "message": "回滚成功，需整机重启生效",
        }
    finally:
        _DEPLOY_LOCK.release()


def set_mode(factory, serial=None):
    """一键模式切换：factory=True 建 DISABLE_B 回原厂；False 删除恢复注入态。

    两种都需整机 reboot 才生效（wrapper 在开机时读取 DISABLE_B）。
    """
    if factory:
        r = _shell("touch %s && test -f %s && echo FACTORY_OK" % (DEV_DISABLE_B, DEV_DISABLE_B), serial)
        if "FACTORY_OK" not in r.get("stdout", ""):
            return {"ok": False, "error": "创建 DISABLE_B 失败: %s" % r.get("stderr", "")[:120]}
        return {"ok": True, "mode": "factory", "reboot_required": True,
                "message": "已切到原厂模式，需重启生效（wrapper 将跳过注入）"}
    else:
        r = _shell("rm -f %s && test ! -f %s && echo INJECT_OK" % (DEV_DISABLE_B, DEV_DISABLE_B), serial)
        if "INJECT_OK" not in r.get("stdout", ""):
            return {"ok": False, "error": "删除 DISABLE_B 失败: %s" % r.get("stderr", "")[:120]}
        return {"ok": True, "mode": "injected", "reboot_required": True,
                "message": "已恢复注入态，需重启生效（wrapper 将重新执行 S1/S2 bind）"}
