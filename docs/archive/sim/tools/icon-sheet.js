#!/usr/bin/env node
/**
 * 把固件里的图标字库（icomoon 编成的 16px 1bpp）渲染成一张对照图。
 *
 *   node sim/tools/icon-sheet.js
 *
 * 为什么要这张图：图标字体的码位没有文档，光看代码不知道 U+E909 是喇叭还是别的。
 * 渲出来一眼就能认，也方便决定哪些能直接复用、哪些要自己补。
 */
import { readFileSync, writeFileSync } from 'node:fs';
import { deflateSync } from 'node:zlib';
import path from 'node:path';
import { fileURLToPath } from 'node:url';
import { parseLvglFont, glyphPixel } from '../../usage-hub/tools/lvgl-font.js';

const root = path.resolve(path.dirname(fileURLToPath(import.meta.url)), '../..');
const src = path.join(
  root,
  'my-firmware/firmware-src/components/xiaozhi_fonts/src/font_zectrix_16_1.c',
);
const font = parseLvglFont(readFileSync(src, 'utf8'));

const glyphs = [];
for (let cp = 0xE900; cp <= 0xE92F; cp += 1) {
  const g = font.glyph(String.fromCodePoint(cp));
  if (g && g.w) glyphs.push({ cp, g });
}

const COLS = 8;
const CELL = 26;        // 每格 26×26（16px 字形 + 留白）
const SCALE = 4;        // 放大 4 倍，4px 屏像素 → 看得很清楚
const ROWS = Math.ceil(glyphs.length / COLS);
const W = COLS * CELL * SCALE;
const H = ROWS * CELL * SCALE;

const img = new Uint8Array(W * H).fill(255); // 白底
const put = (x, y) => {
  if (x < 0 || y < 0 || x >= W || y >= H) return;
  img[y * W + x] = 0;
};

glyphs.forEach(({ g }, i) => {
  const cx = (i % COLS) * CELL * SCALE;
  const cy = Math.floor(i / COLS) * CELL * SCALE;
  // 格子分隔虚线，方便数第几个
  for (let x = 0; x < CELL * SCALE; x += 8) put(cx + x, cy);
  for (let y = 0; y < CELL * SCALE; y += 8) put(cx, cy + y);
  const ox = cx + 3 * SCALE;
  const oy = cy + 4 * SCALE;
  for (let y = 0; y < g.h; y += 1) {
    for (let x = 0; x < g.w; x += 1) {
      if (!glyphPixel(g, x, y)) continue;
      for (let sy = 0; sy < SCALE; sy += 1) {
        for (let sx = 0; sx < SCALE; sx += 1) put(ox + x * SCALE + sx, oy + y * SCALE + sy);
      }
    }
  }
});

// --- 最小 PNG 编码（灰度 8bit）---
const CRC = (() => {
  const t = new Uint32Array(256);
  for (let n = 0; n < 256; n += 1) {
    let c = n;
    for (let k = 0; k < 8; k += 1) c = c & 1 ? 0xedb88320 ^ (c >>> 1) : c >>> 1;
    t[n] = c >>> 0;
  }
  return t;
})();
const crc32 = (buf) => {
  let c = 0xffffffff;
  for (const b of buf) c = CRC[(c ^ b) & 0xff] ^ (c >>> 8);
  return (c ^ 0xffffffff) >>> 0;
};
const chunk = (type, data) => {
  const len = Buffer.alloc(4);
  len.writeUInt32BE(data.length);
  const body = Buffer.concat([Buffer.from(type, 'ascii'), data]);
  const crc = Buffer.alloc(4);
  crc.writeUInt32BE(crc32(body));
  return Buffer.concat([len, body, crc]);
};

const raw = Buffer.alloc((W + 1) * H);
for (let y = 0; y < H; y += 1) {
  raw[y * (W + 1)] = 0;
  img.subarray(y * W, (y + 1) * W).forEach((v, x) => { raw[y * (W + 1) + 1 + x] = v; });
}

const ihdr = Buffer.alloc(13);
ihdr.writeUInt32BE(W, 0);
ihdr.writeUInt32BE(H, 4);
ihdr[8] = 8;   // bit depth
ihdr[9] = 0;   // grayscale

const png = Buffer.concat([
  Buffer.from([0x89, 0x50, 0x4e, 0x47, 0x0d, 0x0a, 0x1a, 0x0a]),
  chunk('IHDR', ihdr),
  chunk('IDAT', deflateSync(raw, { level: 9 })),
  chunk('IEND', Buffer.alloc(0)),
]);

const out = path.join(root, 'sim/out/icons.png');
writeFileSync(out, png);
console.log(`✓ ${path.relative(root, out)}  ${glyphs.length} 个图标  ${W}×${H}`);
console.log('顺序（从左到右、从上到下）:');
console.log(glyphs.map((x) => 'U+' + x.cp.toString(16).toUpperCase()).join(' '));