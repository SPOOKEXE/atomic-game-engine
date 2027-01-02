"""The history as one HTML file: no server, no network, nothing to install."""

from __future__ import annotations

import html
import json
from pathlib import Path

import results
from catalogue import Entry

# Figures with a column of their own, in this order.
LINES = (
	("cpu_ms_p50", "CPU ms p50"), ("gpu_ms_p50", "GPU ms p50"), ("cpu_ms_p99", "CPU ms p99"), ("gpu_ms_p99", "GPU ms p99"),
	("fps", "fps"), ("tick_ms_p50", "tick ms p50"), ("tick_ms_p99", "tick ms p99"),
	("upload_bytes_per_frame", "to card a frame"), ("download_bytes_per_frame", "from card a frame"),
	("cpu_allocated_bytes_per_frame", "heap churn a frame"), ("cpu_live_bytes", "heap live"),
	("process_peak_bytes", "process peak"), ("gpu_live_bytes", "card live"), ("draw_calls_per_frame", "draws a frame"),
	("net_sent_bytes_per_second", "sent a second"), ("net_received_bytes_per_second", "received a second"),
)
WIDE, HIGH = 190, 34

STYLE = """
:root{color-scheme:dark}
body{margin:0;background:#000;color:#fff;font:12px/1.4 system-ui,sans-serif}
header{position:sticky;top:0;background:#000;border-bottom:1px solid #1f1f23;padding:8px 12px;display:flex;gap:12px;align-items:center;z-index:2}
input{background:#0a0a0a;color:#fff;border:1px solid #1f1f23;border-radius:2px;padding:4px 8px;font:inherit;width:240px}
input:focus{outline:1px solid #7dd3fc}
header span,.about,th,small{color:#a1a1aa}
table{border-collapse:collapse;width:100%}
th,td{border-bottom:1px solid #1f1f23;padding:4px 8px;text-align:left;vertical-align:top;font-variant-numeric:tabular-nums;white-space:nowrap}
th{position:sticky;top:41px;background:#000;font-weight:400}
td:first-child{white-space:normal;max-width:220px}
td{font-family:ui-monospace,monospace;font-size:11px}
svg{display:block}
polyline{fill:none;stroke:#a1a1aa;stroke-width:1}
circle{fill:#fff}circle:hover{fill:#7dd3fc}
line{stroke:#3f3f46;stroke-dasharray:2 2}
#seen{position:fixed;left:0;right:0;bottom:0;background:#0a0a0a;border-top:1px solid #1f1f23;padding:6px 12px;font:11px ui-monospace,monospace;white-space:pre;min-height:16px}
main{padding-bottom:40px;overflow-x:auto}
"""
SCRIPT = """
const seen=document.getElementById('seen'),find=document.getElementById('find');
document.addEventListener('pointerover',e=>{const c=e.target.closest('circle');if(c)seen.textContent=RUNS[c.dataset.r]+'  '+c.dataset.v});
document.addEventListener('focusin',e=>{const c=e.target.closest('circle');if(c)seen.textContent=RUNS[c.dataset.r]+'  '+c.dataset.v});
find.addEventListener('input',()=>{const w=find.value.toLowerCase();
for(const r of document.querySelectorAll('tbody tr'))r.hidden=!r.dataset.id.includes(w)});
"""


def chart(points: list[tuple[int, float]], breaks: list[int], count: int, name: str, first: int) -> str:
	"""One figure over the runs of an entry. A dashed line stands where runs stop being comparable."""
	unit = results.figure(name).unit
	low, high = min(value for _, value in points), max(value for _, value in points)
	# The scale starts at zero unless that would hide a change that is judged.
	base = 0.0 if high == low or low < 0.5 * high else low - (high - low) * 0.2
	across = lambda at: 4 + (WIDE - 8) * (at / (count - 1) if count > 1 else 0.5)
	down = lambda value: HIGH - 4 - (HIGH - 8) * ((value - base) / (high - base) if high > base else 0.5)
	parts = [f'<line x1="{across(at - 0.5):.1f}" x2="{across(at - 0.5):.1f}" y1="0" y2="{HIGH}"/>' for at in breaks]
	edges = [0, *breaks, count]
	for start, end in zip(edges, edges[1:]):
		inside = [f"{across(at):.1f},{down(value):.1f}" for at, value in points if start <= at < end]
		if len(inside) > 1:
			parts.append(f'<polyline points="{" ".join(inside)}"/>')
	parts += [
		f'<circle cx="{across(at):.1f}" cy="{down(value):.1f}" r="2.5" tabindex="0" data-r="{first + at}" '
		f'data-v="{html.escape(name)} {html.escape(results.show(value, unit))}"/>' for at, value in points
	]
	return f'<svg width="{WIDE}" height="{HIGH}">{"".join(parts)}</svg>'


