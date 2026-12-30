# 交接说明 · 2026-11-18

> 一句话：**采集引擎已换成 Tokdash，本仓库只做聚合与人民币折算；Mac mini 是主力机（约 86% 用量），代码主仓已建在 mini 上。**
> 下面这份文档是给「在 Mac mini 上继续」用的，读完你应该能直接跑起来。

---

## 1. 两台机器的角色

| 机器 | 角色 | 用量占比（今日实测） | 项目路径 |
| --- | --- | --- | --- |
| **Mac mini** | 主力开发机 / 看板运行时 | **约 86%** | `~/Developer/zectrix-note4-project` |
| MacBook Pro | 次要机 / 开发机 | 约 14% | `~/Developer/zectrix-note4-project` |

代码主仓（裸仓库）在两个机器都能访问：`ssh://macmini~/Developer/zectrix-note4-project.git`

```bash
# 在任意一台机器上
git remote -v
# origin  ssh://macmini~/Developer/zectrix-note4-project.git
```

MacBook 上 `/Volumes/Developer` 是 mini 的 SMB 挂载——**不要在它上面跑 git 或 node**，会碰到文件锁和性能问题，只在需要拷文件时用。

---

## 2. 现在的架构

```
每台机器：Tokdash（只读本地日志）→ HTTP :55423
                ↓
usage-hub 聚合（本仓库）：读 nodes.json → 求和 → snapshot.json
                ↓
终端看板 / 墨水屏 / bridge-service
```

- `usage-hub/src/tokdash.js` —— 节点读取 + 归一化 + 多机合并
- `usage-hub/nodes.json` —— 节点表（含 `multiHostSince`，用于在面板上标注「合并自哪天」）
- `usage-hub/src/render-ascii.js` —— 终端看板（校验口径用，不是最终版式）
- `usage-hub/src/sources/*` + `stats.js` + `db.js` —— **旧引擎，保留作对账**，`--engine sqlite` 才走它

为什么换引擎：Tokdash（MIT，本地优先）原生覆盖 Codex / OpenCode / **WorkBuddy** / DeepSeek Harness，
自带订阅配额窗口、小时分布、热力图，且支持多机合并。实测它的 WorkBuddy token 数与本仓库自研解析器
**逐字节一致**（614,426,946），说明我们踩过的去重坑它已经解过。

---

## 3. 已部署 / 未部署

| 项 | 状态 |
| --- | --- |
| 代码主仓（mini 上的裸仓库） | ✅ 已建，`main` 已推送 |
| mini 上的克隆 | ✅ `~/Developer/zectrix-note4-project` |
| MacBook 本地 Tokdash :55423（launchd） | ✅ 已验证（本机 35 天 7.9 亿 token） |
| mini 上的 Tokdash 常驻（tailnet IP） | ✅ 已装，双机合并已验证 |
| `stats` 双机合并 | ✅ 2026-11-18 实测：今日 1.35 亿，mini 占 94.4% |
| 快照定时生成（launchd，每 5 分钟） | ✅ 已装（`deploy/install-snapshot-job.sh`），写 `~/.cache/zectrix-usage-hub/snapshot.json` |
| 网页看板（`npm run ui`） | ✅ 只读页面，默认绑回环，可切 tailnet |
| 墨水屏渲染 / bridge-service | ❌ 未开始（在 `firmware/`） |

---

## 4. 在 Mac mini 上继续

### 4.1 已经把 Tokdash 装成常驻服务（已完成）

两台机器都已注册 **launchd 用户代理**，开机自启、崩了自动拉起：

| 机器 | 监听地址 | 说明 |
| --- | --- | --- |
| Mac mini | `100.64.0.3:55423`（tailnet IP） | 只有 tailnet 内设备可达 |
| MacBook Pro | `127.0.0.1:55423`（loopback） | 只本机可达 |

```bash
# 状态 / 重启 / 卸载（两台机器命令相同）
launchctl print gui/$(id -u)/local.tokdash
launchctl kickstart -k gui/$(id -u)/local.tokdash
~/.local/bin/tokdash uninstall

# 体检
~/.local/bin/tokdash doctor
```

**为什么 mini 是直接绑 tailnet IP，而不是官方推荐的 `tailscale serve`：**
`tailscale serve --https=443` 在本环境里 TCP 能通但 TLS 握手被 reset（证书已正常签发），
所以改成直接绑 `100.64.0.3`。代价是没有 HTTPS 和路径前缀，收益是和 SSH 走同一条已验证的路径。

> ⚠️ Tokdash 的 HTTP API **没有鉴权**，谁连上谁就能读全部用量、会话名与项目路径。
> 绑定在 tailnet IP 上意味着 tailnet 内任何设备都可读。**不要改成 `0.0.0.0`。**
> 想加一层，可以改用 `ssh -L 55423:127.0.0.1:55423 macmini` 隧道（唯一保留写能力的方案）。

