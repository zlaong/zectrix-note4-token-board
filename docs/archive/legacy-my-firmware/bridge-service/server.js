/**
 * ZECTRIX 桥接服务
 *
 * 职责：
 *  1. WebSocket 服务端，接收 ESP32 设备的连接、音频流、控制指令
 *  2. 调用火山引擎 ASR 做语音转写
 *  3. 调用 OpenCode V2 HTTP API（创建会话 / 投递 prompt / SSE 事件流）
 *     注意：V2 的 HTTP 路由统一带 /api 前缀，且服务端强制鉴权（HTTP Basic）
 *  4. 订阅拓竹打印机 MQTT 状态并按需推送给设备
 *
 * 运行环境：远程开发机（和 OpenCode、MQTT broker 同机，走 localhost 调用）
 * 设备侧通过 Tailscale 虚拟局域网访问本服务（见 ../NETWORK_DECISION.md）
 */

require('dotenv').config();

const WebSocket = require('ws');
const mqtt = require('mqtt');

// ==================== 配置 ====================
const WS_PORT = process.env.WS_PORT || 3000;
const DEVICE_TOKEN = process.env.DEVICE_TOKEN || 'your-secret-token-here';
const OPENCODE_API_URL = process.env.OPENCODE_API_URL || 'http://localhost:4096';
// V2 服务端启动时会生成/读取口令，客户端以 HTTP Basic 方式携带（用户名固定为 opencode）
const OPENCODE_PASSWORD = process.env.OPENCODE_PASSWORD || '';
// 会话默认使用的模型与工作目录（目录缺省时由 OpenCode 服务端自身的 cwd 决定）
const OPENCODE_MODEL = {
  providerID: process.env.OPENCODE_PROVIDER_ID || '4sapi',
  id: process.env.OPENCODE_MODEL_ID || 'claude-sonnet-5',
};
const OPENCODE_DIRECTORY = process.env.OPENCODE_DIRECTORY || '';
// 单次语音提问的等待上限，避免事件丢失时永久挂起
const OPENCODE_TIMEOUT_MS = Number(process.env.OPENCODE_TIMEOUT_MS || 120000);
const MQTT_BROKER_URL = process.env.MQTT_BROKER_URL || 'mqtt://localhost:1883';
const MQTT_DEVICE_SERIAL = process.env.MQTT_DEVICE_SERIAL || '';

// ==================== 日志工具 ====================
function log(level, msg, ...args) {
  const ts = new Date().toISOString();
  console.log(`[${ts}] [${level.toUpperCase()}] ${msg}`, ...args);
}

// ==================== 拓竹打印机状态缓存 ====================
// TODO: 根据实际的拓竹 MQTT 消息格式调整字段名
let printerStatus = {
  connected: false,
  progress: 0,       // mc_percent
  nozzle_temp: 0,     // nozzle_temper
  bed_temp: 0,        // bed_temper
  stage: 'idle',      // gcode_state
};

function initMqttClient() {
  if (!MQTT_DEVICE_SERIAL) {
    log('warn', '未配置 MQTT_DEVICE_SERIAL，跳过拓竹打印机连接');
    return null;
  }

  const client = mqtt.connect(MQTT_BROKER_URL);

  client.on('connect', () => {
    log('info', 'MQTT 已连接:', MQTT_BROKER_URL);
    const topic = `device/${MQTT_DEVICE_SERIAL}/report`;
    client.subscribe(topic, (err) => {
      if (err) log('error', 'MQTT 订阅失败:', err.message);
      else log('info', '已订阅:', topic);
    });
    printerStatus.connected = true;
  });

  client.on('message', (topic, message) => {
    try {
      const data = JSON.parse(message.toString());
      // TODO: 拓竹的实际消息结构需要根据官方文档/实测调整，
      // 这里按常见字段名占位
      const print = data.print || data;
      if (print.mc_percent !== undefined) printerStatus.progress = print.mc_percent;
      if (print.nozzle_temper !== undefined) printerStatus.nozzle_temp = print.nozzle_temper;
      if (print.bed_temper !== undefined) printerStatus.bed_temp = print.bed_temper;
      if (print.gcode_state !== undefined) printerStatus.stage = print.gcode_state;
    } catch (e) {
      log('error', 'MQTT 消息解析失败:', e.message);
    }
  });

  client.on('error', (err) => {
    log('error', 'MQTT 连接错误:', err.message);
    printerStatus.connected = false;
  });

  return client;
}

// ==================== OpenCode 对接（V2 HTTP API）====================
/** V2 服务端鉴权：HTTP Basic，用户名固定 opencode，密码来自 OPENCODE_PASSWORD */
function opencodeAuth() {
  return { Authorization: 'Basic ' + Buffer.from(`opencode:${OPENCODE_PASSWORD}`).toString('base64') };
}

