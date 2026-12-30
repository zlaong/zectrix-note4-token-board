#!/usr/bin/env node
/**
 * 从 LVGL 字体 C 源码里抽出「大号数字」字模，输出成 1bpp 点阵表。
 *
 *   node tools/extract-digits.js <字体.c> [--bpp 4] [--threshold 8] [--chars 0123456789.%]
 *
 * 为什么单独抽数字：设备固件里的中文只有 16px 一档，把 16px 的「2」放大 3 倍
 * 会变成粗细不均的积木块；而 LVGL 自带 montserrat 是 48px 原生字形，
 * 按 50% 阈值二值化后曲线平滑得多，也是设备系统界面用的同一套数字。
 *
 * 输出：src/pixel-digits-<size>.js，内容为 { lineHeight, baseLine, glyphs: { '2': {w,h,adv,ox,oy,bits} } }
 */
import { readFileSync, writeFileSync } from 'node:fs';
import path from 'node:path';

const [file, ...rest] = process.argv.slice(2);
if (!file) {
  console.error('用法: node tools/extract-digits.js <font.c> [--bpp 4] [--threshold 8] [--chars ...]');
  process.exit(1);
}

const opt = {};
for (let i = 0; i < rest.length; i += 1) {
  if (rest[i].startsWith('--')) { opt[rest[i].slice(2)] = rest[i + 1]; i += 1; }
}

const src = readFileSync(file, 'utf8');
const bpp = Number(opt.bpp ?? (/\.bpp\s*=\s*(\d+)/.exec(src)?.[1] ?? 1));
const threshold = Number(opt.threshold ?? (bpp === 4 ? 8 : 1));
const chars = String(opt.chars ?? '0123456789.%¥/:,');
const size = Number(opt.size ?? /lv_font_montserrat_(\d+)/.exec(file)?.[1] ?? 0);

const lineHeight = Number(/\.line_height\s*=\s*(\d+)/.exec(src)?.[1] ?? 16);
const baseLine = Number(/\.base_line\s*=\s*(\d+)/.exec(src)?.[1] ?? 2);

