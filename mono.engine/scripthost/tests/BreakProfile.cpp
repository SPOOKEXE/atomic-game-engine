// Breakpoint histories and measured iterations in a real VM.
//
// `script/tests/BreakProfiler.cpp` checks the arithmetic with a clock it chose.
// Here the claims are about the VM: every arrival is an iteration, the bytes are
// the script's own and no more, and nothing is left behind when an interval ends
// in an unusual way.

#include <engine/ecs/Store.hpp>
#include <engine/scene/Part.hpp>
#include <engine/script/BreakHistory.hpp>
#include <engine/script/BreakpointHost.hpp>
#include <engine/script/Debugger.hpp>
#include <engine/script/Instances.hpp>
#include <engine/script/Runtime.hpp>
#include <engine/script/SourceCache.hpp>
#include <engine/scripthost/Runtime.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>

#include <algorithm>
#include <memory>
#include <string>
#include <vector>

TEST_SUITE_ID("engine.scripthost.break_profile")
TEST_DEPENDS("engine.scripthost.debugger")

using namespace engine::script;
using engine::core::Name;
using engine::ecs::Store;

namespace {
	struct Fixture {
		Store World{"break_profile"};
		std::unique_ptr<Runtime> Vm;

		explicit Fixture(bool studio = false) {
			engine::scene::EnsureClassTree();
			RegisterScriptComponents();
			World.SetResource(SourceCache{});
			RuntimeLimits limits;
			if (studio) {
				limits.Role.Server = false;
				limits.Role.Client = false;
				limits.Role.Studio = true;
			}
			Vm = MakeRuntime(World, Language::Luau, limits);
		}

		Debugger &Debug() {
			return Vm->Debug();
		}

		uint64_t Add(int line, BreakAction action, int end = 0, HitFilter filter = {}) {
			Breakpoint point;
			point.Source = "probe.luau";
			point.Line = line;
			point.EndLine = end;
			point.Action = action;
			point.Filter = filter;
			REQUIRE(Debug().Add(point));
			return Debug().Find("probe.luau", line, end)->Id;
		}

		void Run(const char *source) {
			const bool ran = Vm->Run(source, "probe.luau");
			INFO(Vm->LastError());
			REQUIRE(ran);
		}

		const BreakHistory &History(uint64_t id) {
			const BreakHistory *history = Debug().HistoryOf(id);
			REQUIRE(history != nullptr);
			return *history;
		}
	};

	const FlameNode *NodeNamed(const Debugger &debug, const FlameTree &tree, std::string_view name) {
		for (const FlameNode &node : tree.Nodes) {
			if (debug.Symbols().At(node.Symbol).Function == name) return &node;
		}
		return nullptr;
	}
}

TEST_CASE("every turn of a loop is an iteration with its own values", "[breakpoints]") {
	Fixture fixture;
	const uint64_t id = fixture.Add(6, BreakAction::Capture);
	fixture.Run(R"(
local total = 0
local seen = {}
for i = 1, 5 do
	local half = i / 2
	total += i
	seen[i] = half
end
return total
)");
	const BreakHistory &history = fixture.History(id);
	REQUIRE(history.Captures.size() == 5);
	CHECK(fixture.Debug().Breakpoints().front().Hits == 5);
	CHECK(fixture.Debug().Breakpoints().front().Places == 1);

	const HistoryTable table = TabulateHistory(history);
	const auto column = [&](std::string_view name) {
		for (size_t index = 0; index < table.Columns.size(); index++) {
			if (table.Columns[index].Name == name) return index;
		}
		return table.Columns.size();
	};
	REQUIRE(column("total") < table.Columns.size());
	REQUIRE(column("half") < table.Columns.size());
	REQUIRE(column("seen") < table.Columns.size());
	// The line is reached before it runs.
	CHECK(SeriesOf(table, column("total")) == std::vector<double>{0, 1, 3, 6, 10});
	CHECK(SeriesOf(table, column("half")) == std::vector<double>{0.5, 1, 1.5, 2, 2.5});
	CHECK(table.At(0, column("seen")).Value->Value == "{}");
	CHECK(table.At(3, column("seen")).Value->Value == "{0.5, 1, 1.5}");
	CHECK(table.At(3, column("seen")).Changed);
	for (size_t row = 0; row < 5; row++)
		CHECK(table.Rows[row]->HitIndex == row + 1);
}

