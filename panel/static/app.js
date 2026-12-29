var S = {
    mode: 'wired',
    wlTab: 'dashboard',
    logQuery: '',
    logScope: 'all',
    adb: { serial: null, connected: false },
    wl: { host: '', connected: false, xwebd: false, sair: false },
    currentPath: '/var/upgrade',
    busy: false,
    timers: { status: null, adbInfo: null, reboot: null, panelLogPoll: null },
    rebootStart: 0,
    confirmResolve: null,
    panelSSE: null,
    deviceSSE: {},
    xwebdVersion: '',
    localVersions: {},
    usbMode: '',
    svcData: null,
    lightsCtrl: null,
    batteryDetail: null
};

/* 设备助手固件内置 MCP 工具（与 sair mcp_handler.c 同步维护，只读参考） */
var MCP_TOOLS = [
    { name: 'self.get_device_status', desc: '查设备状态：电量、音量、CPU、内存' },
    { name: 'self.audio_speaker.volume_up', desc: '音量调大一格（原生音量条）' },
    { name: 'self.audio_speaker.volume_down', desc: '音量调小一格（原生音量条）' },
    { name: 'self.get_system_info', desc: '查版本、音量、电量等系统信息' },
    { name: 'self.clean_junk', desc: '清理临时文件与缓存，释放内存' },
    { name: 'self.get_mcp_tools', desc: '列出全部可用 MCP 工具' },
    { name: 'self.reboot', desc: '重启设备（仅响应明确的"重启"指令）' },
    { name: 'self.poweroff', desc: '关机（原生关机动画，"关机/不玩了"）' },
    { name: 'self.limit_info', desc: '查今日使用时长：已用/上限/剩余' },
    { name: 'self.limit_delay', desc: '达限后延长使用 N 分钟（需家长开启）' },
    { name: 'self.screen_off_set', desc: '设置会话中自动息屏秒数（0=不息屏）' },
    { name: 'self.screen_off_now', desc: '立即息屏，语音对话继续' },
    { name: 'self.screen_on_now', desc: '亮屏（"亮屏/打开屏幕"）' }
];

/* 已知插件的中文名与用途说明（未知插件显示原名称） */
var PLUGIN_META = {
    files:     { cn: '文件与证据目录', desc: '升级目录文件管理 + 只读浏览运行日志/状态心跳等排障证据' },
    procs:     { cn: '进程诊断',   desc: '全量 /proc 进程与资源只读诊断，一键导出排障诊断包' },
    usb:       { cn: 'USB 模式',   desc: 'USB 存储模式查询与重选、存储卡开关（不装则无 USB 控制）' },
    lights:    { cn: '灯控管理',   desc: '屏幕背光/呼吸灯/按键背光三灯合一（不装则背光滑条与灯开关回落内置）' },
    battery:   { cn: '电池守护',   desc: '电池采样记录 + 低电关机守护（卸载后失去低电保护与电池详情，建议常驻）' },
    demo:      { cn: '框架演示',   desc: '插件框架演示与崩溃隔离测试，可安全卸载' }
};

var LOG = {
    xwebd: { clearLine: -1, lastCount: 0 },
    assistant: { clearLine: -1, lastCount: 0 },
    launcher: { clearLine: -1, lastCount: 0 },
    panel: { clearLine: -1, lastCount: 0 }
};

var STATE_MAP = {
    'Idle': '空闲',
    'Connecting': '连接中',
    'Listening': '监听中',
    'Speaking': '说话中',
    'Cleaning': '清理中',
    'Starting': '启动中',
    'Activating': '激活中'
};

// ==================== Utilities ====================

function $(id) { return document.getElementById(id); }

function escapeHtml(s) {
    return s.replace(/&/g, '&amp;').replace(/</g, '&lt;').replace(/>/g, '&gt;');
}