/** 截取 `name[] = { ... };` */
function arrayBody(source, name) {
  const re = new RegExp(`${name}\\s*\\[\\s*\\]\\s*=\\s*\\{([\\s\\S]*?)\\n\\s*\\};`);
  const m = source.match(re);
  return m ? m[1].replace(/\/\*[\s\S]*?\*\//g, '') : null;
}
const numbers = (body) => (body.match(/0x[0-9a-fA-F]+|\d+/g) ?? []).map((v) => Number(v));

const bitmap = Uint8Array.from(numbers(arrayBody(src, 'glyph_bitmap') ?? ''));

const glyphs = [];
const dscRe = /\.bitmap_index\s*=\s*(\d+)\s*,\s*\.adv_w\s*=\s*(-?\d+)\s*,\s*\.box_w\s*=\s*(\d+)\s*,\s*\.box_h\s*=\s*(\d+)\s*,\s*\.ofs_x\s*=\s*(-?\d+)\s*,\s*\.ofs_y\s*=\s*(-?\d+)/g;
for (const m of src.matchAll(dscRe)) {
  glyphs.push({
    bitmapIndex: Number(m[1]), adv: Number(m[2]),
    w: Number(m[3]), h: Number(m[4]),
    ox: Number(m[5]), oy: Number(m[6]),
  });
}

const unicodeLists = new Map();
for (const m of src.matchAll(/unicode_list_(\d+)\s*\[\s*\]\s*=\s*\{([\s\S]*?)\};/g)) {
  unicodeLists.set(`unicode_list_${m[1]}`, numbers(m[2]));
}
const ofsLists = new Map();
for (const m of src.matchAll(/glyph_id_ofs_list_(\d+)\s*\[\s*\]\s*=\s*\{([\s\S]*?)\};/g)) {
  ofsLists.set(`glyph_id_ofs_list_${m[1]}`, numbers(m[2]));
}

const cmapBlock = src.match(/lv_font_fmt_txt_cmap_t cmaps\[\]\s*=\s*\{([\s\S]*?)\n\};/);
const cmaps = [];
if (cmapBlock) {
  for (const m of cmapBlock[1].matchAll(/\{([^{}]*)\}/g)) {
    const body = m[1];
    const pick = (k) => body.match(new RegExp(`\\.${k}\\s*=\\s*([^,\\n]+)`))?.[1]?.trim() ?? null;
    cmaps.push({
      start: Number(pick('range_start')),
      length: Number(pick('range_length')),
      glyphStart: Number(pick('glyph_id_start')),
      unicodeList: pick('unicode_list'),
      idOfsList: pick('glyph_id_ofs_list'),
      type: pick('type') ?? '',
    });
  }
}

function indexOf(cp) {
  for (const cmap of cmaps) {
    const rcp = cp - cmap.start;
    if (rcp < 0 || rcp >= cmap.length) continue;
    const sparse = cmap.type.includes('SPARSE');
    const full = cmap.type.includes('FULL');
    if (!sparse && !full) return cmap.glyphStart + rcp;
    if (sparse) {
      const list = unicodeLists.get(cmap.unicodeList);
      if (!list) continue;
      const idx = list.indexOf(rcp);
      if (idx < 0) continue;
      if (full) {
        const ofs = ofsLists.get(cmap.idOfsList);
        return ofs ? cmap.glyphStart + (ofs[idx] ?? 0) : null;
      }
      return cmap.glyphStart + idx;
    }
    const ofs = ofsLists.get(cmap.idOfsList);
    if (!ofs) continue;
    const o = ofs[rcp] ?? 0;
    if (o === 0 && cp !== cmap.start) continue;
    return cmap.glyphStart + o;
  }
  return null;
}

/** 取某像素的灰度值：bpp=4 时 0-15，bpp=1 时 0/1；bitmapIndex 单位是字节 */
function pixelAt(d, x, y) {
  const bitPos = d.bitmapIndex * 8 + (y * d.w + x) * bpp;
  const byte = bitmap[bitPos >> 3] ?? 0;
  if (bpp === 1) return (byte >> (7 - (bitPos & 7))) & 1;
  const shift = 8 - bpp - (bitPos & 7);
  return (byte >> shift) & ((1 << bpp) - 1);
}

const outGlyphs = {};
for (const ch of chars) {
  const cp = ch.codePointAt(0);
  const gi = indexOf(cp);
  if (gi == null) { console.warn(`跳过 ${ch}（字体里没有）`); continue; }
  const d = glyphs[gi];
  if (!d || !d.w || !d.h) continue;

  // 阈值化成 1bpp，输出十六进制字符串（每行按 w 位连续打包，方便渲染器直接读）
  const rows = [];
  for (let y = 0; y < d.h; y += 1) {
    let bits = '';
    for (let x = 0; x < d.w; x += 1) bits += pixelAt(d, x, y) >= threshold ? '1' : '0';
    rows.push(bits);
  }
  outGlyphs[ch] = { w: d.w, h: d.h, adv: d.adv, ox: d.ox, oy: d.oy, rows };
}

const outName = path.join('src', `pixel-digits-${size || lineHeight}.js`);
const body = `/**
 * ${size || lineHeight}px 数字点阵（从 LVGL 的 montserrat ${size || ''} 抽取，按 ${Math.round(threshold / ((1 << bpp) - 1) * 100)}% 阈值二值化）。
 * 由 tools/extract-digits.js 生成，不要手改。
 * rows 里每个字符是 h 行、每行 w 个 '0/1' 的字符串（1 = 墨）。
 */
export const DIGITS = ${JSON.stringify({
  size: size || lineHeight,
  lineHeight,
  baseLine,
  glyphs: outGlyphs,
}, null, 2)};
`;
writeFileSync(outName, body);
console.log(`✓ ${outName}  ${Object.keys(outGlyphs).length} 个字符  ${lineHeight}px 行高`);