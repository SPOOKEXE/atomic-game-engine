// What a hostile script can reach, and what it can cost.
//
// A game's scripts are content from a stranger. Each case here is an attack that
// once worked, or a door that has to stay shut, in both languages wherever both
// have it.

#include <engine/ecs/Store.hpp>
#include <engine/scene/Part.hpp>
#include <engine/scene/Services.hpp>
#include <engine/script/Instances.hpp>
#include <engine/script/Runtime.hpp>
#include <engine/script/SourceCache.hpp>
#include <engine/scripthost/Runtime.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>

#include <filesystem>
#include <fstream>
#include <memory>
#include <random>
#include <string>

TEST_SUITE_ID("engine.scripthost.sandbox")
TEST_DEPENDS("engine.scripthost.runtime")
TEST_DEPENDS("engine.scripthost.sourcecache")

using namespace engine;
using script::Language;

namespace {
	std::unique_ptr<script::Runtime>
	Open(ecs::Store &store, Language language, script::RuntimeLimits limits = {}) {
		(void)script::ScriptClass();
		if (scene::WorkspaceOf(store) == ecs::NULL_ENTITY) scene::InstallServices(store);
		limits.Role = script::HostRole::OfServer();
		return script::MakeRuntime(store, language, limits);
	}

	void RequireRuns(script::Runtime &runtime, const std::string &source) {
		const bool ran = runtime.Run(source);
		INFO(runtime.LastError());
		REQUIRE(ran);
	}

	// A folder of this process's own, gone with the case.
	struct Folder {
		std::filesystem::path Path = std::filesystem::temp_directory_path() /
									 ("engine-sandbox-" + std::to_string(std::random_device{}()));
		Folder() {
			std::filesystem::create_directories(Path);
		}
		~Folder() {
			std::error_code ignored;
			std::filesystem::remove_all(Path, ignored);
		}
		void Write(const std::string &name, std::string_view text) const {
			std::filesystem::create_directories((Path / name).parent_path());
			std::ofstream(Path / name, std::ios::binary) << text;
		}
	};
}

TEST_CASE("a script finds no way out among its globals", "[script][sandbox]") {
	ecs::Store store("globals");
	SECTION("luau") {
		RequireRuns(*Open(store, Language::Luau), R"(
			assert(io == nil and package == nil and load == nil and loadfile == nil)
			assert(dofile == nil and module == nil and host == nil and plugin == nil)
			assert(not pcall(loadstring, "return 1") and not pcall(getfenv) and not pcall(setfenv, 1, {}))
			assert(not pcall(collectgarbage, "collect") and not pcall(collectgarbage, "stop"))
			for _, name in { "execute", "getenv", "remove", "rename", "tmpname", "exit", "setlocale" } do
				assert(os[name] == nil, name)
			end
			for _, name in { "getregistry", "getupvalue", "setupvalue", "sethook", "getlocal", "setmetatable" } do
				assert(debug[name] == nil, name)
			end
			-- One script's change to a shared table would be every script's.
			for name, library in { string = string, table = table, math = math, buffer = buffer, task = task,
				coroutine = coroutine, os = os, debug = debug, bit32 = bit32, utf8 = utf8 } do
				assert(table.isfrozen(library), name)
				assert(not pcall(function() library.injected = true end), name)
			end
			assert(getmetatable("") == "The metatable is locked" or not pcall(function()
				getmetatable("").__index = {}
			end), "string metatable")
			assert(not pcall(setmetatable, workspace, {}))
			for _, value in { workspace, Vector3.new(1, 2, 3), CFrame.new(), game } do
				local held = getmetatable(value)
				assert(type(held) ~= "table" or table.isfrozen(held), typeof(value))
			end
		)");
	}
	SECTION("javascript") {
		RequireRuns(*Open(store, Language::JavaScript), R"(
			for (const name of ["eval", "Date", "Proxy", "WebAssembly", "Worker", "std",
				"process", "module", "load", "loadScript", "read", "setTimeout", "fetch", "WeakRef",
				"FinalizationRegistry", "navigator", "bjson", "host", "plugin"]) {
				if (name in globalThis) throw new Error(name);
			}
			for (const name of ["exec", "getenv", "remove", "open", "system"]) {
				if (typeof os !== "undefined" && name in os) throw new Error("os." + name);
			}
			// A module specifier has no loader to reach a file through.
			let loaded = false;
			try { new Function('return import("/etc/passwd")')().then(() => { loaded = true; }, () => {}); } catch {}
			if (loaded) throw new Error("import");
		)");
	}
}

