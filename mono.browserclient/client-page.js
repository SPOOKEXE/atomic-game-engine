// Starts the client in this page.
//
// The address says what to play:
//   ?demo=Playground         a demo this page was packed with
//   &arg=--stats&arg=...     any other command line option of the client, one part each
//
// Everything after the start is the client's own: it draws, reads the keys and shows the menus.

const page = {
	cover: document.getElementById("cover"),
	message: document.getElementById("message"),
	bar: document.getElementById("bar"),
	detail: document.getElementById("detail"),
	choices: document.getElementById("choices"),
	canvas: document.getElementById("canvas"),
};

// The last lines the client logged as errors, for the page to show when it stops.
const complaints = [];

function say(message, detail = "", state = "loading") {
	page.cover.hidden = false;
	page.cover.dataset.state = state;
	page.message.textContent = message;
	page.detail.textContent = detail;
}

function fail(message, detail = "") {
	console.error(message, detail);
	say(message, detail, "failed");
}

// Why this browser cannot run the client, or nothing.
async function missing() {
	if (!globalThis.isSecureContext) return "Open this page over https, or from localhost.";
	if (!globalThis.crossOriginIsolated)
		return "The server of this page has to send Cross-Origin-Opener-Policy: same-origin and Cross-Origin-Embedder-Policy: require-corp.";
	if (!("Suspending" in WebAssembly)) return "This browser cannot suspend WebAssembly (JSPI). Chrome 137 and later can.";
	if (!navigator.gpu) return "This browser has no WebGPU.";
	// A browser that has only just started can answer nothing while its GPU process comes up.
	for (let tries = 0; tries < 20; ++tries) {
		const adapter = await navigator.gpu.requestAdapter({ powerPreference: "high-performance" });
		if (adapter && !adapter.features.has("texture-component-swizzle"))
			return "This browser's WebGPU cannot reorder a texture's channels (texture-component-swizzle). A newer one can.";
		if (adapter) return "";
		await new Promise((resolve) => setTimeout(resolve, 100));
	}
	return "WebGPU found no graphics card it may use.";
}

const MEBIBYTE = 1 << 20;

// The packers and the program report "Downloading data... (done/total)" in bytes.
function progress(text) {
	const amount = /\((\d+)\/(\d+)\)/.exec(text);
	if (!amount) return;
	const [done, total] = [Number(amount[1]), Number(amount[2])];
	if (total < MEBIBYTE) return;
	page.bar.style.transform = `scaleX(${done / total})`;
	page.detail.textContent = `${(done / MEBIBYTE).toFixed(1)} of ${(total / MEBIBYTE).toFixed(1)} MiB`;
}

function load(source) {
	return new Promise((resolve, reject) => {
		const script = document.createElement("script");
		script.src = source;
		script.onload = resolve;
		script.onerror = () => reject(new Error(`${source} could not be fetched`));
		document.body.append(script);
	});
}

async function start(demo, extra) {
	say("Loading");
	const why = await missing();
	if (why) return fail("This browser cannot run the client", why);

	const options = ["--vsync", ...extra];
	if (demo) options.unshift("--script", `/atomic/assets/examples/${demo}/${demo}.luau`);
	globalThis.Module = {
		canvas: page.canvas,
		arguments: options,
		thisProgram: "/atomic/client/client",
		setStatus: progress,
		print: (line) => console.log(line),
		printErr: (line) => {
			if (/error|critical|abort/i.test(line)) complaints.splice(0, Math.max(0, complaints.length - 7), line);
			console.warn(line);
		},
		onRuntimeInitialized: () => say("Starting"),
		// The SDL backend says so once the first picture is on the canvas.
		onFirstFrame: () => (page.cover.hidden = true),
		onAbort: (reason) => fail("The client stopped", [String(reason), ...complaints].join("\n")),
		onExit: (code) =>
			code === 0 ? say("The client has ended", "", "choose") : fail(`The client ended with ${code}`, complaints.join("\n")),
	};
	try {
		await load("engine.js");
		if (demo) await load(`demo-${encodeURIComponent(demo)}.js`);
		await load("client.js");
	} catch (error) {
		return fail("The page is not complete", error.message);
	}
	page.canvas.addEventListener("contextmenu", (event) => event.preventDefault());
	page.canvas.addEventListener("pointerdown", () => page.canvas.focus());
	page.canvas.focus();
}

const address = new URLSearchParams(location.search);
const demos = await (await fetch("demos.json")).json();
const wanted = address.get("demo");
if (wanted !== null && !demos.includes(wanted)) {
	fail("There is no such demo here", demos.join(", "));
} else if (wanted === null && !address.has("arg")) {
	say("Choose a demo", "", "choose");
	for (const demo of demos) {
		const link = document.createElement("a");
		link.href = `?demo=${encodeURIComponent(demo)}`;
		link.textContent = demo;
		page.choices.append(link);
	}
} else {
	await start(wanted, address.getAll("arg"));
}