TEST_CASE("a filter and the ring bound what a hot line keeps", "[breakpoints]") {
	Fixture fixture;
	const uint64_t every = fixture.Add(3, BreakAction::Capture, 0, {.Skip = 10, .Every = 100, .Limit = 3});
	const uint64_t hot = fixture.Add(4, BreakAction::Capture);
	fixture.Run(R"(
for i = 1, 10000 do
	local a = i
	local b = a
end
)");
	const BreakHistory &chosen = fixture.History(every);
	REQUIRE(chosen.Captures.size() == 3);
	CHECK(chosen.Captures[0].HitIndex == 11);
	CHECK(chosen.Captures[1].HitIndex == 111);
	CHECK(chosen.Captures[2].HitIndex == 211);
	CHECK(fixture.Debug().Find(every)->Hits == 10000);

	// A run captures its share and counts the rest.
	const BreakHistory &loud = fixture.History(hot);
	CHECK(loud.Captures.size() == Debugger::MAXIMUM_CAPTURES);
	CHECK(loud.CapturesDropped == Debugger::MAXIMUM_CAPTURES_PER_BEAT - Debugger::MAXIMUM_CAPTURES);
	CHECK(loud.CapturesSkipped == 10000 - Debugger::MAXIMUM_CAPTURES_PER_BEAT);
	CHECK(fixture.Debug().Find(hot)->Hits == 10000);
}

TEST_CASE("an allocating iteration and a quiet one differ by what they allocate", "[breakpoints]") {
	Fixture fixture;
	const uint64_t id = fixture.Add(4, BreakAction::Profile);
	fixture.Run(R"(
local kept = nil
for i = 1, 6 do
	local size = if i % 2 == 0 then 4096 else 0
	if size > 0 then
		kept = buffer.create(size)
	end
end
return kept
)");
	const BreakHistory &history = fixture.History(id);
	REQUIRE(history.Profiles.size() == 6);
	for (size_t index = 0; index < 5; index++) {
		const ProfiledIteration &iteration = history.Profiles[index];
		CAPTURE(index);
		CHECK(iteration.End == IterationEnd::NextHit);
		CHECK(iteration.HitIndex == index + 1);
		if (index % 2 == 1) {
			CHECK(iteration.Cost.AllocatedBytes >= 4096);
			CHECK(iteration.Cost.AllocatedBytes < 4096 + 256);
			CHECK(iteration.Cost.Allocations == 1);
			CHECK(iteration.Cost.AllocatedByKind[static_cast<size_t>(ScriptAllocationKind::Buffer)] >= 4096);
		} else {
			// Not one byte of the profiler's own.
			CHECK(iteration.Cost.AllocatedBytes == 0);
			CHECK(iteration.Cost.Allocations == 0);
			CHECK(iteration.Cost.ReleasedBytes == 0);
		}
		CHECK(iteration.Cost.LiveBytes > 0);
	}
	// The last turn ends with the chunk.
	CHECK(history.Profiles.back().End == IterationEnd::Returned);
	CHECK_FALSE(fixture.Debug().HasCaptures());
	CHECK(history.Totals.Of(CostMetric::Allocated).Total >= 3 * 4096);
	CHECK(history.Totals.Of(CostMetric::Compute).Total > 0.0);

	const FlameNode *create = NodeNamed(fixture.Debug(), history.Merged, "(chunk)");
	REQUIRE(create != nullptr);
}

