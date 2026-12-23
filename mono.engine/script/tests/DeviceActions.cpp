// Virtual devices as controls of named actions: what an action reads when a device
// is pressed, lost, taken away, or belongs to another player.

#include <engine/ecs/Scheduler.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/inputactions/World.hpp>
#include <engine/scene/Part.hpp>
#include <engine/scene/Registration.hpp>
#include <engine/scene/devices/VirtualDevices.hpp>
#include <engine/script/DeviceActions.hpp>
#include <engine/script/SourceCache.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_test_macros.hpp>

#include <string>
#include <string_view>
#include <vector>

TEST_SUITE_ID("engine.script.deviceactions")
TEST_DEPENDS("engine.inputactions.world")
TEST_DEPENDS("engine.scene.virtual-devices")

using namespace engine;
using inputactions::ActionReading;
using inputactions::ActionValue;
using scene::VirtualDeviceInput;
using scene::VirtualDeviceStatus;
using scene::VirtualPose;

namespace {
	constexpr scene::VirtualDeviceOwner OWNER{7, {}};

	struct World {
		ecs::Store Store{"device-actions"};
		ecs::Scheduler Systems;
		uint64_t Read = 0;
		uint64_t Admission = 0;

		explicit World(std::string_view actions) {
			scene::EnsureClassTree();
			scene::RegisterSceneComponents();
			script::RegisterScriptComponents();
			inputactions::RegisterInputActionClasses();
			// The order they are installed in does not decide the order they run in.
			inputactions::InstallInputActions(Store, Systems);
			script::InstallDeviceActions(Systems);
			script::InstallDeviceActions(Systems);
			std::vector<inputactions::MapIssue> issues;
			auto map = inputactions::ParseMap(
				R"({"version": 1, "name": "Test", "actions": [)" + std::string(actions) + "]}", issues
			);
			REQUIRE(map.has_value());
			REQUIRE(Actions().SetLayer("test", 0, std::move(*map), issues));
			Tick();
			(void)Heard();
		}
		inputactions::InputActions &Actions() {
			return *inputactions::ActionsOf(Store);
		}
		scene::VirtualDeviceRegistry &Devices() {
			return scene::EnsureVirtualDevices(Store);
		}
		void Tick() {
			Systems.Tick(Store, 1.0f / 60.0f);
		}
		ActionReading Of(std::string_view action, uint8_t slot = 0) {
			return Actions().Read(slot, core::Name(action));
		}
		std::string Heard() {
			std::string heard;
			const auto &ring = Actions().Transitions();
			for (; Read < ring.Written; Read++) {
				const auto &row = ring.At(Read);
				if (row.Kind == inputactions::TransitionKind::Changed) continue;
				if (!heard.empty()) heard += ' ';
				heard += std::string(row.Action.Text()) + std::to_string(row.Slot) + ":" +
						 std::string(Describe(row.Kind));
			}
			return heard;
		}
		uint64_t Define(std::string_view name, std::vector<scene::VirtualDeviceField> fields) {
			uint64_t serial = 0;
			scene::VirtualDeviceSchema schema;
			schema.Fields = std::move(fields);
			REQUIRE(
				Devices().Define(
					name, scene::VirtualDeviceMultiplicity::Multiple, std::move(schema), OWNER, false, serial
				)
			);
			return serial;
		}
		ecs::Entity Make(uint64_t definition, std::string name, uint32_t player = 1, bool server = false) {
			scene::VirtualDeviceOptions options;
			options.Name = std::move(name);
			options.LocalPlayer = player;
			options.ServerLocal = server;
			options.StaleAfterTicks = 10;
			ecs::Entity device;
			REQUIRE(Devices().CreateDevice(Store, definition, options, OWNER, Store.Time().Tick, device));
			return device;
		}
		void Send(ecs::Entity device, std::vector<VirtualDeviceInput> values) {
			REQUIRE(Devices().Admit(device, {}, Store.Time().Tick));
			const auto sent = Devices().Commit(device, values, {}, ++Admission, Store.Time().Tick);
			INFO(sent.Detail);
			REQUIRE(sent);
		}
	};

	scene::VirtualDeviceField Field(std::string name, scene::VirtualDeviceValueType type) {
		scene::VirtualDeviceField field;
		field.Name = std::move(name);
		field.Type = type;
		field.Default = scene::EmptyVirtualDeviceValue(type);
		field.Optional = true;
		return field;
	}

