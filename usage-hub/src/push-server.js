#!/usr/bin/env node
/**
 * 把设备要的那份数据推到自己的服务器上。
 *
 *   node src/push-server.js
 *   node src/push-server.js --url http://1.2.3.4:8787 --token abc --dry-run
 *
 * 配置优先级：命令行 > 环境变量 > ~/.config/zectrix-note4/device.json
 *   { "url": "http://1.2.3.4:8787", "writeToken": "..." }
 *
 * 和 push-zectrix.js 的区别：那个把「渲染好的图」推给极趣云，这个把「数据」推给
 * 我们自己的服务器；设备自己渲染。图那条链路留着当过渡，不冲突。
 */
import { readFileSync, existsSync } from 'node:fs';
import os from 'node:os';
import path from 'node:path';
import { toDeviceSnapshot } from './device-contract.js';

const CONFIG_FILE = path.join(os.homedir(), '.config', 'zectrix-note4', 'device.json');
const DEFAULT_SNAPSHOT = path.join(os.homedir(), '.cache', 'zectrix-usage-hub', 'snapshot.json');

function parseArgs(argv) {
  const args = {};
  for (let i = 0; i < argv.length; i += 1) {
    if (!argv[i].startsWith('--')) continue;
    const key = argv[i].slice(2);
    const next = argv[i + 1];
    if (next && !next.startsWith('--')) { args[key] = next; i += 1; } else { args[key] = true; }
  }
  return args;
}

const args = parseArgs(process.argv.slice(2));

const fileConfig = existsSync(CONFIG_FILE) ? JSON.parse(readFileSync(CONFIG_FILE, 'utf8')) : {};
const url = String(args.url ?? process.env.ZECTRIX_DEVICE_URL ?? fileConfig.url ?? '').replace(/\/$/, '');
const token = args.token ?? process.env.ZECTRIX_DEVICE_TOKEN ?? fileConfig.writeToken ?? '';
const snapshotFile = args.snapshot ?? DEFAULT_SNAPSHOT;

if (!url || !token) {
  console.error('缺少服务器地址或写令牌。用 --url/--token，或写进 ~/.config/zectrix-note4/device.json');
  process.exit(2);
}

const raw = JSON.parse(readFileSync(snapshotFile, 'utf8'));
const body = JSON.stringify(toDeviceSnapshot(raw));

if (args['dry-run']) {
  console.log(`[dry-run] 目标 ${url}/api/v1/snapshot  ${(Buffer.byteLength(body) / 1024).toFixed(1)} KB`);
  console.log(body.slice(0, 300));
  process.exit(0);
}

const started = Date.now();
try {
  const res = await fetch(`${url}/api/v1/snapshot`, {
    method: 'POST',
    headers: { authorization: `Bearer ${token}`, 'content-type': 'application/json' },
    body,
    signal: AbortSignal.timeout(15_000),
  });
  const text = (await res.text()).trim();
  if (!res.ok) {
    console.error(`✗ ${res.status} ${text}`);
    process.exit(1);
  }
  console.log(
    `✓ ${new Date().toLocaleString('zh-CN', { hour12: false })}  `
    + `${(Buffer.byteLength(body) / 1024).toFixed(1)} KB → ${url}  版本 ${text}  ${Date.now() - started}ms`,
  );
} catch (err) {
  console.error(`✗ 推送失败：${err?.message ?? err}`);
  process.exit(1);
}