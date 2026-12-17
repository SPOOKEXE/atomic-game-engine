#include <engine/core/FrameGraph.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/scene/Services.hpp>
#include <engine/script/Instances.hpp>
#include <engine/script/Runtime.hpp>
#include <engine/script/SourceCache.hpp>
#include <engine/scripthost/Runtime.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>

#include <algorithm>

TEST_SUITE_ID("engine.scripthost.debuglibrary")

using namespace engine;

namespace {
	struct World {
		ecs::Store Store{"debug_library"};
		std::unique_ptr<script::Runtime> Runtime;

		explicit World(script::Language language) {
			(void)script::ScriptClass();
			scene::InstallServices(Store);
			Runtime = script::MakeRuntime(Store, language, {});
		}

		void Run(std::string_view source, std::string_view name) {
			const bool ran = Runtime->Run(source, name);
			INFO(Runtime->LastError());
			REQUIRE(ran);
		}

		void Beat() {
			const bool beat = Runtime->Heartbeat(1.0f / 60.0f);
			INFO(Runtime->LastError());
			REQUIRE(beat);
		}
	};
}

TEST_CASE("Luau's debug.info and debug.traceback read frames by script path", "[script][debug]") {
	World world(script::Language::Luau);
	world.Run(
		R"(
local function inner(a, b, ...)
	local source, line, name, func, count, variadic = debug.info(1, "slnfa")
	local _, message = pcall(error, "x", 0)
	assert(string.find(source, "game/Who.luau", 1, true), source)
	assert(line == 3 and name == "inner" and count == 2 and variadic and message == "x")
	return func, debug.info(2, "l"), debug.traceback("why", 1)
end
local function outer() local f, line, trace = inner() return f, line, trace end
local func, line, trace = outer()
assert(func == inner and line == 9)
assert(debug.info(inner, "n") == "inner" and debug.info(inner, "l") == 2)
assert(debug.info(print, "s") == "[C]" and debug.info(99, "s") == nil)
assert(string.find(trace, "^why\n"))
local first, second = string.find(trace, "game/Who.luau", 1, true), string.find(trace, ":9 function outer", 1, true)
assert(first and second and first < second, trace)
assert(not string.find(debug.traceback("m", 2), "Who.luau:18", 1, true))

-- Nothing here reaches a local, an upvalue or an environment.
for _, name in { "getlocal", "setlocal", "getupvalue", "setupvalue", "getregistry", "sethook", "getmetatable" } do
	assert(debug[name] == nil, name)
end
assert(not pcall(debug.info, 1, "u") and not pcall(debug.info, -1, "s") and not pcall(debug.info, 1, "ss"))
assert(not pcall(function() debug.info = nil end))

-- Other threads: one that waits, one from task.spawn and one that failed.
local function waits() coroutine.yield() end
local thread = coroutine.create(waits)
coroutine.resume(thread)
assert(debug.info(thread, 1, "n") == "waits" and debug.info(thread, 1, "f") == waits)
assert(string.find(debug.traceback(thread, "parked", 1), "^parked\n.*Who.luau.*:27 function waits"))
local spawned = task.spawn(function() task.wait() end)
assert(string.find(debug.traceback(spawned), "game/Who.luau", 1, true))
local failing = coroutine.create(function() error("inside") end)
assert(not coroutine.resume(failing))
assert(string.find(debug.traceback(failing), "Who.luau.*:34"))

local caught
local function fails() error("bang") end
local function guarded() caught = table.pack(xpcall(fails, debug.traceback)) end
guarded()
assert(caught[1] == false and string.find(caught[2], "Who.luau.*:39: bang\n.*:39 function fails"), caught[2])
task.spawn(guarded)
coroutine.wrap(guarded)()
assert(string.find(caught[2], "function guarded", 1, true))
)",
		"game/Who.luau"
	);
	world.Beat();
}

TEST_CASE("JavaScript's Error.stack and debug.traceback name the script path", "[script][debug]") {
	World world(script::Language::JavaScript);
	world.Run(
		R"(
function inner() { throw new Error("why"); }
let stack = "";
try { inner(); } catch (error) { stack = error.stack; }
if (!stack.includes("inner (game/Who.js:2:")) throw new Error("no path: " + stack);
if (stack.includes("atomic-script")) throw new Error("internal name: " + stack);
function outer() { return debug.traceback("because"); }
const trace = outer();
if (!trace.startsWith("because\n    at outer (game/Who.js:7:")) throw new Error("bad trace: " + trace);
const typed = new TypeError("t");
typed.stack = "mine";
if (typed.stack !== "mine") throw new Error("stack is not writable");
)",
		"game/Who.js"
	);
}

