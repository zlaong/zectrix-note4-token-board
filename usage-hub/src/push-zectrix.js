#!/usr/bin/env node
/**
 * 通过极趣云开放 API 把一张图推到 NOTE4。
 *
 *   node src/push-zectrix.js --file panel.png
 *   node src/push-zectrix.js --file panel.png --dither false --page 3
 *
 * API Key 从这里读（优先级从高到低）：
 *   1. --key
 *   2. 环境变量 ZECTRIX_API_KEY
 *   3. 文件 ~/.zectrix-api-key
 * Key 不会被打进日志或错误信息里。
 *
 * 设备 ID 就是设备的 MAC（冒号分隔）。
 *
 * 也可以当模块用（定时任务里直接调，不启子进程）：
 *   import { pushImage } from './push-zectrix.js';
 *   await pushImage({ bytes, filename: 'panel.png', pageId: '3' });
 */
import { readFile } from 'node:fs/promises';
import os from 'node:os';
import path from 'node:path';
import { fileURLToPath } from 'node:url';

export const DEFAULT_DEVICE = 'AA:BB:CC:DD:EE:FF';
const API = 'https://cloud.zectrix.com/open/v1';

function parseArgs(argv) {
  const args = {};
  for (let i = 0; i < argv.length; i += 1) {
    if (argv[i].startsWith('--')) {
      const key = argv[i].slice(2);
      const next = argv[i + 1];
      if (next && !next.startsWith('--')) { args[key] = next; i += 1; } else { args[key] = true; }
    }
  }
  return args;
}

async function loadKey(explicit) {
  if (explicit) return String(explicit);
  if (process.env.ZECTRIX_API_KEY) return process.env.ZECTRIX_API_KEY;
  const file = path.join(os.homedir(), '.zectrix-api-key');
  try {
    return (await readFile(file, 'utf8')).trim();
  } catch {
    throw new Error(`找不到 API Key：放到 ${file}，或设 ZECTRIX_API_KEY，或传 --key`);
  }
}

/**
 * 推一张 PNG 到设备。
 * @param {object} opts
 * @param {Buffer} [opts.bytes]     图片字节（优先）
 * @param {string} [opts.file]      或者给文件路径
 * @param {string} [opts.filename]  上传时的文件名
 * @param {string} [opts.device]    设备 MAC
 * @param {boolean} [opts.dither]   是否让云端做抖动（我们出的是纯黑白，传 false）
 * @param {string} [opts.pageId]    持久页编号 1-5；不传是临时页，会被持久页顶掉
 * @param {string} [opts.key]       API Key
 */
export async function pushImage({
  bytes,
  file,
  filename,
  device = DEFAULT_DEVICE,
  dither = true,
  pageId = null,
  key,
} = {}) {
  const apiKey = await loadKey(key);
  const payload = bytes ?? (await readFile(path.resolve(file ?? 'panel.png')));
  const name = filename ?? path.basename(file ?? 'panel.png');

  const form = new FormData();
  form.append('images', new Blob([payload], { type: 'image/png' }), name);
  form.append('dither', String(dither));
  if (pageId) form.append('pageId', String(pageId));

  const url = `${API}/devices/${encodeURIComponent(device)}/display/image`;
  const res = await fetch(url, { method: 'POST', headers: { 'X-API-Key': apiKey }, body: form });
  const text = await res.text();

  if (!res.ok) throw new Error(`HTTP ${res.status}：${text.slice(0, 300)}`);

  let json = null;
  try { json = JSON.parse(text); } catch { /* 非 JSON 就原样返回文本 */ }
  if (json && json.code !== 0) throw new Error(`接口返回 code=${json.code}：${json.msg ?? text.slice(0, 200)}`);

  return { bytes: payload.length, device, pageId, response: json?.data ?? json };
}

// ---------- 命令行 ----------
const isMain = process.argv[1] && path.resolve(process.argv[1]) === fileURLToPath(import.meta.url);
if (isMain) {
  const args = parseArgs(process.argv.slice(2));
  try {
    const result = await pushImage({
      file: args.file ?? 'panel.png',
      device: String(args.device ?? DEFAULT_DEVICE),
      dither: String(args.dither ?? 'true') !== 'false',
      pageId: args.page ?? null,
      key: args.key,
    });
    console.log(`✓ 已推送 ${path.basename(String(args.file ?? 'panel.png'))}（${(result.bytes / 1024).toFixed(1)} KB，dither=${String(args.dither ?? 'true') !== 'false'}）`);
    console.log(`  设备 ${result.device}  返回：${JSON.stringify(result.response)}`);
  } catch (err) {
    console.error(`✗ ${err.message}`);
    process.exit(1);
  }
}