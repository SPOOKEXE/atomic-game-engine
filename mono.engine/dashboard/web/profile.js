// The views on frames: the flame graph, the slowest frames, and two captures side by side.
import { el, put, get, num, ms, bytes, choice, legend, mark, search, systemName, systemColor, download, Table, readSpans, readTree, mergePaths, byName } from "./util.js";
import { state, open } from "./app.js";
import { Flame, orders, describe, threadsOf } from "./flame.js";
import { Strip } from "./live.js";

const named = (v, r) => el("span", {}, mark(systemColor(r.system)), v);

const siteColumns = [
	{ key: "name", name: "what", left: true, show: named },
	{ key: "systemName", name: "system", left: true },
	{ key: "self", name: "own ms", bar: true, title: "Without the spans inside" },
	{ key: "total", name: "total ms" },
	{ key: "calls", name: "calls" },
	{ key: "max", name: "longest ms" }
];

const pathOf = n => { const path = []; for (let p = n; p; p = p.parent) path.unshift(p.name); return path; };

/* What other programs read. A sampled profile of own times holds any tree, also one with work of
   several threads beside each other. */
const speedscope = (name, lanes) => {
	const frames = [], places = new Map();
	const frame = n => {
		if (!places.has(n)) { places.set(n, frames.length); frames.push({ name: n }); }
		return places.get(n);
	};
	const profiles = lanes.map(lane => {
		const own = lane.all.filter(n => n.self > 0), weights = own.map(n => n.self);
		return { type: "sampled", name: lane.name, unit: "milliseconds", startValue: 0, endValue: weights.reduce((s, w) => s + w, 0), samples: own.map(n => pathOf(n).map(frame)), weights };
	});
	return JSON.stringify({ $schema: "https://www.speedscope.app/file-format-schema.json", name, exporter: "Atomic profiler", shared: { frames }, profiles });
};
const trace = lanes => {
	const events = [], ids = new Map();
	for (const lane of lanes) {
		const threads = threadsOf(lane.roots);
		for (const n of lane.all) {
			const thread = threads.get(n).replace("frame", lane.name);
			if (!ids.has(thread)) { ids.set(thread, ids.size + 1); events.push({ ph: "M", pid: 1, tid: ids.size, name: "thread_name", args: { name: thread } }); }
			events.push({ ph: "X", pid: 1, tid: ids.get(thread), name: n.name, cat: systemName(n.system), ts: n.start * 1000, dur: n.total * 1000 });
		}
	}
	return JSON.stringify({ traceEvents: events, displayTimeUnit: "ms" });
};
const quoted = v => typeof v === "string" ? `"${v.replaceAll('"', '""')}"` : v;
const csv = lanes => ["lane,path,system,own ms,total ms,calls,longest ms", ...lanes.flatMap(l => l.all.map(n => [l.name, pathOf(n).join(" / "), systemName(n.system), n.self, n.total, n.calls, n.max].map(quoted).join(",")))].join("\n");

