#!/usr/bin/env node
/**
 * 把网页原型用的点阵字库，转成固件能直接编译的 C 头文件。
 *
 *   node sim/tools/font-c.js
 *
 * 字号分工（和网页原型同一套规矩）：
 *   12px  —— 点阵字（Zpix），界面辅助信息；Ark 的 0 带斜杠，读成 Ø，所以不用
 *   16px  —— 原厂 16px 点阵，标题/正文
 *   22/32/48px —— 只有数字，用 B612（座舱屏字体，字形简化过，二值化后台阶少）
 *
 * 为什么这么做：网页和真机必须逐像素一致。字模只有一份来源（网页那份），
 * 固件端不再单独挑字体、不再单独排版，改了文案重跑这个脚本就行。
 */
import { readFileSync, writeFileSync, readdirSync } from 'node:fs';
import path from 'node:path';
import { fileURLToPath } from 'node:url';

const here = path.dirname(fileURLToPath(import.meta.url));
const projectRoot = path.join(here, '..', '..');
const webDir = path.join(projectRoot, 'sim', 'fonts');
const outDir = path.join(projectRoot, 'firmware', 'main');
const outHeader = path.join(outDir, 'zx_font_data.h');
const outSource = path.join(outDir, 'zx_font_data.c');

/** 一份点阵字库 → blob + 字形表
 *
 * 关键顺序：先按码点排序，再按排序后的顺序累计偏移。
 * 反过来的话（先算偏移再排序）每个字形的 offset 都会指错位置，
 * 真机上表现就是「所有中文都是乱码」——这个坑已经踩过一次。
 */
function packFont(entries) {
  const list = [];
  for (const [ch, g] of entries) {
    const rowBytes = Math.ceil(g.w / 8);
    const bmp = Buffer.alloc(rowBytes * g.h);
    for (let row = 0; row < g.h; row += 1) {
      const bits = g.rows[row] ?? '';
      for (let col = 0; col < g.w; col += 1) {
        if (bits[col] !== '1') continue;
        bmp[row * rowBytes + (col >> 3)] |= 0x80 >> (col & 7);
      }
    }
    list.push({ cp: ch.codePointAt(0), w: g.w, h: g.h, ox: g.ox, oy: g.oy, adv: g.adv, rowBytes, bmp });
  }

  list.sort((a, b) => a.cp - b.cp);

  let offset = 0;
  for (const g of list) {
    g.offset = offset;
    offset += g.bmp.length;
  }

  return { glyphs: list, blob: Buffer.concat(list.map((g) => g.bmp)) };
}

/** 4bpp 灰阶包：每像素一个半字节（0=墨 15=纸），高半字节是左边那个像素。
 *  只有数字表需要它——中文小字在 1bpp 下反而更清楚，没必要翻倍占闪存。 */
function packGray(entries) {
  const list = [];
  for (const [ch, g] of entries) {
    const rowBytes = Math.ceil(g.w / 2);
    const bmp = Buffer.alloc(rowBytes * g.h, 0xff);
    for (let row = 0; row < g.h; row += 1) {
      const s = g.g?.[row] ?? '';
      for (let col = 0; col < g.w; col += 1) {
        const v = parseInt(s[col] ?? 'f', 16) & 0x0f;
        const at = row * rowBytes + (col >> 1);
        if ((col & 1) === 0) bmp[at] = (bmp[at] & 0x0f) | (v << 4);
        else bmp[at] = (bmp[at] & 0xf0) | v;
      }
    }
    list.push({ cp: ch.codePointAt(0), bmp });
  }
  list.sort((a, b) => a.cp - b.cp);
  let offset = 0;
  for (const g of list) {
    g.offset = offset;
    offset += g.bmp.length;
  }
  return { offsets: new Map(list.map((g) => [g.cp, g.offset])), blob: Buffer.concat(list.map((g) => g.bmp)) };
}

function hexBytes(buf) {
  const lines = [];
  for (let i = 0; i < buf.length; i += 16) {
    const slice = [...buf.subarray(i, i + 16)].map((b) => `0x${b.toString(16).padStart(2, '0')}`);
    lines.push(`  ${slice.join(',')},`);
  }
  return lines.join('\n');
}

function emit(name, { glyphs, blob }, gray) {
  const rows = glyphs.map((g) => {
    return `  {0x${g.cp.toString(16).toUpperCase()}, ${g.w}, ${g.h}, ${g.rowBytes}, ${g.ox}, ${g.oy}, ${g.adv}, ${g.offset}},`;
  });
  let decl = `extern const ZxGlyph k${name}Glyphs[];\nextern const unsigned k${name}Count;\nextern const uint8_t k${name}Blob[];\n`;
  let def = `const ZxGlyph k${name}Glyphs[] = {\n${rows.join('\n')}\n};\nconst unsigned k${name}Count = ${glyphs.length};\n`
    + `const uint8_t k${name}Blob[] = {\n${hexBytes(blob)}\n};\n`;
  if (gray) {
    decl += `extern const uint8_t k${name}Gray[];\n`;
    def += `const uint8_t k${name}Gray[] = {\n${hexBytes(gray.blob)}\n};\n`;
  }
  return { decl, def };
}

const onlyBmpChars = (table) =>
  Object.entries(table.glyphs).filter(([ch]) => [...ch].length === 1);

