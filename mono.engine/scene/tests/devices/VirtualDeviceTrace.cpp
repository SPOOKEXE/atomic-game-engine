// Recording what virtual devices committed, the bytes it is kept in, and playing it to
// another world. `engine.scripthost.virtualdevices` plays one to scripts.

#include <engine/ecs/Store.hpp>
#include <engine/scene/Registration.hpp>
#include <engine/scene/devices/VirtualDeviceTrace.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_test_macros.hpp>

#include <limits>
#include <span>
#include <string>

TEST_SUITE_ID("engine.scene.virtual-device-trace")
TEST_DEPENDS("engine.scene.virtual-devices")

using namespace engine;
using namespace engine::scene;

namespace {
	constexpr VirtualDeviceOwner OWNER{1, {}};

	VirtualDeviceField Field(std::string name, VirtualDeviceValue value) {
		VirtualDeviceField field;
		field.Name = std::move(name);
		field.Type = TypeOf(value);
		field.Default = std::move(value);
		field.Optional = true;
		return field;
	}

	struct World {
		ecs::Store Store;
		uint64_t Hand = 0;

		explicit World(const char *name)
			: Store([name] {
				  RegisterSceneComponents();
				  RegisterSceneClasses();
				  return ecs::Store(name);
			  }()) {
			VirtualDeviceSchema schema;
			schema.Fields = {
				Field("On", false),
				Field("Force", 0.0),
				Field("Tip", core::Vector3{}),
				Field("Wrist", VirtualPose{}),
				Field("Pad", core::Vector2{}),
			};
			REQUIRE(
				Devices().Define(
					"Hand", VirtualDeviceMultiplicity::Multiple, std::move(schema), OWNER, false, Hand
				)
			);
		}
		VirtualDeviceRegistry &Devices() {
			return EnsureVirtualDevices(Store);
		}
		ecs::Entity Make(std::string name, uint32_t player = 1) {
			VirtualDeviceOptions options;
			options.Name = std::move(name);
			options.LocalPlayer = player;
			options.StaleAfterTicks = 4;
			ecs::Entity made;
			REQUIRE(Devices().CreateDevice(Store, Hand, std::move(options), OWNER, 0, made));
			return made;
		}
		void Send(ecs::Entity device, std::vector<VirtualDeviceInput> values, uint64_t tick) {
			VirtualDeviceSource source;
			source.Session = "one";
			source.Sequence = tick;
			source.Timestamp = static_cast<double>(tick) / 60.0;
			REQUIRE(Devices().Admit(device, source, tick));
			REQUIRE(Devices().Commit(device, values, source, tick * 10, tick));
		}
	};

	VirtualPose Pose() {
		VirtualPose pose;
		pose.Frame = core::CFrame({1.0f, 2.0f, 3.0f}, glm::quat(0.0f, 0.0f, 1.0f, 0.0f));
		pose.OrientationValid = true;
		return pose;
	}
}

