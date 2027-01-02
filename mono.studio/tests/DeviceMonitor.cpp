// The Virtual Devices panel: what it reads, and that a closed one reads nothing.

#include "DeviceMonitor.hpp"

#include "EditorState.hpp"
#include "PanelPicture.hpp"

#include <engine/ecs/Store.hpp>
#include <engine/scene/Registration.hpp>
#include <engine/script/DeviceFeed.hpp>
#include <engine/script/SourceCache.hpp>
#include <engine/testing/Suite.hpp>
#include <engine/world/Universe.hpp>

#include <catch2/catch_test_macros.hpp>

#include <memory>
#include <string>
#include <studio/Editor.hpp>
#include <vector>

TEST_SUITE_ID("studio.device_monitor")
TEST_DEPENDS("engine.scene.virtual-devices")

using engine::core::Name;
using engine::ecs::Entity;
using engine::ecs::Store;
using engine::scene::VirtualDeviceInput;
using engine::scene::VirtualDeviceValue;

namespace studio {
	struct DeviceMonitorProbe {
		static void Show(Editor &editor, engine::world::WorldId world, bool open) {
			editor.Active = world;
			editor.ShowVirtualDevices = open;
		}
		static void Draw(Editor &editor) {
			editor.DrawVirtualDevices();
		}
		static DeviceMonitor &Monitor(Editor &editor) {
			return editor.State->Devices;
		}
	};
}

namespace {
	// Two hands: the left has a sample and a refusal, the right has nothing yet.
	std::vector<Entity> TwoHands(Store &store) {
		engine::scene::VirtualDeviceRegistry &registry = engine::scene::EnsureVirtualDevices(store);
		engine::scene::VirtualDeviceSchema schema;
		schema.Fields.push_back(
			{.Name = "Pinch",
			 .Type = engine::scene::VirtualDeviceValueType::Scalar,
			 .Default = 0.0,
			 .Minimum = 0.0,
			 .Maximum = 1.0}
		);
		schema.Fields.push_back(
			{.Name = "Tip",
			 .Type = engine::scene::VirtualDeviceValueType::Vector3,
			 .Default = engine::core::Vector3{},
			 .Optional = true,
			 .Units = "m",
			 .Space = "camera"}
		);
		const engine::scene::VirtualDeviceOwner owner{.Runtime = 7};
		uint64_t definition = 0;
		REQUIRE(
			registry
				.Define(
					"Hand",
					engine::scene::VirtualDeviceMultiplicity::Multiple,
					std::move(schema),
					owner,
					false,
					definition
				)
				.Refusal == engine::scene::VirtualDeviceRefusal::None
		);
		std::vector<Entity> hands(2);
		const uint64_t tick = store.Time().Tick;
		(void)registry.CreateDevice(
			store, definition, {.Name = "Left", .ExternalSource = "left"}, owner, tick, hands[0]
		);
		(void)registry.CreateDevice(
			store, definition, {.Name = "Right", .LocalPlayer = 2}, owner, tick, hands[1]
		);
		REQUIRE(registry.Devices().size() == 2);
		const std::vector<VirtualDeviceInput> good{
			{"Pinch", VirtualDeviceValue(1.0)}, {"Tip", VirtualDeviceValue(engine::core::Vector3{1, 2, 3})}
		};
		REQUIRE(
			registry.Commit(hands[0], good, {}, 1, tick).Refusal == engine::scene::VirtualDeviceRefusal::None
		);
		const std::vector<VirtualDeviceInput> bad{{"Pinch", VirtualDeviceValue(4.0)}};
		REQUIRE(
			registry.Commit(hands[0], bad, {}, 2, tick).Refusal != engine::scene::VirtualDeviceRefusal::None
		);
		return hands;
	}
}

TEST_CASE("the device monitor lists devices, counters and the picked fields", "[studio][virtualdevices]") {
	engine::scene::RegisterSceneComponents();
	engine::script::RegisterScriptComponents();
	Store store("studio.device-monitor");
	studio::DeviceMonitor monitor;
	studio::ReadDeviceMonitor(store, monitor);
	CHECK(monitor.Devices.empty());

	const std::vector<Entity> hands = TwoHands(store);
	studio::ReadDeviceMonitor(store, monitor);
	REQUIRE(monitor.Devices.size() == 2);
	CHECK(monitor.Definitions == 1);
	const studio::DeviceRow &left = monitor.Devices[0];
	CHECK(left.Name == "Hand/Left");
	CHECK(left.Source == "left");
	CHECK(left.HasSample);
	CHECK(left.Counters.Accepted == 1);
	CHECK(monitor.Devices[1].Player == 2);
	CHECK_FALSE(monitor.Devices[1].HasSample);

	// The first is picked until somebody picks another.
	CHECK(monitor.Picked == hands[0]);
	REQUIRE(monitor.Fields.size() == 2);
	CHECK(monitor.Fields[0].Value == "1");
	CHECK(monitor.Fields[0].Allowed == "0 to 1");
	CHECK(monitor.Fields[0].AtLimit);
	CHECK(monitor.Fields[1].Value == "1, 2, 3");
	CHECK(monitor.Fields[1].About == "m, camera, optional");
	CHECK_FALSE(monitor.Fields[1].AtLimit);

	// A raw sample on its way is counted, and gone with its device.
	engine::script::DeviceFeedSample line;
	line.Source = "left";
	line.Data = engine::script::ScriptValue(engine::script::ValueTag::Map);
	REQUIRE(
		engine::script::FeedDevice(store, std::move(line), "camera") ==
		engine::scene::VirtualDeviceRefusal::None
	);
	studio::ReadDeviceMonitor(store, monitor);
	CHECK(monitor.Devices[0].Waiting == 1);
	engine::scene::EnsureVirtualDevices(store).Destroy(store, hands[0], "Destroyed", store.Time().Tick);
	studio::ReadDeviceMonitor(store, monitor);
	REQUIRE(monitor.Devices.size() == 1);
	CHECK(monitor.Picked == hands[1]);
}

TEST_CASE("a closed device monitor reads nothing", "[studio][virtualdevices]") {
	panelpicture::Context context({1200.0f, 320.0f});
	studio::Editor editor;
	editor.Universe = std::make_unique<engine::world::Universe>();
	engine::scene::RegisterSceneComponents();
	engine::script::RegisterScriptComponents();
	const auto world = editor.Universe->Create({.Name = Name("studio.device-monitor")});
	editor.Universe->Enter(world, [](Store &store) { (void)TwoHands(store); });
	const auto draw = [&] { studio::DeviceMonitorProbe::Draw(editor); };

	studio::DeviceMonitorProbe::Show(editor, world, false);
	panelpicture::Frame(draw);
	CHECK(studio::DeviceMonitorProbe::Monitor(editor).Devices.empty());

	studio::DeviceMonitorProbe::Show(editor, world, true);
	for (int settle = 0; settle < 3; settle++)
		panelpicture::Frame(draw);
	studio::DeviceMonitor &monitor = studio::DeviceMonitorProbe::Monitor(editor);
	REQUIRE(monitor.Devices.size() == 2);
	panelpicture::SavePanelPicture("virtual-devices");

	// A click on the second row lists that device's fields.
	const Entity second = monitor.Devices[1].Handle;
	const ImGuiTable *table = panelpicture::TableOf(12);
	REQUIRE(table != nullptr);
	panelpicture::Click(draw, panelpicture::CellOf(*table, 0, 0));
	panelpicture::Frame(draw);
	CHECK(monitor.Picked == second);
}