/**
 * 创建 OpenCode 会话（V2: POST /api/session）
 * @returns {Promise<string>} session id
 */
async function createOpenCodeSession() {
  const body = { title: 'ZECTRIX 语音会话', model: OPENCODE_MODEL };
  if (OPENCODE_DIRECTORY) body.location = { directory: OPENCODE_DIRECTORY };

  const res = await fetch(`${OPENCODE_API_URL}/api/session`, {
    method: 'POST',
    headers: { 'Content-Type': 'application/json', ...opencodeAuth() },
    body: JSON.stringify(body),
  });
  if (!res.ok) throw new Error(`创建会话失败: ${res.status} ${await res.text()}`);
  const { data } = await res.json();
  return data.id;
}

/**
 * 发送 prompt 到 OpenCode，并通过回调流式返回结果（V2）
 *
 * 与 V1 的差异（迁移要点）：
 *  - 投递：POST /api/session/{id}/prompt，body 为 { text }（V1 是 /prompt_async + { prompt }）
 *  - 事件：GET /api/event 是**全局流**，不再接受 session_id 参数，必须按 data.sessionID 自行过滤
 *  - 事件名：文本增量是 session.text.delta（字段 data.delta）；
 *            回合结束是 session.execution.succeeded / session.execution.failed
 *            （V1 是 turn.completed + payload.text）
 *  - 顺序：先订阅事件流再投递 prompt，避免丢掉开头的事件
 *
 * @param {string} sessionId
 * @param {string} prompt 用户的转写文本
 * @param {(text: string) => void} onPartial 收到部分结果时回调
 * @param {() => void} onDone 完成时回调
 * @param {(err: Error) => void} [onError] 回合失败/超时时回调（缺省则退化为 onDone）
 */
async function sendPromptAndStream(sessionId, prompt, onPartial, onDone, onError) {
  // 1. 先订阅 SSE 事件流
  const res = await fetch(`${OPENCODE_API_URL}/api/event`, {
    headers: { Accept: 'text/event-stream', ...opencodeAuth() },
  });
  if (!res.ok) throw new Error(`订阅事件流失败: ${res.status}`);

  // 2. 投递 prompt（服务端入队后立即返回，结果通过事件流推送）
  const sent = await fetch(`${OPENCODE_API_URL}/api/session/${sessionId}/prompt`, {
    method: 'POST',
    headers: { 'Content-Type': 'application/json', ...opencodeAuth() },
    body: JSON.stringify({ text: prompt }),
  });
  if (!sent.ok) throw new Error(`发送 prompt 失败: ${sent.status} ${await sent.text()}`);

  const reader = res.body.getReader();
  const decoder = new TextDecoder();
  let buffer = '';
  let settled = false;
  let guard = null;

  // 收尾只允许发生一次：无论是正常结束、失败还是超时
  const settle = (err) => {
    if (settled) return;
    settled = true;
    if (guard) clearTimeout(guard);
    reader.cancel().catch(() => {});
    if (err) {
      log('error', 'OpenCode 回合失败:', err.message);
      if (onError) onError(err);
      else onDone();
    } else {
      onDone();
    }
  };
  guard = setTimeout(() => settle(new Error('等待 OpenCode 响应超时')), OPENCODE_TIMEOUT_MS);

  try {
    while (!settled) {
      const { done, value } = await reader.read();
      if (done) break;
      buffer += decoder.decode(value, { stream: true });

      const frames = buffer.split('\n\n');
      buffer = frames.pop(); // 保留未完整的最后一段

      for (const frame of frames) {
        if (!frame.trim() || frame.startsWith(':')) continue; // 心跳注释
        const dataLine = frame.split('\n').find((l) => l.startsWith('data:'));
        if (!dataLine) continue;

        let evt;
        try {
          evt = JSON.parse(dataLine.slice(5).trim());
        } catch (e) {
          log('error', 'SSE 事件解析失败:', e.message);
          continue;
        }

        const data = evt.data || {};
        if (data.sessionID !== sessionId) continue; // 全局流：只处理本会话的事件

        if (evt.type === 'session.text.delta') {
          if (data.delta) onPartial(data.delta);
        } else if (evt.type === 'session.execution.succeeded') {
          settle();
          return;
        } else if (evt.type === 'session.execution.failed') {
          settle(new Error(data.error || '回合执行失败'));
          return;
        }
      }
    }
  } catch (e) {
    if (e.name !== 'AbortError') settle(e);
  } finally {
    if (guard) clearTimeout(guard);
  }

  settle();
}

