# ASR 语音识别接入指南

> 本文档汇总 daka_ai 项目中所有 ASR 接入方式，供其他项目参考。  
> 最后更新：2026-10-10

---

## 目录

1. [接入方式总览](#接入方式总览)
2. [火山引擎 ASR V3 (SAUC) - 流式识别](#火山引擎-asr-v3-sauc---流式识别)
3. [火山引擎 ASR V3 (AUC Flash) - 一次性识别](#火山引擎-asr-v3-auc-flash---一次性识别)
4. [火山引擎 ASR V2 - 一句话识别](#火山引擎-asr-v2---一句话识别)
5. [阿里云百炼 (DashScope) - 实时识别](#阿里云百炼-dashscope---实时识别)
6. [热词管理](#热词管理)
7. [并发控制](#并发控制)
8. [前端 Web 采集规范](#前端-web-采集规范)
9. [调试与排查](#调试与排查)

---

## 接入方式总览

| 方案 | 引擎 | 协议 | 特性 | 适用场景 | WebSocket 路径 |
|------|------|------|------|----------|---------------|
| **SAUC V3 流式** | 火山引擎 | WebSocket | 边发边收、有中间结果、支持长音频 | 实时交互、需要中间结果 | `/ws/asr` |
| **AUC Flash 极速版** | 火山引擎 | WebSocket → HTTP | 一次性提交、无中间结果、准确率高 | 短语音(<60s)、追求准确率 | `/ws/asr/oneshot` |
| **ASR V2 一句话** | 火山引擎 | WebSocket (旧协议) | 单句识别、旧版协议 | 遗留兼容 | `/ws/asr/vs` |
| **百炼实时识别** | 阿里云 DashScope | WebSocket | fun-asr-realtime 模型 | 大语文模块专用 | `/ws/asr/v1` |

**推荐选择逻辑**：
- **追求实时中间结果**（用户边说边看到文字）→ SAUC V3 流式
- **追求准确率，可以接受 1-3s 端到端延迟**（短语音场景）→ AUC Flash 极速版
- **需要接入阿里云生态**（或已有百炼 API Key）→ 百炼实时识别

---

## 火山引擎 ASR V3 (SAUC) - 流式识别

### 1. 协议架构

**WebSocket 路径**: `wss://<host>/ws/asr`

**客户端 → 服务端消息**：

```typescript
// 1. 初始化会话
{
  "type": "asr_start",
  "format": "pcm",                    // 音频格式: pcm | wav
  "sample_rate": 16000,               // 采样率
  "segment_duration_ms": 200,         // 发包间隔(ms)，建议 200
  "session_id": "user_12345",         // 可选：业务会话标识
  "child_id": "question_001",         // 可选：子会话标识(如题目ID)
  
  // 热词/上下文注入（三选一）
  "context_type": "hotwords",         // 选项1: 客户端直传热词
  "context_data": [                   // 热词数组
    "张三",                            // 简写
    {"word": "李四", "weight": 5}     // 完整格式(weight 1-10)
  ],
  
  // 或
  "context_type": "dialog_ctx",       // 选项2: 对话/视觉上下文
  "context_data": [
    {"text": "上一轮对话内容"},
    {"image_url": "https://..."}
  ],
  
  // 或不传 context_type                // 选项3: 使用后端 hotwords.json
  
  // 可选：透传给火山 request 层的开关
  "request_overrides": {
    "enable_itn": true,               // 反向文本规范化(如"一百二十三" → "123")
    "enable_punc": true,              // 标点符号
    "enable_ddc": false,              // 数字顺滑(儿童口算场景建议关闭)
    "show_utterances": true,          // 返回分句信息
    "end_window_size": 1500           // 断句窗口(ms)，儿童场景建议 1500
  }
}

// 2. 发送音频片段
{
  "type": "asr_audio",
  "content": "<base64 PCM>",          // PCM 16bit/16k/mono，base64 编码
  "is_last": false                    // 最后一帧标记为 true
}

// 3. 结束会话（客户端松手）
{
  "type": "asr_end"
}

// 4. 强制停止（中途取消）
{
  "type": "stop"
}
```

**服务端 → 客户端消息**：

```typescript
// 1. 初始化成功
{
  "type": "asr_ready",
  "engine": "sauc_v3",
  "context_source": "client_hotwords(5)" | "file_hotwords(120)" | "none"
}

// 2. 服务繁忙排队中
{
  "type": "asr_waiting",
  "msg": "ASR 服务繁忙，正在排队中…当前 3/10",
  "current": 3,
  "max": 10,
  "queue_timeout": 60
}

// 3. 获得通道（排队后）
{
  "type": "asr_slot_acquired",
  "msg": "已分配 ASR 通道，等待 2.3s",
  "waited": 2.3,
  "current": 3,
  "max": 10
}

// 4. 中间识别结果（流式推送）
{
  "type": "asr_partial",
  "text": "三乘四等于",
  "utterances": [
    {
      "text": "三乘四等于",
      "start_time": 120,      // ms
      "end_time": 1450,
      "definite": false       // false=临时结果
    }
  ],
  "payload": {...}            // 火山原始响应
}

// 5. 最终识别结果
{
  "type": "asr_final",
  "text": "三乘四等于十二",
  "utterances": [
    {
      "text": "三乘四等于十二",
      "start_time": 120,
      "end_time": 2340,
      "definite": true
    }
  ],
  "payload": {...}
}

// 6. 会话结束
{
  "type": "asr_session_end"
}

// 7. 错误
{
  "type": "asr_error",
  "code": "concurrency_limit" | "asr_failed" | ...,
  "msg": "错误描述",
  "current": 10,              // 当前并发数（并发错误时）
  "max": 10                   // 最大并发数
}
```

### 2. 环境变量配置

```bash
# 火山 SAUC V3 WebSocket 地址（默认走双向流式优化版）
HUOSHAN_SAUC_URL=wss://openspeech.bytedance.com/api/v3/sauc/bigmodel_async

# 火山 SAUC Resource ID（必须和 URL 兼容）
# bigmodel_async 支持: volc.seedasr.sauc.duration | volc.bigasr.sauc.duration
# 默认 seedasr（并发更高），若账号只开通 bigasr 则改为 volc.bigasr.sauc.duration
HUOSHAN_SAUC_RESOURCE_ID=volc.seedasr.sauc.duration

# 火山 ASR V3 专用 key 池（JSON 数组，与 TTS 解耦）
# 每个 key 包含: app_key (控制台 App ID) + access_key
HUOSHAN_ASR_V3_KEYS=[{"app_key":"1478348476","access_key":"V0ljZFMha8jj-xxxx"}]

# 未配置 HUOSHAN_ASR_V3_KEYS 时会回退到 HUOSHAN_TTS_KEYS（向后兼容）
```

### 3. 后端代码示例

```python
# src/app/asr/router.py
from fastapi import APIRouter, WebSocket
from asr.sauc_client import AsyncSaucASRClient
from asr import concurrency as v3_conc

router = APIRouter()

@router.websocket("/ws/asr")
async def asr_v3_ws(ws: WebSocket):
    await ws.accept()
    asr_client = None
    slot = None
    
    try:
        while True:
            raw = await ws.receive_text()
            data = json.loads(raw)
            msg_type = data.get("type")
            
            if msg_type == "asr_start":
                # 1. 申请并发槽位
                slot = v3_conc.SaucSlot()
                acq = await slot.acquire(on_wait=lambda c,m,w: ...)
                if not acq["ok"]:
                    await ws.send_json({"type": "asr_error", "code": "concurrency_limit", ...})
                    continue
                
                # 2. 创建 ASR 客户端
                key_info = slot.key or {}
                asr_client = AsyncSaucASRClient(
                    ws,
                    app_key=key_info.get("app_id"),
                    access_key=key_info.get("access_key"),
                    sample_rate=data.get("sample_rate", 16000),
                    context_payload=...,       # 热词/上下文
                    request_overrides=...,     # 透传开关
                )
                
                # 3. 启动识别
                await asr_client.start()
                await ws.send_json({"type": "asr_ready", "engine": "sauc_v3"})
            
            elif msg_type == "asr_audio":
                audio_bytes = base64.b64decode(data.get("content", ""))
                is_last = data.get("is_last", False)
                await asr_client.send_audio(audio_bytes, is_last=is_last)
            
            elif msg_type == "asr_end":
                await asr_client.stop()
                await slot.release()
                
    except WebSocketDisconnect:
        ...
    finally:
        if asr_client: await asr_client.stop()
        if slot: await slot.release()
```

### 4. 前端代码示例

参考 `src/app/airag/static/asr_test.html`（完整可运行的测试页面）。

```javascript
const ws = new WebSocket("wss://your-server/ws/asr");

// 1. 初始化
ws.send(JSON.stringify({
  type: "asr_start",
  format: "pcm",
  sample_rate: 16000,
  context_type: "hotwords",
  context_data: ["张三", "李四"],
  request_overrides: {
    enable_itn: true,
    end_window_size: 1500
  }
}));

// 2. 发送音频（边录边发）
function sendAudioChunk(pcmBytes, isLast = false) {
  ws.send(JSON.stringify({
    type: "asr_audio",
    content: btoa(String.fromCharCode(...pcmBytes)),  // base64 编码
    is_last: isLast
  }));
}

// 3. 接收结果
ws.onmessage = (event) => {
  const data = JSON.parse(event.data);
  
  if (data.type === "asr_partial") {
    console.log("中间结果:", data.text);
  } else if (data.type === "asr_final") {
    console.log("最终结果:", data.text);
  } else if (data.type === "asr_session_end") {
    console.log("识别完成");
  }
};

// 4. 结束会话
ws.send(JSON.stringify({ type: "asr_end" }));
```

### 5. 关键特性

- **双向流式**：边发边收，无需等待全部音频上传完毕
- **长音频支持**：单连接可识别多句话、长时间录音
- **热词/上下文**：支持热词权重、对话历史、视觉上下文注入
- **断句控制**：`end_window_size` 调整静音断句窗口（儿童场景建议 1500ms）
- **数字顺滑**：`enable_ddc=false` 可关闭重复表达顺滑（口算场景必须关）
- **并发管理**：内置排队机制，超限时返回 `asr_waiting` 而不是直接拒绝

---

## 火山引擎 ASR V3 (AUC Flash) - 一次性识别

### 1. 协议架构

**WebSocket 路径**: `wss://<host>/ws/asr/oneshot`

**特点**：
- 客户端协议与 `/ws/asr` **完全一致**（无需改前端代码）
- 服务端把整段 PCM 缓存在内存，收到 `asr_end` 时一次性提交给火山 HTTP 极速版
- **只返回 `asr_final`，没有 `asr_partial` 中间结果**
- 准确率通常高于流式版（适合短语音 ≤60s）

### 2. 环境变量配置

```bash
# 复用 SAUC V3 的 key 池（X-Api-App-Key / X-Api-Access-Key 同源）
HUOSHAN_ASR_V3_KEYS=[{"app_key":"...","access_key":"..."}]
```

### 3. 后端实现

```python
# src/app/asr/router.py
from asr.auc_flash_client import AsyncAucFlashClient

@router.websocket("/ws/asr/oneshot")
async def asr_oneshot_ws(ws: WebSocket):
    await ws.accept()
    audio_buf = bytearray()  # 累积客户端发来的 PCM
    
    # ... 收到 asr_audio 时追加到 audio_buf ...
    
    # 收到 asr_end 时
    if msg_type == "asr_end":
        key_info = slot.key or {}
        client = AsyncAucFlashClient(
            app_key=key_info.get("app_id"),
            access_key=key_info.get("access_key"),
        )
        result = await client.recognize(
            bytes(audio_buf),
            sample_rate=16000,
            audio_format="pcm",
            context_payload=...,
            request_overrides=...,
        )
        await ws.send_json({
            "type": "asr_final",
            "text": result["text"],
            "utterances": result["utterances"]
        })
        await ws.send_json({"type": "asr_session_end"})
```

### 4. 限制与注意事项

| 项目 | 限制 |
|------|------|
| 单次音频长度 | ≤ 60s（官方限制） |
| 单次音频大小 | ≤ 100MB（官方限制），代码默认 30MB 防御 |
| 返回时机 | 端到端 1-3s（音频上传 + 识别 + 返回） |
| 中间结果 | **无**（只有最终 `asr_final`） |
| 音频格式 | 裸 PCM 会自动包 WAV header（服务端不认 `codec=raw`） |

---

## 火山引擎 ASR V2 - 一句话识别

### 1. 协议架构

**WebSocket 路径**: `wss://<host>/ws/asr/vs`

**特点**：
- 旧版二进制协议（自定义帧头 + gzip 压缩 + JSON payload）
- 单连接识别一句话（适合短语音场景）
- 已被 V3 替代，保留用于遗留兼容

### 2. 环境变量配置

```bash
HUOSHAN_APP_ID=your_app_id
HUOSHAN_ACCESS_KEY=your_access_key
HUOSHAN_ACCESS_TOKEN=your_access_token       # V2 用 Bearer token 鉴权
HUOSHAN_ASR_CLUSTER_ID=volcengine_input_common
```

### 3. 协议细节

```python
# 帧头结构（4 字节）
# +--------+--------+--------+--------+
# | Ver|Sz | Type|F | S|C    | Reserved
# +--------+--------+--------+--------+
# Ver=0001, Type: 0001=Full, 0010=Audio, 1001=Response, 1111=Error

# 热词注入方式（V2 特有）
request_block = {
    "context": json.dumps({"hotwords": [{"word":"张三","weight":3}]})
    # 注意: V2 把 hotwords 放 request.context 字符串里, 不是 request.hotwords
}
```

### 4. 迁移建议

**不建议新项目使用 V2**。如需迁移到 V3：

| V2 字段 | V3 对应 |
|---------|---------|
| `HUOSHAN_ACCESS_TOKEN` | 改用 `app_key` + `access_key`（无需 token） |
| `cluster_id` | 改用 `resource_id`（如 `volc.seedasr.sauc.duration`） |
| 热词 `request.context` | 改用 `request.corpus.context`（双层序列化） |
| 连接地址 | `wss://openspeech.bytedance.com/api/v2/asr` → `/api/v3/sauc/bigmodel_async` |

---

## 阿里云百炼 (DashScope) - 实时识别

### 1. 协议架构

**WebSocket 路径**: `wss://<host>/ws/asr/v1`

**特点**：
- 基于阿里云 DashScope SDK（`dashscope.audio.asr.Recognition`）
- 使用 `fun-asr-realtime` 模型
- 目前仅服务大语文模块（`aichinese`）

### 2. 环境变量配置

```bash
DASHSCOPE_API_KEY=sk-xxxxxxxxxxxxxxxxxxxx
```

### 3. 后端代码

```python
# src/app/aichinese/asr_router.py
import dashscope
from dashscope.audio.asr import Recognition, RecognitionCallback
from fastapi import APIRouter, WebSocket

router = APIRouter()
dashscope.api_key = Config_ENV.DASHSCOPE_API_KEY

class WSCallback(RecognitionCallback):
    def __init__(self, websocket: WebSocket, loop):
        self.ws = websocket
        self.loop = loop
    
    def on_event(self, result):
        sentence = result.get_sentence()
        if 'text' in sentence:
            text = sentence['text']
            # 通过事件循环推送到 WebSocket
            asyncio.run_coroutine_threadsafe(
                self.ws.send_text(text),
                self.loop
            )

@router.websocket("/ws/asr/v1")
async def websocket_asr(websocket: WebSocket):
    await websocket.accept()
    loop = asyncio.get_running_loop()
    callback = WSCallback(websocket, loop)
    
    recognition = Recognition(
        model='fun-asr-realtime',
        format='pcm',
        sample_rate=16000,
        callback=callback
    )
    recognition.start()
    
    try:
        while True:
            data = await websocket.receive_bytes()
            recognition.send_audio_frame(data)
    finally:
        recognition.stop()
```

### 4. 前端代码

```javascript
const ws = new WebSocket("wss://your-server/ws/asr/v1");

// 直接发送 PCM 裸字节（无需 JSON 包装）
ws.send(pcmBytes);

// 接收识别结果（纯文本）
ws.onmessage = (event) => {
  console.log("识别结果:", event.data);
};
```

### 5. 注意事项

- **协议简化**：前端直接发 PCM bytes，服务端返回纯文本（无 JSON 包装）
- **无并发控制**：未集成本项目的并发管理模块（`concurrency.py`）
- **无热词支持**：DashScope SDK 接口未暴露热词注入参数
- **归属待定**：目前在 `aichinese` 模块，若需通用化建议迁移到 `asr/` 目录

---

## 热词管理

### 1. 文件热词（后端维护）

**配置文件**: `src/app/asr/hotwords.json`

```json
[
  {"word": "大咖", "weight": 10},
  {"word": "张三", "weight": 5},
  {"word": "PreMath", "weight": 8}
]
```

**字段说明**：
- `word`: 热词（中英文均可，2-100 字符）
- `weight`: 权重 1-10（默认 5），数字越大越容易识别

**运维接口**：

```bash
# 查看当前热词表
GET /v1/asr/hotwords

# 改完 hotwords.json 后重新加载（无需重启服务）
POST /v1/asr/hotwords/reload
```

**生效逻辑**：
- 客户端 `asr_start` 不传 `context_type` 时自动使用文件热词
- 文件热词上限 500 条（`MAX_HOTWORDS`），超出部分会被截断
- 启动时自动加载，改动后需调用 `/reload` 接口

### 2. 客户端直传热词

```javascript
// 方式1: 简写（权重默认 5）
{
  "type": "asr_start",
  "context_type": "hotwords",
  "context_data": ["张三", "李四", "PreMath"]
}

// 方式2: 完整格式（自定义权重）
{
  "type": "asr_start",
  "context_type": "hotwords",
  "context_data": [
    {"word": "张三", "weight": 10},
    {"word": "李四", "weight": 3}
  ]
}
```

**优先级**：客户端直传热词 > 文件热词（传了 `context_type` 就不会读文件）

### 3. 对话/视觉上下文（高级用法）

```javascript
{
  "type": "asr_start",
  "context_type": "dialog_ctx",
  "context_data": [
    {"text": "用户上一句说：三加五等于多少"},
    {"text": "AI 回复：等于八"},
    {"image_url": "https://example.com/math_question.jpg"}
  ]
}
```

**限制**：
- 上下文总长 ≤ 800 tokens（火山官方限制）
- 最多 20 轮对话（建议客户端按时间或轮数截断）
- 图片 URL 必须公网可访问

---

## 并发控制

### 1. 架构设计

```
并发管理 (concurrency.py)
  ├─ Key 池轮询：从 HUOSHAN_ASR_V3_KEYS 按 round-robin 分配
  ├─ 槽位计数：每个 key 独立计数当前活跃连接数
  ├─ 排队机制：超限时进入等待队列（默认 60s 超时）
  └─ 自动释放：WebSocket 断开时自动 release
```

### 2. 环境变量

```bash
# ASR V3 最大并发数（全局）
ASR_V3_MAX_CONCURRENT=50

# 排队超时时间（秒）
QUEUE_WAIT_TIMEOUT=60
```

### 3. 运维接口

```bash
# 查询当前并发情况
GET /v1/asr/concurrency

# 响应示例
{
  "keys": [
    {
      "key_id": "key_0",
      "app_id": "1478348476",
      "access_key": "V0ljZF***",
      "active": 3,
      "max": 50
    }
  ],
  "total": 3,
  "max_total": 50,
  "remaining_total": 47
}
```

### 4. 排队体验优化

```javascript
ws.onmessage = (event) => {
  const data = JSON.parse(event.data);
  
  if (data.type === "asr_waiting") {
    // 显示排队提示："ASR 服务繁忙，正在排队中…当前 3/10"
    showToast(data.msg);
  } else if (data.type === "asr_slot_acquired") {
    // 获得通道："已分配 ASR 通道，等待 2.3s"
    console.log(`排队 ${data.waited}s 后获得通道`);
  }
};
```

---

## 前端 Web 采集规范

> 以下规范来自 `AGENTS.md` 中的 "Web 端 ASR 实现规范"，已被 PreMath 项目 2026-07 真机 A/B 测试验证。

### 1. 麦克风采集配置

```javascript
// ✅ 正确：只约束通道数 + 3A，不传 sampleRate
const stream = await navigator.mediaDevices.getUserMedia({
  audio: {
    channelCount: 1,
    echoCancellation: true,   // 3A 开关见下文
    noiseSuppression: true,
    autoGainControl: true,
  }
});

// ✅ 正确：AudioContext 显式指定 16kHz，让浏览器做高质量重采样
const audioContext = new AudioContext({ sampleRate: 16000 });
```

**❌ 常见错误**：

```javascript
// 错误1: 在 getUserMedia 传 sampleRate
getUserMedia({ audio: { sampleRate: 16000 } })
// 会导致安卓某些机型录音变调、变快或报错

// 错误2: 不指定 AudioContext sampleRate
const audioContext = new AudioContext();  // 采样率会退化到硬件原生 48k
```

**3A (AEC/NS/AGC) 决策历史**：

| 时期 | 配置 | 依据 |
|------|------|------|
| 2026-07 早 | 3A 全开 | 关闭 NS/AGC 追求"原始信号"，识别率反降 |
| 2026-07 后 | **3A 全关**（A/B 中） | 全开时低端安卓 WebView 卡顿，疑似 APM 开销过大；把降噪/增益交回服务端 ASR |

**当前建议**：3A 全关，若识别率明显退化再逐个开启排查。

### 2. 音频处理线程（必须 AudioWorklet）

```javascript
// ✅ 正确：用 AudioWorklet（独立音频线程）
const workletCode = `
  class ASRProcessor extends AudioWorkletProcessor {
    process(inputs, outputs, parameters) {
      const input = inputs[0];
      if (input.length > 0) {
        const channelData = input[0];  // Float32Array
        // 量化为 Int16 + 发送到主线程
        this.port.postMessage(int16Array.buffer, [int16Array.buffer]);
      }
      return true;
    }
  }
  registerProcessor('asr-processor', ASRProcessor);
`;
const blob = new Blob([workletCode], { type: 'application/javascript' });
const workletUrl = URL.createObjectURL(blob);
await audioContext.audioWorklet.addModule(workletUrl);

const workletNode = new AudioWorkletNode(audioContext, 'asr-processor');
workletNode.port.onmessage = (event) => {
  sendToWebSocket(event.data);  // Int16 PCM bytes
};
```

**❌ 不要只用 ScriptProcessorNode**（会和主线程 GC/渲染抢 CPU，导致断续电音）。  
保留 ScriptProcessorNode 作为兜底降级（老 WebView / CSP 阻断时）。

### 3. 发包规范

| 参数 | 值 | 说明 |
|------|-----|------|
| 包大小 | **200ms** (3200 samples @ 16k) | 火山推荐 100-200ms，双向流式场景 200ms 最佳 |
| 采样率 | 16000 Hz | 服务端协议固定 |
| 位深 | 16 bit | Int16 PCM |
| 声道 | 1 (mono) | 双声道浪费带宽 |
| 量化方式 | **对称乘 32767** | 不要用非对称 `s<0 ? s*0x8000 : s*0x7fff`（引入直流偏置） |

```javascript
// ✅ 正确量化
function float32ToInt16(float32Array) {
  const int16 = new Int16Array(float32Array.length);
  for (let i = 0; i < float32Array.length; i++) {
    const s = Math.max(-1, Math.min(1, float32Array[i]));
    int16[i] = s * 32767;  // 对称量化
  }
  return int16;
}
```

### 4. 用户体验层（必备）

#### 4.1 尾音延迟（松手后继续采集 1s）

```javascript
async function stopRecording() {
  isRecording = false;
  showStatus("识别中...");  // UI 已切状态
  
  // 延迟 1s 再真正停止，让硬件 buffer 吐完
  setTimeout(async () => {
    await asrProvider.stop();
  }, 1000);
}
```

#### 4.2 静音检测（1.8s 无声自动提示）

```javascript
const analyserNode = audioContext.createAnalyser();
analyserNode.fftSize = 2048;
const dataArray = new Uint8Array(analyserNode.fftSize);

let silentMs = 0;
const SILENT_THRESHOLD = -55;  // dBFS
const WARM_UP_MS = 400;        // 预热避免 pop 声误判
const TRIGGER_MS = 1800;       // 累积 1.8s 触发提示

setInterval(() => {
  if (!isRecording || Date.now() - recordStartTime < WARM_UP_MS) return;
  
  analyserNode.getByteTimeDomainData(dataArray);
  const rms = Math.sqrt(dataArray.reduce((sum, val) => 
    sum + Math.pow((val - 128) / 128, 2), 0) / dataArray.length
  );
  const db = 20 * Math.log10(rms);
  
  if (db < SILENT_THRESHOLD) {
    silentMs += 200;
    if (silentMs >= TRIGGER_MS) {
      showToast("没听清，请靠近手机重试");
      stopRecording();
      discardResult();
    }
  } else {
    silentMs = 0;
  }
}, 200);
```

#### 4.3 录音起始打断 TTS

```javascript
async function startRecording() {
  await stopAllTTS();  // 先停 TTS，避免 AEC 混入
  // ... 再启动麦克风
}
```

#### 4.4 单例 Provider + 预连接

```javascript
let globalProvider = null;

async function ensureProvider() {
  if (!globalProvider) {
    globalProvider = new ASRProvider();
    await globalProvider.connect();  // 预连接 WebSocket，不发 init
  }
  return globalProvider;
}

// 用户按下按钮时
const provider = await ensureProvider();
await provider.init({ context_type: "hotwords", context_data: [...] });
```

---

## 调试与排查

### 1. 音频落盘（排查"火山不返回结果"）

```bash
# 开启 debug 模式（默认已开启）
ASR_DEBUG_DUMP=1

# 音频保存路径
src/logs/YYYY-MM-DD/asr_debug/recv_<HHMMSS>_<millis>_<session>_<child>.wav

# 文件名包含 asr_start 传入的 session_id / child_id，便于按用户回溯
```

**查看日志**：

```bash
tail -f src/logs/daka_ai.log | grep "\[audio_dump\]"

# 示例输出
[audio_dump] 开始录音: recv_143052_2345_user123_q001.wav (rate=16000)
[audio_dump] 首块 PCM: 长度=6400 bytes, 采样点=3200, peak=1234, avg_abs=456 OK
[audio_dump] 客户端 PCM 已保存: recv_143052_2345_user123_q001.wav (大小 128000 bytes, 时长 4.00s)
```

### 2. 常见问题排查

| 现象 | 可能原因 | 排查方法 |
|------|----------|----------|
| 无中间结果、无 final | 火山未返回 | 1. 查看 audio_dump 文件是否空 / 几乎静音<br>2. 查看日志中 SAUC 错误码<br>3. 检查 app_key / access_key 是否有效 |
| 识别结果为空 | 静音 / 麦克风未授权 | 查看 `[audio_dump] 首块 PCM` 的 peak 值，<200 则几乎静音 |
| 返回错误码 11103 | 音频格式错误 | oneshot 模式裸 PCM 必须包 WAV header（代码已自动处理） |
| 返回错误码 1007 | 热词格式错误 | V2 用 `request.context` 字符串，V3 用 `request.corpus.context` |
| 并发超限 | key 池容量不足 | 查看 `/v1/asr/concurrency`，增加 key 或调大 `ASR_V3_MAX_CONCURRENT` |
| 卡顿 / 断续 | AudioWorklet 未生效 | 检查浏览器控制台 AudioWorklet 加载错误，降级到 ScriptProcessorNode 会卡 |

### 3. 性能监控

```python
# 日志中关键指标
logger.info(f"SAUC 配置帧 payload: {json.dumps(final_payload, ensure_ascii=False)}")
logger.info(f"SAUC 配置确认: {first.to_dict()}")
logger.info(f"SAUC 发送音频: seq={seq}, size={len(segment)}, is_last={is_last}")
logger.info(f"SAUC 识别结果: text='{text}', utterances={len(utterances)}")
```

**日志搜索命令**：

```bash
# 查看某个会话的完整流程
grep "reqid=abc-123" src/logs/daka_ai.log

# 查看热词注入情况
grep "context_payload=" src/logs/daka_ai.log | tail -20

# 查看并发槽位获取情况
grep "slot 获取" src/logs/daka_ai.log | tail -50
```

---

## 附录

### A. 目录结构

```
src/app/
├── asr/                          # 火山 ASR V3 (主力)
│   ├── router.py                 # WebSocket 路由 (/ws/asr, /ws/asr/oneshot)
│   ├── sauc_client.py            # SAUC V3 流式客户端
│   ├── auc_flash_client.py       # AUC Flash 极速版客户端
│   ├── protocol.py               # V3 二进制协议编解码
│   ├── concurrency.py            # 并发管理 + key 池轮询
│   ├── hotwords_loader.py        # 热词加载器
│   ├── hotwords.json             # 热词配置文件
│   └── schemas.py                # Pydantic 消息定义
│
├── dka_asr/                      # 火山 ASR V2 (遗留)
│   ├── asr_router.py             # WebSocket 路由 (/ws/asr/vs)
│   ├── huoshan_asr_async.py      # V2 客户端（旧协议）
│   ├── concurrency.py            # V2 并发管理（独立）
│   └── hotwords_loader.py        # V2 热词加载器（独立）
│
├── aichinese/                    # 大语文模块
│   └── asr_router.py             # 百炼 ASR (/ws/asr/v1)
│
└── airag/static/
    ├── asr_test.html             # SAUC V3 流式测试页
    └── asr_oneshot_test.html     # AUC Flash 极速版测试页
```

### B. 依赖版本

```txt
# requirements.txt
aiohttp>=3.9.0        # SAUC V3 WebSocket 客户端
websockets>=12.0      # V2 WebSocket 客户端
dashscope>=1.14.0     # 阿里云百炼 SDK
fastapi>=0.109.0
```

### C. 参考文档

- [火山引擎语音技术-ASR](https://www.volcengine.com/docs/6561/79817)
- [火山 SAUC V3 API](https://www.volcengine.com/docs/6561/1221836)
- [火山 AUC 录音文件识别](https://www.volcengine.com/docs/6561/1214994)
- [阿里云百炼 ASR](https://help.aliyun.com/zh/model-studio/developer-reference/asr-quick-start)
- [Web Audio API](https://developer.mozilla.org/en-US/docs/Web/API/Web_Audio_API)

---

**文档维护**：技术架构组  
**更新记录**：
- 2026-10-10: 初版，汇总 daka_ai 项目所有 ASR 接入方式
