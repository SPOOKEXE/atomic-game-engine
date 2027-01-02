// The first view: what the program does now, and the graphs of the last minutes.
import { el, put, get, num, ms, bytes, colors, showTip, canvas2d } from "./util.js";
import { state, open, column } from "./app.js";
import { Chart } from "./chart.js";
import { worldTable, worldRows } from "./tables.js";

const GREY = "#a1a1aa";
const whole = v => num(v, 0);
const share = v => num(v * 100, 0) + "%";
const rate = v => bytes(v) + "/s";

/* A row for each graph: title, how to write a figure, [column, label, colour]. A server's frame is a
   tick of the whole program, so `UNIT` stands for either word. */
const charts = [
	["UNIT time", ms, [["frameMedian", "median", colors[0]], ["frame95", "95 %", colors[3]], ["frameLongest", "longest", colors[1]]]],
	["UNITs per second", num, [["fps", "", colors[0]]]],
	["UNIT cost", ms, [["busy", "busy", colors[0]], ["gpu", "GPU", colors[6]], ["coreWait", "wait for a core", colors[1]], ["idle", "idle", GREY], ["unmarked", "unmarked", colors[3]]]],
	["ticks per second, fastest world", num, [["tickRate", "", colors[2]]]],
	["tick time of all worlds", ms, [["tickTime", "", colors[2]]]],
	["memory of the program", bytes, [["resident", "resident", colors[0]], ["heap", "heap", colors[2]], ["worldMemory", "worlds", colors[3]]]],
	["memory on the graphics card", bytes, [["gpuMemory", "", colors[6]]]],
	["allocated per UNIT", bytes, [["allocated", "", colors[7]]]],
	["entities", whole, [["entities", "", colors[2]]]],
	["draw calls", whole, [["drawCalls", "", colors[6]]]],
	["triangles", whole, [["triangles", "", colors[6]]]],
	["GPU traffic per UNIT", bytes, [["upload", "to the card", colors[6]], ["download", "back", colors[1]]]],
	["wait for the card per UNIT", ms, [["gpuWait", "", colors[1]]]],
	["network", rate, [["networkOut", "out", colors[4]], ["networkIn", "in", colors[0]]]],
	["cores used by the program", num, [["processCores", "", colors[0]]]],
	["load of the whole machine", share, [["machineLoad", "", GREY]]]
];

/// A strip of bars, one for each frame. Over budget is orange. A click opens one.
export class Strip {
	constructor(pick) {
		this.canvas = el("canvas", { style: "width:100%;height:54px;cursor:pointer" });
		this.text = el("div");
		this.root = el("div", { style: "display:none" }, this.text, this.canvas);
		this.frames = [];
		const { unit } = state.info;
		this.canvas.onmousemove = e => {
			const f = this.at(e);
			showTip(e, f && `${unit} ${f[0]}\n${ms(f[1])}, idle ${ms(f[2])}${f[3] ? `, waited for a core ${ms(f[3])}` : ""}${f[4] != null ? `\nGPU ${ms(f[4])}` : ""}`);
		};
		this.canvas.onmouseleave = () => showTip(null, "");
		this.canvas.onclick = e => { const f = this.at(e); if (f) pick(f[0]); };
	}
	at(e) { return this.frames[Math.floor(e.offsetX / this.canvas.clientWidth * this.count) - (this.count - this.frames.length)]; }
	async load(chosen) {
		this.count = Math.max(1, Math.floor((this.canvas.clientWidth || this.root.parentElement?.clientWidth || 1200) / 3));
		const data = await get("frames?count=" + this.count);
		if (!data) return;
		this.frames = data.frames;
		this.root.style.display = this.frames.length ? "" : "none";
		if (this.frames.length) this.draw(chosen);
	}
	draw(chosen) {
		const w = this.canvas.clientWidth, h = 54, { budget, unit } = state.info, g = canvas2d(this.canvas, w, h);
		if (!g) return;
		// The slowest fiftieth may leave the strip, or one long frame would make the others flat.
		const sorted = this.frames.map(f => f[1]).sort((a, b) => b - a);
		const top = Math.max(budget * 1.5, sorted[Math.floor(sorted.length / 50)] * 1.1, 0.001);
		const step = w / this.count, skip = this.count - this.frames.length;
		this.frames.forEach((f, i) => {
			const size = Math.min(1, f[1] / top) * h, busy = Math.min(1, (f[1] - f[2]) / top) * h;
			g.fillStyle = "#3a3a40";
			g.fillRect((i + skip) * step, h - size, Math.max(1, step - 1), size);
			g.fillStyle = f[0] === chosen ? "#fff" : budget && f[1] > budget * 1.02 ? "#e76624" : "#338ced";
			g.fillRect((i + skip) * step, h - busy, Math.max(1, step - 1), busy);
		});
		if (budget) { g.fillStyle = "rgba(255,255,255,.5)"; g.fillRect(0, h - budget / top * h, w, 1); }
		put(this.text, `${unit}s, newest ${ms(this.frames.at(-1)[1])}`, el("span", { class: "dim" }, `   grey is idle time${budget ? `, the line is ${num(budget, 1)} ms` : ""}, click opens one`));
	}
}