export const flame = {
	name: "flame", full: true, every: 1000,
	vertical: false, order: "time", lane: "", merged: false, id: null, follows: true, words: "",
	open(host, options) {
		if (options.id) { this.merged = false; this.id = +options.id; this.follows = false; }
		if (options.search != null) { this.words = options.search; this.merged = true; }
		this.controls = el("div", { class: "bar" });
		this.stripBox = el("div", { style: "padding:0 8px" });
		this.strip = new Strip(id => { this.id = id; this.follows = false; this.drawControls(); this.load(); });
		this.stripBox.append(this.strip.root);
		this.flame = new Flame(n => n ? this.details(n) : this.data && this.summary());
		this.facts = el("div");
		this.table = new Table(siteColumns, { sort: "self", id: r => r.id, click: r => { this.search.value = r.name; this.find(r.name); } });
		host.append(this.controls, this.stripBox, el("div", { class: "split" }, this.flame.root, el("div", { class: "side" }, this.facts, this.table.root)), el("div", { class: "bar" }, legend()));
		this.flame.vertical = this.vertical;
		this.drawControls();
		this.load();
	},
	close() { this.flame.destroy(); this.data = null; },
	/// A chosen frame stays while the strip above it moves on. Zoomed in, nothing is replaced.
	refresh(asked) {
		const zoomed = this.flame.chosen || this.flame.view[1] - this.flame.view[0] < this.flame.span * 0.999;
		if (asked || (this.merged ? !zoomed : this.follows && !zoomed)) this.load();
		else if (!this.merged) this.strip.load(this.id);
	},
	key(e) {
		if (!this.merged && e.key === "ArrowLeft") this.step(-1);
		else if (!this.merged && e.key === "ArrowRight") this.step(1);
		else if (e.key === "Escape") this.flame.reset();
	},
	step(by) { this.id += by; this.follows = false; this.drawControls(); this.load(); },
	drawControls() {
		const { unit } = state.info, set = values => { Object.assign(this, values); this.flame.vertical = this.vertical; this.drawControls(); this.load(); };
		this.search = el("input", { type: "search", placeholder: "search", value: this.words, oninput: e => this.find(e.target.value) });
		this.found = el("span");
		this.lanePick = el("select", { onchange: e => { this.lane = e.target.value; this.show(); } });
		const save = [["speedscope", () => download("atomic.speedscope.json", speedscope(document.title, this.lanes))], ["CSV", () => download("atomic.csv", csv(this.lanes))]];
		if (!this.merged) save.push(["Chrome trace", () => download("atomic-trace.json", trace(this.lanes))]);
		put(this.controls,
			el("span", { class: "group" }, choice([[false, "one " + unit], [true, "all merged"]], this.merged, merged => set({ merged }))),
			this.merged ? null : el("span", { class: "group", title: "Arrow keys" }, el("button", { onclick: () => this.step(-1) }, "\u25c2"), el("button", { onclick: () => this.step(1) }, "\u25b8"),
				el("button", { class: this.follows ? "on" : "", title: "Shows the newest one, every second", onclick: () => set({ follows: !this.follows, id: this.follows ? this.id : null }) }, "newest")),
			el("span", { class: "group" }, "order", choice(Object.keys(orders).filter(o => o !== "time" || !this.merged), this.merged && this.order === "time" ? "total" : this.order, order => set({ order }))),
			el("span", { class: "group" }, choice([[false, "horizontal"], [true, "vertical"]], this.vertical, vertical => set({ vertical }))),
			this.lanePick, this.search, this.found, el("span", { class: "gap" }),
			el("button", { title: "Wheel zooms, drag moves, click zooms to a span, Esc shows all", onclick: () => this.flame.reset() }, "show all"),
			el("span", { class: "group" }, "save as", save.map(([text, act]) => el("button", { onclick: () => this.lanes && act() }, text))));
	},
	find(words) {
		this.words = words;
		this.flame.words = words.toLowerCase();
		this.flame.draw();
		const sum = this.flame.found();
		this.found.textContent = sum == null ? "" : ms(sum) + (this.merged ? " per " + state.info.unit : "");
	},
	async load() {
		this.stripBox.style.display = this.merged ? "none" : "";
		if (this.merged) {
			const data = await get("tree?seconds=" + state.seconds);
			if (!data?.nodes.length) return this.empty("Nothing measured in this time.");
			this.data = data;
			this.lanes = [{ name: state.info.unit, ...readTree(data, 0) }, { name: "GPU", ...readTree(data, 1) }].filter(l => l.all.length);
			for (const lane of this.lanes) lane.note = ms(lane.roots.reduce((s, n) => s + n.total, 0)) + " per " + state.info.unit;
			this.span = Math.max(0.001, ...this.lanes.map(l => l.roots.reduce((s, n) => s + n.total, 0)));
		} else {
			// The newest frame has no answer from the card yet, so an older one says more.
			await this.strip.load(this.id);
			if (this.follows || this.id == null) this.id = this.strip.frames.findLast(f => f[4] != null)?.[0] ?? this.strip.frames.at(-1)?.[0];
			if (this.id == null) return this.empty(`No ${state.info.unit} yet.`);
			const data = await get("frame?id=" + this.id);
			if (!data) return this.empty("This one is no longer kept. The newest ones and the slowest are.");
			this.data = data;
			this.strip.draw(this.id);
			this.lanes = [{ name: state.info.unit, ...readSpans(data.spans, data.names) }];
			if (data.gpu) this.lanes.push({ name: "GPU", note: `newest the card had finished, ${ms(data.gpu.milliseconds)}`, ...readSpans(data.gpu.spans, data.names) });
			this.span = Math.max(data.milliseconds, ...this.lanes.flatMap(l => l.roots.map(n => n.start + n.total)));
		}
		this.show();
	},
	empty(text) { this.lanes = null; this.flame.set([], 1, "total"); put(this.facts, el("div", { class: "facts" }, text)); this.table.set([]); },
	show() {
		const order = this.merged && this.order === "time" ? "total" : this.order;
		put(this.lanePick, el("option", { value: "" }, "CPU and GPU"), ...this.lanes.map(l => el("option", { value: l.name, selected: l.name === this.lane }, l.name)));
		const lanes = this.lanes.filter(l => !this.lane || l.name === this.lane);
		this.flame.words = this.words.toLowerCase();
		this.flame.set(lanes.map(l => ({ ...l, roots: !this.merged && order !== "time" ? mergePaths(l.roots) : l.roots })), this.span, order);
		this.table.set(byName(lanes.flatMap(l => l.all)));
		this.summary();
		if (this.words) this.find(this.words);
	},
	summary() {
		const { data } = this, { unit } = state.info;
		put(this.facts, el("div", { class: "facts" }, this.merged ? [
			el("b", {}, `last ${num(data.seconds, 0)} s, per ${unit}`),
			el("div", {}, `${num(data.frames, 0)} ${unit}s of ${ms(data.milliseconds / Math.max(1, data.frames))}${data.gpuFrames ? `, ${num(data.gpuFrames, 0)} of the card` : ""}`)
		] : [
			el("b", {}, `${unit} ${data.id}, ${ms(data.milliseconds)}`),
			el("div", {}, `idle ${ms(data.idle)}, waited for a core ${ms(data.coreWait)}, unmarked ${ms(data.unmarked)}, ${num(data.spans.length)} spans${data.dropped ? `, ${num(data.dropped)} dropped` : ""}`)
		]));
	},
	details(n) {
		const path = pathOf(n).slice(0, -1);
		put(this.facts, el("div", { class: "facts" }, el("b", {}, n.name), describe(n).split("\n").slice(1).map(line => el("div", {}, line)), path.length ? el("pre", {}, "inside " + path.reverse().join(" \u2039 ")) : null));
	}
};