	constexpr std::string_view HAND = R"(
		{"name": "Grab", "bindings": ["virtual/Hand/Left/Pinched"]},
		{"name": "Point", "type": "Pose", "bindings": ["virtual/Hand/Left/Wrist"]},
		{"name": "Squeeze", "type": "Scalar", "bindings": ["virtual/Hand/Left/Force"]})";

	std::vector<scene::VirtualDeviceField> HandFields() {
		using Kind = scene::VirtualDeviceValueType;
		return {Field("Pinched", Kind::Boolean), Field("Wrist", Kind::Pose), Field("Force", Kind::Scalar)};
	}
}

TEST_CASE("a player's number is their slot plus one", "[virtualdevices]") {
	CHECK(script::ActionSlotOf(1) == 0);
	CHECK(script::ActionSlotOf(8) == 7);
	CHECK(script::ActionSlotOf(0) == inputactions::NO_SLOT);
	CHECK(script::ActionSlotOf(9) == inputactions::NO_SLOT);
	CHECK(script::ActionSlotOf(256) == inputactions::NO_SLOT);
}

TEST_CASE("an action follows a virtual device and lets go of it once", "[virtualdevices]") {
	World world(HAND);
	const uint64_t hand = world.Define("Hand", HandFields());
	const ecs::Entity left = world.Make(hand, "Left");
	VirtualPose wrist;
	wrist.Frame.Position = {1.0f, 2.0f, 3.0f};
	wrist.PositionValid = wrist.OrientationValid = true;

	// Pressed and let go between two ticks is still a press.
	world.Send(left, {{"Pinched", true}, {"Force", 0.25}});
	world.Send(left, {{"Pinched", false}, {"Force", 0.75}});
	world.Tick();
	CHECK(world.Of("Grab").Performed == 1);
	CHECK(world.Of("Squeeze").Value.AsScalar() == 0.75f);
	world.Tick();
	CHECK_FALSE(world.Of("Grab").Value.AsBoolean());
	(void)world.Heard();

	// The pose is lost while the device goes on: its action ends once and nothing else
	// does, however often the loss is sent.
	world.Send(left, {{"Pinched", true}, {"Wrist", wrist}, {"Force", 0.75}});
	world.Tick();
	CHECK(world.Of("Point").Value.Frame.Position.Y == 2.0f);
	CHECK(world.Heard() == "Grab0:Started Grab0:Performed Point0:Started Point0:Performed");
	wrist.PositionValid = wrist.OrientationValid = false;
	for (int again = 0; again < 3; again++) {
		world.Send(left, {{"Pinched", true}, {"Wrist", wrist}, {"Force", 0.75}});
		world.Tick();
		CHECK(world.Heard() == (again == 0 ? "Point0:Cancelled" : ""));
	}
	CHECK_FALSE(world.Of("Point").Value.PositionValid);
	CHECK(world.Of("Grab").Value.AsBoolean());

	// Silent: stale, then disconnected and destroyed. One end reaches the action.
	CHECK(world.Devices().Cancel(left, VirtualDeviceStatus::Stale, "TimedOut", 1));
	world.Tick();
	CHECK(world.Heard() == "Grab0:Cancelled Squeeze0:Cancelled");
	CHECK(world.Of("Squeeze").Value.AsScalar() == 0.0f);
	CHECK(world.Devices().Cancel(left, VirtualDeviceStatus::Disconnected, "Gone", 1));
	world.Tick();
	world.Tick();
	CHECK(world.Heard().empty());

	// Back with the same values, which are news to the action.
	world.Send(left, {{"Pinched", true}, {"Force", 0.75}});
	world.Tick();
	CHECK(world.Heard() == "Grab0:Started Grab0:Performed Squeeze0:Started Squeeze0:Performed");
	// Cancelled and back within one tick is a cancel and a press.
	CHECK(world.Devices().Cancel(left, VirtualDeviceStatus::Disconnected, "Gone", 1));
	world.Send(left, {{"Pinched", true}});
	world.Tick();
	CHECK(world.Heard() == "Grab0:Cancelled Squeeze0:Cancelled Grab0:Started Grab0:Performed");
	CHECK(world.Devices().Destroy(world.Store, left, "Destroyed", 1));
	world.Tick();
	CHECK(world.Heard() == "Grab0:Cancelled");

	// A device of the same name is another device under the same path.
	const ecs::Entity again = world.Make(hand, "Left");
	world.Send(again, {{"Pinched", true}});
	world.Tick();
	CHECK(world.Heard() == "Grab0:Started Grab0:Performed");
	// Its runtime ends without a word.
	world.Devices().ReleaseRuntime(world.Store, OWNER.Runtime, 1);
	world.Tick();
	CHECK(world.Heard() == "Grab0:Cancelled");
}