TEST_CASE("a traceback is an object that still reads as Roblox's text", "[script][debug]") {
	World luau(script::Language::Luau);
	luau.Run(
		R"(
local function inner() return debug.traceback("why") end
local function outer() local trace = inner() return trace end
local trace = outer()
local text = tostring(trace)
assert(typeof(trace) == "Traceback" and trace.Message == "why" and debug.traceback().Message == nil)
assert(string.match(text, "^why\n.-Who.luau.-:2 function inner\n.-:3 function outer\n.-:4\n$"), text)

-- What a string does, it does.
assert("[" .. trace .. "]" == "[" .. text .. "]" and `{trace}` == text and #trace == #text)
assert(trace:gsub("\n", "|") == string.gsub(text, "\n", "|") and string.format("%s", trace) == text)
assert(trace:sub(1, 3) == "why" and trace:find("inner") == text:find("inner"))
assert(#string.split(trace, "\n") == 5 and not pcall(function() return trace .. {} end))
local _, raised = pcall(error, trace)
assert(raised == trace and tostring(raised) == text)
local nested = debug.traceback(trace)
assert(nested.Message == text)
local part = Instance.new("StringValue")
part.Value = trace
assert(part.Value == text)
part:SetAttribute("Trace", trace)
assert(part:GetAttribute("Trace") == text)
local http = game:GetService("HttpService")
assert(http:JSONEncode({ Trace = trace }) == http:JSONEncode({ Trace = text }))

-- What it holds, read only.
local steps = trace.Steps
assert(#steps == 3 and steps[1].Kind == "Frame" and steps[1].Name == "inner" and steps[1].Line == 2)
assert(steps[1].Thread == tostring(coroutine.running()) and string.find(steps[3].Source, "Who.luau"))
local count = 0
for index, step in trace do count += 1 assert(step.Line == steps[index].Line) end
assert(count == 3)
for _, write in {
	function() trace.Message = "other" end,
	function() steps[1].Line = 9 end,
	function() table.remove(steps) end,
	function() getmetatable(trace).__tostring = nil end,
	function() return trace.Missing end,
} do
	assert(not pcall(write))
end

-- Deep recursion keeps both ends.
local function deep(left) if left > 0 then local kept = deep(left - 1) return kept end return debug.traceback() end
local long = deep(5000)
assert(#long.Steps == 501 and long.Steps[401].Kind == "Gap" and long.Steps[501].Name == "", #long.Steps)

-- Held ones run into a limit, and dropped ones do not.
local held = {}
local room = true
for _ = 1, 2000 do
	local ok, kept = pcall(deep, 600)
	if not ok then room = false assert(string.find(kept, "too many tracebacks")) break end
	table.insert(held, kept)
end
assert(not room)
held = {}
for _ = 1, 500 do deep(600) end
)",
		"game/Who.luau"
	);

	World javascript(script::Language::JavaScript);
	javascript.Run(
		R"(
const check = (ok, what) => { if (!ok) throw new Error(what); };
const refused = (act) => { try { act(); } catch { return true; } return false; };
function inner() { return debug.traceback("why"); }
function outer() { const trace = inner(); return trace; }
const trace = outer();
const text = String(trace);
check(typeOf(trace) === "Traceback" && trace.Message === "why" && debug.traceback().Message === null, "object");
check(/^why\n    at inner \(game\/Who.js:4:\d+\)\n    at outer \(game\/Who.js:5:\d+\)\n/.test(text), text);
check("[" + trace + "]" === `[${text}]` && trace.length === text.length, "joined");
check(trace.startsWith("why") && trace.replace("why", "x") === text.replace("why", "x"), "methods");
check(trace.split("\n").length === text.split("\n").length && JSON.stringify(trace) === JSON.stringify(text), "split");
try { throw trace; } catch (raised) { check(raised === trace, "thrown"); }
check(debug.traceback(trace).Message === text, "message");
check(!String(debug.traceback("m", 2)).includes("Who.js:17"), "level");
const value = Instance.new("StringValue");
value.Value = trace;
check(value.Value === text, "property");
value.SetAttribute("Trace", trace);
check(value.GetAttribute("Trace") === text, "attribute");
const http = game.GetService("HttpService");
check(http.JSONEncode({ Trace: trace }) === http.JSONEncode({ Trace: text }), "message");

const steps = trace.Steps;
check(steps[0].Kind === "Frame" && steps[0].Name === "inner" && steps[0].Line === 4, "steps");
check(steps[0].Source === "game/Who.js" && [...trace].length === steps.length, "iterated");
check(refused(() => { "use strict"; steps[0].Line = 9; }), "record written");
check(refused(() => { "use strict"; trace.Message = "other"; }), "message written");
check(refused(() => { "use strict"; steps.pop(); }), "list written");

const held = [];
function deep(left) { if (left > 0) { const kept = deep(left - 1); return kept; } return debug.traceback(); }
check(deep(600).Steps[400].Kind === "Gap", "no gap");
check(refused(() => { for (let turn = 0; turn < 2000; turn++) held.push(deep(600)); }), "no memory limit");
held.length = 0;
for (let turn = 0; turn < 300; turn++) deep(600);
)",
		"game/Who.js"
	);
}

TEST_CASE("tracebacks join at the inserting call", "[script][debug]") {
	World luau(script::Language::Luau);
	luau.Run(
		R"(
local function kinds(trace)
	local out = {}
	for _, step in trace do table.insert(out, string.rep(">", step.Depth) .. step.Kind .. ":" .. step.Name) end
	return table.concat(out, " ")
end

-- A spawned thread's trace, with its spawner's where it was spawned.
local joined
local function work(spawner)
	local trace = debug.traceback("failed")
	assert(traceback.insert(trace, spawner) == trace)
	joined = trace
end
local function schedule() task.spawn(work, debug.traceback("spawned")) end
schedule()
assert(kinds(joined) == "Frame:work Start:spawned >Frame:schedule >Frame: Stop:spawned", kinds(joined))
assert(string.find(joined, "function work\n--- start spawned\n  .-function schedule\n.-%-%-%- stop spawned\n$"), joined)

-- Below the caller's frame and above the frames that called it.
local function middle()
	local function leaf() return debug.traceback() end
	local trace = leaf()
	trace:insert(debug.traceback("here", 1))
	return trace
end
local trace = middle()
assert(kinds(trace) == "Frame:leaf Frame:middle Start:here >Frame:middle >Frame: Stop:here Frame:", kinds(trace))

-- A snapshot, so itself is safe and what is inserted can change after.
local alone = debug.traceback("self")
alone:insert(alone):insert(alone)
assert(kinds(alone) == "Frame: Start:self >Frame: >Start:self >>Frame: >Stop:self >Stop:self Stop:self"
	or kinds(alone) == "Frame: Start:self >Frame: >Start:self >>Frame: >Stop:self Stop:self Start:self >Frame: Stop:self", kinds(alone))

-- A step number, then what is refused.
trace = middle()
trace:insert(debug.traceback("first"), 1)
assert(string.find(kinds(trace), "^Frame:leaf Start:first"), kinds(trace))
for _, at in { 0, 1.5, 999, "nowhere" } do assert(not pcall(trace.insert, trace, trace, at)) end
assert(not pcall(traceback.insert, trace, "text") and not pcall(traceback.insert, nil, trace))

-- Growth stops.
local ok, why
for _ = 1, 40 do ok, why = pcall(alone.insert, alone, alone) if not ok then break end end
assert(not ok and string.find(why, "full") and #alone.Steps <= 2000, why)
local deepest = 0
for _, step in alone do deepest = math.max(deepest, step.Depth) end
assert(deepest <= 16)
)",
		"game/Join.luau"
	);

	World javascript(script::Language::JavaScript);
	javascript.Run(
		R"(
const kinds = (trace) => trace.Steps.map((step) => ">".repeat(step.Depth) + step.Kind + ":" + step.Name).join(" ");
const check = (ok, what) => { if (!ok) throw new Error(what); };
const refused = (act) => { try { act(); } catch { return true; } return false; };
let joined = null;
function work(spawner) {
	const trace = debug.traceback("failed");
	check(traceback.insert(trace, spawner) === trace, "same object");
	joined = trace;
}
function schedule() {
	const spawner = debug.traceback("spawned");
	task.defer(() => work(spawner));
}
schedule();
game.GetService("RunService").Heartbeat.Once(() => {
	check(kinds(joined).startsWith("Frame:work Start:spawned >Frame:schedule"), kinds(joined));
	check(String(joined).includes("\n--- start spawned\n      at schedule (game/Join.js:"), String(joined));
});
const alone = debug.traceback("self");
alone.insert(alone);
check((kinds(alone).match(/Start:self/g) ?? []).length === 1, kinds(alone));
check(refused(() => alone.insert(alone, 999)) && refused(() => alone.insert("text")), "taken");
check(refused(() => { for (let turn = 0; turn < 40; turn++) alone.insert(alone); }), "no limit");
)",
		"game/Join.js"
	);
	javascript.Beat();
	javascript.Beat();
}

TEST_CASE("a label marks its frame until the call ends", "[script][debug]") {
	World luau(script::Language::Luau);
	luau.Run(
		R"(
local function labels(trace)
	local out = {}
	for _, step in trace do
		if step.Kind == "Label" then table.insert(out, step.Name .. ":" .. step.Line) end
	end
	return table.concat(out, " ")
end
local function leaf() return debug.traceback() end
local function marked()
	debug.addlabel("start")
	for _ = 1, 100 do debug.addlabel("loop") end
	local trace = leaf()
	return trace
end
local trace = marked()
assert(labels(trace) == "loop:12 start:11", labels(trace))
assert(trace.Steps[2].Name == "marked" and trace.Steps[3].Name == "loop")
assert(string.find(trace, "Labels.luau.-:12 label loop\n"))
-- The call is over, and the next one in its place starts clean.
local function again() local trace = leaf() return trace end
assert(labels(again()) == "" and labels(debug.traceback()) == "")

-- A frame keeps the newest, and a name is one line.
local function many()
	for index = 1, 200 do debug.addlabel("l" .. index) end
	debug.addlabel("two\nlines")
	return (debug.traceback())
end
local steps = many().Steps
assert(#steps == 34 and steps[2].Name == "two lines" and steps[33].Name == "l170", #steps)
assert(not pcall(debug.addlabel) and not pcall(debug.addlabel, "") and not pcall(debug.addlabel, {}))

-- One thread's labels are its own, and last through a wait.
debug.addlabel("outside")
local thread = coroutine.create(function()
	debug.addlabel("inside")
	coroutine.yield()
	return (debug.traceback())
end)
coroutine.resume(thread)
assert(labels(debug.traceback(thread)) == "inside:37" and labels(debug.traceback()) == "outside:35")
local _, after = coroutine.resume(thread)
assert(labels(after) == "inside:37")

-- Labels bound what is inserted.
local function staged()
	debug.addlabel("load")
	local function step() debug.addlabel("parse") return (debug.traceback("whole")) end
	local trace = step()
	return trace
end
local whole = staged()
local target = debug.traceback("target")
target:insert(whole, "outside", "load", "parse")
local text = {}
for _, step in target do table.insert(text, step.Kind .. ":" .. step.Name) end
assert(table.concat(text, " ") ==
	"Frame: Label:outside Start:load to parse Label:parse Frame:staged Label:load Stop:load to parse", table.concat(text, " "))
assert(not pcall(target.insert, target, whole, nil, "parse", "load"))
assert(not pcall(target.insert, target, whole, nil, "missing"))
debug.profileend()
)",
		"game/Labels.luau"
	);

	World javascript(script::Language::JavaScript);
	javascript.Run(
		R"(
const labels = (trace) => trace.Steps.filter((step) => step.Kind === "Label").map((step) => step.Name + ":" + step.Line).join(" ");
const check = (ok, what) => { if (!ok) throw new Error(what); };
const refused = (act) => { try { act(); } catch { return true; } return false; };
function leaf() { return debug.traceback(); }
function marked() {
	debug.addlabel("start");
	for (let turn = 0; turn < 100; turn++) debug.addlabel("loop");
	const trace = leaf();
	return trace;
}
const trace = marked();
check(labels(trace) === "loop:8 start:7" && trace.Steps[1].Name === "marked", labels(trace));
check(String(trace).includes("at label loop (game/Labels.js:8"), String(trace));
function again() { const trace = leaf(); return trace; }
check(labels(again()) === "" && labels(debug.traceback()) === "", "a dead frame's label");
check(refused(() => debug.addlabel("")) && refused(() => debug.addlabel(5)), "bad names");

// An async function keeps its labels over a wait.
let waited = "";
(async () => {
	debug.addlabel("before");
	await task.wait();
	waited = labels(debug.traceback());
})();
game.GetService("RunService").Heartbeat.Connect(() => { if (waited !== "") Instance.new("Part").Name = waited; });

function staged() {
	debug.addlabel("load");
	const step = () => { debug.addlabel("parse"); return debug.traceback("whole"); };
	const trace = step();
	return trace;
}
const target = debug.traceback("target");
target.insert(staged(), 1, "load", "parse");
const text = target.Steps.slice(1).map((step) => step.Kind + ":" + step.Name).join(" ");
check(text.startsWith("Start:load to parse Label:parse Frame:staged Label:load Stop:load to parse"), text);
check(refused(() => target.insert(staged(), 1, "parse", "load")), "wrong order");
)",
		"game/Labels.js"
	);
	for (int beat = 0; beat < 4; beat++) {
		javascript.Store.AdvanceTick(1.0 / 60.0);
		javascript.Beat();
	}
	bool kept = false;
	javascript.Store.Each<const ecs::InstanceName>([&](ecs::Entity instance, const ecs::InstanceName &) {
		kept = kept || javascript.Store.InstanceNameOf(instance).Text() == "before:22";
	});
	CHECK(kept);
}

