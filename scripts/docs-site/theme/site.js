// The sidebar, the search in it, and small helpers. Everything a page says is in
// its HTML; this only helps to find it. Works from a file:// folder too, so the
// data comes from script files and never from fetch.
"use strict";

(() => {
	const body = document.body;
	const root = body.dataset.root;
	const here = body.dataset.url;
	const tree = document.getElementById("tree");
	const results = document.getElementById("results");
	const input = document.getElementById("search");

	const make = (tag, text, name) => {
		const node = document.createElement(tag);
		if (text !== undefined) node.textContent = text;
		if (name) node.className = name;
		return node;
	};

	// A session's choices. Storage can be refused, and then nothing is kept.
	const kept = (key, value) => {
		try {
			if (value === undefined) return sessionStorage.getItem(key);
			sessionStorage.setItem(key, value);
		} catch {
			return null;
		}
	};

	// -- the tree -----------------------------------------------------------

	const tab = body.dataset.tab;
	const groups = tab
		? window.NAV[tab] ?? []
		: Object.keys(window.NAV).map((ident) => [window.TABS[ident], window.NAV[ident].map((group) => [group[0], group[1][0][1]])]);
	const opened = new Set(JSON.parse(kept(`open:${tab}`) ?? "[]"));
	for (const [title, pages] of groups) {
		const group = make("details");
		const current = pages.some((page) => page[1] === here);
		group.open = current || opened.has(title) || groups.length < 4 || !tab;
		group.append(make("summary", title));
		// Long tabs hold hundreds of links, so a closed group has none yet.
		const fill = () => {
			if (group.children.length > 1) return;
			for (const [name, url, kind] of pages) {
				const link = make("a", name);
				link.href = root + url;
				if (kind) link.append(make("span", kind));
				if (url === here) link.setAttribute("aria-current", "page");
				group.append(link);
			}
		};
		if (group.open) fill();
		group.addEventListener("toggle", () => {
			if (group.open) {
				fill();
				opened.add(title);
			} else {
				opened.delete(title);
			}
			kept(`open:${tab}`, JSON.stringify([...opened]));
		});
		tree.append(group);
	}
	const place = kept(`scroll:${tab}`);
	if (place) tree.scrollTop = Number(place);
	const at = tree.querySelector("[aria-current]");
	if (at) {
		const box = at.getBoundingClientRect();
		const frame = tree.getBoundingClientRect();
		if (box.top < frame.top || box.bottom > frame.bottom) tree.scrollTop += box.top - frame.top - frame.height / 3;
	}
	addEventListener("pagehide", () => kept(`scroll:${tab}`, tree.scrollTop));

	// -- search -------------------------------------------------------------

	// What a match is worth by the kind of thing it is, best first.
	const KINDS = {
		class: 40, service: 40, type: 36, library: 36, enum: 34, global: 34, list: 32, learn: 30, guide: 28,
		method: 22, function: 22, property: 20, event: 20, constructor: 18, constant: 18, value: 18,
		table: 16, module: 14, item: 10, engine: 10, example: 8, project: 4,
	};
	const MOST = 60;
	let loading;
	let selected = -1;

	const load = () => {
		loading ??= new Promise((done, failed) => {
			const script = make("script");
			script.src = `${root}assets/search.js`;
			script.onload = () => {
				for (const row of window.SEARCH) {
					row.low = row[0].toLowerCase();
					row.where = row[2].toLowerCase();
					// `gsa` finds `GetSurfaceAt`.
					row.caps = row[0].replace(/[^A-Z0-9]/g, "").toLowerCase();
					row.text = row[4].toLowerCase();
				}
				done();
			};
			script.onerror = failed;
			document.head.append(script);
		});
		return loading;
	};

	// How well one word fits a row; 0 is not at all.
	const fit = (row, word) => {
		if (row.low === word) return 100;
		if (row.low === `enum.${word}`) return 98;
		if (row.low.startsWith(word)) return 80 - Math.min(20, row.low.length - word.length);
		if (word.length > 1 && row.caps.startsWith(word)) return 56;
		const inside = row.low.indexOf(word);
		if (inside > 0) return /[a-z]/.test(row[0][inside]) && /\w/.test(row[0][inside - 1]) ? 34 : 50;
		if (row.where === word || row.where === `enum.${word}`) return 30;
		if (row.where.includes(word)) return 18;
		if (row.text.includes(word)) return 12;
		return 0;
	};

	const search = (query) => {
		// `Humanoid:Move` and `Humanoid.Move` are an owner and a member.
		const words = query.toLowerCase().replace(/["'()]/g, " ").split(/[\s:.]+/).filter(Boolean);
		const found = [];
		if (!words.length) return found;
		for (const row of window.SEARCH) {
			let score = 0;
			for (const word of words) {
				const worth = fit(row, word);
				if (!worth) {
					score = 0;
					break;
				}
				score += worth;
			}
			if (!score) continue;
			score = score / words.length + (KINDS[row[1]] ?? 0) / 2;
			if (row[2].startsWith("Instance")) score += 1;
			if (words.length > 1 && row.where.replace("enum.", "") === words.at(-2) && row.low.startsWith(words.at(-1))) score += 60;
			found.push([score, row]);
		}
		found.sort((a, b) => b[0] - a[0] || a[1][0].length - b[1][0].length || (a[1][0] < b[1][0] ? -1 : 1));
		return found.map((entry) => entry[1]);
	};

	const marked = (text, words) => {
		const node = make("b");
		const low = text.toLowerCase();
		const word = words.find((each) => low.includes(each));
		if (!word) {
			node.textContent = text;
			return node;
		}
		const from = low.indexOf(word);
		node.append(text.slice(0, from), make("mark", text.slice(from, from + word.length)), text.slice(from + word.length));
		return node;
	};

	const show = () => {
		const query = input.value.trim();
		tree.hidden = Boolean(query);
		results.hidden = !query;
		if (!query) return;
		const words = query.toLowerCase().split(/[\s:.]+/).filter(Boolean);
		const rows = search(query);
		selected = rows.length ? 0 : -1;
		results.replaceChildren(
			...rows.slice(0, MOST).map((row, index) => {
				const link = make("a", undefined, index ? "" : "at");
				link.href = root + row[3];
				const top = make("div", undefined, "top");
				top.append(marked(row[0], words), make("span", row[1]));
				link.append(top, make("div", row[4] ? `${row[2]}: ${row[4]}` : row[2], "in"));
				return link;
			}),
			make("p", rows.length > MOST ? `${rows.length} results, the best ${MOST} shown.` : rows.length ? `${rows.length} result${rows.length > 1 ? "s" : ""}.` : `Nothing is named "${query}".`),
		);
		results.scrollTop = 0;
	};

	const move = (step) => {
		const links = results.querySelectorAll("a");
		if (!links.length) return;
		links[selected]?.classList.remove("at");
		selected = (selected + step + links.length) % links.length;
		links[selected].classList.add("at");
		links[selected].scrollIntoView({ block: "nearest" });
	};

	input.addEventListener("focus", () => load().then(show, () => {}));
	input.addEventListener("input", () => load().then(show, () => results.replaceChildren(make("p", "The search list did not load."))));
	input.addEventListener("keydown", (event) => {
		if (event.key === "ArrowDown" || event.key === "ArrowUp") {
			event.preventDefault();
			move(event.key === "ArrowDown" ? 1 : -1);
		} else if (event.key === "Enter") {
			// The list may still be loading when a fast typist presses it.
			load().then(() => {
				results.querySelectorAll("a")[selected]?.click();
			}, () => {});
		} else if (event.key === "Escape") {
			input.value = "";
			show();
			input.blur();
		}
	});
	addEventListener("keydown", (event) => {
		const typing = /^(INPUT|TEXTAREA|SELECT)$/.test(event.target.tagName ?? "");
		if ((event.key === "/" && !typing) || (event.key.toLowerCase() === "k" && (event.ctrlKey || event.metaKey))) {
			event.preventDefault();
			body.classList.add("side-open");
			input.focus();
			input.select();
		}
	});
	// A result on this same page closes the list, since no load does it.
	results.addEventListener("click", (event) => {
		const link = event.target.closest("a");
		if (link && new URL(link.href).pathname === location.pathname) {
			body.classList.remove("side-open");
		}
	});

	// `index.html?q=word` opens with the search done, for a browser's own keyword.
	const asked = new URLSearchParams(location.search).get("q");
	if (asked) {
		input.value = asked;
		body.classList.add("side-open");
		load().then(show, () => {});
	}

	const menu = document.querySelector(".menu");
	menu.addEventListener("click", () => menu.setAttribute("aria-expanded", String(body.classList.toggle("side-open"))));

	// -- the page -----------------------------------------------------------

	addEventListener("DOMContentLoaded", () => {
		for (const button of document.querySelectorAll(".copy")) {
			button.addEventListener("click", async () => {
				await navigator.clipboard.writeText(button.parentElement.querySelector("code").textContent);
				button.textContent = "Copied";
				setTimeout(() => (button.textContent = "Copy"), 1200);
			});
		}

		// The list on the right follows the reader.
		const links = new Map([...document.querySelectorAll(".contents a")].map((link) => [decodeURIComponent(link.hash.slice(1)), link]));
		const marks = [...links.keys()].map((id) => document.getElementById(id)).filter(Boolean);
		if (!marks.length) return;
		let current;
		const follow = () => {
			const line = 80;
			let last = marks[0];
			for (const mark of marks) {
				if (mark.getBoundingClientRect().top > line) break;
				last = mark;
			}
			const link = links.get(last.id);
			if (link === current) return;
			current?.classList.remove("at");
			current = link;
			current.classList.add("at");
			const box = current.offsetTop;
			const list = document.querySelector(".contents");
			if (box < list.scrollTop + 24 || box > list.scrollTop + list.clientHeight - 24) list.scrollTop = box - list.clientHeight / 2;
		};
		addEventListener("scroll", follow, { passive: true });
		follow();
	});
})();
