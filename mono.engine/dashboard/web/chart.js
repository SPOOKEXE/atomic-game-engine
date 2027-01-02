// Line graphs over the last minutes, small and many. The cursor of one shows in all of them.
import { el, put, num, mark, canvas2d, roundStep } from "./util.js";

const HEIGHT = 96, BOTTOM = 16, LEFT = 58;
// A line goes on over a pause this long. Beyond it the program stood still, and the gap says so.
const BRIDGED_SECONDS = 1.1;
const charts = new Set();
let cursor = null; // a share of the width, 0 to 1

const setCursor = at => { cursor = at; for (const c of charts) c.follow(); };

export class Chart {
	/// series: [{ at, label, color }], where `at` is a place in a point. show(value) writes a figure, and binary says that it counts bytes.
	constructor(title, series, show = num, binary = false) {
		Object.assign(this, { title, series, show, binary, points: [], used: [] });
		this.head = el("div", { class: "head" });
		this.canvas = el("canvas");
		this.line = el("div", { class: "line" });
		this.box = el("div", { class: "box" }, this.canvas, this.line);
		this.root = el("div", { class: "chart", style: "display:none" }, this.head, this.box);
		this.box.onmousemove = e => {
			const width = this.box.clientWidth - LEFT, x = e.clientX - this.box.getBoundingClientRect().left - LEFT;
			setCursor(x < 0 || !width ? null : Math.min(1, x / width));
		};
		this.box.onmouseleave = () => setCursor(null);
		charts.add(this);
	}
	destroy() { charts.delete(this); }

	/// points: rows with the time in seconds first. A series without one value is left out.
	set(points) {
		this.points = points;
		this.used = this.series.filter(s => points.some(p => p[s.at] != null));
		this.root.style.display = this.used.length ? "" : "none";
		if (this.used.length) this.draw();
	}
	draw() {
		const width = this.box.clientWidth, g = canvas2d(this.canvas, width, HEIGHT);
		if (!g) return;
		const { points, used } = this, end = points.at(-1)[0], start = points[0][0], span = Math.max(0.001, end - start);
		let most = 0;
		for (const p of points) for (const s of used) if (p[s.at] > most) most = p[s.at];
		const top = most > 0 ? most * 1.08 : 1, high = HEIGHT - BOTTOM, room = width - LEFT;
		const x = t => LEFT + (t - start) / span * room, y = v => high - v / top * (high - 4);
		g.font = "10px system-ui, sans-serif"; g.strokeStyle = "#1f1f23"; g.fillStyle = "#a1a1aa"; g.lineWidth = 1;
		g.beginPath();
		const step = roundStep(top / 3, this.binary);
		g.textAlign = "right"; g.textBaseline = "middle";
		for (let v = 0; v <= top; v += step) {
			const at = Math.round(y(v)) + 0.5;
			g.moveTo(LEFT, at); g.lineTo(width, at);
			g.fillText(this.show(v), LEFT - 4, Math.max(6, at));
		}
		const every = [1, 2, 5, 10, 30, 60, 120, 300].find(s => span / s <= room / 60) ?? 600;
		g.textBaseline = "alphabetic";
		for (let back = 0; back <= span; back += every) {
			const at = Math.round(x(end - back)) - 0.5;
			g.moveTo(at, 0); g.lineTo(at, high);
			g.textAlign = back ? "center" : "right";
			if (at > LEFT + 14 || !back) g.fillText(!back ? "now" : back % 60 ? `-${back} s` : `-${back / 60} min`, at, HEIGHT - 4);
		}
		g.stroke();
		g.lineWidth = 1.5; g.lineJoin = "round";
		for (const s of used) {
			g.strokeStyle = s.color;
			g.beginPath();
			let before = -Infinity;
			for (const p of points) {
				const v = p[s.at];
				if (v == null) continue;
				if (p[0] - before <= BRIDGED_SECONDS) g.lineTo(x(p[0]), y(v)); else { g.moveTo(x(p[0]), y(v)); g.lineTo(x(p[0]) + 0.5, y(v)); }
				before = p[0];
			}
			g.stroke();
		}
		this.follow();
	}
	follow() {
		if (!this.used.length) return;
		const { points } = this;
		let at = points.length - 1;
		this.line.style.display = cursor == null ? "none" : "block";
		if (cursor != null) {
			const start = points[0][0], wanted = start + cursor * (points[at][0] - start);
			// The points come four a second, but not when the program stood still.
			while (at > 0 && points[at][0] > wanted) at--;
			this.line.style.transform = `translateX(${Math.round(LEFT + cursor * (this.box.clientWidth - LEFT))}px)`;
		} else {
			// The newest that is known, as the card and the threads answer less often.
			while (at > 0 && this.used.every(s => points[at][s.at] == null)) at--;
		}
		put(this.head, el("b", {}, this.title), this.used.map(s => el("span", {}, this.used.length > 1 ? mark(s.color) : null, `${s.label} ${points[at][s.at] == null ? "-" : this.show(points[at][s.at])}`.trim())));
	}
}

/// A line without axes for a table's cell.
export const sparkline = (values, color, top) => {
	const canvas = el("canvas", { style: "width:120px;height:16px;display:inline-block;vertical-align:middle" });
	const g = canvas2d(canvas, 120, 16), known = values.filter(v => v != null);
	const most = Math.max(top ?? 0, ...known, 1e-9);
	g.strokeStyle = color;
	g.beginPath();
	let open = false;
	values.forEach((v, i) => {
		if (v == null) { open = false; return; }
		const x = i / Math.max(1, values.length - 1) * 119 + 0.5, y = 15 - v / most * 14;
		if (open) g.lineTo(x, y); else g.moveTo(x, y);
		open = true;
	});
	g.stroke();
	return canvas;
};
