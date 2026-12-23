// The editor's half of the debugger: which breakpoints exist, and where a
// gutter click lands.
//
// **The panel is not what is under test.** Drawing a table needs an ImGui
// context and proves nothing; what the panel *does* is toggle a breakpoint at a
// line and keep the editor's list in step with every live runtime's, and both of
// those are ordinary functions over ordinary data.
//
// The rule worth pinning is the one that is easy to get subtly wrong: the
// editor's list is the one that survives a Stop, so a toggle has to write it
// **and** the runtimes, in that order.

#include <engine/ecs/Store.hpp>
#include <engine/scene/Part.hpp>
#include <engine/script/BreakpointHost.hpp>
#include <engine/script/Debugger.hpp>
#include <engine/script/Instances.hpp>
#include <engine/script/Runtime.hpp>
#include <engine/script/SourceCache.hpp>
#include <engine/scripthost/Runtime.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_test_macros.hpp>

#include <deque>
#include <string>
#include <studio/BreakpointView.hpp>
#include <vector>

TEST_SUITE_ID("studio.debugger")
TEST_DEPENDS("engine.scripthost.debugger")

using engine::core::Name;
using engine::ecs::Store;
using engine::script::BreakAction;
using engine::script::Breakpoint;
using engine::script::Debugger;
using engine::script::DebugHit;
using engine::script::Language;
using engine::script::MakeRuntime;

namespace {
	constexpr const char *PROGRAM = R"(
local first = 1
local second = 2
local third = first + second
return third
)";

	// The editor's list and runs without the editor, which needs a window.
	struct TestHost final : engine::script::BreakpointHost {
		Debugger Master;
		std::vector<Debugger *> Live;

		using BreakpointHost::List;
		Debugger &List() override {
			return Master;
		}

		std::vector<engine::script::DebugRun> Runs() const override {
			std::vector<engine::script::DebugRun> runs;
			for (Debugger *live : Live)
				runs.push_back({"world", runs.size() + 1, false, live});
			return runs;
		}

		const Breakpoint *At(std::string_view source, int line) const {
			return Master.Find(source, line);
		}

		// Whether the last toggle was refused, as the editor's warning reports.
		std::string Refused;

		void Toggle(const std::string &source, int line, BreakAction action) {
			Refused = std::string(studio::ToggleBreakpoint(*this, source, line, action));
		}
	};
}

TEST_CASE("breakpoints toggle from the gutter and reach every runtime", "[studio][debugger]") {
	SECTION("a gutter click adds a breakpoint and clicking again takes it away") {
		TestHost editor;

		editor.Toggle("enemy.luau", 12, BreakAction::Capture);
		REQUIRE(editor.Master.Breakpoints().size() == 1);
		CHECK(editor.At("enemy.luau", 12) != nullptr);
		CHECK(editor.At("enemy.luau", 13) == nullptr);

		// **The same line twice is off, not two breakpoints.** A gutter is a toggle
		// and `Debugger::Add` replaces rather than appending, so a version that only
		// added would look like it worked and would leave the dot on for ever.
		editor.Toggle("enemy.luau", 12, BreakAction::Capture);
		CHECK(editor.Master.Breakpoints().empty());
		CHECK(editor.At("enemy.luau", 12) == nullptr);

		// Two scripts may hold a breakpoint on one line number without either
		// being the other's.
		editor.Toggle("enemy.luau", 4, BreakAction::Capture);
		editor.Toggle("player.luau", 4, BreakAction::Capture);
		CHECK(editor.Master.Breakpoints().size() == 2);

		editor.Toggle("enemy.luau", 4, BreakAction::Capture);
		CHECK(editor.Master.Breakpoints().size() == 1);
		CHECK(editor.At("player.luau", 4) != nullptr);
	}

	SECTION("a toggle reaches the runtimes that are already running") {
		Store store("studio_debug");
		engine::scene::EnsureClassTree();

		const auto runtime = MakeRuntime(store, Language::Luau);

		TestHost editor;
		editor.Live.push_back(&runtime->Debug());

		// **Both lists, because they answer different questions.** The editor's is
		// what somebody asked for and survives a Stop; the runtime's is the copy the
		// VM consults. Writing only the first would be a breakpoint that never
		// fires, and only the second one that disappears at the next Stop.
		editor.Toggle("probe.luau", 4, BreakAction::Capture);

		REQUIRE(runtime->Debug().Breakpoints().size() == 1);
		CHECK(runtime->Debug().Armed());

		REQUIRE(runtime->Run(PROGRAM, "probe.luau"));
		REQUIRE(runtime->Debug().HasCaptures());
		CHECK(runtime->Debug().Latest().front()->Line == 4);

		editor.Toggle("probe.luau", 4, BreakAction::Capture);
		CHECK(runtime->Debug().Breakpoints().empty());
		CHECK_FALSE(runtime->Debug().Armed());
	}

	SECTION("a run started later is handed the editor's breakpoints") {
		Store store("studio_debug");
		engine::scene::EnsureClassTree();

		// Somebody sets a breakpoint before pressing Play, which is the ordinary
		// order - and the whole reason the editor keeps a list of its own.
		TestHost editor;
		editor.Toggle("probe.luau", 4, BreakAction::Stop);

		const auto runtime = MakeRuntime(store, Language::Luau);
		runtime->Debug().Adopt(editor.Master);

		REQUIRE(runtime->Debug().Breakpoints().size() == 1);
		CHECK(runtime->Debug().Breakpoints().front().Action == BreakAction::Stop);

		// A stopping breakpoint ends that script as an ordinary error, which the
		// host already knows how to report.
		CHECK_FALSE(runtime->Run(PROGRAM, "probe.luau"));
		CHECK(runtime->Debug().HasCaptures());
	}

	SECTION("a gutter click on a TypeScript script says why it cannot") {
		TestHost editor;

		// **Nothing added and a reason given.** A dot that appeared and never fired
		// would read as the debugger being broken rather than as the language not
		// being supported, and those are not the same thing to go and fix.
		editor.Toggle("panel.ts", 12, BreakAction::Capture);
		CHECK(editor.Master.Breakpoints().empty());
		CHECK_FALSE(editor.Refused.empty());
		CHECK(editor.Refused.find("TypeScript") != std::string::npos);

		editor.Toggle("plugin.js", 12, BreakAction::Capture);
		CHECK(editor.Master.Breakpoints().empty());
		CHECK(editor.Refused.find("D00106") != std::string::npos);

		// A Luau script in the same editor still works, so the refusal is about the
		// file and not a mode the editor got stuck in.
		editor.Toggle("enemy.luau", 12, BreakAction::Capture);
		CHECK(editor.Master.Breakpoints().size() == 1);
		CHECK(editor.Refused.empty());
	}
}

