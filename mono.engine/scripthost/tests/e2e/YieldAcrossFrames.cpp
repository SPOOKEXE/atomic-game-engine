// A script yields across frames and each part of it resumes on the tick it
// asked for, never on the wall clock.
//
// Along the way: `task.spawn` running now, `task.defer` at the end of the beat,
// a `task.delay` cancelled before it fires, a loop that waits one tick per
// step, a wait of three ticks' worth of seconds, a sub-tick wait rounding up,
// `tick()` and `time()` counting the world's ticks, and the bare Roblox globals
// refusing and naming their replacements. Luau yields a coroutine and
// JavaScript awaits a promise; both resume at a point the barrier picked.

#include "ScriptWorld.hpp"

#include <engine/ecs/Store.hpp>
#include <engine/scene/Components.hpp>
#include <engine/scene/Part.hpp>
#include <engine/script/Runtime.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_floating_point.hpp>

#include <string>

TEST_SUITE_ID("engine.scripthost.e2e.yieldacrossframes")
TEST_TIER("e2e")
TEST_DEPENDS("engine.scripthost.scripting")

using engine::ecs::Entity;
using engine::ecs::Store;
using engine::script::Language;
using namespace engine::scripthost::e2e;

namespace {
	struct Scenario {
		Language Which;
		const char *Walk;
		const char *Clock;
	};

	// The walker's X records `task.spawn`, Y `task.defer`, and Z one per tick
	// the stepping loop resumed. `delay` would set X to -100 if the cancel
	// failed. The top-level wait renames the walker when it resumes.
	const Scenario LUAU{
		Language::Luau,
		R"(
			local part = Instance.new('Part', workspace)
			part.Name = 'Walker'

			task.spawn(function() part.Position = Vector3.new(1, 0, 0) end)
			assert(part.Position.X == 1, 'task.spawn did not run immediately')

			task.defer(function() part.Position = part.Position + Vector3.new(0, 1, 0) end)
			assert(part.Position.Y == 0, 'task.defer ran immediately')

			local doomed = task.delay(0, function() part.Position = Vector3.new(-100, 0, 0) end)
			assert(task.cancel(doomed), 'cancel found nothing to cancel')

			task.spawn(function()
				for _ = 1, 2 do
					task.wait(0)
					part.Position = part.Position + Vector3.new(0, 0, 1)
				end
				-- Half a tick rounds up to the next one, never down to now.
				task.wait(0.5 / 60)
				note('half-tick')
			end)

			-- A top-level chunk may yield, and its load still succeeds.
			task.wait(3 / 60)
			part.Name = 'Arrived'
		)",
		"note('tick' .. tick()) assert(time() > 0 and elapsedTime() == time(), 'time did not advance')",
	};

	const Scenario JAVASCRIPT{
		Language::JavaScript,
		R"(
			const part = Instance.new('Part', workspace);
			part.Name = 'Walker';

			task.spawn(() => { part.Position = Vector3.new(1, 0, 0); });
			if (part.Position.X !== 1) throw new Error('task.spawn did not run immediately');

			task.defer(() => { part.Position = part.Position.add(Vector3.new(0, 1, 0)); });
			if (part.Position.Y !== 0) throw new Error('task.defer ran immediately');

			const doomed = task.delay(0, () => { part.Position = Vector3.new(-100, 0, 0); });
			if (!task.cancel(doomed)) throw new Error('cancel found nothing to cancel');

			task.spawn(async () => {
				for (let step = 0; step < 2; step++) {
					await task.wait(0);
					part.Position = part.Position.add(Vector3.new(0, 0, 1));
				}
				await task.wait(0.5 / 60);
				note('half-tick');
			});

			task.spawn(async () => {
				await task.wait(3 / 60);
				part.Name = 'Arrived';
			});
		)",
		"note('tick' + tick()); if (!(time() > 0 && elapsedTime() === time())) throw new Error('time did not "
		"advance');",
	};
}

TEST_CASE("a script yields across frames and resumes on the ticks it asked for", "[scripting][e2e]") {
	for (const Scenario &scenario : {LUAU, JAVASCRIPT}) {
		INFO((scenario.Which == Language::Luau ? "luau" : "javascript"));
		engine::scene::EnsureClassTree();
		Store store("yield_across_frames");
		const auto runtime = engine::script::MakeRuntime(store, scenario.Which);

		MustRunNoted(*runtime, scenario.Which, scenario.Walk);
		const Entity walker = store.FindFirstChild(engine::scene::WorkspaceOf(store), "Walker");
		REQUIRE(walker != engine::ecs::NULL_ENTITY);
		const auto at = [&] { return store.Get<engine::scene::Transform>(walker)->Frame.Position; };
		const auto named = [&](const char *name) {
			return store.InstanceNameOf(walker) == engine::core::Name(name);
		};

		// Positions here are sums of whole studs, exact in float; the margin
		// only absorbs representation, not drift.
		constexpr double EXACT = 1e-6;

		// Nothing waited has run yet: `task.wait(0)` is the next tick, never this one.
		CHECK_THAT(at().X, Catch::Matchers::WithinAbs(1.0, EXACT));
		CHECK_THAT(at().Y, Catch::Matchers::WithinAbs(0.0, EXACT));
		CHECK_THAT(at().Z, Catch::Matchers::WithinAbs(0.0, EXACT));
		CHECK(named("Walker"));

		// Tick 1: the deferred call ran at the end of the beat, the stepping
		// loop took its first step, and the cancelled delay never fired.
		Beat(store, *runtime);
		CHECK_THAT(at().X, Catch::Matchers::WithinAbs(1.0, EXACT));
		CHECK_THAT(at().Y, Catch::Matchers::WithinAbs(1.0, EXACT));
		CHECK_THAT(at().Z, Catch::Matchers::WithinAbs(1.0, EXACT));
		CHECK(named("Walker"));

		// Tick 2: the second step. Three ticks' worth of seconds is not up.
		Beat(store, *runtime);
		CHECK_THAT(at().Z, Catch::Matchers::WithinAbs(2.0, EXACT));
		CHECK(Heard(store, "half-tick") == 0);
		CHECK(named("Walker"));

		// Tick 3: the half-tick wait rounded up to this tick, and the
		// three-tick wait is over.
		Beat(store, *runtime);
		CHECK(Heard(store, "half-tick") == 1);
		CHECK(named("Arrived"));
		CHECK_THAT(at().Z, Catch::Matchers::WithinAbs(2.0, EXACT));
		CHECK_THAT(at().X, Catch::Matchers::WithinAbs(1.0, EXACT));

		// The clock a script reads is the world's tick count.
		MustRunNoted(*runtime, scenario.Which, scenario.Clock);
		CHECK(Heard(store, "tick3") == 1);
		CHECK(runtime->LastError().empty());
	}

	// The bare Roblox globals have different semantics here, so each refuses
	// and names its replacement rather than running.
	Store store("yield_refusals");
	const auto runtime = engine::script::MakeRuntime(store, Language::Luau);
	CHECK_FALSE(runtime->Run("wait(1)"));
	CHECK(runtime->LastError().find("task.wait") != std::string::npos);
	CHECK_FALSE(runtime->Run("spawn(function() end)"));
	CHECK(runtime->LastError().find("task.spawn") != std::string::npos);
	CHECK_FALSE(runtime->Run("delay(1, function() end)"));
	CHECK(runtime->LastError().find("task.delay") != std::string::npos);
}
