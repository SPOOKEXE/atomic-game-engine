// The arithmetic of a measured iteration, with a clock and a heap the test
// chose. `scripthost/tests/BreakProfile.cpp` is the half with a VM in it.

#include <engine/script/BreakHistory.hpp>
#include <engine/script/BreakProfiler.hpp>
#include <engine/script/BreakpointHost.hpp>
#include <engine/script/Debugger.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_test_macros.hpp>

#include <cmath>
#include <string>
#include <vector>

TEST_SUITE_ID("engine.script.break_profiler")

using namespace engine::script;

namespace {
	// One call on the pretend stack.
	struct Call {
		const char *Name = "";
		uint32_t Mark = 0;
	};

	// A thread whose stack, clock and heap are ordinary variables.
	struct Machine {
		Debugger Debug;
		BreakProfiler Profiler{Debug};
		std::vector<Call> Stack;
		uint64_t Clock = 1000;
		uint64_t Live = 10000;
		uint32_t Marks = 0;
		int Identity = 0;
		uint64_t Hit = 0;

		static const void *Key(const void *frames, uint32_t level) {
			return static_cast<const Machine *>(frames)->Stack[level].Name;
		}
		static uint32_t Mark(const void *frames, uint32_t level) {
			return static_cast<const Machine *>(frames)->Stack[level].Mark;
		}
		static FlameSymbol Describe(const void *frames, uint32_t level) {
			return {
				"m.luau", static_cast<const Machine *>(frames)->Stack[level].Name, 1, FlameNodeKind::Function
			};
		}

		ProbeStack View() {
			return {&Identity, static_cast<uint32_t>(Stack.size()), this, Key, Mark, Describe};
		}
		ProbeReading Read() const {
			ProbeReading reading;
			reading.Nanoseconds = Clock;
			reading.LiveBytes = Live;
			return reading;
		}

		// Runs a hook that itself takes seven nanoseconds.
		template <class Body> void Hook(const Body &body) {
			Profiler.Enter(Read());
			body();
			Clock += 7;
			Profiler.Leave(Read());
		}

		void Push(const char *name) {
			Stack.push_back({name, ++Marks});
			Hook([&] { Profiler.Safepoint(View(), false); });
		}
		void Pop() {
			Hook([&] { Profiler.Safepoint(View(), true); });
			Stack.pop_back();
		}
		void Work(uint64_t nanoseconds) {
			Clock += nanoseconds;
		}
		void Allocate(uint64_t bytes) {
			Live += bytes;
			Profiler.Allocated(bytes, true, ScriptAllocationKind::Table);
		}
		void Free(uint64_t bytes) {
			Live -= bytes;
			Profiler.Released();
		}
		// Reaches the line of a breakpoint.
		void Reach(uint64_t id) {
			Hook([&] {
				Profiler.Arrive(View());
				(void)Profiler.Finish(id, View(), IterationEnd::NextHit);
				(void)Profiler.Begin({id, ++Hit, 5, 0.0, 1, {}}, View());
			});
		}
		uint64_t Add(int line = 1, int end = 0) {
			Breakpoint point;
			point.Source = "m.luau";
			point.Line = line;
			point.EndLine = end;
			point.Action = BreakAction::Profile;
			REQUIRE(Debug.Add(point));
			return Debug.Find("m.luau", line, end)->Id;
		}
	};

	const FlameNode *NodeNamed(const Machine &machine, const FlameTree &tree, std::string_view name) {
		for (const FlameNode &node : tree.Nodes) {
			if (machine.Debug.Symbols().At(node.Symbol).Function == name) return &node;
		}
		return nullptr;
	}
}

