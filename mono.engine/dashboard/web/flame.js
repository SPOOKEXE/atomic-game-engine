// Draws trees on a canvas: time or memory along one axis, depth along the other.
import { el, ms, num, systemColor, systemName, showTip, canvas2d, roundStep } from "./util.js";

const ROW = 17, LANE = 16, COLUMN = 170, OVERLAP = 0.0005;

export const orders = {
	time: null,
	total: (a, b) => b.total - a.total,
	own: (a, b) => b.self - a.self,
	calls: (a, b) => b.calls - a.calls,
	name: (a, b) => a.name.localeCompare(b.name)
};

const axisTime = (step, t) => num(t, Math.max(0, Math.min(5, -Math.floor(Math.log10(step))))) + " ms";

/* Lays out siblings at their own moment. One that began before its neighbour ended, such as the
   workers of a loop, goes into a track of its own below all the rows of the first. */
const layoutByTime = (nodes, row, lane, boxes) => {
	const tracks = [];
	for (const n of nodes) {
		let track = tracks.find(t => t.end <= n.start + OVERLAP);
		if (!track) tracks.push(track = { nodes: [], end: 0 });
		track.nodes.push(n);
		track.end = n.start + n.total;
	}
	let rows = 0;
	for (const track of tracks) {
		let deepest = 0;
		for (const n of track.nodes) {
			boxes.push({ a: n.start, b: n.start + n.total, row: row + rows, n, lane });
			deepest = Math.max(deepest, 1 + layoutByTime(n.children, row + rows + 1, lane, boxes));
		}
		rows += deepest;
	}
	return rows;
};

/* Lays out siblings side by side. Work of several threads can add up to more than its parent took,
   and is squeezed into its width then. The labels keep the true figure. */
const layoutByOrder = (nodes, compare, x, width, row, lane, boxes) => {
	const sum = nodes.reduce((s, n) => s + n.total, 0);
	const scale = sum > 0 ? Math.min(1, width / sum) : 0;
	let deepest = 0;
	for (const n of compare ? [...nodes].sort(compare) : nodes) {
		const own = n.total * scale;
		boxes.push({ a: x, b: x + own, row, n, lane });
		deepest = Math.max(deepest, 1 + layoutByOrder(n.children, compare, x, own, row + 1, lane, boxes));
		x += own;
	}
	return deepest;
};

export class Flame {
	/// text(value) writes a figure, axis(step, value) one beside the axis, tell(node) the tooltip.
	constructor(select, { text = ms, axis = axisTime, tell = describe, binary = false } = {}) {
		this.canvas = el("canvas");
		this.root = el("div", { class: "plot" }, this.canvas);
		Object.assign(this, { select, text, axisText: axis, tell, binary, boxes: [], lanes: [], vertical: false, words: "", chosen: null, span: 1, view: [0, 1] });
		const c = this.canvas;
		c.onmousemove = e => this.hover(e);
		c.onmouseleave = () => showTip(null, "");
		c.onclick = e => { if (!this.dragged) { const box = this.at(e); if (box) this.zoom(box); } };
		c.ondblclick = () => this.reset();
		c.onmousedown = e => { this.drag = { at: this.along(e), view: [...this.view] }; this.dragged = false; };
		this.up = () => this.drag = null;
		addEventListener("mouseup", this.up);
		c.addEventListener("wheel", e => {
			if (!e.ctrlKey && !e.altKey && !this.vertical && Math.abs(e.deltaY) < Math.abs(e.deltaX)) return this.pan(e, e.deltaX);
			if (e.shiftKey) return; // scrolls the lanes
			e.preventDefault();
			const [a, b] = this.view, x = a + (b - a) * this.along(e), f = Math.exp(e.deltaY * 0.0015);
			this.look(x - (x - a) * f, x + (b - x) * f);
		}, { passive: false });
		this.observer = new ResizeObserver(() => this.draw());
		this.observer.observe(this.root);
	}
	destroy() { removeEventListener("mouseup", this.up); this.observer.disconnect(); showTip(null, ""); }