TEST_CASE(
	"capture identities survive rolling and are never reused after clear or copy", "[studio][debugger]"
) {
	Debugger debugger;
	REQUIRE(debugger.Add("probe.luau", 1));
	const uint64_t point = debugger.Breakpoints().front().Id;
	const auto captures = [point](const Debugger &from) -> const std::deque<DebugHit> & {
		return from.HistoryOf(point)->Captures;
	};
	for (int line = 0; line < static_cast<int>(Debugger::MAXIMUM_CAPTURES); ++line) {
		DebugHit hit;
		hit.Line = line;
		debugger.Record(point, std::move(hit));
	}
	const uint64_t retained = captures(debugger)[1].CaptureId;
	REQUIRE(retained != 0);
	debugger.Record(point, DebugHit{});
	CHECK(captures(debugger).size() == Debugger::MAXIMUM_CAPTURES);
	CHECK(captures(debugger).front().CaptureId == retained);
	Debugger copy = debugger;
	debugger.ClearHits();
	debugger.Record(point, DebugHit{});
	CHECK(captures(debugger).front().CaptureId != retained);
	copy.Record(point, DebugHit{});
	CHECK(captures(copy).back().CaptureId != captures(debugger).front().CaptureId);
}

TEST_CASE("a run's history outlives it until a later run records something", "[studio][debugger]") {
	const auto seen = [](const char *source, int hits) {
		Debugger debugger;
		REQUIRE(debugger.Add(source, 3));
		for (int hit = 0; hit < hits; hit++)
			debugger.Record(debugger.Breakpoints().front().Id, DebugHit{});
		return debugger;
	};
	const auto captures = [](const engine::script::DebugRun &run) { return run.Debug->Latest().size(); };
	studio::EndedRuns ended;
	ended.Keep("lobby (server)", 1, seen("a.luau", 0));
	CHECK(ended.Runs().empty());

	ended.Keep("lobby (server)", 2, seen("a.luau", 2));
	ended.Keep("lobby (client)", 3, seen("a.luau", 4));
	const std::vector<engine::script::DebugRun> kept = ended.Runs();
	REQUIRE(kept.size() == 2);
	CHECK(kept[0].World == "lobby (client)");
	CHECK(kept[0].Ended);
	CHECK(captures(kept[0]) == 4);
	CHECK(kept[1].Identity == 2);

	// A run that recorded nothing takes nothing away, and one that did replaces
	// its own world only. The other's debugger stays where a panel borrowed it.
	ended.Keep("lobby (server)", 4, seen("a.luau", 0));
	CHECK(ended.Runs().size() == 2);
	ended.Keep("lobby (server)", 5, seen("a.luau", 1));
	REQUIRE(ended.Runs().size() == 2);
	CHECK(ended.Runs()[0].Identity == 5);
	CHECK(ended.Runs()[1].Debug == kept[0].Debug);

	for (uint64_t run = 0; run < 10; run++)
		ended.Keep("world " + std::to_string(run), 10 + run, seen("a.luau", 1));
	REQUIRE(ended.Runs().size() == studio::EndedRuns::MAXIMUM_RUNS);
	CHECK(ended.Runs()[0].World == "world 9");
}

