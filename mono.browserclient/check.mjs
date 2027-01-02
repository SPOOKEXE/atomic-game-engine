// Opens the page in a headless Chrome, waits, and answers what it said and showed.
//
//   node check.mjs URL [--picture=FILE.png] [--seconds=20] [--settle=2] [--until=REGEX]
//                      [--keys=w:1500,space:100] [--arg=--chrome-switch]... [--all] [--card]
//                      [--resize=900x500] [--mouse=left:250x570,right:640x300:840x300,wheel:640x300:-300]
//                      [--type=TEXT]
//
// The mouse clicks where it is told or drags to the second place, or turns its wheel. It goes before the text,
// and the text before the keys.
//
// Draws in software, which any machine can. --card draws on the graphics card, on Linux through Vulkan.
//
// Ends with 1 when the page threw, the client logged an error, WebGPU refused something or no
// picture came. $CHROME names the browser; scripts/toolchain/browser-setup.sh --chrome fetches one.
//
// It speaks the DevTools protocol over a pipe, so it needs no package.

import { spawn } from "node:child_process";
import fs from "node:fs";
import os from "node:os";
import path from "node:path";
import { fileURLToPath } from "node:url";

const options = { picture: "", seconds: 20, settle: 2, until: "", keys: "", resize: "", mouse: "", type: "", arg: [], all: false, card: false };
let url = "";
for (const given of process.argv.slice(2)) {
	const named = /^--([a-z]+)(?:=(.*))?$/s.exec(given);
	if (!named) url = given;
	else if (named[1] === "arg") options.arg.push(named[2]);
	else if (named[1] === "all" || named[1] === "card") options[named[1]] = true;
	else if (named[1] in options) options[named[1]] = named[2];
	else throw new Error(`unknown option ${given}`);
}

const here = path.dirname(fileURLToPath(import.meta.url));
const chrome = process.env.CHROME ?? path.join(here, "../.cache/vendor/chrome/chrome-linux64/chrome");
const profile = fs.mkdtempSync(path.join(os.tmpdir(), "browser-check-"));
const browser = spawn(
	chrome,
	[
		"--headless=new", "--no-first-run", "--disable-sync", `--user-data-dir=${profile}`,
		"--remote-debugging-pipe", "--enable-unsafe-webgpu", "--use-angle=gl-egl",
		"--ozone-platform=headless", "--window-size=1280,800", "--autoplay-policy=no-user-gesture-required",
		// Without its own drawing on the card, a headless Chrome can read the canvas of a page that has.
		...(options.card ? ["--enable-features=Vulkan", "--disable-gpu-compositing"] : []),
		...options.arg, "about:blank",
	],
	{ stdio: ["ignore", "ignore", "ignore", "pipe", "pipe"] },
);

// A browser that closes takes its end of the pipes along.
for (const pipe of [browser.stdio[3], browser.stdio[4]]) pipe.on("error", () => {});

let serial = 0;
const waiting = new Map();
function send(method, params = {}, sessionId = undefined) {
	return new Promise((resolve) => {
		waiting.set(++serial, resolve);
		browser.stdio[3].write(`${JSON.stringify({ id: serial, method, params, sessionId })}\0`);
	});
}

const lines = new Map();
let faults = 0;
let ready;
const until = options.until ? new RegExp(options.until) : null;
const reached = new Promise((resolve) => (ready = resolve));