	/// lanes: [{ name, roots, note }]. With the order `time` a node lies at its moment, with another beside its siblings.
	set(lanes, span, order, keepView) {
		this.boxes = [];
		this.lanes = [];
		this.span = span || 1;
		let row = 0;
		lanes.forEach((lane, index) => {
			const rows = order === "time" ? layoutByTime(lane.roots, row, index, this.boxes) : layoutByOrder(lane.roots, orders[order], 0, Infinity, row, index, this.boxes);
			this.lanes.push({ ...lane, row, rows: Math.max(1, rows) });
			row += Math.max(1, rows);
		});
		this.rows = row;
		if (!keepView) { this.view = [0, this.span]; this.chosen = null; }
		else this.look(...this.view);
		this.draw();
	}
	along(e) { return this.vertical ? (e.offsetY - 4) / (this.height - 8) : e.offsetX / this.width; }
	look(a, b) {
		const size = Math.min(Math.max(b - a, this.span / 1e5), this.span);
		a = Math.max(0, Math.min(a, this.span - size));
		this.view = [a, a + size];
		this.draw();
	}
	pan(e, by) { e.preventDefault(); const [a, b] = this.view, d = (b - a) * by / this.width; this.look(a + d, b + d); }
	reset() { this.chosen = null; this.select(null); this.look(0, this.span); }
	zoom(box) {
		this.chosen = box.n;
		this.select(box.n, this.lanes[box.lane]);
		const room = (box.b - box.a) * 0.02;
		this.look(box.a - room, box.b + room);
	}
	matches(n) { return !this.words || n.name.toLowerCase().includes(this.words) || systemName(n.system).toLowerCase() === this.words; }

