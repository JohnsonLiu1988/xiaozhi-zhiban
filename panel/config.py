import os

# 默认无线设备 IP（本机实测 192.168.88.116）；可用环境变量覆盖，留空则仅手动连接
DEFAULT_DEVICE_HOST = os.environ.get("XIAOZHI_DEVICE_HOST", "192.168.88.116")
DEFAULT_PANEL_PORT = int(os.environ.get("XIAOZHI_PANEL_PORT", "3000"))
DEFAULT_XWEBD_PORT = int(os.environ.get("XIAOZHI_XWEBD_PORT", "8080"))