TEST_CASE("an iteration is charged what ran between two hits and nothing of the hooks", "[breakpoints]") {
	Machine machine;
	const uint64_t id = machine.Add();
	machine.Stack.push_back({"loop", ++machine.Marks});
	machine.Reach(id);

	machine.Work(100);
	machine.Allocate(64);
	machine.Push("callee");
	machine.Work(40);
	machine.Allocate(1000);
	machine.Free(900);
	machine.Pop();
	machine.Work(10);
	machine.Reach(id);

	const BreakHistory *history = machine.Debug.HistoryOf(id);
	REQUIRE(history != nullptr);
	REQUIRE(history->Profiles.size() == 1);
	const ProfiledIteration &first = history->Profiles.front();
	CHECK(first.End == IterationEnd::NextHit);
	CHECK(first.Cost.ComputeNanoseconds == 150);
	// Two hooks of seven nanoseconds in the middle, and the one that started it.
	CHECK(first.Cost.ProfilerNanoseconds == 21);
	CHECK(first.Cost.WallNanoseconds == 150 + 21);
	CHECK(first.Cost.AllocatedBytes == 1064);
	CHECK(first.Cost.Allocations == 2);
	CHECK(first.Cost.ReleasedBytes == 900);
	CHECK(first.Cost.Releases == 1);
	CHECK(first.Cost.Steps == 2);
	CHECK(CostOf(first.Cost, CostMetric::Net) == 164.0);

	// The call is charged from its own safepoint, and what follows it goes back
	// to the caller.
	const FlameNode *loop = NodeNamed(machine, first.Flame, "loop");
	const FlameNode *callee = NodeNamed(machine, first.Flame, "callee");
	REQUIRE(loop != nullptr);
	REQUIRE(callee != nullptr);
	CHECK(callee->Parent == 0);
	CHECK(callee->Calls == 1);
	CHECK(loop->SelfNanoseconds + callee->SelfNanoseconds == 150);
	CHECK(callee->SelfNanoseconds >= 40);
	CHECK(loop->SelfNanoseconds >= 10);
	CHECK(loop->SelfAllocatedBytes == 64);
	CHECK(callee->SelfAllocatedBytes == 1000);
	CHECK(first.Flame.InclusiveNanoseconds().front() == 150);
	CHECK(first.Flame.InclusiveBytes().front() == 1064);
}

TEST_CASE("the time a clock reading takes is the profiler's", "[breakpoints]") {
	Machine machine;
	BreakProfiler profiler(machine.Debug, 20);
	const uint64_t id = machine.Add();
	machine.Stack.push_back({"loop", ++machine.Marks});
	const auto reach = [&] {
		profiler.Enter(machine.Read());
		profiler.Arrive(machine.View());
		(void)profiler.Finish(id, machine.View(), IterationEnd::NextHit);
		(void)profiler.Begin({id, 1, 5, 0.0, 1, {}}, machine.View());
		machine.Work(7);
		profiler.Leave(machine.Read());
	};
	reach();
	machine.Work(120);
	reach();
	// Nothing ran, and the readings came out faster than usual.
	machine.Work(15);
	reach();
	// Work the profiler did between two hooks.
	machine.Work(50);
	const ProbeReading before = machine.Read();
	machine.Work(30);
	profiler.Discount(before, machine.Read());
	machine.Work(40);
	reach();

	const BreakHistory &history = *machine.Debug.HistoryOf(id);
	REQUIRE(history.Profiles.size() == 3);
	const auto cost = [&](size_t index) -> const IterationCost & { return history.Profiles[index].Cost; };
	CHECK(cost(0).ComputeNanoseconds == 100);
	CHECK(cost(0).ProfilerNanoseconds == 20 + 7);
	CHECK(cost(1).ComputeNanoseconds == 0);
	CHECK(cost(1).ProfilerNanoseconds == 15 + 7);
	CHECK(cost(2).ComputeNanoseconds == 50);
	CHECK(cost(2).ProfilerNanoseconds == 30 + 40 + 7);
	for (size_t index = 0; index < 3; index++) {
		CHECK(
			cost(index).WallNanoseconds == cost(index).ComputeNanoseconds + cost(index).ProfilerNanoseconds
		);
		CHECK(history.Profiles[index].Flame.InclusiveNanoseconds().front() == cost(index).ComputeNanoseconds);
	}
}