const coreStrip = el("canvas", { style: "width:100%;height:48px" });
const drawCores = cores => {
	const w = coreStrip.clientWidth, h = 48, g = canvas2d(coreStrip, w, h);
	if (!g) return;
	const step = Math.min(28, w / cores.length);
	cores.forEach((load, i) => {
		g.fillStyle = "#121212"; g.fillRect(i * step, 0, step - 1, h);
		g.fillStyle = "#338ced"; g.fillRect(i * step, h - load * h, step - 1, load * h);
	});
	coreStrip.onmousemove = e => { const i = Math.floor(e.offsetX / step); showTip(e, i < cores.length ? `core ${i}: ${share(cores[i])} busy, all programs` : ""); };
	coreStrip.onmouseleave = () => showTip(null, "");
};

export const live = {
	name: "live", every: 1000,
	open(host) {
		const { unit } = state.info;
		this.sums = el("div", { class: "sums" });
		this.strip = new Strip(id => open("flame", { id }));
		this.worlds = worldTable(false);
		this.grid = el("div", { class: "charts" });
		this.charts = charts.map(([title, show, series]) => new Chart(title.replace("UNIT", unit), series.map(([key, label, color]) => ({ key, label, color })), show, show === bytes || show === rate));
		this.coreBox = el("div", { class: "chart", style: "display:none" }, el("div", { class: "head" }, el("b", {}, "load of each core"), "all programs"), coreStrip);
		this.grid.append(...this.charts.map(c => c.root), this.coreBox);
		host.append(this.sums, this.strip.root, el("h2", {}, "worlds"), this.worlds.root, this.grid);
		this.resize = new ResizeObserver(() => this.live());
		this.resize.observe(this.grid);
		this.live();
		this.refresh();
	},
	close() { this.charts.forEach(c => c.destroy()); this.resize.disconnect(); showTip(null, ""); },
	async refresh() {
		this.strip.load();
		const data = await get("worlds");
		if (data) this.worlds.set(worldRows(data));
	},
	live() {
		if (!state.points.length) return;
		const end = state.points.at(-1)[1], points = state.points.filter(p => p[1] >= end - state.seconds).map(p => p.slice(1));
		for (const chart of this.charts) {
			for (const s of chart.series) s.at = column(s.key) - 1;
			chart.set(points);
		}
		this.coreBox.style.display = state.cores.length ? "" : "none";
		if (state.cores.length) drawCores(state.cores);
		const last = name => { for (let i = points.length - 1, at = column(name) - 1; i >= 0; i--) if (points[i][at] != null) return points[i][at]; return null; };
		const { unit } = state.info;
		const figure = (name, value) => value ? el("span", {}, el("b", {}, value), " ", el("span", { class: "dim" }, name)) : null;
		put(this.sums,
			figure(unit === "frame" ? "fps" : unit + "s per second", num(last("fps"))), figure(unit, ms(last("frameMedian"))), figure("busy", ms(last("busy"))), figure("GPU", ms(last("gpu"))),
			figure("ticks per second", num(last("tickRate"))), figure("tick", ms(last("tickTime"))), figure("worlds", num(last("worlds"))), figure("entities", whole(last("entities"))),
			figure("resident", bytes(last("resident"))), figure("heap", bytes(last("heap"))), figure("on the card", bytes(last("gpuMemory"))));
	}
};