TEST_CASE("breakpoints group by script, in order and by part of a path", "[studio][debugger]") {
	Debugger debugger;
	REQUIRE(debugger.Add("server/Zombie.luau", 9));
	REQUIRE(debugger.Add("client/hud.luau", 4));
	REQUIRE(debugger.Add("server/Zombie.luau", 2));
	Breakpoint span;
	span.Source = "server/Zombie.luau";
	span.Line = 2;
	span.EndLine = 7;
	REQUIRE(debugger.Add(span));

	const auto all = studio::GroupBreakpoints(debugger.Breakpoints(), "");
	REQUIRE(all.size() == 2);
	CHECK(all[0].Source == "client/hud.luau");
	REQUIRE(all[1].Points.size() == 3);
	CHECK_FALSE(all[1].Points[0]->IsSpan());
	CHECK(all[1].Points[1]->EndLine == 7);
	CHECK(all[1].Points[2]->Line == 9);

	const auto some = studio::GroupBreakpoints(debugger.Breakpoints(), "zomb");
	REQUIRE(some.size() == 1);
	CHECK(some[0].Source == "server/Zombie.luau");
	CHECK(studio::GroupBreakpoints(debugger.Breakpoints(), "spider").empty());
}

TEST_CASE("a narrow cell rounds a long fraction and nothing else", "[studio][debugger]") {
	using engine::script::DebugValueKind;
	const auto shown = [](DebugValueKind kind, const char *text, double number = 0.0) {
		engine::script::DebugLocal value;
		value.Kind = kind;
		value.Value = text;
		value.Number = number;
		return studio::ShortValue(value);
	};
	CHECK(shown(DebugValueKind::Number, "13.599999999999998", 13.599999999999998) == "13.6");
	CHECK(shown(DebugValueKind::Number, "8.000039173797186", 8.000039173797186) == "8.00003917");
	CHECK(shown(DebugValueKind::Number, "0.25", 0.25) == "0.25");
	// An identity or a time in whole numbers keeps every digit.
	CHECK(shown(DebugValueKind::Number, "9007199254740991", 9007199254740991.0) == "9007199254740991");
	CHECK(shown(DebugValueKind::Number, "1766470000.123456", 1766470000.123456) == "1766470000.123456");
	CHECK(shown(DebugValueKind::String, "version 1.23456789", 0.0) == "version 1.23456789");
}

TEST_CASE("a flame graph fills its width by inclusive cost", "[studio][debugger]") {
	using engine::script::FlameTree;
	FlameTree tree;
	CHECK(studio::LayoutFlame(tree, studio::FlameValue::Time).empty());

	const uint32_t root = tree.Child(UINT32_MAX, 1);
	const uint32_t left = tree.Child(root, 2);
	const uint32_t right = tree.Child(root, 3);
	const uint32_t leaf = tree.Child(right, 4);
	const uint32_t speck = tree.Child(leaf, 5);
	const uint32_t under = tree.Child(speck, 6);
	tree.Nodes[root].SelfNanoseconds = 10000;
	tree.Nodes[left].SelfNanoseconds = 30000;
	tree.Nodes[right].SelfNanoseconds = 20000;
	tree.Nodes[leaf].SelfNanoseconds = 39999;
	tree.Nodes[under].SelfNanoseconds = 1;
	tree.Nodes[leaf].SelfAllocatedBytes = 64;

	const std::vector<studio::FlameBar> bars = studio::LayoutFlame(tree, studio::FlameValue::Time);
	// The speck is too narrow to draw, and so is what it holds.
	REQUIRE(bars.size() == 4);
	const auto near = [](float have, float want) { return have > want - 0.0001f && have < want + 0.0001f; };
	CHECK(bars[0].Node == root);
	CHECK(near(bars[0].Width, 1.0f));
	CHECK(bars[1].Node == left);
	CHECK(bars[1].Depth == 1);
	CHECK(near(bars[1].Left, 0.0f));
	CHECK(near(bars[1].Width, 0.3f));
	CHECK(near(bars[2].Left, 0.3f));
	CHECK(near(bars[2].Width, 0.6f));
	CHECK(bars[3].Node == leaf);
	CHECK(bars[3].Depth == 2);
	CHECK(near(bars[3].Left, 0.3f));
	CHECK(near(bars[3].Width, 0.4f));

	// By memory only the path to the allocation has any width.
	const std::vector<studio::FlameBar> memory = studio::LayoutFlame(tree, studio::FlameValue::Allocated);
	REQUIRE(memory.size() == 3);
	for (const studio::FlameBar &bar : memory)
		CHECK(near(bar.Width, 1.0f));
	CHECK(memory.back().Node == leaf);
}