export const worst = {
	name: "worst", every: 2000,
	open(host) {
		const { unit } = state.info;
		this.table = new Table([
			{ key: "id", name: unit, show: v => v }, { key: "age", name: "ago", show: v => num(v, 0) + " s" },
			{ key: "milliseconds", name: "ms", bar: true }, { key: "idle", name: "idle ms" }, { key: "coreWait", name: "waited for a core ms" }, { key: "gpu", name: "GPU ms", optional: true }, { key: "spans", name: "spans" },
			{ key: "reasons", name: "most own time", left: true, show: v => el("span", {}, v.map(([name, system, time]) => el("span", { style: "margin-right:12px" }, mark(systemColor(system)), `${name} ${ms(time)}`))) }
		], { sort: "milliseconds", id: r => r.id, click: r => open("flame", { id: r.id }) });
		host.append(el("div", { class: "bar" }, `The slowest ${unit}s of the last ten minutes. A click opens one.`), this.table.root);
		this.refresh();
	},
	async refresh() { const data = await get("worst"); if (data) this.table.set(data.frames); }
};

/* Two captures side by side. A capture is a file of the reader's own machine, so one from before a
   change can be opened beside the program after it. */
export const compare = {
	name: "compare", a: null, b: null,
	open(host) {
		this.controls = el("div", { class: "bar" });
		this.summary = el("div");
		const change = v => v == null ? "" : el("span", { class: Math.abs(v) < 0.005 ? "" : v > 0 ? "bad" : "good" }, (v > 0 ? "+" : "") + num(v, 3));
		this.table = new Table([
			{ key: "name", name: "what", left: true, show: named }, { key: "systemName", name: "system", left: true }, { key: "lane", name: "lane", left: true },
			{ key: "a", name: "A own ms" }, { key: "b", name: "B own ms" }, { key: "change", name: "change", show: change }, { key: "totalA", name: "A total ms" }, { key: "totalB", name: "B total ms" },
			{ key: "callsA", name: "A calls" }, { key: "callsB", name: "B calls" }, { key: "size", name: "size of change", bar: true }
		], { sort: "size", id: r => r.id });
		host.append(this.controls, this.summary, this.table.root);
		this.refresh();
	},
	async capture() {
		const tree = await get("tree?seconds=" + state.seconds);
		if (!tree) return null;
		const end = state.points.at(-1)?.[1] ?? 0, points = state.points.filter(p => p[1] >= end - state.seconds), averages = {};
		state.columns.forEach((name, i) => {
			const known = points.map(p => p[i + 1]).filter(v => v != null);
			if (name !== "time" && known.length) averages[name] = known.reduce((s, v) => s + v, 0) / known.length;
		});
		return { kind: "atomic-dashboard-capture", name: `${state.info.program}, ${new Date().toLocaleTimeString()}`, info: state.info, averages, tree };
	},
	refresh() {
		const take = key => el("button", { onclick: async () => { this[key] = await this.capture(); this.refresh(); } }, `take ${key.toUpperCase()} now`);
		const file = key => el("label", {}, el("button", { onclick: e => e.target.nextSibling.click() }, "open"), el("input", { type: "file", accept: ".json", title: `Open a saved capture as ${key.toUpperCase()}`, onchange: async e => {
			try {
				const read = JSON.parse(await e.target.files[0].text());
				if (read.kind !== "atomic-dashboard-capture") throw new Error("another kind of file");
				this[key] = read;
				this.refresh();
			} catch (failure) { put(this.summary, el("span", { class: "bad" }, `This file is no capture: ${failure.message}`)); }
		} }));
		const save = key => this[key] ? el("button", { onclick: () => download(`atomic-${this[key].info.program}-${key}.json`, JSON.stringify(this[key])) }, "save") : null;
		put(this.controls, ["a", "b"].map(k => el("span", { class: "group" }, el("b", {}, k.toUpperCase()), this[k]?.name ?? "nothing", take(k), save(k), file(k))),
			el("button", { disabled: !this.a || !this.b, onclick: () => { [this.a, this.b] = [this.b, this.a]; this.refresh(); } }, "swap"), search(this.table));
		if (!this.a || !this.b) return put(this.summary, el("div", { class: "dim" }, "Take A, change something, take B. Each holds the time chosen above, and can be saved and opened again later."));
		this.show(this.a, this.b);
	},
	show(a, b) {
		const change = (x, y) => x ? `${y > x ? "+" : ""}${num((y - x) / x * 100, 1)}%` : "";
		const figure = name => /emory|heap|resident|allocated|upload|download|network/.test(name) ? bytes : num;
		const rows = [["frames", a.tree.frames, b.tree.frames, num], ["ms per frame", a.tree.milliseconds / Math.max(1, a.tree.frames), b.tree.milliseconds / Math.max(1, b.tree.frames), num],
			...[...new Set([...Object.keys(a.averages), ...Object.keys(b.averages)])].map(k => [k, a.averages[k], b.averages[k], figure(k)])];
		const half = Math.ceil(rows.length / 2);
		put(this.summary, el("div", { class: "columns" }, [rows.slice(0, half), rows.slice(half)].map(part => el("table", {}, el("tr", {}, ["average", "A", "B", "change"].map((h, i) => el("th", { class: i ? "" : "l" }, h))),
			part.map(([name, x, y, show]) => el("tr", {}, el("td", { class: "l" }, name), el("td", {}, show(x)), el("td", {}, show(y)), el("td", {}, x != null && y != null ? change(x, y) : "")))))),
			el("h2", {}, `ms per ${state.info.unit}`));
		const sites = new Map();
		for (const [key, total, calls, data] of [["a", "totalA", "callsA", a], ["b", "totalB", "callsB", b]])
			for (const [index, lane] of ["CPU", "GPU"].entries())
				for (const s of byName(readTree(data.tree, index).all)) {
					const id = lane + s.id;
					if (!sites.has(id)) sites.set(id, { id, name: s.name, system: s.system, systemName: s.systemName, lane, a: 0, b: 0, totalA: 0, totalB: 0, callsA: 0, callsB: 0 });
					const r = sites.get(id);
					r[key] += s.self; r[total] += s.total; r[calls] += s.calls;
				}
		this.table.set([...sites.values()].map(r => ({ ...r, change: r.b - r.a, size: Math.abs(r.b - r.a) })));
	}
};
