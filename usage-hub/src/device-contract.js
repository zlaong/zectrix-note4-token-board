/**
 * 设备契约：下位机要吃的数据长什么样，只在这里定义一次。
 *
 *   Mac mini 推送、本地预览服务、将来的模拟器，全都调这个函数。
 * 改字段等于改固件，必须两边一起动，所以不允许在别处再拼一遍。
 *
 * 设计约束：
 *   - 只留界面用得上的字段，不嵌套超过两层（固件用 cJSON 解析）
 *   - 字段名尽量短，但保持可读（1.3KB 的包，省不出多少，可读性更重要）
 *   - 单位统一：token 用原值，金额用元，时间用毫秒
 */

/** 把逐日总量裁成「本月 1 号到今天」，月页按 x 轴 31 格画柱 */
function monthDays(heatmapPoints, nowMs) {
  const now = new Date(nowMs);
  const monthStart = new Date(now.getFullYear(), now.getMonth(), 1).getTime();
  return (heatmapPoints ?? [])
    .filter((p) => new Date(`${p.date}T00:00:00`).getTime() >= monthStart)
    .map((p) => ({ d: Number(p.date.slice(8, 10)), t: p.total }));
}

/**
 * 单项金额：优先用上游已经算好的人民币值。
 *
 * 上游（token-hub）对不同模型有不同的币种规则（例如 4sapi 中转的 Opus 按人民币
 * 1:1、DeepSeek 按本地分时价），同一周期里美元成本与人民币金额不是固定比例，
 * 所以不能再「按美元占比摊总人民币」——那样 Opus 会被摊到 50 元，实际只有 26 元。
 * 只有上游没给 costCny 时才退回按美元占比分摊。
 */
const moneyOf = (cny, usd, totalUsd, totalCny) => {
  if (Number.isFinite(cny)) return Math.round(cny * 100) / 100;
  return totalUsd > 0 ? Math.round((usd / totalUsd) * totalCny * 100) / 100 : 0;
};

/** 缓存率取整百分比：97 比 0.97 省一个字节，固件也不用再乘 100 */
const cachePct = (cache, total) =>
  total > 0 ? Math.round((cache / total) * 100) : 0;

export function toDeviceSnapshot(raw) {
  const todayUsd = raw.today?.costUsd ?? 0;
  const todayCny = raw.today?.costCny ?? 0;
  const monthUsd = raw.monthToDate?.costUsd ?? 0;
  const monthCny = raw.monthToDate?.costCny ?? 0;

  const shapeModel = (m, totalUsd, totalCny) => ({
    name: m.model,
    total: m.total,
    cost: moneyOf(m.costCny, m.costUsd ?? 0, totalUsd, totalCny),
    cache: cachePct(m.tokensCache ?? 0, m.total ?? 0),
  });

  /**
   * 只保留固件画得下的 3 行：剩下的折成「其他」，保证三行相加 = 周期合计。
   * 上游的月模型只给前 6 名，不折的话三行金额会比总额少一截。
   */
  const shapeModels = (rows, periodTotal, periodCny, totalUsd, totalCny) => {
    const list = (rows ?? [])
      .map((m) => shapeModel(m, totalUsd, totalCny))
      .sort((a, b) => b.total - a.total);
    const MAX_ROWS = 3;
    const shown = list.length > MAX_ROWS ? list.slice(0, MAX_ROWS - 1) : list.slice();
    const seenTokens = shown.reduce((a, m) => a + m.total, 0);
    const seenCost = shown.reduce((a, m) => a + m.cost, 0);
    const restTokens = periodTotal - seenTokens;
    const restCost = periodCny - seenCost;
    if (restTokens > 0 || restCost >= 0.01) {
      shown.push({
        name: '其他',
        total: Math.max(0, restTokens),
        cost: Math.max(0, Math.round(restCost * 100) / 100),
        cache: 0,
      });
    }
    return shown;
  };

  return {
    v: 1,
    at: raw.generatedAt,
    today: {
      total: raw.today.total,
      cost: raw.today.costCny,
      cache: raw.today.cacheRead,
      input: raw.today.input,
      output: raw.today.output,
      events: raw.today.events ?? 0,
      /** 昨天 0 点到当前小时的累计：首页「较昨日」必须按同一时间点比 */
      prev: Math.round(raw.yesterdayToNow ?? 0),
    },
    hourly: (raw.hourly ?? []).map((h) => h.total),
    peak: { hour: raw.peakHour?.hour ?? 0, total: raw.peakHour?.total ?? 0 },
    month: {
      total: raw.monthToDate.total,
      cost: raw.monthToDate.costCny,
      input: raw.monthToDate.input ?? 0,
      output: raw.monthToDate.output ?? 0,
      cache: raw.monthToDate.cacheRead ?? 0,
      /** 预算基线：上一个完整自然月的花费（元）。0 表示没有可用历史 */
      budget: Math.round((raw.prevMonthUsd ?? 0) * (raw.dayCnyRate ?? 1)),
      days: monthDays(raw.heatmap?.points, raw.generatedAt),
    },
    /** 近 28 天逐日（跨月），热力图和「单日最高」用；d = 几号 */
    recent: (raw.heatmap?.points ?? []).slice(-28).map((p) => ({
      d: Number(p.date.slice(8, 10)),
      m: Number(p.date.slice(5, 7)),
      t: p.total,
      c: Math.round((p.costCny ?? 0) * 100) / 100,
      /** 当天主力模型：逐日账单页的「主力模型」列 */
      model: p.model ?? '',
    })),
    nodes: (raw.nodes ?? []).map((n) => ({
      label: n.label,
      today: n.today.total,
      share: n.shareToday,
      month: n.monthToDate.total,
      cost: Math.round((n.today.costCny ?? 0) * 100) / 100,
      costMonth: Math.round((n.monthToDate.costCny ?? 0) * 100) / 100,
      events: n.today.events ?? 0,
      // 主力工具按用量取最大，不能直接取第一条（tools 的排序不保证）
      tool: (n.tools ?? []).reduce((a, b) => (b.total > (a?.total ?? -1) ? b : a), null)?.label ?? '',
    })),
    models: shapeModels(raw.models, raw.today.total, todayCny, todayUsd, todayCny),
    monthModels: shapeModels(
      raw.monthModels,
      raw.monthToDate.total,
      monthCny,
      monthUsd,
      monthCny,
    ),
    tools: (raw.tools ?? []).map((t) => ({
      label: t.label ?? t.source,
      total: t.total,
      cost: t.costCny != null
        ? Math.round(Number(t.costCny) * 100) / 100
        : Math.round((t.costUsd ?? 0) / (todayUsd || 1) * todayCny * 100) / 100,
    })),
  };
}