#!/usr/bin/env node
/**
 * 把用量快照渲染成设备要的 400×300 1bpp PNG。
 *
 * 和 web/epd-mock.html 的区别：那份是「设计稿」，用浏览器排版、带抗锯齿，
 * 只适合在屏幕上评审；这份是「出厂件」，直接操作像素，字形取自设备固件里的
 * 16px 点阵中文字模（SourceHanSansSC_Regular_slim），所以和系统自带界面的
 * 字是同一套点阵，没有任何抗锯齿或抖动噪点。
 *
 *   node src/panel-render.js --out panel.png
 *   node src/panel-render.js --out panel.png --snapshot ~/.cache/zectrix-usage-hub/snapshot.json
 *   node src/panel-render.js --out panel.png --hero-scale 2   # 主数字放大倍数
 */
import { readFileSync, writeFileSync, mkdirSync } from 'node:fs';
import os from 'node:os';
import path from 'node:path';
import { deflateSync } from 'node:zlib';
import { fileURLToPath } from 'node:url';
import { parseLvglFont, glyphPixel } from '../tools/lvgl-font.js';
import { DIGITS as DIGITS_48 } from './pixel-digits-48.js';
import { DIGITS as DIGITS_32 } from './pixel-digits-32.js';

const HERE = path.dirname(fileURLToPath(import.meta.url));
const ROOT = path.join(HERE, '..');
const DEFAULT_FONT = path.join(ROOT, '..', 'firmware', 'components', 'xiaozhi_fonts', 'src', 'SourceHanSansSC_Regular_slim.c');
const DEFAULT_SNAPSHOT = path.join(os.homedir(), '.cache', 'zectrix-usage-hub', 'snapshot.json');

const W = 400;
const H = 300;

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

// ---------- 画布 ----------
const ink = new Uint8Array(W * H); // 1 = 黑

function px(x, y, v = 1) {
  const xi = Math.round(x);
  const yi = Math.round(y);
  if (xi < 0 || yi < 0 || xi >= W || yi >= H) return;
  ink[yi * W + xi] = v;
}

function fillRect(x, y, w, h, v = 1) {
  // 坐标必须取整：写 Uint8Array[小数下标] 是静默无效的，
  // 柱状图按 12.17px 间距铺开时曾整排画不出来
  const x0 = Math.round(x);
  const y0 = Math.round(y);
  const w0 = Math.round(w);
  const h0 = Math.round(h);
  for (let yy = Math.max(0, y0); yy < Math.min(H, y0 + h0); yy += 1) {
    for (let xx = Math.max(0, x0); xx < Math.min(W, x0 + w0); xx += 1) ink[yy * W + xx] = v;
  }
}

const hline = (x, y, w) => fillRect(x, y, w, 1);

// ---------- 图标（1bpp 下只用几何形状，复杂图形会糊成黑块）----------
/** 三层堆叠：代表缓存/存储 */
function iconStack(x, y) {
  fillRect(x, y, 8, 2);
  fillRect(x, y + 3, 8, 2);
  fillRect(x, y + 6, 8, 2);
}

/** 实心三角：代表峰值 */
function iconTriangle(x, y) {
  for (let r = 0; r < 4; r += 1) {
    const w = r * 2 + 1;
    fillRect(x + (7 - w) / 2, y + r, w, 1);
  }
}

// ---------- 大号数字（montserrat 阈值化点阵）----------
/**
 * 画一串数字字母，底边对齐到 bottomY。
 * 数字用 LVGL 的 montserrat（48px / 32px）按 50% 阈值二值化，
 * 比把 16px 中文里的「2」放大三倍平滑得多。
 */
