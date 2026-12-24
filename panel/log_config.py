"""
log_config.py — Panel 日志配置

统一配置 Panel 所有模块的日志输出：
1. 控制台输出（带颜色和时间戳）
2. 文件输出（写入 panel.log，自动轮转，防止本地磁盘被日志撑爆）

默认级别为 ERROR（可用 --log-level 或环境变量 XIAOZHI_PANEL_LOG_LEVEL 覆盖），
与设备端 xwebd / sair / launcher_stub 的默认级别保持一致。

使用方式：
    from log_config import setup_logging, parse_log_level
    setup_logging(parse_log_level("ERROR"))

各模块使用：
    import logging
    logger = logging.getLogger(__name__)
"""

import logging
import os
import sys
from logging.handlers import RotatingFileHandler


LOG_DIR = os.path.dirname(os.path.abspath(__file__))
LOG_FILE = os.path.join(LOG_DIR, "panel.log")
LOG_LEVEL_DEFAULT = "ERROR"
LOG_MAX_BYTES = 1024 * 1024      # 1 MB
LOG_BACKUP_COUNT = 3             # 最多 4 个文件，合计 <= 4 MB

_LEVEL_MAP = {
    "DEBUG": logging.DEBUG,
    "INFO": logging.INFO,
    "WARN": logging.WARNING,
    "WARNING": logging.WARNING,
    "ERROR": logging.ERROR,
    "CRITICAL": logging.CRITICAL,
}


def parse_log_level(value, default=logging.ERROR):
    """解析日志级别名称（DEBUG/INFO/WARN/ERROR）或数字；非法值回退 default"""
    if value is None:
        return default
    s = str(value).strip().upper()
    if not s:
        return default
    if s in _LEVEL_MAP:
        return _LEVEL_MAP[s]
    if s.isdigit():
        n = int(s)
        if n in (10, 20, 30, 40, 50):
            return n
    return default


class _ColorFormatter(logging.Formatter):
    _COLORS = {
        logging.DEBUG: "\033[36m",
        logging.INFO: "\033[32m",
        logging.WARNING: "\033[33m",
        logging.ERROR: "\033[31m",
        logging.CRITICAL: "\033[35m",
    }
    _RESET = "\033[0m"

    def format(self, record):
        original = record.levelname
        color = self._COLORS.get(record.levelno, "")
        record.levelname = f"{color}{record.levelname:<8}{self._RESET}"
        result = super().format(record)
        record.levelname = original
        return result


def setup_logging(level=None):
    """初始化面板日志；重复调用不叠加 handler。level 可为 int 或级别名。"""
    if level is None:
        level = parse_log_level(os.environ.get("XIAOZHI_PANEL_LOG_LEVEL", LOG_LEVEL_DEFAULT))
    elif isinstance(level, str):
        level = parse_log_level(level)

    root = logging.getLogger("panel")
    root.setLevel(level)

    if root.handlers:
        for h in root.handlers:
            h.setLevel(level)
        return

    fmt = "%(asctime)s %(levelname)s %(name)s: %(message)s"
    datefmt = "%H:%M:%S"

    console = logging.StreamHandler(sys.stdout)
    console.setLevel(level)
    console.setFormatter(_ColorFormatter(fmt, datefmt=datefmt))
    root.addHandler(console)

    try:
        file_handler = RotatingFileHandler(
            LOG_FILE, maxBytes=LOG_MAX_BYTES, backupCount=LOG_BACKUP_COUNT, encoding="utf-8"
        )
        file_handler.setLevel(level)
        file_handler.setFormatter(logging.Formatter(
            "%(asctime)s %(levelname)s %(name)s: %(message)s",
            datefmt="%Y-%m-%d %H:%M:%S",
        ))
        root.addHandler(file_handler)
    except Exception:
        pass

    logging.getLogger(__name__).debug("日志系统已初始化, level=%s, file=%s",
                                      logging.getLevelName(level), LOG_FILE)