TEST_CASE("captured and profiled together, neither shows up in the other", "[breakpoints]") {
	Fixture fixture;
	const uint64_t id = fixture.Add(4, BreakAction::Capture | BreakAction::Profile);
	// Captures while the other two measure.
	const uint64_t inner = fixture.Add(5, BreakAction::Capture);
	const uint64_t around = fixture.Add(4, BreakAction::Profile, 6);
	fixture.Run(R"(
local list = {1, 2, 3, name = "a long enough string to allocate when it is rendered"}
for i = 1, 20 do
	local a = list[1]
	list[2] = a
	local done = a
end
)");
	REQUIRE(fixture.History(inner).Captures.size() == 20);
	REQUIRE(fixture.History(around).Profiles.size() == 20);
	for (const ProfiledIteration &iteration : fixture.History(around).Profiles) {
		CHECK(iteration.Cost.AllocatedBytes == 0);
		CHECK(iteration.Cost.ReleasedBytes == 0);
	}
	const BreakHistory &history = fixture.History(id);
	REQUIRE(history.Captures.size() == 20);
	REQUIRE(history.Profiles.size() == 20);
	for (size_t index = 0; index < 20; index++) {
		CAPTURE(index);
		CHECK(history.Profiles[index].HitIndex == history.Captures[index].HitIndex);
		// Rendering the list allocates strings, and none of it is the script's.
		CHECK(history.Profiles[index].Cost.AllocatedBytes == 0);
		CHECK(history.Profiles[index].Cost.ReleasedBytes == 0);
	}
	CHECK(history.Profiles[3].Cost.ProfilerNanoseconds > 0);
}

TEST_CASE("released bytes are what the collector gave back", "[breakpoints]") {
	Fixture fixture;
	const uint64_t id = fixture.Add(3, BreakAction::Profile);
	fixture.Run(R"(
for i = 1, 400 do
	local a = i
	local garbage = buffer.create(20000)
end
)");
	const BreakHistory &history = fixture.History(id);
	const ProfileTotals &totals = history.Totals;
	CHECK(totals.Iterations == 400);
	const double allocated = totals.Of(CostMetric::Allocated).Total;
	const double released = totals.Of(CostMetric::Released).Total;
	CHECK(allocated >= 400 * 20000.0);
	// Eight megabytes of garbage in a heap that never grew near that.
	CHECK(released > allocated / 2);
	CHECK(released <= allocated + 1024 * 1024);
	CHECK(totals.Of(CostMetric::Collector).Total > 0.0);
	CHECK(totals.Of(CostMetric::Collector).Total <= totals.Of(CostMetric::Compute).Total);
}

TEST_CASE("a flame tree names the functions, bindings and labels under an iteration", "[breakpoints]") {
	Fixture fixture;
	const uint64_t id = fixture.Add(12, BreakAction::Profile);
	fixture.Run(R"(
local function build(count)
	local made = {}
	for i = 1, count do made[i] = {i} end
	return made
end
local function step(count)
	local made = build(count)
	return #made
end
for i = 1, 3 do
	local count = i * 50
	step(count)
	debug.profilebegin("sum")
	local total = 0
	for j = 1, 100 do total += math.noise(j) end
	debug.profileend()
	local part = Instance.new("Part")
	part:Destroy()
end
)");
	const Debugger &debug = fixture.Debug();
	const BreakHistory &history = fixture.History(id);
	REQUIRE(history.Profiles.size() == 3);
	const ProfiledIteration &second = history.Profiles[1];
	const FlameTree &tree = second.Flame;
	const FlameNode *chunk = NodeNamed(debug, tree, "(chunk)");
	const FlameNode *step = NodeNamed(debug, tree, "step");
	const FlameNode *build = NodeNamed(debug, tree, "build");
	const FlameNode *sum = NodeNamed(debug, tree, "sum");
	REQUIRE(chunk != nullptr);
	REQUIRE(step != nullptr);
	REQUIRE(build != nullptr);
	REQUIRE(sum != nullptr);
	CHECK(chunk == &tree.Nodes.front());
	CHECK(&tree.Nodes[step->Parent] == chunk);
	CHECK(&tree.Nodes[build->Parent] == step);
	CHECK(&tree.Nodes[sum->Parent] == chunk);
	CHECK(step->Calls == 1);
	// A hundred tables, all of them made in `build`.
	CHECK(build->SelfAllocations >= 100);
	CHECK(step->SelfAllocations == 0);
	bool binding = false;
	for (const FlameNode &node : tree.Nodes)
		binding = binding || debug.Symbols().At(node.Symbol).Kind == FlameNodeKind::Binding;
	CHECK(binding);

	// The tree holds the whole of both numbers and no more.
	CHECK(tree.InclusiveNanoseconds().front() == second.Cost.ComputeNanoseconds);
	CHECK(tree.InclusiveBytes().front() == second.Cost.AllocatedBytes);
	CHECK(debug.Symbols().At(build->Symbol).Source == "probe.luau");
	CHECK(debug.Symbols().At(build->Symbol).Line == 2);
}