TEST_CASE("an iteration ends with its call, however that call ends", "[breakpoints]") {
	Machine machine;
	const uint64_t id = machine.Add();
	machine.Stack.push_back({"outer", ++machine.Marks});
	machine.Stack.push_back({"inner", ++machine.Marks});

	machine.Reach(id);
	machine.Work(30);
	machine.Pop();
	const BreakHistory &history = *machine.Debug.HistoryOf(id);
	REQUIRE(history.Profiles.size() == 1);
	CHECK(history.Profiles.back().End == IterationEnd::Returned);
	CHECK(history.Profiles.back().Cost.ComputeNanoseconds == 30);
	CHECK_FALSE(machine.Profiler.Active());

	// An error leaves the call with no return, and another call may stand at the
	// same depth by the next safepoint.
	machine.Stack.push_back({"inner", ++machine.Marks});
	machine.Reach(id);
	machine.Work(20);
	machine.Stack.back() = {"other", ++machine.Marks};
	machine.Hook([&] { machine.Profiler.Safepoint(machine.View(), false); });
	REQUIRE(history.Profiles.size() == 2);
	CHECK(history.Profiles.back().End == IterationEnd::Failed);
	CHECK(history.Profiles.back().Cost.ComputeNanoseconds == 20);

	// The run ends in the middle of one.
	machine.Reach(id);
	machine.Work(5);
	machine.Hook([&] { machine.Profiler.CloseAll(); });
	REQUIRE(history.Profiles.size() == 3);
	CHECK(history.Profiles.back().End == IterationEnd::Closed);
	CHECK(history.Profiles.back().Cost.ComputeNanoseconds == 5);
	CHECK_FALSE(machine.Profiler.Active());
}

TEST_CASE("a suspended thread is charged nothing for the wait", "[breakpoints]") {
	Machine machine;
	const uint64_t id = machine.Add();
	machine.Stack.push_back({"waiter", ++machine.Marks});
	machine.Reach(id);
	machine.Work(50);
	machine.Hook([&] { machine.Profiler.Suspended(&machine.Identity, false, false); });
	CHECK(machine.Profiler.Active());
	CHECK_FALSE(machine.Profiler.Metering());

	machine.Work(100000);
	machine.Allocate(4096);
	machine.Hook([&] { machine.Profiler.Resumed(&machine.Identity); });
	machine.Work(25);
	machine.Reach(id);

	const ProfiledIteration &waited = machine.Debug.HistoryOf(id)->Profiles.front();
	CHECK(waited.Cost.ComputeNanoseconds == 75);
	CHECK(waited.Cost.AllocatedBytes == 0);
	CHECK(waited.Cost.WallNanoseconds > 100000);
}

TEST_CASE("a recursive iteration is counted once in the totals", "[breakpoints]") {
	Machine machine;
	const uint64_t id = machine.Add();
	machine.Stack.push_back({"walk", ++machine.Marks});
	machine.Reach(id);
	machine.Work(10);
	machine.Push("walk");
	machine.Reach(id);
	machine.Work(20);
	machine.Pop();
	machine.Work(5);
	machine.Pop();

	const BreakHistory &history = *machine.Debug.HistoryOf(id);
	REQUIRE(history.Profiles.size() == 2);
	CHECK(history.Profiles[0].Nested);
	CHECK(history.Profiles[0].Cost.ComputeNanoseconds == 20);
	CHECK_FALSE(history.Profiles[1].Nested);
	CHECK(history.Profiles[1].Cost.ComputeNanoseconds == 35);
	CHECK(history.Totals.Iterations == 2);
	CHECK(history.Totals.Nested == 1);
	CHECK(history.Totals.Of(CostMetric::Compute).Total == 35.0);
	CHECK(history.Totals.Of(CostMetric::Compute).Minimum == 20.0);
	CHECK(history.Totals.Of(CostMetric::Compute).Maximum == 35.0);
	REQUIRE(history.Worst.has_value());
	CHECK(history.Worst->Index == 2);
	// The merged tree agrees with the total.
	CHECK(history.Merged.InclusiveNanoseconds().front() == 35);
}

TEST_CASE("a label takes what runs inside it", "[breakpoints]") {
	Machine machine;
	const uint64_t id = machine.Add();
	machine.Stack.push_back({"step", ++machine.Marks});
	machine.Reach(id);
	machine.Work(3);
	machine.Hook([&] { machine.Profiler.LabelBegin(machine.View(), "sort"); });
	machine.Work(40);
	machine.Push("compare");
	machine.Work(8);
	machine.Pop();
	machine.Hook([&] { machine.Profiler.LabelEnd(machine.View()); });
	machine.Work(4);
	machine.Reach(id);

	const FlameTree &tree = machine.Debug.HistoryOf(id)->Profiles.front().Flame;
	const FlameNode *step = NodeNamed(machine, tree, "step");
	const FlameNode *label = NodeNamed(machine, tree, "sort");
	const FlameNode *compare = NodeNamed(machine, tree, "compare");
	REQUIRE(step != nullptr);
	REQUIRE(label != nullptr);
	REQUIRE(compare != nullptr);
	CHECK(step->SelfNanoseconds == 7);
	CHECK(&tree.Nodes[label->Parent] == step);
	CHECK(&tree.Nodes[compare->Parent] == label);
	CHECK(label->SelfNanoseconds + compare->SelfNanoseconds == 48);
}