function stripAnsi(s) {
    return s.replace(/\x1b\[[0-9;]*m/g, '').replace(/\[[\d;]*m/g, function(m) {
        if (/^\[\d+m$/.test(m)) return '';
        return m;
    });
}

/* ---- 叹号 tooltip(2026-08-31): 长功能解释收进浮窗, 不撑乱排版 ----
 * 静态 HTML 直接写 <span class="tip-ico" data-tip="说明">!</span>;
 * JS 动态渲染处用 tip('说明') 生成。浮窗单例 fixed 定位, 不受滚动容器裁剪 */
function tip(text) {
    return '<span class="tip-ico" data-tip="' + escapeHtml(text).replace(/"/g, '&quot;') + '" tabindex="-1">!</span>';
}

(function initTipFloat() {
    var pop = null;
    function hide() { if (pop) { pop.remove(); pop = null; } }
    function show(ico) {
        var text = ico.getAttribute('data-tip') || '';
        if (!text) return;
        hide();
        pop = document.createElement('div');
        pop.className = 'tip-float';
        pop.textContent = text;
        document.body.appendChild(pop);
        var r = ico.getBoundingClientRect();
        var pw = pop.offsetWidth, ph = pop.offsetHeight;
        var x = Math.max(8, Math.min(r.left, window.innerWidth - pw - 8));
        var y = r.bottom + 6;
        if (y + ph > window.innerHeight - 8) y = Math.max(8, r.top - ph - 6); /* 贴底翻上方 */
        pop.style.left = x + 'px';
        pop.style.top = y + 'px';
    }
    document.addEventListener('mouseover', function(e) {
        var ico = e.target && e.target.closest ? e.target.closest('.tip-ico') : null;
        if (ico) show(ico);
        else hide();
    });
    window.addEventListener('scroll', hide, true);
})();

function toast(msg, type) {
    type = type || 'info';
    var el = $('toast');
    el.textContent = msg;
    el.className = 'toast ' + type + ' toast-show';
    el.style.display = 'flex';
    clearTimeout(el._t);
    el._t = setTimeout(function() {
        el.className = 'toast ' + type + ' toast-hide';
        el._t2 = setTimeout(function() { el.style.display = 'none'; }, 400);
    }, 2500);
}

/* ==================== Wait Bar (倒计时等待条) ====================
 * 2026-10-18: 长操作(ADB检测/部署等)显示倒计时, 前端 api() 统一 15s 超时,
 * 倒计时从 15 递减——让用户知道系统在工作, 避免误以为按钮失效而连点 */
var _waitTimer = null;
function showWait(msg, seconds) {
    var el = $('waitbar');
    if (!el) return;
    var remain = seconds || 15;
    var label = $('waitbarMsg');
    label.textContent = msg + ' ' + remain + 's';
    el.style.display = 'flex';
    clearInterval(_waitTimer);
    _waitTimer = setInterval(function() {
        remain--;
        if (remain < 0) { clearInterval(_waitTimer); _waitTimer = null; return; }
        label.textContent = msg + ' ' + remain + 's';
    }, 1000);
}
function hideWait() {
    if (_waitTimer) { clearInterval(_waitTimer); _waitTimer = null; }
    var el = $('waitbar');
    if (el) el.style.display = 'none';
}

function flashEl(el) {
    if (!el) return;
    el.classList.add('flash');
    setTimeout(function() { el.classList.remove('flash'); }, 400);
}

/* null 防御(2026-08-31): 重构删卡后 overlay id 失配曾致 connectDevice 直接
 * TypeError 中断——连接请求都发不出, 表现为"点连接转圈无超时" */
function showOverlay(id) { var el = document.getElementById(id); if (el) el.style.display = 'flex'; }
function hideOverlay(id) { var el = document.getElementById(id); if (el) el.style.display = 'none'; }

/* 静默中断兜底(2026-10-07): 未捕获的异步异常(如元素缺失导致的 TypeError)
 * 弹错误提示而非静默吞掉, 根治"点击无反应"类故障 */
window.addEventListener('unhandledrejection', function(e) {
    if (!document.getElementById('toast')) return;
    var msg = (e.reason && e.reason.message) ? e.reason.message : String(e.reason || '');
    toast('操作异常: ' + msg, 'error');
});

async function api(path, opts) {
    opts = opts || {};
    var controller = new AbortController();
    var timer = setTimeout(function() { controller.abort(); }, opts.timeout || 15000);
    try {
        var r = await fetch(path, {
            method: opts.method || 'GET',
            headers: opts.headers || {},
            body: opts.body || undefined,
            signal: controller.signal,
        });
        clearTimeout(timer);
        var data = await r.json();
        return data;
    } catch (e) {
        clearTimeout(timer);
        if (e.name === 'AbortError') return { ok: false, error: '请求超时' };
        return { ok: false, error: e.message };
    }
}

// ==================== Confirm Dialog ====================

function copyToClipboard(text) {
    if (!text) return;
    if (navigator.clipboard && navigator.clipboard.writeText) {
        navigator.clipboard.writeText(text);
    } else {
        var ta = document.createElement('textarea');
        ta.value = text;
        ta.style.position = 'fixed';
        ta.style.opacity = '0';
        document.body.appendChild(ta);
        ta.select();
        document.execCommand('copy');
        document.body.removeChild(ta);
    }
}

function renderActivationCode(code, activated) {
    var el = $('assistantActivation');
    if (!el) return;
    if (activated && code) {
        el.innerHTML = '<span class="activation-code-wrap"><span class="code-text">' + escapeHtml(code) + '</span>' +
            '<button class="btn-copy" data-code="' + escapeHtml(code).replace(/"/g, '&quot;') + '">复制</button></span>';
    } else if (activated) {
        el.innerHTML = '<span class="activation-code-wrap"><span style="color:var(--accent)">已激活</span></span>';
    } else if (code) {
        el.innerHTML = '<span class="activation-code-wrap"><span class="code-text">' + escapeHtml(code) + '</span>' +
            '<button class="btn-copy" data-code="' + escapeHtml(code).replace(/"/g, '&quot;') + '">复制</button></span>';
    } else {
        el.textContent = '未激活';
        el.style.color = 'var(--text-muted)';
    }
}

function copyActivationCode(btn) {
    var code = btn.getAttribute('data-code');
    if (!code) return;
    copyToClipboard(code);
    btn.textContent = '已复制';
    btn.classList.add('copied');
    setTimeout(function() { btn.textContent = '复制'; btn.classList.remove('copied'); }, 1500);
    toast('激活码已复制到剪贴板', 'success');
}

// ==================== MCP Tools Management ====================

function renderMcpTools() {
    var container = $('mcpToolsList');
    if (!container) return;
    var html = '';
    for (var i = 0; i < MCP_TOOLS.length; i++) {
        var t = MCP_TOOLS[i];
        html += '<div class="mcp-tool-item">';
        html += '<span class="mcp-tool-name">' + escapeHtml(t.name) + '</span>';
        html += '<span class="mcp-tool-desc">' + escapeHtml(t.desc) + '</span>';
        html += '</div>';
    }
    container.innerHTML = html;
}

function showConfirm(msg, opts) {
    opts = opts || {};
    var overlay = $('confirmOverlay');
    // 弹窗元素缺失时降级为原生 confirm(2026-10-07): 避免部署等关键流程
    // 因 $() 返回 null 触发 TypeError 而静默中断("点击无反应")
    if (!overlay || !$('confirmMessage') || !$('confirmIcon') || !$('confirmOk')) {
        return Promise.resolve(window.confirm(msg));
    }
    return new Promise(function(resolve) {
        S.confirmResolve = resolve;
        $('confirmMessage').textContent = msg;
        $('confirmIcon').textContent = opts.icon || '⚠️';
        var okBtn = $('confirmOk');
        okBtn.textContent = opts.okText || '确定';
        okBtn.className = opts.danger ? 'btn btn-danger' : 'btn btn-primary';
        overlay.style.display = 'flex';
    });
}

function resolveConfirm(result) {
    $('confirmOverlay').style.display = 'none';
    if (S.confirmResolve) {
        S.confirmResolve(result);
        S.confirmResolve = null;
    }
}

// ==================== Particles ====================

(function initParticles() {
    var canvas = document.getElementById('particles');
    if (!canvas) return;
    var ctx = canvas.getContext('2d');
    canvas.width = window.innerWidth;
    canvas.height = window.innerHeight;
    var particles = [];
    for (var i = 0; i < 120; i++) {
        particles.push({
            x: Math.random() * canvas.width,
            y: Math.random() * canvas.height,
            r: Math.random() * 2.5 + 0.5,
            alpha: Math.random() * 0.4 + 0.05,
            speed: Math.random() * 0.3 + 0.1,
            phase: Math.random() * Math.PI * 2,
        });
    }
    function animate() {
        ctx.clearRect(0, 0, canvas.width, canvas.height);
        var t = Date.now() * 0.001;
        for (var i = 0; i < particles.length; i++) {
            var p = particles[i];
            var a = p.alpha * (0.3 + 0.7 * Math.sin(t * p.speed * 5 + p.phase));
            ctx.beginPath();
            ctx.arc(p.x, p.y, p.r, 0, Math.PI * 2);
            ctx.fillStyle = 'rgba(50, 240, 140, ' + a + ')';
            ctx.fill();
        }
        requestAnimationFrame(animate);
    }
    animate();
    window.addEventListener('resize', function() {
        canvas.width = window.innerWidth;
        canvas.height = window.innerHeight;
    });
})();

// ==================== Mode Switching ====================

function toggleMode() {
    S.mode = S.mode === 'wired' ? 'wireless' : 'wired';
    applyMode();
}

function applyMode() {
    var track = $('modeTrack');
    var slider = $('panelsSlider');
    if (S.mode === 'wireless') {
        track.classList.add('wireless');
        slider.classList.add('show-wireless');
        /* 面板自身日志仅属于有线调试模式，无线模式彻底断开 panel.log 读取 */
        disconnectPanelSSE();
        syncDeviceLogStreams();
    } else {
        track.classList.remove('wireless');
        slider.classList.remove('show-wireless');
        if (!S.panelSSE) connectPanelSSE();
        stopDeviceLogStreams();
    }
    updateViewportHeight();
}

/* 无线模式模块切换：概览 / 设置 / 日志 / 部署 / 插件 / 系统 */
function switchWirelessTab(name) {
    S.wlTab = name;
    document.querySelectorAll('#wlTabs .wl-tab').forEach(function(btn) {
        btn.classList.toggle('active', btn.getAttribute('data-wl-tab') === name);
    });
    document.querySelectorAll('#wirelessPage .wl-module').forEach(function(mod) {
        mod.style.display = (mod.id === 'wlMod-' + name) ? '' : 'none';
    });
    syncDeviceLogStreams();
    if (name === 'logs') {
        ['xwebd', 'assistant', 'launcher'].forEach(function(s) { refreshLogPanel(s, false); });
    }
    updateViewportHeight();
}

function syncDeviceLogStreams() {
    if (S.mode !== 'wireless' || !S.wl.connected || S.wlTab !== 'logs') {
        stopDeviceLogStreams();
        return;
    }
    ['xwebd', 'assistant', 'launcher'].forEach(function(s) { connectDeviceSSE(s); });
}

function stopDeviceLogStreams() {
    ['xwebd', 'assistant', 'launcher'].forEach(function(s) { disconnectDeviceSSE(s); });
}

function updateViewportHeight() {
    var viewport = document.querySelector('.panels-viewport');
    var pageId = S.mode === 'wired' ? 'wiredPage' : 'wirelessPage';
    var page = $(pageId);
    if (viewport && page) {
        /* 浮点高度方案(2026-08-31 v3): 整数 scrollHeight 舍入在 DPI 缩放下
         * 会 RO<->写高度 震荡循环刷死主线程(页面加载后零请求、连接后转圈
         * 卡死, 2px 死区仍挡不住). 改用 getBoundingClientRect 浮点值:
         * 写浮点读浮点, 往返稳定, 循环断根; 0.5px 死区仅防噪声 */
        var h = page.getBoundingClientRect().height;
        var cur = parseFloat(viewport.style.height) || 0;
        if (Math.abs(h - cur) < 0.5) return;
        viewport.style.height = h + 'px';
    }
}

// ==================== Formatting ====================

function formatUptime(seconds) {
    if (!seconds && seconds !== 0) return '--';
    var d = Math.floor(seconds / 86400);
    var h = Math.floor((seconds % 86400) / 3600);
    var m = Math.floor((seconds % 3600) / 60);
    if (d > 0) return d + '天' + h + '时';
    if (h > 0) return h + '时' + m + '分';
    return m + '分钟';
}

function formatMem(freeKb, totalKb, cachedKb) {
    if (!totalKb) return '--';
    var usedMb = Math.round((totalKb - freeKb - (cachedKb || 0)) / 1024);
    var totalMb = Math.round(totalKb / 1024);
    return usedMb + '/' + totalMb + ' MB';
}

function formatDisk(usedKb, totalKb) {
    if (!totalKb) return '--';
    return Math.round(usedKb / 1024) + '/' + Math.round(totalKb / 1024) + ' MB';
}

function formatFileTime(t) {
    if (!t) return '--';
    var d = typeof t === 'number' ? new Date(t * 1000) : new Date(t);
    if (isNaN(d.getTime())) return t;
    var pad = function(n) { return n < 10 ? '0' + n : n; };
    return d.getFullYear() + '-' + pad(d.getMonth() + 1) + '-' + pad(d.getDate()) + ' ' + pad(d.getHours()) + ':' + pad(d.getMinutes());
}

function formatSize(bytes) {
    if (!bytes && bytes !== 0) return '--';
    if (bytes < 1024) return bytes + ' B';
    if (bytes < 1024 * 1024) return (bytes / 1024).toFixed(1) + ' KB';
    return (bytes / 1024 / 1024).toFixed(1) + ' MB';
}

// ==================== Log Rendering ====================

function getLogClass(l) {
    if (l.indexOf('[E]') >= 0 || l.indexOf('ERROR') >= 0 || l.indexOf('CRITICAL') >= 0) return 'log-error';
    if (l.indexOf('[W]') >= 0 || l.indexOf('WARNING') >= 0 || l.indexOf('WARN') >= 0) return 'log-warn';
    if (l.indexOf('[D]') >= 0 || l.indexOf('DEBUG') >= 0) return 'log-debug';
    if (l.indexOf('[I]') >= 0 || l.indexOf('INFO') >= 0) return 'log-info';
    return 'log-info';
}

function renderLogLine(l) {
    var clean = stripAnsi(l);
    var m = clean.match(/^(\d{4}-\d{2}-\d{2}\s+\d{2}:\d{2}:\d{2})\s+(DEBUG|INFO|WARNING|WARN|ERROR|CRITICAL)\s+(\S+):\s+(.*)$/);
    if (m) {
        var dateHtml = '<span style="color:#6a9955">' + escapeHtml(m[1]) + '</span>';
        var levelColors = {DEBUG:'#569cd6', INFO:'#d4d4d4', WARNING:'#e5c07b', WARN:'#e5c07b', ERROR:'#f44747', CRITICAL:'#ff4cff'};
        var lc = levelColors[m[2]] || '#d4d4d4';
        var levelHtml = '<span style="color:' + lc + ';font-weight:600">' + escapeHtml(m[2]) + '</span>';
        var sourceHtml = '<span style="color:#dcdcaa">' + escapeHtml(m[3]) + '</span>';
        var msgHtml = '<span style="color:' + lc + '">' + escapeHtml(m[4]) + '</span>';
        return dateHtml + ' ' + levelHtml + ' ' + sourceHtml + ': ' + msgHtml;
    }
    var cls = getLogClass(clean);
    var colors = {logInfo:'#d4d4d4', logError:'#f44747', logWarn:'#e5c07b', logDebug:'#569cd6', logCritical:'#ff4cff'};
    return '<span style="color:' + (colors[cls] || '#d4d4d4') + '">' + escapeHtml(clean) + '</span>';
}

// ==================== ADB (Wired Mode) ====================

async function adbDetect() {
    var btn = $('btnAdbDetect');
    btn.disabled = true;
    btn.textContent = '扫描中...';
    showWait('正在扫描USB设备', 15);
    try {
        var r = await api('/api/adb/devices');
    } finally {
        hideWait();
        btn.disabled = false;
        btn.textContent = '扫描设备';
    }

    if (r.error) {
        $('adbDeviceList').innerHTML = '<div class="empty-state">ADB 不可用：' + escapeHtml(r.error) + '</div>';
        toast('ADB 不可用', 'error');
        return;
    }

    var devices = r.devices || [];
    if (!devices.length) {
        $('adbDeviceList').innerHTML = '<div class="empty-state">未检测到设备<br><small>请确认：①USB线支持数据传输 ②设备已开启USB调试 ③设备已授权此电脑 ④Win7 需手动安装设备 USB 驱动并优先使用 USB2.0 端口（Win10/11 通常免驱）</small></div>';
        toast('未检测到ADB设备', 'info');
        return;
    }

    var html = '';
    for (var i = 0; i < devices.length; i++) {
        var d = devices[i];
        var selected = S.adb.serial === d.serial ? ' selected' : '';
        var stateLabel = (d.state === 'device' || !d.state || d.state === 'unknown') ? '' : (d.state === 'unauthorized' ? '（未授权，请在设备上确认）' : '（' + d.state + '）');
        var stateCls = (d.state === 'device' || !d.state || d.state === 'unknown') ? '' : ' svc-off';
        var xwebdLabel = d.xwebd_installed ? (d.xwebd_status && d.xwebd_status.running ? '内核运行中' : '内核已安装') : '未安装内核';
        var xwebdCls = d.xwebd_installed ? (d.xwebd_status && d.xwebd_status.running ? 'svc-on' : 'svc-off') : 'svc-unknown';
        var initLabel = '';
        if (d.state === 'device' || d.state === 'unknown' || !d.state) {
            if (!(d.initialized || {}).initialized) initLabel = ' · 新设备';
        }
        var model = (d.model && d.model !== 'unknown') ? d.model : ((d.device && d.device !== 'unknown') ? d.device : null);
        var deviceName = model || d.serial;
        var deviceSub = model ? d.serial : '';
        var clickable = (d.state === 'device' || d.state === 'unknown' || !d.state) ? '" data-serial="' + escapeHtml(d.serial) + '"' : ' device-unauthorized"';
        html += '<div class="adb-device-item' + selected + clickable + '">';
        html += '<div class="adb-device-info">';
        html += '<div class="adb-device-serial">' + escapeHtml(deviceName) + '</div>';
        if (deviceSub) html += '<div class="adb-device-model">' + escapeHtml(deviceSub) + stateLabel + '</div>';
        else html += '<div class="adb-device-model">' + stateLabel + '</div>';
        html += '</div>';
        html += '<div class="adb-device-status-col">';
        if (d.state === 'device' || d.state === 'unknown' || !d.state) {
            html += '<div class="adb-device-status svc-status ' + xwebdCls + '">' + xwebdLabel + initLabel + '</div>';
        } else {
            html += '<div class="adb-device-status svc-status' + stateCls + '">' + d.state + '</div>';
        }
        html += '</div></div>';
    }
    $('adbDeviceList').innerHTML = html;

    var items = $('adbDeviceList').querySelectorAll('.adb-device-item[data-serial]');
    for (var idx = 0; idx < items.length; idx++) {
        items[idx].addEventListener('click', (function(el) {
            return function() { selectAdbDevice(el.getAttribute('data-serial')); };
        })(items[idx]));
    }

    if (!S.adb.serial && devices.length === 1) selectAdbDevice(devices[0].serial);
    toast('检测到 ' + devices.length + ' 台设备', 'success');
    updateViewportHeight();
}

function adbDisconnect() {
    if (S.timers.adbInfo) { clearInterval(S.timers.adbInfo); S.timers.adbInfo = null; }
    S.adb.serial = null;
    S.adb.connected = false;
    $('btnAdbDisconnect').style.display = 'none';
    $('adbDeviceInfo').style.display = 'none';
    $('adbXwebdStatus').textContent = '未检测';
    $('adbXwebdStatus').className = 'svc-status svc-unknown';
    $('adbSairStatus').textContent = '未检测';
    $('adbSairStatus').className = 'svc-status svc-unknown';
    $('btnAdbDeployXwebd').style.display = '';
    $('btnAdbStartXwebd').style.display = 'none';
    $('btnAdbRestartXwebd').style.display = 'none';
    $('btnAdbRemoveXwebd').style.display = 'none';
    $('wiredDiagContainer').innerHTML = '<div class="empty-state">部署前点击「运行自检」检测设备是否满足 xwebd 运行环境</div>';
    $('adbDeviceList').innerHTML = '<div class="empty-state">点击「扫描设备」检测通过USB连接的设备</div>';
    toast('已断开设备连接', 'info');
}

async function selectAdbDevice(serial) {
    if (S.wl.connected) {
        stopPolling();
        S.wl.connected = false;
        S.wl.xwebd = false;
        S.wl.sair = false;
        updateConnUI(false);
        updateConnStatus('xwebdConnStatus', false);
        updateConnStatus('assistantConnStatus', false);
        $('btnConnect').textContent = '连接';
        $('btnConnect').className = 'btn btn-primary';
        $('btnConnect').disabled = false;
        resetWirelessUI();
    }
    S.adb.serial = serial;
    S.adb.connected = true;
    $('btnAdbDisconnect').style.display = '';
    var items = document.querySelectorAll('.adb-device-item');
    for (var i = 0; i < items.length; i++) {
        items[i].classList.toggle('selected', items[i].getAttribute('data-serial') === serial);
    }
    await adbRefreshStatus();
    await adbRefreshDeviceInfo();
    await adbRefreshLogs();
    if (S.timers.adbInfo) clearInterval(S.timers.adbInfo);
    S.timers.adbInfo = setInterval(adbRefreshDeviceInfo, 10000);
}

async function adbRefreshStatus() {
    if (!S.adb.serial) return;
    var r = await api('/api/adb/sair-status?serial=' + encodeURIComponent(S.adb.serial));
    if (r.error || !r.sair) {
        // 2026-10-18 修复: 设备半连接时 sair-status 后端串行4-5条adb命令每条吃满
        // 10s超时, 前端15s先超时返回error——直接return会让内核状态永远停在"未检测"
        // (即"一直显示检测中")。降级: 改用较短的check探测, 仍失败则显示"无响应"
        var fb = await api('/api/adb/check?serial=' + encodeURIComponent(S.adb.serial));
        var xel = $('adbXwebdStatus');
        if (fb && fb.adb_available) {
            xel.textContent = fb.xwebd_installed ? '已安装' : '未安装';
            xel.className = 'svc-status ' + (fb.xwebd_installed ? 'svc-off' : 'svc-unknown');
        } else {
            xel.textContent = '无响应';
            xel.className = 'svc-status svc-unknown';
            toast('设备响应异常，请重新插拔USB后重试', 'error');
        }
        return;
    }

    var sair = r.sair || {};
    var xwebd = r.xwebd || {};
    var xwebdEl = $('adbXwebdStatus');

    if (xwebd.running) {
        xwebdEl.textContent = '运行中';
        xwebdEl.className = 'svc-status svc-on';
        $('btnAdbDeployXwebd').style.display = 'none';
        $('btnAdbStartXwebd').style.display = 'none';
        $('btnAdbRestartXwebd').style.display = '';
        $('btnAdbRemoveXwebd').style.display = '';
    } else {
        // 2026-10-07 修复: 原条件(sair.installed || 状态≠未检测)会让全新设备
        // (未装自定义sair且xwebd未运行)跳过内核安装检测, 部署区永远停在"未检测"
        var installed = await api('/api/adb/check?serial=' + encodeURIComponent(S.adb.serial));
        if (installed.xwebd_installed) {
            xwebdEl.textContent = '已安装';
            xwebdEl.className = 'svc-status svc-off';
            $('btnAdbDeployXwebd').style.display = 'none';
            $('btnAdbStartXwebd').style.display = '';
            $('btnAdbRestartXwebd').style.display = '';
            $('btnAdbRemoveXwebd').style.display = '';
        } else {
            xwebdEl.textContent = '未安装';
            xwebdEl.className = 'svc-status svc-unknown';
            $('btnAdbDeployXwebd').style.display = '';
            $('btnAdbStartXwebd').style.display = 'none';
            $('btnAdbRestartXwebd').style.display = 'none';
            $('btnAdbRemoveXwebd').style.display = 'none';
        }
    }

    var sairEl = $('adbSairStatus');
    var sairVer = sair.version || '';
    if (sair.custom_running) {
        sairEl.textContent = sairVer ? '运行中 ' + sairVer : '运行中';
        sairEl.className = 'svc-status svc-on';
        $('btnAdbDeploySairCold').textContent = '部署';
        $('btnAdbRemoveSair').style.display = '';
    } else if (sair.native_running) {
        sairEl.textContent = '原生运行中';
        sairEl.className = 'svc-status svc-off';
        $('btnAdbDeploySairCold').textContent = '部署';
        $('btnAdbRemoveSair').style.display = 'none';
    } else if (sair.custom_installed) {
        sairEl.textContent = sairVer ? '已安装 ' + sairVer : '已安装';
        sairEl.className = 'svc-status svc-off';
        $('btnAdbDeploySairCold').textContent = '部署';
        $('btnAdbRemoveSair').style.display = '';
    } else {
        sairEl.textContent = '未安装';
        sairEl.className = 'svc-status svc-unknown';
        $('btnAdbDeploySairCold').textContent = '部署';
        $('btnAdbRemoveSair').style.display = 'none';
    }
}

async function adbRefreshDeviceInfo() {
    if (!S.adb.serial) return;
    var r = await api('/api/adb/device-info?serial=' + encodeURIComponent(S.adb.serial));
    if (!r || r.error) return;
    $('adbDeviceInfo').style.display = '';
    $('adbModel').textContent = r.model || '--';
    $('adbKernel').textContent = r.kernel || '--';
    $('adbCpu').textContent = r.cpu || '--';
    $('adbIp').textContent = r.wifi_ip || '--';
    $('adbWifi').textContent = r.wifi_connected ? '已连接' : '未连接';
    $('adbUptime').textContent = formatUptime(r.uptime_s);
    $('adbMem').textContent = formatMem(r.mem_free_kb, r.mem_total_kb, r.mem_cached_kb);
    $('adbDisk').textContent = formatDisk(r.disk_used_kb, r.disk_total_kb);
    if (typeof wifiRefresh === 'function') wifiRefresh();
    updateViewportHeight();
}

async function adbDeployXwebd() {
    // 2026-10-18: 防重入覆盖全程——init-status 最坏30s + 部署耗时, 连点会堆积请求
    if (S.adb.deploying) return;
    S.adb.deploying = true;
    try {
        showWait('正在检测设备状态', 15);
        var initR;
        try {
            initR = await api('/api/adb/init-status?serial=' + encodeURIComponent(S.adb.serial || ''));
        } finally { hideWait(); }
        var isInit, skipConfirm = false;
        if (initR.error || initR.adb_available === false) {
            // 2026-10-18 保底: 检测失败(设备半连接典型)不硬性中止, 两道确认后允许强制部署
            // deploy_xwebd 后端自包含(push/chmod/看门狗/自启/启动), 不依赖检测结果
            var failReason = initR.error || 'ADB不可用';
            var force = await showConfirm(
                '⚠️ 设备状态检测失败\n\n'
                + '原因：' + failReason + '\n\n'
                + '这通常意味着设备处于半连接状态（adbd假死 / USB不稳 / 未确认授权），建议先重新插拔USB或重启设备后再试。\n\n'
                + '如仍要尝试，可强制部署（按新设备流程执行初始化并部署）。是否强制部署？',
                {danger: true, okText: '强制部署'});
            if (!force) return;
            var force2 = await showConfirm(
                '⚠️ 二次确认\n\n'
                + '设备状态未确认，即将按新设备流程强制部署面板内核。\n\n'
                + 'USB连接不稳定时部署可能耗时较长或失败。确定开始部署？',
                {danger: true, okText: '开始部署'});
            if (!force2) return;
            isInit = false;
            skipConfirm = true; // 强制部署的两道确认已含部署意图, 不再走常规确认
        } else {
            isInit = initR.initialized;
        }
        if (!skipConfirm) {
            var confirmMsg = isInit ? '确定部署面板内核？' : '检测到新设备，部署将自动完成初始化（创建启动脚本、配置ADB等）。确定继续？';
            if (!await showConfirm(confirmMsg)) return;
        }
        var progress = $('adbXwebdProgress');
        var bar = $('adbXwebdBar');
        var label = $('adbXwebdProgressLabel');
        progress.style.display = 'inline-flex';
        bar.style.width = '5%';
        label.textContent = isInit ? '部署中...' : '初始化设备...';
        $('btnAdbDeployXwebd').disabled = true;
        bar.style.width = '15%';
        if (isInit) label.textContent = '部署中...';

        showWait(isInit ? '正在部署面板内核' : '正在初始化并部署内核', 15);
        var r;
        try {
            r = await api('/api/deploy/xwebd', {
                method: 'POST',
                headers: { 'Content-Type': 'application/json' },
                body: JSON.stringify({ serial: S.adb.serial }),
            });
        } finally { hideWait(); }

        bar.style.width = '100%';
        $('btnAdbDeployXwebd').disabled = false;
        if (r.ok) {
            label.textContent = '完成';
            toast('面板内核部署成功', 'success');
            if (r.ip) $('deviceHost').value = r.ip;
            setTimeout(function() { progress.style.display = 'none'; adbRefreshStatus(); }, 1500);
        } else {
            label.textContent = '失败';
            toast('面板内核部署失败' + (r.error ? '：' + r.error : ''), 'error');
        }
    } finally {
        S.adb.deploying = false;
    }
}

async function adbStartXwebd() {
    showWait('正在启动面板内核', 15);
    var r;
    try {
        r = await api('/api/xwebd/restart', {
            method: 'POST',
            headers: { 'Content-Type': 'application/json' },
            body: JSON.stringify({ serial: S.adb.serial }),
        });
    } finally { hideWait(); }
    if (r.ok) { toast('面板内核已启动', 'success'); adbRefreshStatus(); }
    else toast('启动失败', 'error');
}

async function adbRestartXwebd() {
    if (!await showConfirm('确定重启面板内核？')) return;
    showWait('正在重启面板内核', 15);
    var r;
    try {
        r = await api('/api/xwebd/restart', {
            method: 'POST',
            headers: { 'Content-Type': 'application/json' },
            body: JSON.stringify({ serial: S.adb.serial }),
        });
    } finally { hideWait(); }
    if (r.ok) toast('面板内核已重启', 'success');
    else toast('重启失败', 'error');
    adbRefreshStatus();
}

async function adbRemoveXwebd() {
    if (!await showConfirm('确定卸载面板内核？', {danger: true})) return;
    showWait('正在卸载面板内核', 15);
    var r;
    try {
        r = await api('/api/xwebd/remove', {
            method: 'POST',
            headers: { 'Content-Type': 'application/json' },
            body: JSON.stringify({ serial: S.adb.serial }),
        });
    } finally { hideWait(); }
    if (r.ok) { toast('面板内核已卸载', 'success'); adbRefreshStatus(); }
    else toast('卸载失败', 'error');
}

// ==================== Launcher Deploy (T4.4) ====================

function _launcherSetStatus(text, cls) {
    var el = $('adbLauncherStatus');
    if (!el) return;
    el.textContent = text;
    el.className = 'svc-status ' + (cls || 'svc-unknown');
}

async function adbLauncherRefresh() {
    if (!S.adb || !S.adb.connected) { toast('请先连接 ADB 设备', 'error'); return; }
    _launcherSetStatus('检测中...', 'svc-unknown');
    var r = await api('/api/adb/launcher-status?serial=' + encodeURIComponent(S.adb.serial || ''));
    var info = $('adbLauncherInfo');
    if (!r.ok) {
        _launcherSetStatus('未注入', 'svc-unknown');
        if (info) info.textContent = r.error || '查询失败';
        return;
    }
    var L = r.launcher || {}, M = r.manager || {};
    var modeTxt = r.mode === 'factory' ? '原厂' : '注入态';
    _launcherSetStatus(modeTxt, r.mode === 'factory' ? 'svc-off' : 'svc-on');
    if (info) {
        info.innerHTML =
            '模式: <strong>' + modeTxt + '</strong> · 版本: ' + (L.version || '?') +
            ' · pid: ' + (L.pid || '无') + '<br>' +
            'launcher md5: ' + (L.md5 || '无').slice(0, 8) +
            (L.backup_md5 ? ' (备份 ' + L.backup_md5.slice(0, 8) + ')' : ' (无备份)') + '<br>' +
            'manager md5: ' + (M.md5 || '无').slice(0, 8) +
            (M.backup_md5 ? ' (备份 ' + M.backup_md5.slice(0, 8) + ')' : ' (无备份)') +
            ' · crash: ' + (r.boot_crash || '0');
    }
}

// 选择本地二进制文件 → 记录当前 target → 触发部署
var _launcherTarget = 'launcher';
function adbLauncherPick(target) {
    if (!S.adb || !S.adb.connected) { toast('请先连接 ADB 设备', 'error'); return; }
    _launcherTarget = target;
    var input = $('launcherFileInput');
    input.accept = '';
    input.value = '';
    input.click();
}

async function adbLauncherDeploy(input) {
    if (!input.files || !input.files.length) return;
    var file = input.files[0];
    var target = _launcherTarget;
    var label = target === 'launcher' ? 'launcher_new' : 'manager_patched';
    if (!await showConfirm('部署 ' + label + ' 到设备？\n\n文件: ' + file.name +
        '\n大小: ' + (file.size / 1024).toFixed(0) + ' KB' +
        '\n\n流程: 上传 → md5 校验 → 备份 → 原地覆盖。\n成功后需整机重启生效。')) {
        input.value = ''; return;
    }
    var info = $('adbLauncherInfo');
    if (info) info.textContent = '部署中: 上传 ' + file.name + ' ...';
    var fd = new FormData();
    fd.append('target', target);
    fd.append('serial', S.adb.serial || '');
    fd.append('file', file);
    var r;
    try {
        r = await api('/api/adb/launcher-deploy', { method: 'POST', body: fd });
    } catch (e) { input.value = ''; toast('部署请求失败: ' + e.message, 'error'); return; }
    input.value = '';

    var steps = (r.steps || []).map(function(s) {
        return (s.ok ? '✓ ' : '✗ ') + s.name + ': ' + s.detail;
    }).join('\n');
    if (r.ok) {
        var rbTxt = r.reboot_required ? '需整机重启生效' : 'resp 将自动拉起新程序';
        if (info) info.textContent = '部署成功 ' + (r.md5 || '').slice(0, 8) + ' · ' + rbTxt;
        toast(label + ' 部署成功 · ' + rbTxt, 'success');
        if (await showConfirm('部署成功（' + rbTxt + '）。' +
            (r.reboot_required ? '\n建议立即重启使新程序生效。' : '\n通常无需重启；如界面未刷新可手动重启。') + '\n\n' + steps)) {
            await api('/api/adb/reboot', {
                method: 'POST',
                headers: { 'Content-Type': 'application/json' },
                body: JSON.stringify({ serial: S.adb.serial }),
            });
            toast('设备重启中...', 'info');
            if (typeof adbWaitForReconnect === 'function') setTimeout(adbWaitForReconnect, 1500);
        }
        adbLauncherRefresh();
    } else {
        if (info) info.textContent = '部署失败: ' + (r.error || '未知错误');
        toast('部署失败: ' + (r.error || ''), 'error');
        if (steps) showConfirm('部署失败详情:\n\n' + steps);
    }
}

async function adbLauncherRollback(target) {
    if (!S.adb || !S.adb.connected) { toast('请先连接 ADB 设备', 'error'); return; }
    var label = target === 'launcher' ? 'launcher_new' : 'manager_patched';
    if (!await showConfirm('回滚 ' + label + ' 到设备上的备份版本？\n\n流程: 停进程 → 原地覆盖 → 整机重启。\n成功后需重启生效。', { danger: true })) return;
    var r = await api('/api/adb/launcher-rollback', {
        method: 'POST',
        headers: { 'Content-Type': 'application/json' },
        body: JSON.stringify({ serial: S.adb.serial, target: target }),
    });
    if (r.ok) {
        var rbTxt2 = r.reboot_required ? '需整机重启生效' : 'resp 将自动拉起旧程序';
        toast(label + ' 已回滚 · ' + rbTxt2, 'success');
        if (await showConfirm('回滚成功（' + rbTxt2 + '）。' +
            (r.reboot_required ? '\n建议立即重启。' : '\n通常无需重启。') )) {
            await api('/api/adb/reboot', {
                method: 'POST',
                headers: { 'Content-Type': 'application/json' },
                body: JSON.stringify({ serial: S.adb.serial }),
            });
            toast('设备重启中...', 'info');
            if (typeof adbWaitForReconnect === 'function') setTimeout(adbWaitForReconnect, 1500);
        }
        adbLauncherRefresh();
    } else {
        toast('回滚失败: ' + (r.error || ''), 'error');
    }
}

async function adbLauncherMode(factory) {
    if (!S.adb || !S.adb.connected) { toast('请先连接 ADB 设备', 'error'); return; }
    var msg = factory
        ? '切回原厂模式？\n\n将建立 DISABLE_B 标记，重启后 wrapper 跳过注入，走原厂桌面。\n这是可逆操作（用「恢复注入」切回）。'
        : '恢复注入模式？\n\n将删除 DISABLE_B 标记，重启后 wrapper 重新执行 S1/S2 bind，恢复到 launcher-stub。';
    if (!await showConfirm(msg, { danger: factory })) return;
    var r = await api('/api/adb/launcher-mode', {
        method: 'POST',
        headers: { 'Content-Type': 'application/json' },
        body: JSON.stringify({ serial: S.adb.serial, factory: factory }),
    });
    if (r.ok) {
        toast(r.message || '模式已切换，需重启生效', 'success');
        if (await showConfirm('模式已切换。是否立即重启设备生效？')) {
            await api('/api/adb/reboot', {
                method: 'POST',
                headers: { 'Content-Type': 'application/json' },
                body: JSON.stringify({ serial: S.adb.serial }),
            });
            toast('设备重启中...', 'info');
            if (typeof adbWaitForReconnect === 'function') setTimeout(adbWaitForReconnect, 1500);
        }
        adbLauncherRefresh();
    } else {
        toast('切换失败: ' + (r.error || ''), 'error');
    }
}

// ==================== T5.3 WiFi 设置（有线 ADB + wpa_cli） ====================

function _wifiSerial() {
    return (S.adb && S.adb.connected) ? (S.adb.serial || '') : null;
}

function _wifiMsg(text, isErr) {
    var el = $('wifiMessage');
    if (!el) return;
    el.textContent = text || '';
    el.style.color = isErr ? 'var(--danger, #ef4444)' : 'var(--text-muted, #889)';
}

function _wifiSignalBar(signal) {
    var n = Math.max(0, Math.min(4, Math.round((Number(signal) || 0) / 25)));
    return '▂▄▆█'.slice(0, n) + '░'.repeat(4 - n);
}

async function wifiRefresh() {
    var serial = _wifiSerial();
    if (serial === null) return;
    var q = '?serial=' + encodeURIComponent(serial);
    var sr = await api('/api/adb/wifi-status' + q, { timeout: 8000 });
    if (sr && sr.ok) {
        $('wifiSsid').textContent = sr.ssid || '--';
        $('wifiState').textContent = sr.wpa_state || '--';
        $('wifiIp').textContent = sr.ip_address || '--';
        $('wifiSignal').textContent = (sr.rssi ? sr.rssi + ' dBm (' + (sr.signal || 0) + '%) ' : '')
            + _wifiSignalBar(sr.signal);
        $('wifiSecurity').textContent = sr.security || '--';
        $('wifiMac').textContent = sr.mac || '--';
    }
    var nr = await api('/api/adb/wifi-networks' + q, { timeout: 8000 });
    if (!nr || !nr.ok) return;
    var nets = nr.networks || [];
    var html = '';
    for (var i = 0; i < nets.length; i++) {
        var n = nets[i];
        var label = n.ssid || '(空 SSID)';
        var tag = n.current ? ' · 当前' : (n.disabled ? ' · 已禁用' : '');
        html += '<div class="wifi-row">'
            + '<span class="wifi-row-main" title="' + escapeHtml(label) + '">' + escapeHtml(label) + '</span>'
            + '<span class="wifi-row-meta">id=' + escapeHtml(n.id) + tag + '</span>'
            + '<span class="wifi-row-actions">'
            + (n.current ? '' : '<button class="btn btn-ghost btn-xs" onclick="wifiNetworkAction(\'select\',\'' + escapeHtml(n.id) + '\')">切换</button>')
            + '<button class="btn btn-ghost btn-xs" onclick="wifiNetworkAction(\'' + (n.disabled ? 'enable' : 'disable') + '\',\'' + escapeHtml(n.id) + '\')">' + (n.disabled ? '启用' : '禁用') + '</button>'
            + '<button class="btn btn-danger btn-xs" onclick="wifiNetworkAction(\'remove\',\'' + escapeHtml(n.id) + '\')">删除</button>'
            + '</span></div>';
    }
    $('wifiKnownList').innerHTML = html || '<div class="empty-state">暂无已保存网络</div>';
}

async function wifiScan() {
    var serial = _wifiSerial();
    if (serial === null) { toast('请先连接 ADB 设备', 'error'); return; }
    showOverlay('wifiOverlay');
    _wifiMsg('正在扫描周边 AP...');
    try {
        var r = await api('/api/adb/wifi-scan?serial=' + encodeURIComponent(serial), { timeout: 20000 });
    } finally {
        hideOverlay('wifiOverlay');
    }
    if (!r || !r.ok) {
        _wifiMsg('扫描失败: ' + ((r && r.error) || '未知错误'), true);
        toast('WiFi 扫描失败', 'error');
        return;
    }
    var aps = r.networks || [];
    $('wifiScanCount').textContent = '(' + aps.length + ')';
    var html = '';
    for (var i = 0; i < aps.length; i++) {
        var a = aps[i];
        var label = a.ssid || '(隐藏网络)';
        var meta = _wifiSignalBar(a.signal) + ' ' + (a.rssi || '?') + 'dBm · ' + (a.security || '?')
            + (a.band ? ' · ' + a.band : '') + (a.configured ? ' · 已保存' : '');
        var unsupported = a.supported === false;
        if (unsupported) meta += ' · 频段不支持';
        html += '<div class="wifi-row">'
            + '<span class="wifi-row-main" title="' + escapeHtml(label) + '">' + escapeHtml(label) + '</span>'
            + '<span class="wifi-row-meta">' + escapeHtml(meta) + '</span>'
            + '<span class="wifi-row-actions">'
            + (unsupported ? '<span class="wifi-row-meta">不支持</span>' :
                '<button class="btn btn-ghost btn-xs" onclick="wifiPickAp(\''
                + encodeURIComponent(a.ssid || '').replace(/'/g, '%27') + '\',' + (a.hidden ? 'true' : 'false')
                + ')">连接</button>')
            + '</span></div>';
    }
    $('wifiApList').innerHTML = html || '<div class="empty-state">未扫描到热点</div>';
    _wifiMsg('扫描完成，共 ' + aps.length + ' 个热点；设备仅支持 2.4G，点击「连接」填入 SSID');
}

function wifiPickAp(ssidEnc, hidden) {
    var ssid = '';
    try { ssid = decodeURIComponent(ssidEnc || ''); } catch (e) { ssid = ssidEnc || ''; }
    $('wifiSsidInput').value = ssid;
    $('wifiHiddenCheck').checked = !!hidden;
    if (hidden) {
        $('wifiSsidInput').focus();
        _wifiMsg('该 AP 为隐藏网络，请输入准确 SSID 后点「连接」');
    } else {
        $('wifiPassInput').value = '';
        $('wifiPassInput').focus();
        _wifiMsg('已填入 ' + ssid + '，请输入密码后点「连接」');
    }
}

async function wifiDialog() {
    var serial = _wifiSerial();
    if (serial === null) { toast('请先连接 ADB 设备', 'error'); return; }
    try {
        var r = await api('/api/adb/wifi-dialog', {
            method: 'POST',
            headers: { 'Content-Type': 'application/json' },
            body: JSON.stringify({ serial: serial }),
        });
        if (r && r.ok) {
            _wifiMsg('已在设备屏幕弹出 WiFi 设置弹窗（' + (r.event || 'wifi_setup') + '），30 秒后自动关闭');
            toast('设备端 WiFi 设置弹窗已触发', 'success');
        } else {
            _wifiMsg('弹窗触发失败: ' + ((r && r.error) || '未知错误'), true);
            toast('设备端弹窗失败', 'error');
        }
    } catch (e) {
        _wifiMsg('弹窗触发异常: ' + (e && e.message ? e.message : e), true);
        toast('设备端弹窗失败', 'error');
    }
}

async function wifiConnect() {
    var serial = _wifiSerial();
    if (serial === null) { toast('请先连接 ADB 设备', 'error'); return; }
    var ssid = ($('wifiSsidInput').value || '').trim();
    var password = $('wifiPassInput').value || '';
    var hidden = $('wifiHiddenCheck').checked;
    if (!ssid) { toast('请输入 SSID', 'error'); return; }
    if (!await showConfirm('连接 WiFi：' + ssid + '\n\n切换过程中设备 IP 可能变化，请保持 USB 有线 ADB 连接。\n若连接失败将自动回滚到原网络。')) return;

    showOverlay('wifiOverlay');
    showWait('正在连接 ' + ssid, 30);
    var r;
    try {
        r = await api('/api/adb/wifi-connect', {
            method: 'POST',
            timeout: 60000,
            headers: { 'Content-Type': 'application/json' },
            body: JSON.stringify({ serial: serial, ssid: ssid, password: password || null, hidden: hidden }),
        });
    } finally {
        hideWait();
        hideOverlay('wifiOverlay');
    }
    if (r && r.ok) {
        $('wifiPassInput').value = '';
        _wifiMsg('连接成功: ' + (r.ssid || ssid) + ' · IP ' + ((r.status && r.status.ip_address) || '?'));
        toast('WiFi 已切换到 ' + (r.ssid || ssid), 'success');
    } else {
        var extra = (r && r.rolled_back) ? '（已自动回滚到原网络）' : '';
        _wifiMsg('连接失败: ' + ((r && r.error) || '未知错误') + extra, true);
        toast('WiFi 连接失败' + extra, 'error');
        if (r && r.steps && r.steps.length) showConfirm('连接过程:\n\n' + r.steps.join('\n'));
    }
    wifiRefresh();
}

async function wifiNetworkAction(action, netid) {
    var serial = _wifiSerial();
    if (serial === null) { toast('请先连接 ADB 设备', 'error'); return; }
    var names = { select: '切换', disable: '禁用', enable: '启用', remove: '删除' };
    if (action === 'remove' || action === 'select') {
        if (!await showConfirm('确认' + (names[action] || action) + '网络 id=' + netid + '？'
            + (action === 'select' ? '\n\n切换时请保持 USB 有线 ADB 连接。' : ''), { danger: action === 'remove' })) return;
    }
    var r = await api('/api/adb/wifi-network-action', {
        method: 'POST',
        headers: { 'Content-Type': 'application/json' },
        body: JSON.stringify({ serial: serial, action: action, netid: netid }),
    });
    if (r && r.ok) {
        toast('网络 ' + (names[action] || action) + ' 成功', 'success');
        wifiRefresh();
    } else {
        toast('操作失败: ' + ((r && r.error) || '未知错误'), 'error');
    }
}

async function adbDeploySair(mode) {
    if (!await showConfirm('确定部署语音助手？\n\n部署过程中设备将重启一次')) return;
    var progress = $('adbSairProgress');
    var bar = $('adbSairBar');
    var label = $('adbSairProgressLabel');
    progress.style.display = 'inline-flex';
    bar.style.width = '10%';
    label.textContent = '部署中...';
    $('btnAdbDeploySairCold').disabled = true;
    showWait('正在部署语音助手', 15);

    var r;
    try {
        r = await api('/api/adb/deploy-sair', {
            method: 'POST',
            headers: { 'Content-Type': 'application/json' },
            body: JSON.stringify({ serial: S.adb.serial, mode: 'cold' }),
        });
    } finally { hideWait(); }

    bar.style.width = '100%';
    $('btnAdbDeploySairCold').disabled = false;

    if (r.ok) {
        label.textContent = '完成';
        if (r.rebooting) {
            toast('语音助手部署成功，设备重启中...', 'success');
            setTimeout(function() { progress.style.display = 'none'; adbWaitForReconnect(); }, 1500);
        } else {
            toast('语音助手部署成功', 'success');
            setTimeout(function() { progress.style.display = 'none'; adbRefreshStatus(); }, 1500);
        }
    } else {
        label.textContent = '失败';
        toast('语音助手部署失败: ' + (r.error || ''), 'error');
    }
}

async function adbRemoveSair() {
    if (!await showConfirm('确定卸载语音助手？', {danger: true})) return;
    showWait('正在卸载语音助手', 15);
    var r;
    try {
        r = await api('/api/adb/uninstall-sair', {
            method: 'POST',
            headers: { 'Content-Type': 'application/json' },
            body: JSON.stringify({ serial: S.adb.serial }),
        });
    } finally { hideWait(); }
    if (r.ok) { toast('语音助手已卸载', 'success'); adbRefreshStatus(); }
    else toast('卸载失败: ' + (r.error || ''), 'error');
}

async function adbPoweroff() {
    if (!await showConfirm('确定关机？设备将完全断电', {danger: true})) return;
    toast('正在关机...', 'info');
    await api('/api/adb/poweroff', {
        method: 'POST',
        headers: { 'Content-Type': 'application/json' },
        body: JSON.stringify({ serial: S.adb.serial }),
    });
    adbDisconnect();
}

async function adbFactoryReset() {
    if (!await showConfirm('确定恢复出厂设置？\n\n⚠️ 仅清除小智·智伴项目相关文件（/var/upgrade目录下的自定义程序、脚本和日志），并非对设备本身恢复出厂设置。清除后设备将恢复为原生状态。', {danger: true})) return;
    showWait('正在恢复出厂设置', 15);
    var r;
    try {
        r = await api('/api/adb/factory-reset', {
            method: 'POST',
            headers: { 'Content-Type': 'application/json' },
            body: JSON.stringify({ serial: S.adb.serial }),
        });
    } finally { hideWait(); }
    if (r.ok) {
        stopPolling();
        S.wl.connected = false;
        S.wl.xwebd = false;
        S.wl.sair = false;
        updateConnUI(false);
        updateConnStatus('xwebdConnStatus', false);
        updateConnStatus('assistantConnStatus', false);
        $('btnConnect').textContent = '连接';
        $('btnConnect').className = 'btn btn-primary';
        $('btnConnect').disabled = false;
        resetWirelessUI();
        toast('恢复出厂设置完成，设备将重启', 'success');
        showWiredOverlays();
        waitForReconnect(_adbReconnectOpts());
    } else {
        toast('恢复出厂设置失败: ' + (r.error || '未知错误'), 'error');
    }
}

async function adbRefreshLogs() {
    await adbRefreshLogType('xwebd');
    await adbRefreshLogType('sair');
}

async function adbRefreshLogType(type) {
    if (!S.adb.serial) return;
    var r = await api('/api/adb/logs?serial=' + encodeURIComponent(S.adb.serial) + '&type=' + type + '&lines=80');
    if (!r || r.error) return;
    var lines = (r.logs || {})[type] || [];
    var containerId = type === 'xwebd' ? 'adbLogXwebd' : 'adbLogSair';
    var container = $(containerId);
    if (!container) return;
    if (!lines.length) { container.innerHTML = '<div class="empty-state">暂无日志</div>'; return; }
    var html = '';
    for (var i = 0; i < lines.length; i++) {
        if (lines[i]) html += '<div class="log-line">' + renderLogLine(lines[i]) + '</div>';
    }
    container.innerHTML = html;
    requestAnimationFrame(function() { container.scrollTop = container.scrollHeight; });
}

// ==================== Wireless Mode ====================

/* IP 记忆：URL ?host= > localStorage > 服务端已连接/默认地址。
 * Safari 不对无 name/autocomplete 的裸文本框做自动填充，故由页面显式持久化。 */
var HOST_STORAGE_KEY = 'zb_panel_host';
function getSavedHost() {
    try { return localStorage.getItem(HOST_STORAGE_KEY) || ''; } catch (e) { return ''; }
}
function saveHost(host) {
    try { localStorage.setItem(HOST_STORAGE_KEY, host); } catch (e) {}
    try {
        var u = new URL(window.location.href);
        u.searchParams.set('host', host);
        history.replaceState(null, '', u.toString());
    } catch (e) {}
}
async function restoreHost() {
    var input = $('deviceHost');
    if (!input) return;
    var host = '';
    try { host = new URL(window.location.href).searchParams.get('host') || ''; } catch (e) {}
    if (!host) host = getSavedHost();
    if (host) { input.value = host; return; }
    try {
        var r = await api('/api/info');
        if (r && !r.error) input.value = r.xwebd_host || r.default_host || '';
    } catch (e) {}
}

function showDiscoverResults(html) {
    var box = $('discoverResults');
    if (!box) return;
    box.innerHTML = html;
    box.style.display = html ? 'block' : 'none';
}
function hideDiscoverResults() { showDiscoverResults(''); }
function escHtml(s) {
    return String(s == null ? '' : s).replace(/[&<>"']/g, function(c) {
        return {'&':'&amp;','<':'&lt;','>':'&gt;','"':'&quot;',"'":'&#39;'}[c];
    });
}

/* 自动搜索局域网设备：后端多源发现（ADB + ARP / 同网段探测），前端一键连接 */
async function discoverDevices() {
    var btn = $('btnDiscover');
    if (!btn || btn.disabled) return;
    btn.disabled = true;
    btn.textContent = '搜索中...';
    showDiscoverResults('<div class="discover-meta">正在搜索局域网设备（ADB + 同网段探测）...</div>');
    try {
        var r = await api('/api/discover', { timeout: 15000 });
        if (r.error) {
            showDiscoverResults('<div class="discover-meta">搜索失败：' + escHtml(r.error) + '</div>');
            return;
        }
        var list = r.devices || [];
        var saved = getSavedHost();
        var html = '<div class="discover-item" data-host="localhost">' +
            '<div><div class="discover-host">localhost</div>' +
            '<div class="discover-meta">USB 直连（ADB 端口转发）</div></div>' +
            '<span class="discover-tag">USB</span></div>';
        list.forEach(function(d) {
            var tag = d.source === 'adb' ? 'ADB · 局域网' : '局域网';
            var meta = (d.version ? 'xwebd ' + escHtml(d.version) : 'xwebd 服务') +
                (d.host === saved ? ' · 上次连接' : '');
            html += '<div class="discover-item" data-host="' + escHtml(d.host) + '">' +
                '<div><div class="discover-host">' + escHtml(d.host) + '</div>' +
                '<div class="discover-meta">' + meta + '</div></div>' +
                '<span class="discover-tag">' + tag + '</span></div>';
        });
        if (!list.length) {
            html += '<div class="discover-meta">未发现设备：请确认设备与电脑在同一局域网、xwebd 已运行，或改用 USB 直连。</div>';
        }
        showDiscoverResults(html);
        /* 只发现 1 台且当前未连接时自动填入并直连，省去一次点击 */
        if (list.length === 1 && !S.wl.connected) {
            $('deviceHost').value = list[0].host;
            hideDiscoverResults();
            toast('自动发现设备 ' + list[0].host + '，正在连接...', 'info');
            connectDevice();
        }
    } catch (e) {
        showDiscoverResults('<div class="discover-meta">搜索异常：' + escHtml(e && e.message || e) + '</div>');
    } finally {
        btn.disabled = false;
        btn.textContent = '搜索设备';
    }
}

function connectDiscoveredHost(host) {
    $('deviceHost').value = host;
    hideDiscoverResults();
    if (S.wl.connected) {
        toast('当前已连接设备，请先点击「断开」再切换', 'info');
        return;
    }
    connectDevice();
}

async function connectDevice() {
    var btn = $('btnConnect');
    if (S.wl.connected) {
        stopPolling();
        S.wl.connected = false;
        S.wl.xwebd = false;
        S.wl.sair = false;
        updateConnUI(false);
        updateConnStatus('xwebdConnStatus', false);
        updateConnStatus('assistantConnStatus', false);
        $('btnConnect').textContent = '连接';
        $('btnConnect').className = 'btn btn-primary';
        $('btnConnect').disabled = false;
        resetWirelessUI();
        toast('已断开连接', 'info');
        return;
    }
    var host = $('deviceHost').value.trim();
    if (!host) { toast('请输入设备IP地址', 'error'); return; }
    S.wl.host = host;
    btn.disabled = true;
    btn.textContent = '连接中...';
    flashEl(btn);
    showWirelessOverlays();

    if (S.adb.serial) {
        if (S.timers.adbInfo) { clearInterval(S.timers.adbInfo); S.timers.adbInfo = null; }
        S.adb.serial = null;
        S.adb.connected = false;
        resetWiredUI();
    }

    var r;
    try {
        r = await api('/api/connect', {
            method: 'POST',
            headers: { 'Content-Type': 'application/json' },
            body: JSON.stringify({ host: host }),
        });
    } catch (e) {
        r = { ok: false, error: '连接请求异常: ' + (e && e.message || e) };
    }

    try {
    if (r.ok && r.xwebd_connected) {
        S.wl.connected = true;
        S.wl.xwebd = true;
        saveHost(host);
        updateConnUI(true);
        btn.textContent = '断开';
        btn.className = 'btn btn-danger';
        btn.disabled = false;
        toast('连接设备成功', 'success');
        startPolling();
        refreshAll();
        updateConnStatus('xwebdConnStatus', true);

        var ar = await api('/api/assistant/status');
        var ad = ar.data || ar;
        if (!ar.error && ad.running) {
            S.wl.sair = true;
            updateConnStatus('assistantConnStatus', true);
            toast('语音助手已连接', 'success');
        } else {
            S.wl.sair = false;
            updateConnStatus('assistantConnStatus', false);
            toast('语音助手未运行', 'info');
        }
        updateSairLocks();
    } else {
        S.wl.xwebd = false;
        S.wl.sair = false;
        updateConnStatus('xwebdConnStatus', false);
        updateConnStatus('assistantConnStatus', false);
        updateSairLocks();
        toast(r.error ? '连接失败：' + r.error : '连接失败', 'error');
    }

    } catch (e) {
        toast('连接过程异常: ' + (e && e.message || e), 'error');
    } finally {
    hideWirelessOverlays();
    if (!S.wl.connected) { btn.disabled = false; btn.textContent = '连接'; btn.className = 'btn btn-primary'; }
    }
}

function resetWirelessUI() {
    $('devModel').textContent = '--';
    $('devKernel').textContent = '--';
    $('devCpu').textContent = '--';
    $('devCpuUsage').textContent = '--';
    $('devWifi').textContent = '--';
    $('devUptime').textContent = '--';
    $('devMem').textContent = '--';
    $('devDisk').textContent = '--';
    $('assistantInstalled').textContent = '--';
    $('assistantVersion').textContent = '--';
    $('assistantPid').textContent = '--';
    $('assistantActivation').textContent = '--';
    $('assistantState').textContent = '空闲';
    $('assistantState').className = 'status-pill state-idle';
    $('xwebdStatus').textContent = '--';
    $('xwebdVersion').textContent = '--';
    $('cfgMcpEndpoint').value = '';
    $('cfgSairLogLevel').value = '';
    $('cfgListeningMode').value = 'autostop';
    $('cfgAecMode').value = 'local';
    updateAecVisibility();
    $('cfgCustomWsUrl').value = '';
    $('cfgBootPushDisable').checked = false;
    $('cfgLimitEnable').checked = false;
    $('cfgLimitMinutes').value = '';
    $('cfgLimitDelayTool').checked = false;
    $('cfgLimitSched').checked = false;
    document.querySelectorAll('#schedDays input[type=checkbox]').forEach(function(cb) { cb.checked = false; });
    $('limitStat').textContent = '今日已用 -- 分钟（未启用）';
    $('cfgScreenOffSec').value = '';
    $('cfgDnsCacheTtl').value = '';
    var bls = $('blSlider'); /* 背光滑条已迁 lights 插件条目, 元素可能不存在 */
    if (bls) { bls.value = 400; }
    var blv = $('blValue');
    if (blv) blv.textContent = '--';
    var blp = $('blPersist');
    if (blp) blp.checked = false;
    $('volSlider').value = 20;
    $('volValue').textContent = '--';
    var usbReset = $('devUsbMode'); /* USB 模式已迁插件卡, 元素可能不存在 */
    if (usbReset) usbReset.textContent = '--';
    S.usbMode = '';
    $('cfgListenTimeout').value = '';
    $('cfgSessionTimeout').value = '';
    $('cfgWakeupCooldown').value = '';
    $('cfgWsPingInterval').value = '';
    $('cfgLogLevel').value = 'ERROR';
    $('cfgLauncherLogLevel').value = 'ERROR';
    $('cfgUploadMax').value = '10';
    $('launcherInstalled').textContent = '--';
    $('launcherVersion').textContent = '--';
    $('deployLauncherVersion').textContent = '--';
    $('deployXwebdVersion').textContent = '--';
    $('deployAssistantVersion').textContent = '--';
    ['ovXwebdMeta', 'ovAssistantMeta', 'ovLauncherMeta'].forEach(function(id) {
        if ($(id)) $(id).textContent = '--';
    });
    $('diagContainer').innerHTML = '<div class="empty-state">点击「运行自检」检测设备是否满足语音助手运行环境</div>';
    $('fileContainer').innerHTML = '<div class="empty-state">等待连接设备...</div>';
    $('logXwebd').innerHTML = '<div class="empty-state">等待连接设备...</div>';
    $('logAssistant').innerHTML = '<div class="empty-state">等待连接设备...</div>';
    $('logLauncher').innerHTML = '<div class="empty-state">等待连接设备...</div>';
    if ($('logPanel')) $('logPanel').innerHTML = '<div class="empty-state">暂无日志</div>';
    if ($('logPanelWired')) $('logPanelWired').innerHTML = '<div class="empty-state">暂无日志</div>';
    $('xwebdSvcList').innerHTML = '<div class="empty-state">等待连接设备...</div>';
    $('cfgPrecache').checked = false;
    S.svcData = null;
    S.lightsCtrl = null;
    S.batteryDetail = null;
    S.batteryCap = null;
    $('processContainer').innerHTML = '<div class="empty-state">等待连接设备...</div>';
    $('processSummary').textContent = '';
    _procCache = [];
    _procSummary = {};
    _diagBundleText = '';
    $('btnXwebdRestart').style.display = '';
    $('btnXwebdRemove').style.display = '';
    $('btnXwebdUpdate').style.display = '';
    $('btnDeploy').disabled = false;
    $('btnUpdate').disabled = false;
    var btnActivate = $('btn-activate');
    if (btnActivate) btnActivate.disabled = true;
    var upgradeProgress = $('upgradeProgress');
    if (upgradeProgress) upgradeProgress.style.display = 'none';
    $('footerInfo').textContent = '--';
    S.wl.sairInstalled = false;
    S.wl.sairNativeRunning = false;
    S.mcpEditingIdx = -1;
    renderMcpTools();
    updateSairLocks();
}

function resetWiredUI() {
    $('adbDeviceList').innerHTML = '<div class="empty-state">点击「扫描设备」检测通过USB连接的设备</div>';
    $('adbDeviceInfo').style.display = 'none';
    $('adbModel').textContent = '--';
    $('adbKernel').textContent = '--';
    $('adbCpu').textContent = '--';
    $('adbIp').textContent = '--';
    $('adbWifi').textContent = '--';
    $('adbUptime').textContent = '--';
    $('adbMem').textContent = '--';
    $('adbDisk').textContent = '--';
    $('adbXwebdStatus').textContent = '未检测';
    $('adbXwebdStatus').className = 'svc-status svc-unknown';
    $('adbSairStatus').textContent = '未检测';
    $('adbSairStatus').className = 'svc-status svc-unknown';
    $('btnAdbDeployXwebd').style.display = '';
    $('btnAdbStartXwebd').style.display = 'none';
    $('btnAdbRestartXwebd').style.display = 'none';
    $('btnAdbRemoveXwebd').style.display = 'none';
    $('wiredDiagContainer').innerHTML = '<div class="empty-state">部署前点击「运行自检」检测设备是否满足 xwebd 运行环境</div>';
    $('logPanelWired').innerHTML = '<div class="empty-state">暂无日志</div>';
}

function updateConnUI(online) {
    var pill = $('connStatus');
    if (online) {
        pill.className = 'status-pill online';
        pill.innerHTML = '<span class="status-dot online"></span>在线';
    } else {
        pill.className = 'status-pill offline';
        pill.innerHTML = '<span class="status-dot offline"></span>离线';
    }
}

function updateConnStatus(id, state) {
    var el = document.getElementById(id);
    var dot = el.querySelector('.conn-dot');
    if (state === true || state === 'connected') {
        dot.className = 'conn-dot connected';
        el.lastChild.textContent = '已连接';
    } else if (state === 'not_installed') {
        dot.className = 'conn-dot not-installed';
        el.lastChild.textContent = '未安装';
    } else {
        dot.className = 'conn-dot disconnected';
        el.lastChild.textContent = '未连接';
    }
}

function updateSairLocks() {
    document.querySelectorAll('.sair-required').forEach(function(el) {
        el.classList.toggle('sair-locked', !S.wl.sair);
    });
}

function startPolling() {
    stopPolling();
    S.timers.status = setInterval(refreshStatus, 5000);
    syncDeviceLogStreams();
}

function stopPolling() {
    if (S.timers.status) { clearInterval(S.timers.status); S.timers.status = null; }
    stopDeviceLogStreams();
}

function refreshAll() {
    refreshStatus();
    refreshAssistantStatus();
    refreshXwebdStatus();
    refreshXwebdServices();
    refreshLauncherStatus();
    refreshPlugins();
    refreshProcesses();
    refreshFiles();
    refreshBacklight();
    refreshUsbMode();
    refreshBatteryDetail();
    if (S.mode === 'wired') refreshLogPanel('panel', false);
    if (S.mode === 'wireless' && S.wlTab === 'logs') {
        ['xwebd', 'assistant', 'launcher'].forEach(function(s) { refreshLogPanel(s, false); });
    }
    refreshConfig();
}

// ==================== 音量 / USB 模式 / 电池详情（sair 原生 sound + battery 插件） ====================

function volOnInput() {
    var s = $('volSlider');
    $('volValue').textContent = s.value;
    var pct = (s.value - s.min) / (s.max - s.min) * 100;
    s.style.setProperty('--fill', pct + '%');
}

async function volSave() {
    if (!S.wl.connected) return;
    var v = parseInt($('volSlider').value, 10);
    var r = await api('/api/assistant/config', {
        method: 'PUT',
        headers: { 'Content-Type': 'application/json' },
        body: JSON.stringify({ volume: v }),
    });
    if (r.ok || !r.error) toast('音量已设置为 ' + v + '/40', 'success');
    else toast('音量设置失败: ' + (r.error || ''), 'error');
}

/* 低频同步音量滑条(语音 volume_up/down 或设备物理按键改过) */
async function refreshVolumeOnly() {
    if (!S.wl.connected) return;
    var r = await api('/api/assistant/config');
    if (r.error || r.volume === undefined || r.volume < 0) return;
    if (parseInt($('volSlider').value, 10) !== r.volume) {
        $('volSlider').value = r.volume;
        volOnInput();
    }
}

var USB_MODE_MAP = {
    adb: 'ADB 调试',
    mass_adb: '存储+ADB',
    charge: '仅充电',
    disabled: '已关闭'
};

var S_USB_MODE = { mode: '' }; /* refreshUsbMode 缓存, 插件卡显示用 */

async function refreshUsbMode() {
    if (!S.wl.connected) return;
    var r = await api('/api/usb/mode');
    if (r.error) return;
    var d = r.data || r;
    if (d.mode) {
        S.usbMode = d.mode;
        var usbEl = $('devUsbMode');
        if (usbEl) usbEl.textContent = USB_MODE_MAP[d.mode] || d.mode;
    }
}

async function refreshBatteryDetail() {
    if (!S.wl.connected) return;
    /* battery 插件在线才可读; 未装/离线无详情 */
    var r = await api('/api/plugin/battery/status');
    if (r.error) {
        S.batteryDetail = null;
        return;
    }
    var d = r.data || r;
    S.batteryDetail = d;
    /* 详情数据渲染进插件管理卡 battery 条目; 设备状态卡不再显示电量
     * (2026-08-31 用户指正: 电量属电池守护插件数据, 整合进插件条目) */
    refreshPlugins();
}

// ==================== 屏幕背光（lights 插件 / 内置回落; 控件在插件卡） ====================

async function refreshBacklight() {
    if (!S.wl.connected) return;
    var r = await api('/api/backlight');
    if (r.error) return;
    var d = r.data || r;
    /* 控件已迁 lights 插件条目(由 refreshPlugins 渲染), 此处只更新状态缓存 */
    S.lightsCtrl = { brightness: d.brightness, persist: !!d.enable };
    refreshPlugins();
}

function blOnInput() {
    var s = $('blSlider');
    var v = $('blValue');
    if (!s || !v) return; /* 控件随 lights 插件条目渲染, 断连/未装时不存在 */
    v.textContent = s.value;
    var pct = (s.value - s.min) / (s.max - s.min) * 100;
    s.style.setProperty('--fill', pct + '%');
}

async function blSave() {
    if (!S.wl.connected) return;
    var s = $('blSlider');
    if (!s) return;
    var v = parseInt(s.value, 10);
    var r = await api('/api/backlight', {
        method: 'PUT',
        headers: { 'Content-Type': 'application/json' },
        body: JSON.stringify({ brightness: v }),
    });
    if (r.ok || !r.error) {
        toast('背光已设置为 ' + v, 'success');
        /* 修复(2026-08-31): 不更新缓存会被 5s 轮询的 refreshPlugins 用旧值
         * 重渲染滑条, 表现为"拉到10马上跳回500"。取设备返回值(经clamp) */
        var d = r.data || r;
        S.lightsCtrl = S.lightsCtrl || {};
        S.lightsCtrl.brightness = d.brightness || v;
        var bs = $('blSlider'), bv = $('blValue');
        if (bs) bs.value = S.lightsCtrl.brightness;
        if (bv) bv.textContent = S.lightsCtrl.brightness;
        if (bs) blOnInput();
    } else {
        toast('背光设置失败: ' + (r.error || ''), 'error');
    }
}

async function blSavePersist() {
    if (!S.wl.connected) return;
    var p = $('blPersist');
    if (!p) return;
    var en = p.checked ? 1 : 0;
    var r = await api('/api/backlight', {
        method: 'PUT',
        headers: { 'Content-Type': 'application/json' },
        body: JSON.stringify({ enable: en }),
    });
    if (r.ok || !r.error) {
        toast(en ? '已开启持久生效（亮度设置重启后保留）' : '已关闭持久生效', 'success');
        var d = r.data || r;
        if (d.brightness) {
            var bs = $('blSlider'), bv = $('blValue');
            if (bs) bs.value = d.brightness;
            if (bv) bv.textContent = d.brightness;
            if (bs) blOnInput();
        }
    } else {
        toast('设置失败: ' + (r.error || ''), 'error');
        var bp = $('blPersist');
        if (bp) bp.checked = !en;
    }
}

async function refreshStatus() {
    if (!S.wl.connected) return;
    try {
        var r = await api('/api/status');
        if (r.error) {
            $('footerInfo').textContent = '状态获取失败';
            return;
        }
        var d = r.data || r;
        $('devModel').textContent = d.model || '--';
        $('devKernel').textContent = d.kernel || '--';
        $('devCpu').textContent = d.cpu || '--';
        $('devCpuUsage').textContent = (d.cpu_usage >= 0) ? d.cpu_usage + '%' : '--';
        var wifiOk = d.wifi_connected;
        if (S.wl.connected && !wifiOk && d.wifi_ip) wifiOk = true;
        $('devWifi').textContent = wifiOk ? '已连接' : '未连接';
        S.batteryCap = d.battery_cap; /* 电量百分比缓存, 电池守护插件条目展示用 */
        $('devUptime').textContent = formatUptime(d.uptime_s);
        $('devMem').textContent = formatMem(d.mem_free_kb, d.mem_total_kb, d.mem_cached_kb);
        $('devDisk').textContent = formatDisk(d.disk_used_kb, d.disk_total_kb);
        refreshBatteryDetail();
        S._tick = (S._tick || 0) + 1;
        if (S._tick % 6 === 0) refreshVolumeOnly(); /* 30s 拉一次音量(语音调音量后同步) */
        if (S._tick % 6 === 3) refreshBacklight();  /* 30s 错峰拉一次背光(外部修改后同步) */
        if (d.state) {
            var stateEl = $('assistantState');
            if (stateEl) {
                stateEl.textContent = STATE_MAP[d.state] || d.state;
                stateEl.className = 'status-pill state-' + d.state.toLowerCase();
            }
        }
        $('footerInfo').textContent = (d.model || '?') + ' · ' + (d.wifi_ip || S.wl.host || '?');
    } catch(e) {
        $('footerInfo').textContent = '状态获取异常';
    }
}

/* 服务概览统一渲染：状态点 + 运行状态 + 版本号；PID/日志级别下沉为悬浮提示 */
function setSvcOverview(id, state, version, detail) {
    var el = $(id);
    if (!el) return;
    var states = {
        running:       { cls: 'connected',     text: '已运行' },
        native:        { cls: 'connected',     text: '原生运行中' },
        stopped:       { cls: 'disconnected',  text: '未运行' },
        not_installed: { cls: 'not-installed', text: '未安装' }
    };
    var st = states[state] || states.not_installed;
    el.innerHTML = '<span class="conn-dot svc-overview-dot ' + st.cls + '"></span>' +
        st.text + (version ? ' · v' + version : ' · --');
    el.title = detail || '';
}

/* 概览「配置」直达对应设置卡片 */
function openServiceSettings(cardId) {
    switchWirelessTab('settings');
    var el = document.getElementById(cardId);
    if (el) setTimeout(function() { el.scrollIntoView({ behavior: 'smooth', block: 'center' }); }, 40);
}

async function refreshAssistantStatus() {
    if (!S.wl.connected) return;
    var r = await api('/api/assistant/status');
    if (r.error) return;
    var d = r.data || r;
    var label = '未安装';
    if (d.installed && d.running) label = '运行中';
    else if (d.native_running) label = '原生运行中';
    else if (d.installed) label = '已安装 (未运行)';
    $('assistantInstalled').textContent = label;
    $('assistantVersion').textContent = d.version || '--';
    $('assistantPid').textContent = d.pid || '--';
    $('btnDeploy').disabled = d.installed && d.running;
    $('btnUpdate').disabled = !d.installed;
    var btnActivate = $('btn-activate');
    if (btnActivate) btnActivate.disabled = !d.running;
    if (d.activated || d.activation_code) {
        renderActivationCode(d.activation_code || '', d.activated);
    } else {
        var actEl = $('assistantActivation');
        actEl.textContent = '未激活';
        actEl.style.color = 'var(--text-muted)';
    }
    if (d.log_level) $('cfgSairLogLevel').value = d.log_level;
    if (d.listen_timeout) $('cfgListenTimeout').value = Math.round(d.listen_timeout / 1000);
    if (d.session_timeout) $('cfgSessionTimeout').value = Math.round(d.session_timeout / 1000);
    if (d.wakeup_cooldown) $('cfgWakeupCooldown').value = Math.round(d.wakeup_cooldown / 1000);
    if (d.ws_ping_interval) $('cfgWsPingInterval').value = Math.round(d.ws_ping_interval / 1000);
    var wasConnected = S.wl.sair;
    S.wl.sair = d.running;
    S.wl.sairInstalled = d.installed;
    S.wl.sairNativeRunning = d.native_running || false;
    if (d.running) updateConnStatus('assistantConnStatus', true);
    else if (d.installed) updateConnStatus('assistantConnStatus', false);
    else if (d.native_running) updateConnStatus('assistantConnStatus', false);
    else updateConnStatus('assistantConnStatus', 'not_installed');
    if (wasConnected !== S.wl.sair) {
        updateSairLocks();
        if (S.wl.sair) refreshConfig();
    }
    var ovState = 'not_installed';
    if (d.running) ovState = 'running';
    else if (d.native_running) ovState = 'native';
    else if (d.installed) ovState = 'stopped';
    setSvcOverview('ovAssistantMeta', ovState, d.version,
        (d.pid ? 'PID ' + d.pid : '') + (d.log_level ? ' · 日志 ' + d.log_level : ''));
    var depV = $('deployAssistantVersion');
    if (depV) depV.textContent = d.version || '--';
    var notInstalledEl = $('assistantNotInstalledOverlay');
    if (notInstalledEl) {
        var showOverlay = !d.installed || d.native_running;
        notInstalledEl.style.display = showOverlay ? 'flex' : 'none';
        var textEl = $('notInstalledText');
        if (textEl) {
            if (d.native_running) textEl.textContent = '原生语音助手运行中';
            else textEl.textContent = '未安装语音助手';
        }
    }
}

async function refreshXwebdStatus() {
    if (!S.wl.connected) return;
    var running = false;
    try {
        var vr = await api('/api/xwebd/version');
        if (!vr.error && vr.version) {
            running = true;
            S.xwebdVersion = vr.version;
            $('xwebdVersion').textContent = 'v' + vr.version;
            var depX = $('deployXwebdVersion');
            if (depX) depX.textContent = 'v' + vr.version;
        }
    } catch(e) {}
    try {
        var sr = await api('/api/services');
        if (!sr.error && sr.xwebd && sr.xwebd.running) {
            running = true;
            $('xwebdStatus').textContent = '运行中';
            updateConnStatus('xwebdConnStatus', true);
        } else if (!sr.error) {
            $('xwebdStatus').textContent = '未运行';
            updateConnStatus('xwebdConnStatus', false);
        }
    } catch(e) {}
    setSvcOverview('ovXwebdMeta', running ? 'running' : 'stopped', S.xwebdVersion);
}

/* 启动器状态：版本、日志级别、待生效升级包 */
async function refreshLauncherStatus() {
    if (!S.wl.connected) return;
    var r = await api('/api/launcher/status');
    if (r.error) return;
    var d = r.data || r;
    var ver = d.version || '--';
    var inst = d.installed ? '已注入' : '未安装';
    var li = $('launcherInstalled');
    if (li) li.textContent = inst;
    var lv = $('launcherVersion');
    if (lv) lv.textContent = ver;
    var dlv = $('deployLauncherVersion');
    if (dlv) dlv.textContent = ver;
    var ovState = d.running ? 'running' : (d.installed ? 'stopped' : 'not_installed');
    setSvcOverview('ovLauncherMeta', ovState, ver === 'unknown' ? '' : ver,
        (d.pid ? 'PID ' + d.pid : '') + (d.log_level ? ' · 日志 ' + d.log_level : ''));
    var status = $('launcherConnStatus');
    if (status) {
        status.innerHTML = '<span class="conn-dot ' + (d.installed ? 'connected' : 'disconnected') + '"></span>' + inst;
    }
    var info = $('launcherDeployInfo');
    if (info) {
        info.textContent = d.pending
            ? '检测到待生效升级包 /var/upgrade/launcher_new，点击「更新」可重新校验并应用。'
            : '从本地最新构建更新启动器：上传 launcher_new → 校验 ELF 头 → 备份当前版本为 launcher_backup → 替换 launcher 并热更新（不重启设备，PID 不变）。连续 3 次启动异常将自动回退原厂。';
    }
}

async function saveLauncherConfig() {
    var sel = $('cfgLauncherLogLevel');
    if (!sel) return;
    var r = await api('/api/xwebd/config', {
        method: 'PUT',
        headers: { 'Content-Type': 'application/json' },
        body: JSON.stringify({ launcher_log_level: sel.value }),
    });
    if (r.ok || !r.error) toast('启动器日志级别已保存', 'success');
    else toast('保存失败', 'error');
}

async function restoreLauncherDefaults() {
    if (!await showConfirm('确定将启动器日志级别恢复为默认值 ERROR？', {icon: '🔄'})) return;
    $('cfgLauncherLogLevel').value = 'ERROR';
    await saveLauncherConfig();
}

function openLauncherLogs() {
    switchWirelessTab('logs');
    var sel = $('logSearchScope');
    if (sel) { sel.value = 'launcher'; applyLogSearch(); }
    var c = $('logLauncher');
    if (c) c.scrollIntoView({ behavior: 'smooth', block: 'nearest' });
}

/* 启动器无线更新：与 doHotUpdate / doXwebdUpdate 一致，直接取本地最新产物更新 */
async function doLauncherUpdate() {
    if (S.busy) return;
    S.busy = true;
    try {
        var statusR = await api('/api/launcher/status');
        var sd = statusR.data || statusR;
        if (statusR.error) {
            toast('无法获取启动器状态', 'error');
            return;
        }
        var lv = await api('/api/local-versions');
        if (lv.error) {
            toast('无法获取本地版本信息', 'error');
            return;
        }
        if (!lv.launcher_available) {
            toast('无可更新版本', 'info');
            return;
        }
        var oldVersion = sd.version || '';
        var oldPid = sd.pid || 0;
        var newVer = lv.launcher || '';
        if (oldVersion && newVer && oldVersion === newVer) {
            toast('无可更新版本', 'info');
            return;
        }
        var verInfo = '';
        if (oldVersion || newVer) verInfo = '\n\n当前 v' + oldVersion + ' → v' + newVer;
        if (!await showConfirm('确定更新启动器？' + verInfo +
            '\n\n将自动上传本地最新 launcher_new，校验 ELF 头、备份当前版本并热更新（不重启设备，PID 不变）')) return;
        toast('正在更新启动器...', 'info');
        var r = await api('/api/launcher/upgrade', {
            method: 'POST',
            headers: { 'Content-Type': 'application/json' },
            body: JSON.stringify({ method: 'hot' }),
        });
        if (r.error) {
            if (r.error === '无可更新版本') toast('无可更新版本', 'info');
            else toast('启动器更新失败: ' + r.error, 'error');
            return;
        }
        var method = r.method || (r.data && r.data.method) || 'hot_update';
        if (method !== 'hot_update') {
            toast('启动器已更新，设备正在重启...', 'success');
            showWirelessOverlays();
            wirelessWaitForReconnect();
            return;
        }
        toast('热更新指令已发送，等待启动器重启...', 'info');
        var success = false;
        for (var i = 0; i < 12; i++) {
            await new Promise(function(resolve) { setTimeout(resolve, 1000); });
            try {
                var sr = await api('/api/launcher/status');
                var s2 = sr.data || sr;
                if (!s2.error && s2.running && s2.version &&
                    (s2.version !== oldVersion || (i >= 2 && oldPid && s2.pid === oldPid))) {
                    success = true;
                    toast('启动器热更新成功！版本 ' + (oldVersion || '?') + ' → ' + s2.version +
                          '（PID ' + (s2.pid || '?') + '，未重启设备）', 'success');
                    break;
                }
            } catch (e) {}
        }
        if (!success) toast('热更新已触发，请刷新状态确认', 'info');
        refreshLauncherStatus();
    } catch (e) {
        toast('更新异常: ' + (e && e.message || e), 'error');
    } finally {
        S.busy = false;
    }
}

/* ==================== xwebd 服务与功能（原服务状态卡拆解并入各卡） ====================
 * 自启动/看门狗为必开安全机制(关掉=重启失联/崩溃循环无回退), 只显示状态不给开关;
 * telnet 渲染在面板内核管理卡(纯 xwebd 域, 无插件承接);
 * 呼吸灯为 xwebd 内置能力(不依赖 lights 插件), 常驻展示在本卡; 按键背光/usb_lun/背光滑条
 * 仍渲染在插件管理卡对应插件条目(2026-08-31 用户指正: 插件提供的功能应显示在插件管理栏
 * 对应插件项中, 不应散落其他位置); 音频预缓存(sair 域)在语音助手管理卡。 */
async function refreshXwebdServices() {
    if (!S.wl.connected) return;
    var r = await api('/api/services');
    if (r.error) return;
    var d = r.data || r;
    S.svcData = d;

    var html = '';
    /* 必开项(自启动/看门狗)不展示: 用户指正属"废话"信息 */
    var togglable = [
        { name: '顶部呼吸灯（精灵触角）', service: 'led', on: d.led && d.led.enabled,
          tip: '设备顶部精灵触角的呼吸灯。关闭仅熄灯，不影响语音唤醒与播放；开关状态写入持久配置，重启保留。' },
        { name: '夜间定时熄灯（22:00–07:00）', service: 'led_night', on: d.led && d.led.night_mode,
          tip: '开启后每天 22:00–07:00 自动熄灭顶部呼吸灯，白天恢复为手动设置的开关状态；夜间手动开灯仍有效。' },
        { name: '低电保护（预警 + 自动关机）', service: 'low_bat_guard',
          on: d.power && d.power.low_bat_guard && d.power.low_bat_guard.enabled,
          tip: '放电且未充电时：≤20%或3.55V显示低电预警；≤5%或3.35V连续2秒自动关机，避免锂电深度放电。与设备设置中心共享同一开关。' },
        { name: 'Telnet 终端', service: 'telnet', on: d.telnet && d.telnet.running, hint: '调试用' }
    ];
    togglable.forEach(function(item) {
        html += '<div class="svc-item">';
        html += '<span class="svc-name">' + item.name + '</span>';
        if (item.tip) html += tip(item.tip);
        html += '<label class="svc-toggle">';
        html += '<input type="checkbox"' + (item.on ? ' checked' : '') + ' onchange="toggleService(\'' + item.service + '\', this.checked)">';
        html += '<span class="svc-toggle-track"><span class="svc-toggle-thumb"></span></span>';
        html += '</label>';
        if (item.hint) html += '<span class="svc-hint">' + item.hint + '</span>';
        html += '</div>';
    });
    /* T5.64 定时关机：关闭 / 相对时长 / 指定时间点（HH:MM + 一次性|每日重复），与设备设置中心同源 */
    var ts = d.power && d.power.timed_shutdown;
    if (ts) {
        var mode = ts.mode || 0;
        html += '<div class="svc-item">';
        html += '<span class="svc-name">定时关机</span>';
        html += tip('支持相对时长（15/30/45/60 分钟）或指定时间点（如 22:15，一次性/每日重复）；到期前 30 秒提示并断电，倒计时持久化。与设备「设置→电源与定时」共享状态。');
        html += '<select class="svc-select" onchange="setTimedShutdownMode(Number(this.value))">';
        html += '<option value="0"' + (mode === 0 ? ' selected' : '') + '>关闭</option>';
        html += '<option value="1"' + (mode === 1 ? ' selected' : '') + '>相对时长</option>';
        html += '<option value="2"' + (mode === 2 ? ' selected' : '') + '>指定时间点</option>';
        html += '</select>';
        if (mode === 1) {
            html += '<select class="svc-select" onchange="setTimedShutdown(Number(this.value))">';
            [15, 30, 45, 60].forEach(function(m) {
                html += '<option value="' + m + '"' + (ts.minutes === m ? ' selected' : '') + '>'
                      + m + ' 分钟</option>';
            });
            html += '</select>';
        } else if (mode === 2) {
            var curAt = (ts.at && ts.at !== '--:--') ? ts.at : '22:15';
            html += '<input type="time" class="svc-select" id="tsdAtInput" value="' + curAt + '">';
            html += '<select class="svc-select" id="tsdRepeatSel">'
                  + '<option value="0"' + (!ts.repeat ? ' selected' : '') + '>一次性</option>'
                  + '<option value="1"' + (ts.repeat ? ' selected' : '') + '>每日重复</option></select>';
            html += '<button class="btn btn-ghost btn-xs" onclick="setTimedShutdownAt()">保存</button>';
        }
        html += '</div>';
    }
    /* T5.65 定时开机：指定时间点（HH:MM + 一次性|每日重复），与设备设置中心同源 */
    var tpo = d.power && d.power.timed_poweron;
    if (tpo) {
        var tpoAt = (tpo.at && tpo.at !== '--:--') ? tpo.at : '07:00';
        html += '<div class="svc-item">';
        html += '<span class="svc-name">定时开机</span>';
        html += tip('按设备本地时间在指定时刻自动开机进桌面（如 22:15，一次性/每日重复）。与设备「设置→电源与定时」共享状态；与原厂语音闹钟共用 RTC alarm，以本设置为准。需 RTC 已对时且电池有电/已接电源。');
        html += '<label class="svc-toggle">';
        html += '<input type="checkbox"' + (tpo.enabled ? ' checked' : '') + ' onchange="setTimedPoweronToggle(this.checked)">';
        html += '<span class="svc-toggle-track"><span class="svc-toggle-thumb"></span></span>';
        html += '</label>';
        html += '<input type="time" class="svc-select" id="tpoAtInput" value="' + tpoAt + '">';
        html += '<select class="svc-select" id="tpoRepeatSel">'
              + '<option value="0"' + (!tpo.repeat ? ' selected' : '') + '>一次性</option>'
              + '<option value="1"' + (tpo.repeat ? ' selected' : '') + '>每日重复</option></select>';
        html += '<button class="btn btn-ghost btn-xs" onclick="setTimedPoweronSave()">保存</button>';
        html += '</div>';
    }
    var container = $('xwebdSvcList');
    if (container) container.innerHTML = html;
}

async function postTimedShutdown(body, okMsg) {
    if (!S.wl.connected) return;
    var r = await api('/api/services/toggle', {
        method: 'POST',
        headers: { 'Content-Type': 'application/json' },
        body: JSON.stringify(Object.assign({ service: 'timed_shutdown', action: 'enable' }, body)),
    });
    if (r.ok) toast(okMsg, 'success');
    else toast('操作失败: ' + (r.error || ''), 'error');
    await new Promise(function(resolve) { setTimeout(resolve, 400); });
    await refreshXwebdServices();
}

async function setTimedShutdownMode(mode) {
    if (mode === 0) return postTimedShutdown({ mode: 0, action: 'disable' }, '定时关机已关闭');
    if (mode === 1) return postTimedShutdown({ mode: 1, minutes: 15 }, '定时关机已设为 15 分钟');
    var atEl = $('tsdAtInput');
    var repEl = $('tsdRepeatSel');
    return postTimedShutdown({
        mode: 2,
        at: atEl && atEl.value ? atEl.value : '22:15',
        repeat: repEl ? Number(repEl.value) : 0
    }, '定时关机已设为指定时间点');
}

async function setTimedShutdown(mins) {
    return postTimedShutdown({ mode: 1, minutes: mins }, '定时关机已设为 ' + mins + ' 分钟');
}

async function setTimedShutdownAt() {
    var atEl = $('tsdAtInput');
    var repEl = $('tsdRepeatSel');
    var at = atEl && atEl.value ? atEl.value : '';
    if (!/^\d{2}:\d{2}$/.test(at)) { toast('请选择有效时间（如 22:15）', 'error'); return; }
    var repeat = repEl ? Number(repEl.value) : 0;
    return postTimedShutdown({ mode: 2, at: at, repeat: repeat },
        '定时关机已设为 ' + (repeat ? '每天 ' : '') + at);
}

async function postTimedPoweron(body, okMsg) {
    if (!S.wl.connected) return;
    var r = await api('/api/services/toggle', {
        method: 'POST',
        headers: { 'Content-Type': 'application/json' },
        body: JSON.stringify(Object.assign({ service: 'timed_poweron', action: 'enable' }, body)),
    });
    if (r.ok) toast(okMsg, 'success');
    else toast('操作失败: ' + (r.error || ''), 'error');
    await new Promise(function(resolve) { setTimeout(resolve, 400); });
    await refreshXwebdServices();
}

async function setTimedPoweronToggle(enable) {
    if (!enable) return postTimedPoweron({ action: 'disable' }, '定时开机已关闭');
    return setTimedPoweronSave();
}

async function setTimedPoweronSave() {
    var atEl = $('tpoAtInput');
    var repEl = $('tpoRepeatSel');
    var at = atEl && atEl.value ? atEl.value : '';
    if (!/^\d{2}:\d{2}$/.test(at)) { toast('请选择有效开机时间（如 22:15）', 'error'); return; }
    var repeat = repEl ? Number(repEl.value) : 0;
    return postTimedPoweron({ action: 'enable', at: at, repeat: repeat },
        '定时开机已设为 ' + (repeat ? '每天 ' : '') + at);
}

async function toggleService(service, enable) {
    if (!S.wl.connected) return;
    var action = enable ? 'enable' : 'disable';
    var r = await api('/api/services/toggle', {
        method: 'POST',
        headers: { 'Content-Type': 'application/json' },
        body: JSON.stringify({ service: service, action: action }),
    });
    if (r.ok) {
        var label = ({ led: '顶部呼吸灯', led_night: '夜间定时熄灯', low_bat_guard: '低电保护',
                       telnet: 'Telnet 终端', usb_lun: 'USB 存储', key_backlight: '按键背光' })[service] || service;
        toast(label + ' 已' + (enable ? '开启' : '关闭'), 'success');
    } else {
        toast('操作失败: ' + (r.error || ''), 'error');
    }
    await new Promise(function(resolve) { setTimeout(resolve, 500); });
    await refreshXwebdServices();
    await refreshPlugins(); /* usb_lun 开关嵌在 usb 插件条目 */
    if (service === 'usb_lun') refreshUsbMode();
}

async function setCustomWsUrl(url) {
    if (!S.wl.connected) return;
    var r = await api('/api/services/toggle', {
        method: 'POST',
        headers: { 'Content-Type': 'application/json' },
        body: JSON.stringify({ service: 'custom_ws_url', action: 'enable', value: url }),
    });
    if (r.ok) {
        toast('自定义WS URL已保存', 'success');
        await new Promise(function(resolve) { setTimeout(resolve, 500); });
        await refreshConfig();
    } else {
        toast('设置失败: ' + (r.error || ''), 'error');
    }
}

// ==================== Plugins (B0 插件框架) ====================

async function refreshPlugins() {
    if (!S.wl.connected) return;
    var r = await api('/api/plugins');
    if (r.error) return;
    var d = r.data || r;
    var plugs = (d.plugins || []);
    /* usb_lun 开关状态: 优先用 refreshXwebdServices 缓存, 无则拉一次 */
    var svc = S.svcData;
    if (!svc) {
        var sr = await api('/api/services');
        if (!sr.error) svc = sr.data || sr;
        S.svcData = svc;
    }
    var usbLunOn = svc && svc.usb_lun && svc.usb_lun.enabled;
    var keyBlOn = svc && svc.key_backlight && svc.key_backlight.enabled === true;
    var lc = S.lightsCtrl || {};
    var html = '';
    if (!plugs.length) {
        html = '<div class="empty-state">暂无插件，点击右上角「安装插件」</div>';
    } else {
        plugs.forEach(function(p) {
            var meta = PLUGIN_META[p.name] || {};
            var status = p.disabled ? '<span class="svc-status svc-off">已停用</span>'
                : (p.online ? '<span class="svc-status svc-on">运行中</span>'
                            : '<span class="svc-status svc-off">离线</span>');
            html += '<div class="plugin-item">';
            html += '<div class="plugin-head">';
            html += '<span class="plugin-name">' + escapeHtml(meta.cn || p.name) + '</span>';
            html += '<span class="plugin-id">' + escapeHtml(p.name) + '</span>';
            html += status;
            /* pid/内存放第一行(状态后, 2026-08-31 用户要求) */
            html += '<span class="svc-hint">pid ' + (p.pid || '--') + '</span>';
            if (p.mem_kb) html += '<span class="svc-hint">内存 ' + p.mem_kb + 'KB</span>';
            html += '</div>';
            html += '<div class="plugin-desc">' + escapeHtml(meta.desc || '未知插件，无描述') + '</div>';
            /* 灯控管理: 三灯控件内嵌插件条目(2026-08-31 自面板内核管理卡/设备状态卡迁入) */
            if (p.name === 'lights') {
                html += '<div class="plugin-lights">';
                html += '<div class="backlight-row">';
                html += '<span class="stat-label">屏幕背光</span>';
                html += '<input type="range" id="blSlider" class="bl-slider" min="10" max="900" step="1" value="' + (lc.brightness || 400) + '" oninput="blOnInput()" onchange="blSave()">';
                html += '<span id="blValue" class="bl-value">' + (lc.brightness || '--') + '</span>';
                html += '<label class="svc-toggle">';
                html += '<input type="checkbox" id="blPersist"' + (lc.persist ? ' checked' : '') + ' onchange="blSavePersist()">';
                html += '<span class="svc-toggle-track"><span class="svc-toggle-thumb"></span></span>';
                html += '</label>';
                html += '<span class="stat-label bl-persist-label">持久生效</span>' + tip('开启后亮度设置写入设备持久配置，重启后保留当前亮度；关闭则重启恢复默认亮度。');
                html += '</div>';
                html += '<div class="plugin-lights-toggles">';
                /* 顶部呼吸灯为 xwebd 内置能力，已常驻「设置 → 服务与功能」，不随 lights 插件显示 */
                html += '<span class="svc-name">按键背光</span>' + tip('机身按键的背光灯。开关状态写入持久配置，重启保留。');
                html += '<label class="svc-toggle">';
                html += '<input type="checkbox"' + (keyBlOn ? ' checked' : '') + ' onchange="toggleService(\'key_backlight\', this.checked)">';
                html += '<span class="svc-toggle-track"><span class="svc-toggle-thumb"></span></span>';
                html += '</label>';
                html += '</div>';
                html += '</div>';
            }
            /* 电池守护: 详情数据内嵌插件条目(2026-08-31 自设备状态卡迁入;
             * kv 紧凑行排版, 字号降级不再撑大) */
            if (p.name === 'battery' && S.batteryDetail && S.batteryDetail.voltage_uv > 0) {
                var bd = S.batteryDetail;
                var v = (bd.voltage_uv / 1000000).toFixed(2) + ' V';
                var i = (Math.abs(bd.current_ua || 0) / 1000).toFixed(0) + ' mA';
                var brows = [];
                if (S.batteryCap != null && S.batteryCap >= 0 && S.batteryCap <= 100)
                    brows.push(['电量', S.batteryCap + '%']);
                if (bd.charging) {
                    brows.push(['充电电压', v]);
                    brows.push(['充电电流', i]);
                    if (bd.est_charge_min > 0) brows.push(['预计充满', Math.floor(bd.est_charge_min / 60) + ' 时 ' + (bd.est_charge_min % 60) + ' 分']);
                } else {
                    brows.push(['电压', v]);
                    brows.push(['电流', i]);
                    if (bd.est_remain_min > 0) brows.push(['预计可用', Math.floor(bd.est_remain_min / 60) + ' 时 ' + (bd.est_remain_min % 60) + ' 分']);
                }
                if (bd.est_full_mah > 0) brows.push(['电池容量', bd.est_full_mah + ' mAh']);
                var bhtml = brows.map(function(x) {
                    return '<div class="batt-kv-row"><span class="batt-kv-label">' + x[0] + '</span><span class="batt-kv-value">' + x[1] + '</span></div>';
                }).join('');
                html += '<div class="battery-detail"><div class="batt-kv">' + bhtml + '</div></div>';
            }
            html += '<div class="plugin-foot">';
            if (p.restarts) html += '<span class="svc-hint">重启 ' + p.restarts + ' 次</span>';
            if (p.name === 'usb') {
                /* USB 模式显示+重选按钮随 usb 插件条目展示(2026-08-31 自设备状态卡迁入) */
                html += '<span class="svc-hint">当前 ' + escapeHtml(USB_MODE_MAP[S.usbMode] || S.usbMode || '--') + '</span>';
                html += '<button class="btn btn-ghost btn-sm" onclick="reselectUsbMode()">重选模式</button>';
                /* USB 存储卡开关随 usb 插件条目展示(服务状态卡已拆解) */
                html += '<label class="svc-toggle">';
                html += '<input type="checkbox"' + (usbLunOn ? ' checked' : '') + ' onchange="toggleService(\'usb_lun\', this.checked)">';
                html += '<span class="svc-toggle-track"><span class="svc-toggle-thumb"></span></span>';
                html += '</label>';
                html += '<span class="svc-hint">存储卡</span>' + tip('开启后，USB 选择数据传输模式时，电脑可以读写设备的存储卡。开关状态重启保留。');
            }
            if (!meta.must) {
                html += '<span class="plugin-btns">';
                html += '<button class="btn btn-ghost btn-sm" onclick="pluginRestart(\'' + p.name + '\')">重启</button>';
                html += '<button class="btn btn-danger btn-outline btn-sm" onclick="pluginRemove(\'' + p.name + '\')">卸载</button>';
                html += '</span>';
            } else {
                html += '<span class="svc-hint">核心组件</span>';
            }
            html += '</div>';
            html += '</div>';
        });
    }
    $('plugList').innerHTML = html;
    blOnInput(); /* 背光滑条重渲染后补 --fill 渐变 */
}

async function pluginRestart(name) {
    if (!S.wl.connected) return;
    var r = await api('/api/plugins/restart', {
        method: 'POST',
        headers: { 'Content-Type': 'application/json' },
        body: JSON.stringify({ name: name }),
    });
    if (r.ok || !r.error) { toast('插件 ' + name + ' 已重启', 'success'); }
    else toast('重启失败: ' + (r.error || ''), 'error');
    await new Promise(function(resolve) { setTimeout(resolve, 800); });
    await refreshPlugins();
}

async function pluginRemove(name) {
    if (!S.wl.connected) return;
    /* 修复(2026-08-31): 此前传 onOk 回调, 但 showConfirm 是 Promise 风格,
     * 回调被静默忽略——二次确认后无任何动作, 表现为"卸载无反应" */
    if (!await showConfirm('确定卸载插件 ' + name + '？', { danger: true })) return;
    var r = await api('/api/plugins/remove', {
        method: 'POST',
        headers: { 'Content-Type': 'application/json' },
        body: JSON.stringify({ name: name }),
    });
    if (r.ok || !r.error) { toast('插件 ' + name + ' 已卸载', 'success'); }
    else toast('卸载失败: ' + (r.error || ''), 'error');
    await refreshPlugins();
}

/* 安装插件(2026-08-31 重做): 不再弹 Windows 原生文件选择框——用户无从知道
 * 哪些是插件包。改为自动检索本项目已构建的插件包(device/xwebd/build/plugins)
 * + 源码目录自述文本(xwplug_<name>.txt), 弹窗列表勾选安装 */
async function showPluginInstall() {
    if (!S.wl.connected) { toast('请先连接设备', 'error'); return; }
    $('pluginInstallModal').style.display = 'flex';
    var listEl = $('pluginInstallList');
    listEl.innerHTML = '<div class="empty-state">检索本地插件包...</div>';
    var local = await api('/api/plugins/local');
    if (local.error) {
        listEl.innerHTML = '<div class="empty-state">' + escapeHtml(local.error) + '</div>';
        return;
    }
    var installed = {};
    var dev = await api('/api/plugins');
    if (!dev.error) {
        var dd = dev.data || dev;
        (dd.plugins || []).forEach(function(p) { installed[p.name] = true; });
    }
    var plugs = local.plugins || [];
    if (!plugs.length) {
        listEl.innerHTML = '<div class="empty-state">未找到插件包，请先运行 build_plugins.sh</div>';
        return;
    }
    var html = '';
    plugs.forEach(function(p) {
        var has = !!installed[p.name];
        html += '<label class="plugin-install-item' + (has ? ' installed' : '') + '">';
        html += '<input type="checkbox" value="' + escapeHtml(p.name) + '"' + (has ? ' disabled' : ' checked') + '>';
        html += '<div class="plugin-install-info">';
        html += '<div class="plugin-install-name">' + escapeHtml(p.cn)
              + ' <span class="plugin-install-id">' + escapeHtml(p.name) + '</span>'
              + (has ? ' <span class="svc-status svc-on">已安装</span>' : '')
              + '</div>';
        html += '<div class="plugin-install-desc">' + escapeHtml(p.desc) + (p.detail ? tip(p.detail) : '') + '</div>';
        html += '</div>';
        html += '<span class="plugin-install-size">' + p.size_kb + ' KB</span>';
        html += '</label>';
    });
    listEl.innerHTML = html;
}

function closePluginInstall() { $('pluginInstallModal').style.display = 'none'; }

async function doPluginInstallSelected() {
    var checked = document.querySelectorAll('#pluginInstallList input[type=checkbox]:checked');
    if (!checked.length) { toast('请先勾选要安装的插件', 'info'); return; }
    var btn = $('btnPluginInstallGo');
    btn.disabled = true;
    var fail = 0;
    for (var i = 0; i < checked.length; i++) {
        var name = checked[i].value;
        btn.textContent = '安装 ' + name + '（' + (i + 1) + '/' + checked.length + '）...';
        var r = await api('/api/plugins/install-local', {
            method: 'POST',
            headers: { 'Content-Type': 'application/json' },
            body: JSON.stringify({ name: name }),
        });
        if (r.ok) toast('插件 ' + name + ' 已安装', 'success');
        else { fail++; toast('安装 ' + name + ' 失败: ' + (r.error || ''), 'error'); }
    }
    btn.disabled = false;
    btn.textContent = '安装选中';
    if (!fail) closePluginInstall();
    await new Promise(function(resolve) { setTimeout(resolve, 800); });
    await refreshPlugins();
}

var _procCache = [];
var _procSummary = {};
var _procQuery = '';
var _procSort = 'rss';
var _procKeyOnly = false;
var _diagBundleText = '';

function _procShellHtml() {
    return '<div id="procSummaryBar" class="proc-summary-bar"></div>'
        + '<div class="proc-controls">'
        + '<input id="procSearch" type="text" class="proc-search" placeholder="搜索进程 / 命令行 / PID"'
        + ' value="' + escapeHtml(_procQuery) + '" oninput="_procQuery=this.value;renderProcTable()">'
        + '<select id="procSortSel" class="proc-sort" onchange="_procSort=this.value;renderProcTable()">'
        + '<option value="rss"' + (_procSort === 'rss' ? ' selected' : '') + '>按内存</option>'
        + '<option value="cpu"' + (_procSort === 'cpu' ? ' selected' : '') + '>按 CPU</option>'
        + '<option value="pid"' + (_procSort === 'pid' ? ' selected' : '') + '>按 PID</option>'
        + '<option value="etime"' + (_procSort === 'etime' ? ' selected' : '') + '>按运行时长</option>'
        + '</select>'
        + '<label class="proc-key-toggle"><input type="checkbox"' + (_procKeyOnly ? ' checked' : '')
        + ' onchange="_procKeyOnly=this.checked;renderProcTable()"> 仅关键进程</label>'
        + '</div>'
        + '<div id="procTableWrap" class="process-table-wrap"></div>';
}

function _fmtUptime(sec) {
    sec = Math.max(0, Math.floor(sec || 0));
    if (sec < 60) return sec + 's';
    var m = Math.floor(sec / 60), s = sec % 60;
    if (m < 60) return m + 'm' + s + 's';
    var h = Math.floor(m / 60);
    if (h < 24) return h + 'h' + (m % 60) + 'm';
    return Math.floor(h / 24) + 'd' + (h % 24) + 'h';
}

function _fmtKb(kb) {
    kb = Number(kb || 0);
    return kb >= 1024 ? (kb / 1024).toFixed(1) + ' MB' : kb + ' KB';
}

function _procStateCls(st) {
    if (st === 'R') return 'proc-st-r';
    if (st === 'Z' || st === 'D' || st === 'T') return 'proc-st-bad';
    return 'proc-st-s';
}

function renderProcesses() {
    var s = _procSummary || {};
    var bar = $('procSummaryBar');
    if (bar) {
        var items = [
            ['MemFree', _fmtKb(s.mem_free_kb), (s.mem_avail_kb ? 'MemAvailable ' + _fmtKb(s.mem_avail_kb) + ' / ' : '') + 'MemTotal ' + _fmtKb(s.mem_total_kb)],
            ['SUnreclaim', _fmtKb(s.sunreclaim_kb), 'Slab ' + _fmtKb(s.slab_kb)],
            ['TCP slab', _fmtKb(s.tcp_slab_kb), 'TCP slabinfo 占用'],
            ['CLOSE_WAIT', s.close_wait == null ? '--' : s.close_wait, 'socket 连接泄漏观察指标'],
            ['总 fd', s.total_fd == null ? '--' : s.total_fd, '全系统打开的文件描述符总数'],
            ['load1', s.load1 == null ? '--' : s.load1, '1 分钟平均负载'],
            ['uptime', _fmtUptime(s.uptime_s), '系统已运行时长'],
            ['进程 / 僵尸', (s.process_count == null ? '--' : s.process_count) + ' / ' + (s.zombie_count == null ? '--' : s.zombie_count), '全量 /proc 进程数']
        ];
        bar.innerHTML = items.map(function(it) {
            return '<div class="proc-summary-item" title="' + escapeHtml(it[2]) + '">'
                + '<span class="proc-summary-label">' + it[0] + '</span>'
                + '<span class="proc-summary-val">' + escapeHtml(String(it[1])) + '</span></div>';
        }).join('');
    }
    renderProcTable();
}

function renderProcTable() {
    var wrap = $('procTableWrap');
    if (!wrap) return;
    var procs = _procCache.slice();
    var q = (_procQuery || '').trim().toLowerCase();
    if (_procKeyOnly) procs = procs.filter(function(p) { return p.key; });
    if (q) procs = procs.filter(function(p) {
        return (p.name || '').toLowerCase().indexOf(q) >= 0
            || (p.cmdline || '').toLowerCase().indexOf(q) >= 0
            || (p.desc || '').toLowerCase().indexOf(q) >= 0
            || String(p.pid || '').indexOf(q) >= 0;
    });
    if (_procSort === 'cpu') procs.sort(function(a, b) { return (b.cpu || 0) - (a.cpu || 0); });
    else if (_procSort === 'pid') procs.sort(function(a, b) { return (a.pid || 0) - (b.pid || 0); });
    else if (_procSort === 'etime') procs.sort(function(a, b) { return (b.etime_s || 0) - (a.etime_s || 0); });
    else procs.sort(function(a, b) { return (b.rss || 0) - (a.rss || 0); });

    var totalRss = 0;
    _procCache.forEach(function(p) { totalRss += p.rss || 0; });
    var summaryEl = $('processSummary');
    if (summaryEl) summaryEl.textContent = '共 ' + _procCache.length + ' 个进程 · 总内存 ' + (totalRss / 1024).toFixed(1) + ' MB';

    var colgroup = '<colgroup>'
        + '<col style="width:18%"><col style="width:9%"><col style="width:7%">'
        + '<col style="width:8%"><col style="width:9%"><col style="width:10%">'
        + '<col style="width:10%"><col style="width:29%">'
        + '</colgroup>';

    var headHtml = '<table class="process-table process-table-head">' + colgroup + '<thead><tr>'
        + '<th>进程</th><th>PID/PPID</th><th>状态</th><th>CPU%</th>'
        + '<th>内存</th><th>线程/fd</th><th>时长</th><th>说明 / 命令行</th>'
        + '</tr></thead></table>';

    var bodyHtml = '<table class="process-table process-table-body">' + colgroup + '<tbody>';
    if (!procs.length) {
        bodyHtml += '<tr><td colspan="8" style="text-align:center;color:var(--text-muted);padding:12px">无匹配进程</td></tr>';
    }
    procs.forEach(function(p) {
        var rssStr = p.rss >= 1024 ? (p.rss / 1024).toFixed(1) + ' MB' : (p.rss || 0) + ' KB';
        var st = p.state || '?';
        var rowCls = (p.key ? 'proc-key ' : '') + (st === 'Z' || st === 'D' ? 'proc-abnormal' : '');
        var detail = p.desc ? (p.desc + (p.cmdline ? ' · ' + p.cmdline : '')) : (p.cmdline || '');
        bodyHtml += '<tr class="' + rowCls + '">';
        bodyHtml += '<td><span class="process-name">' + (p.key ? '<span class="proc-key-mark" title="关键进程">★</span>' : '')
            + escapeHtml(p.name) + '</span></td>';
        bodyHtml += '<td class="proc-num" title="PPID ' + escapeHtml(String(p.ppid || 0)) + '">'
            + escapeHtml(String(p.pid || 0)) + '<span class="proc-sub">/' + escapeHtml(String(p.ppid || 0)) + '</span></td>';
        bodyHtml += '<td><span class="proc-state-tag ' + _procStateCls(st) + '">' + escapeHtml(st) + '</span></td>';
        bodyHtml += '<td class="proc-num">' + Number(p.cpu || 0).toFixed(1) + '</td>';
        bodyHtml += '<td class="proc-num">' + rssStr + '</td>';
        bodyHtml += '<td class="proc-num">' + escapeHtml(String(p.threads || 0)) + ' / ' + escapeHtml(String(p.fd || 0)) + '</td>';
        bodyHtml += '<td class="proc-num">' + _fmtUptime(p.etime_s) + '</td>';
        bodyHtml += '<td class="process-desc" title="' + escapeHtml(detail) + '">' + escapeHtml(detail) + '</td>';
        bodyHtml += '</tr>';
    });
    bodyHtml += '</tbody></table>';

    wrap.innerHTML = '<div class="process-table-header">' + headHtml + '</div>'
        + '<div class="process-table-scroll">' + bodyHtml + '</div>';
}

async function refreshProcesses() {
    if (!S.wl.connected) return;
    var r = await api('/api/processes');
    if (r.error) {
        if (r.error.indexOf('not installed') >= 0) {
            $('processContainer').innerHTML = '<div class="empty-state">进程诊断插件（procs）未安装<br>在「插件管理」中安装后可用</div>';
            return;
        }
        if (r._retried) {
            $('processContainer').innerHTML = '<div class="empty-state">获取进程诊断失败</div>';
        } else {
            setTimeout(async function() {
                var r2 = await api('/api/processes');
                if (r2.error) {
                    $('processContainer').innerHTML = '<div class="empty-state">获取进程诊断失败</div>';
                } else {
                    _procCache = r2.processes || [];
                    _procSummary = r2.summary || {};
                    if (!_procCache.length) {
                        $('processContainer').innerHTML = '<div class="empty-state">暂无进程信息</div>';
                    } else {
                        if (!$('procTableWrap')) $('processContainer').innerHTML = _procShellHtml();
                        renderProcesses();
                    }
                }
            }, 3000);
        }
        return;
    }
    _procCache = r.processes || [];
    _procSummary = r.summary || {};
    if (!_procCache.length) {
        $('processContainer').innerHTML = '<div class="empty-state">暂无进程信息</div>';
        return;
    }
    if (!$('procTableWrap')) $('processContainer').innerHTML = _procShellHtml();
    renderProcesses();
}

async function exportDiagnosticBundle() {
    if (!S.wl.connected) { toast('请先连接设备', 'error'); return; }
    closePanelExpand();
    toast('正在生成排障诊断包...', 'info');
    try {
        var r = await fetch('/api/diagnostic/bundle');
        if (!r.ok) throw new Error('HTTP ' + r.status);
        _diagBundleText = await r.text();
        $('diagBundleText').value = _diagBundleText;
        showOverlay('diagBundleModal');
    } catch (e) {
        toast('生成诊断包失败: ' + e.message, 'error');
    }
}

function copyDiagBundle() {
    var el = $('diagBundleText');
    if (!el || !el.value) return;
    el.select();
    if (navigator.clipboard && navigator.clipboard.writeText) {
        navigator.clipboard.writeText(el.value).then(
            function() { toast('已复制诊断包全文', 'success'); },
            function() { document.execCommand('copy'); toast('已复制诊断包全文', 'success'); }
        );
    } else {
        document.execCommand('copy');
        toast('已复制诊断包全文', 'success');
    }
}

function downloadDiagBundle() {
    if (!_diagBundleText) return;
    var blob = new Blob([_diagBundleText], { type: 'text/plain;charset=utf-8' });
    var a = document.createElement('a');
    a.href = URL.createObjectURL(blob);
    a.download = 'zhiban-diag-' + new Date().toISOString().replace(/[:.]/g, '-').slice(0, 19) + '.txt';
    document.body.appendChild(a);
    a.click();
    document.body.removeChild(a);
    setTimeout(function() { URL.revokeObjectURL(a.href); }, 1000);
}

// ==================== 输出框字号缩放与全屏阅读 ====================
var OUTPUT_FS_KEY = 'zb_panel_output_fs';
var OUTPUT_FS_MIN = 10;
var OUTPUT_FS_MAX = 16;
var OUTPUT_FS_DEFAULT = 12;
var _outputFs = OUTPUT_FS_DEFAULT;
var _panelExpandBackup = null;

var LOG_EXPAND_TITLES = {
    panel: '面板日志',
    xwebd: '面板内核',
    assistant: '语音助手',
    launcher: '启动器'
};

function restoreOutputZoom() {
    var saved = 0;
    try { saved = parseInt(localStorage.getItem(OUTPUT_FS_KEY), 10); } catch (e) {}
    if (!isFinite(saved)) saved = OUTPUT_FS_DEFAULT;
    setOutputZoom(saved, true);
}

function setOutputZoom(px, silent) {
    var v = parseInt(px, 10);
    if (!isFinite(v)) v = OUTPUT_FS_DEFAULT;
    v = Math.max(OUTPUT_FS_MIN, Math.min(OUTPUT_FS_MAX, v));
    if (v === _outputFs && !silent) return;
    _outputFs = v;

    /* 缩放前记录滚动锚点: 已在底部则继续贴底, 否则按比例保留阅读位置 */
    var anchors = [];
    document.querySelectorAll('.log-container, .diag-bundle-text').forEach(function(el) {
        var max = el.scrollHeight - el.clientHeight;
        anchors.push({
            el: el,
            atBottom: max <= 1 || el.scrollTop >= max - 1,
            ratio: max > 0 ? el.scrollTop / max : 0
        });
    });

    document.documentElement.style.setProperty('--output-fs', v + 'px');
    document.querySelectorAll('.output-zoom-val').forEach(function(el) { el.textContent = v + 'px'; });
    try { localStorage.setItem(OUTPUT_FS_KEY, String(v)); } catch (e) {}

    anchors.forEach(function(a) {
        var max = a.el.scrollHeight - a.el.clientHeight;
        a.el.scrollTop = a.atBottom ? a.el.scrollHeight : (max > 0 ? a.ratio * max : 0);
    });
    if (!silent) toast('输出框字号 ' + v + 'px', 'info');
}

function initOutputZoom() {
    var html = '<button class="btn btn-ghost btn-xs" data-output-zoom-delta="-1" title="缩小输出框字号">A-</button>'
        + '<span class="output-zoom-val">' + _outputFs + 'px</span>'
        + '<button class="btn btn-ghost btn-xs" data-output-zoom-delta="1" title="放大输出框字号">A+</button>';
    document.querySelectorAll('[data-output-zoom]').forEach(function(el) { el.innerHTML = html; });
    document.addEventListener('click', function(e) {
        var btn = e.target.closest('[data-output-zoom-delta]');
        if (!btn) return;
        setOutputZoom(_outputFs + parseInt(btn.getAttribute('data-output-zoom-delta'), 10));
    });
    document.addEventListener('keydown', function(e) {
        if (e.key !== 'Escape') return;
        if (_panelExpandBackup) closePanelExpand();
        else if ($('diagBundleModal') && $('diagBundleModal').style.display === 'flex') closeDiagBundleModal();
    });
    restoreOutputZoom();
}

/* ---- B: 底部拖拽调高度(浮点写入 + rAF 节流, 三栏日志同组联动) ----
 * 只写浮点 px, 避免整数 scrollHeight 舍入触发 viewport RO 震荡循环 */
var RESIZE_HEIGHTS_KEY = 'zb_panel_heights';
var RESIZE_SPECS = [
    { id: 'logXwebd', group: 'logs', min: 200 },
    { id: 'logAssistant', group: 'logs', min: 200 },
    { id: 'logLauncher', group: 'logs', min: 200 },
    { id: 'logPanelWired', group: 'panelWired', min: 200 },
    { id: 'procTableWrap', group: 'procTable', min: 160 },
    { id: 'fileContainer', group: 'files', min: 160 }
];

function _getResizeHeights() {
    try { return JSON.parse(localStorage.getItem(RESIZE_HEIGHTS_KEY) || '{}') || {}; }
    catch (e) { return {}; }
}
function _saveResizeHeight(group, h) {
    var map = _getResizeHeights();
    map[group] = h;
    try { localStorage.setItem(RESIZE_HEIGHTS_KEY, JSON.stringify(map)); } catch (e) {}
}
function _resizeTargets(group) {
    if (group === 'logs') return ['logXwebd', 'logAssistant', 'logLauncher'].map($);
    var spec = RESIZE_SPECS.filter(function(s) { return s.group === group; })[0];
    return spec ? [$(spec.id)] : [];
}
function _resizeBounds(group) {
    var spec = RESIZE_SPECS.filter(function(s) { return s.group === group; })[0];
    var min = spec ? spec.min : 160;
    return { min: min, max: Math.max(min + 100, window.innerHeight * 0.7) };
}

function _bindDragResize(handle, getStartHeight, getBounds, applyFn) {
    var startY = null, startHeight = 0, bounds = null, dy = 0, raf = 0;
    function apply() {
        raf = 0;
        var h = Math.max(bounds.min, Math.min(bounds.max, startHeight + dy));
        applyFn(h);
    }
    handle.addEventListener('pointerdown', function(e) {
        if (e.button !== 0) return;
        e.preventDefault();
        startHeight = getStartHeight();
        bounds = getBounds();
        startY = e.clientY;
        dy = 0;
        try { handle.setPointerCapture(e.pointerId); } catch (err) {}
        function move(ev) {
            if (startY === null) return;
            dy = ev.clientY - startY;
            if (!raf) raf = requestAnimationFrame(apply);
        }
        function up() {
            startY = null;
            handle.removeEventListener('pointermove', move);
            handle.removeEventListener('pointerup', up);
            handle.removeEventListener('pointercancel', up);
            if (raf) { cancelAnimationFrame(raf); apply(); }
        }
        handle.addEventListener('pointermove', move);
        handle.addEventListener('pointerup', up);
        handle.addEventListener('pointercancel', up);
    });
}

function initResizablePanels() {
    var saved = _getResizeHeights();
    RESIZE_SPECS.forEach(function(sp) {
        var el = $(sp.id);
        if (!el || (el.parentElement && el.parentElement.classList.contains('resizable'))) return;
        var wrap = document.createElement('div');
        wrap.className = 'resizable';
        el.parentNode.insertBefore(wrap, el);
        wrap.appendChild(el);
        var handle = document.createElement('div');
        handle.className = 'resize-handle';
        handle.setAttribute('data-resize-handle', sp.group);
        handle.title = '拖拽调整高度';
        wrap.appendChild(handle);
        if (isFinite(saved[sp.group])) {
            var h = Math.max(sp.min, Math.min(saved[sp.group], window.innerHeight * 0.7));
            el.style.height = h + 'px';
        }
    });
    document.querySelectorAll('[data-resize-handle]').forEach(function(handle) {
        var group = handle.getAttribute('data-resize-handle');
        _bindDragResize(handle,
            function() {
                var targets = _resizeTargets(group);
                return targets[0] ? targets[0].getBoundingClientRect().height : 400;
            },
            function() { return _resizeBounds(group); },
            function(h) {
                _resizeTargets(group).forEach(function(el) { if (el) el.style.height = h + 'px'; });
                _saveResizeHeight(group, h);
            });
    });
    /* 全屏浮层右下角 handle: 同一套拖拽机制调浮层高度, 内容区 flex:1 填满 */
    var expandModal = $('panelExpandModal');
    var mhandle = expandModal && expandModal.querySelector('[data-modal-resize]');
    var mbox = expandModal && expandModal.querySelector('.modal');
    if (mhandle && mbox) {
        var initH = isFinite(saved.expandModal)
            ? Math.max(window.innerHeight * 0.45, Math.min(saved.expandModal, window.innerHeight * 0.95))
            : window.innerHeight * 0.9;
        mbox.style.height = initH + 'px';
        _bindDragResize(mhandle,
            function() { return mbox.getBoundingClientRect().height; },
            function() { return { min: window.innerHeight * 0.45, max: window.innerHeight * 0.95 }; },
            function(h) {
                mbox.style.height = h + 'px';
                _saveResizeHeight('expandModal', h);
            });
    }
}

/* 通用全屏阅读: 直接移动目标容器节点(可选附带按钮如上传控件)到浮层,
 * SSE 自动刷新/搜索排序/上传下载与滚动位置无缝延续; 关闭时还原到原 DOM 位置 */
function openLogExpand(source) {
    openPanelExpand(getLogContainerId(source), (LOG_EXPAND_TITLES[source] || '日志') + ' · 全屏');
}

function openPanelExpand(containerId, title, extraIds) {
    var container = $(containerId);
    if (!container || _panelExpandBackup) return;
    var body = $('panelExpandBody');
    if (!body) return;
    var titleEl = $('panelExpandTitle');
    if (titleEl) titleEl.textContent = title || '详情';
    /* 若容器已包 .resizable, 连同底部 handle 一起移动(全屏态由 CSS 隐藏该 handle) */
    var target = (container.parentElement && container.parentElement.classList.contains('resizable'))
        ? container.parentElement : container;
    var extras = [];
    var actions = $('panelExpandActions');
    (extraIds || []).forEach(function(id) {
        var el = $(id);
        if (el && actions) {
            extras.push({ node: el, parent: el.parentNode, next: el.nextSibling });
            actions.appendChild(el);
        }
    });
    _panelExpandBackup = {
        node: target,
        parent: target.parentNode,
        next: target.nextSibling,
        extras: extras
    };
    body.appendChild(target);
    showOverlay('panelExpandModal');
}

function closePanelExpand() {
    if (!_panelExpandBackup) return;
    var b = _panelExpandBackup;
    _panelExpandBackup = null;
    hideOverlay('panelExpandModal');
    if (b.parent) b.parent.insertBefore(b.node, b.next);
    /* 逆序还原附带节点, 确保相邻节点的原始 nextSibling 已在父节点中 */
    (b.extras || []).reverse().forEach(function(x) {
        if (x.parent) x.parent.insertBefore(x.node, x.next);
    });
}

function toggleDiagFullscreen() {
    var modal = document.querySelector('#diagBundleModal .modal');
    if (!modal) return;
    var full = modal.classList.toggle('modal-fullscreen');
    var btn = $('btnDiagFullscreen');
    if (btn) btn.textContent = full ? '还原' : '全屏';
}

function closeDiagBundleModal() {
    var modal = document.querySelector('#diagBundleModal .modal');
    if (modal) modal.classList.remove('modal-fullscreen');
    var btn = $('btnDiagFullscreen');
    if (btn) btn.textContent = '全屏';
    hideOverlay('diagBundleModal');
}

async function reselectUsbMode() {
    if (!S.wl.connected) return;
    if (!await showConfirm('确定重新选择USB模式？\n\n设备将重新显示USB模式选择页面')) return;
    toast('正在触发USB重选...', 'info');
    try {
        var ctl = new AbortController();
        var tid = setTimeout(function() { ctl.abort(); }, 3000);
        await fetch('/api/usb/mode', {
            method: 'POST',
            headers: { 'Content-Type': 'application/json' },
            body: JSON.stringify({}),
            signal: ctl.signal,
        });
        clearTimeout(tid);
    } catch (e) {}
    toast('设备将重新显示USB模式选择页面', 'success');
}

function setSvcStatus(elId, ok, text) {
    var el = $(elId);
    if (!el) return;
    el.textContent = text;
    el.className = 'svc-status ' + (ok ? 'svc-on' : 'svc-off');
}

async function refreshConfig() {
    if (!S.wl.connected) return;
    var r = await api('/api/assistant/config');
    if (!r.error) {
        /* MCP 接入点实时显示当前生效配置: 自定义接入点优先, 未设时回落
         * 当前 WS 地址(与「当前 WS URL」行为一致), 不再显示空栏 */
        $('cfgMcpEndpoint').value = r.mcp_endpoint || r.ws_url || '';
        if (r.listening_mode) $('cfgListeningMode').value = r.listening_mode;
        if (r.aec_mode) $('cfgAecMode').value = r.aec_mode;
        if (r.log_level) $('cfgSairLogLevel').value = r.log_level;
        if (r.listen_timeout) $('cfgListenTimeout').value = Math.round(r.listen_timeout / 1000);
        if (r.session_timeout) $('cfgSessionTimeout').value = Math.round(r.session_timeout / 1000);
        if (r.wakeup_cooldown) $('cfgWakeupCooldown').value = Math.round(r.wakeup_cooldown / 1000);
        if (r.ws_ping_interval) $('cfgWsPingInterval').value = Math.round(r.ws_ping_interval / 1000);
        if (r.boot_push_disable !== undefined) $('cfgBootPushDisable').checked = false; /* 死锁缺陷禁用: 强制关, 见 bootPushModal */
        if (r.screen_off_idle_sec !== undefined) $('cfgScreenOffSec').value = r.screen_off_idle_sec;
        if (r.dns_cache_ttl_min !== undefined) $('cfgDnsCacheTtl').value = r.dns_cache_ttl_min;
        if (r.volume !== undefined && r.volume >= 0) {
            $('volSlider').value = r.volume;
            volOnInput();
        }
        updateAecVisibility();
        var ul = r.use_limit;
        if (ul) {
            $('cfgLimitEnable').checked = !!ul.enable;
            if (ul.minutes) $('cfgLimitMinutes').value = ul.minutes;
            $('cfgLimitDelayTool').checked = !!ul.delay_tool;
            var sc = ul.sched || {};
            $('cfgLimitSched').checked = !!sc.enable;
            renderSchedDays(sc.days || 0);
            renderSchedSpans(sc.spans || '');
            var spent = Math.floor((ul.spent_sec || 0) / 60);
            var statText;
            if (!ul.enable) {
                statText = '今日已用 ' + spent + ' 分钟（限制未启用）';
            } else {
                var remain = Math.max(0, Math.floor((ul.remain_sec || 0) / 60));
                statText = '今日已用 ' + spent + ' 分钟 / 上限 ' + (ul.minutes || 0) + ' 分钟，剩余 ' + remain + ' 分钟';
                if (ul.locked) statText += '（已达限锁定）';
                if (ul.delay_until) statText += '（延迟豁免至 ' + new Date(ul.delay_until * 1000).toLocaleTimeString() + '）';
            }
            $('limitStat').textContent = statText;
        }
    }
    var r2 = await api('/api/xwebd/config');
    if (!r2.error) {
        if (r2.log_level) $('cfgLogLevel').value = r2.log_level;
        if (r2.launcher_log_level) $('cfgLauncherLogLevel').value = r2.launcher_log_level;
        $('cfgUploadMax').value = r2.upload_max_mb != null ? r2.upload_max_mb : 10;
    }
    var r3 = await api('/api/services');
    if (!r3.error) {
        var sd = r3.data || r3;
        S.svcData = sd;
        /* 合并栏: 显示实际生效地址(自定义优先, 其次官方), 清空保存即恢复官方 */
        $('cfgCustomWsUrl').value = sd.custom_ws_url || r.ws_url || '';
        if (sd.audio_precache) $('cfgPrecache').checked = !!sd.audio_precache.enabled;
    }
}

/* 音频预缓存开关(sair 域, 经 xwebd services/toggle) */
async function togglePrecache(enable) {
    if (!S.wl.connected) { $('cfgPrecache').checked = !enable; return; }
    var action = enable ? 'enable' : 'disable';
    var r = await api('/api/services/toggle', {
        method: 'POST',
        headers: { 'Content-Type': 'application/json' },
        body: JSON.stringify({ service: 'audio_precache', action: action }),
    });
    if (r.ok || !r.error) {
        toast('音频预缓存已' + (enable ? '开启' : '关闭') + '（下次唤醒生效）', 'success');
    } else {
        toast('设置失败: ' + (r.error || ''), 'error');
        $('cfgPrecache').checked = !enable;
    }
}

/* 星期位图 <-> 勾选框（checkbox value 即位掩码 bit0=周日 .. bit6=周六） */
function renderSchedDays(days) {
    document.querySelectorAll('#schedDays input[type=checkbox]').forEach(function(cb) {
        cb.checked = (days & parseInt(cb.value, 10)) !== 0;
    });
}

function readSchedDays() {
    var days = 0;
    document.querySelectorAll('#schedDays input[type=checkbox]').forEach(function(cb) {
        if (cb.checked) days |= parseInt(cb.value, 10);
    });
    return days;
}

/* ---- 多时段行(2026-08-31): HH:mm 输入, 存取转 HHMM ----
 * spans csv: "1600-2000,2100-2200"; 行数 1..4, 可增删 */
function schedSpanRows() { return document.querySelectorAll('#schedSpans .sched-span-row'); }

function hhmmToDisplay(v) {
    /* "1600" -> "16:00"; 容错原样返回 */
    if (/^\d{4}$/.test(v)) return v.slice(0, 2) + ':' + v.slice(2);
    return v || '';
}
function displayToHhmm(v) {
    /* "16:00" -> "1600"; 非法返回 '' */
    v = (v || '').replace(/\s/g, '');
    var m = v.match(/^(\d{1,2}):(\d{2})$/);
    if (m) return ('0' + m[1]).slice(-2) + m[2];
    if (/^\d{4}$/.test(v)) return v;
    return '';
}

function renderSchedSpans(csv) {
    var box = $('schedSpans');
    if (!box) return;
    var spans = (csv || '').split(',').map(function(x) { return x.trim(); }).filter(Boolean);
    if (!spans.length) spans = [''];
    var html = '';
    spans.forEach(function(sp, i) {
        var parts = sp.split('-');
        var a = hhmmToDisplay(parts[0] || '');
        var b = hhmmToDisplay(parts[1] || '');
        html += '<div class="sched-span-row">'
            + '<span class="stat-label">时段</span>'
            + '<input type="time" class="input-text sched-span-in" value="' + a + '">'
            + '<span class="stat-label">至</span>'
            + '<input type="time" class="input-text sched-span-in" value="' + b + '">'
            + '<button type="button" class="btn btn-ghost btn-sm" onclick="removeSchedSpan(this)">删除</button>'
            + '</div>';
    });
    box.innerHTML = html;
}

function addSchedSpan() {
    if (schedSpanRows().length >= 4) { toast('最多 4 个时段', 'info'); return; }
    var box = $('schedSpans');
    var div = document.createElement('div');
    div.className = 'sched-span-row';
    div.innerHTML = '<span class="stat-label">时段</span>'
        + '<input type="time" class="input-text sched-span-in">'
        + '<span class="stat-label">至</span>'
        + '<input type="time" class="input-text sched-span-in">'
        + '<button type="button" class="btn btn-ghost btn-sm" onclick="removeSchedSpan(this)">删除</button>';
    box.appendChild(div);
}

function removeSchedSpan(btn) {
    var row = btn.closest('.sched-span-row');
    if (schedSpanRows().length <= 1) { /* 只剩一行时清空而非删除 */ 
        row.querySelectorAll('input').forEach(function(x) { x.value = ''; });
        return;
    }
    row.remove();
}

function readSchedSpans() {
    var out = [];
    schedSpanRows().forEach(function(row) {
        var ins = row.querySelectorAll('input.sched-span-in');
        var a = displayToHhmm(ins[0] ? ins[0].value : '');
        var b = displayToHhmm(ins[1] ? ins[1].value : '');
        if (a && b) out.push(a + '-' + b);
    });
    return out;
}

/* AEC 选项仅 Realtime 模式有意义（AutoStop 一问一答、播放与收音不并行） */
function updateAecVisibility() {
    var group = $('aecModeGroup');
    if (!group) return;
    var realtime = $('cfgListeningMode').value === 'realtime';
    group.style.display = realtime ? '' : 'none';
}

async function limitDelayNow(minutes) {
    if (!S.wl.connected) { toast('请先连接设备', 'error'); return; }
    var r = await api('/api/assistant/config', {
        method: 'PUT',
        headers: { 'Content-Type': 'application/json' },
        body: JSON.stringify({ use_limit_delay_min: minutes }),
    });
    if (r.ok || !r.error) {
        toast('已延长 ' + minutes + ' 分钟', 'success');
        await new Promise(function(resolve) { setTimeout(resolve, 1200); });
        await refreshConfig();
    } else {
        toast('延长失败: ' + (r.error || ''), 'error');
    }
}

async function doWakeup() {
    toast('发送唤醒指令...', 'info');
    var r = await api('/api/wakeup', { method: 'POST' });
    if (r.ok) toast('唤醒指令已发送', 'success');
    else toast('唤醒失败', 'error');
}

async function doAbort() {
    var r = await api('/api/abort', { method: 'POST' });
    if (r.ok) toast('已中止对话', 'success');
    else toast('中止失败', 'error');
}

async function doActivate() {
    toast('发送激活指令...', 'info');
    var r = await api('/api/assistant/activate', { method: 'POST' });
    if (!r.ok && r.error) {
        toast('激活失败: ' + r.error, 'error');
        return;
    }
    toast('激活指令已发送，等待响应...', 'info');
    var maxAttempts = 10;
    var attempt = 0;
    var success = false;
    while (attempt < maxAttempts) {
        await new Promise(function(resolve) { setTimeout(resolve, 2000); });
        attempt++;
        try {
            var sr = await api('/api/assistant/status');
            var sd = sr.data || sr;
            if (sr.error) continue;
            if (sd.activated) {
                renderActivationCode(sd.activation_code || '', true);
                toast('设备已激活，WebSocket配置已获取', 'success');
                success = true;
                refreshAssistantStatus();
                break;
            }
            var code = sd.activation_code || '';
            if (code) {
                renderActivationCode(code, sd.activated || false);
                toast('激活码: ' + code, 'success');
                success = true;
                refreshAssistantStatus();
                break;
            }
        } catch(e) {}
    }
    if (!success) {
        await refreshAssistantStatus();
        toast('未获取到激活信息，请确认设备WiFi已连接且OTA服务可达', 'error');
    }
}

async function doPoweroff() {
    if (!await showConfirm('确定要关机吗？设备将完全断电', {danger: true})) return;
    toast('正在关机...', 'info');
    await api('/api/poweroff', { method: 'POST' });
    stopPolling();
    S.wl.connected = false;
    S.wl.xwebd = false;
    S.wl.sair = false;
    updateConnUI(false);
    updateConnStatus('xwebdConnStatus', false);
    updateConnStatus('assistantConnStatus', false);
    $('btnConnect').textContent = '连接';
    $('btnConnect').className = 'btn btn-primary';
    $('btnConnect').disabled = false;
    resetWirelessUI();
    toast('设备已关机', 'info');
}

async function doCleanup() {
    if (!await showConfirm('确定清理垃圾文件？\n\n将清理：日志文件(截断清空)、旧版本备份(sair_old)、临时上传文件(.upload_pid)、临时文件(.tmp)\n\n不会删除：sair、xwebd、test.sh 等受保护文件', {icon: '🧹'})) return;
    toast('清理中...', 'info');
    var r = await api('/api/files/cleanup', { method: 'POST' });
    if (r.ok) {
        var freed = r.cleaned_bytes ? (r.cleaned_bytes / 1024).toFixed(1) + ' KB' : '';
        var count = r.cleaned_files || 0;
        toast('清理完成' + (count ? '，清理 ' + count + ' 个文件' : '') + (freed ? '，释放 ' + freed : ''), 'success');
        refreshFiles();
    } else toast('清理失败: ' + (r.error || ''), 'error');
}

async function saveAssistantConfig() {
    var config = {};
    var mcpEndpoint = $('cfgMcpEndpoint').value.trim();
    if (mcpEndpoint) config.mcp_endpoint = mcpEndpoint;
    var logLevel = $('cfgSairLogLevel').value;
    if (logLevel) config.log_level = logLevel;
    config.listening_mode = $('cfgListeningMode').value;
    if (config.listening_mode === 'realtime') {
        config.aec_mode = $('cfgAecMode').value || 'local';
    }
    var listenTimeout = parseInt($('cfgListenTimeout').value);
    var sessionTimeout = parseInt($('cfgSessionTimeout').value);
    var wakeupCooldown = parseInt($('cfgWakeupCooldown').value);
    var wsPingInterval = parseInt($('cfgWsPingInterval').value);
    if (listenTimeout > 0) config.listen_timeout = listenTimeout * 1000;
    if (sessionTimeout > 0) config.session_timeout = sessionTimeout * 1000;
    if (wakeupCooldown > 0) config.wakeup_cooldown = wakeupCooldown * 1000;
    if (wsPingInterval > 0) config.ws_ping_interval = wsPingInterval * 1000;
    var screenOffSec = parseInt($('cfgScreenOffSec').value);
    if (!isNaN(screenOffSec) && screenOffSec >= 0) config.screen_off_idle_sec = screenOffSec;
    /* 每日使用时长限制 */
    config.use_limit_enable = $('cfgLimitEnable').checked ? 1 : 0;
    var limitMinutes = parseInt($('cfgLimitMinutes').value);
    if (!isNaN(limitMinutes)) config.use_limit_minutes = limitMinutes;
    config.use_limit_delay_tool = $('cfgLimitDelayTool').checked ? 1 : 0;
    /* 多时段: "enable,days,1600-2000,2100-2200"(sair use_limit_spans 解析) */
    config.use_limit_spans = [
        $('cfgLimitSched').checked ? 1 : 0,
        readSchedDays()
    ].concat(readSchedSpans()).join(',');
    /* 进阶选项 */
    var customWsUrl = $('cfgCustomWsUrl').value.trim();
    config.custom_ws_url = customWsUrl;
    config.boot_push_disable = $('cfgBootPushDisable').checked ? 1 : 0;
    /* DNS 缓存时长(分钟, 0=禁用) */
    var dnsCacheTtl = parseInt($('cfgDnsCacheTtl').value);
    if (!isNaN(dnsCacheTtl) && dnsCacheTtl >= 0) config.dns_cache_ttl_min = dnsCacheTtl;
    var r = await api('/api/assistant/config', {
        method: 'PUT',
        headers: { 'Content-Type': 'application/json' },
        body: JSON.stringify(config),
    });
    if (r.ok || !r.error) {
        toast('助手配置已保存', 'success');
        await new Promise(function(resolve) { setTimeout(resolve, 1500); });
        await refreshConfig();
    } else {
        toast('保存失败: ' + (r.error || ''), 'error');
    }
}

async function saveXwebdConfig() {
    var r = await api('/api/xwebd/config', {
        method: 'PUT',
        headers: { 'Content-Type': 'application/json' },
        body: JSON.stringify({
            log_level: $('cfgLogLevel').value,
            upload_max_mb: parseInt($('cfgUploadMax').value) || 10,
        }),
    });
    if (r.ok || !r.error) toast('xwebd 配置已保存', 'success');
    else toast('保存失败', 'error');
}

async function restoreAssistantDefaults() {
    if (!await showConfirm('确定恢复助手配置为默认值？（使用时长限制一并重置）', {icon: '🔄'})) return;
    $('cfgMcpEndpoint').value = '';
    $('cfgSairLogLevel').value = 'ERROR';
    $('cfgListeningMode').value = 'autostop';
    $('cfgAecMode').value = 'local';
    updateAecVisibility();
    $('cfgListenTimeout').value = '120';
    $('cfgSessionTimeout').value = '300';
    $('cfgWakeupCooldown').value = '3';
    $('cfgWsPingInterval').value = '25';
    $('cfgScreenOffSec').value = '0';
    $('cfgDnsCacheTtl').value = '30';
    $('cfgCustomWsUrl').value = '';
    $('cfgBootPushDisable').checked = false;
    $('cfgLimitEnable').checked = false;
    $('cfgLimitMinutes').value = '60';
    $('cfgLimitDelayTool').checked = false;
    $('cfgLimitSched').checked = false;
    renderSchedSpans('');
    renderSchedDays(127);
    var r = await api('/api/assistant/config', {
        method: 'PUT',
        headers: { 'Content-Type': 'application/json' },
        body: JSON.stringify({
            mcp_endpoint: '',
            log_level: 'ERROR',
            listening_mode: 'autostop',
            aec_mode: 'local',
            listen_timeout: 120000,
            session_timeout: 300000,
            wakeup_cooldown: 3000,
            ws_ping_interval: 25000,
            screen_off_idle_sec: 0,
            custom_ws_url: '',
            boot_push_disable: 0,
            dns_cache_ttl_min: 30,
            use_limit_enable: 0,
            use_limit_minutes: 60,
            use_limit_delay_tool: 0,
            use_limit_sched: '0,127,,'
        }),
    });
    if (r.ok || !r.error) {
        toast('助手配置已恢复默认值', 'success');
        await new Promise(function(resolve) { setTimeout(resolve, 1500); });
        await refreshConfig();
    } else {
        toast('恢复默认值失败', 'error');
    }
}

async function restoreXwebdDefaults() {
    if (!await showConfirm('确定恢复面板内核配置为默认值？', {icon: '🔄'})) return;
    $('cfgLogLevel').value = 'ERROR';
    $('cfgUploadMax').value = '10';
    await saveXwebdConfig();
}

function showAssistantOverlay(totalSec) {
    var el = $('assistantOverlay');
    var txt = $('assistantOverlayText');
    if (el) el.style.display = 'flex';
    if (txt) txt.textContent = '热更新中... ' + totalSec + 's';
}
function updateAssistantOverlayCountdown(sec) {
    var txt = $('assistantOverlayText');
    if (txt) txt.textContent = '热更新中... ' + sec + 's';
}
function updateAssistantOverlayText(msg) {
    var txt = $('assistantOverlayText');
    if (txt) txt.textContent = msg;
}
function hideAssistantOverlay() {
    var el = $('assistantOverlay');
    if (el) el.style.display = 'none';
}

async function doHotUpdate() {
    if (S.busy) return;
    S.busy = true;
    try {
    var statusR = await api('/api/assistant/status');
    var sd = statusR.data || statusR;
    if (statusR.error) {
        toast('无法获取助手状态', 'error');
        return;
    }
    if (!sd.installed) {
        toast('语音助手未安装，请先点击「部署」按钮', 'error');
        return;
    }
    if (!sd.running) {
        toast('自定义语音助手未运行，请使用「冷更新」功能', 'error');
        return;
    }
    var oldPid = sd.pid;
    var oldVersion = sd.version || '';
    var lv = await api('/api/local-versions');
    if (lv.error) {
        toast('无法获取本地版本信息', 'error');
        return;
    }
    var newVer = lv.assistant || '';
    if (!lv.assistant_available) {
        toast('无可更新版本', 'info');
        return;
    }
    if (oldVersion && newVer && oldVersion === newVer) {
        toast('无可更新版本', 'info');
        return;
    }
    var verInfo = '';
    if (oldVersion || newVer) verInfo = '\n\n当前 v' + oldVersion + ' → v' + newVer;
    if (!await showConfirm('确定进行热更新？' + verInfo + '\n\n热更新不会重启设备，助手进程将自动替换为新版本')) return;
    toast('正在执行热更新...', 'info');
    var r = await api('/api/assistant/upgrade', { method: 'POST', body: JSON.stringify({method: 'hot'}) });
    if (!r.ok && r.error) {
        if (r.error === '无可更新版本') {
            toast('无可更新版本', 'info');
        } else {
            toast('热更新失败: ' + r.error, 'error');
        }
        return;
    }
    if (r.rebooting) {
        toast('冷更新成功，设备重启中...', 'success');
        if (S.mode === 'wired') {
            showWiredOverlays();
            waitForReconnect(_adbReconnectOpts());
        } else {
            showWirelessOverlays();
            wirelessWaitForReconnect();
        }
        return;
    }
    toast('热更新指令已发送，等待助手重启...', 'info');
    showAssistantOverlay(60);
    var maxAttempts = 15;
    var attempt = 0;
    var success = false;
    var sawOffline = false;
    var sawRestart = false;
    var consecutiveErrors = 0;
    while (attempt < maxAttempts) {
        await new Promise(function(resolve) { setTimeout(resolve, 2000); });
        attempt++;
        updateAssistantOverlayCountdown(Math.max(0, 60 - attempt * 2));
        try {
            var sr = await api('/api/assistant/status');
            var sd2 = sr.data || sr;
            if (sr.error) {
                consecutiveErrors++;
                if (consecutiveErrors >= 5) {
                    hideAssistantOverlay();
                    toast('设备似乎已重启，切换到重启等待模式...', 'info');
                    showWirelessOverlays();
                    wirelessWaitForReconnect();
                    return;
                }
                continue;
            }
            consecutiveErrors = 0;
            if (!sd2.running) {
                sawOffline = true;
                continue;
            }
            if (sawOffline) {
                success = true;
                var newVer = sd2.version || '';
                if (newVer && newVer !== oldVersion) {
                    toast('热更新成功！版本 ' + oldVersion + ' → ' + newVer, 'success');
                } else {
                    toast('热更新成功！助手已重启', 'success');
                }
                refreshAssistantStatus();
                refreshConfig();
                break;
            }
            if (sd2.running && !sd2.version && oldVersion) {
                sawRestart = true;
                continue;
            }
            if (sawRestart && sd2.version) {
                success = true;
                var newVer = sd2.version || '';
                if (newVer !== oldVersion) {
                    toast('热更新成功！版本 ' + oldVersion + ' → ' + newVer, 'success');
                } else {
                    toast('热更新成功！助手已重启', 'success');
                }
                refreshAssistantStatus();
                refreshConfig();
                break;
            }
            if (sd2.version && sd2.version !== oldVersion) {
                success = true;
                toast('热更新成功！版本 ' + oldVersion + ' → ' + sd2.version, 'success');
                refreshAssistantStatus();
                refreshConfig();
                break;
            }
        } catch(e) {
            consecutiveErrors++;
            if (consecutiveErrors >= 5) {
                hideAssistantOverlay();
                toast('设备似乎已重启，切换到重启等待模式...', 'info');
                showWirelessOverlays();
                wirelessWaitForReconnect();
                return;
            }
        }
    }
    hideAssistantOverlay();
    if (!success) {
        toast('热更新超时，请检查助手状态', 'error');
        refreshAssistantStatus();
    }
    } finally { S.busy = false; }
}

async function doDeploy() {
    if (S.busy) return;
    S.busy = true;
    try {
    var statusR = await api('/api/assistant/status');
    var sd = statusR.data || statusR;
    if (statusR.error) {
        toast('无法获取助手状态', 'error');
        return;
    }
    var confirmMsg = '确定部署语音助手？\n\n部署过程中设备将重启一次';
    if (sd && sd.native_running) {
        confirmMsg = '当前运行的是原生语音助手，部署将替换为自定义版本。\n\n部署过程中设备将重启一次';
    } else if (sd && !sd.installed) {
        confirmMsg = '语音助手未安装，部署将安装自定义版本。\n\n部署过程中设备将重启一次';
    }
    if (!await showConfirm(confirmMsg)) return;
    var progress = $('upgradeProgress');
    var bar = $('upgradeBar');
    var label = $('upgradeLabel');
    progress.style.display = 'block';
    bar.style.width = '0%';
    label.textContent = '上传部署中...';
    $('btnDeploy').disabled = true;
    bar.style.width = '10%';

    var r = await api('/api/assistant/smart-deploy', {
        method: 'POST',
        headers: { 'Content-Type': 'application/json' },
        body: JSON.stringify({}),
    });

    bar.style.width = '100%';
    $('btnDeploy').disabled = false;
    if (r.ok || r.rebooting) {
        label.textContent = '部署成功！设备重启中...';
        toast('语音助手部署成功，设备重启中...', 'success');
        setTimeout(function() { progress.style.display = 'none'; }, 1500);
        if (S.mode === 'wired') {
            showWiredOverlays();
            waitForReconnect(_adbReconnectOpts());
        } else {
            showWirelessOverlays();
            wirelessWaitForReconnect();
        }
    } else {
        label.textContent = '部署失败: ' + (r.error || '');
        toast('部署失败: ' + (r.error || ''), 'error');
    }
    } finally { S.busy = false; }
}

async function doUpdate() {
    if (S.busy) return;
    S.busy = true;
    try {
    var statusR = await api('/api/assistant/status');
    var sd = statusR.data || statusR;
    if (statusR.error) {
        toast('无法获取助手状态', 'error');
        return;
    }
    if (!sd.installed) {
        if (sd.native_running) {
            toast('当前运行的是原生语音助手，请使用「部署」功能', 'error');
        } else {
            toast('语音助手未安装，请先点击「部署」按钮', 'error');
        }
        return;
    }
    var oldVersion = sd.version || '';
    var lv = await api('/api/local-versions');
    if (lv.error) {
        toast('无法获取本地版本信息', 'error');
        return;
    }
    if (!lv.assistant_available) {
        toast('无可更新版本', 'info');
        return;
    }
    var newVer = lv.assistant || '';
    var verInfo = '';
    if (oldVersion || newVer) verInfo = '\n\n当前 v' + oldVersion + ' → v' + newVer;
    if (!await showConfirm('确定进行冷更新？' + verInfo + '\n\n冷更新将替换助手程序并重启设备')) return;
    toast('正在执行冷更新...', 'info');
    var r = await api('/api/assistant/upgrade', {
        method: 'POST',
        headers: { 'Content-Type': 'application/json' },
        body: JSON.stringify({method: 'cold'}),
    });
    if (r.ok || r.rebooting) {
        toast('冷更新成功，设备重启中...', 'success');
        if (S.mode === 'wired') {
            showWiredOverlays();
            waitForReconnect(_adbReconnectOpts());
        } else {
            showWirelessOverlays();
            wirelessWaitForReconnect();
        }
    } else if (r.error) {
        toast('冷更新失败: ' + r.error, 'error');
    } else {
        toast('冷更新指令已发送', 'success');
        refreshAssistantStatus();
    }
    } finally { S.busy = false; }
}

async function doUninstall() {
    if (S.busy) return;
    S.busy = true;
    try {
    if (!await showConfirm('确定卸载语音助手？\n\n卸载后设备将回退到原生语音助手并重启', {danger: true})) return;
    toast('卸载中...', 'info');
    var r = await api('/api/assistant/uninstall', { method: 'POST' });
    if (r.ok || r.rebooting) {
        toast('语音助手已卸载，设备重启中...', 'success');
        if (S.mode === 'wired') {
            showWiredOverlays();
            waitForReconnect(_adbReconnectOpts());
        } else {
            showWirelessOverlays();
            wirelessWaitForReconnect();
        }
    } else {
        toast('卸载失败: ' + (r.error || ''), 'error');
    }
    } finally { S.busy = false; }
}

async function doXwebdUpdate() {
    if (S.busy) return;
    S.busy = true;
    try {
    var lv = await api('/api/local-versions');
    if (lv.error) {
        toast('无法获取本地版本信息', 'error');
        return;
    }
    if (!lv.xwebd_available) {
        toast('无可更新版本', 'info');
        return;
    }
    var newVer = lv.xwebd || '';
    var curVer = S.xwebdVersion || '';
    if (curVer && newVer && curVer === newVer) {
        toast('无可更新版本', 'info');
        return;
    }
    var verInfo = '';
    if (curVer || newVer) verInfo = '\n\n当前 v' + curVer + ' → v' + newVer;
    if (!await showConfirm('确定更新xwebd？' + verInfo + '\n\n更新将替换xwebd程序并重启设备')) return;
    toast('正在更新xwebd...', 'info');
    if (S.wl.connected) {
        var r = await api('/api/xwebd/wireless-update', {
            method: 'POST',
            headers: { 'Content-Type': 'application/json' },
            body: JSON.stringify({}),
        });
        if (r.ok || r.rebooting) {
            toast('xwebd 更新成功，设备重启中...', 'success');
            showWirelessOverlays();
            wirelessWaitForReconnect();
        } else {
            toast('更新失败: ' + (r.error || ''), 'error');
        }
    } else {
        var r = await api('/api/xwebd/upload-update', { method: 'POST' });
        if (r.ok || r.rebooting) {
            toast('xwebd 更新成功，设备重启中...', 'success');
            showWiredOverlays();
            waitForReconnect(_adbReconnectOpts());
        } else {
            toast('更新失败: ' + (r.error || ''), 'error');
        }
    }
    } finally { S.busy = false; }
}

async function doXwebdRestart() {
    toast('重启 xwebd...', 'info');
    var r = await api('/api/xwebd/restart', { method: 'POST' });
    if (r.ok) toast('xwebd 已重启', 'success');
    else toast('重启失败', 'error');
}

async function doXwebdRemove() {
    if (!await showConfirm('确定卸载 xwebd？', {danger: true})) return;
    var r = await api('/api/xwebd/remove', { method: 'POST' });
    if (r.ok) toast('xwebd 已卸载', 'success');
    else toast('卸载失败', 'error');
}

// ==================== Reconnect ====================

function showWiredOverlays() {
    showOverlay('adbDeviceOverlay');
    showOverlay('adbAssistantOverlay');
    showOverlay('adbControlOverlay');
}
function hideWiredOverlays() {
    hideOverlay('adbDeviceOverlay');
    hideOverlay('adbAssistantOverlay');
    hideOverlay('adbControlOverlay');
}
function showWirelessOverlays() {
    showOverlay('deviceOverlay');
    showOverlay('xwebdOverlay');
    showOverlay('processOverlay');
    showOverlay('assistantOverlay');
}
function hideWirelessOverlays() {
    hideOverlay('deviceOverlay');
    hideOverlay('xwebdOverlay');
    hideOverlay('processOverlay');
    hideOverlay('assistantOverlay');
}

function waitForReconnect(opts) {
    S.rebootStart = Date.now();
    if (S.timers.reboot) clearInterval(S.timers.reboot);
    S.timers.reboot = setInterval(async function() {
        if (Date.now() - S.rebootStart > (opts.timeout || 60000)) {
            clearInterval(S.timers.reboot);
            S.timers.reboot = null;
            if (opts.onTimeout) opts.onTimeout();
            return;
        }
        try {
            var done = await opts.onCheck();
            if (done) {
                clearInterval(S.timers.reboot);
                S.timers.reboot = null;
                if (opts.onReconnect) opts.onReconnect();
            }
        } catch(e) {}
    }, opts.interval || 3000);
}

function _adbReconnectOpts() {
    return {
        onCheck: async function() {
            var r = await api('/api/adb/devices');
            if (r.error) return false;
            var devices = r.devices || [];
            for (var i = 0; i < devices.length; i++) {
                if (devices[i].serial === S.adb.serial && devices[i].state === 'device') return true;
            }
            return false;
        },
        onReconnect: async function() {
            hideWiredOverlays();
            toast('设备已重新连接', 'success');
            await selectAdbDevice(S.adb.serial);
        },
        onTimeout: function() {
            hideWiredOverlays();
            toast('重连超时，请手动扫描', 'error');
        }
    };
}

function adbWaitForReconnect() {
    toast('设备重启中，等待重新连接...', 'info');
    showWiredOverlays();
    waitForReconnect(_adbReconnectOpts());
}

async function adbRebootAndReconnect() {
    if (!await showConfirm('确定重启设备？', {danger: true})) return;
    showWiredOverlays();
    await api('/api/adb/reboot', {
        method: 'POST',
        headers: { 'Content-Type': 'application/json' },
        body: JSON.stringify({ serial: S.adb.serial }),
    });
    waitForReconnect(_adbReconnectOpts());
}

async function wirelessRebootAndReconnect() {
    if (!await showConfirm('确定重启设备？', {danger: true})) return;
    showWirelessOverlays();
    await api('/api/reboot', { method: 'POST' });
    wirelessWaitForReconnect();
}

function wirelessWaitForReconnect() {
    if (S.timers.wirelessReboot) { clearTimeout(S.timers.wirelessReboot); S.timers.wirelessReboot = null; }
    S.wl.connected = false;
    S.wl.xwebd = false;
    S.wl.sair = false;
    stopPolling();
    updateConnUI(false);
    updateConnStatus('xwebdConnStatus', false);
    updateConnStatus('assistantConnStatus', false);
    $('btnConnect').textContent = '连接';
    $('btnConnect').className = 'btn btn-primary';
    $('btnConnect').disabled = true;
    toast('设备重启中，等待重新连接...', 'info');
    S.timers.wirelessReboot = setTimeout(function() {
        S.timers.wirelessReboot = null;
        waitForReconnect({
            timeout: 90000,
            interval: 3000,
            onCheck: async function() {
                try {
                    var r = await api('/api/connect', {
                        method: 'POST',
                        headers: { 'Content-Type': 'application/json' },
                        body: JSON.stringify({ host: S.wl.host }),
                    });
                    return r.ok && r.xwebd_connected;
                } catch(e) { return false; }
            },
            onReconnect: function() {
                S.wl.connected = true;
                S.wl.xwebd = true;
                S.wl.sair = false;
                updateConnUI(true);
                $('btnConnect').textContent = '断开';
                $('btnConnect').className = 'btn btn-danger';
                $('btnConnect').disabled = false;
                startPolling();
                updateConnStatus('xwebdConnStatus', true);
                updateConnStatus('assistantConnStatus', false);
                hideWirelessOverlays();
                toast('设备已重新连接', 'success');
                setTimeout(function() { refreshAll(); }, 5000);
            },
            onTimeout: function() {
                hideWirelessOverlays();
                $('btnConnect').disabled = false;
                toast('重连超时，请手动连接', 'error');
            }
        });
    }, 15000);
}

// ==================== Logs ====================

function getLogContainerId(source) {
    if (source === 'xwebd') return 'logXwebd';
    if (source === 'assistant') return 'logAssistant';
    if (source === 'launcher') return 'logLauncher';
    return 'logPanelWired';
}

function getDeviceLogSourceNum(source) {
    if (source === 'xwebd') return '2';
    if (source === 'launcher') return '3';
    return '1';
}

function getDeviceLogLevelId(source) {
    if (source === 'xwebd') return 'logLevelXwebd';
    if (source === 'launcher') return 'logLevelLauncher';
    return 'logLevelAssistant';
}

function getDeviceLogAutoRefreshId(source) {
    if (source === 'xwebd') return 'autoRefreshXwebd';
    if (source === 'launcher') return 'autoRefreshLauncher';
    return 'autoRefreshAssistant';
}

function getLogSearchTerms() {
    return (S.logQuery || '').trim().toLowerCase().split(/\s+/).filter(Boolean);
}

function logEntryText(l) {
    return typeof l === 'string' ? stripAnsi(l) : stripAnsi(l.text || l.message || '');
}

function escapeRegExp(s) {
    return s.replace(/[.*+?^${}()|[\]\\]/g, '\\$&');
}

function highlightTerms(html, terms) {
    if (!terms.length) return html;
    var re = new RegExp('(' + terms.map(escapeRegExp).join('|') + ')', 'gi');
    return html.split(/(<[^>]+>)/g).map(function(p) {
        return p.charAt(0) === '<' ? p : p.replace(re, '<mark class="log-hit">$1</mark>');
    }).join('');
}

function logLevelMatch(l, level) {
    if (!level) return true;
    if (l && typeof l === 'object' && l.level) {
        var lv = l.level;
        return lv === level || (level === 'E' && lv === 'CRITICAL') || (level === 'W' && lv === 'WARNING');
    }
    var t = logEntryText(l);
    if (level === 'E') return t.indexOf('[E]') >= 0 || t.indexOf('ERROR') >= 0 || t.indexOf('CRITICAL') >= 0;
    if (level === 'W') return t.indexOf('[W]') >= 0 || t.indexOf('WARNING') >= 0 || t.indexOf('WARN') >= 0;
    if (level === 'I') return t.indexOf('[I]') >= 0 || t.indexOf('INFO') >= 0;
    if (level === 'D') return t.indexOf('[D]') >= 0 || t.indexOf('DEBUG') >= 0;
    return true;
}

function logEntryHtml(l, terms) {
    var html;
    if (typeof l === 'string') {
        html = renderLogLine(l);
    } else {
        var cls = 'log-info';
        if (l.level === 'ERROR' || l.level === 'E' || l.level === 'CRITICAL') cls = 'log-error';
        else if (l.level === 'WARN' || l.level === 'W' || l.level === 'WARNING') cls = 'log-warn';
        else if (l.level === 'DEBUG' || l.level === 'D') cls = 'log-debug';
        var src = l.source ? '<span class="log-source">[' + escapeHtml(l.source) + ']</span> ' : '';
        html = src + '<span class="' + cls + '">' + escapeHtml(stripAnsi(l.text || l.message || '')) + '</span>';
    }
    return highlightTerms(html, terms);
}

function updateLogSearchCount(count) {
    var el = $('logSearchCount');
    if (el) el.textContent = (S.logQuery || '').trim() ? ('命中 ' + count + ' 行') : '';
}

function applyLogSearch() {
    var inp = $('logSearchInput');
    var scope = $('logSearchScope');
    S.logQuery = inp ? inp.value : '';
    S.logScope = scope ? scope.value : 'all';
    if (S.mode !== 'wireless' || S.wlTab !== 'logs') return;
    ['xwebd', 'assistant', 'launcher'].forEach(function(s) { renderLogPanel(getLogContainerId(s), null, s); });
}

function resetLogSearch() {
    var inp = $('logSearchInput');
    if (inp) inp.value = '';
    var scope = $('logSearchScope');
    if (scope) scope.value = 'all';
    applyLogSearch();
}

async function refreshLogPanel(source, flash) {
    var containerId = getLogContainerId(source);
    if (source === 'panel') {
        if (S.mode !== 'wired') return;
        var levelEl = $('logLevelPanelWired');
        var level = levelEl ? levelEl.value : '';
        var url = '/api/panel/logs?lines=80';
        if (level) url += '&level=' + level;
        var r = await api(url);
        renderLogPanel(containerId, r, source);
    } else {
        if (!S.wl.connected) return;
        var levelEl = $(getDeviceLogLevelId(source));
        var level = levelEl ? levelEl.value : '';
        var sourceNum = getDeviceLogSourceNum(source);
        var url = '/api/logs?lines=200&source=' + sourceNum;
        if (level) url += '&level=' + level;
        var r = await api(url);
        renderLogPanel(containerId, r, source);
    }
    if (flash) flashEl($(containerId));
}

function renderLogPanel(containerId, r, source) {
    var container = $(containerId);
    if (!container) return;
    var ls = LOG[source];
    if (r && r.error) {
        ls.rawLines = [];
        container.innerHTML = '<div class="empty-state">获取失败: ' + escapeHtml(r.error) + '</div>';
        updateLogSearchCount(0);
        return;
    }
    if (r) {
        var d = r.data || r;
        ls.rawLines = d.lines || d.logs || [];
    }
    var allLines = ls.rawLines || [];
    var skipCount = 0;
    if (ls.clearLine >= 0) {
        skipCount = Math.min(ls.clearLine, allLines.length);
        if (allLines.length > ls.clearLine) ls.clearLine = -1;
    }
    ls.lastCount = allLines.length;
    var lines = allLines.slice(skipCount);
    var terms = getLogSearchTerms();
    var levelEl = $(getDeviceLogLevelId(source));
    var level = (source === 'panel') ? (S.mode === 'wired' ? $('logLevelPanelWired') : null) : levelEl;
    var levelVal = level ? level.value : '';
    var inScope = S.logScope === 'all' || S.logScope === source;
    var hits = 0;
    var html = '';
    lines.forEach(function(l) {
        if (!logLevelMatch(l, levelVal)) return;
        var text = logEntryText(l);
        if (terms.length && (!inScope || !terms.every(function(t) { return text.toLowerCase().indexOf(t) >= 0; }))) return;
        hits++;
        html += '<div class="log-line">' + logEntryHtml(l, terms) + '</div>';
    });
    if (terms.length && !inScope) {
        container.innerHTML = '<div class="empty-state">当前搜索范围不包含此日志源</div>';
    } else if (!lines.length || (terms.length && !hits)) {
        container.innerHTML = '<div class="empty-state">' + (terms.length ? '无匹配日志' : '暂无日志') + '</div>';
    } else {
        container.innerHTML = html;
        requestAnimationFrame(function() { container.scrollTop = container.scrollHeight; });
    }
    updateLogSearchCount(hits);
}

function clearLogPanel(source) {
    var containerId = getLogContainerId(source);
    var container = $(containerId);
    if (container) {
        container.innerHTML = '<div class="empty-state">日志已清除</div>';
        flashEl(container);
    }
    LOG[source].clearLine = LOG[source].lastCount;
    LOG[source].rawLines = [];
    if (source === 'panel') {
        disconnectPanelSSE();
        setTimeout(connectPanelSSE, 500);
    }
    toast('已清屏，仅显示新日志', 'success');
}

async function cleanLogPanel(source) {
    if (source === 'panel') {
        var r = await api('/api/panel/logs/clean', { method: 'POST' });
        if (r.ok) {
            LOG.panel.clearLine = -1;
            LOG.panel.lastCount = 0;
            var container = $(getLogContainerId('panel'));
            if (container) container.innerHTML = '<div class="empty-state">日志已清理</div>';
            toast('面板日志已清理', 'success');
        } else toast('清理失败', 'error');
    } else {
        if (!S.wl.connected) { toast('请先连接设备', 'error'); return; }
        var sourceNum = getDeviceLogSourceNum(source);
        var r = await api('/api/logs/clean?source=' + sourceNum, { method: 'POST' });
        if (r.ok) {
            LOG[source].clearLine = -1;
            LOG[source].lastCount = 0;
            LOG[source].rawLines = [];
            var container = $(getLogContainerId(source));
            if (container) container.innerHTML = '<div class="empty-state">日志已清理</div>';
            var srcName = source === 'xwebd' ? '面板内核' : (source === 'launcher' ? '启动器' : '语音助手');
            toast(srcName + '日志已清理', 'success');
        } else toast('清理失败', 'error');
    }
}

function connectPanelSSE() {
    if (S.panelSSE) return;
    try {
        S.panelSSE = new EventSource('/api/panel/logs/stream');
        S.panelSSE.onmessage = function(e) {
            var autoEl = $('autoRefreshPanelWired');
            if (!autoEl || !autoEl.checked) return;
            var data = JSON.parse(e.data);
            var containerId = 'logPanelWired';
            var container = $(containerId);
            if (!container) return;
            var emptyState = container.querySelector('.empty-state');
            if (emptyState) emptyState.remove();
            var div = document.createElement('div');
            div.className = 'log-line';
            div.innerHTML = renderLogLine(data.text || '');
            container.appendChild(div);
            if (container.children.length > 500) container.removeChild(container.firstChild);
            container.scrollTop = container.scrollHeight;
        };
        S.panelSSE.onerror = function() {
            S.panelSSE.close();
            S.panelSSE = null;
            setTimeout(connectPanelSSE, 5000);
        };
    } catch(e) {}
    startPanelLogPoll();
}

function startPanelLogPoll() {
    if (S.timers.panelLogPoll) return;
    S.timers.panelLogPoll = setInterval(function() {
        var autoEl = $('autoRefreshPanelWired');
        if (autoEl && autoEl.checked) refreshLogPanel('panel', false);
    }, 3000);
}

function stopPanelLogPoll() {
    if (S.timers.panelLogPoll) {
        clearInterval(S.timers.panelLogPoll);
        S.timers.panelLogPoll = null;
    }
}

function disconnectPanelSSE() {
    if (S.panelSSE) { S.panelSSE.close(); S.panelSSE = null; }
    stopPanelLogPoll();
}

function connectDeviceSSE(source) {
    if (S.deviceSSE[source]) return;
    var sourceNum = getDeviceLogSourceNum(source);
    try {
        var es = new EventSource('/api/device/logs/stream?source=' + sourceNum);
        S.deviceSSE[source] = es;
        es.onmessage = function(e) {
            var autoEl = $(getDeviceLogAutoRefreshId(source));
            if (!autoEl || !autoEl.checked) return;
            try {
                var data = JSON.parse(e.data);
                if (data.type === 'init') return;
                var ls = LOG[source];
                if (!ls.rawLines) ls.rawLines = [];
                ls.rawLines.push(data);
                if (ls.rawLines.length > 500) ls.rawLines.shift();
                if (S.mode !== 'wireless' || S.wlTab !== 'logs') return;
                var levelEl = $(getDeviceLogLevelId(source));
                if ((S.logQuery || '').trim() || (levelEl && levelEl.value)) {
                    renderLogPanel(getLogContainerId(source), null, source);
                } else {
                    var container = $(getLogContainerId(source));
                    if (!container) return;
                    var emptyState = container.querySelector('.empty-state');
                    if (emptyState) emptyState.remove();
                    var div = document.createElement('div');
                    div.className = 'log-line';
                    div.innerHTML = logEntryHtml(data, []);
                    container.appendChild(div);
                    if (container.children.length > 500) container.removeChild(container.firstChild);
                    container.scrollTop = container.scrollHeight;
                }
            } catch(ex) {}
        };
        es.onerror = function() {
            es.close();
            S.deviceSSE[source] = null;
            setTimeout(function() {
                if (S.wl.connected) connectDeviceSSE(source);
            }, 5000);
        };
    } catch(e) {}
}

function disconnectDeviceSSE(source) {
    if (S.deviceSSE[source]) { S.deviceSSE[source].close(); S.deviceSSE[source] = null; }
}

// ==================== File Management / 排障证据目录 ====================

var EVIDENCE_SHORTCUTS = [
    { path: '/mnt/udisk/zhiban/logs', label: '运行日志',   readonly: true  },
    { path: '/tmp',                   label: '状态与心跳', readonly: true  },
    { path: '/mnt/udisk/zhiban',      label: '持久化数据', readonly: true  },
    { path: '/var/upgrade',           label: '升级目录',   readonly: false }
];

function _evidenceRootOf(path) {
    var roots = ['/var/upgrade', '/mnt/udisk/zhiban', '/tmp'];
    for (var i = 0; i < roots.length; i++) {
        if (path === roots[i] || path.indexOf(roots[i] + '/') === 0) return roots[i];
    }
    return null;
}

async function refreshFiles() {
    if (!S.wl.connected) return;
    var r = await api('/api/files?path=' + encodeURIComponent(S.currentPath));
    if (r.error) {
        if (r.error.indexOf('not installed') >= 0) {
            $('fileContainer').innerHTML = '<div class="empty-state">文件管理插件（files）未安装<br>在「插件管理」中安装后可用</div>';
        } else {
            $('fileContainer').innerHTML = '<div class="empty-state">打开目录失败: ' + escapeHtml(r.error) + '</div>';
        }
        return;
    }
    var d = r.data || r;
    var files = d.files || [];
    var dirReadonly = !!d.readonly;
    var container = $('fileContainer');
    var uploadBtn = $('btnUpload');
    if (uploadBtn) uploadBtn.style.display = dirReadonly ? 'none' : '';

    /* 快捷证据区：按排障用途直达，不暴露裸根目录 */
    var shortcutsHtml = '<div class="evidence-shortcuts">';
    EVIDENCE_SHORTCUTS.forEach(function(sc) {
        var active = S.currentPath === sc.path || S.currentPath.indexOf(sc.path + '/') === 0;
        shortcutsHtml += '<button class="evidence-chip' + (active ? ' active' : '') + '" data-nav-path="'
            + escapeHtml(sc.path) + '">' + escapeHtml(sc.label)
            + '<span class="evidence-chip-tag">' + (sc.readonly ? '只读' : '可写') + '</span></button>';
    });
    shortcutsHtml += '</div>';

    var root = _evidenceRootOf(S.currentPath) || '/var/upgrade';
    var relParts = S.currentPath.slice(root.length).split('/').filter(Boolean);
    var navHtml = '<span class="file-nav-link" data-nav-path="' + escapeHtml(root) + '">' + escapeHtml(root) + '</span>';
    var cumPath = root;
    relParts.forEach(function(p, i) {
        cumPath += '/' + p;
        navHtml += '<span class="file-nav-sep">/</span>';
        if (i === relParts.length - 1) navHtml += '<span>' + escapeHtml(p) + '</span>';
        else navHtml += '<span class="file-nav-link" data-nav-path="' + escapeHtml(cumPath) + '">' + escapeHtml(p) + '</span>';
    });

    var html = shortcutsHtml
        + '<div class="file-nav">' + navHtml
        + (dirReadonly ? '<span class="file-ro-badge" title="只读证据目录，禁止上传与删除">只读证据目录</span>' : '')
        + '</div>';

    if (!files.length) {
        container.innerHTML = html + '<div class="empty-state">空目录</div>';
        container.querySelectorAll('[data-nav-path]').forEach(function(el) {
            el.addEventListener('click', function() { navigateTo(el.getAttribute('data-nav-path')); });
        });
        return;
    }
    html += '<table class="file-table"><thead><tr><th>名称</th><th>大小</th><th>修改时间</th><th>操作</th></tr></thead><tbody>';
    files.forEach(function(f) {
        var nameClass = f.is_dir ? 'file-dir-link' : (f.protected ? 'file-name-cell file-protected' : 'file-name-cell');
        var filePath = S.currentPath.endsWith('/') ? S.currentPath + f.name : S.currentPath + '/' + f.name;
        var nameAttr = f.is_dir ? ' data-nav-path="' + escapeHtml(filePath) + '"' : '';
        var fileReadonly = dirReadonly || !!f.readonly;
        html += '<tr>';
        html += '<td><span class="' + nameClass + '"' + nameAttr + ' style="cursor:pointer">' + escapeHtml(f.name) + (f.is_dir ? '/' : '') + '</span></td>';
        html += '<td>' + (f.is_dir ? '--' : formatSize(f.size)) + '</td>';
        html += '<td>' + formatFileTime(f.mtime) + '</td>';
        html += '<td class="file-actions">';
        if (!f.is_dir) html += '<button class="btn btn-ghost btn-xs" data-download="' + escapeHtml(filePath) + '">下载</button>';
        if (!f.is_dir && !fileReadonly && !f.protected) html += '<button class="btn btn-danger btn-xs" data-delete="' + escapeHtml(filePath) + '">删除</button>';
        html += '</td></tr>';
    });
    html += '</tbody></table>';
    container.innerHTML = html;

    container.querySelectorAll('[data-nav-path]').forEach(function(el) {
        el.addEventListener('click', function() { navigateTo(el.getAttribute('data-nav-path')); });
    });
    container.querySelectorAll('[data-download]').forEach(function(el) {
        el.addEventListener('click', function() { downloadFile(el.getAttribute('data-download')); });
    });
    container.querySelectorAll('[data-delete]').forEach(function(el) {
        el.addEventListener('click', function() { deleteFile(el.getAttribute('data-delete')); });
    });
}

async function refreshFilesWithFlash() {
    await refreshFiles();
    var container = $('fileContainer');
    if (container) flashEl(container);
}

function navigateTo(path) {
    S.currentPath = path;
    refreshFiles();
}

async function downloadFile(path) {
    window.open('/api/files/download?path=' + encodeURIComponent(path), '_blank');
}

async function deleteFile(path) {
    if (!await showConfirm('确定删除 ' + path + '？', {danger: true})) return;
    var r = await api('/api/files/download?path=' + encodeURIComponent(path), { method: 'DELETE' });
    if (r.ok) { toast('已删除', 'success'); refreshFiles(); }
    else toast('删除失败', 'error');
}

function triggerUpload() {
    if (_evidenceRootOf(S.currentPath) !== '/var/upgrade') {
        toast('只读证据目录禁止上传，请切换到「升级目录」', 'error');
        return;
    }
    $('uploadFile').click();
}

async function doUpload() {
    var fileInput = $('uploadFile');
    if (!fileInput.files.length) return;
    toast('上传中...', 'info');
    var fd = new FormData();
    for (var i = 0; i < fileInput.files.length; i++) fd.append('file', fileInput.files[i]);
    try {
        var r = await fetch('/api/files/upload?path=' + encodeURIComponent(S.currentPath), { method: 'POST', body: fd });
        var data = await r.json();
        if (data.ok) { toast('上传成功', 'success'); refreshFiles(); }
        else toast('上传失败', 'error');
    } catch (e) { toast('上传失败', 'error'); }
    fileInput.value = '';
}

// ==================== Diagnostics ====================

async function runDiag() {
    var container = $('diagContainer');
    var btn = $('btnDiag');
    if (!S.wl.connected) {
        container.innerHTML = '<div class="empty-state">请先无线连接设备</div>';
        return;
    }
    btn.disabled = true;
    btn.textContent = '检测中...';

    /* 助手环境(env: 库/音频服务/WiFi) + 运行时健康(diag: 配置/看门狗/WS/电池) */
    var allItems = [];
    try {
        var aer = await api('/api/assistant/env');
        var envResult = aer.items ? aer : (aer.data ? aer.data : null);
        if (envResult) allItems = allItems.concat(envResult.items || []);
    } catch(e) {}
    try {
        var ar = await api('/api/assistant/diag');
        var diagResult = ar.items ? ar : (ar.data ? ar.data : null);
        if (diagResult) allItems = allItems.concat(diagResult.items || []);
    } catch(e) {}

    if (allItems.length) await renderDiagItemsProgressive(container, allItems);
    else container.innerHTML = '<div class="empty-state">请先无线连接设备</div>';

    btn.disabled = false;
    btn.textContent = '运行自检';
}

async function runWiredDiag() {
    var container = $('wiredDiagContainer');
    var btn = $('btnWiredDiag');
    if (!S.adb.serial) {
        container.innerHTML = '<div class="empty-state">请先连接ADB设备</div>';
        return;
    }
    btn.disabled = true;
    btn.textContent = '检测中...';

    var envResult = null;
    try {
        var er = await api('/api/adb/xwebd-env?serial=' + encodeURIComponent(S.adb.serial || ''));
        envResult = er.items ? er : (er.data ? er.data : null);
    } catch(e) {}

    if (envResult) await renderDiagItemsProgressive(container, envResult.items || []);
    else container.innerHTML = '<div class="empty-state">环境自检失败，请检查ADB连接</div>';

    btn.disabled = false;
    btn.textContent = '运行自检';
}

/* 诊断项渐进渲染(2026-08-31 自 runDiag/runWiredDiag 重复实现统一抽出):
 * 先全部渲染 spinner, 再逐项翻出结果 */
async function renderDiagItemsProgressive(container, items) {
    var html = '<div class="diag-items">';
    for (var k = 0; k < items.length; k++) {
        html += '<div class="diag-item diag-item-pending" data-diag-idx="' + k + '">';
        html += '<span class="diag-item-icon diag-icon-spinner"></span>';
        html += '<span class="diag-item-name">' + items[k].name + '</span>';
        html += '<span class="diag-item-msg">检测中...</span>';
        html += '</div>';
    }
    html += '</div>';
    container.innerHTML = html;
    for (var m = 0; m < items.length; m++) {
        await new Promise(function(resolve) { setTimeout(resolve, 80 + Math.random() * 120); });
        var el = container.querySelector('[data-diag-idx="' + m + '"]');
        if (!el) continue;
        var item = items[m];
        el.className = 'diag-item ' + (item.ok ? 'diag-item-ok' : 'diag-item-fail');
        el.querySelector('.diag-item-icon').className = 'diag-item-icon';
        el.querySelector('.diag-item-icon').innerHTML = item.ok ? '&#10003;' : '&#10007;';
        el.querySelector('.diag-item-msg').textContent = item.message;
    }
}

// ==================== Help ====================

function showHelp() { $('helpModal').style.display = 'flex'; }
function closeHelp() { $('helpModal').style.display = 'none'; }

/* 每日动画拦截: 已知死锁缺陷, panel 侧禁用安装(2026-08-31)
 * 详见开发文档《每日动画拦截死锁调查》; 代码保留待修复后重新开放 */
function showBootPushDisabled() { $('bootPushModal').style.display = 'flex'; }
function closeBootPushDisabled() { $('bootPushModal').style.display = 'none'; }

// ==================== Emergency Nuke ====================

var _nukeEventSource = null;

async function emergencyNuke(mode) {
    var modeLabel = mode === 'adb' ? '有线(ADB)' : '无线(HTTP)';
    var confirmMsg = '🚨 紧急修复 🚨\n\n'
        + '此功能用于设备频繁重启时紧急恢复。\n'
        + '将高频轮询设备连接状态，一旦检测到设备上线，\n'
        + '立即执行恢复出厂设置（删除所有自定义程序）。\n\n'
        + '模式：' + modeLabel + '\n\n'
        + '⚠️ 确定要执行吗？此操作不可撤销！';
    
    if (!await showConfirm(confirmMsg, {danger: true, icon: '🚨', okText: '执行紧急修复'})) return;
    
    if (!await showConfirm('⚠️ 最后确认 ⚠️\n\n即将开始高频轮询，检测到设备后立即清理。\n\n确定继续？', {danger: true, icon: '⚠️', okText: '确认执行'})) return;
    
    var body = { mode: mode };
    if (mode === 'adb') {
        if (!S.adb.serial) {
            toast('请先扫描并选择ADB设备', 'error');
            return;
        }
        body.serial = S.adb.serial;
    } else {
        if (!S.wl.host) {
            toast('请先输入设备IP地址', 'error');
            return;
        }
        body.host = S.wl.host;
    }
    
    toast('紧急修复已启动，正在轮询设备...', 'info');
    
    if (_nukeEventSource) {
        _nukeEventSource.close();
        _nukeEventSource = null;
    }
    
    try {
        var resp = await fetch('/api/emergency-nuke', {
            method: 'POST',
            headers: { 'Content-Type': 'application/json' },
            body: JSON.stringify(body),
        });
        
        var reader = resp.body.getReader();
        var decoder = new TextDecoder();
        var buffer = '';
        
        while (true) {
            var result = await reader.read();
            if (result.done) break;
            buffer += decoder.decode(result.value, { stream: true });
            
            var lines = buffer.split('\n');
            buffer = lines.pop();
            
            for (var i = 0; i < lines.length; i++) {
                var line = lines[i].trim();
                if (line.startsWith('data: ')) {
                    try {
                        var event = JSON.parse(line.substring(6));
                        if (event.status === 'polling') {
                            toast('轮询中... 第 ' + event.attempt + ' 次 (' + event.elapsed + 's)', 'info');
                        } else if (event.status === 'detected') {
                            toast('🎯 检测到设备！正在执行清理...', 'success');
                        } else if (event.status === 'success') {
                            toast('✅ 紧急修复成功！设备已恢复出厂设置', 'success');
                            if (mode === 'adb') {
                                adbDisconnect();
                            } else {
                                stopPolling();
                                S.wl.connected = false;
                                S.wl.xwebd = false;
                                S.wl.sair = false;
                                updateConnUI(false);
                                updateConnStatus('xwebdConnStatus', false);
                                updateConnStatus('assistantConnStatus', false);
                                $('btnConnect').textContent = '连接';
                                $('btnConnect').className = 'btn btn-primary';
                                $('btnConnect').disabled = false;
                                resetWirelessUI();
                            }
                        } else if (event.status === 'partial') {
                            toast('⚠️ 清理命令已执行，但可能不完整', 'info');
                        } else if (event.status === 'timeout') {
                            toast('❌ 等待超时，设备未上线', 'error');
                        }
                    } catch(e) {}
                }
            }
        }
    } catch(e) {
        toast('紧急修复请求失败: ' + e.message, 'error');
    }
}

// ==================== Init ====================

document.addEventListener('DOMContentLoaded', function() {
    var flashStyle = document.createElement('style');
    flashStyle.textContent = '.flash{animation:flash-anim .35s ease}@keyframes flash-anim{0%{opacity:1}30%{opacity:.4}100%{opacity:1}}';
    document.head.appendChild(flashStyle);

    document.addEventListener('mousemove', function(e) {
        var card = e.target.closest('.card');
        if (!card) return;
        var rect = card.getBoundingClientRect();
        var y = ((e.clientY - rect.top) / rect.height) * 100;
        card.style.setProperty('--glow-y', y + '%');
        card.style.setProperty('--glow-top', Math.max(0, y - 25) + '%');
        card.style.setProperty('--glow-bottom', Math.min(100, y + 25) + '%');
    });

    applyMode();
    updateSairLocks();
    renderMcpTools();
    restoreHost();
    initOutputZoom();
    initResizablePanels();

    var discoverBox = $('discoverResults');
    if (discoverBox) {
        discoverBox.addEventListener('click', function(e) {
            var item = e.target.closest('.discover-item');
            if (item && item.getAttribute('data-host')) connectDiscoveredHost(item.getAttribute('data-host'));
        });
    }

    /* 后台标签页暂停设备轮询(2026-08-31 性能优化):
     * EventSource 挂后台不会断, 每条SSE流驱动 panel server 每5s全量拉设备
     * /api/logs + 前端 5s 状态轮询——面板忘在后台也持续打设备。切走即停,
     * 切回即恢复, 页面可见时行为不变 */
    document.addEventListener('visibilitychange', function() {
        if (S.mode !== 'wireless' || !S.wl.connected) return;
        if (document.hidden) {
            stopPolling();
        } else {
            startPolling();
            refreshStatus();
        }
    });

    /* ---- 局部滚动传播统一规范(2026-08-31) ----
     * 规则(所有局部滚动容器一份逻辑, 全局委托, 新增容器自动纳入):
     *   有滚动条且未到边界 -> 默认行为滚动该容器
     *   有滚动条且已到边界 -> 阻断, 不向上层递进(整页不滚)
     *   无滚动条(内容全展示) -> 不拦截, 向上层递进(整页滚)
     * 替代此前两套并行实现: 逐容器绑定(选择器硬编码易漏)
     * + .process-table-scroll 专用 document 委托 */
    document.addEventListener('wheel', function(e) {
        var el = e.target;
        while (el && el !== document.documentElement) {
            var oy = window.getComputedStyle(el).overflowY;
            if ((oy === 'auto' || oy === 'scroll') && el.scrollHeight > el.clientHeight + 1) {
                var st = el.scrollTop;
                var atTop = st <= 0;
                /* -1 容差: DPI 缩放下 scrollTop/scrollHeight 可带小数, 差 1px 内视为到边 */
                var atBottom = st + el.clientHeight >= el.scrollHeight - 1;
                if ((atTop && e.deltaY < 0) || (atBottom && e.deltaY > 0)) {
                    e.preventDefault();
                }
                return; /* 只管最近一层可滚容器 */
            }
            el = el.parentElement;
        }
    }, { passive: false });

    document.addEventListener('click', function(e) {
        if (e.target.classList.contains('btn-copy')) {
            copyActivationCode(e.target);
        }
    });

    $('cfgListeningMode').addEventListener('change', function() {
        updateAecVisibility();
        var mode = this.value;
        var label = mode === 'realtime' ? 'Realtime（实时模式）' : 'AutoStop（自动停止）';
        toast('监听模式已切换为 ' + label + '，点击「保存配置」生效', 'info');
    });

    if (S.mode === 'wired') {
        connectPanelSSE();
        refreshLogPanel('panel', false);
    }
    window.addEventListener('resize', updateViewportHeight);

    // 滚动 bug 修复: viewport 高度此前只在模式切换/个别数据回调时重算,
    // 无线页内容异步加载晚于量高时底部被 overflow:hidden 裁掉(滚不动),
    // 切换模式再切回才恢复。ResizeObserver 盯住两页, 内容变高自动跟随。
    // (page 宽度恒为 50% 与 viewport 高度无关, 不会造成回调循环)
    if (window.ResizeObserver) {
        var ro = new ResizeObserver(function () { updateViewportHeight(); });
        ro.observe($('wiredPage'));
        ro.observe($('wirelessPage'));
    }
});
