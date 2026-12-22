"""
wifi_setup.py — 面板有线 ADB 通道的 WiFi 配网模块（T5.3）

设计借鉴 xiaohua-ui 的 wifi_setup：绕开 wifiNetd 私有协议，直接通过
`wpa_cli -i wlan0` 驱动设备上的 wpa_supplicant（实测 v2.5-devel 可用），
共享 /tmp/wpa.cfg（update_config=1）与 udhcpc 取 IP。

不修改设备二进制、不触碰 launcher bind 架构；断网风险通过「切换前备份
/tmp/wpa.cfg + 失败恢复并 reconfigure」兜底。换网时必须保持 USB 有线 ADB
连接，否则无线链路会随 IP 变化断开。

设备端命令都经 _adb(["shell", ...]) 传递，所有 SSID/密码做两层转义：
  1) wpa_cli 层：双引号包裹，内部 " 与 \\ 转义
  2) 远端 /bin/sh 层：单引号包裹，内部 ' 用 '\\'' 拼接
避免特殊字符截断与 shell 注入。
"""

import logging
import re
import time

from adb_manager import _adb

logger = logging.getLogger("panel.wifi_setup")

WPA_IFACE = "wlan0"
WPA_CFG = "/tmp/wpa.cfg"
CFG_BAK = "/var/upgrade/.wifi_cfg_bak"
# 与 xiaohua-ui 的 wifi_setup 一致：显式指定控制 socket 目录，避免依赖 wpa_cli 默认路径
WPA_CTRL_DIR = "/var/run/wpa_supplicant"
WPA_CLI = "wpa_cli -i %s -p %s" % (WPA_IFACE, WPA_CTRL_DIR)

CONNECT_TIMEOUT = 20   # 轮询 wpa_state=COMPLETED 的最长秒数
SCAN_TIMEOUT = 8       # 等待 scan_results 刷新的最长秒数


def _cmd(cmd, serial=None, timeout=20):
    """执行 adb shell 单条命令。"""
    return _adb(["shell", cmd], serial=serial, timeout=timeout)


def _sh_quote(s):
    """POSIX shell 单引号转义。"""
    return "'" + str(s).replace("'", "'\\''") + "'"


def _wpa_quote(s):
    """wpa_cli set_network 值的双引号转义。"""
    return '"' + str(s).replace("\\", "\\\\").replace('"', '\\"') + '"'


def _wpa(*parts, serial=None, timeout=20):
    """调用 wpa_cli；wpa_cli 失败时常返回 exit 0 + 'FAIL' 文本，需一并检查。"""
    cmd = "%s %s" % (WPA_CLI, " ".join(parts))
    r = _cmd(cmd, serial=serial, timeout=timeout)
    if not r.get("ok"):
        return {"ok": False, "stdout": "", "error": r.get("stderr") or "ADB command failed"}
    out = (r.get("stdout") or "").strip()
    first = out.splitlines()[0].strip() if out else ""
    if first == "FAIL" or first.startswith("FAIL"):
        return {"ok": False, "stdout": out, "error": out}
    return {"ok": True, "stdout": out, "error": ""}


def _kv(text):
    out = {}
    for line in (text or "").splitlines():
        if "=" in line:
            k, v = line.split("=", 1)
            out[k.strip()] = v.strip()
    return out


def _rssi_percent(rssi):
    try:
        rssi = int(rssi)
    except (TypeError, ValueError):
        return 0
    if rssi >= -50:
        return 100
    if rssi <= -100:
        return 0
    return 2 * (rssi + 100)


def _security(flags):
    f = flags or ""
    if "SAE" in f or "WPA3" in f:
        return "WPA3"
    if "WPA2-PSK" in f:
        return "WPA2"
    if "WPA-PSK" in f:
        return "WPA"
    if "WEP" in f:
        return "WEP"
    if "EAP" in f:
        return "WPA-Enterprise"
    return "开放"