TEST_CASE("a span measures its lines and not the ones around them", "[breakpoints]") {
	Fixture fixture;
	const uint64_t span = fixture.Add(5, BreakAction::Profile, 7);
	const uint64_t next = fixture.Add(7, BreakAction::Profile, 9);
	fixture.Run(R"(
local keep = {}
for i = 1, 4 do
	keep[1] = buffer.create(50000)
	local a = 1
	keep[2] = buffer.create(1000)
	local b = 2
	keep[3] = buffer.create(3000)
	local c = 3
end
)");
	const BreakHistory &first = fixture.History(span);
	const BreakHistory &second = fixture.History(next);
	REQUIRE(first.Profiles.size() == 4);
	REQUIRE(second.Profiles.size() == 4);
	for (size_t index = 0; index < 4; index++) {
		CHECK(first.Profiles[index].End == IterationEnd::SpanEnd);
		CHECK(first.Profiles[index].Cost.AllocatedBytes >= 1000);
		CHECK(first.Profiles[index].Cost.AllocatedBytes < 1200);
		CHECK_FALSE(first.Profiles[index].Nested);
		CHECK(second.Profiles[index].Cost.AllocatedBytes >= 3000);
		CHECK(second.Profiles[index].Cost.AllocatedBytes < 3200);
	}
}

TEST_CASE("an error in the middle of a span ends it and leaves the VM whole", "[breakpoints]") {
	Fixture fixture;
	const uint64_t span = fixture.Add(3, BreakAction::Profile, 5);
	const char *source = R"(
local function risky(fail)
	local a = 1
	if fail then error("no") end
	local b = 2
	return a + b
end
local failed = 0
for i = 1, 6 do
	if not pcall(risky, i % 2 == 0) then failed += 1 end
end
assert(failed == 3)
)";
	fixture.Run(source);
	const BreakHistory &history = fixture.History(span);
	REQUIRE(history.Profiles.size() == 6);
	size_t failed = 0;
	for (const ProfiledIteration &iteration : history.Profiles) {
		failed += iteration.End == IterationEnd::Failed;
		CHECK_FALSE(iteration.Nested);
	}
	CHECK(failed == 3);

	// An error that ends the whole chunk, then a run that works.
	fixture.Debug().ClearHits();
	CHECK_FALSE(fixture.Vm->Run("\nlocal a = 1\nlocal b = 1\nerror('out')\nlocal c = 1", "probe.luau"));
	REQUIRE(fixture.History(span).Profiles.size() == 1);
	CHECK(fixture.History(span).Profiles.front().End == IterationEnd::Failed);
	fixture.Run(source);
	CHECK(fixture.History(span).Profiles.size() == 7);
}

