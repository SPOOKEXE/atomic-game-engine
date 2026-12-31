// Shared helpers: elements, numbers, requests, colours, the tooltip, the sortable table and the call trees.

export const el = (tag, attributes, ...children) => {
	const e = document.createElement(tag);
	for (const [k, v] of Object.entries(attributes ?? {})) {
		if (v == null || v === false) continue;
		if (k.startsWith("on")) e[k] = v;
		else if (k === "class") e.className = v;
		else if (k === "style") e.style.cssText = v;
		else e.setAttribute(k, v === true ? "" : v);
	}
	e.append(...children.flat().filter(c => c != null && c !== false));
	return e;
};

/// Replaces what is inside an element. Missing parts may be null.
export const put = (parent, ...children) => parent.replaceChildren(...children.flat().filter(c => c != null && c !== false));

export const num = (v, digits) => {
	if (v == null || Number.isNaN(v)) return "";
	const a = Math.abs(v);
	digits ??= a >= 100 || Number.isInteger(v) ? 0 : a >= 10 ? 1 : a >= 1 ? 2 : 3;
	return v.toLocaleString("en-US", { minimumFractionDigits: digits, maximumFractionDigits: digits });
};
export const ms = v => v == null ? "" : `${num(v, v >= 100 ? 0 : v >= 10 ? 1 : v >= 1 ? 2 : 3)} ms`;
export const bytes = v => {
	if (v == null) return "";
	const a = Math.abs(v);
	return a >= 2 ** 30 ? num(v / 2 ** 30, 2) + " GiB" : a >= 2 ** 20 ? num(v / 2 ** 20, 1) + " MiB" : a >= 1024 ? num(v / 1024, 1) + " KiB" : num(v, 0) + " B";
};
export const duration = s => s == null ? "" : s >= 3600 ? `${Math.floor(s / 3600)} h ${Math.floor(s % 3600 / 60)} min` : s >= 60 ? `${Math.floor(s / 60)} min ${Math.floor(s % 60)} s` : `${num(s, s >= 10 ? 0 : 1)} s`;

/// The first round step of at least `raw`, for the marks of an axis. Bytes are round in powers of two.
export const roundStep = (raw, binary) => {
	const power = binary ? 2 ** (10 * Math.max(0, Math.floor(Math.log2(raw) / 10))) : 10 ** Math.floor(Math.log10(raw));
	return (binary ? [1, 2, 4, 8, 16, 32, 64, 128, 256, 512, 1024] : [1, 2, 5, 10]).map(s => s * power).find(s => s >= raw) ?? raw;
};

/// Null when the program does not answer, or has no such thing.
export const get = async path => {
	try {
		const r = await fetch("api/" + path);
		return r.ok ? await r.json() : null;
	} catch { return null; }
};
export const command = async path => {
	try { return (await fetch("api/" + path, { method: "PUT" })).ok; } catch { return false; }
};
export const download = (name, text) => {
	const address = URL.createObjectURL(new Blob([text]));
	el("a", { href: address, download: name }).click();
	setTimeout(() => URL.revokeObjectURL(address), 10000);
};

// Colour says which system the work is for. Grey is work nobody named, and waiting.
export const groups = [
	["ECS, simulation", "#338ced", ["ECS", "sim"]],
	["scripts", "#e76624", ["script"]],
	["physics, animation, cloth", "#00a888", ["physics", "animation", "bones", "cloth"]],
	["terrain, weather, particles", "#d28e05", ["terrain", "weather", "particles"]],
	["network, assets", "#e24d8b", ["net", "assets"]],
	["interface, audio", "#0aac23", ["gui", "audio"]],
	["rendering, GPU", "#9887ef", ["render", "GPU"]],
	["images, portals", "#eb6263", ["images", "portals"]],
	["engine", "#5a5a5a", ["engine"]],
	["waiting", "#2f2f35", ["IDLE"]]
];
export const colors = ["#338ced", "#e76624", "#00a888", "#d28e05", "#e24d8b", "#0aac23", "#9887ef", "#eb6263"];
let systems = [], systemColors = [];
export const setSystems = categories => {
	systems = categories.map(c => c.name);
	systemColors = systems.map(name => groups.find(g => g[2].includes(name))?.[1] ?? "#5a5a5a");
};
export const systemName = index => systems[index] ?? "";
export const systemColor = index => systemColors[index] ?? "#5a5a5a";
export const mark = color => el("span", { class: "mark", style: "background:" + color });
export const legend = () => el("span", { class: "group legend" }, groups.map(([name, c]) => el("span", {}, mark(c), name)));

