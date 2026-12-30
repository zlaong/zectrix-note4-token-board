#!/usr/bin/env node
/**
 * 把固件里的点阵字库抽成 JSON，给网页预览用。
 *
 *   node sim/tools/font-dump.js
 *
 * 为什么不用系统字体：网页上如果直接用苹方/思源的可变字体渲染，
 * 笔画边缘会是抗锯齿的灰，和墨水屏 1bpp 的实际效果差得远
 * （上一次做用量面板就栽在这上面）。所以网页预览也必须用固件里
 * 同一份 16px 点阵字模，一个像素都不差。
 */
import { readFileSync, writeFileSync, mkdirSync, readdirSync } from 'node:fs';
import path from 'node:path';
import { fileURLToPath } from 'node:url';
import { parseLvglFont, glyphPixel } from '../../usage-hub/tools/lvgl-font.js';

const root = path.resolve(path.dirname(fileURLToPath(import.meta.url)), '../..');
const fontFile = path.join(
  root,
  'firmware/components/xiaozhi_fonts/src/SourceHanSansSC_Regular_slim.c',
);

/** 骨架阶段会用到的字。缺字会打印出来，方便补。 */
const CJK = [
  // 配网
  '配网热点连接扫描密码保存成功失败请选择无线网络设备正在等待中重启模式取消返回上面下确认输入名可用不到再次尝试状态电量不支持该打开浏览器手机扫码长按秒后进入完成断恢设置置因错误服务器间同步获取位置气',
  // 通用界面
  '年月日星期一二三四五六今天昨明会话助手说话录音播放停止刷新退出去关闭开系统信息版本固件电量充足低请充电已连接未正在获取地址',
  // 用量看板（顺带）
  '用量费用缓存命中占比模型工具总量亿万千百十个点时分更新',
].join('');

const ascii = Array.from({ length: 0x7e - 0x20 + 1 }, (_, i) => String.fromCharCode(0x20 + i)).join('');

/** 页面里真正用到的汉字，直接从 HTML/JS 里扒，避免手写清单漏字 */
function charsUsedInPages() {
  const dir = path.join(root, 'sim/fonts');
  const found = new Set();
  for (const f of readdirSync(dir)) {
    if (!/\.(html|js)$/.test(f)) continue;
    const text = readFileSync(path.join(dir, f), 'utf8');
    for (const ch of text) if (/[\u3400-\u9fff]/.test(ch)) found.add(ch);
  }
  return [...found].join('');
}

/**
 * 固件界面自己用到的汉字：直接扫 main/ 下的源码。
 * 以前这份清单是手写的（CJK 那串），加了新文案就漏字，
 * 真机上表现为「一坨」或空白——菜单里的「删除」「添加」就是这么丢的。
 */
function charsUsedInFirmware() {
  const dir = path.join(root, 'firmware/main');
  const found = new Set();
  for (const f of readdirSync(dir)) {
    if (!/\.(cc|c|cpp|h)$/.test(f)) continue;
    const text = readFileSync(path.join(dir, f), 'utf8');
    for (const ch of text) if (/[\u3400-\u9fff]/.test(ch)) found.add(ch);
  }
  return [...found].join('');
}

/** 中文标点单独列一份：网页上写中文句子必然要用，漏了会变成空白 */
const PUNCT = '，。：、！？（）·—…“”‘’《》¥%';
const chars = ascii + [...new Set([...CJK, ...PUNCT, ...charsUsedInPages(), ...charsUsedInFirmware()])].join('');

const source = readFileSync(fontFile, 'utf8');
const font = parseLvglFont(source);

const glyphs = {};
const missing = [];
for (const ch of chars) {
  const g = font.glyph(ch);
  if (!g || !g.w || !g.h) { missing.push(ch); continue; }
  const rows = [];
  for (let y = 0; y < g.h; y += 1) {
    let bits = '';
    for (let x = 0; x < g.w; x += 1) bits += glyphPixel(g, x, y) ? '1' : '0';
    rows.push(bits);
  }
  glyphs[ch] = { w: g.w, h: g.h, adv: g.adv, ox: g.ox, oy: g.oy, rows };
}

/* ---------- 图标：官方 icomoon 字库（1bpp / 16px）----------
   原厂固件的图标不是图片，是同一个 16px 点阵管线里的一批私用区字符
   （U+E900–U+E91F）。这里把它们并进同一份 JSON，网页上就能像画文字一样
   画图标，与真机逐像素一致；将来移植到 C 也只是把同一个码位丢给 LVGL。 */
const iconFontFile = path.join(
  root,
  'firmware/components/xiaozhi_fonts/src/font_zectrix_16_1.c',
);

function mergeIcons() {
  const iconFont = parseLvglFont(readFileSync(iconFontFile, 'utf8'));
  let added = 0;
  for (let cp = 0xe900; cp <= 0xe91f; cp += 1) {
    const ch = String.fromCodePoint(cp);
    const g = iconFont.glyph(ch);
    if (!g || !g.w || !g.h) continue;
    const rows = [];
    for (let y = 0; y < g.h; y += 1) {
      let bits = '';
      for (let x = 0; x < g.w; x += 1) bits += glyphPixel(g, x, y) ? '1' : '0';
      rows.push(bits);
    }
    glyphs[ch] = { w: g.w, h: g.h, adv: g.adv, ox: g.ox, oy: g.oy, rows };
    added += 1;
  }
  return added;
}

const iconCount = mergeIcons();

const out = {
  meta: {
    source: path.basename(fontFile),
    lineHeight: font.lineHeight,
    baseLine: font.baseLine,
    count: Object.keys(glyphs).length,
    icons: iconCount,
  },
  glyphs,
};

const outFile = path.join(root, 'sim/fonts/font-16.json');
mkdirSync(path.dirname(outFile), { recursive: true });
writeFileSync(outFile, JSON.stringify(out));
console.log(`✓ ${path.relative(root, outFile)}  ${Object.keys(glyphs).length} 字  ${(JSON.stringify(out).length / 1024).toFixed(1)} KB`);
if (missing.length) console.warn(`缺字 ${missing.length} 个: ${missing.join('')}`);