TEST_CASE("coroutines are measured apart and never charged for a wait", "[breakpoints]") {
	Fixture fixture;
	const uint64_t id = fixture.Add(4, BreakAction::Profile | BreakAction::Capture);
	fixture.Run(R"(
local function work(size)
	for i = 1, 3 do
		local mine = size
		coroutine.yield(mine)
	end
end
local small = coroutine.create(work)
local keep = {}
coroutine.resume(small, 1)
keep[1] = buffer.create(100000)
local large = coroutine.create(work)
coroutine.resume(large, 2)
keep[2] = buffer.create(100000)
coroutine.resume(small)
coroutine.resume(large)
coroutine.resume(small)
coroutine.resume(large)
coroutine.resume(small)
)");
	const BreakHistory &history = fixture.History(id);
	REQUIRE(history.Captures.size() == 6);
	CHECK(history.Captures[0].Thread != history.Captures[1].Thread);
	CHECK(history.Captures[0].Thread == history.Captures[2].Thread);
	// Three finished in `small`, whose function returned, and two in `large`.
	REQUIRE(history.Profiles.size() == 5);
	for (const ProfiledIteration &iteration : history.Profiles) {
		CHECK(iteration.Cost.AllocatedBytes < 50000);
		CHECK_FALSE(iteration.Nested);
	}
	// Dropping the runtime closes the one still open.
	const uint32_t open = history.Captures[1].Thread;
	Debugger seen = fixture.Vm->TakeDebugger();
	const BreakHistory *after = seen.HistoryOf(id);
	REQUIRE(after != nullptr);
	REQUIRE(after->Profiles.size() == 6);
	CHECK(after->Profiles.back().End == IterationEnd::Closed);
	CHECK(after->Profiles.back().Thread == open);

	// The runtime goes on without a debugger in it.
	CHECK(fixture.Debug().Breakpoints().empty());
	fixture.Run("local a = 1\nlocal b = 2\nlocal c = 3\nlocal d = 4");
	CHECK_FALSE(fixture.Debug().HasCaptures());
	fixture.Vm.reset();
	CHECK(seen.HistoryOf(id)->Captures.size() == 6);
}

TEST_CASE("recursion nests, and the totals count the outer call", "[breakpoints]") {
	Fixture fixture;
	const uint64_t id = fixture.Add(3, BreakAction::Profile);
	fixture.Run(R"(
local function walk(depth)
	local held = buffer.create(1000)
	if depth > 1 then walk(depth - 1) end
	return held
end
walk(4)
)");
	const BreakHistory &history = fixture.History(id);
	REQUIRE(history.Profiles.size() == 4);
	CHECK(history.Totals.Nested == 3);
	CHECK_FALSE(history.Profiles.back().Nested);
	for (const ProfiledIteration &iteration : history.Profiles)
		CHECK(iteration.End == IterationEnd::Returned);
	const double total = history.Totals.Of(CostMetric::Allocated).Total;
	CHECK(total >= 4000.0);
	CHECK(total < 5000.0);
	CHECK(static_cast<double>(history.Merged.InclusiveBytes().front()) == total);
}

TEST_CASE("a breakpoint lands in code that is already loaded, and leaves it", "[breakpoints]") {
	Fixture fixture;
	fixture.Run(R"(
function shared()
	local value = 1
	value += 1
	return value
end
local RunService = game:GetService("RunService")
RunService.Heartbeat:Connect(function()
	local doubled = shared() * 2
	assert(doubled == 4)
end)
)");
	REQUIRE(fixture.Vm->Heartbeat(1.0f / 60.0f));
	const uint64_t id = fixture.Add(4, BreakAction::Capture | BreakAction::Profile);
	REQUIRE(fixture.Vm->Heartbeat(1.0f / 60.0f));
	REQUIRE(fixture.Vm->Heartbeat(1.0f / 60.0f));
	CHECK(fixture.Debug().Find(id)->Places == 1);
	CHECK(fixture.History(id).Captures.size() == 2);
	CHECK(fixture.History(id).Profiles.size() == 2);

	// A line with no code is said to have none.
	const uint64_t blank = fixture.Add(6, BreakAction::Capture);
	REQUIRE(fixture.Vm->Heartbeat(1.0f / 60.0f));
	CHECK(fixture.Debug().Find(blank)->Hits == 0);

	REQUIRE(fixture.Debug().Remove("probe.luau", 4));
	REQUIRE(fixture.Vm->Heartbeat(1.0f / 60.0f));
	CHECK(fixture.Debug().HistoryOf(id) == nullptr);
	CHECK(fixture.Vm->LastError().empty());
}

TEST_CASE("a measured chunk keeps its optimisation, and folded lines still count", "[breakpoints]") {
	// `local a = 1` has no code of its own at level 1, so the chunk is compiled
	// again without folding rather than never firing.
	Fixture fixture;
	const uint64_t folded = fixture.Add(2, BreakAction::Profile);
	fixture.Run("\nlocal a = 1\nlocal b = 2\nreturn a + b");
	CHECK(fixture.Debug().Find(folded)->Hits == 1);
	CHECK(fixture.History(folded).Profiles.size() == 1);
}

