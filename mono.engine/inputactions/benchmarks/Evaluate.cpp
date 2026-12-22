// What named actions add to a tick and to a frame.
//
// The quiet rows are the ones that matter: a player who holds nothing, or holds
// one key, is what almost every tick sees. The large map is one a person would
// not write, to show how the cost grows with the number of actions.

#include <engine/inputactions/InputActions.hpp>
#include <engine/testing/Bench.hpp>

#include <cstddef>
#include <cstdlib>
#include <string>
#include <utility>
#include <vector>

TEST_SUITE_ID("engine.inputactions.bench.evaluate")
TEST_DEPENDS("engine.inputactions.evaluate")

using namespace engine::inputactions;
using engine::scene::KeyCode;
using engine::testing::Consume;

namespace input_actions_bench {
	constexpr size_t TICKS = 100'000;
	constexpr size_t LARGE_TICKS = 1'000;
	constexpr double TICK_SECONDS = 1.0 / 60.0;

	std::string LargeMap() {
		std::string source =
			R"({"version": 1, "name": "Large", "contexts": [{"name": "Main", "active": true}],)";
		source += R"("actions": [)";
		for (int action = 0; action < 1000; action++) {
			if (action != 0) source += ',';
			source +=
				R"({"name": "A)" + std::to_string(action) + R"(", "contexts": ["Main"], "bindings": [")";
			source += "keyboard/" + std::string(1, static_cast<char>('a' + action % 26));
			source += R"(", "gamepad/button/south"]})";
		}
		return source + "]}";
	}

	// One player whose rows the timed bodies change by hand.
	struct Player {
		InputActions Actions;
		engine::scene::InputState Input;
		double Elapsed = 0.0;

		explicit Player(const std::string &map = {}) {
			if (!map.empty()) {
				std::vector<MapIssue> issues;
				auto parsed = ParseMap(map, issues);
				if (!parsed || !Actions.SetLayer("bench", 0, std::move(*parsed), issues)) std::abort();
			}
			Tick();
			Tick();
		}

		void Feed() {
			HostInput host;
			host.Input = &Input;
			host.RowMotion = true;
			host.PresentSeconds = Elapsed;
			Actions.Feed(host);
		}

		void Tick() {
			Elapsed += TICK_SECONDS;
			Actions.AdvanceTick(Elapsed);
		}
	};
}

using namespace input_actions_bench;

BENCH("InputActions · tick, nothing held", TICKS) {
	static Player player;
	for (size_t tick = 0; tick < TICKS; tick++) {
		player.Feed();
		player.Tick();
	}
	Consume(player.Actions.Counters().Passes);
}

BENCH("InputActions · tick, one key alternating", TICKS) {
	static Player player;
	for (size_t tick = 0; tick < TICKS; tick++) {
		player.Input.Down.Set(KeyCode::W, tick % 2 == 0);
		player.Feed();
		player.Tick();
	}
	Consume(player.Actions.Counters().Passes);
}

BENCH("InputActions · frame view, mouse moving", TICKS) {
	static Player player;
	for (size_t frame = 0; frame < TICKS; frame++) {
		player.Input.MouseDelta = {1.0f, 2.0f};
		player.Feed();
		player.Actions.AdvanceFrame();
		if (frame % 4 == 3) player.Tick();
	}
	Consume(player.Actions.Counters().Passes);
}

BENCH("InputActions · tick, 1,000 actions, one key alternating", LARGE_TICKS) {
	static Player player(LargeMap());
	for (size_t tick = 0; tick < LARGE_TICKS; tick++) {
		player.Input.Down.Set(KeyCode::W, tick % 2 == 0);
		player.Feed();
		player.Tick();
	}
	Consume(player.Actions.Counters().Passes);
}

BENCH("ParseMap and commit · 1,000 actions", 1) {
	static const std::string source = LargeMap();
	Player player(source);
	Consume(player.Actions.MapRevision());
}
