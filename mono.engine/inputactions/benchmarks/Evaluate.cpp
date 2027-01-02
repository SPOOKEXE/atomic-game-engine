// What named actions add to a tick and to a frame.
//
// The quiet rows are the ones that matter: a player who holds nothing, or holds
// one key, is what almost every tick sees. The large map is one a person would
// not write, to show how the cost grows with the number of actions.

#include <engine/inputactions/InputActions.hpp>
#include <engine/testing/Bench.hpp>

#include <cmath>
#include <cstddef>
#include <cstdio>
#include <cstdlib>
#include <span>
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

	// Frames at one rate, 60 ticks a second, and one timed press or release somewhere
	// inside each frame.
	struct WaitRun {
		InputActions Actions;
		DeviceRegistry Devices;
		double Rate;
		double Now = 0.0;
		double Due = 0.0;
		uint64_t Frames = 0;

		static constexpr uint64_t EPOCH = 1'000'000'000;

		explicit WaitRun(double rate) : Rate(rate) {
			Actions.SetTracing(true);
			Feed({});
		}

		void Feed(std::span<const PhysicalEvent> events) {
			HostInput host;
			host.Sources[0] = {&Devices, events};
			host.Nanoseconds = EPOCH + static_cast<uint64_t>(Now * 1e9);
			host.PresentSeconds = Now - (Frames == 0 ? 0.0 : 1.0 / Rate);
			Actions.Feed(host);
		}

		// Runs frames until one of them has run a tick.
		void Tick() {
			static const ControlId SPACE = FindControl("keyboard/space");
			while (true) {
				const double began = Now;
				Now = static_cast<double>(++Frames) / Rate;
				PhysicalEvent event;
				event.Device = Devices.At(KEYBOARD_DEVICE).Handle;
				event.Control = SPACE;
				event.Kind = Frames % 2 != 0 ? PhysicalEventKind::Press : PhysicalEventKind::Release;
				event.Value = ActionValue::Of(Frames % 2 != 0);
				// Spread evenly over the frame, without a random source.
				const double part = std::fmod(static_cast<double>(Frames) * 0.6180339887498949, 1.0);
				event.Nanoseconds = EPOCH + static_cast<uint64_t>((began + part * (Now - began)) * 1e9);
				Feed({&event, 1});
				bool ran = false;
				for (; Due + TICK_SECONDS <= Now + 1e-9; ran = true) {
					Due += TICK_SECONDS;
					Actions.AdvanceTick(Due);
				}
				if (ran) return;
			}
		}

		void Print() {
			for (size_t tick = 0; tick < 2'000; tick++)
				Tick();
			const TracedWaits waits = Actions.TraceWaits();
			const auto line = [this](const char *name, const WaitSpread &spread) {
				std::printf(
					"# input wait %s at %.0f Hz over %zu events: p50 %.2f ms, p95 %.2f ms, p99 %.2f ms, "
					"worst %.2f ms\n",
					name,
					Rate,
					spread.Events,
					spread.P50 * 1e3,
					spread.P95 * 1e3,
					spread.P99 * 1e3,
					spread.Worst * 1e3
				);
			};
			line("to its tick", waits.ToTick);
			line("to the tick's end", waits.ToTickEnd);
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

// The waits are a matter of when frames and ticks fall and not of this machine, so they
// are printed once and not timed.
BENCH("InputActions · tick, traced, an event each frame at 144 Hz", TICKS) {
	static WaitRun run(144.0);
	static const bool printed = [] {
		for (const double rate : {30.0, 60.0, 144.0})
			WaitRun(rate).Print();
		return true;
	}();
	Consume(printed);
	for (size_t tick = 0; tick < TICKS; tick++)
		run.Tick();
	Consume(run.Actions.TraceWritten());
}

// A closed trace costs nothing, and an open one is summed up once a drawn frame.
BENCH("InputActions · percentiles of a full trace", 1'000) {
	static WaitRun run(144.0);
	static const bool filled = [] {
		for (size_t tick = 0; tick < 1'000; tick++)
			run.Tick();
		return true;
	}();
	Consume(filled);
	for (size_t read = 0; read < 1'000; read++)
		Consume(run.Actions.TraceWaits().ToTick.P95);
}

BENCH("ParseMap and commit · 1,000 actions", 1) {
	static const std::string source = LargeMap();
	Player player(source);
	Consume(player.Actions.MapRevision());
}