const font12 = JSON.parse(readFileSync(path.join(webDir, 'font-zpix12.json'), 'utf8'));
const font16 = JSON.parse(readFileSync(path.join(webDir, 'font-16.json'), 'utf8'));
const digits = JSON.parse(readFileSync(path.join(webDir, 'digits-b612.json'), 'utf8'));
// 24px 中文只给关机页的「已关机」三个字用，单独裁一份，避免整表塞进固件
const font24 = JSON.parse(readFileSync(path.join(webDir, 'font-24.json'), 'utf8'));
const font24Subset = {
  meta: font24.meta,
  glyphs: Object.fromEntries([...'已关机'].map((ch) => [ch, font24.glyphs[ch]])),
};

/** 字号 → { 表名, 字模表, meta } */
const specs = [
  { id: '12', name: 'Zx12', table: font12, gray: false },
  { id: '16', name: 'Zx16', table: font16, gray: false },
  { id: '24', name: 'Zx24', table: font24Subset, gray: false },
  { id: '22', name: 'Zx22', table: digits['22'], gray: false },
  { id: '32', name: 'Zx32', table: digits['32'], gray: false },
  { id: '48', name: 'Zx48', table: digits['48'], gray: false },
];

const packs = specs.map((s) => {
  const entries = onlyBmpChars(s.table);
  return [s.name, packFont(entries), s.gray ? packGray(entries) : null];
});

const header = [];
header.push('// 由 sim/tools/font-c.js 生成，不要手改。');
header.push('// 字模来源：sim/fonts/font-zpix12.json / font-16.json / digits-b612.json —— 和设计稿同一份。');
header.push('#pragma once');
header.push('');
header.push('#include <stdint.h>');
header.push('');
for (const s of specs) {
  header.push(`#define ZX_FONT${s.id}_LINE_HEIGHT ${s.table.meta.lineHeight}`);
  header.push(`#define ZX_FONT${s.id}_BASE_LINE ${s.table.meta.baseLine}`);
}
header.push('');
header.push('typedef struct {');
header.push('    uint32_t cp;      // Unicode 码点');
header.push('    uint8_t w, h;     // 字模宽高');
header.push('    uint8_t row_bytes;// 每行占几个字节（MSB 在前）');
header.push('    int8_t ox, oy;    // 相对笔位的偏移');
header.push('    uint16_t adv;     // 前进宽度，1/16 像素');
header.push('    uint32_t off;     // 1bpp 位图在本字号 blob 里的偏移');
header.push('} ZxGlyph;');
header.push('');

const source = [];
source.push('// 由 sim/tools/font-c.js 生成，不要手改。');
source.push('#include "zx_font_data.h"');
source.push('');

for (const [name, pack, gray] of packs) {
  const { decl, def } = emit(name, pack, gray);
  header.push(decl);
  source.push(def);
}

writeFileSync(outHeader, `${header.join('\n')}\n`);
writeFileSync(outSource, `${source.join('\n')}\n`);

const kb = (packs.reduce((a, [, p, g]) => a + p.blob.length + (g ? g.blob.length : 0), 0) / 1024).toFixed(1);
const detail = packs.map(([n, p]) => `${n.replace('Zx', '')}px ${p.glyphs.length} 字`).join(' · ');
console.log(`✓ zx_font_data.h/.c  ${detail} · 位图共 ${kb} KB`);

/* ---------- 漏字检查 ----------
   字库是按「用到的字」裁出来的，加一句新文案却忘了重跑 font-dump.js，
   真机上那个字就会是一坨/空白（配网菜单里的「删除」就是这么丢的）。
   这里把固件源码里的中文对着字库再核一遍，缺了就当场喊出来。 */
const covered16 = new Set((packs.find(([n]) => n === 'Zx16')?.[1].glyphs ?? []).map((g) => g.cp));
const covered12 = new Set((packs.find(([n]) => n === 'Zx12')?.[1].glyphs ?? []).map((g) => g.cp));
// 这些只出现在串口日志或配网页（手机浏览器渲染），不占屏幕字库
const IGNORE = new Set([...'→「」　']);

const uiFiles = readdirSync(outDir).filter((f) => /\.(cc|c|cpp|h)$/.test(f));
const missingInUi = new Map();
for (const f of uiFiles) {
  // 只看真正会画到屏上的字符串字面量：注释、头文件里的说明不算
  const text = readFileSync(path.join(outDir, f), 'utf8')
    .replace(/\/\*[\s\S]*?\*\//g, ' ')
    .replace(/\/\/[^\n]*/g, ' ');
  const literals = [...text.matchAll(/"((?:[^"\\]|\\.)*)"/g)].map((m) => m[1]).join('');
  for (const ch of literals) {
    const cp = ch.codePointAt(0);
    if (cp < 0x2100 || IGNORE.has(ch)) continue;
    // 16px 是主字体，所有界面文案都必须有；ui.cc 里的字还会用小字排，所以 12px 也要有
    const needSmall = f === 'ui.cc';
    if (covered16.has(cp) && (!needSmall || covered12.has(cp))) continue;
    if (!/[\u2190-\u21ff\u3000-\u303f\u3400-\u9fff\uff00-\uffef]/.test(ch)) continue;
    if (!missingInUi.has(ch)) missingInUi.set(ch, new Set());
    missingInUi.get(ch).add(f);
  }
}
if (missingInUi.size > 0) {
  const list = [...missingInUi.entries()]
    .map(([ch, files]) => `${ch}(${[...files].join(',')})`)
    .join(' ');
  console.warn(`⚠ 固件源码里有 ${missingInUi.size} 个字不在字库里： ${list}`);
  console.warn('  → 先把文案改好，再重跑 node sim/tools/font-dump.js && node sim/tools/font-c.js');
} else {
  console.log('✓ 固件源码用到的字都在字库里');
}