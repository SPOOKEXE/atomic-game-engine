// The views that are mostly tables: memory, worlds, threads, updates, GPU traffic, network and counters.
import { el, put, get, num, ms, bytes, colors, choice, legend, mark, search, systemName, systemColor, Table, readMemory, byName } from "./util.js";
import { state } from "./app.js";
import { Flame } from "./flame.js";
import { sparkline } from "./chart.js";

const named = (v, r) => el("span", {}, mark(systemColor(r.system)), v);
const share = v => v == null ? "" : num(v * 100, 1) + "%";
const rate = v => v == null ? "" : bytes(v) + "/s";
const whole = v => num(v, 0);

const axisBytes = (step, v) => bytes(v);
const describeMemory = n => [n.name, systemName(n.system), `${bytes(n.total)} in all, ${bytes(n.self)} its own`, n.count ? `${num(n.count, 0)} blocks or resources` : "", n.counted ? "" : "The operating system says this much more is resident than anybody accounts for."].filter(Boolean).join("\n");

/* Two trees, one for the program and one for the card. A bar is as wide as what it and all below it hold. */
export const memory = {
	name: "memory", full: true, every: 1000, precise: false, words: "", lane: "",
	open(host) {
		this.controls = el("div", { class: "bar" });
		this.sums = el("div", { class: "bar" });
		this.flame = new Flame(n => { this.chosen = n; this.facts(); }, { text: bytes, axis: axisBytes, tell: describeMemory, binary: true });
		this.factBox = el("div");
		this.first = new Map();
		this.table = new Table([
			{ key: "name", name: "what", left: true, show: named }, { key: "systemName", name: "system", left: true }, { key: "where", name: "where", left: true },
			{ key: "self", name: "holds", bar: true, show: bytes }, { key: "calls", name: "count", show: whole },
			{ key: "grown", name: "since opened", title: "Since this view was opened", show: v => v ? el("span", { class: v > 0 ? "bad" : "good" }, (v > 0 ? "+" : "") + bytes(v)) : "" }
		], { sort: "self", id: r => r.id, click: r => { this.search.value = r.name; this.find(r.name); } });
		host.append(this.controls, this.sums, el("div", { class: "split" }, this.flame.root, el("div", { class: "side" }, this.factBox, this.table.root)), el("div", { class: "bar" }, legend()));
		this.drawControls();
		this.refresh();
	},
	close() { this.flame.destroy(); this.span = 0; },
	key(e) { if (e.key === "Escape") this.flame.reset(); },
	drawControls() {
		this.search = el("input", { type: "search", placeholder: "search", value: this.words, oninput: e => this.find(e.target.value) });
		put(this.controls, el("span", { class: "group" }, choice([[false, "one bar a system"], [true, "precise"]], this.precise, precise => { this.precise = precise; this.first.clear(); this.span = 0; this.drawControls(); this.refresh(); })),
			el("span", { class: "group" }, choice([["", "both"], ["program", "program"], ["card", "graphics card"]], this.lane, lane => { this.lane = lane; this.span = 0; this.drawControls(); this.refresh(); })), this.search, el("span", { class: "gap" }), el("button", { title: "Wheel zooms, drag moves, click zooms to a bar, Esc shows all", onclick: () => this.flame.reset() }, "show all"));
	},
	find(words) { this.words = words; this.flame.words = words.toLowerCase(); this.flame.draw(); },
	async refresh() {
		const data = await get("memory?precise=" + (this.precise ? 1 : 0));
		if (!data) return;
		const { process, heap, card } = data, figure = (name, value) => el("span", {}, el("b", {}, value), " ", el("span", { class: "dim" }, name));
		put(this.sums, figure("resident", bytes(process.resident)), process.peakResident ? figure("at most", bytes(process.peakResident)) : null,
			heap ? [figure("heap", bytes(heap.live)), figure("blocks", whole(heap.blocks)), figure("heap at most", bytes(heap.peak))] : el("span", { class: "dim" }, "This build has no heap tags. The dev build has, and tells what holds the rest."),
			card ? [figure("on the card", bytes(card.live)), figure("textures", bytes(card.textures)), figure("buffers", bytes(card.buffers)), figure("transfer buffers", bytes(card.transferBuffers))] : null);
		const lanes = [];
		if (this.lane !== "card" && data.cpu.nodes.length) lanes.push({ name: "memory of the program", where: "program", ...readMemory(data.cpu.nodes) });
		if (this.lane === "program") { /* nothing of the card */ }
		else if (data.gpu?.nodes.length) lanes.push({ name: "memory on the graphics card", where: "card", ...readMemory(data.gpu.nodes) });
		else if (data.hasGpu) lanes.push({ name: "memory on the graphics card", where: "card", note: "is being read", roots: [], all: [] });
		// The two are not sizes of one thing, but one scale lets them be compared.
		const span = Math.max(1, ...lanes.map(l => l.roots.reduce((s, n) => s + n.total, 0)));
		const keep = this.span > 0 && (this.flame.chosen || this.flame.view[1] - this.flame.view[0] < this.flame.span * 0.999);
		this.span = span;
		this.flame.words = this.words.toLowerCase();
		this.flame.set(lanes, span, "total", keep);
		this.table.set(lanes.flatMap(lane => byName(lane.all.filter(n => n.parent)).filter(r => r.self).map(r => {
			const id = lane.where + r.id;
			if (!this.first.has(id)) this.first.set(id, r.self);
			return { ...r, id, where: lane.where, grown: r.self - this.first.get(id) };
		})));
		this.facts();
	},
	facts() {
		const n = this.chosen;
		if (!n) return put(this.factBox);
		const path = [];
		for (let p = n.parent; p; p = p.parent) path.push(p.name);
		put(this.factBox, el("div", { class: "facts" }, el("b", {}, n.name), describeMemory(n).split("\n").slice(1).map(line => el("div", {}, line)), path.length ? el("pre", {}, "inside " + path.join(" \u2039 ")) : null));
	}
};

