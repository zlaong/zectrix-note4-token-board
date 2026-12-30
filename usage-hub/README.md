# usage-hub — 墨水屏数据出口

> 2026-11-25 起，**采集与聚合已迁移到 [`tools/token-hub`](../../tools/token-hub)**。
> 本目录只保留设备侧的三件事：渲染设备包、蓝牙推送、推送云端服务器。

## 现在的数据流

```
各机 Tokdash → token-hub（Mac mini）
                    ↓ 每 5 分钟写
        ~/.cache/zectrix-usage-hub/snapshot.json
                    ↓
   panel-render / panel-push（墨水屏）  ·  push-server（云端）
```

- 快照由 `token-hub` 的 `local.token-hub-snapshot` 任务生成，字段契约不变。
- 本目录不再读 Tokdash、不再算钱、不再维护节点清单。
- 节点清单、空间隔离、价目表、网页看板全部在 `token-hub`。

## 常用命令

```bash
npm run panel          # 渲染面板 PNG
npm run push           # 推设备（蓝牙）
npm run push:dry       # 只渲染不推
node src/push-server.js   # 推云端服务器（由 launchd 每 5 分钟调用）
```

## 调度

| 任务 | 归属 | 说明 |
| --- | --- | --- |
| `local.token-hub-snapshot` | token-hub | 每 5 分钟生成快照 |
| `local.token-hub-portal` | token-hub | 网页门户 |
| `local.zectrix-push` | 本仓库 | 每 5 分钟推墨水屏 |
| `local.zectrix-push-server` | 本仓库 | 每 5 分钟推云端 `your-server.example.com:8787` |

旧的 `local.zectrix-stats` 与 `local.zectrix-ui` 已停用（plist 改名为 `.disabled`）。

## 口径

口径、踩坑与对账方法见 `token-hub/README.md`。设备契约仍是：

```
input 含缓存写入 · output 含 reasoning · cacheRead 单独成列且计入 total
```

## 历史

旧的自研采集引擎（SQLite + 各工具日志解析）已随本次迁移删除，
需要对照或回滚时从 git 历史取（迁移前最后一个提交见 `git log`）。