TEST_CASE("open intervals, paths and trees are bounded", "[breakpoints]") {
	Machine machine;
	const uint64_t id = machine.Add();
	// More nested iterations than may be open together.
	for (size_t depth = 0; depth < BreakProfiler::MAXIMUM_OPEN + 10; depth++) {
		machine.Push("deep");
		machine.Reach(id);
		machine.Work(1);
	}
	while (!machine.Stack.empty())
		machine.Pop();
	const BreakHistory &history = *machine.Debug.HistoryOf(id);
	CHECK(history.Totals.Iterations == BreakProfiler::MAXIMUM_OPEN);
	CHECK(history.Totals.Refused == 10);
	CHECK_FALSE(machine.Profiler.Active());

	FlameTree tree;
	const uint32_t root = tree.Child(UINT32_MAX, 1);
	for (uint32_t symbol = 0; symbol < 1000; symbol++)
		(void)tree.Child(root, symbol);
	CHECK(tree.Nodes.size() == FlameTree::MAXIMUM_NODES);
	CHECK(tree.Dropped == 1000 - (FlameTree::MAXIMUM_NODES - 1));

	FlameSymbols symbols;
	for (int line = 0; line < 5000; line++)
		(void)symbols.Intern({"a.luau", "f", line, FlameNodeKind::Function});
	CHECK(symbols.Size() == FlameSymbols::MAXIMUM_SYMBOLS);
	CHECK(symbols.Intern({"b.luau", "g", 1, FlameNodeKind::Function}) == 0);
}

// --- the records ----------------------------------------------------------------

namespace {
	DebugLocal Number(std::string name, double value) {
		DebugLocal local;
		local.Name = std::move(name);
		local.Value = std::to_string(static_cast<int>(value));
		local.Kind = DebugValueKind::Number;
		local.Number = value;
		return local;
	}

	DebugLocal Text(std::string name, std::string value) {
		DebugLocal local;
		local.Name = std::move(name);
		local.Value = std::move(value);
		local.Kind = DebugValueKind::String;
		return local;
	}

	DebugHit HitOf(std::vector<DebugLocal> locals, uint64_t index, uint64_t instance = 0) {
		DebugHit hit;
		hit.Source = "m.luau";
		hit.Line = 3;
		hit.HitIndex = index;
		hit.Instance = engine::ecs::Entity(instance);
		DebugFrame &frame = hit.Frames.emplace_back();
		frame.Source = "m.luau";
		frame.Line = 3;
		frame.Locals = std::move(locals);
		return hit;
	}
}

TEST_CASE("a noisy breakpoint does not push out what a quiet one saw", "[breakpoints]") {
	Debugger debug;
	REQUIRE(debug.Add("quiet.luau", 1));
	REQUIRE(debug.Add("noisy.luau", 1));
	const uint64_t quiet = debug.Breakpoints()[0].Id;
	const uint64_t noisy = debug.Breakpoints()[1].Id;
	debug.Record(quiet, HitOf({Number("x", 1)}, 1));

	// Each of these is over a hundred kilobytes, so the byte limit goes first.
	for (uint64_t index = 0; index < 400; index++) {
		std::vector<DebugLocal> locals;
		for (int at = 0; at < 200; at++)
			locals.push_back(Text("name" + std::to_string(at), std::string(600, 'v')));
		debug.Record(noisy, HitOf(std::move(locals), index + 1));
		REQUIRE(debug.HistoryBytes() <= Debugger::MAXIMUM_BYTES);
	}
	CHECK(debug.HistoryOf(quiet)->Captures.size() == 1);
	CHECK(debug.HistoryOf(quiet)->CapturesDropped == 0);
	const BreakHistory &loud = *debug.HistoryOf(noisy);
	CHECK(loud.Captures.size() < 200);
	CHECK(loud.Captures.size() + loud.CapturesDropped == 400);
	CHECK(loud.Captures.back().HitIndex == 400);

	// The count of held bytes comes back to nothing.
	debug.ClearHits(noisy);
	REQUIRE(debug.Remove("quiet.luau", 1));
	CHECK(debug.HistoryBytes() == 0);
	// A record for a breakpoint that is gone is ignored.
	debug.Record(quiet, HitOf({}, 2));
	CHECK(debug.HistoryOf(quiet) == nullptr);
}