TEST_CASE("each player's device drives that player alone", "[virtualdevices]") {
	World world(HAND);
	const uint64_t hand = world.Define("Hand", HandFields());
	// One path, two players, and the second is not here yet.
	const ecs::Entity first = world.Make(hand, "Left", 1);
	const ecs::Entity last = world.Make(hand, "Left", 8);
	const ecs::Entity hidden = world.Make(hand, "Server", 1, true);
	world.Send(first, {{"Force", 0.5}});
	world.Send(last, {{"Force", 1.0}});
	world.Send(hidden, {{"Force", 1.0}});
	world.Tick();
	CHECK(world.Of("Squeeze").Value.AsScalar() == 0.5f);

	REQUIRE(world.Actions().ActivateSlot(7));
	world.Tick();
	world.Send(last, {{"Force", 0.0}});
	world.Tick();
	world.Send(last, {{"Force", 0.875}});
	world.Tick();
	CHECK(world.Of("Squeeze", 0).Value.AsScalar() == 0.5f);
	CHECK(world.Of("Squeeze", 7).Value.AsScalar() == 0.875f);

	// They leave and come back.
	REQUIRE(world.Actions().DeactivateSlot(7));
	world.Tick();
	REQUIRE(world.Actions().ActivateSlot(7));
	world.Tick();
	world.Send(last, {{"Force", 0.0}});
	world.Tick();
	world.Send(last, {{"Force", 0.25}});
	world.Tick();
	CHECK(world.Of("Squeeze", 7).Value.AsScalar() == 0.25f);
	CHECK(world.Of("Squeeze", 0).Value.AsScalar() == 0.5f);
	// Nothing was published for the server's own.
	CHECK(world.Actions().Counters().Refused == 0);
	CHECK(world.Actions().Counters().Stale == 0);
}

TEST_CASE("a burst of samples costs the player no key", "[virtualdevices]") {
	World world(R"({"name": "Last", "type": "Scalar", "bindings": ["virtual/Wide/D19/F31"]})");
	std::vector<scene::VirtualDeviceField> fields;
	for (int field = 0; field < 32; field++)
		fields.push_back(Field("F" + std::to_string(field), scene::VirtualDeviceValueType::Scalar));
	const uint64_t wide = world.Define("Wide", fields);
	std::vector<ecs::Entity> devices;
	for (int device = 0; device < 20; device++)
		devices.push_back(world.Make(wide, "D" + std::to_string(device)));
	std::vector<std::string> names;
	for (int field = 0; field < 32; field++)
		names.push_back("F" + std::to_string(field));

	// 20 devices of 32 fields change every tick, more than one tick passes on.
	for (int tick = 1; tick <= 8; tick++) {
		for (const ecs::Entity device : devices) {
			std::vector<VirtualDeviceInput> values;
			for (const std::string &name : names)
				values.push_back({name, 0.125 * tick});
			world.Send(device, values);
		}
		world.Tick();
	}
	world.Tick();
	world.Tick();
	CHECK(world.Of("Last").Value.AsScalar() == 1.0f);
	CHECK(world.Actions().Counters().Overflows == 0);

	// So many transitions that some are gone before they were read: nothing stays held.
	for (int tick = 0; tick < 1100; tick++)
		world.Send(devices[0], {{"F0", 0.5}});
	world.Tick();
	world.Tick();
	CHECK(world.Of("Last").Value.AsScalar() == 1.0f);
	CHECK(world.Actions().Counters().Overflows == 0);
}

TEST_CASE("a world without actions has no device sources", "[virtualdevices]") {
	scene::EnsureClassTree();
	scene::RegisterSceneComponents();
	script::RegisterScriptComponents();
	ecs::Store store("device-actions-server");
	(void)scene::EnsureVirtualDevices(store);
	script::SyncDeviceActions(store);
	CHECK(inputactions::ActionsOf(store) == nullptr);
}