function drawDigitText(x, bottomY, str, table, { align = 'left' } = {}) {
  const glyphs = [...str].map((ch) => table.glyphs[ch]).filter(Boolean);
  const total = [...str].reduce((w, ch) => w + ((table.glyphs[ch]?.adv ?? 0) / 16), 0);
  let penX = align === 'right' ? x - total : x;
  for (const ch of str) {
    const g = table.glyphs[ch];
    if (!g) { penX += 8; continue; }
    const top = Math.round(bottomY - g.h + 1);
    for (let y = 0; y < g.h; y += 1) {
      const row = g.rows[y];
      for (let i = 0; i < g.w; i += 1) if (row[i] === '1') px(penX + g.ox + i, top + y);
    }
    penX += Math.round(g.adv / 16);
  }
  return Math.round(total);
}

/** 手绘 ¥：montserrat 子集里没有这个字符，用几何笔画拼一个（笔画粗细对齐数字） */
function drawYen(x, bottomY, h) {
  const w = 17;
  const top = bottomY - h + 1;
  const midY = top + Math.round(h * 0.44);
  const arm = Math.max(2, midY - top);
  for (let i = 0; i < arm; i += 1) {
    const y = top + i;
    const dx = Math.round((i * (w - 4)) / (2 * arm));
    fillRect(x + dx, y, 3, 1);
    fillRect(x + w - 3 - dx, y, 3, 1);
  }
  fillRect(x + Math.round(w / 2) - 1, midY, 3, bottomY - midY + 1);
  fillRect(x, midY + 2, w, 2);
  fillRect(x, midY + 6, w, 2);
}

// ---------- 文本 ----------
let FONT = null;

const glyphOf = (ch) => FONT.glyph(ch);

/** 字形位图里最后一行有墨的行号：字模上下带空白行，按盒子对齐会差几像素 */
function inkBottomRow(g) {
  for (let y = g.h - 1; y >= 0; y -= 1) {
    for (let x = 0; x < g.w; x += 1) if (glyphPixel(g, x, y)) return y;
  }
  return g.h - 1;
}

/** 一段文字按给定 top 画完后，墨迹最低的像素行 */
function inkBottomY(str, top, scale = 1) {
  const base = FONT.lineHeight - FONT.baseLine;
  let best = -Infinity;
  for (const ch of str) {
    const g = glyphOf(ch);
    if (!g) continue;
    const y = top + (base - g.h - g.oy) * scale + inkBottomRow(g) * scale + (scale - 1);
    if (y > best) best = y;
  }
  return best;
}

/**
 * 让一段字的「墨迹底边」落在 bottomY：字模盒子比墨迹高，按 top 对齐会差几像素。
 */
function drawTextBottom(x, bottomY, str, opts = {}) {
  const probe = inkBottomY(str, 0, opts.scale ?? 1);
  return drawText(x, bottomY - probe, str, opts);
}

/** LVGL 的 adv_w 是 16 倍精度；返回像素宽度（不取整，避免累积误差） */
const advanceOf = (ch, scale = 1) => {
  const g = glyphOf(ch);
  return ((g ? g.adv : 128) / 16) * scale;
};

function textWidth(str, scale = 1) {
  let w = 0;
  for (const ch of str) w += advanceOf(ch, scale);
  return w;
}

/**
 * 在 (x, top) 画一行字，top 是行框顶部（16px 行高）。
 * 定位公式照搬 LVGL：字形顶部 = 行顶 + (line_height - base_line) - box_h - ofs_y。
 *
 * mode: 'ink' 画黑字（默认）；'paper' 在白底上挖字（用于反白条）。
 */
function drawText(x, top, str, { scale = 1, align = 'left', mode = 'ink' } = {}) {
  const width = textWidth(str, scale);
  const startX = align === 'right' ? x - width : align === 'center' ? x - width / 2 : x;
  const inkValue = mode === 'ink' ? 1 : 0;
  let penX = startX;
  const baseOffset = (FONT.lineHeight - FONT.baseLine) * scale;

  for (const ch of str) {
    const g = glyphOf(ch);
    if (!g) { penX += advanceOf(ch, scale); continue; }
    const gx0 = Math.round(penX + g.ox * scale);
    const gy0 = Math.round(top + baseOffset - g.h * scale - g.oy * scale);
    for (let yy = 0; yy < g.h * scale; yy += 1) {
      const sy = Math.floor(yy / scale);
      for (let xx = 0; xx < g.w * scale; xx += 1) {
        if (glyphPixel(g, Math.floor(xx / scale), sy)) px(gx0 + xx, gy0 + yy, inkValue);
      }
    }
    penX += advanceOf(ch, scale);
  }
  return width;
}
// ---------- 圆环 ----------
/**
 * 两段式环形图。主扇区实心黑，次扇区 50% 粗网点（2×2 方块棋盘），
 * 两段之间留约 2px 白缝，内外边缘各描 1px 圈，保证轮廓是干净的正圆。
 */