TEST_CASE("a filter chooses hits by their number", "[breakpoints]") {
	const auto accepted = [](HitFilter filter) {
		std::string list;
		for (uint64_t hit = 1; hit <= 12; hit++) {
			if (filter.Accepts(hit)) list += std::to_string(hit) + " ";
		}
		return list;
	};
	CHECK(accepted({}) == "1 2 3 4 5 6 7 8 9 10 11 12 ");
	CHECK(accepted({.Skip = 9}) == "10 11 12 ");
	CHECK(accepted({.Every = 5}) == "1 6 11 ");
	CHECK(accepted({.Skip = 2, .Every = 3, .Limit = 2}) == "3 6 ");
	CHECK(accepted({.Every = 0, .Limit = 1}) == "1 ");
}

TEST_CASE("a history reads as values over time", "[breakpoints]") {
	Debugger debug;
	REQUIRE(debug.Add("m.luau", 3));
	const uint64_t id = debug.Breakpoints().front().Id;
	DebugLocal state;
	state.Name = "state";
	state.Kind = DebugValueKind::Table;
	state.Value = "{hp = 5, name = a}";
	state.Entries = {Number("hp", 5), Text("name", "a")};
	DebugLocal hurt = state;
	hurt.Value = "{hp = 4, name = a}";
	hurt.Entries[0] = Number("hp", 4);

	debug.Record(id, HitOf({Number("i", 1), state}, 1));
	debug.Record(id, HitOf({Number("i", 2), state}, 2));
	// Another script instance on the same line has its own sequence.
	debug.Record(id, HitOf({Number("i", 9), state}, 3, 77));
	debug.Record(id, HitOf({Number("i", 2), hurt, Text("say", "a,\"b\"")}, 4));

	const BreakHistory &history = *debug.HistoryOf(id);
	const HistoryTable table = TabulateHistory(history);
	REQUIRE(table.Rows.size() == 4);
	REQUIRE(table.Columns.size() == 3);
	CHECK(table.Columns[0].Name == "i");
	CHECK(table.Columns[0].Numeric);
	CHECK_FALSE(table.Columns[1].Numeric);
	CHECK_FALSE(table.At(0, 0).Changed);
	CHECK(table.At(1, 0).Changed);
	CHECK_FALSE(table.At(1, 1).Changed);
	CHECK_FALSE(table.At(2, 0).Changed);
	CHECK_FALSE(table.At(3, 0).Changed);
	CHECK(table.At(3, 1).Changed);
	CHECK(table.At(3, 2).Changed);
	CHECK(table.At(0, 2).Value == nullptr);

	CHECK(SeriesOf(table, 0) == std::vector<double>{1, 2, 9, 2});
	CHECK(std::isnan(SeriesOf(table, 1).front()));

	const std::vector<ValueChange> changes = CompareHits(history.Captures[0], history.Captures[3]);
	const auto find = [&](std::string_view path) -> const ValueChange * {
		for (const ValueChange &change : changes) {
			if (change.Path == path) return &change;
		}
		return nullptr;
	};
	REQUIRE(find("i") != nullptr);
	CHECK(find("i")->Before == "1");
	CHECK(find("i")->After == "2");
	REQUIRE(find("state.hp") != nullptr);
	CHECK(find("state.hp")->Kind == ValueChangeKind::Changed);
	CHECK(find("state.name") == nullptr);
	REQUIRE(find("say") != nullptr);
	CHECK(find("say")->Kind == ValueChangeKind::Added);

	const std::string csv = ExportHistoryCsv(history);
	CHECK(csv.starts_with("hit,tick,seconds,thread,script,line,i,state,say\r\n"));
	CHECK(csv.find("\"a,\"\"b\"\"\"") != std::string::npos);
	CHECK(csv.find("\"{hp = 5, name = a}\"") != std::string::npos);
	const std::string text = ExportHistoryText(debug.Breakpoints().front(), history);
	CHECK(text.find("* i = 2") != std::string::npos);
	CHECK(text.find("* state = {hp = 4") != std::string::npos);
}