const tip = document.getElementById("tip");
export const showTip = (event, text) => {
	if (!text) { tip.style.display = "none"; return; }
	if (tip.textContent !== text) tip.textContent = text;
	tip.style.display = "block";
	const { width, height } = tip.getBoundingClientRect();
	tip.style.left = Math.max(0, Math.min(event.clientX + 14, innerWidth - width - 4)) + "px";
	tip.style.top = (event.clientY + 16 + height > innerHeight ? Math.max(0, event.clientY - height - 8) : event.clientY + 16) + "px";
};

/// A canvas as sharp as the screen, cleared, or null while it has no size.
export const canvas2d = (canvas, width, height) => {
	if (!width || !height) return null;
	const dpr = Math.min(devicePixelRatio || 1, 32000 / width, 32000 / height);
	canvas.width = Math.round(width * dpr); canvas.height = Math.round(height * dpr);
	const g = canvas.getContext("2d");
	g.scale(dpr, dpr);
	return g;
};

/// Buttons of which one is chosen. options: [value, text] or a value alone.
export const choice = (options, chosen, choose) => options.map(o => {
	const [value, text] = Array.isArray(o) ? o : [o, o];
	return el("button", { class: value === chosen ? "on" : "", onclick: () => choose(value) }, text);
});

export const search = table => el("input", { type: "search", placeholder: "search", value: table.filter, oninput: e => { table.filter = e.target.value; table.draw(); } });

/* A table that keeps its order, search and open row when the data is replaced.
   Columns: { key, name, left, show(value, row), title, bar }. `bar` draws the share of the largest value, or of `bar` itself
   if it is a number, and `optional` hides a column without values. `detail(row)` fills the row below an opened one. */
export class Table {
	constructor(columns, { sort, down = true, detail, click, opened, id, limit = 400 }) {
		Object.assign(this, { columns, sort, down, detail, click, opened, id: id ?? (r => r.name), limit, rows: [], open: null, filter: "" });
		this.root = el("table");
	}
	set(rows) { this.rows = rows; this.draw(); return this.root; }
	toggle(id) { this.open = this.open === id ? null : id; this.draw(); this.opened?.(this.open); }
	draw() {
		const columns = this.columns.filter(c => !c.optional || this.rows.some(r => r[c.key]));
		const words = this.filter.toLowerCase();
		const rows = words ? this.rows.filter(r => columns.some(c => c.left && String(r[c.key] ?? "").toLowerCase().includes(words))) : [...this.rows];
		const key = this.sort, sign = this.down ? -1 : 1;
		rows.sort((a, b) => {
			const x = a[key], y = b[key];
			if (x == null || y == null) return (x == null) - (y == null);
			return (typeof x === "string" ? x.localeCompare(y) : x - y) * sign;
		});
		const most = {};
		for (const c of columns) if (c.bar) most[c.key] = c.bar !== true ? c.bar : rows.reduce((m, r) => Math.max(m, r[c.key] ?? 0), 1e-9);
		const body = el("tbody");
		for (const row of rows.slice(0, this.limit)) {
			const id = this.id(row), opened = this.detail && this.open === id;
			const act = this.click ?? (this.detail && (() => this.toggle(id)));
			body.append(el("tr", { class: (act ? "click" : "") + (opened ? " open" : ""), onclick: act && (e => e.target.closest("button, a") || act(row)) }, columns.map(c => {
				const value = c.show ? c.show(row[c.key], row) : typeof row[c.key] === "number" ? num(row[c.key]) : row[c.key] ?? "";
				const cell = el("td", { class: (c.left ? "l wide" : "") + (c.bar ? " cell" : ""), title: c.left && typeof row[c.key] === "string" && row[c.key].length > 40 ? row[c.key] : null }, value);
				if (c.bar && row[c.key] > 0) cell.append(el("i", { style: `width:${Math.min(1, row[c.key] / most[c.key]) * 100}%` }));
				return cell;
			})));
			if (opened) body.append(el("tr", {}, el("td", { class: "detail", colspan: columns.length }, this.detail(row))));
		}
		if (rows.length > this.limit) body.append(el("tr", {}, el("td", { class: "l dim", colspan: columns.length }, `${num(rows.length - this.limit)} more`)));
		if (!rows.length) body.append(el("tr", {}, el("td", { class: "l dim", colspan: columns.length }, this.rows.length ? "nothing with this name" : "nothing yet")));
		this.root.replaceChildren(el("thead", {}, el("tr", {}, columns.map(c => el("th", {
			class: c.left ? "l" : "", title: c.title, onclick: () => { this.down = this.sort === c.key ? !this.down : !c.left; this.sort = c.key; this.draw(); }
		}, c.name + (this.sort === c.key ? (this.down ? " \u2193" : " \u2191") : ""))))), body);
	}
}

