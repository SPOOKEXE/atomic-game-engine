// The hand-tracking demo, fed with the recording that ships beside the tracker.
//
// The scene is `VirtualHands.luau` as it ships and the lines are what `hand_tracker.py`
// sends, read by the reader the device bridge uses. No Python, camera or socket is
// needed, and a second run needs no lines either: it plays what the first committed.

#include <engine/core/Paths.hpp>
#include <engine/ecs/Attributes.hpp>
#include <engine/ecs/Scheduler.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/examples/Scene.hpp>
#include <engine/parallel/Jobs.hpp>
#include <engine/scene/Part.hpp>
#include <engine/scene/Services.hpp>
#include <engine/scene/devices/VirtualDeviceTrace.hpp>
#include <engine/scene/devices/VirtualDevices.hpp>
#include <engine/script/DeviceFeed.hpp>
#include <engine/script/Runtime.hpp>
#include <engine/testing/SourceRoot.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_test_macros.hpp>

#include <client/Scene.hpp>
#include <filesystem>
#include <fstream>
#include <memory>
#include <string>
#include <string_view>
#include <utility>
#include <variant>
#include <vector>

TEST_SUITE_ID("client.e2e.virtualhands")
TEST_TIER("e2e")
TEST_DEPENDS("engine.script.devicefeed")
TEST_DEPENDS("engine.scripthost.virtualdevices")
TEST_DEPENDS("client.scene.tick")

using engine::core::Name;
using engine::ecs::AttributeValue;
using engine::ecs::Entity;
using engine::ecs::NULL_ENTITY;
using engine::ecs::Store;
using engine::scene::VirtualDeviceRefusal;
using engine::scene::VirtualDeviceStatus;

namespace {
	constexpr double TICKS_A_SECOND = 60.0;

	struct HandAssets {
		std::filesystem::path Previous = engine::core::Paths::Assets();
		HandAssets() {
			engine::core::Paths::SetAssetsOverride(engine::core::Paths::Base().parent_path() / "assets");
		}
		~HandAssets() {
			engine::core::Paths::SetAssetsOverride(Previous);
		}
		HandAssets(const HandAssets &) = delete;
		HandAssets &operator=(const HandAssets &) = delete;
	};

	struct Workers {
		Workers() {
			engine::parallel::Jobs::Start(2);
		}
		~Workers() {
			engine::parallel::Jobs::Stop();
		}
	};

	// One line of the recording and the tick it is due on.
	struct Due {
		uint64_t Tick = 0;
		engine::script::DeviceFeedSample Sample;
	};

	// A recorded line is a message without its type, so it goes through the same reader.
	std::vector<Due> Recording() {
		std::ifstream file(engine::testing::SourceRoot() / "scripts/devices/fixtures/two_hands.jsonl");
		REQUIRE(file);
		std::vector<Due> out;
		for (std::string line; std::getline(file, line);) {
			engine::script::DeviceFeedLine read;
			std::string reason;
			INFO(reason);
			REQUIRE(
				engine::script::ReadDeviceFeedLine("{\"type\":\"sample\"," + line.substr(1), read, reason)
			);
			auto sample = std::move(std::get<engine::script::DeviceFeedSample>(read));
			sample.Sequence = out.size() + 1;
			const auto tick = static_cast<uint64_t>(sample.Timestamp.value_or(0.0) * TICKS_A_SECOND + 0.5);
			out.push_back({tick, std::move(sample)});
		}
		return out;
	}

	struct Stage {
		Store World{"virtual-hands"};
		engine::ecs::Scheduler Systems;
		std::shared_ptr<engine::script::Runtime> Scripts;

		Stage() {
			REQUIRE(
				client::BuildScriptedWorld(
					World, Systems, engine::examples::ExamplePath("VirtualHands.luau"), 512, &Scripts
				)
			);
			REQUIRE(Scripts != nullptr);
			// The client's half makes the devices on its first ticks.
			for (int tick = 0; tick < 10 && Devices().Devices().size() < 2; tick++)
				Tick();
			INFO(Scripts->LastError());
			REQUIRE(Devices().Devices().size() == 2);
		}
		engine::scene::VirtualDeviceRegistry &Devices() {
			return engine::scene::EnsureVirtualDevices(World);
		}
		void Tick() {
			Systems.Tick(World, static_cast<float>(1.0 / TICKS_A_SECOND));
			World.FlushSignals();
		}
		Entity Hand(std::string_view side) {
			const Entity hand =
				World.FindFirstChild(engine::scene::WorkspaceOf(World), std::string(side) + "Hand");
			REQUIRE(hand != NULL_ENTITY);
			return hand;
		}
		double Pinches(std::string_view side) {
			AttributeValue value;
			REQUIRE(engine::ecs::GetAttribute(World, Hand(side), Name("Pinches"), value));
			return value.Double;
		}
		bool Shown(std::string_view side) {
			const Entity point = World.FindFirstChild(Hand(side), "Point9");
			REQUIRE(point != NULL_ENTITY);
			return World.Get<engine::scene::Visual>(point)->Transparency < 0.5f;
		}
	};
}

TEST_CASE(
	"recorded hands light their lamps, and again without the tracker", "[client][virtualdevices][e2e]"
) {
	const HandAssets assets;
	const Workers workers;
	const std::vector<Due> recording = Recording();
	REQUIRE(recording.size() == 240);

	engine::scene::VirtualDeviceTrace trace;
	{
		Stage stage;
		CHECK_FALSE(stage.Shown("Left"));
		engine::scene::VirtualDeviceRecorder recorder;
		recorder.Start(stage.Devices(), stage.World.Time().Tick);
		size_t next = 0;
		bool rightWasLost = false;
		for (uint64_t tick = 0; tick <= recording.back().Tick; tick++) {
			for (; next < recording.size() && recording[next].Tick == tick; next++)
				REQUIRE(
					engine::script::FeedDevice(stage.World, recording[next].Sample, "bridge-1") ==
					VirtualDeviceRefusal::None
				);
			stage.Tick();
			recorder.Follow(stage.Devices());
			CHECK(stage.Shown("Left"));
			// The right hand leaves the picture for a third of a second.
			rightWasLost |= tick > 0 && !stage.Shown("Right");
		}
		CHECK(next == recording.size());
		CHECK(rightWasLost);
		// They close every two seconds, the right one from the start and again at the end.
		CHECK(stage.Pinches("Left") == 2.0);
		CHECK(stage.Pinches("Right") == 3.0);

		// The tracker goes away, and its hands with it.
		CHECK(engine::script::EndDeviceFeed(stage.World, "bridge-1", {}, "SourceLost") == 2);
		stage.Tick();
		recorder.Follow(stage.Devices());
		CHECK_FALSE(stage.Shown("Left"));
		CHECK_FALSE(stage.Shown("Right"));
		CHECK(stage.Scripts->LastError().empty());
		trace = recorder.Finish(stage.World.Time().Tick);
		CHECK_FALSE(trace.Incomplete);
	}

	Stage again;
	engine::scene::PlayVirtualDeviceTrace(again.World, trace);
	while (engine::scene::PlayingDeviceTrace(again.World) != nullptr)
		again.Tick();
	CHECK(again.Pinches("Left") == 2.0);
	CHECK(again.Pinches("Right") == 3.0);
	CHECK_FALSE(again.Shown("Left"));
	for (const auto &device : again.Devices().Devices())
		CHECK(device.Status == VirtualDeviceStatus::Disconnected);
	CHECK(again.Scripts->LastError().empty());
}