// ==================== 火山 ASR 对接 ====================
/**
 * 调用火山引擎 ASR 做语音转写
 * TODO: 复用 chat_ui 项目中已经验证过的火山 ASR WebSocket 调用逻辑，
 * 这里先放一个占位实现
 * @param {Buffer} audioBuffer PCM16 16kHz 单声道音频数据
 * @returns {Promise<string>} 转写文本
 */
async function callVolcASR(audioBuffer) {
  log('warn', 'callVolcASR 尚未实现，返回占位文本。音频长度:', audioBuffer.length);
  // TODO: 接入火山 ASR WebSocket API
  return '[ASR 占位] 请在此接入火山引擎语音识别';
}

// ==================== WebSocket 服务端 ====================
function startWebSocketServer() {
  const wss = new WebSocket.Server({ host: '0.0.0.0', port: WS_PORT });

  log('info', `WebSocket 服务已启动，监听端口 ${WS_PORT}`);

  wss.on('connection', (ws, req) => {
    log('info', '设备已连接:', req.socket.remoteAddress);

    let authenticated = false;
    let audioChunks = [];
    let sessionId = null;

    // 心跳保活
    let isAlive = true;
    ws.on('pong', () => {
      isAlive = true;
    });
    const heartbeat = setInterval(() => {
      if (!isAlive) {
        log('warn', '设备心跳超时，断开连接');
        ws.terminate();
        clearInterval(heartbeat);
        return;
      }
      isAlive = false;
      ws.ping();
    }, 30000);

    ws.on('message', async (raw, isBinary) => {
      // 二进制帧：音频数据块
      if (isBinary) {
        if (!authenticated) return;
        audioChunks.push(raw);
        return;
      }

      // 文本帧：JSON 控制消息
      let msg;
      try {
        msg = JSON.parse(raw.toString());
      } catch (e) {
        log('error', '消息解析失败:', e.message);
        return;
      }

      switch (msg.type) {
        case 'hello': {
          if (msg.token !== DEVICE_TOKEN) {
            log('warn', '鉴权失败，关闭连接:', msg.device_id);
            ws.close(4001, 'Unauthorized');
            return;
          }
          authenticated = true;
          log('info', '设备鉴权成功:', msg.device_id);
          ws.send(JSON.stringify({ type: 'hello_ack' }));
          break;
        }

        case 'ptt_start': {
          if (!authenticated) return;
          audioChunks = [];
          ws.send(JSON.stringify({ type: 'status', message: 'Recording...' }));
          break;
        }

        case 'ptt_stop': {
          if (!authenticated) return;
          const audioBuffer = Buffer.concat(audioChunks);
          log('info', `录音结束，音频大小: ${audioBuffer.length} 字节`);

          ws.send(JSON.stringify({ type: 'status', message: 'Transcribing...' }));
          const transcript = await callVolcASR(audioBuffer);
          ws.send(JSON.stringify({ type: 'transcript_final', text: transcript }));

          ws.send(JSON.stringify({ type: 'status', message: 'Thinking...' }));
          try {
            if (!sessionId) {
              sessionId = await createOpenCodeSession();
              log('info', '创建 OpenCode 会话:', sessionId);
            }

            await sendPromptAndStream(
              sessionId,
              transcript,
              (text) => {
                ws.send(JSON.stringify({ type: 'assistant_response', text }));
              },
              () => {
                ws.send(JSON.stringify({ type: 'status', message: 'Done' }));
              },
              (err) => {
                ws.send(JSON.stringify({ type: 'status', message: 'Error: ' + err.message }));
              }
            );
          } catch (e) {
            log('error', 'OpenCode 调用失败:', e.message);
            ws.send(JSON.stringify({ type: 'status', message: 'Error: ' + e.message }));
          }
          break;
        }

        case 'get_printer_status': {
          if (!authenticated) return;
          ws.send(JSON.stringify({ type: 'printer_status', ...printerStatus }));
          break;
        }

        default:
          log('warn', '未知消息类型:', msg.type);
      }
    });

    ws.on('close', () => {
      log('info', '设备已断开连接');
      clearInterval(heartbeat);
    });

    ws.on('error', (err) => {
      log('error', 'WebSocket 错误:', err.message);
    });
  });

  return wss;
}

// ==================== 主入口 ====================
function main() {
  log('info', '=== ZECTRIX 桥接服务启动 ===');
  log('info', 'OpenCode API:', OPENCODE_API_URL);
  log('info', 'MQTT Broker:', MQTT_BROKER_URL);

  initMqttClient();
  startWebSocketServer();
}

main();
