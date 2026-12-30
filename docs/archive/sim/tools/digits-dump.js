#!/usr/bin/env node
/**
 * 把设备端用的大号数字点阵（48px / 32px）导出成 JSON，给网页原型用。
 *
 *   node sim/tools/digits-dump.js
 *
 * 主数字不能拿 16px 字模放大三倍——放大会把笔画放大成方块，边缘糊成一梯一梯的。
 * 固件里这两档是从 LVGL 的 montserrat 直接按阈值二值化的，网页必须用同一份点阵，
 * 否则「原型看着挺好，烧进去变样」。
 */
import { writeFileSync } from 'node:fs';
import path from 'node:path';
import { fileURLToPath } from 'node:url';
import { DIGITS as D48 } from '../../usage-hub/src/pixel-digits-48.js';
import { DIGITS as D40 } from '../../usage-hub/src/pixel-digits-40.js';
import { DIGITS as D36 } from '../../usage-hub/src/pixel-digits-36.js';
import { DIGITS as D32 } from '../../usage-hub/src/pixel-digits-32.js';
import { DIGITS as D26 } from '../../usage-hub/src/pixel-digits-26.js';
import { DIGITS as D22 } from '../../usage-hub/src/pixel-digits-22.js';

const root = path.resolve(path.dirname(fileURLToPath(import.meta.url)), '../..');

const pick = (table) => ({
  size: table.size,
  lineHeight: table.lineHeight,
  baseLine: table.baseLine,
  glyphs: table.glyphs,
});

const out = { 48: pick(D48), 40: pick(D40), 36: pick(D36), 32: pick(D32), 26: pick(D26), 22: pick(D22) };
const file = path.join(root, 'sim/web/digits.json');
writeFileSync(file, JSON.stringify(out));
console.log(
  `✓ sim/web/digits.json  48px ${Object.keys(D48.glyphs).length} 字 / 32px ${Object.keys(D32.glyphs).length} 字  ${(JSON.stringify(out).length / 1024).toFixed(1)} KB`,
);