def get_status(serial=None):
    """查询当前 WiFi 连接状态（只读，可无线/有线调用）。"""
    r = _wpa("status", serial=serial)
    if not r["ok"]:
        return {"ok": False, "error": r["error"]}
    st = _kv(r["stdout"])
    sig = _kv(_wpa("signal_poll", serial=serial).get("stdout", ""))
    rssi = sig.get("RSSI", "")
    ip = st.get("ip_address", "")
    if not ip:
        ifconf = _cmd("ifconfig %s 2>/dev/null" % WPA_IFACE, serial=serial).get("stdout", "")
        m = re.search(r"inet addr:(\d+\.\d+\.\d+\.\d+)", ifconf)
        if m:
            ip = m.group(1)
    return {
        "ok": True,
        "ssid": st.get("ssid", ""),
        "wpa_state": st.get("wpa_state", "UNKNOWN"),
        "ip_address": ip,
        "bssid": st.get("bssid", ""),
        "freq": st.get("freq", ""),
        "id": st.get("id", ""),
        "security": _security(st.get("key_mgmt", "")),
        "mac": st.get("address", ""),
        "rssi": rssi,
        "signal": _rssi_percent(rssi),
        "linkspeed": sig.get("LINKSPEED", ""),
    }


def list_networks(serial=None):
    """列出已保存网络（只读）。"""
    r = _wpa("list_networks", serial=serial)
    if not r["ok"]:
        return {"ok": False, "error": r["error"], "networks": []}
    nets = []
    current_id = ""
    for line in r["stdout"].splitlines()[1:]:
        parts = line.split("\t")
        if len(parts) < 4:
            continue
        netid = parts[0].strip()
        flags = parts[-1].strip()
        bssid = parts[-2].strip()
        ssid = "\t".join(parts[1:-2]).strip()
        current = "[CURRENT]" in flags
        if current:
            current_id = netid
        nets.append({
            "id": netid,
            "ssid": ssid,
            "bssid": bssid,
            "flags": flags,
            "current": current,
            "disabled": "[DISABLED]" in flags,
        })
    return {"ok": True, "networks": nets, "current_id": current_id}


def scan(serial=None, wait=True):
    """触发扫描并返回 AP 列表（含信号、加密方式、隐藏 SSID 标记）。"""
    r = _wpa("scan", serial=serial)
    if not r["ok"]:
        return {"ok": False, "error": r["error"], "networks": []}
    if wait:
        time.sleep(3)
    # 若扫描结果仍是空表，再等一小段时间重试
    res = _wpa("scan_results", serial=serial)
    if not res["ok"]:
        return {"ok": False, "error": res["error"], "networks": []}
    lines = res["stdout"].splitlines()
    if wait and len(lines) <= 1:
        time.sleep(2)
        res = _wpa("scan_results", serial=serial)
        lines = res["stdout"].splitlines()
    known = set(n["ssid"] for n in list_networks(serial=serial).get("networks", []))
    aps = []
    for line in lines[1:]:
        parts = line.split("\t", 4)
        if len(parts) < 4:
            continue
        bssid, freq, rssi, flags = [x.strip() for x in parts[:4]]
        ssid = parts[4].strip() if len(parts) > 4 else ""
        try:
            f_mhz = int(freq)
        except ValueError:
            f_mhz = 0
        band = "2.4G" if 2400 <= f_mhz < 2500 else (
            "5G" if 5000 <= f_mhz < 6000 else (
                "6G" if f_mhz >= 6000 else "?"))
        aps.append({
            "bssid": bssid,
            "freq": freq,
            "band": band,
            "supported": band == "2.4G",  # 智伴 1X RTL8189FTV 仅支持 2.4G
            "rssi": rssi,
            "signal": _rssi_percent(rssi),
            "flags": flags,
            "security": _security(flags),
            "ssid": ssid,
            "hidden": not ssid,
            "configured": ssid in known if ssid else False,
        })
    aps.sort(key=lambda x: int(x["rssi"]) if x["rssi"].lstrip("-").isdigit() else -999,
             reverse=True)
    return {"ok": True, "networks": aps, "count": len(aps)}