export const worldRows = data => data.worlds.map(w => ({ ...w, tickShare: w.tickRate != null && w.targetRate ? w.tickRate / w.targetRate : null }));

/// The worlds as rows. With `detailed`, a row opens to its history, components and systems.
export const worldTable = detailed => {
	const table = new Table([
		{ key: "name", name: "world", left: true },
		{ key: "state", name: "state", left: true, show: v => el("span", { class: v === "faulted" ? "bad" : v === "active" ? "good" : "dim" }, v) },
		{ key: "role", name: "role", left: true, optional: true }, { key: "host", name: "host", left: true, optional: true },
		{ key: "tickRate", name: "ticks/s", show: (v, r) => v == null ? "" : el("span", { class: r.tickShare != null && r.tickShare < 0.95 ? "bad" : "" }, num(v, 1)) },
		{ key: "targetRate", name: "wanted", show: v => num(v, 0) },
		{ key: "points", name: "last two minutes", show: (v, r) => v?.length ? sparkline(v.map(p => p[0]), colors[2], r.targetRate) : "" },
		{ key: "lastTick", name: "tick ms", bar: true }, { key: "slowestTick", name: "slowest ms" },
		{ key: "droppedTicks", name: "ticks dropped", show: (v, r) => el("span", { class: r.droppedPerSecond > 0 ? "bad" : "" }, whole(v)) }, { key: "faults", name: "faults", show: v => el("span", { class: v ? "bad" : "" }, whole(v)) },
		{ key: "entities", name: "entities", show: whole }, { key: "tables", name: "tables", show: whole }, { key: "bytes", name: "memory", bar: true, show: bytes }
	], { sort: "name", down: false, detail: detailed && worldDetail });
	return table;
};
const worldDetail = world => {
	if (world.host) return el("span", {}, `This world is held by ${world.host}, which has figures of its own.`);
	const components = new Table([{ key: "name", name: "component", left: true }, { key: "rows", name: "rows", show: whole }, { key: "bytes", name: "memory", bar: true, show: bytes }], { sort: "bytes", limit: 60 });
	const systems = new Table([{ key: "name", name: "system", left: true }, { key: "milliseconds", name: "ms in its last tick", bar: true }], { sort: "milliseconds", limit: 60 });
	components.set((world.components ?? []).map(([name, rows, held]) => ({ name, rows, bytes: held })));
	systems.set((world.systems ?? []).map(([name, milliseconds]) => ({ name, milliseconds })));
	return el("div", { class: "columns" }, components.root, systems.root);
};