TEST_CASE("an uncaught traceback and a failed thread's labels reach the report", "[script][debug]") {
	World luau(script::Language::Luau);
	CHECK_FALSE(
		luau.Runtime->Run("local function deep() error(debug.traceback('late')) end deep()", "game/Bad.luau")
	);
	CHECK(luau.Runtime->LastError().starts_with("late\n"));
	CHECK(luau.Runtime->LastError().find("function deep") != std::string::npos);
	CHECK_FALSE(luau.Runtime->Run("debug.addlabel('loading') error('gone')", "game/Bad.luau"));
	CHECK(luau.Runtime->LastError().find("label loading") != std::string::npos);

	World javascript(script::Language::JavaScript);
	CHECK_FALSE(
		javascript.Runtime->Run("function deep() { throw debug.traceback('late'); } deep();", "game/Bad.js")
	);
	CHECK(javascript.Runtime->LastError().starts_with("late\n    at deep (game/Bad.js:1:"));
}

TEST_CASE("a profile label closes with its thread or its callback", "[script][debug]") {
	const auto language = GENERATE(script::Language::Luau, script::Language::JavaScript);
	World world(language);
	core::FrameGraph::SetEnabled(true);
	core::FrameGraph::BeginFrame();
	world.Run(
		language == script::Language::Luau ? R"(
debug.profileend()
game:GetService("RunService").Heartbeat:Connect(function()
	debug.profilebegin("outer")
	coroutine.wrap(function() debug.profilebegin("left") coroutine.yield() end)()
	debug.profileend()
	debug.profilebegin("sibling")
end)
assert(not pcall(function() while true do debug.profilebegin("flood") end end))
)"
										   : R"(
debug.profileend();
game.GetService("RunService").Heartbeat.Connect(function() {
	debug.profilebegin("outer");
	debug.profilebegin("left");
	debug.profileend();
	debug.profileend();
	debug.profilebegin("sibling");
});
let refused = false;
try { while (true) debug.profilebegin("flood"); } catch (error) { refused = true; }
if (!refused) throw new Error("no limit");
)",
		"game/Labels"
	);
	core::FrameGraph::EndFrame();
	core::FrameGraph::BeginFrame();
	world.Beat();
	{ const core::FrameGraph::Scope after("after", core::ProfileCategory::Script); }
	core::FrameGraph::EndFrame();
	const auto &spans = core::FrameGraph::Spans();
	const auto find = [&](std::string_view name) {
		const auto found = std::ranges::find(spans, name, &core::FrameSpan::Name);
		REQUIRE(found != spans.end());
		return found;
	};
	CHECK(find("left")->Depth == find("outer")->Depth + 1);
	CHECK(find("sibling")->Depth == find("outer")->Depth);
	CHECK(find("after")->Depth == 0);
	core::FrameGraph::SetEnabled(false);
}