def _validate_input(ssid, password, hidden):
    if not isinstance(ssid, str) or not ssid:
        return "SSID 不能为空"
    if len(ssid.encode("utf-8")) > 32:
        return "SSID 超过 32 字节"
    if any(ord(c) < 32 or ord(c) == 127 for c in ssid):
        return "SSID 含非法控制字符"
    if password is not None:
        if not isinstance(password, str):
            return "密码格式错误"
        if any(ord(c) < 32 or ord(c) == 127 for c in password):
            return "密码含非法控制字符"
        if not hidden:
            if len(password) < 8:
                return "WPA2 密码至少 8 位（开放网络请留空密码）"
            if len(password) > 63:
                return "WPA2 密码最多 63 位"
    return None


def connect(ssid, password=None, hidden=False, serial=None, timeout=CONNECT_TIMEOUT):
    """连接指定 SSID；失败时自动回滚到原网络。

    返回 {ok, netid, ssid, status, rolled_back, error, steps}。
    """
    err = _validate_input(ssid, password, hidden)
    if err:
        return {"ok": False, "error": err, "steps": []}

    steps = []
    before = get_status(serial=serial)
    old_id = before.get("id", "") if before.get("ok") else ""
    old_state = before.get("wpa_state", "") if before.get("ok") else ""
    steps.append("原网络: id=%s ssid=%s state=%s" % (old_id or "-", before.get("ssid") or "-", old_state or "-"))

    # 切换前备份 /tmp/wpa.cfg，失败时据此完整恢复
    bak = _cmd("cp %s %s 2>/dev/null && echo yes || echo no" % (WPA_CFG, CFG_BAK), serial=serial)
    backup_ok = "yes" in (bak.get("stdout") or "")
    steps.append("配置备份: %s" % ("OK" if backup_ok else "跳过"))

    nets = list_networks(serial=serial).get("networks", [])
    existing = next((n for n in nets if n["ssid"] == ssid), None)
    new_created = False
    if existing:
        netid = existing["id"]
        steps.append("复用已保存网络 id=%s" % netid)
    else:
        r = _wpa("add_network", serial=serial)
        if not r["ok"] or not r["stdout"].strip().isdigit():
            return {"ok": False, "error": "add_network 失败: %s" % r["error"], "steps": steps}
        netid = r["stdout"].strip()
        new_created = True
        steps.append("新增网络 id=%s" % netid)

    def _set(field, value):
        return _wpa("set_network", netid, field, _sh_quote(_wpa_quote(value)), serial=serial)

    try:
        r = _set("ssid", ssid)
        if not r["ok"]:
            raise RuntimeError("设置 ssid 失败: %s" % r["error"])
        if hidden:
            r = _wpa("set_network", netid, "scan_ssid", "1", serial=serial)
            if not r["ok"]:
                raise RuntimeError("设置 scan_ssid 失败: %s" % r["error"])
        if password:
            r = _set("psk", password)
            if not r["ok"]:
                raise RuntimeError("设置 psk 失败: %s" % r["error"])
            r = _wpa("set_network", netid, "key_mgmt", "WPA-PSK", serial=serial)
            if not r["ok"]:
                raise RuntimeError("设置 key_mgmt 失败: %s" % r["error"])
        else:
            r = _wpa("set_network", netid, "key_mgmt", "NONE", serial=serial)
            if not r["ok"]:
                raise RuntimeError("设置开放网络失败: %s" % r["error"])
            _wpa("set_network", netid, "psk", _sh_quote('""'), serial=serial)

        r = _wpa("select_network", netid, serial=serial)
        if not r["ok"]:
            raise RuntimeError("select_network 失败: %s" % r["error"])
        r = _wpa("enable_network", netid, serial=serial)
        if not r["ok"]:
            raise RuntimeError("enable_network 失败: %s" % r["error"])
        _wpa("save_config", serial=serial)
        steps.append("已下发配置并 save_config，等待 DHCP/COMPLETED")

        deadline = time.time() + max(5, int(timeout))
        st = {}
        while time.time() < deadline:
            st = get_status(serial=serial)
            if st.get("ok") and st.get("wpa_state") == "COMPLETED" and st.get("id") == netid:
                if not st.get("ip_address"):
                    _cmd("udhcpc -s /etc/udhcpc.script -i %s -n -q -t 4" % WPA_IFACE,
                         serial=serial, timeout=15)
                    st = get_status(serial=serial)
                if st.get("ip_address"):
                    break
            time.sleep(1)

        if not (st.get("ok") and st.get("wpa_state") == "COMPLETED"
                and st.get("id") == netid and st.get("ip_address")):
            raise RuntimeError("连接超时或密码错误 (wpa_state=%s, ip=%s)" % (
                st.get("wpa_state", "?"), st.get("ip_address") or "无"))

        steps.append("连接成功: ssid=%s ip=%s" % (st.get("ssid"), st.get("ip_address")))
        return {"ok": True, "netid": netid, "ssid": st.get("ssid") or ssid,
                "status": st, "rolled_back": False, "steps": steps}

    except Exception as e:
        msg = str(e)
        steps.append("失败: %s" % msg)
        rolled_back = False
        if backup_ok:
            rb = _cmd("cp %s %s && %s reconfigure" % (CFG_BAK, WPA_CFG, WPA_CLI),
                      serial=serial, timeout=20)
            rolled_back = bool(rb.get("ok"))
            steps.append("恢复配置备份并 reconfigure: %s" % ("OK" if rolled_back else "失败"))
        if old_id.isdigit() and not rolled_back:
            _wpa("select_network", old_id, serial=serial)
            _wpa("enable_network", old_id, serial=serial)
            _wpa("save_config", serial=serial)
            rolled_back = True
            steps.append("回滚到原网络 id=%s" % old_id)
        elif new_created and rolled_back:
            # 备份恢复后新网络已不在配置中，无需再 remove
            pass
        return {"ok": False, "error": msg, "rolled_back": rolled_back,
                "status": get_status(serial=serial), "steps": steps}