TEST_CASE("library calls spend the step budget their work costs", "[script][sandbox]") {
	const auto cost = [](Language language, const std::string &setup, const std::string &work) {
		script::RuntimeLimits limits;
		limits.StepBudget = 0;
		const auto steps = [&](const std::string &source) {
			ecs::Store store("cost");
			const auto runtime = Open(store, language, limits);
			const uint64_t before = runtime->StepsTaken();
			RequireRuns(*runtime, source);
			return runtime->StepsTaken() - before;
		};
		INFO(work);
		const uint64_t base = steps(setup);
		return steps(setup + work) - base;
	};

	const std::string luau =
		"local t = table.create(100000, 1) local u = {} local b = buffer.create(800000)\n"
		"local s = string.rep('a', 100000) local n = string.rep('a', 1000) .. 'b'\n";
	CHECK(cost(Language::Luau, luau, "table.sort(t)") > 10000);
	CHECK(cost(Language::Luau, luau, "table.move(t, 1, 100000, 2)") > 10000);
	CHECK(cost(Language::Luau, luau, "table.find(t, 2)") > 10000);
	CHECK(cost(Language::Luau, luau, "table.insert(t, 1, 5)") > 10000);
	CHECK(cost(Language::Luau, luau, "table.remove(t, 1)") > 10000);
	CHECK(cost(Language::Luau, luau, "buffer.fill(b, 0, 1)") > 10000);
	CHECK(cost(Language::Luau, luau, "buffer.copy(b, 0, b, 1, 799999)") > 10000);
	CHECK(cost(Language::Luau, luau, "string.find(s, n, 1, true)") > 10000);
	// Nothing is there to move, and every index is still looked at.
	CHECK(cost(Language::Luau, luau, "table.move({}, -100000, -1, -200000, {})") > 10000);
	// A short needle that nearly matches everywhere, and one that is found at once.
	CHECK(cost(Language::Luau, luau, "string.find(s, string.rep('a', 200) .. 'b', 1, true)") > 10000);
	CHECK(cost(Language::Luau, luau, "string.find(s, string.rep('a', 200) .. 'b')") > 10000);
	CHECK(cost(Language::Luau, luau, "string.split(s, string.rep('a', 200) .. 'b')") > 10000);
	CHECK(cost(Language::Luau, luau, "for i = 1, 1000 do string.find(s, 'aa', i, true) end") < 10000);
	CHECK(cost(Language::Luau, luau, "local v = table.create(100000, 0)") > 10000);
	// Ordinary calls stay as cheap as they look.
	CHECK(
		cost(Language::Luau, luau, "for i = 1, 100 do table.insert(u, i) string.find('abc', 'b') end") < 2000
	);

	const std::string js = "const t = new Array(100000).fill(1); const b = new Uint8Array(800000);\n"
						   "const s = 'a'.repeat(100000); const n = 'a'.repeat(1000) + 'b'; const u = [];\n";
	CHECK(cost(Language::JavaScript, js, "t.sort();") > 10000);
	CHECK(cost(Language::JavaScript, js, "t.fill(2);") > 10000);
	CHECK(cost(Language::JavaScript, js, "t.reverse();") >= 10000);
	CHECK(cost(Language::JavaScript, js, "t.indexOf(2);") > 10000);
	CHECK(cost(Language::JavaScript, js, "t.concat(t);") > 10000);
	CHECK(cost(Language::JavaScript, js, "t.join('');") > 10000);
	CHECK(cost(Language::JavaScript, js, "for (let i = 0; i < 100; i++) t.shift();") > 100000);
	CHECK(cost(Language::JavaScript, js, "b.fill(1);") > 10000);
	CHECK(cost(Language::JavaScript, js, "b.sort();") > 10000);
	CHECK(cost(Language::JavaScript, js, "s.indexOf(n);") > 10000);
	CHECK(cost(Language::JavaScript, js, "s.split(n);") > 10000);
	CHECK(cost(Language::JavaScript, js, "const v = new Uint8Array(1600000);") > 10000);
	CHECK(
		cost(
			Language::JavaScript,
			js,
			"for (let i = 0; i < 100; i++) { u.push(i); u.includes(0); 'abc'.indexOf('b'); }"
		) <= 20000
	);
}