TEST_CASE("a profile sums up, and says n/a for what a build cannot measure", "[breakpoints]") {
	Debugger debug;
	Breakpoint point;
	point.Source = "m.luau";
	point.Line = 1;
	point.Action = BreakAction::Profile;
	REQUIRE(debug.Add(point));
	const uint64_t id = debug.Breakpoints().front().Id;
	const uint64_t count = Debugger::MAXIMUM_PROFILES + 100;
	for (uint64_t index = 1; index <= count; index++) {
		ProfiledIteration iteration;
		iteration.Cost.ComputeNanoseconds = index == 7 ? 1000000 : index;
		iteration.Cost.AllocatedBytes = 2;
		debug.Record(id, std::move(iteration));
	}
	const BreakHistory &history = *debug.HistoryOf(id);
	CHECK(history.Profiles.size() == Debugger::MAXIMUM_PROFILES);
	CHECK(history.ProfilesDropped == 100);
	// The ring let the worst one go and the history did not.
	REQUIRE(history.Worst.has_value());
	CHECK(history.Worst->Index == 7);

	const std::vector<ProfileRow> rows = SummariseProfile(history);
	REQUIRE(rows.size() == static_cast<size_t>(CostMetric::Count));
	const ProfileRow &compute = rows[static_cast<size_t>(CostMetric::Compute)];
	CHECK(compute.Total == static_cast<double>(count * (count + 1) / 2 - 7 + 1000000));
	CHECK(compute.Minimum == 1.0);
	CHECK(compute.Maximum == 1000000.0);
	// The kept ones run from 101 to 612, and rank 487 of 512 is 587.
	CHECK(compute.Percentile95 == 587.0);
	CHECK(rows[static_cast<size_t>(CostMetric::Allocated)].Total == static_cast<double>(count * 2));
	CHECK_FALSE(rows[static_cast<size_t>(CostMetric::EngineAllocated)].Measured);

	const std::string csv = ExportProfileCsv(history);
	CHECK(csv.find(",EngineReleases\r\n") != std::string::npos);
	// Four engine columns with nothing in them.
	CHECK(csv.find(",,,\r\n") != std::string::npos);

	CHECK(FormatCost(999, CostUnit::Nanoseconds) == "999 ns");
	CHECK(FormatCost(1500, CostUnit::Nanoseconds) == "1.50 us");
	CHECK(FormatCost(-2048, CostUnit::Bytes) == "-2.00 KiB");
	CHECK(FormatCost(2.5, CostUnit::Number) == "2.5");
}

TEST_CASE("an edit reaches the editor's list and every live run", "[breakpoints]") {
	struct Host final : BreakpointHost {
		Debugger Master;
		Debugger Live;
		Debugger Over;
		using BreakpointHost::List;
		Debugger &List() override {
			return Master;
		}
		std::vector<DebugRun> Runs() const override {
			auto *self = const_cast<Host *>(this);
			return {{"live", 1, false, &self->Live}, {"over", 2, true, &self->Over}};
		}
	} host;
	REQUIRE(host.Over.Add("m.luau", 3));
	host.Over.Record(host.Over.Breakpoints().front().Id, HitOf({Number("x", 1)}, 1));

	Breakpoint span;
	span.Source = "m.luau";
	span.Line = 3;
	span.EndLine = 9;
	REQUIRE(host.Add(span));
	REQUIRE(host.Live.Find("m.luau", 3, 9) != nullptr);
	CHECK(Has(host.Live.Find("m.luau", 3, 9)->Action, BreakAction::Profile));
	// A breakpoint on the span's first line is another entry.
	Breakpoint point;
	point.Source = "m.luau";
	point.Line = 3;
	REQUIRE(host.Add(point));
	CHECK(host.Master.Breakpoints().size() == 2);

	REQUIRE(host.Enable("m.luau", 3, false, 9));
	CHECK_FALSE(host.Live.Find("m.luau", 3, 9)->Enabled);
	CHECK(host.Live.Find("m.luau", 3)->Enabled);
	// The name is read from the entry being removed.
	REQUIRE(host.Remove(host.Master.Breakpoints()[1].Source, 3));
	CHECK(host.Live.Find("m.luau", 3) == nullptr);

	// What an ended run saw stays until it is cleared.
	CHECK(host.Over.HasCaptures());
	host.ClearHits();
	CHECK_FALSE(host.Over.HasCaptures());
	host.Clear();
	CHECK_FALSE(host.Live.Armed());

	span.EndLine = span.Line;
	CHECK_FALSE(host.Add(span));
	span.Source = "m.ts";
	span.EndLine = 9;
	CHECK_FALSE(host.Add(span));
}