function donut(cx, cy, rOuter, rInner, mainRatio) {
  const start = -Math.PI / 2; // 12 点起，顺时针
  const twoPi = Math.PI * 2;
  const split = start + mainRatio * twoPi;
  const gapRad = 2 / Math.max(1, rOuter); // 约 2px 的白缝

  for (let y = -rOuter; y <= rOuter; y += 1) {
    for (let x = -rOuter; x <= rOuter; x += 1) {
      const d2 = x * x + y * y;
      if (d2 > rOuter * rOuter || d2 < rInner * rInner) continue;

      // 归一化到 [0, 2π)，以 12 点方向为 0
      let norm = (Math.atan2(y, x) - start) % twoPi;
      if (norm < 0) norm += twoPi;
      let splitNorm = (mainRatio * twoPi) % twoPi;

      // 分界白缝（首尾相接处也要留，主扇区不是满圆时）
      const d = Math.min(Math.abs(norm - splitNorm), twoPi - Math.abs(norm - splitNorm));
      const nearEdge = d < gapRad || (mainRatio < 0.999 && Math.abs(norm - twoPi) < gapRad);
      if (nearEdge) continue;

      if (norm < splitNorm) px(cx + x, cy + y, 1);
      else if (((x >> 1) + (y >> 1)) % 2 === 0) px(cx + x, cy + y, 1);
    }
  }

  // 轮廓：外圈与内圈各描 1px
  const mid = (rOuter + rInner) / 2;
  for (let a = 0; a < 360; a += 1) {
    const rad = (a * Math.PI) / 180;
    px(cx + Math.cos(rad) * rOuter, cy + Math.sin(rad) * rOuter, 1);
    px(cx + Math.cos(rad) * rInner, cy + Math.sin(rad) * rInner, 1);
  }
  void mid;
}

// ---------- 数据格式化 ----------
const fmtTokens = (n) => (n == null ? '-' : n >= 1e8 ? `${(n / 1e8).toFixed(2)}亿` : n >= 1e4 ? `${Math.round(n / 1e4)}万` : String(Math.round(n)));
const fmtMoney = (n) => (n == null ? '-' : `¥${n.toFixed(2)}`);
const WEEK = ['日', '一', '二', '三', '四', '五', '六'];
const pad2 = (n) => String(n).padStart(2, '0');