### 4.2 验证双机合并（已通过）

```bash
cd ~/Developer/zectrix-note4-project/usage-hub
node src/cli.js stats            # 或 npm run board
node src/cli.js stats --verbose  # 额外打印分机明细
```

2026-11-18 15:00 实测：

```
今日总量 1.35 亿        等量API价 ¥203.69
近7天 8.87 亿           本月累计 29.93 亿
分机占比 MacBook Pro 5.6% · Mac mini 94.4%（合并自 2026-11-18）
```

交叉验证：mini 的 OpenCode 今日 token 用 `sqlite3 --readonly` 直查为 121,682,030，
Tokdash 报 121,813,520，差 0.1%（两次查询之间的新增消息），口径一致。

### 4.3 环境提醒

- **`nodes.json` 里必须写 tailnet 绝对 IP，不能写 `127.0.0.1`**。
  写 loopback 的话，在另一台机器上执行 `stats` 会指向它自己（第一次在 mini 上跑就踩到了，表现为「MacBook 不可达」）。
- 两台机器的 Tokdash 都绑在自己的 tailnet IP 上（MacBook `100.64.0.2`、mini `100.64.0.3`），
  所以 `stats` 在任一台上执行结果一致。
- mini 的 `node` 由 **fnm** 管理，只在登录 shell 有 PATH。写 launchd 定时任务时必须用绝对路径或 `fnm exec`。

---

## 5. 待办（按优先级）

1. ~~mini 上 Tokdash 常驻~~（已完成，见 §4.1）。
2. ~~快照定时生成~~（已完成，见 §5）。
3. ~~配额接口连累整机数据~~（已修：配额失败只影响窗口那一段，落 `quotaErrors`）。
4. **修旧引擎价目表不生效的错觉**：`pricing.json` 在 Tokdash 引擎里只剩 `fx` 有用，
   模型单价由 Tokdash 自己的价格库决定；`claude.*opus` 那几条只对 `--engine sqlite` 有效。
5. **订阅窗口**：WorkBuddy / OpenCode 的 Go 订阅需要账号接口（Go 订阅本机未使用）；Tokdash 已内置 provider，默认关联网采集。
6. **未定价模型**：`kimi-k3-1`（约 490 万 token/月）按 0 元计入，快照里已点名告警。
7. **bridge-service 迁到 mini**：ESP32 的 WS 网关必须跑在常开的机器上。
8. **墨水屏渲染**：直接消费 `snapshot.json`，注意墨水屏字宽，不要复用终端版式。
   `web/index.html` 可以当版式参考（热力图已按星期对齐，终端版没有）。

---

## 6. 口径速查（别重复踩）

```text
input       输入（含缓存写入，Tokdash 口径）
output      输出（含 reasoning）
cache_read  缓存读取
total       input + output + cache_read   ← 缓存读取计入总量，单独成列
```

- **不要再用 `total - in - out - cache - reasoning` 反推 cacheWrite**：Tokdash 的 `tokens_in`
  已经把缓存写入吸收进去，反推恒为 0。实测 `tokens_in 516.1 万 ≈ input 173 万 + cache write 349 万`。

- **「等量API价」是估算**：订阅制工具本身不按 token 计费，金额只是「如果按 API 价买」。
- **中转站按人民币直接计价时，必须配 `currencyRules`**：4sapi 把官方 $4/$20/$0.2/$5 直接当
  ¥4/¥20/¥0.2/¥5 收，等于汇率 1:1。不配的话金额会虚高 7.2 倍（实测今天 opus 从 ¥194 降到 ¥27）。
- **分时价模型配 `localRules`**：百炼 DeepSeek 闲时（22:00–08:00）¥1/¥4/¥0.02，忙时 ¥2/¥8/¥0.04。
  聚合层为此改成**按天拉小时明细**再逐小时计价（35 个请求/机，约 3 秒），命中规则的模型不再用 Tokdash 价。
- **token 量 ≠ 钱**：实测 11-04 单日 ¥210，而 11-06 5,132 万 token 只因换了 DeepSeek 只要 ¥11。
- **Tokdash 的两处坑**：
  1. `by_tool` 不暴露 cacheWrite，用 `total - in - out - cache - reasoning` 反推（恒等式）。
  2. `/api/usage` 超过 31 天会退化成**月**粒度，35 天热力图必须按 31 天切段取（`date_from`/`date_to`）。
- **历史会断层**：`multiHostSince = 2026-11-18`，此前的曲线只有 MacBook 数据。面板已标注，别当成用量暴涨。
- **`nodes.json` 用 tailnet 绝对 IP**：写 `127.0.0.1` 会让「在另一台机器上执行」退回单机视图。