def open_dialog(serial=None):
    """在设备屏幕上弹出 WiFi 设置弹窗（launcher-stub 1.2.6+）。

    写 /tmp/fx_event "wifi_setup <CLOCK_MONOTONIC ms>"；stub 的 ui_thread 收到后
    自绘一张 framebuffer 卡片，展示当前 SSID/IP 与 wpa_cli 扫描到的附近 AP，
    并引导到控制面板输密码连接。30 秒或任意触摸键关闭。
    不依赖原厂 setting.so（其 applib 应用框架在 stub 替换后已失效）。
    """
    cmd = ("ts=$(awk '{printf \"%d\", $1*1000}' /proc/uptime); "
           "printf 'wifi_setup %s\\n' \"$ts\" > /tmp/fx_event; "
           "cat /tmp/fx_event")
    r = _cmd(cmd, serial=serial, timeout=10)
    return {"ok": bool(r.get("ok")), "event": (r.get("stdout") or "").strip(),
            "error": r.get("error", "")}


def network_action(action, netid, serial=None):
    """管理已保存网络：select / disable / enable / remove。"""
    if action not in ("select", "disable", "enable", "remove"):
        return {"ok": False, "error": "不支持的操作: %s" % action}
    if not str(netid).isdigit():
        return {"ok": False, "error": "netid 必须为数字"}
    netid = str(netid)
    cmd = {"select": "select_network", "disable": "disable_network",
           "enable": "enable_network", "remove": "remove_network"}[action]
    r = _wpa(cmd, netid, serial=serial)
    if not r["ok"]:
        return {"ok": False, "error": r["error"]}
    _wpa("save_config", serial=serial)
    return {"ok": True, "action": action, "netid": netid,
            "networks": list_networks(serial=serial).get("networks", []),
            "status": get_status(serial=serial)}