function hear(line, fault) {
	const text = line.trimEnd();
	const times = (lines.get(text.replace(/^\S*\[[\d:.]+\] /, "")) ?? 0) + 1;
	lines.set(text.replace(/^\S*\[[\d:.]+\] /, ""), times);
	const wrong = fault || /\[(error|critical)\]|WebGPU uncaptured|^\[Invalid|While (calling|validating)/.test(text);
	if (wrong) ++faults;
	if (times <= 2 && (options.all || wrong || /\[warning\]/.test(text))) console.log(text.slice(0, 4000));
	if (until?.test(text)) ready("matched");
}

const attach = (session) =>
	Promise.all([
		send("Runtime.enable", {}, session),
		send("Log.enable", {}, session),
		send("Target.setAutoAttach", { autoAttach: true, waitForDebuggerOnStart: false, flatten: true }, session),
	]);

let rest = Buffer.alloc(0);
browser.stdio[4].on("data", (data) => {
	rest = Buffer.concat([rest, data]);
	for (let end; (end = rest.indexOf(0)) >= 0; rest = rest.subarray(end + 1)) {
		const message = JSON.parse(rest.subarray(0, end));
		const { method, params } = message;
		if (message.id) {
			waiting.get(message.id)?.(message);
			waiting.delete(message.id);
		} else if (method === "Runtime.consoleAPICalled") {
			const text = params.args.map((value) => value.value ?? value.description ?? "").join(" ");
			hear(text, params.type === "error");
		} else if (method === "Runtime.exceptionThrown") {
			hear(params.exceptionDetails.exception?.description ?? params.exceptionDetails.text, true);
		} else if (method === "Log.entryAdded") {
			hear(params.entry.text, params.entry.level === "error" || /WebGPU|WGSL|GPUValidation/.test(params.entry.text));
		} else if (method === "Target.attachedToTarget") {
			void attach(params.sessionId);
		}
	}
});

const target = await send("Target.createTarget", { url: "about:blank" });
const session = (await send("Target.attachToTarget", { targetId: target.result.targetId, flatten: true })).result.sessionId;
await Promise.all([attach(session), send("Page.enable", {}, session)]);
await send("Page.navigate", { url }, session);

const sleep = (seconds) => new Promise((resolve) => setTimeout(resolve, seconds * 1000));
const ask = async (expression) =>
	(await send("Runtime.evaluate", { expression, returnByValue: true }, session)).result?.result?.value;

// The page takes its cover away with the first picture, and names a failure on it.
const state = `(() => { const c = document.getElementById("cover"); return !c ? "" : c.hidden ? "playing" : c.dataset.state; })()`;
let shown = "";
const end = Date.now() + options.seconds * 1000;
void (async () => {
	while (Date.now() < end) {
		shown = (await ask(state)) ?? "";
		if (shown === "failed" || (shown === "playing" && !until)) return ready(shown);
		await sleep(0.1);
	}
	ready("timeout");
})();
const why = await reached;

if (options.resize) {
	await sleep(Number(options.settle));
	const [width, height] = options.resize.split("x").map(Number);
	await send("Emulation.setDeviceMetricsOverride", { width, height, deviceScaleFactor: 1, mobile: false }, session);
}
const KEYS = { space: ["Space", " ", 32], enter: ["Enter", "Enter", 13], esc: ["Escape", "Escape", 27], slash: ["Slash", "/", 191] };
for (const letter of "abcdefghijklmnopqrstuvwxyz") {
	KEYS[letter] = [`Key${letter.toUpperCase()}`, letter, letter.toUpperCase().charCodeAt(0)];
}
await sleep(Number(options.settle));
const mouse = (type, x, y, more) => send("Input.dispatchMouseEvent", { type, x, y, ...more }, session);
for (const act of options.mouse.split(",").filter(Boolean)) {
	const [button, from, to] = act.split(":");
	const [x, y] = from.split("x").map(Number);
	await mouse("mouseMoved", x, y);
	await sleep(0.2);
	if (button === "wheel") {
		await mouse("mouseWheel", x, y, { deltaX: 0, deltaY: Number(to) });
	} else {
		const held = { button, buttons: button === "right" ? 2 : 1, clickCount: 1 };
		const [endX, endY] = to ? to.split("x").map(Number) : [x, y];
		await mouse("mousePressed", x, y, held);
		await sleep(0.1);
		// In steps, as a hand moves it.
		for (let step = 1; to && step <= 20; ++step) {
			await mouse("mouseMoved", x + ((endX - x) * step) / 20, y + ((endY - y) * step) / 20, held);
			await sleep(0.02);
		}
		await mouse("mouseReleased", endX, endY, { ...held, buttons: 0 });
	}
	await sleep(0.3);
}
// As a keyboard sends them, so that a letter that is also a shortcut of the client is seen as one.
const named = new Map(Object.values(KEYS).map((entry) => [entry[1], entry]));
for (const text of options.type) {
	const [code, , windowsVirtualKeyCode] = named.get(text) ?? ["", text, text.toUpperCase().charCodeAt(0)];
	const event = { code, key: text, windowsVirtualKeyCode };
	await send("Input.dispatchKeyEvent", { type: "keyDown", text, ...event }, session);
	// Let go within one frame, a key is one the game never saw held.
	await sleep(0.08);
	await send("Input.dispatchKeyEvent", { type: "keyUp", ...event }, session);
	await sleep(0.05);
}
for (const press of options.keys.split(",").filter(Boolean)) {
	const [name, held] = press.split(":");
	const [code, key, windowsVirtualKeyCode] = KEYS[name];
	const event = { code, key, windowsVirtualKeyCode, nativeVirtualKeyCode: windowsVirtualKeyCode };
	await send("Input.dispatchKeyEvent", { type: "keyDown", ...event }, session);
	await sleep(Number(held) / 1000);
	await send("Input.dispatchKeyEvent", { type: "keyUp", ...event }, session);
}
shown = await ask(state);
if (options.picture) {
	// A screenshot misses a canvas that was drawn on the card.
	const canvas = `(() => { const from = document.getElementById("canvas"), to = document.createElement("canvas");
		to.width = from.width; to.height = from.height; to.getContext("2d").drawImage(from, 0, 0);
		return to.toDataURL("image/png").split(",")[1]; })()`;
	const picture =
		options.card && shown === "playing"
			? await ask(canvas)
			: (await send("Page.captureScreenshot", { format: "png" }, session)).result.data;
	fs.writeFileSync(options.picture, Buffer.from(picture, "base64"));
}
for (const [text, times] of lines) if (times > 2) console.log(`${times} times: ${text.slice(0, 160)}`);
console.log(`${why}, now ${shown || "no page"}, ${faults} faults`);

void send("Browser.close");
await Promise.race([new Promise((resolve) => browser.on("exit", resolve)), sleep(2)]);
browser.kill();
fs.rmSync(profile, { recursive: true, force: true, maxRetries: 5, retryDelay: 100 });
process.exit(shown === "playing" && faults === 0 ? 0 : 1);