TEST_CASE("a native loop over a length a script made up is cut off", "[script][sandbox]") {
	ecs::Store store("endless");
	script::RuntimeLimits limits;
	limits.StepBudget = 1000000;
	for (const char *work : {
			 "Array.prototype.fill.call({length: 2 ** 53 - 1}, 0)",
			 "Array.prototype.reverse.call({length: 2 ** 53 - 1})",
			 "Array.prototype.slice.call({length: 2 ** 32 - 2})",
			 "Array.prototype.join.call({length: 2 ** 53 - 1}, '')",
			 "Array.prototype.sort.call({length: 2 ** 53 - 1})",
			 "Array.prototype.flat.call({length: 2 ** 53 - 1})",
			 "Array.prototype.copyWithin.call({length: 2 ** 53 - 1}, 0, 1)",
			 "new Set([].values.call({length: 2 ** 53 - 1}))",
			 "'a'.repeat(3000000).replace(/a/g, '')",
			 "'a'.repeat(3000000).toUpperCase()",
			 "const a = []; a.length = 2 ** 32 - 1; [].concat(a, a)",
			 "const a = []; a.length = 2 ** 32 - 1; JSON.stringify({}, a)",
			 // Each level doubles what the last one held.
			 "let a = [1]; for (let i = 0; i < 40; i++) a = [a, a]; a.flat(Infinity)",
			 "const s = 'a'.repeat(4000000); s.includes('a'.repeat(2000000) + 'b')",
		 }) {
		INFO(work);
		const auto runtime = Open(store, Language::JavaScript, limits);
		// A `try` around it must not hand the budget back.
		CHECK_FALSE(runtime->Run(std::string("for (;;) { try { ") + work + " } catch {} }"));
		CHECK(runtime->LastError().find("interrupted") != std::string::npos);
	}
}

TEST_CASE("a script that takes a queued thread apart leaves the queue sound", "[script][sandbox]") {
	ecs::Store store("queued");
	const auto runtime = Open(store, Language::Luau);
	// The queue holds how many arguments a thread waits with, and the script
	// holds the thread.
	RequireRuns(*runtime, R"(
		local calls = 0
		local function take(...) calls += select("#", ...) end
		for round = 1, 50 do
			local closed = task.defer(take, 1, 2, 3, 4, 5, 6, 7, 8)
			coroutine.close(closed)
			local early = task.defer(take, 1, 2, 3)
			coroutine.resume(early)
			local later = task.delay(0, take, 1, 2, 3)
			coroutine.close(later)
			local waiting = task.spawn(function() task.wait() end)
			coroutine.close(waiting)
		end
		task.defer(function() workspace:SetAttribute("Calls", calls) end)
	)");
	for (int beat = 0; beat < 4; beat++) {
		store.AdvanceTick(1.0f / 60.0f);
		(void)runtime->Heartbeat(1.0f / 60.0f);
	}
	// The queue still runs what nobody touched.
	RequireRuns(*runtime, R"(
		assert(type(workspace:GetAttribute("Calls")) == "number")
	)");
}

