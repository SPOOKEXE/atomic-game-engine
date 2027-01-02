// The frame around the views: header, the time they look back, and the live points.
import { el, put, get, command, choice, duration, setSystems } from "./util.js";
import { live } from "./live.js";
import { flame, worst, compare } from "./profile.js";
import { memory, worlds, threads, updates, traffic, network, counters } from "./tables.js";

export const state = {
	info: null,
	seconds: 60, // how far back the views look
	paused: false,
	columns: [], points: [], cores: []
};

/// Where a live column stands in a point.
export const column = name => state.columns.indexOf(name) + 1;

const KEPT_POINTS = 2400, LIVE_MILLISECONDS = 250;
const views = [live, worlds, flame, memory, threads, worst, updates, traffic, network, counters, compare];
const main = document.getElementById("main"), top = document.getElementById("top");
const status = el("span", { class: "dim" });
let current = null, timer = 0;
// The newest live point, whether the program answers, and when it said how long it runs.
let newest = 0, connected = false, greeted = 0;

/// Opens a view. The address after # says which, so the browser's back button works.
export const open = (name, options = {}) => {
	const query = new URLSearchParams(options).toString();
	location.hash = name + (query ? "?" + query : "");
};

const show = () => {
	const [name, query] = location.hash.slice(1).split("?");
	const view = views.find(v => v.name === decodeURIComponent(name)) ?? views[0];
	if (current) { clearInterval(timer); current.close?.(); }
	current = view;
	main.className = view.full ? "full" : "";
	main.replaceChildren();
	view.open(main, Object.fromEntries(new URLSearchParams(query ?? "")));
	if (view.every) timer = setInterval(() => { if (!state.paused && !document.hidden) view.refresh(); }, view.every);
	header();
};

export const refresh = () => current?.refresh?.(true);

const pause = () => { state.paused = !state.paused; header(); };

const header = () => put(top,
	el("span", { class: "group" }, views.map(v => el("button", { class: v === current ? "on" : "", onclick: () => open(v.name) }, v.name))),
	el("span", { class: "group" }, "last", choice([[10, "10 s"], [60, "1 min"], [300, "5 min"], [600, "10 min"]], state.seconds, s => { state.seconds = s; header(); refresh(); })),
	el("button", { class: state.paused ? "on" : "", title: "Space", onclick: pause }, state.paused ? "paused" : "pause"),
	el("button", { title: "Forgets the frames measured so far", onclick: async () => { await command("clear"); refresh(); } }, "clear"),
	el("span", { class: "gap" }), status);

addEventListener("keydown", e => {
	if (e.target.matches("input, select, button")) return;
	if (e.key === " ") { e.preventDefault(); pause(); }
	else current?.key?.(e);
});
addEventListener("hashchange", show);

const greet = async () => {
	const info = await get("info");
	if (!info) return false;
	// Another program, or the same one started again: what is on screen is not its own.
	const isNew = state.info && (info.program !== state.info.program || info.up < state.info.up);
	state.info = info;
	greeted = performance.now();
	setSystems(info.categories);
	document.title = `${info.program} - Atomic profiler`;
	if (isNew) { state.points = []; newest = 0; show(); }
	return true;
};

const follow = async () => {
	const data = document.hidden && connected ? undefined : await get("live?after=" + newest);
	if (data === null) {
		connected = false;
		status.textContent = "no answer from the program";
		status.className = "bad";
	} else if (data) {
		if (!connected) connected = await greet();
		if (data.newest < newest) state.points = [];
		newest = data.newest;
		state.columns = data.columns;
		state.points = state.points.concat(data.points).slice(-KEPT_POINTS);
		state.cores = data.cores;
		const { info } = state;
		status.className = "dim";
		status.textContent = `${info.program} ${info.version}${info.optimised ? "" : ", not optimised"}, up ${duration(info.up + (performance.now() - greeted) / 1000)}`;
		if (!state.paused && data.points.length) current?.live?.();
	}
	setTimeout(follow, connected ? LIVE_MILLISECONDS : 1000);
};

while (!await greet()) {
	put(main, "Waiting for the program.");
	await new Promise(done => setTimeout(done, 1000));
}
connected = true;
show();
follow();
