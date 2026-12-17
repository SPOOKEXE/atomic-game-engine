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