export const worlds = {
	name: "worlds", every: 1000,
	open(host) {
		this.table = worldTable(true);
		this.table.opened = () => this.refresh();
		this.table.open = this.opened ?? null;
		host.append(el("div", { class: "bar" }, search(this.table), el("span", { class: "dim" }, "A click on a world shows its components and systems.")), this.table.root);
		this.refresh();
	},
	async refresh() {
		this.opened = this.table.open;
		const data = await get("worlds" + (this.opened ? "?details=" + encodeURIComponent(this.opened) : ""));
		if (data) this.table.set(worldRows(data));
	}
};

export const threads = {
	name: "threads", every: 1000,
	open(host) {
		const part = { show: share, bar: 1 };
		this.table = new Table([
			{ key: "name", name: "thread", left: true }, { key: "running", name: "running", ...part }, { key: "waiting", name: "waiting for a core", ...part },
			{ key: "wakes", name: "wake-ups per s", show: whole }, { key: "core", name: "last core", show: v => v < 0 ? "" : v }, { key: "id", name: "id", show: v => v }
		], { sort: "running", id: r => r.id });
		this.sum = el("span");
		this.bar = el("div", { class: "bar" }, search(this.table), this.sum);
		host.append(this.bar, this.table.root);
		this.refresh();
	},
	async refresh() {
		const data = await get("threads");
		if (!data) return;
		this.table.set(data.threads);
		const running = data.threads.reduce((s, t) => s + t.running, 0), waiting = data.threads.reduce((s, t) => s + t.waiting, 0);
		this.sum.textContent = data.threads.length ? `${data.threads.length} threads keep ${num(running, 2)} of ${state.info.cores} cores busy and would like ${num(waiting, 2)} more` : "Only Linux says what each thread does.";
	}
};

export const updates = {
	name: "updates", every: 1000,
	open(host) {
		this.table = new Table([
			{ key: "name", name: "place", left: true }, { key: "verdict", name: "verdict", left: true, show: v => el("span", { class: this.verdicts?.[v] ? "warn" : "dim", title: this.verdicts?.[v] }, v) },
			{ key: "hits", name: "runs per frame" }, { key: "visited", name: "looked at per frame", bar: true, show: v => num(v) }, { key: "changed", name: "changed per frame", show: v => num(v) },
			{ key: "useful", name: "useful", show: share, title: "Changed of what was looked at" }, { key: "active", name: "frames it ran in", show: share }, { key: "streak", name: "in a row", show: whole }, { key: "gap", name: "longest pause", show: whole }
		], { sort: "visited" });
		this.note = el("span", { class: "dim" });
		host.append(el("div", { class: "bar" }, search(this.table), this.note), this.table.root);
		this.refresh();
	},
	async refresh() {
		const data = await get("updates");
		if (!data) return;
		this.verdicts = data.verdicts;
		const frames = Math.max(1, data.closedFrames);
		this.note.textContent = data.enabled ? `Average of ${num(data.closedFrames, 0)} frames. A place that looks at much and changes little is worth a change list.` : "Changes are not counted by this program.";
		this.table.set(data.sources.map(([name, verdict, hits, visited, changed, active, changedFrames, streak, gap, hasRows]) => ({
			name, verdict, hits: hits / frames, visited: hasRows ? visited / frames : null, changed: hasRows ? changed / frames : null, useful: hasRows && visited ? changed / visited : null, active: active / frames, streak, gap })));
	}
};

