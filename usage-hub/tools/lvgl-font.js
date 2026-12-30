/**
 * 解析 LVGL 字体 C 源码（lv_font_fmt_txt 格式），取出字形位图。
 *
 * 用法：
 *   import { parseLvglFont } from './lvgl-font.js';
 *   const font = parseLvglFont(sourceText);
 *   const g = font.glyph('中');   // { w, h, adv, ox, oy, bits: Uint8Array }
 *
 * 之所以自己解析而不是写个小程序：这些字模是设备上正在用的那一份，
 * 抽出来渲染，屏幕上的字就和系统自带界面完全一致（同样的点阵，零抗锯齿）。
 */

/** 从源码里截取 `name[] = { ... };` 的数组体 */
function arrayBody(source, name) {
  const re = new RegExp(`${name}\\s*\\[\\s*\\]\\s*=\\s*\\{([\\s\\S]*?)\\n\\s*\\};`);
  const m = source.match(re);
  if (!m) return null;
  return m[1].replace(/\/\*[\s\S]*?\*\//g, '');
}

function numbers(body) {
  return (body.match(/0x[0-9a-fA-F]+|\d+/g) ?? []).map((v) => Number(v));
}

/** 取字体级参数（line_height / base_line / bpp） */
function metric(source, key, fallback) {
  const m = source.match(new RegExp(`\\.${key}\\s*=\\s*(-?\\d+)`));
  return m ? Number(m[1]) : fallback;
}

export function parseLvglFont(source) {
  const bpp = metric(source, 'bpp', 1);
  const lineHeight = metric(source, 'line_height', 16);
  const baseLine = metric(source, 'base_line', 2);

  const bitmap = Uint8Array.from(numbers(arrayBody(source, 'glyph_bitmap') ?? ''));

  // 字形描述：{ .bitmap_index, .adv_w, .box_w, .box_h, .ofs_x, .ofs_y }
  const glyphs = [];
  const dscRe = /\.bitmap_index\s*=\s*(\d+)\s*,\s*\.adv_w\s*=\s*(-?\d+)\s*,\s*\.box_w\s*=\s*(\d+)\s*,\s*\.box_h\s*=\s*(\d+)\s*,\s*\.ofs_x\s*=\s*(-?\d+)\s*,\s*\.ofs_y\s*=\s*(-?\d+)/g;
  for (const m of source.matchAll(dscRe)) {
    glyphs.push({
      bitmapIndex: Number(m[1]),
      adv: Number(m[2]),
      w: Number(m[3]),
      h: Number(m[4]),
      ox: Number(m[5]),
      oy: Number(m[6]),
    });
  }

  // unicode_list_N：FORMAT0 存的是相对 range_start 的偏移，SPARSE 存的是码点
  const unicodeLists = new Map();
  for (const m of source.matchAll(/unicode_list_(\d+)\s*\[\s*\]\s*=\s*\{([\s\S]*?)\};/g)) {
    unicodeLists.set(`unicode_list_${m[1]}`, numbers(m[2]));
  }

  // glyph_id_ofs_list_N：FORMAT0_FULL / SPARSE_FULL 才有，存「字形号相对 glyph_id_start 的偏移」
  const ofsLists = new Map();
  for (const m of source.matchAll(/glyph_id_ofs_list_(\d+)\s*\[\s*\]\s*=\s*\{([\s\S]*?)\};/g)) {
    ofsLists.set(`glyph_id_ofs_list_${m[1]}`, numbers(m[2]));
  }

  // cmaps：每个块的起始码点、长度、首字形号、类型
  const cmapBlock = source.match(/lv_font_fmt_txt_cmap_t cmaps\[\]\s*=\s*\{([\s\S]*?)\n\};/);
  const cmaps = [];
  if (cmapBlock) {
    for (const m of cmapBlock[1].matchAll(/\{([^{}]*)\}/g)) {
      const body = m[1];
      const pick = (k) => {
        const mm = body.match(new RegExp(`\\.${k}\\s*=\\s*([^,\\n]+)`));
        return mm ? mm[1].trim() : null;
      };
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

  const rowBytes = (w) => Math.ceil((w * bpp) / 8);

  return {
    bpp,
    lineHeight,
    baseLine,
    glyphCount: glyphs.length,
    /** 码点 -> 字形索引 */
    indexOf(cp) {
      for (const cmap of cmaps) {
        const rcp = cp - cmap.start;
        if (rcp < 0 || rcp >= cmap.length) continue;

        const sparse = cmap.type.includes('SPARSE');
        const full = cmap.type.includes('FULL');

        if (!sparse && !full) return cmap.glyphStart + rcp; // FORMAT0_TINY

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

        // FORMAT0_FULL：偏移 0 且不是区间首字符 => 该字缺失
        const ofs = ofsLists.get(cmap.idOfsList);
        if (!ofs) continue;
        const o = ofs[rcp] ?? 0;
        if (o === 0 && cp !== cmap.start) continue;
        return cmap.glyphStart + o;
      }
      return null;
    },
    /**
     * 码点 -> 字形。
     *
     * 注意：这批字模没有 stride 字段（LVGL 旧格式），行与行之间是**连续按位**打包的，
     * 不是每行补到字节边界。所以这里保留「起始位 + 每行 box_w 位」的读法。
     */
    glyph(ch) {
      const cp = ch.codePointAt(0);
      const gi = this.indexOf(cp);
      if (gi == null) return null;
      const d = glyphs[gi];
      if (!d) return null;
      return {
        w: d.w, h: d.h, adv: d.adv, ox: d.ox, oy: d.oy,
        startBit: d.bitmapIndex * 8,
        bitmap,
      };
    },
  };
}

/** 1bpp 字形某个像素是否为墨（行内连续打包） */
export function glyphPixel(g, x, y) {
  if (!g || x < 0 || y < 0 || x >= g.w || y >= g.h) return 0;
  const bit = g.startBit + y * g.w + x;
  const byte = g.bitmap[bit >> 3] ?? 0;
  return (byte >> (7 - (bit & 7))) & 1;
}