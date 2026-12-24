#!/usr/bin/env python3
"""MCP stdio server — 查询 / 同步 / 手动设置智伴设备日期时间。

经控制面板 HTTP API (/api/time) 操作设备，面板再通过 ADB 设置内核时间并
hwclock -w 写回 RTC（设备内核 RTC 存北京时间语义，TZ=UTC0）。

MCP 客户端配置示例（~/.workbuddy/mcp.json）：
  {
    "mcpServers": {
      "zhiban-device-time": {
        "command": "python3",
        "args": ["/Users/johnson/Documents/zhiban/xiaozhi-zhiban/scripts/mcp_device_time.py"],
        "env": {"ZHIBAN_PANEL_URL": "http://127.0.0.1:3000"}
      }
    }
  }
"""
import json
import os
import sys
import urllib.error
import urllib.request

PANEL_URL = os.environ.get("ZHIBAN_PANEL_URL", "http://127.0.0.1:3000").rstrip("/")
TIMEOUT = 15

TOOLS = [
    {
        "name": "get_device_time",
        "description": "查询智伴设备当前日期时间与硬件 RTC 时间（北京时间）",
        "inputSchema": {"type": "object", "properties": {}},
    },
    {
        "name": "sync_device_time",
        "description": "从互联网同步智伴设备日期时间并写入 RTC（拆机后时间复位时使用）",
        "inputSchema": {"type": "object", "properties": {}},
    },
    {
        "name": "set_device_time",
        "description": "手动设置智伴设备日期时间并写入 RTC（北京时间，格式 YYYY-MM-DD HH:MM:SS）",
        "inputSchema": {
            "type": "object",
            "properties": {
                "datetime": {"type": "string", "description": "YYYY-MM-DD HH:MM:SS"}
            },
            "required": ["datetime"],
        },
    },
]


def _request(method, path, payload=None):
    data = json.dumps(payload).encode("utf-8") if payload is not None else None
    headers = {"Content-Type": "application/json"} if data else {}
    req = urllib.request.Request(PANEL_URL + path, data=data, headers=headers, method=method)
    with urllib.request.urlopen(req, timeout=TIMEOUT) as resp:
        return json.loads(resp.read().decode("utf-8"))


def _call_tool(name, args):
    try:
        if name == "get_device_time":
            r = _request("GET", "/api/time")
        elif name == "sync_device_time":
            r = _request("POST", "/api/time", {"action": "sync"})
        elif name == "set_device_time":
            dt = args.get("datetime", "")
            if not dt:
                return "缺少 datetime 参数，格式 YYYY-MM-DD HH:MM:SS", True
            r = _request("POST", "/api/time", {"action": "set", "datetime": dt})
        else:
            return "未知工具: " + name, True
        if not r.get("ok"):
            return "失败: " + str(r.get("error", r)), True
        if name == "get_device_time":
            return "设备时间: %s | RTC: %s" % (r.get("datetime"), r.get("rtc")), False
        return "成功: 设备时间已设为 %s（请求 %s，已写回 RTC）" % (
            r.get("datetime"), r.get("requested")), False
    except (urllib.error.URLError, OSError, ValueError) as e:
        return "连接控制面板失败 (%s): %s" % (PANEL_URL, e), True


def _respond(obj):
    sys.stdout.write(json.dumps(obj, ensure_ascii=False) + "\n")
    sys.stdout.flush()


def main():
    for line in sys.stdin:
        line = line.strip()
        if not line:
            continue
        try:
            msg = json.loads(line)
        except json.JSONDecodeError:
            _respond({"jsonrpc": "2.0", "id": None,
                      "error": {"code": -32700, "message": "parse error"}})
            continue
        method = msg.get("method")
        rid = msg.get("id")
        if method == "initialize":
            _respond({"jsonrpc": "2.0", "id": rid,
                      "result": {"protocolVersion": "2024-11-05",
                                 "capabilities": {"tools": {}},
                                 "serverInfo": {"name": "zhiban-device-time",
                                                "version": "1.0.0"}}})
        elif method == "notifications/initialized":
            continue
        elif method == "tools/list":
            _respond({"jsonrpc": "2.0", "id": rid, "result": {"tools": TOOLS}})
        elif method == "tools/call":
            params = msg.get("params") or {}
            text, is_err = _call_tool(params.get("name", ""), params.get("arguments") or {})
            _respond({"jsonrpc": "2.0", "id": rid,
                      "result": {"content": [{"type": "text", "text": text}],
                                 "isError": is_err}})
        elif rid is not None:
            _respond({"jsonrpc": "2.0", "id": rid,
                      "error": {"code": -32601,
                                "message": "method not found: " + str(method)}})


if __name__ == "__main__":
    main()