	/// Where a box lies on the canvas: x, y, width, height.
	place(box) {
		const [a, b] = this.view, long = this.vertical ? this.height - 8 : this.width;
		const from = Math.max(-2, (box.a - a) / (b - a) * long), size = Math.min(long + 4, (box.b - a) / (b - a) * long) - from;
		if (this.vertical) return [box.row * COLUMN + (box.lane + 1) * 6, from + 4, COLUMN - 1, size];
		return [from, box.row * ROW + (box.lane + 1) * LANE, size, ROW - 1];
	}
	draw() {
		const c = this.canvas, host = this.root;
		this.width = this.vertical ? Math.max(host.clientWidth, (this.rows ?? 0) * COLUMN + this.lanes.length * 6 + 10) : host.clientWidth;
		this.height = this.vertical ? host.clientHeight - 2 : Math.max(host.clientHeight - 2, (this.rows ?? 0) * ROW + this.lanes.length * LANE + 24);
		const g = canvas2d(c, this.width, this.height);
		if (!g) return;
		c.style.width = this.width + "px"; c.style.height = this.height + "px";
		g.font = "11px system-ui, sans-serif";
		g.textBaseline = "middle";
		const [a, b] = this.view;
		for (const box of this.boxes) {
			if (box.b < a || box.a > b) continue;
			const [x, y, w, h] = this.place(box), thin = this.vertical ? h : w;
			if (thin < 0.3) continue;
			g.globalAlpha = this.matches(box.n) ? 1 : 0.22;
			g.fillStyle = box.n.counted === false ? "#26262b" : systemColor(box.n.system);
			const gap = thin > 3 ? 1 : 0;
			if (this.vertical) g.fillRect(x, y, w, Math.max(0.5, h - gap)); else g.fillRect(x, y, Math.max(0.5, w - gap), h);
			if (box.n === this.chosen) { g.strokeStyle = "#fff"; g.lineWidth = 2; g.strokeRect(x + 1, y + 1, Math.max(1, w - 2), h - 2); }
			if (w < 28 || h < 11) continue;
			g.fillStyle = "#fff";
			const left = Math.max(x, 0) + 4, room = Math.min(x + w, this.width) - left - 3;
			if (room < 20) continue;
			const label = box.n.name + "  " + this.text(box.n.total), fit = Math.floor(room / 6.2);
			g.fillText(label.length > fit ? label.slice(0, Math.max(1, fit - 1)) + "\u2026" : label, left, this.vertical ? Math.max(y, 0) + Math.min(h / 2, 9) : y + h / 2 + 0.5);
		}
		g.globalAlpha = 1;
		g.fillStyle = "#fff";
		if (!this.vertical) this.lanes.forEach((lane, i) => g.fillText(lane.name + (lane.note ? "   " + lane.note : ""), 4, lane.row * ROW + i * LANE + LANE / 2 + 1));
		this.axis(g);
	}
	axis(g) {
		const [a, b] = this.view, long = this.vertical ? this.height - 8 : this.width, step = roundStep((b - a) / (long / 110), this.binary);
		g.strokeStyle = "rgba(255,255,255,.14)"; g.lineWidth = 1; g.fillStyle = "#fff";
		g.beginPath();
		for (let t = Math.ceil(a / step) * step; t <= b; t += step) {
			const p = Math.round((t - a) / (b - a) * long) + 0.5, text = this.axisText(step, t);
			if (this.vertical) {
				g.moveTo(0, p + 4); g.lineTo(this.width, p + 4);
				g.textAlign = "right"; g.fillText(text, this.root.clientWidth + this.root.scrollLeft - 6, p + 12); g.textAlign = "left";
			} else {
				g.moveTo(p, 0); g.lineTo(p, this.height);
				if (p < this.width - 60) g.fillText(text, p + 3, this.height - 8);
			}
		}
		g.stroke();
	}
	at(e) {
		const x = e.offsetX, y = e.offsetY, soft = 1.5;
		let best = null;
		for (const box of this.boxes) {
			const [l, t, w, h] = this.place(box);
			if (this.vertical ? x >= l && x <= l + w && y >= t - soft && y <= t + h + soft : y >= t && y <= t + h && x >= l - soft && x <= l + w + soft)
				if (!best || box.b - box.a < best.b - best.a) best = box;
		}
		return best;
	}
	hover(e) {
		if (this.drag && e.buttons & 1) {
			const moved = this.drag.at - this.along(e);
			if (Math.abs(moved) > 0.004) this.dragged = true;
			if (this.dragged) { const [a, b] = this.drag.view; this.look(a + moved * (b - a), b + moved * (b - a)); }
			return;
		}
		const box = this.at(e);
		this.canvas.style.cursor = box ? "pointer" : "default";
		showTip(e, box && this.tell(box.n));
	}
	/// What the search words cover, without counting a node inside another one twice.
	found() {
		if (!this.words) return null;
		let sum = 0;
		const walk = nodes => { for (const n of nodes) if (this.matches(n)) sum += n.total; else walk(n.children); };
		for (const lane of this.lanes) walk(lane.roots);
		return sum;
	}
}

export const describe = n => {
	const lines = [n.name, systemName(n.system), `total ${ms(n.total)}   own ${ms(n.self)}`];
	if (n.calls !== 1) lines.push(`calls ${num(n.calls)}   longest ${ms(n.max)}`);
	if (n.beside) lines.push("ran beside its parent and is no part of its time");
	else if (n.reported) lines.push("measured elsewhere and reported here");
	const inside = n.children.reduce((s, c) => s + c.total, 0);
	if (inside > n.total * 1.02 && n.children.length > 1) lines.push(`${ms(inside)} of work inside, on several threads`);
	return lines.join("\n");
};

/// Which of the overlapping ones a span belongs to, as a thread for viewers that want them nested.
export const threadsOf = roots => {
	const threads = new Map();
	const walk = (nodes, name) => {
		const ends = [];
		for (const n of nodes) {
			let track = ends.findIndex(end => end <= n.start + OVERLAP);
			if (track < 0) track = ends.push(0) - 1;
			ends[track] = n.start + n.total;
			const own = track ? `${name}, beside ${track}` : name;
			threads.set(n, own);
			walk(n.children, own);
		}
	};
	walk(roots, "frame");
	return threads;
};
