#!/usr/bin/env node
/**
 * 本地静态服务器，只为预览 sim/web 用。
 *
 *   node sim/serve.js [端口]
 *
 * 为什么不用 file:// 直接打开：字库是 JSON，fetch 在 file:// 下会被 CORS 拦掉。
 */
import { createServer } from 'node:http';
import { readFile, writeFile, mkdir } from 'node:fs/promises';
import { execFile } from 'node:child_process';
import { toDeviceSnapshot } from '../usage-hub/src/device-contract.js';
import os from 'node:os';
import path from 'node:path';
import { fileURLToPath } from 'node:url';

const root = path.dirname(fileURLToPath(import.meta.url));
const port = Number(process.argv[2] ?? 5601);

const projectRoot = path.join(root, '..');
const snapshotFile = path.join(os.homedir(), '.cache', 'zectrix-usage-hub', 'snapshot.json');
const snapshotScript = path.join(projectRoot, 'usage-hub', 'src', 'cli.js');
const pushScript = path.join(projectRoot, 'usage-hub', 'src', 'push-server.js');
const CONFIG_FILE = path.join(os.homedir(), '.config', 'zectrix-note4', 'device.json');

// 原型的取数走真链路：和固件一样，带读令牌去公网服务器拉那份快照。
// 服务器连不上时才退回本机缓存，免得断网时页面直接白屏。
let deviceConfig = {};
try {
  deviceConfig = JSON.parse(await readFile(CONFIG_FILE, 'utf8'));
} catch {
  console.warn('没有 ~/.config/zectrix-note4/device.json，原型退回读本机缓存');
}

const serverUrl = (deviceConfig.url ?? '').replace(/\/$/, '');
const readToken = deviceConfig.readToken ?? '';

/** 按设备的方式去服务器取一帧；失败返回 null，由调用方决定要不要退回本地 */
async function fetchFromServer() {
  if (!serverUrl || !readToken) return null;
  try {
    const r = await fetch(`${serverUrl}/api/v1/snapshot`, {
      headers: { authorization: `Bearer ${readToken}` },
      signal: AbortSignal.timeout(6000),
    });
    if (!r.ok) return { error: `服务器返回 ${r.status}` };
    return { body: await r.text() };
  } catch (err) {
    return { error: err?.message ?? String(err) };
  }
}

/** 服务器不可用时的兜底：直接拿本机缓存按同一份契约转一遍 */
async function fromLocalCache() {
  const raw = JSON.parse(await readFile(snapshotFile, 'utf8'));
  return JSON.stringify(toDeviceSnapshot(raw));
}

/** 把本机缓存推到服务器（模拟 Mac mini 那一轮采集） */
const pushToServer = () => new Promise((resolve, reject) => {
  if (!serverUrl || !deviceConfig.writeToken) return reject(new Error('没有配置服务器'));
  execFile(process.execPath, [pushScript], { cwd: projectRoot, timeout: 30_000 },
    (err) => (err ? reject(err) : resolve()));
});


/** 让定时任务那套快照逻辑原地跑一次，把一个新快照写到缓存里（约 1 秒） */
const refreshSnapshot = () => new Promise((resolve, reject) => {
  execFile(
    process.execPath,
    [snapshotScript, 'stats', '--format', 'json', '--out', snapshotFile],
    { cwd: path.join(projectRoot, 'usage-hub'), timeout: 60_000 },
    (err) => (err ? reject(err) : resolve()),
  );
});

const TYPES = {
  '.html': 'text/html; charset=utf-8',
  '.js': 'text/javascript; charset=utf-8',
  '.json': 'application/json; charset=utf-8',
  '.css': 'text/css; charset=utf-8',
  '.png': 'image/png',
};

createServer(async (req, res) => {
  const url = new URL(req.url, `http://127.0.0.1:${port}`);
  // 统一在 /web/ 下提供服务，页面里的相对路径才能正确找到字库
  if (url.pathname === '/') {
    res.writeHead(302, { location: '/web/' }).end();
    return;
  }

  // 设备吃的那份数据：去公网服务器真拉一帧（和固件走同一条路）
  if (url.pathname === '/api/v1/snapshot') {
    const up = await fetchFromServer();
    if (up?.body) {
      res.writeHead(200, {
        'content-type': 'application/json; charset=utf-8',
        'cache-control': 'no-store',
        'x-data-source': 'server',
      }).end(up.body);
      return;
    }
    try {
      const body = await fromLocalCache();
      console.warn('服务器不可用，退回本机缓存：', up?.error ?? '未配置');
      res.writeHead(200, {
        'content-type': 'application/json; charset=utf-8',
        'cache-control': 'no-store',
        'x-data-source': 'local',
      }).end(body);
    } catch (err) {
      res.writeHead(500, { 'content-type': 'text/plain' }).end(String(err?.message ?? err));
    }
    return;
  }

  // 刷新：模拟 Mac mini 那一轮「采集 + 上行」，再按设备的方式读回来。
  // 注意真实设备按「刷新」只能重新 GET（服务器叫不醒 Mac mini），
  // 这里本机和 Mac mini 是同一台，所以能顺带跑一次采集，演示起来更直观。
  if (url.pathname === '/api/v1/refresh' && req.method === 'POST') {
    try {
      await refreshSnapshot();
      await pushToServer();
      const up = await fetchFromServer();
      const body = up?.body ?? (await fromLocalCache());
      res.writeHead(200, { 'content-type': 'application/json; charset=utf-8', 'cache-control': 'no-store' })
        .end(body);
    } catch (err) {
      console.error('刷新失败', err);
      res.writeHead(500, { 'content-type': 'text/plain' }).end(String(err?.message ?? err));
    }
    return;
  }

  // 把页面导出的图存到磁盘：POST /save/<名字>，body 是 PNG 的 base64。
  // 只在 127.0.0.1 上监听，用来做「网页 vs 固件」的逐像素比对。
  if (req.method === 'POST' && url.pathname.startsWith('/save/')) {
    const name = path.basename(url.pathname.slice('/save/'.length)).replace(/[^\w.-]/g, '_');
    const chunks = [];
    for await (const c of req) chunks.push(c);
    const b64 = Buffer.concat(chunks).toString('utf8').replace(/^data:image\/png;base64,/, '');
    const dir = path.join(root, 'out');
    await mkdir(dir, { recursive: true });
    const target = path.join(dir, `${name}.png`);
    await writeFile(target, Buffer.from(b64, 'base64'));
    res.writeHead(200, { 'content-type': 'text/plain' }).end(`saved ${path.relative(root, target)}`);
    return;
  }

  const rel = url.pathname.endsWith('/') ? `${url.pathname}index.html` : url.pathname;
  const file = path.join(root, rel);
  if (!file.startsWith(root)) { res.writeHead(403).end('forbidden'); return; }
  try {
    const body = await readFile(file);
    res.writeHead(200, {
      'content-type': TYPES[path.extname(file)] ?? 'application/octet-stream',
      'cache-control': 'no-store',
    }).end(body);
  } catch {
    res.writeHead(404).end('not found');
  }
}).listen(port, '127.0.0.1', () => {
  console.log(`预览地址 http://127.0.0.1:${port}`);
});