TEST_CASE("a script that asks for the optimiser can still be broken into", "[breakpoints]") {
	// Level 2 folds `one` and puts `Twice` into its caller, so neither line would be arrived at.
	const auto [asks, attribute] = GENERATE(
		table<std::string, std::string>({
			{"--!optimize 2", ""},
			{"--[==[ a note ]] ]==] --!native", ""},
			{"--!strict\n\n  --!optimize 2", ""},
			{"", "@native "},
		})
	);
	const std::string body = "\n" + attribute + R"(local function Twice(value)
	return value * 2
end
local one = 1
return Twice(one) + Twice(2)
)";
	const int above = static_cast<int>(std::count(asks.begin(), asks.end(), '\n'));
	INFO(asks << attribute);
	Fixture fixture;
	const uint64_t inlined = fixture.Add(3 + above, BreakAction::Capture);
	const uint64_t folded = fixture.Add(5 + above, BreakAction::Capture);
	const uint64_t measured = fixture.Add(6 + above, BreakAction::Profile);
	fixture.Run((asks + body).c_str());
	CHECK(fixture.History(inlined).Captures.size() == 2);
	CHECK(fixture.History(folded).Captures.size() == 1);
	CHECK(fixture.History(measured).Profiles.size() == 1);

	// Only measured, and still arrived at through every inlined copy.
	Fixture lines;
	const uint64_t called = lines.Add(3 + above, BreakAction::Profile);
	lines.Run((asks + body).c_str());
	CHECK(lines.History(called).Profiles.size() == 2);
}

TEST_CASE("a stopping breakpoint can measure what led to the stop", "[breakpoints]") {
	Fixture fixture;
	const uint64_t id = fixture.Add(3, BreakAction::Stop | BreakAction::Profile, 0, {.Skip = 2});
	CHECK_FALSE(fixture.Vm->Run("\nfor i = 1, 5 do\n\tlocal a = i\nend", "probe.luau"));
	CHECK(fixture.Vm->LastError().find("stopped at a breakpoint: probe.luau:3") != std::string::npos);
	CHECK(fixture.Debug().Find(id)->Hits == 3);
	REQUIRE(fixture.History(id).Captures.size() == 1);
	CHECK(fixture.History(id).Captures.front().HitIndex == 3);
}

TEST_CASE("a capture runs no script code and cannot be broken by a value", "[breakpoints]") {
	Fixture fixture;
	const uint64_t id = fixture.Add(7, BreakAction::Capture);
	fixture.Run(R"(
local calls = 0
local odd = setmetatable({}, { __tostring = function() calls += 1 error("no") end, __index = function() calls += 1 end })
local loop = {}
loop.self = loop
local long = string.rep("x", 100000)
local after = calls
assert(calls == 0)
return after
)");
	const BreakHistory &history = fixture.History(id);
	REQUIRE(history.Captures.size() == 1);
	for (const DebugLocal &local : history.Captures.front().Frames.front().Locals) {
		CHECK(local.Value.size() <= DebugLocal::MAXIMUM_TEXT);
		if (local.Name == "long") CHECK(local.Truncated);
		if (local.Name == "loop") CHECK(local.Entries.size() == 1);
	}
}