export const traffic = {
	name: "GPU traffic", every: 1000,
	open(host) {
		this.table = new Table([
			{ key: "name", name: "label", left: true }, { key: "up", name: "to the card per frame", bar: true, show: bytes }, { key: "ups", name: "uploads per frame" },
			{ key: "down", name: "back per frame", bar: true, show: bytes }, { key: "downs", name: "downloads per frame" }, { key: "wait", name: "waited ms per frame", bar: true },
			{ key: "active", name: "frames with traffic", show: share, title: "Close to all of them means that something is sent again every frame" }, { key: "streak", name: "in a row", show: whole }
		], { sort: "up" });
		this.note = el("span", { class: "dim" });
		host.append(el("div", { class: "bar" }, search(this.table), this.note), this.table.root);
		this.refresh();
	},
	async refresh() {
		const data = await get("traffic");
		if (!data) return;
		const frames = Math.max(1, data.closedFrames), sum = i => data.frames.reduce((s, f) => s + f[i], 0) / Math.max(1, data.frames.length);
		this.note.textContent = !data.enabled ? "This program sends nothing to a graphics card." : `Last ${num(data.frames.length)} frames: ${bytes(sum(1))} to the card, ${bytes(sum(3))} back, ${ms(sum(5) / 1000)} waited per frame. The table is an average of ${num(data.closedFrames, 0)}.`;
		this.table.set(data.sources.map(([name, , [ups, up, downs, down, , wait], active, streak]) => ({ name, ups: ups / frames, up: up / frames, downs: downs / frames, down: down / frames, wait: wait / frames / 1000, active: active / frames, streak })));
	}
};

export const network = {
	name: "network", every: 1000,
	open(host) {
		this.table = new Table([
			{ key: "name", name: "link", left: true }, { key: "sentPerSecond", name: "out", bar: true, show: rate }, { key: "receivedPerSecond", name: "in", bar: true, show: rate },
			{ key: "packetsSentPerSecond", name: "packets out/s" }, { key: "packetsReceivedPerSecond", name: "packets in/s" }, { key: "roundTrip", name: "round trip ms" }, { key: "jitter", name: "jitter ms" }, { key: "queue", name: "queue ms" },
			{ key: "lostPerSecond", name: "lost/s", show: v => el("span", { class: v > 0 ? "bad" : "" }, num(v)) }, { key: "packetsLost", name: "lost in all", show: whole }, { key: "sendsRefused", name: "sends refused", show: whole },
			{ key: "bytesSent", name: "sent in all", show: bytes }, { key: "bytesReceived", name: "received in all", show: bytes }
		], { sort: "sentPerSecond" });
		host.append(el("div", { class: "bar" }, search(this.table)), this.table.root);
		this.refresh();
	},
	async refresh() { const data = await get("links"); if (data) this.table.set(data.links); }
};

export const counters = {
	name: "counters", every: 1000,
	open(host) {
		const unit = (v, r) => v == null ? "" : num(v) + (r.time ? " ms" : "");
		this.counts = new Table([{ key: "name", name: "counter", left: true }, { key: "perSecond", name: "per second", show: unit }, { key: "samplesPerSecond", name: "calls per second" }, { key: "each", name: "each", show: unit }, { key: "total", name: "in all", show: unit }], { sort: "name", down: false });
		this.levels = new Table([{ key: "name", name: "level", left: true }, { key: "value", name: "now" }], { sort: "name", down: false });
		this.shapes = new Table([{ key: "name", name: "distribution", left: true }, { key: "p50", name: "median", show: unit }, { key: "p95", name: "95 %", show: unit }, { key: "p99", name: "99 %", show: unit }, { key: "longest", name: "largest", show: unit }, { key: "mean", name: "mean", show: unit }, { key: "samples", name: "samples", show: whole }], { sort: "name", down: false });
		const tables = [this.counts, this.levels, this.shapes];
		const words = el("input", { type: "search", placeholder: "search", oninput: e => { for (const t of tables) { t.filter = e.target.value; t.draw(); } } });
		host.append(el("div", { class: "bar" }, words), this.counts.root, el("div", { class: "columns" }, el("div", {}, el("h2", {}, "levels"), this.levels.root), el("div", {}, el("h2", {}, "distributions"), this.shapes.root)));
		this.refresh();
	},
	async refresh() {
		const data = await get("counters?seconds=" + state.seconds);
		if (!data) return;
		this.counts.set(data.counters.map(c => ({ ...c, each: c.samples ? c.total / c.samples : null })));
		this.levels.set(data.gauges);
		this.shapes.set(data.histograms);
	}
};