TEST_CASE("a trace plays the same values on the same ticks", "[virtualdevices]") {
	World lived("trace-lived");
	const ecs::Entity left = lived.Make("Left");
	const ecs::Entity right = lived.Make("Right", 8);
	// It was connected before the recording began.
	lived.Send(right, {{"Force", 0.25}}, 98);

	VirtualDeviceRecorder recorder;
	CHECK_FALSE(recorder.Recording());
	recorder.Start(lived.Devices(), 100);
	lived.Send(left, {{"On", true}, {"Force", 1.0 / 3.0}, {"Wrist", Pose()}}, 100);
	lived.Send(left, {{"Tip", core::Vector3{1, 2, 3}}, {"Pad", core::Vector2{0.5f, -1.0f}}}, 101);
	recorder.Follow(lived.Devices());
	// An error is not part of what a device did, and its end is the game's own act.
	lived.Devices().Fail(left, VirtualDeviceRefusal::OutOfRange, "nothing", 102);
	lived.Devices().Expire(OWNER.Runtime, 103);
	lived.Send(left, {{"On", true}}, 104);
	CHECK(lived.Devices().Cancel(left, VirtualDeviceStatus::Disconnected, std::string(1000, 'r'), 105));
	recorder.Follow(lived.Devices());
	lived.Devices().Destroy(lived.Store, right, "Destroyed", 106);
	recorder.Follow(lived.Devices());
	const VirtualDeviceTrace trace = recorder.Finish(110);
	CHECK_FALSE(recorder.Recording());
	CHECK_FALSE(trace.Incomplete);
	CHECK(trace.Ticks == 10);
	CHECK(trace.Devices.size() == 2);
	REQUIRE(trace.Entries.size() == 6);
	CHECK(trace.Entries[0].Tick == 0);
	CHECK(trace.Entries[3].Status == VirtualDeviceStatus::Stale);

	const std::vector<std::byte> bytes = EncodeVirtualDeviceTrace(trace);
	const auto read = DecodeVirtualDeviceTrace(bytes);
	REQUIRE(read.has_value());
	CHECK(*read == trace);
	CHECK(EncodeVirtualDeviceTrace(*read) == bytes);

	World played("trace-played");
	const ecs::Entity again = played.Make("Left");
	const ecs::Entity silent = played.Make("Right", 8);
	VirtualDevicePlayback playback(*read, 500);
	CHECK_FALSE(playback.Step(played.Devices(), OWNER.Runtime, 499));
	// Another runtime's pump takes nothing of this one's.
	CHECK_FALSE(playback.Step(played.Devices(), 99, 500));
	CHECK(playback.Step(played.Devices(), OWNER.Runtime, 500));
	CHECK(playback.Step(played.Devices(), OWNER.Runtime, 500));
	CHECK_FALSE(playback.Step(played.Devices(), OWNER.Runtime, 500));
	const VirtualDevice *device = played.Devices().Find(again);
	const size_t wrist = device->Schema->IndexOf("Wrist");
	CHECK(std::get<VirtualPose>(device->Current->Values[wrist]) == Pose());
	CHECK(device->Current->Admission == 1000);
	CHECK(device->Current->Source.Session == "one");
	CHECK(device->Current->Source.Sequence == 100);
	CHECK(playback.Step(played.Devices(), OWNER.Runtime, 501));
	CHECK(playback.Step(played.Devices(), OWNER.Runtime, 503));
	// Only the right one had been silent for too long.
	CHECK(played.Devices().Find(silent)->Status == VirtualDeviceStatus::Stale);
	CHECK(played.Devices().Find(silent)->StatusReason == "TimedOut");
	CHECK(played.Devices().Find(again)->Status == VirtualDeviceStatus::Connected);
	while (playback.Step(played.Devices(), OWNER.Runtime, 509)) {}
	CHECK_FALSE(playback.Finished(510));
	CHECK(playback.Finished(511));
	CHECK(playback.Played() == 6);
	CHECK(playback.Skipped() == 0);
	CHECK(played.Devices().Find(again)->Status == VirtualDeviceStatus::Disconnected);

	// A world without the devices, or with another shape under the name, plays nothing.
	World other("trace-other");
	uint64_t otherHand = 0;
	REQUIRE(other.Devices().Undefine(other.Hand, OWNER));
	VirtualDeviceSchema schema;
	schema.Fields = {Field("On", false)};
	REQUIRE(other.Devices().Define(
		"Hand", VirtualDeviceMultiplicity::Multiple, std::move(schema), OWNER, false, otherHand
	));
	other.Hand = otherHand;
	(void)other.Make("Left");
	VirtualDevicePlayback nothing(*read, 0);
	CHECK_FALSE(nothing.Step(other.Devices(), OWNER.Runtime, 10));
	CHECK(nothing.Skipped() == 6);
	CHECK(nothing.Finished(11));
}

TEST_CASE("a trace that is damaged or too large is refused", "[virtualdevices]") {
	VirtualDeviceTrace trace;
	trace.Devices.push_back({"Hand", "Left", 1, 1, {{"On", VirtualDeviceValueType::Boolean}}});
	VirtualDeviceTraceEntry entry;
	entry.Values = {true};
	trace.Entries.push_back(entry);
	const std::vector<std::byte> good = EncodeVirtualDeviceTrace(trace);
	REQUIRE(DecodeVirtualDeviceTrace(good).has_value());
	for (size_t cut = 0; cut < good.size(); cut++)
		CHECK_FALSE(DecodeVirtualDeviceTrace(std::span(good).first(cut)).has_value());
	std::vector<std::byte> more = good;
	more.push_back(std::byte{0});
	CHECK_FALSE(DecodeVirtualDeviceTrace(more).has_value());

	const auto refused = [&](const auto &change) {
		VirtualDeviceTrace bad = trace;
		change(bad);
		return !DecodeVirtualDeviceTrace(EncodeVirtualDeviceTrace(bad)).has_value();
	};
	CHECK(refused([](auto &bad) { bad.Devices[0].Name = "a/b"; }));
	CHECK(refused([](auto &bad) { bad.Devices[0].LocalPlayer = 9; }));
	CHECK(refused([](auto &bad) { bad.Devices[0].Fields.clear(); }));
	CHECK(refused([](auto &bad) { bad.Devices[0].Fields[0].second = VirtualDeviceValueType::Count; }));
	CHECK(refused([](auto &bad) { bad.Entries[0].Device = 1; }));
	CHECK(refused([](auto &bad) { bad.Entries[0].Tick = 1; }));
	CHECK(refused([](auto &bad) { bad.Entries[0].Status = VirtualDeviceStatus::Destroyed; }));
	CHECK(refused([](auto &bad) {
		bad.Entries[0].Source.Timestamp = std::numeric_limits<double>::quiet_NaN();
	}));
	CHECK(refused([](auto &bad) {
		bad.Devices[0].Fields[0].second = VirtualDeviceValueType::Scalar;
		bad.Entries[0].Values = {std::numeric_limits<double>::infinity()};
	}));
	CHECK(refused([](auto &bad) {
		bad.Ticks = 5;
		bad.Entries.push_back(bad.Entries[0]);
		bad.Entries[0].Tick = 5;
	}));
	// A count that the bytes behind it cannot hold sizes nothing.
	std::vector<std::byte> lying = EncodeVirtualDeviceTrace({});
	for (size_t byte = lying.size() - 4; byte < lying.size(); byte++)
		lying[byte] = std::byte{0xff};
	CHECK_FALSE(DecodeVirtualDeviceTrace(lying).has_value());
}
