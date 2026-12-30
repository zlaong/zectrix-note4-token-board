#!/usr/bin/env python3
"""把一份设备契约 JSON 转成 C++ 初始化代码，供主机端界面预览使用。

    node -e "..." > /tmp/device.json      # 或直接 curl 本机预览服务
    python3 sim/host/gen_snapshot.py /tmp/device.json

输出 sim/host/host_snapshot.h（只有一个 FillSnapshot 函数）。
为什么不在 C++ 里解析 JSON：主机端没有 cJSON，为了截图再引一个 JSON 库不值当。
"""
import json
import sys

FMT = chr(34) + '%s' + chr(34)   # 生成 "%s" 这个 C 字符串
SRC = sys.argv[1] if len(sys.argv) > 1 else "/tmp/device.json"
OUT = sys.argv[2] if len(sys.argv) > 2 else "sim/host/host_snapshot.h"

d = json.load(open(SRC, encoding="utf-8"))
today = d.get("today", {})
month = d.get("month", {})
peak = d.get("peak", {})


def cstr(s):
    out = []
    for ch in str(s):
        b = ch.encode("utf-8")
        out.append("".join(f"\\x{x:02x}" for x in b))
    return '"' + "".join(out) + '"'


lines = []
lines.append("// 由 sim/host/gen_snapshot.py 生成，不要手改")
lines.append("#pragma once")
lines.append('#include <cstdio>')
lines.append('#include "zx_net.h"')
lines.append("")
lines.append("inline void FillSnapshot(ZxSnapshot* d) {")
lines.append(f"    d->at = {int(d.get('at', 0))};")
lines.append(f"    d->today_total = {today.get('total', 0)};")
lines.append(f"    d->today_cost = {today.get('cost', 0)};")
lines.append(f"    d->today_cache = {today.get('cache', 0)};")
lines.append(f"    d->today_input = {today.get('input', 0)};")
lines.append(f"    d->today_output = {today.get('output', 0)};")
lines.append(f"    d->today_events = {int(today.get('events', 0))};")
lines.append(f"    d->today_prev = {today.get('prev', 0)};")

for i, v in enumerate((d.get("hourly") or [])[:24]):
    lines.append(f"    d->hourly[{i}] = {v};")

lines.append(f"    d->peak_hour = {int(peak.get('hour', 0))};")
lines.append(f"    d->peak_total = {peak.get('total', 0)};")
lines.append(f"    d->month_total = {month.get('total', 0)};")
lines.append(f"    d->month_cost = {month.get('cost', 0)};")
lines.append(f"    d->month_input = {month.get('input', 0)};")
lines.append(f"    d->month_output = {month.get('output', 0)};")
lines.append(f"    d->month_cache = {month.get('cache', 0)};")
lines.append(f"    d->month_budget = {month.get('budget', 0)};")

days = month.get("days") or []
for i, day in enumerate(days[:31]):
    lines.append(f"    d->days[{i}].d = {int(day.get('d', 0))};")
    lines.append(f"    d->days[{i}].t = {day.get('t', 0)};")
lines.append(f"    d->day_count = {len(days[:31])};")

for i, r in enumerate((d.get("recent") or [])[:28]):
    lines.append(f"    d->recent[{i}].d = {int(r.get('d', 0))};")
    lines.append(f"    d->recent[{i}].m = {int(r.get('m', 0))};")
    lines.append(f"    d->recent[{i}].t = {r.get('t', 0)};")
    lines.append(f"    d->recent[{i}].c = {r.get('c', 0)};")
    lines.append(f"    snprintf(d->recent[{i}].model, sizeof(d->recent[{i}].model), "
                 f"{FMT}, {cstr(r.get('model', ''))});")
lines.append(f"    d->recent_count = {len((d.get('recent') or [])[:28])};")

for i, n in enumerate((d.get("nodes") or [])[:6]):
    lines.append(f"    snprintf(d->nodes[{i}].label, sizeof(d->nodes[{i}].label), %s, "
                 f"{cstr(n.get('label', ''))});")
    lines.append(f"    d->nodes[{i}].today = {n.get('today', 0)};")
    lines.append(f"    d->nodes[{i}].share = {n.get('share', 0)};")
    lines.append(f"    d->nodes[{i}].month = {n.get('month', 0)};")
    lines.append(f"    d->nodes[{i}].cost = {n.get('cost', 0)};")
    lines.append(f"    d->nodes[{i}].cost_month = {n.get('costMonth', 0)};")
    lines.append(f"    d->nodes[{i}].events = {int(n.get('events', 0))};")
    lines.append(f"    snprintf(d->nodes[{i}].tool, sizeof(d->nodes[{i}].tool), %s, "
                 f"{cstr(n.get('tool', ''))});")
lines.append(f"    d->node_count = {len((d.get('nodes') or [])[:6])};")


def fill_name_value(field, count_field, items, limit=4):
    out = []
    for i, m in enumerate(items[:limit]):
        out.append(f"    snprintf(d->{field}[{i}].label, sizeof(d->{field}[{i}].label), %s, "
                   f"{cstr(m.get('name') or m.get('label') or '')});")
        out.append(f"    d->{field}[{i}].total = {m.get('total', 0)};")
        out.append(f"    d->{field}[{i}].cost = {m.get('cost', 0)};")
        out.append(f"    d->{field}[{i}].cache = {int(m.get('cache', 0))};")
    out.append(f"    d->{count_field} = {len(items[:limit])};")
    return out


lines += fill_name_value("models", "model_count", d.get("models") or [])
lines += fill_name_value("month_models", "month_model_count", d.get("monthModels") or [])
lines += fill_name_value("tools", "tool_count", d.get("tools") or [])

lines.append("}")

text = "\n".join(lines) + "\n"
# 生成器里 %s 是 C 的格式串，必须带引号
text = text.replace(", %s,", ', "%s",')
open(OUT, "w", encoding="utf-8").write(text)
print(f"✓ {OUT}  {len(lines)} 行")