// Starts the client in this page.
//
// The address says what to play:
//   ?demo=Playground         a demo this page was packed with
//   ?server=1.2.3.4:27015    a server that takes this page's origin (its --page-origin). A name, or a
//                            whole wss:// address of a proxy, is as good
//   &key=HEX                 the identity that server has to prove
//   &cert=HEX                a certificate that server may show, as its SHA-256. With one, the game goes
//                            over WebTransport, which a server's log gives the words for, and over a
//                            WebSocket when that cannot open. Repeat it for the certificate that follows
//   &arg=--stats&arg=...     any other command line option of the client, one part each
//
// A client that joins builds a scene of its own first, for which the empty one is packed.
//
// Everything after the start is the client's own: it draws, reads the keys and shows the menus.

const page = {
	cover: document.getElementById("cover"),
	message: document.getElementById("message"),
	bar: document.getElementById("bar"),
	detail: document.getElementById("detail"),
	choices: document.getElementById("choices"),
	join: document.getElementById("join"),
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

// How the client is told of a server. It knows servers by number, so one with a name gets a number
// from a range nobody uses, and the environment says which address stands behind it. Null when the
// text is no address.
function route(server) {
	if (/^\d+(\.\d+){3}:\d+$/.test(server) && location.protocol !== "https:") return { endpoint: server };
	const scheme = location.protocol === "https:" ? "wss" : "ws";
	let url;
	try {
		url = new URL(/^wss?:\/\//.test(server) ? server : `${scheme}://${server}`);
	} catch {
		return null;
	}
	const endpoint = `240.0.0.1:${url.port || (url.protocol === "wss:" ? 443 : 80)}`;
	return { endpoint, address: `${endpoint}=${url.href}` };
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

async function start({ demo, server, key, certificates, extra }) {
	say("Loading");
	const why = await missing();
	if (why) return fail("This browser cannot run the client", why);

	// Chrome needs half a minute to build each program that traces light.
	const options = ["--vsync", "--flag", "render.traced-light=false", ...extra];
	const way = server ? route(server) : null;
	if (server && !way) return fail("That is not the address of a server", server);
	if (way) options.push("--connect", way.endpoint);
	if (key) options.push("--server-key", key);
	if (demo) options.unshift("--script", `/atomic/assets/examples/${demo}/${demo}.luau`);
	globalThis.Module = {
		canvas: page.canvas,
		arguments: options,
		thisProgram: "/atomic/client/client",
		preRun: [
			(module) => {
				if (way?.address) module.ENV.ATOMIC_SERVER_URL = way.address;
				if (way && certificates.length !== 0)
					module.ENV.ATOMIC_SERVER_CERTIFICATES = `${way.endpoint}=${certificates.join(",")}`;
			},
		],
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
const server = address.get("server");
if (wanted !== null && !demos.includes(wanted)) {
	fail("There is no such demo here", demos.join(", "));
} else if (wanted === null && !server && !address.has("arg")) {
	say("Join a server, or choose a demo", "", "choose");
	page.join.hidden = false;
	for (const demo of demos) {
		const link = document.createElement("a");
		link.href = `?demo=${encodeURIComponent(demo)}`;
		link.textContent = demo;
		page.choices.append(link);
	}
} else {
	const scene = wanted ?? (demos.includes("Empty") ? "Empty" : null);
	await start({ demo: scene, server, key: address.get("key"), certificates: address.getAll("cert"), extra: address.getAll("arg") });
}
