# ZECTRIX 桥接服务

WebSocket 桥接服务，连接 ESP32 设备、OpenCode 和拓竹打印机。

## 功能

- WebSocket 服务端（接收 ESP32 设备连接）
- 火山引擎 ASR 语音转写
- OpenCode V2 HTTP API 调用（`/api/session`, `/api/session/{id}/prompt`, `/api/event` SSE）
- 拓竹打印机 MQTT 订阅与状态推送
- 设备鉴权与心跳保活

## 安装

```bash
npm install
cp .env.example .env
# 编辑 .env 填写配置
```

## 运行

```bash
# 开发模式（自动重启）
npm run dev

# 生产模式
npm start

# 或使用 pm2 常驻
pm2 start server.js --name zectrix-bridge
pm2 save
pm2 startup
```

## 部署到远程开发机

```bash
# 1. 在远程开发机上克隆或 rsync 这个目录
rsync -avz bridge-service/ your-dev-machine:/path/to/bridge-service/

# 2. SSH 到远程机器
ssh your-dev-machine

# 3. 安装依赖
cd /path/to/bridge-service
npm install

# 4. 配置 .env 文件

# 5. 确保 OpenCode 已启动（必须是 v2，HTTP 路由带 /api 前缀）
#    口令要和 .env 里的 OPENCODE_PASSWORD 一致
OPENCODE_PASSWORD=<与 .env 相同的值> opencode serve --port 4096 &

# 6. 启动桥接服务
pm2 start server.js --name zectrix-bridge
```

## 与 OpenCode V2 对接（2026-10 迁移）

本服务已从 OpenCode **V1** HTTP API 迁移到 **V2**：

| 用途 | V1 | V2 |
| --- | --- | --- |
| 建会话 | `POST /session` | `POST /api/session`（body 带 `model`） |
| 投递提问 | `POST /session/{id}/prompt_async` `{prompt}` | `POST /api/session/{id}/prompt` `{text}` |
| 事件流 | `GET /event?session_id=` | `GET /api/event`（**全局流**，需按 `data.sessionID` 过滤） |
| 文本增量 | `payload.text` | `session.text.delta` → `data.delta` |
| 回合结束 | `turn.completed` | `session.execution.succeeded` / `.failed` |
| 鉴权 | 无 | HTTP Basic（用户名固定 `opencode`，密码取 `OPENCODE_PASSWORD`） |

启动 OpenCode 时必须带口令，且与 `.env` 一致：

```bash
OPENCODE_PASSWORD=<与 .env 相同的值> opencode serve --port 4096 &
```

### 已知限制

- **4sapi 中继偶发「回合中途挂起」**：上游流中断后不再产生 `session.execution.succeeded`，
  会话会一直停留在 running（实测可超过 25 分钟）。此时本服务只能在 `OPENCODE_TIMEOUT_MS`
  （默认 120s）后向设备回报 `Error: 等待 OpenCode 响应超时`。需要更强容忍度就调大该变量。
- **本服务没有审批交互**：如果某个工具调用需要用户确认（permission / form），
  回合同样不会收到完成事件。若后续要跑会用到需确认工具的任务，需要先给会话配置放行规则。

## 协议

见 `../ROADMAP.md` 第一阶段第 6 节。