def write(path: Path, rows: list[dict], known: dict[str, Entry]) -> str:
	"""Writes the page and says where it is. Failed runs are left out, and so are the times of void ones."""
	now_called = {old: entry.id for entry in known.values() for old in entry.was}
	by_id: dict[str, list[dict]] = {}
	for row in rows:
		if not row["failed"]:
			by_id.setdefault(now_called.get(row["id"], row["id"]), []).append(row)
	said: list[str] = []
	body: list[str] = []
	used = [(name, title) for name, title in LINES if any(name in row["values"] for runs in by_id.values() for row in runs)]
	suites = []
	for name, runs in sorted(by_id.items()):
		first = len(said)
		for row in runs:
			said.append(
				f"{row['at'][:16].replace('T', ' ')}  {row['build']}  {row['revision']}{'+' if row['dirty'] else ''}  "
				f"program {row['program']}  scene {row['scene']}{'  void: ' + row['void'] if row['void'] else ''}"
			)
		breaks = [at for at in range(1, len(runs)) if results.comparable(runs[at - 1], runs[at])]
		entry = known.get(name)
		about = html.escape((entry.covers if entry else "") or ("" if entry else "no longer there"))
		if name.startswith("suite."):
			suites.append((name, runs, breaks, first))
			continue
		cells = [f"<td>{html.escape(name)}<br><small>{about}</small></td><td>{len(runs)}</td>"]
		for key, _ in used:
			cells.append(f"<td>{drawn(key, runs, breaks, first)}</td>")
		body.append(f'<tr data-id="{html.escape(name)}">{"".join(cells)}</tr>')
	functions = []
	for name, runs, breaks, first in suites:
		for key in runs[-1]["values"]:
			functions.append(
				f'<tr data-id="{html.escape(name + " " + key[3:].lower())}"><td>{html.escape(name)}</td><td>{len(runs)}</td>'
				f"<td>{html.escape(key[3:])}</td><td>{drawn(key, runs, breaks, first)}</td></tr>"
			)
	heads = "".join(f"<th>{title}</th>" for _, title in used)
	tables = f"<table><thead><tr><th>id</th><th>runs</th>{heads}</tr></thead><tbody>{''.join(body)}</tbody></table>" if body else ""
	if functions:
		tables += (
			"<table><thead><tr><th>suite</th><th>runs</th><th>row</th><th>time</th></tr></thead>"
			f"<tbody>{''.join(functions)}</tbody></table>"
		)
	path.parent.mkdir(parents=True, exist_ok=True)
	path.write_text(
		"<!doctype html><html lang=en><meta charset=utf-8><title>just bench</title>"
		f"<style>{STYLE}</style><header>just bench <input id=find placeholder='filter ids' aria-label='filter ids'>"
		f"<span>{len(said)} runs of {len(by_id)} entries. A dashed line: scene, settings, content or machine changed</span></header>"
		f"<main>{tables or '<p class=about>No run is stored yet.</p>'}</main><div id=seen></div>"
		f"<script>const RUNS={json.dumps(said).replace('</', '<\\/')};{SCRIPT}</script></html>\n",
		encoding="utf-8",
	)
	return f"{path}: {len(said)} runs of {len(by_id)} entries"


def drawn(key: str, runs: list[dict], breaks: list[int], first: int) -> str:
	"""The chart of one figure with its last value, or nothing when no run has it."""
	timed = results.figure(key).kind == "time"
	points = [(at, row["values"][key]) for at, row in enumerate(runs) if key in row["values"] and not (timed and row["void"])]
	if not points:
		return ""
	return results.show(points[-1][1], results.figure(key).unit) + chart(points, breaks, len(runs), key, first)