// ---------- PNG（1bit 灰度）----------
const CRC_TABLE = (() => {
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
  for (let i = 0; i < buf.length; i += 1) c = CRC_TABLE[(c ^ buf[i]) & 0xff] ^ (c >>> 8);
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

function encodePng(inkPixels) {
  const rowBytes = W / 8;
  const raw = Buffer.alloc((rowBytes + 1) * H);
  for (let y = 0; y < H; y += 1) {
    const rowStart = y * (rowBytes + 1);
    raw[rowStart] = 0; // filter: none
    for (let x = 0; x < W; x += 1) {
      // PNG 灰度 1bit：0 = 黑，1 = 白
      if (!inkPixels[y * W + x]) raw[rowStart + 1 + (x >> 3)] |= 0x80 >> (x & 7);
    }
  }

  const ihdr = Buffer.alloc(13);
  ihdr.writeUInt32BE(W, 0);
  ihdr.writeUInt32BE(H, 4);
  ihdr[8] = 1; // bit depth
  ihdr[9] = 0; // grayscale
  return Buffer.concat([
    Buffer.from([0x89, 0x50, 0x4e, 0x47, 0x0d, 0x0a, 0x1a, 0x0a]),
    chunk('IHDR', ihdr),
    chunk('IDAT', deflateSync(raw, { level: 9 })),
    chunk('IEND', Buffer.alloc(0)),
  ]);
}

// ---------- 版面 ----------
function render(s, { heroScale = 3, statusBar = true } = {}) {
  ink.fill(0);
  const d = new Date(s.generatedAt);

  // 全局栅格：左边界 8、右边界 392、右栏起点 204
  const M = 8;
  const COL2 = 204;
  const RIGHT = W - M;

  // ① 状态行：日期 · 时间 · Wi-Fi · 电量（右边界统一收在 392）
  //
  // 两种归属，取决于谁在画这一屏：
  //   statusBar=true（默认）—— 走云端推送的老路子：整张图推给设备，设备自己
  //     画不了时间/电量/Wi-Fi（这些值不在图片里），所以只留日期和「这份数据
  //     是什么时候的」，不画时钟（推一次就定格，看着像实时其实早就不动）。
  //   statusBar=false —— 固件自己画状态栏：时间来自 RTC/NTP、电量来自 ADC、
  //     Wi-Fi 来自驱动，都是真值，这一条就留给固件，别把假的烘进图里。
  // 无论哪种，反白条都保留：它和下面内容区分开，也省掉一条分隔线。
  if (statusBar) {
    fillRect(0, 0, W, 24);
    drawText(8, 4, `${d.getMonth() + 1}/${d.getDate()} 周${WEEK[d.getDay()]}`, { mode: 'paper' });
    drawText(RIGHT, 4, `更新 ${pad2(d.getHours())}:${pad2(d.getMinutes())}`, { mode: 'paper', align: 'right' });
  }

  // ② 今日用量 / 今日费用：两栏以 200 为界，标签与数字都各自左对齐，
  //    这样左右两栏的起点在同一套垂直线上，不会一边左对齐一边右对齐
  // 缓存命中率回到费用那一栏（和最初那版一致）：费用数字下面单独一行
  const side = (s.today.cacheRead ?? 0) + (s.today.input ?? 0);
  const hitPct = side ? Math.round((s.today.cacheRead / side) * 100) : 0;
  // 整个区块只保留一个标题（中文，与设备自带界面的字体风格一致）：
  // 右边的金额带 ¥、左边带 token 单位，所以不再各写一遍标签
  drawText(M, 38, '今日用量');

  const total = s.today.total ?? 0;
  const heroText = total >= 1e8 ? (total / 1e8).toFixed(2) : (total / 1e4).toFixed(1);
  const heroUnit = total >= 1e8 ? '亿 token' : '万 token';
  const HERO_BOTTOM = 97;      // 主数字的墨迹底边，也是这一栏所有小字共用的对齐线
  const heroW = drawDigitText(M, HERO_BOTTOM, heroText, DIGITS_48);
  drawTextBottom(M + heroW + 6, HERO_BOTTOM, heroUnit);

  // 费用低一档：32px 数字；¥ 是手绘的（montserrat 子集里没有），高度与数字一致
  const moneyDigits = fmtMoney(s.today.costCny).replace('¥', '');
  const moneyW = [...moneyDigits].reduce((w, ch) => w + (DIGITS_32.glyphs[ch]?.adv ?? 0) / 16, 0);
  const yenW = 17;
  const MONEY_BOTTOM = 80;   // 金额独占一层，缓存行在它下面，两者不抢同一行
  const moneyX = RIGHT - Math.round(moneyW) - yenW - 3;
  drawYen(moneyX, MONEY_BOTTOM, DIGITS_32.glyphs['0'].h);
  drawDigitText(moneyX + yenW + 3, MONEY_BOTTOM, moneyDigits, DIGITS_32);

  // 缓存行跟着金额一起右对齐，底边同样落在 HERO_BOTTOM 上
  const pctText = `${hitPct}%`;
  drawTextBottom(RIGHT, HERO_BOTTOM, pctText, { align: 'right' });
  iconStack(RIGHT - textWidth(pctText) - 12, HERO_BOTTOM - 11);
  hline(0, 112, W);

  // ③ 当日分段：柱状图在左（8..300），峰值文字在右（312..392）竖排两行，
  //    两者同属一个区块、共用一条基线，图下方标 0/6/12/18/23 时刻度
  const chartLeft = M;
  const chartRight = 300;
  const slot = (chartRight - chartLeft) / 24;
  const barBottom = 172;
  const barMaxH = 40;
  const peak = Math.max(1, ...s.hourly.map((h) => h.total));
  s.hourly.forEach((h, i) => {
    if (!h.total) return;
    const bh = Math.max(2, Math.round((h.total / peak) * barMaxH));
    const bw = Math.max(2, Math.round(slot * 0.7));
    fillRect(chartLeft + i * slot, barBottom - bh, bw, bh);
  });
  [0, 6, 12, 18, 23].forEach((hr) => {
    drawText(chartLeft + hr * slot + slot / 2, barBottom + 4, String(hr), { align: 'center' });
  });

  // 峰值文字：右边缘与页面右边距（392）对齐，三行底部与柱子基线（barBottom）齐平。
  // 右对齐是为了和右侧模型进度条的收尾线落在同一条竖线上。
  const peakTime = `${pad2(s.peakHour.hour)}:00`;
  const peakW = 7 + 4 + textWidth(peakTime);
  const peakTop = barBottom - 34; // 两行 16px 字，底部与柱子基线齐平
  iconTriangle(RIGHT - peakW, peakTop + 6);
  drawText(RIGHT, peakTop, peakTime, { align: 'right' });
  drawText(RIGHT, peakTop + 17, fmtTokens(s.peakHour.total), { align: 'right' });
  hline(0, 198, W);

  // ④ 左栏：分机环形图 + 图例；右栏：模型分布。
  //    三行内容按同一套行高（20px）起点对齐：204 / 224 / 244
  const sectionTop = 204;
  const rowH = 20;
  const sectionBottom = sectionTop + rowH * 3; // 264

  const nodes = [...(s.nodes ?? [])].sort((a, b) => b.shareToday - a.shareToday);
  const mainShare = nodes.length ? nodes[0].shareToday : 1;
  const donutCy = sectionTop + (sectionBottom - sectionTop) / 2; // 234，三行区域的纵向中点
  donut(38, donutCy, 28, 18, Math.min(1, Math.max(0, mainShare)));
  drawText(38, donutCy - 8, `${Math.round(mainShare * 100)}%`, { align: 'center' });

  // 图例：两行分别对齐右栏的第 1、2 行（204 / 224），色块在行内垂直居中
  nodes.slice(0, 2).forEach((n, i) => {
    const top = sectionTop + i * rowH;
    const swY = top + 4;
    if (i === 0) fillRect(80, swY, 8, 8);
    else {
      for (let yy = 0; yy < 8; yy += 1) {
        for (let xx = 0; xx < 8; xx += 1) if (((xx >> 1) + (yy >> 1)) % 2 === 0) px(80 + xx, swY + yy);
      }
    }
    drawText(93, top, `${(n.label ?? '').replace(' Pro', '')} ${Math.round(n.shareToday * 100)}%`);
  });

  // 模型分布：按「用量」（token 总数）排，不是按花费——Opus 贵但量小，
  // 指数会误读。同名系列（deepseek-v4.1-flash / -free / -1017）先合并再排。
  const familyName = (name) => name.split('-').slice(0, 2).join('-');
  const merged = new Map();
  for (const m of s.models ?? []) {
    const key = familyName(m.model);
    const cur = merged.get(key) ?? { name: key, total: 0, costCny: 0 };
    cur.total += m.total ?? 0;
    cur.costCny += m.costCny ?? 0;
    merged.set(key, cur);
  }
  const allModels = [...merged.values()].sort((a, b) => b.total - a.total);
  const topModels = allModels.slice(0, 3);
  // 分母用全部模型的总量，条形长度才等于「占今天的真实比例」
  const modelSum = allModels.reduce((a, m) => a + m.total, 0) || 1;
  const nameX = COL2;
  const barX = 330;
  const barW = RIGHT - barX;   // 62，贴着右边界收尾
  const barH = 8;
  topModels.forEach((m, i) => {
    const top = sectionTop + i * rowH;
    const pct = m.total / modelSum;
    drawText(nameX, top, m.name);
    // 描边矩形做轨道 + 实心填充做占比：1bpp 下靠边框才能看清条形的起止
    for (let x = barX; x <= barX + barW; x += 1) { px(x, top + 4); px(x, top + 4 + barH); }
    for (let y = top + 4; y <= top + 4 + barH; y += 1) { px(barX, y); px(barX + barW, y); }
    fillRect(barX + 1, top + 5, Math.max(2, Math.round(pct * (barW - 1))), barH - 1);
  });
  hline(0, 268, W);

  // ⑤ 底行：工具占比，标题省掉（缓存命中已经并进顶部「今日用量」那一行）；
  //    有节点不可达时改成反白告警条
  const failed = s.failedNodes ?? [];
  if (failed.length) {
    fillRect(0, 268, W, H - 268);
    drawText(M, 276, `${failed.map((f) => f.label).join('/')} 不可达，本屏仅含其余机器`, { mode: 'paper' });
  } else {
    const tools = (s.tools ?? []).slice(0, 2);
    const sum = (s.tools ?? []).reduce((a, t) => a + t.total, 0) || 1;
    const toolText = tools.length
      ? tools.map((t) => `${t.label ?? t.source} ${Math.round((t.total / sum) * 100)}%`).join(' · ')
      : '';
    drawText(M, 276, toolText);
    // 月累计靠右收尾，和上面几栏的右边界对齐；太挤时退成「月 xx」
    const monthFull = `月总量 ${fmtTokens(s.monthToDate?.total)}`;
    const monthShort = `月 ${fmtTokens(s.monthToDate?.total)}`;
    const monthText = M + textWidth(toolText) + 12 <= RIGHT - textWidth(monthFull) ? monthFull : monthShort;
    drawText(RIGHT, 276, monthText, { align: 'right' });
  }
}

// ---------- 对外入口 ----------
/**
 * 生成一帧面板 PNG。给定时任务复用，不经过命令行。
 * @returns {{ png: Buffer, width: number, height: number }}
 */
export function buildPanel({
  snapshotFile = DEFAULT_SNAPSHOT,
  fontFile = DEFAULT_FONT,
  heroScale = 3,
  statusBar = true,
} = {}) {
  FONT = parseLvglFont(readFileSync(fontFile, 'utf8'));
  const snapshot = JSON.parse(readFileSync(snapshotFile, 'utf8'));
  render(snapshot, { heroScale, statusBar });
  return { png: encodePng(ink), width: W, height: H };
}

// ---------- 命令行 ----------
const isMain = process.argv[1] && path.resolve(process.argv[1]) === fileURLToPath(import.meta.url);
if (isMain) {
  const args = parseArgs(process.argv.slice(2));
  const out = path.resolve(args.out ?? 'panel.png');
  const fontFile = path.resolve(args.font ?? DEFAULT_FONT);
  const snapshotFile = path.resolve(args.snapshot ?? DEFAULT_SNAPSHOT);

  const { png, width, height } = buildPanel({
    snapshotFile,
    fontFile,
    heroScale: Number(args['hero-scale'] ?? 3),
  });

  mkdirSync(path.dirname(out), { recursive: true });
  writeFileSync(out, png);
  console.log(`✓ ${out}  ${width}×${height} 1bpp  ${(png.length / 1024).toFixed(1)} KB  （字体：${path.basename(fontFile)}）`);
}