#!/usr/bin/env node
/**
 * 用无头 Chrome 抓 epd-mock.html 出 400×300 PNG —— 仅用于「快速看版式」。
 *
 *   node src/render-png.js --out /tmp/mock.png
 *
 * ⚠️ 不要拿它推设备。浏览器渲染带抗锯齿，压成 1bpp 后笔画边缘全是噪点，
 * 小字尤其难看（2026-11-18 实机验证）。设备用图请走 src/panel-push.js：
 * 那份是逐像素绘制，字形直接取自固件里的 16px 点阵字模。
 */
import { execFile } from 'node:child_process';
import { promisify } from 'node:util';
import { mkdirSync, existsSync } from 'node:fs';
import path from 'node:path';

const run = promisify(execFile);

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

const CHROME_CANDIDATES = [
  '/Applications/Google Chrome.app/Contents/MacOS/Google Chrome',
  '/Applications/Chromium.app/Contents/MacOS/Chromium',
  '/Applications/Microsoft Edge.app/Contents/MacOS/Microsoft Edge',
];

const args = parseArgs(process.argv.slice(2));
const out = path.resolve(args.out ?? 'panel.png');
const width = Number(args.width ?? 400);
const height = Number(args.height ?? 300);
const url = args.url ?? 'http://127.0.0.1:5599/epd-mock.html';
const withQuery = url.includes('?') ? `${url}&raw=1` : `${url}?raw=1`;

const chrome = CHROME_CANDIDATES.find((p) => existsSync(p));
if (!chrome) {
  console.error('✗ 找不到 Chrome/Chromium/Edge，无法渲染。装一个再试。');
  process.exit(1);
}

mkdirSync(path.dirname(out), { recursive: true });

const started = Date.now();
await run(chrome, [
  '--headless=new',
  '--disable-gpu',
  '--hide-scrollbars',
  '--default-background-color=FFFFFFFF',
  // 页面要先 fetch snapshot.json 再画；不加这个会抓到空白页
  '--virtual-time-budget=5000',
  '--force-device-scale-factor=1',
  `--window-size=${width},${height}`,
  `--screenshot=${out}`,
  withQuery,
], { timeout: 60_000 });

console.log(`✓ ${out}  ${width}×${height}  ${Date.now() - started}ms`);