TEST_CASE("the service adds profiled places and reads every number back", "[breakpoints]") {
	Fixture fixture(true);
	const auto run = [&](const char *source) {
		const bool ran = fixture.Vm->Run(source, "tool.luau");
		INFO(fixture.Vm->LastError());
		CHECK(ran);
	};
	run(R"(
BreakpointService:SetBreakpoint("probe.luau", 3, { Capture = true, Profile = true, Every = 2 })
BreakpointService:SetSpan("probe.luau", 3, 5)
local list = BreakpointService:GetBreakpoints()
assert(#list == 2)
assert(list[1].Profiles and list[1].Captures and list[1].Every == 2 and list[1].EndLine == nil)
assert(list[2].EndLine == 5 and list[2].Profiles and not list[2].Captures)
assert(not pcall(function() BreakpointService:SetBreakpoint("probe.luau", 3, { Profle = true }) end))
assert(not pcall(function() BreakpointService:SetBreakpoint("probe.luau", 3, { Every = 0 }) end))
assert(not pcall(function() BreakpointService:SetBreakpoint("probe.luau", 3, { Skip = 1.5 }) end))
assert(not pcall(function() BreakpointService:SetSpan("probe.luau", 3, 3) end))
assert(not pcall(function() BreakpointService:SetSpan("probe.ts", 3, 4) end))
)");
	fixture.Run(R"(
for i = 1, 6 do
	local a = i
	local held = { a }
	local b = held
end
)");
	run(R"(
local runs = BreakpointService:GetHistory("probe.luau", 3)
assert(#runs == 1 and runs[1].Hits == 6 and not runs[1].Ended)
local iterations = runs[1].Iterations
assert(#iterations == 3 and iterations[2].Hit == 3)
assert(table.find(iterations[2].Changed, "i"))
local found
for _, value in iterations[2].Frames[1].Locals do if value.Name == "i" then found = value end end
assert(found.Kind == "number" and found.Number == 3 and found.Value == "3")

local profile = BreakpointService:GetProfile("probe.luau", 3, 5)[1]
assert(profile.Count == 6 and #profile.Iterations == 6)
assert(profile.Iterations[1].End == "span end")
assert(profile.Iterations[1].AllocatedBytes > 0)
assert(profile.Totals.AllocatedBytes.Total >= profile.Totals.AllocatedBytes.Max)
assert(profile.Totals.ComputeNanoseconds.P95 >= profile.Totals.ComputeNanoseconds.Min)
assert(profile.Worst.ComputeNanoseconds == profile.Totals.ComputeNanoseconds.Max)

local flame = BreakpointService:GetFlame("probe.luau", 3, 5)[1]
assert(flame.Nodes[1].Parent == nil and flame.Nodes[1].Kind == "function")
assert(flame.Nodes[1].TotalAllocatedBytes == profile.Totals.AllocatedBytes.Total)
assert(#BreakpointService:GetFlame("probe.luau", 3, 5, 2)[1].Nodes >= 1)
assert(#BreakpointService:GetFlame("probe.luau", 3, 5, 99) == 0)
assert(#BreakpointService:GetHistory("other.luau", 3) == 0)

assert(BreakpointService:SetEnabled("probe.luau", 3, false, 5))
assert(BreakpointService:RemoveBreakpoint("probe.luau", 3, 5))
assert(#BreakpointService:GetBreakpoints() == 1)
)");
}

TEST_CASE("a plugin's service works on the editor's list and runs", "[breakpoints]") {
	struct Host final : BreakpointHost {
		Debugger Master;
		Runtime *Game = nullptr;
		using BreakpointHost::List;
		Debugger &List() override {
			return Master;
		}
		std::vector<DebugRun> Runs() const override {
			return {{"game", 1, false, &Game->Debug()}};
		}
	} host;
	Fixture game;
	Fixture plugin(true);
	host.Game = game.Vm.get();
	plugin.Vm->SetBreakpointHost(&host);

	REQUIRE(
		plugin.Vm->Run("BreakpointService:SetBreakpoint('probe.luau', 2, { Profile = true, Capture = true })")
	);
	CHECK(host.Master.Breakpoints().size() == 1);
	game.Run("\nlocal a = {}\nreturn a");
	const bool read = plugin.Vm->Run(R"(
local runs = BreakpointService:GetHistory("probe.luau", 2)
assert(#runs == 1 and runs[1].World == "game" and #runs[1].Iterations == 1)
assert(runs[1].Iterations[1].Script == nil)
assert(#BreakpointService:GetHits() == 1)
assert(BreakpointService:GetBreakpoints()[1].Hits == 1)
assert(BreakpointService:GetProfile("probe.luau", 2)[1].Count == 1)
BreakpointService:ClearHits()
assert(#BreakpointService:GetHistory("probe.luau", 2) == 0)
assert(BreakpointService:RemoveBreakpoint("probe.luau", 2))
)");
	INFO(plugin.Vm->LastError());
	CHECK(read);
	CHECK(game.Debug().Breakpoints().empty());
	CHECK(host.Master.Breakpoints().empty());
}
