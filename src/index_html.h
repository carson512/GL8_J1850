#pragma once

const char index_html[] PROGMEM = R"rawliteral(
<!DOCTYPE html>
<html lang="zh-CN">
<head>
    <meta charset="UTF-8">
    <meta name="viewport" content="width=device-width, initial-scale=1.0">
    <title>GL8 J1850 信息中心</title>
    <style>
        body {
            background-color: #121212;
            color: #ffffff;
            font-family: 'Segoe UI', Tahoma, Geneva, Verdana, sans-serif;
            margin: 0;
            padding: 20px;
            display: flex;
            flex-direction: column;
            align-items: center;
        }
        h1, h2 { margin-bottom: 5px; text-align: center; }
        .status { margin-bottom: 20px; font-size: 14px; color: #888; }
        
        .section {
            width: 100%;
            max-width: 800px;
            margin-bottom: 30px;
            background: #1e1e1e;
            border-radius: 10px;
            padding: 15px;
            box-sizing: border-box;
            border: 1px solid #333;
        }
        
        .dashboard {
            display: grid;
            grid-template-columns: repeat(auto-fit, minmax(140px, 1fr));
            gap: 15px;
        }
        .gauge-card {
            background: #2a2a2a;
            border-radius: 10px;
            padding: 15px;
            text-align: center;
            border: 1px solid #444;
        }
        .gauge-value {
            font-size: 32px;
            font-weight: bold;
            margin: 10px 0;
            color: #4CAF50;
        }
        .gauge-label { font-size: 14px; color: #aaa; }
        .gauge-unit { font-size: 14px; color: #777; }

        /* 车身状态专属样式 */
        .status-grid {
            display: grid;
            grid-template-columns: repeat(auto-fit, minmax(100px, 1fr));
            gap: 10px;
        }
        .status-card {
            background: #2a2a2a;
            border-radius: 5px;
            padding: 10px;
            text-align: center;
            border: 1px solid #444;
            font-size: 14px;
        }
        .status-indicator {
            display: inline-block;
            width: 12px;
            height: 12px;
            border-radius: 50%;
            background: #555;
            margin-right: 5px;
        }
        .active-red { background: #f44336; box-shadow: 0 0 5px #f44336; }
        .active-green { background: #4CAF50; box-shadow: 0 0 5px #4CAF50; }
        
        .btn-grid {
            display: grid;
            grid-template-columns: repeat(auto-fit, minmax(120px, 1fr));
            gap: 10px;
        }
        button {
            background: #333;
            color: white;
            border: 1px solid #555;
            padding: 10px;
            border-radius: 5px;
            cursor: pointer;
            transition: background 0.2s;
        }
        button:hover { background: #4CAF50; border-color: #4CAF50; }
        button:active { background: #45a049; }
        
        /* 故障码区 */
        .dtc-box {
            background: #000;
            color: #FFC107;
            padding: 10px;
            border-radius: 5px;
            font-family: monospace;
            min-height: 50px;
            margin-top: 10px;
        }
        
        .log-header {
            display: flex;
            justify-content: space-between;
            align-items: center;
            margin-bottom: 10px;
        }
        .log-box {
            height: 200px;
            overflow-y: auto;
            font-family: monospace;
            font-size: 12px;
            color: #00ff00;
            background: #000;
            padding: 10px;
            border-radius: 5px;
        }
    </style>
</head>
<body>
    <h1>GL8 信息中心</h1>
    <div class="status" id="status">正在连接...</div>

    <!-- OBD 标准数据面板 -->
    <div class="section">
        <h2>OBD-II 标准动力数据</h2>
        <div style="margin-bottom: 15px; text-align: center; border-bottom: 1px solid #333; padding-bottom: 15px;">
            <label style="cursor: pointer; color: #FFC107; font-weight: bold;">
                <input type="checkbox" id="poll-toggle" onchange="togglePolling(this)">
                开启主动轮询 (测试时关闭以抓取纯净原生数据)
            </label>
            <div id="poll-status" style="margin-top:8px; color:#aaa; font-family:monospace; font-size:12px;">
                轮询关闭｜TX成功 0｜失败 0｜响应 0｜超时 0
            </div>
        </div>
        <div class="dashboard">
            <div class="gauge-card">
                <div class="gauge-label">转速 (RPM)</div>
                <div class="gauge-value" id="val-rpm">0</div>
                <div class="gauge-unit">RPM</div>
            </div>
            <div class="gauge-card">
                <div class="gauge-label">车速 (Speed)</div>
                <div class="gauge-value" id="val-speed">0</div>
                <div class="gauge-unit">km/h</div>
            </div>
            <div class="gauge-card">
                <div class="gauge-label">水温 (ECT)</div>
                <div class="gauge-value" id="val-temp">0</div>
                <div class="gauge-unit">°C</div>
            </div>
            <div class="gauge-card">
                <div class="gauge-label">进气量 (MAF)</div>
                <div class="gauge-value" id="val-maf">0</div>
                <div class="gauge-unit">g/s</div>
            </div>
            <div class="gauge-card">
                <div class="gauge-label">OBD估算瞬时油耗</div>
                <div class="gauge-value" id="val-fuel">0.0</div>
                <div class="gauge-unit">L/100km</div>
            </div>
            <div class="gauge-card">
                <div class="gauge-label">OBD估算平均油耗</div>
                <div class="gauge-value" id="val-avg-fuel">0.0</div>
                <div class="gauge-unit">L/100km</div>
            </div>
            <div class="gauge-card">
                <div class="gauge-label">发动机负荷</div>
                <div class="gauge-value" id="val-load">0.0</div>
                <div class="gauge-unit">%</div>
            </div>
            <div class="gauge-card">
                <div class="gauge-label">节气门开度</div>
                <div class="gauge-value" id="val-throttle">0.0</div>
                <div class="gauge-unit">%</div>
            </div>
            <div class="gauge-card">
                <div class="gauge-label">进气温度 (IAT)</div>
                <div class="gauge-value" id="val-iat">0</div>
                <div class="gauge-unit">°C</div>
            </div>
            <div class="gauge-card">
                <div class="gauge-label">短期燃油修正 (STFT)</div>
                <div class="gauge-value" id="val-stft">0.0</div>
                <div class="gauge-unit">%</div>
            </div>
            <div class="gauge-card">
                <div class="gauge-label">长期燃油修正 (LTFT)</div>
                <div class="gauge-value" id="val-ltft">0.0</div>
                <div class="gauge-unit">%</div>
            </div>
            <div class="gauge-card">
                <div class="gauge-label">氧传感器电压 (O2)</div>
                <div class="gauge-value" id="val-o2">0.00</div>
                <div class="gauge-unit">V</div>
            </div>
        </div>
    </div>

    <!-- 车身状态与私有数据面板 -->
    <div class="section">
        <h2>GM Class 2 被动总线数据</h2>
        <div class="dashboard" style="margin-bottom: 20px;">
            <div class="gauge-card" style="opacity: 0.7;">
                <div class="gauge-label">当前档位</div>
                <div class="gauge-value" id="val-gear">-</div>
                <div class="gauge-unit">Gear</div>
            </div>
            <div class="gauge-card">
                <div class="gauge-label">电瓶电压 (OBD)</div>
                <div class="gauge-value" id="val-bat">--</div>
                <div class="gauge-unit">V</div>
            </div>
            <div class="gauge-card">
                <div class="gauge-label">燃油液位</div>
                <div class="gauge-value" id="val-fuel-level">--</div>
                <div class="gauge-unit">%</div>
            </div>
            <div class="gauge-card" style="border-color:#8a6d1d;">
                <div class="gauge-label">实验性燃油计数</div>
                <div class="gauge-value" id="val-fuel-counter">--</div>
                <div class="gauge-unit">raw counter</div>
            </div>
            <div class="gauge-card" style="border-color:#8a6d1d;">
                <div class="gauge-label">估算瞬时燃油流量</div>
                <div class="gauge-value" id="val-fuel-rate">--</div>
                <div class="gauge-unit">L/h（临时标定）</div>
            </div>
            <div class="gauge-card" style="border-color:#8a6d1d;">
                <div class="gauge-label">估算瞬时油耗</div>
                <div class="gauge-value" id="val-fuel-trip">0</div>
                <div class="gauge-unit">L/100km（临时标定）</div>
            </div>
            <div class="gauge-card" style="border-color:#8a6d1d;">
                <div class="gauge-label">本次行程估算耗油</div>
                <div class="gauge-value" id="val-fuel-trip-liters">0.000</div>
                <div class="gauge-unit">L｜23560 counts/L</div>
            </div>
            <div class="gauge-card">
                <div class="gauge-label">进气压力 MAP</div>
                <div class="gauge-value" id="val-map">--</div>
                <div class="gauge-unit">kPa (PID 0B)</div>
            </div>
            <div class="gauge-card">
                <div class="gauge-label">点火提前角</div>
                <div class="gauge-value" id="val-timing">--</div>
                <div class="gauge-unit">° (PID 0E)</div>
            </div>
            <div class="gauge-card">
                <div class="gauge-label">燃油闭环状态</div>
                <div class="gauge-value" id="val-fuel-sys" style="font-size:18px;">--</div>
                <div class="gauge-unit">PID 03</div>
            </div>
            <div class="gauge-card" style="border-color:#8a6d1d;">
                <div class="gauge-label">本次行程估算里程</div>
                <div class="gauge-value" id="val-trip-km">0.00</div>
                <div class="gauge-unit">km</div>
            </div>
        </div>
        <div style="margin-top:12px; background:#181818; border:1px solid #333; border-radius:6px; padding:8px;">
            <div style="display:flex; justify-content:space-between; font-size:12px; color:#aaa; margin-bottom:4px;">
                <span>燃油修正趋势 (±25%) &nbsp;<span id="ltft-peak" style="color:#FFC107;">峰值: --</span></span>
                <span><span style="color:#4fc3f7;">■ STFT</span> &nbsp; <span style="color:#FFC107;">■ LTFT</span></span>
            </div>
            <canvas id="trim-chart" width="340" height="90" style="width:100%; height:90px; display:block;"></canvas>
        </div>
        <div class="status-grid" style="opacity: 0.7;">
            <div class="status-card"><span class="status-indicator" id="st-door-fl"></span>左前门</div>
            <div class="status-card"><span class="status-indicator" id="st-door-fr"></span>右前门</div>
            <div class="status-card"><span class="status-indicator" id="st-door-rl"></span>左后门</div>
            <div class="status-card"><span class="status-indicator" id="st-door-rr"></span>右后门</div>
            <div class="status-card"><span class="status-indicator" id="st-trunk"></span>后备箱</div>
            <div class="status-card"><span class="status-indicator" id="st-key"></span>钥匙插入</div>
            <div class="status-card"><span class="status-indicator" id="st-brake"></span>制动踏板/刹车灯</div>
            <div class="status-card"><span class="status-indicator" id="st-tcc-brake"></span>TCC 制动信号</div>
            <div class="status-card" style="grid-column: span 2;">
                点火开关: <strong id="st-ign" style="color:#FFC107;">-</strong>
            </div>
        </div>
    </div>

    <!-- 故障诊断模块 -->
    <div class="section">
        <h2>OBD / 专检故障码诊断</h2>
        <div class="btn-grid">
            <button onclick="sendCommand('test_pid00')" style="background: #008CBA; border-color: #008CBA;">单次 PID 00 通信测试</button>
            <button onclick="sendCommand('test_pid20')" style="background: #008CBA; border-color: #008CBA;">单次 PID 20 支持探测</button>
            <button onclick="sendCommand('probe_readonly')" style="background: #008CBA; border-color: #008CBA;">Mode 3C 模块号探测</button>
            <button onclick="sendCommand('probe_mode22')" style="background: #008CBA; border-color: #008CBA;">Mode 22 增强PID探测</button>
            <button onclick="sendCommand('read_freeze')" style="background: #008CBA; border-color: #008CBA;">读取冻结帧(Mode 02)</button>
            <button onclick="sendCommand('read_dtc')" style="background: #008CBA; border-color: #008CBA;">读取全车故障码</button>
            <button disabled title="读取链路验证成功后再启用" style="background:#555; border-color:#666; cursor:not-allowed;">清除故障码（暂禁用）</button>
        </div>
        <div style="color:#aaa; font-size:12px; margin-top:8px;">诊断时会自动暂停轮询，结束后自动恢复；结果见下方日志。ACC 无响应时可在 ON 档复测。</div>
        <div class="dtc-box" id="dtc-display">等待读取...</div>
    </div>

    <!-- 专检双向控制面板 -->
    <div class="section">
        <h2>专检双向控制（等待 Tech2 抓包验证）</h2>
        <div class="btn-grid">
            <button disabled title="命令未经车辆资料验证">按喇叭（暂禁用）</button>
            <button disabled title="命令未经车辆资料验证">仪表盘扫表（暂禁用）</button>
            <button disabled title="命令未经车辆资料验证">锁车门（暂禁用）</button>
            <button disabled title="命令未经车辆资料验证">解锁车门（暂禁用）</button>
            <button onclick="sendCommand('request_vin')">请求车辆 VIN 码</button>
        </div>
    </div>

    <!-- 日志区 -->
    <div class="section">
        <div class="log-header">
            <div style="font-size: 14px; color: #aaa;">总线原始日志</div>
            <div>
                <button style="padding: 5px 10px; font-size: 12px;" onclick="clearLog()">清空</button>
                <button style="padding: 5px 10px; font-size: 12px; background: #008CBA;" onclick="saveLog()">保存日志</button>
            </div>
        </div>
        <div style="display:flex; flex-wrap:wrap; gap:16px; align-items:center; margin-bottom:10px; color:#ccc; font-size:13px;">
            <label><input id="raw-ws-toggle" type="checkbox" onchange="toggleRawWs(this)"> 实时显示原始帧</label>
            <label><input id="recording-toggle" type="checkbox" onchange="toggleRecording(this)"> 自动记录到内部 Flash</label>
            <span id="logger-status">记录器状态读取中...</span>
            <a href="/logs/download" download style="color:#4FC3F7;">下载当前二进制段</a>
            <button style="padding:5px 10px; font-size:12px; background:#b71c1c;" onclick="clearFlashLogs()">清空 Flash 日志</button>
        </div>
        <div style="color:#888; font-size:12px; margin-bottom:8px;">解析后的仪表数据始终通过 Wi-Fi 更新；此处开关只控制原始帧显示。</div>
        <div class="log-box" id="log"></div>
    </div>

    <script>
        var gateway = `ws://${window.location.hostname}/ws`;
        var websocket;
        var logData = [];
        
        function initWebSocket() {
            websocket = new WebSocket(gateway);
            websocket.onopen = function() {
                document.getElementById('status').innerText = '已连接到 ESP32';
                document.getElementById('status').style.color = '#4CAF50';
            };
            websocket.onclose = function() {
                document.getElementById('status').innerText = '连接断开，重连中...';
                document.getElementById('status').style.color = '#f44336';
                setTimeout(initWebSocket, 2000);
            };
            websocket.onmessage = function(event) {
                try {
                    var obj = JSON.parse(event.data);
                    if (obj.type === 'data') {
                        if (obj.rpm !== undefined) document.getElementById('val-rpm').innerText = obj.rpm;
                        if (obj.speed !== undefined) document.getElementById('val-speed').innerText = obj.speed;
                        if (obj.temp !== undefined) document.getElementById('val-temp').innerText = obj.temp;
                        if (obj.fuel !== undefined) document.getElementById('val-fuel').innerText = obj.fuel;
                        if (obj.avg_fuel !== undefined) document.getElementById('val-avg-fuel').innerText = obj.avg_fuel;
                        if (obj.maf !== undefined) document.getElementById('val-maf').innerText = obj.maf;
                        if (obj.load !== undefined) document.getElementById('val-load').innerText = obj.load;
                        if (obj.throttle !== undefined) document.getElementById('val-throttle').innerText = obj.throttle;
                        if (obj.iat !== undefined) document.getElementById('val-iat').innerText = obj.iat;
                        if (obj.stft !== undefined) document.getElementById('val-stft').innerText = obj.stft;
                        if (obj.ltft !== undefined) document.getElementById('val-ltft').innerText = obj.ltft;
                        if (obj.o2 !== undefined) document.getElementById('val-o2').innerText = obj.o2;
                        if (obj.map !== undefined) document.getElementById('val-map').innerText = obj.map;
                        if (obj.timing !== undefined) document.getElementById('val-timing').innerText = obj.timing;
                        if (obj.fuel_sys !== undefined) {
                            const fsMap = {0:'--', 1:'开环(冷)', 2:'闭环', 4:'断油/开环', 8:'故障开环', 16:'闭环(故障)'};
                            document.getElementById('val-fuel-sys').innerText = fsMap[obj.fuel_sys] || ('0x' + obj.fuel_sys.toString(16));
                        }
                        
                        if (obj.gear !== undefined) document.getElementById('val-gear').innerText = obj.gear;
                        if (obj.bat_valid) document.getElementById('val-bat').innerText = Number(obj.bat).toFixed(1);
                        else document.getElementById('val-bat').innerText = '--';
                        document.getElementById('val-fuel-level').innerText = obj.fuel_level_valid
                            ? Number(obj.fuel_level).toFixed(1) : '--';
                        document.getElementById('val-fuel-counter').innerText = obj.fuel_counter_valid
                            ? obj.fuel_counter : '--';
                        document.getElementById('val-fuel-rate').innerText = obj.fuel_counter_valid
                            ? Number(obj.fuel_lph).toFixed(2) : '--';
                        document.getElementById('val-fuel-trip').innerText = obj.fuel_per_100km_valid
                            ? Number(obj.fuel_per_100km).toFixed(1) : '--';
                        if (obj.fuel_trip_liters !== undefined) {
                            document.getElementById('val-fuel-trip-liters').innerText = Number(obj.fuel_trip_liters).toFixed(3);
                        }
                        if (obj.trip_km !== undefined) {
                            document.getElementById('val-trip-km').innerText = Number(obj.trip_km).toFixed(2);
                        }
                        if (obj.stft !== undefined || obj.ltft !== undefined) {
                            pushTrimPoint(Number(obj.stft || 0), Number(obj.ltft || 0));
                        }
                        
                        const updateIndicator = (id, isOpen, colorClass) => {
                            if (isOpen !== undefined) {
                                let el = document.getElementById(id);
                                el.className = 'status-indicator ' + (isOpen ? colorClass : '');
                            }
                        };
                        updateIndicator('st-door-fl', obj.door_fl, 'active-red');
                        updateIndicator('st-door-fr', obj.door_fr, 'active-red');
                        updateIndicator('st-door-rl', obj.door_rl, 'active-red');
                        updateIndicator('st-door-rr', obj.door_rr, 'active-red');
                        updateIndicator('st-trunk', obj.trunk, 'active-red');
                        updateIndicator('st-key', obj.key_in, 'active-green');
                        updateIndicator('st-brake', obj.brake_active, 'active-red');
                        updateIndicator('st-tcc-brake', obj.tcc_brake_active, 'active-red');
                        
                        if (obj.ign !== undefined) {
                            let ignEl = document.getElementById('st-ign');
                            if (obj.ign === 0) ignEl.innerText = 'OFF (关闭)';
                            else if (obj.ign === 1) ignEl.innerText = 'ACC (附件)';
                            else if (obj.ign === 2) { ignEl.innerText = 'ON (点火)'; ignEl.style.color = '#4CAF50'; }
                            else if (obj.ign === 3) { ignEl.innerText = 'START (启动)'; ignEl.style.color = '#f44336'; }
                        }
                    } else if (obj.type === 'log') {
                        var logBox = document.getElementById('log');
                        var timeStr = new Date().toLocaleTimeString();
                        var logLine = `[${timeStr}] ${obj.msg}`;
                        logBox.innerHTML += `<div>${logLine}</div>`;
                        logBox.scrollTop = logBox.scrollHeight;
                        logData.push(logLine);
                        if(logData.length > 5000) logData.shift(); 
                    } else if (obj.type === 'dtc') {
                        var dtcBox = document.getElementById('dtc-display');
                        if (obj.codes.length === 0) {
                            dtcBox.innerHTML = "<span style='color:#4CAF50;'>系统正常，未检测到故障码。</span>";
                        } else {
                            dtcBox.innerHTML = "检测到以下故障码:<br><b>" + obj.codes.join("<br>") + "</b>";
                        }
                    } else if (obj.type === 'logger') {
                        document.getElementById('raw-ws-toggle').checked = !!obj.raw_ws;
                        document.getElementById('recording-toggle').checked = !!obj.recording;
                        var used = (obj.used / 1024).toFixed(0);
                        var total = (obj.total / 1024).toFixed(0);
                        document.getElementById('logger-status').innerText = obj.available
                            ? `Flash: ${used}/${total} KB，RX帧 ${obj.frames}，事件 ${obj.events || 0}，丢弃 ${obj.dropped}，段 ${obj.segment}`
                            : 'Flash 记录器不可用';
                    } else if (obj.type === 'poll') {
                        document.getElementById('poll-toggle').checked = !!obj.enabled;
                        var state = obj.enabled ? (obj.pending ? `等待 PID 0x${Number(obj.pid).toString(16).toUpperCase()}` : '运行中') : '轮询关闭';
                        document.getElementById('poll-status').innerText =
                            `${state}｜尝试 ${obj.attempts}｜TX成功 ${obj.tx_ok}｜失败 ${obj.tx_fail}｜响应 ${obj.responses}｜超时 ${obj.timeouts}｜延迟 ${obj.latency_ms}ms`;
                    }
                } catch (e) {
                    console.error("Parse error: ", e);
                }
            };
        }
        
        var trimHistory = [];
        var ltftPeak = 0;
        function pushTrimPoint(stft, ltft) {
            if (!isFinite(stft)) stft = 0;
            if (!isFinite(ltft)) ltft = 0;
            if (Math.abs(ltft) > Math.abs(ltftPeak)) {
                ltftPeak = ltft;
                var pk = document.getElementById('ltft-peak');
                if (pk) {
                    pk.innerText = '峰值: ' + (ltftPeak >= 0 ? '+' : '') + ltftPeak.toFixed(1) + '%' + (Math.abs(ltftPeak) >= 20 ? ' ⚠️' : '');
                    pk.style.color = Math.abs(ltftPeak) >= 20 ? '#ff5252' : '#FFC107';
                }
            }
            trimHistory.push([stft, ltft]);
            if (trimHistory.length > 60) trimHistory.shift();
            var canvas = document.getElementById('trim-chart');
            if (!canvas || !canvas.getContext) return;
            var ctx = canvas.getContext('2d');
            var w = canvas.width, h = canvas.height;
            ctx.clearRect(0, 0, w, h);
            var mid = h / 2;
            ctx.strokeStyle = '#444';
            ctx.setLineDash([4, 4]);
            ctx.beginPath();
            ctx.moveTo(0, mid);
            ctx.lineTo(w, mid);
            ctx.stroke();
            ctx.setLineDash([]);
            var drawLine = function(idx, color) {
                if (trimHistory.length < 2) return;
                ctx.strokeStyle = color;
                ctx.lineWidth = 2;
                ctx.beginPath();
                for (var i = 0; i < trimHistory.length; i++) {
                    var x = i * (w / 59);
                    var v = Math.max(-25, Math.min(25, trimHistory[i][idx]));
                    var y = mid - (v / 25) * (mid - 4);
                    if (i === 0) ctx.moveTo(x, y);
                    else ctx.lineTo(x, y);
                }
                ctx.stroke();
            };
            drawLine(1, '#FFC107');
            drawLine(0, '#4fc3f7');
        }

        function sendCommand(cmd) {
            if (websocket && websocket.readyState === WebSocket.OPEN) {
                if (cmd === 'clear_dtc') {
                    if(!confirm("确定要向车辆发送清除故障码的指令吗？")) return;
                }
                websocket.send(JSON.stringify({ action: cmd }));
                if (cmd === 'read_dtc') {
                    document.getElementById('dtc-display').innerText = "正在请求车辆模块，请稍候...";
                }
            } else {
                alert("WebSocket 未连接");
            }
        }

        function togglePolling(cb) {
            if (websocket && websocket.readyState === WebSocket.OPEN) {
                websocket.send(JSON.stringify({ action: cb.checked ? 'enable_poll' : 'disable_poll' }));
            }
        }

        function toggleRawWs(cb) {
            sendCommand(cb.checked ? 'enable_raw_log' : 'disable_raw_log');
        }

        function toggleRecording(cb) {
            sendCommand(cb.checked ? 'enable_recording' : 'disable_recording');
        }

        function clearFlashLogs() {
            if (!confirm('确定清空 ESP32 内部的全部 J1850 循环日志吗？')) return;
            sendCommand('clear_flash_logs');
        }

        function clearLog() {
            document.getElementById('log').innerHTML = '';
            logData = [];
        }

        function saveLog() {
            if (logData.length === 0) {
                alert("没有日志可保存");
                return;
            }
            var blob = new Blob([logData.join('\n')], {type: "text/plain;charset=utf-8"});
            var a = document.createElement("a");
            var url = URL.createObjectURL(blob);
            a.href = url;
            a.download = "gl8_j1850_log_" + Date.now() + ".txt";
            document.body.appendChild(a);
            a.click();
            setTimeout(function() {
                document.body.removeChild(a);
                window.URL.revokeObjectURL(url);  
            }, 0); 
        }
        
        window.addEventListener('load', initWebSocket);
    </script>
</body>
</html>
)rawliteral";