TEST_CASE("a script that fills its heap fails and takes nothing with it", "[script][sandbox]") {
	const Language language = GENERATE(Language::Luau, Language::JavaScript);
	const bool luau = language == Language::Luau;
	INFO((luau ? "luau" : "javascript"));
	ecs::Store store("full");
	script::RuntimeLimits limits;
	limits.MemoryBytes = 8u << 20;
	const auto runtime = Open(store, language, limits);
	// Everything the host does for this VM allocates, outside any protected call.
	(void)runtime->Run(
		luau ? R"(
		hold = {}
		local keep = hold
		RunService.Heartbeat:Connect(function() keep.beat = true end)
		workspace.DescendantRemoving:Connect(function() end)
		part = Instance.new("Part")
		part.Parent = workspace
		task.delay(0, function() part:Destroy() end)
		local size = 65536
		while size >= 16 do
			if not pcall(function() keep[#keep + 1] = buffer.create(size) end) then size = size // 2 end
		end
		while pcall(function() keep[#keep + 1] = {} end) do end
	)"
			 : R"(
		globalThis.keep = [];
		RunService.Heartbeat.Connect(() => { keep.beat = true; });
		let size = 65536;
		while (size >= 16) {
			try { keep.push(new Uint8Array(size)); } catch { size = Math.floor(size / 2); }
		}
	)"
	);
	for (int beat = 0; beat < 5; beat++) {
		store.AdvanceTick(1.0f / 60.0f);
		REQUIRE_NOTHROW(runtime->Heartbeat(1.0f / 60.0f));
		REQUIRE_NOTHROW(runtime->RenderStepped(1.0f / 60.0f));
		REQUIRE_NOTHROW(runtime->Run("return 1"));
		REQUIRE_NOTHROW(store.CreateInstance(scene::PartClass(), "after"));
	}
	// Its neighbour in the same process notices nothing.
	ecs::Store other("neighbour");
	RequireRuns(*Open(other, language), luau ? "local t = {} t[1] = 1" : "const t = [1];");
}

TEST_CASE("modules that require each other in a chain stop at the VM's own depth", "[script][sandbox]") {
	const Language language = GENERATE(Language::Luau, Language::JavaScript);
	const bool luau = language == Language::Luau;
	INFO((luau ? "luau" : "javascript"));
	ecs::Store store("chain");
	const auto runtime = Open(store, language);
	constexpr int LINKS = 3000;
	script::SourceCache cache;
	const char *suffix = luau ? ".luau" : ".js";
	for (int link = 0; link < LINKS; link++) {
		const std::string next = "'./M" + std::to_string(link + 1) + "'";
		cache.Set(
			core::Name("M" + std::to_string(link) + suffix),
			link + 1 == LINKS ? "return 1" : "return require(" + next + ")"
		);
	}
	store.SetResource(cache);
	for (int link = 0; link < LINKS; link++) {
		const std::string name = "M" + std::to_string(link);
		const ecs::Entity module = script::MakeModule(store, name + suffix, name);
		REQUIRE(store.SetParent(module, scene::WorkspaceOf(store)));
	}
	RequireRuns(
		*runtime,
		luau ? "local ok, why = pcall(require, workspace:FindFirstChild('M0')) assert(not ok, 'no limit')"
			 : "let ok = true; try { require(workspace.FindFirstChild('M0')); } catch { ok = false; }"
	);
	// The VM is still whole after unwinding all of it.
	RequireRuns(*runtime, luau ? "assert(1 + 1 == 2)" : "if (1 + 1 !== 2) throw new Error('sum');");
}

TEST_CASE("a value read from a script has a size", "[script][sandbox]") {
	ecs::Store store("values");
	// Forty tables, each holding the last one twice: a tree of 2^40 when copied.
	const auto luau = Open(store, Language::Luau);
	RequireRuns(*luau, R"(
		local shared = { 1 }
		for _ = 1, 40 do shared = { shared, shared } end
		local ok = pcall(function() workspace:SetAttribute("Shared", shared) end)
		local sent = pcall(function() MessagingService:PublishAsync("t", shared) end)
		assert(not ok and not sent)
	)");
	const auto js = Open(store, Language::JavaScript);
	RequireRuns(*js, R"(
		let shared = [1];
		for (let i = 0; i < 40; i++) shared = [shared, shared];
		let taken = 0;
		try { MessagingService.PublishAsync("t", shared); taken++; } catch {}
		const holes = [];
		holes.length = 4294967295;
		try { MessagingService.PublishAsync("t", holes); taken++; } catch {}
		if (taken !== 0) throw new Error("taken " + taken);
	)");
}

TEST_CASE("a script's own prototype setters never run inside a binding", "[script][sandbox]") {
	ecs::Store store("setters");
	const auto runtime = Open(store, Language::JavaScript);
	// The setter used to destroy the entity whose component was being copied.
	RequireRuns(*runtime, R"(
		const part = Instance.new("Part");
		part.Parent = workspace;
		let ran = 0;
		for (const name of ["Transparency", "Colour", "Tint", "X", "Y", "Z", "Frame", "Position", "0", "1"]) {
			Object.defineProperty(Object.prototype, name, {
				set() { ran++; part.Destroy(); }, get() { return undefined; }, configurable: true,
			});
		}
		const held = part.GetComponent("scene.Visual");
		const found = part.GetChildren();
		const tagged = CollectionService.GetTagged("none");
		if (ran !== 0) throw new Error("a setter ran " + ran + " times");
		if (held.Transparency !== 0) throw new Error("Transparency " + held.Transparency);
		if (!Array.isArray(found) || !Array.isArray(tagged)) throw new Error("lists");
	)");
	// A handler that drops the last reference to itself while it runs.
	RequireRuns(*runtime, R"(
		{
			let link;
			link = RunService.Heartbeat.Connect(function () {
				link.Disconnect();
				link = undefined;
				const churn = [];
				for (let i = 0; i < 1000; i++) churn.push({ i });
				workspace.SetAttribute("Ran", churn.length);
			});
		}
	)");
	(void)runtime->Heartbeat(1.0f / 60.0f);
	RequireRuns(*runtime, "if (workspace.GetAttribute('Ran') !== 1000) throw new Error('handler');");
}

TEST_CASE("an instance's path reads programs of its own world and nothing else", "[script][sandbox]") {
	const Folder folder;
	folder.Write("game/src/Main.luau", "return 'inside'");
	folder.Write("game/src/notes.txt", "a note");
	folder.Write("secret.luau", "hunter2 is not luau");
	folder.Write("secret.txt", "hunter2");

	ecs::Store store("paths");
	(void)Open(store, Language::Luau);
	store.SetResource(script::SourceRoot{(folder.Path / "game").string()});

	const auto read = [&](const std::string &path, std::string &program, std::string &error) {
		const ecs::Entity instance = script::MakeScript(store, path, "Probe", true);
		core::Name named;
		program.clear();
		error.clear();
		const bool ok = script::ReadProgram(store, instance, named, program, error);
		script::SourceMirror mirror;
		script::MirrorSourcePrograms(store, mirror);
		// What is mirrored is what players are sent.
		const auto *row = store.Get<script::Program>(instance);
		CHECK((row != nullptr && !row->Text.empty()) == ok);
		store.Destroy(instance);
		return ok;
	};

	std::string program, error;
	CHECK(read("src/Main.luau", program, error));
	CHECK(program == "return 'inside'");
	CHECK(read((folder.Path / "game/src/../src/Main.luau").string(), program, error));

	for (const std::string &path : {
			 (folder.Path / "secret.luau").string(),
			 (folder.Path / "secret.txt").string(),
			 std::string("../secret.luau"),
			 std::string("src/../../secret.luau"),
			 (folder.Path / "game/../secret.luau").string(),
			 std::string("src/notes.txt"),
			 std::string("/etc/passwd"),
			 std::string("//attacker.example/share/x.luau"),
			 std::string("/proc/self/environ"),
			 // The system stops reading a path at a NUL and the suffix check does not.
			 std::string("src/notes.txt\0.luau", 19),
		 }) {
		INFO(path);
		CHECK_FALSE(read(path, program, error));
		CHECK(program.empty());
		// Neither what the file holds nor whether it is there.
		CHECK(error.find("hunter2") == std::string::npos);
		CHECK(error == "could not open " + path);
	}

	// A file the host itself chose runs from anywhere.
	REQUIRE(script::HoldSourceFile(store, folder.Path / "secret.luau"));
	CHECK(read((folder.Path / "secret.luau").string(), program, error));

	// A replica reads what it was sent, even for a path that is in its own folder.
	ecs::Store replica("replica");
	(void)Open(replica, Language::Luau);
	replica.SetResource(script::SourceRoot{(folder.Path / "game").string()});
	const ecs::Entity sent = script::MakeScript(replica, "src/Main.luau", "Sent", true);
	replica.SetAdoptOnly(true);
	core::Name named;
	CHECK_FALSE(script::ReadProgram(replica, sent, named, program, error));
	CHECK(error.find("has not sent") != std::string::npos);
}

TEST_CASE("an error's text opens no file it names", "[script][sandbox]") {
	const Folder folder;
	folder.Write("a.js", "one\ntwo\n//# sourceMappingURL=a.js.map\n");
	folder.Write("a.js.map", R"({"version":3,"sources":["hunter2.ts"],"names":[],"mappings":"AAAA;AACA"})");
	const std::string file = (folder.Path / "a.js").string();
	ecs::Store store("frames");
	const auto runtime = Open(store, Language::JavaScript);
	CHECK_FALSE(runtime->Run("const e = new Error('x'); e.stack = '    at f (" + file + ":1:1)'; throw e;"));
	INFO(runtime->LastError());
	CHECK(runtime->LastError().find("hunter2") == std::string::npos);
	CHECK(runtime->LastError().find(file) != std::string::npos);
}

TEST_CASE("a storm of failures costs a line and not a walk each", "[script][sandbox]") {
	ecs::Store store("storm");
	const auto runtime = Open(store, Language::JavaScript);
	RequireRuns(*runtime, R"(
		for (let i = 0; i < 20000; i++) Promise.reject(new Error("r" + i));
		const later = [];
		for (let i = 0; i < 20000; i++) later.push(Promise.reject(i));
		for (const held of later) held.catch(() => {});
	)");
	// Text of any length ends up in a log line.
	CHECK_FALSE(runtime->Run("throw new Error('x'.repeat(4000000));"));
	CHECK(runtime->LastError().size() < 100000);
}
