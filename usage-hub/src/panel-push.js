#!/usr/bin/env node
/**
 * 一帧到底：读快照 → 渲染 400×300 1bpp → 推到设备的持久页。
 *
 *   node src/panel-push.js
 *   node src/panel-push.js --page 3 --device AA:BB:CC:DD:EE:FF
 *   node src/panel-push.js --out /tmp/panel.png      # 只出图不推（调试用）
 *
 * 定时任务（deploy/install-push-job.sh）就是调这个脚本，每 5 分钟一次。
 * 之所以要定时推：设备只是「去云端拉最新一张」，不推就一直显示旧数据。
 */
import { writeFileSync, mkdirSync } from 'node:fs';
import os from 'node:os';
import path from 'node:path';
import { buildPanel } from './panel-render.js';
import { pushImage, DEFAULT_DEVICE } from './push-zectrix.js';

const CACHE_DIR = path.join(os.homedir(), '.cache', 'zectrix-usage-hub');
const DEFAULT_OUT = path.join(CACHE_DIR, 'panel.png');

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

const args = parseArgs(process.argv.slice(2));
const out = path.resolve(args.out ?? DEFAULT_OUT);
const device = String(args.device ?? DEFAULT_DEVICE);
const pageId = String(args.page ?? '3');
const dither = String(args.dither ?? 'false') !== 'true';
const dryRun = Boolean(args['dry-run']);

const started = Date.now();
const { png, width, height } = buildPanel({ heroScale: Number(args['hero-scale'] ?? 3) });

mkdirSync(path.dirname(out), { recursive: true });
writeFileSync(out, png);

if (dryRun) {
  console.log(`✓ ${out}  ${width}×${height}  ${(png.length / 1024).toFixed(1)} KB（未推送）`);
  process.exit(0);
}

const result = await pushImage({
  bytes: png,
  filename: 'panel.png',
  device,
  dither,
  pageId,
});

console.log(
  `✓ ${new Date().toLocaleString('zh-CN', { hour12: false })}  `
  + `${(png.length / 1024).toFixed(1)} KB → 设备 ${result.device} 第 ${pageId} 页  `
  + `${Date.now() - started}ms  ${JSON.stringify(result.response)}`,
);