const link = (all, parent, node) => {
	node.parent = parent >= 0 ? all[parent] : null;
	node.children = [];
	(node.parent?.children ?? all.roots).push(node);
	all.push(node);
};
const forest = () => { const all = []; all.roots = []; return all; };

/// The spans of one frame. `beside` is work that may lie next to the other children of its parent.
export const readSpans = (spans, names) => {
	const all = forest();
	for (const [name, parent, start, total, self, flags] of spans)
		link(all, parent, { name: names[name][0], system: names[name][1], start, total, self, calls: 1, max: total, reported: (flags & 1) > 0, beside: (flags & 2) > 0 });
	return { roots: all.roots, all };
};

/// Frames added up by path, as time of one frame. `lane` is 0 for the frame and 1 for the card.
export const readTree = (data, lane) => {
	const all = forest(), places = new Map(), per = Math.max(1, lane ? data.gpuFrames : data.frames);
	data.nodes.forEach(([name, parent, whose, total, self, max, calls], index) => {
		if (whose !== lane) return;
		places.set(index, all.length);
		link(all, places.get(parent) ?? -1, { name: data.names[name][0], system: data.names[name][1], total: total / per, self: self / per, max, calls: calls / per });
	});
	return { roots: all.roots, all };
};

/// Memory. `calls` is what a node holds itself and `count` includes what is below it. `counted` is false for what nobody accounts for.
export const readMemory = nodes => {
	const all = forest();
	for (const [name, parent, system, total, self, count, counted] of nodes)
		link(all, parent, { name, system, total, self, count, counted });
	for (const n of all) n.calls = n.count - n.children.reduce((s, c) => s + c.count, 0);
	return { roots: all.roots, all };
};

/// Nodes with the same path become one.
export const mergePaths = (nodes, parent = null) => {
	const merged = new Map();
	for (const n of nodes) {
		const key = n.system + n.name;
		let m = merged.get(key);
		if (!m) merged.set(key, m = { ...n, total: 0, self: 0, calls: 0, max: 0, parent, parts: [] });
		m.total += n.total; m.self += n.self; m.calls += n.calls; m.max = Math.max(m.max, n.max);
		m.parts.push(...n.children);
	}
	for (const m of merged.values()) { m.children = mergePaths(m.parts, m); delete m.parts; }
	return [...merged.values()];
};

/// One row per name over all nodes. The total leaves out calls inside a call of the same name.
export const byName = nodes => {
	const rows = new Map();
	for (const n of nodes) {
		const key = n.system + n.name;
		let r = rows.get(key);
		if (!r) rows.set(key, r = { id: key, name: n.name, system: n.system, systemName: systemName(n.system), total: 0, self: 0, calls: 0, max: 0 });
		r.self += n.self; r.calls += n.calls; r.max = Math.max(r.max, n.max ?? 0);
		let p = n.parent;
		while (p && (p.name !== n.name || p.system !== n.system)) p = p.parent;
		if (!p) r.total += n.total;
	}
	return [...rows.values()];
};
