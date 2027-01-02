// Measures what a breakpoint costs a running script: none, one in another
// script, one that measures and one that captures.
//
// Every row runs the same loop from a Heartbeat connection, so compiling is not
// in the numbers. A turn makes one call and one small table.

#include <engine/ecs/Store.hpp>
#include <engine/scene/Part.hpp>
#include <engine/script/Debugger.hpp>
#include <engine/script/Instances.hpp>
#include <engine/script/Runtime.hpp>
#include <engine/script/SourceCache.hpp>
#include <engine/scripthost/Runtime.hpp>
#include <engine/testing/Bench.hpp>

#include <memory>
#include <string>

TEST_SUITE_ID("engine.scripthost.bench.breakpoints")

using engine::ecs::Store;
using engine::script::BreakAction;
using engine::script::Breakpoint;
using engine::script::Language;
using engine::script::MakeRuntime;
using engine::script::Runtime;
using engine::testing::Consume;

namespace {
	// Below `Debugger::MAXIMUM_CAPTURES_PER_BEAT`, so every turn is captured.
	constexpr size_t TURNS = 4000;

	// Line 7 is the first of the loop's body and line 5 runs once a beat.
	constexpr const char *PROGRAM = R"(local RunService = game:GetService("RunService")
local function add(a, b) return a + b end
RunService.Heartbeat:Connect(function()
	local total = 0
	local kept = nil
	for i = 1, 4000 do
		local step = i * 2
		total = add(total, step)
		kept = { total }
	end
end)
)";

	struct RuntimeFixture {
		Store World{"bench.breakpoints"};
		std::unique_ptr<Runtime> Vm;

		explicit RuntimeFixture(const Breakpoint *point) {
			engine::scene::EnsureClassTree();
			engine::script::RegisterScriptComponents();
			World.SetResource(engine::script::SourceCache{});
			Vm = MakeRuntime(World, Language::Luau);
			if (point != nullptr) Vm->Debug().Add(*point);
			Vm->Run(PROGRAM, "loop.luau");
		}

		bool Beat() {
			return Vm->Heartbeat(1.0f / 60.0f);
		}
	};

	Breakpoint At(std::string source, int line, BreakAction action) {
		Breakpoint point;
		point.Source = std::move(source);
		point.Line = line;
		point.Action = action;
		return point;
	}
}

BENCH_PER_ITEM("a loop turn with no breakpoint", TURNS) {
	static RuntimeFixture fixture(nullptr);
	Consume(fixture.Beat());
}

BENCH_PER_ITEM("a loop turn with a breakpoint in another script", TURNS) {
	static const Breakpoint point = At("other.luau", 7, BreakAction::Capture | BreakAction::Profile);
	static RuntimeFixture fixture(&point);
	Consume(fixture.Beat());
}

BENCH_PER_ITEM("a loop turn inside one measured iteration", TURNS) {
	static const Breakpoint point = At("loop.luau", 5, BreakAction::Profile);
	static RuntimeFixture fixture(&point);
	Consume(fixture.Beat());
}

BENCH_PER_ITEM("a loop turn that is a measured iteration", TURNS) {
	static const Breakpoint point = At("loop.luau", 7, BreakAction::Profile);
	static RuntimeFixture fixture(&point);
	Consume(fixture.Beat());
}

BENCH_PER_ITEM("a loop turn that is captured", TURNS) {
	static const Breakpoint point = At("loop.luau", 7, BreakAction::Capture);
	static RuntimeFixture fixture(&point);
	Consume(fixture.Beat());
}
