#include <engine/ecs/EnumTable.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/scene/Registration.hpp>
#include <engine/scene/devices/VirtualDevices.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_test_macros.hpp>

#include <limits>
#include <string>

TEST_SUITE_ID("engine.scene.virtual-devices")

using namespace engine;
using namespace engine::scene;

namespace {
	constexpr VirtualDeviceOwner LEFT_SCRIPT{1, ecs::Entity{101}};
	constexpr VirtualDeviceOwner RIGHT_SCRIPT{2, ecs::Entity{202}};

	VirtualDeviceField Field(std::string name, VirtualDeviceValue value) {
		VirtualDeviceField field;
		field.Name = std::move(name);
		field.Type = TypeOf(value);
		field.Default = std::move(value);
		return field;
	}

	VirtualDeviceSchema HandSchema() {
		VirtualDeviceSchema schema;
		schema.Fields = {
			Field("Tracked", false),
			Field("Pinch", 0.0),
			Field("IndexTip", core::Vector3{}),
			Field("Wrist", VirtualPose{}),
			Field("Pad", core::Vector2{}),
		};
		schema.Fields[1].Minimum = 0.0;
		schema.Fields[1].Maximum = 1.0;
		schema.Fields[3].Optional = true;
		schema.Fields[4].Optional = true;
		return schema;
	}

	std::vector<VirtualDeviceInput> HandSample(bool tracked, double pinch, float x) {
		return {
			{"Tracked", tracked},
			{"Pinch", pinch},
			{"IndexTip", core::Vector3{x, 0.0f, 0.0f}},
		};
	}

	// Components are named before any store asks for them.
	struct Registered {
		Registered() {
			RegisterSceneComponents();
			RegisterSceneClasses();
		}
	};

	struct Bench {
		Registered Names;
		ecs::Store Store{"devices"};
		VirtualDeviceRegistry &Registry = EnsureVirtualDevices(Store);
		uint64_t Hand = 0;
		uint64_t Cursor = 0;
		uint64_t Admission = 0;

		Bench() {
			REQUIRE(Registry.Define(
				"Hand", VirtualDeviceMultiplicity::Multiple, HandSchema(), LEFT_SCRIPT, false, Hand
			));
		}

		ecs::Entity Make(std::string name, const VirtualDeviceOwner &owner = LEFT_SCRIPT) {
			VirtualDeviceOptions options;
			options.Name = std::move(name);
			options.StaleAfterTicks = 5;
			ecs::Entity made;
			REQUIRE(Registry.CreateDevice(Store, Hand, std::move(options), owner, 0, made));
			return made;
		}

		VirtualDeviceRefusal Push(
			ecs::Entity device,
			const std::vector<VirtualDeviceInput> &values,
			uint64_t tick,
			VirtualDeviceSource source = {}
		) {
			if (const auto admitted = Registry.Admit(device, source, tick); !admitted)
				return admitted.Refusal;
			return Registry.Commit(device, values, source, ++Admission, tick).Refusal;
		}

		// Every transition since the last call, as short words.
		std::vector<std::string> Read() {
			std::vector<std::string> words;
			uint64_t missed = 0;
			while (const VirtualDeviceEvent *event = Registry.Next(Cursor, missed)) {
				Cursor = event->Index;
				std::string word = event->Kind == VirtualDeviceEventKind::Data	   ? "data"
								   : event->Kind == VirtualDeviceEventKind::Status ? "status"
																				   : "error";
				if (event->Before != event->After) word += ":" + std::string(Describe(event->After));
				if (!event->Reason.empty()) word += ":" + event->Reason;
				words.push_back(word);
			}
			CHECK(missed == 0);
			return words;
		}
	};
}

TEST_CASE("a schema holds 1 to 32 good fields in name order", "[scene][devices]") {
	VirtualDeviceSchema schema = HandSchema();
	REQUIRE(PrepareVirtualDeviceSchema(schema));
	std::vector<std::string> names;
	for (const auto &field : schema.Fields)
		names.push_back(field.Name);
	CHECK(names == std::vector<std::string>{"IndexTip", "Pad", "Pinch", "Tracked", "Wrist"});
	CHECK(schema.IndexOf("Pinch") == 2);
	CHECK(schema.IndexOf("Nothing") == 5);

	VirtualDeviceSchema wide;
	for (int index = 0; index < 32; index++)
		wide.Fields.push_back(Field("Field" + std::to_string(index), 0.0));
	CHECK(PrepareVirtualDeviceSchema(wide));
	wide.Fields.push_back(Field("OneMore", 0.0));
	CHECK(PrepareVirtualDeviceSchema(wide).Refusal == VirtualDeviceRefusal::InvalidSchema);

	const auto refusal = [](VirtualDeviceField field) {
		VirtualDeviceSchema one;
		one.Fields = {std::move(field)};
		return PrepareVirtualDeviceSchema(one).Refusal;
	};
	VirtualDeviceSchema none;
	CHECK(PrepareVirtualDeviceSchema(none).Refusal == VirtualDeviceRefusal::InvalidSchema);
	CHECK(refusal(Field("", 0.0)) == VirtualDeviceRefusal::InvalidName);
	CHECK(refusal(Field("a/b", 0.0)) == VirtualDeviceRefusal::InvalidName);
	CHECK(
		refusal(Field("Bad", std::numeric_limits<double>::quiet_NaN())) == VirtualDeviceRefusal::InvalidSchema
	);

	VirtualDeviceField wrong = Field("Wrong", 0.0);
	wrong.Type = VirtualDeviceValueType::Boolean;
	CHECK(refusal(wrong) == VirtualDeviceRefusal::InvalidSchema);
	VirtualDeviceField outside = Field("Outside", 0.0);
	outside.Minimum = 1.0;
	CHECK(refusal(outside) == VirtualDeviceRefusal::InvalidSchema);
	VirtualDeviceField flag = Field("Flag", false);
	flag.Maximum = 1.0;
	CHECK(refusal(flag) == VirtualDeviceRefusal::InvalidSchema);
	VirtualDeviceField crossed = Field("Crossed", 0.0);
	crossed.Minimum = 1.0;
	crossed.Maximum = -1.0;
	CHECK(refusal(crossed) == VirtualDeviceRefusal::InvalidSchema);

	VirtualDeviceSchema twice;
	twice.Fields = {Field("Same", 0.0), Field("Same", false)};
	CHECK(PrepareVirtualDeviceSchema(twice).Refusal == VirtualDeviceRefusal::InvalidSchema);
}

TEST_CASE("names are bounded UTF-8 with no control characters", "[scene][devices]") {
	CHECK(ValidVirtualDeviceName("Hand"));
	CHECK(ValidVirtualDeviceName("H\xC3\xA5nd \xE6\x89\x8B \xF0\x9F\x96\x90"));
	CHECK(ValidVirtualDeviceName(std::string(64, 'x')));
	CHECK_FALSE(ValidVirtualDeviceName(std::string(65, 'x')));
	CHECK_FALSE(ValidVirtualDeviceName(""));
	CHECK_FALSE(ValidVirtualDeviceName("two\nlines"));
	CHECK_FALSE(ValidVirtualDeviceName("del\x7F"));
	// U+0085 is a control character, and the rest are not UTF-8.
	CHECK_FALSE(ValidVirtualDeviceName("\xC2\x85"));
	CHECK_FALSE(ValidVirtualDeviceName("\xC0\xAF"));
	CHECK_FALSE(ValidVirtualDeviceName("\xE0\x80\xAF"));
	CHECK_FALSE(ValidVirtualDeviceName("\xED\xA0\x80"));
	CHECK_FALSE(ValidVirtualDeviceName("\xF5\x80\x80\x80"));
	CHECK_FALSE(ValidVirtualDeviceName("cut\xE6\x89"));
}

TEST_CASE("two scripts share one definition and one set of slots", "[scene][devices]") {
	Bench bench;
	auto &registry = bench.Registry;

	uint64_t again = 0;
	REQUIRE(
		registry.Define("Hand", VirtualDeviceMultiplicity::Multiple, HandSchema(), RIGHT_SCRIPT, false, again)
	);
	CHECK(again == bench.Hand);
	CHECK(registry.Definitions().size() == 1);

	VirtualDeviceSchema other = HandSchema();
	other.Fields.pop_back();
	CHECK(
		registry.Define("Hand", VirtualDeviceMultiplicity::Multiple, other, RIGHT_SCRIPT, false, again)
			.Refusal == VirtualDeviceRefusal::AlreadyExists
	);
	CHECK(
		registry
			.Define("Hand", VirtualDeviceMultiplicity::Singleton, HandSchema(), RIGHT_SCRIPT, false, again)
			.Refusal == VirtualDeviceRefusal::AlreadyExists
	);

	// A named instance is taken for both runtimes, and another player slot is another scope.
	const ecs::Entity left = bench.Make("Left");
	const ecs::Entity right = bench.Make("Right", RIGHT_SCRIPT);
	VirtualDeviceOptions options;
	options.Name = "Left";
	ecs::Entity made;
	CHECK(
		registry.CreateDevice(bench.Store, bench.Hand, options, RIGHT_SCRIPT, 0, made).Refusal ==
		VirtualDeviceRefusal::AlreadyExists
	);
	options.LocalPlayer = 2;
	CHECK(registry.CreateDevice(bench.Store, bench.Hand, options, RIGHT_SCRIPT, 0, made));
	options.Name.clear();
	CHECK(
		registry.CreateDevice(bench.Store, bench.Hand, options, LEFT_SCRIPT, 0, made).Refusal ==
		VirtualDeviceRefusal::InvalidName
	);

	// Creation order, not name order.
	REQUIRE(registry.Devices().size() == 3);
	CHECK(registry.Devices()[0].Handle == left);
	CHECK(registry.Devices()[1].Handle == right);
	CHECK(registry.Find("Hand", "Right", 1, false)->Handle == right);

	// A singleton keeps its slot while it is disconnected, and gives it up when destroyed.
	uint64_t pedal = 0;
	VirtualDeviceSchema one;
	one.Fields = {Field("Down", false)};
	REQUIRE(registry.Define("Pedal", VirtualDeviceMultiplicity::Singleton, one, LEFT_SCRIPT, false, pedal));
	ecs::Entity first;
	REQUIRE(registry.CreateDevice(bench.Store, pedal, {}, LEFT_SCRIPT, 0, first));
	CHECK(registry.Find(first)->Options.Name == "Pedal");
	CHECK(registry.Cancel(first, VirtualDeviceStatus::Disconnected, "Asked", 1));
	VirtualDeviceOptions named;
	named.Name = "Second";
	CHECK(
		registry.CreateDevice(bench.Store, pedal, named, RIGHT_SCRIPT, 1, made).Refusal ==
		VirtualDeviceRefusal::AlreadyExists
	);
	CHECK(registry.Undefine(pedal, LEFT_SCRIPT).Refusal == VirtualDeviceRefusal::InUse);
	CHECK(registry.Destroy(bench.Store, first, "Asked", 2));
	CHECK_FALSE(registry.Destroy(bench.Store, first, "Asked", 2));
	REQUIRE(registry.CreateDevice(bench.Store, pedal, named, RIGHT_SCRIPT, 2, made));

	// The old handle reaches nothing, and its names can still be told.
	CHECK(made != first);
	CHECK(registry.Find(first) == nullptr);
	CHECK(registry.FindRetired(first)->DefinitionName == "Pedal");
	CHECK(registry.Destroy(bench.Store, made, "Asked", 3));
	CHECK(registry.Undefine(pedal, RIGHT_SCRIPT).Refusal == VirtualDeviceRefusal::NotOwner);
	CHECK(registry.Undefine(pedal, LEFT_SCRIPT));
	CHECK(registry.FindDefinition("Pedal") == nullptr);
}

TEST_CASE("a schema is replaced only by its creator, upwards and unused", "[scene][devices]") {
	Bench bench;
	VirtualDeviceSchema next = HandSchema();
	next.Fields.push_back(Field("Grip", 0.0));
	next.Revision = 2;
	const auto define = [&](const VirtualDeviceOwner &owner) {
		uint64_t out = 0;
		return bench.Registry.Define("Hand", VirtualDeviceMultiplicity::Multiple, next, owner, false, out)
			.Refusal;
	};
	CHECK(define(RIGHT_SCRIPT) == VirtualDeviceRefusal::NotOwner);
	const ecs::Entity left = bench.Make("Left");
	CHECK(define(LEFT_SCRIPT) == VirtualDeviceRefusal::InUse);
	bench.Registry.Destroy(bench.Store, left, "Asked", 1);
	CHECK(define(LEFT_SCRIPT) == VirtualDeviceRefusal::None);
	CHECK(bench.Registry.FindDefinition("Hand")->Schema->Revision == 2);
	next.Revision = 1;
	next.Fields.pop_back();
	CHECK(define(LEFT_SCRIPT) == VirtualDeviceRefusal::AlreadyExists);
}

TEST_CASE("limits refuse and leave everybody else alone", "[scene][devices]") {
	Bench bench;
	uint64_t out = 0;
	for (int index = 1; index < 32; index++) {
		REQUIRE(bench.Registry.Define(
			"Other" + std::to_string(index),
			VirtualDeviceMultiplicity::Multiple,
			HandSchema(),
			LEFT_SCRIPT,
			false,
			out
		));
	}
	CHECK(
		bench.Registry
			.Define("TooMany", VirtualDeviceMultiplicity::Multiple, HandSchema(), LEFT_SCRIPT, false, out)
			.Refusal == VirtualDeviceRefusal::DefinitionLimit
	);

	for (int index = 0; index < 32; index++)
		bench.Make("Hand" + std::to_string(index));
	VirtualDeviceOptions options;
	options.Name = "TooMany";
	ecs::Entity made;
	CHECK(
		bench.Registry.CreateDevice(bench.Store, bench.Hand, options, RIGHT_SCRIPT, 0, made).Refusal ==
		VirtualDeviceRefusal::DeviceLimit
	);
	CHECK(bench.Registry.Devices().size() == 32);

	options.StaleAfterTicks = 0;
	CHECK(
		bench.Registry.CreateDevice(bench.Store, bench.Hand, options, RIGHT_SCRIPT, 0, made).Refusal ==
		VirtualDeviceRefusal::InvalidOptions
	);
	options.StaleAfterTicks = 1;
	options.LocalPlayer = 9;
	CHECK(
		bench.Registry.CreateDevice(bench.Store, bench.Hand, options, RIGHT_SCRIPT, 0, made).Refusal ==
		VirtualDeviceRefusal::InvalidOptions
	);
}

TEST_CASE("a sample commits whole or not at all", "[scene][devices]") {
	Bench bench;
	const ecs::Entity left = bench.Make("Left");
	const ecs::Entity right = bench.Make("Right");
	const auto value = [&](ecs::Entity device, std::string_view name) {
		const VirtualDevice *live = bench.Registry.Find(device);
		return live->Current->Values[live->Schema->IndexOf(name)];
	};

	CHECK(bench.Registry.Find(left)->Current->Cancelled);
	CHECK(std::get<double>(value(left, "Pinch")) == 0.0);

	CHECK(bench.Push(left, HandSample(true, 0.5, 1.0f), 1) == VirtualDeviceRefusal::None);
	CHECK(std::get<double>(value(left, "Pinch")) == 0.5);
	CHECK(std::get<double>(value(right, "Pinch")) == 0.0);
	CHECK(bench.Registry.Find(right)->Status == VirtualDeviceStatus::Created);
	const auto held = bench.Registry.Find(left)->Current;

	auto sample = HandSample(false, 0.9, 2.0f);
	const auto refused = [&](std::vector<VirtualDeviceInput> values) {
		const VirtualDeviceRefusal refusal = bench.Push(left, values, 2);
		CHECK(bench.Registry.Find(left)->Current == held);
		return refusal;
	};
	sample[1].Value = 1.5;
	CHECK(refused(sample) == VirtualDeviceRefusal::OutOfRange);
	sample[1].Value = std::numeric_limits<double>::infinity();
	CHECK(refused(sample) == VirtualDeviceRefusal::NotFinite);
	sample[1].Value = true;
	CHECK(refused(sample) == VirtualDeviceRefusal::WrongType);
	sample = HandSample(false, 0.9, std::numeric_limits<float>::quiet_NaN());
	CHECK(refused(sample) == VirtualDeviceRefusal::NotFinite);
	sample = HandSample(false, 0.9, 2.0f);
	sample.push_back({"Thumb", 1.0});
	CHECK(refused(sample) == VirtualDeviceRefusal::UnknownField);
	sample.pop_back();
	sample.pop_back();
	CHECK(refused(sample) == VirtualDeviceRefusal::MissingField);
	sample = HandSample(false, 0.9, 2.0f);
	VirtualPose crooked;
	crooked.Frame.QuaternionW = 3.0f;
	sample.push_back({"Wrist", crooked});
	CHECK(refused(sample) == VirtualDeviceRefusal::InvalidTransform);

	// An optional field that is left out goes back to its default.
	VirtualPose wrist;
	wrist.Frame.Position = {1.0f, 2.0f, 3.0f};
	wrist.PositionValid = true;
	sample = HandSample(true, 0.5, 1.0f);
	sample.push_back({"Wrist", wrist});
	CHECK(bench.Push(left, sample, 3) == VirtualDeviceRefusal::None);
	CHECK(std::get<VirtualPose>(value(left, "Wrist")) == wrist);
	sample.pop_back();
	CHECK(bench.Push(left, sample, 4) == VirtualDeviceRefusal::None);
	CHECK_FALSE(std::get<VirtualPose>(value(left, "Wrist")).PositionValid);

	// A reader's snapshot never moves.
	CHECK(std::get<double>(held->Values[bench.Registry.Find(left)->Schema->IndexOf("Pinch")]) == 0.5);
	CHECK(bench.Registry.Find(left)->Observed[2].Seen);
	CHECK(bench.Registry.Find(left)->Diagnostics.Accepted == 3);
}

TEST_CASE("a device connects, goes stale, recovers and ends in order", "[scene][devices]") {
	Bench bench;
	const ecs::Entity left = bench.Make("Left");

	// Nothing connected it yet, so waiting changes nothing.
	bench.Registry.Expire(LEFT_SCRIPT.Runtime, 100);
	CHECK(bench.Read().empty());

	bench.Push(left, HandSample(true, 0.5, 1.0f), 100);
	bench.Push(left, HandSample(true, 0.5, 1.0f), 101);
	CHECK(bench.Read() == std::vector<std::string>{"data:Connected:FirstData", "data"});

	// A refused sample does not keep it alive.
	CHECK(bench.Push(left, HandSample(true, 7.0, 1.0f), 105) == VirtualDeviceRefusal::OutOfRange);
	bench.Registry.Expire(RIGHT_SCRIPT.Runtime, 106);
	bench.Registry.Expire(LEFT_SCRIPT.Runtime, 105);
	CHECK(bench.Registry.Find(left)->Status == VirtualDeviceStatus::Connected);
	bench.Registry.Expire(LEFT_SCRIPT.Runtime, 106);
	bench.Registry.Expire(LEFT_SCRIPT.Runtime, 107);
	CHECK(bench.Read() == std::vector<std::string>{"status:Stale:TimedOut"});
	const VirtualDevice *live = bench.Registry.Find(left);
	CHECK(live->Current->Cancelled);
	CHECK(std::get<bool>(live->Current->Values[live->Schema->IndexOf("Tracked")]) == false);

	bench.Push(left, HandSample(true, 0.5, 1.0f), 110);
	CHECK(bench.Read() == std::vector<std::string>{"data:Connected:Recovered"});
	bench.Registry.Cancel(left, VirtualDeviceStatus::Disconnected, "FocusLost", 111);
	bench.Registry.Cancel(left, VirtualDeviceStatus::Disconnected, "FocusLost", 112);
	bench.Registry.Destroy(bench.Store, left, "Asked", 113);
	CHECK(
		bench.Read() == std::vector<std::string>{"status:Disconnected:FocusLost", "status:Destroyed:Asked"}
	);
	CHECK_FALSE(bench.Store.Alive(left));
	CHECK(bench.Push(left, HandSample(true, 0.5, 1.0f), 114) == VirtualDeviceRefusal::Destroyed);
}

TEST_CASE("source sequences and sessions keep old packets out", "[scene][devices]") {
	Bench bench;
	const ecs::Entity left = bench.Make("Left");
	const auto push = [&](std::string session, uint64_t sequence, uint64_t tick) {
		VirtualDeviceSource source;
		source.Session = std::move(session);
		source.Sequence = sequence;
		return bench.Push(left, HandSample(true, 0.5, 1.0f), tick, source);
	};
	CHECK(push("run-1", 5, 1) == VirtualDeviceRefusal::None);
	CHECK(push("run-1", 5, 1) == VirtualDeviceRefusal::DuplicateSequence);
	CHECK(push("run-1", 4, 1) == VirtualDeviceRefusal::DuplicateSequence);
	CHECK(push("run-1", 9, 1) == VirtualDeviceRefusal::None);
	bench.Read();

	CHECK(push("run-2", 1, 2) == VirtualDeviceRefusal::None);
	CHECK(
		bench.Read() ==
		std::vector<std::string>{"status:Disconnected:SessionLost", "data:Connected:Recovered"}
	);
	CHECK(push("run-1", 10, 3) == VirtualDeviceRefusal::OldSession);
	CHECK(bench.Registry.Find(left)->Diagnostics.Reordered == 3);

	// A named session still orders its packets after a silence. An unnamed one starts again.
	bench.Registry.Expire(LEFT_SCRIPT.Runtime, 50);
	CHECK(push("run-2", 1, 51) == VirtualDeviceRefusal::DuplicateSequence);
	CHECK(push("run-2", 2, 51) == VirtualDeviceRefusal::None);

	const ecs::Entity right = bench.Make("Right");
	VirtualDeviceSource source;
	source.Sequence = 40;
	CHECK(bench.Push(right, HandSample(true, 0.5, 1.0f), 60, source) == VirtualDeviceRefusal::None);
	bench.Registry.Expire(LEFT_SCRIPT.Runtime, 80);
	source.Sequence = 1;
	CHECK(bench.Push(right, HandSample(true, 0.5, 1.0f), 81, source) == VirtualDeviceRefusal::None);
}

TEST_CASE("a profile corrects values and works out gestures by the tick", "[scene][devices]") {
	Bench bench;
	VirtualDeviceFieldProfile tip;
	tip.Field = "IndexTip";
	tip.Scale = {2.0f, 1.0f, -1.0f};
	tip.Offset = {1.0f, 0.0f, 0.0f};
	tip.Transform = core::CFrame(core::Vector3{0.0f, 10.0f, 0.0f});
	VirtualDeviceFieldProfile pinch;
	pinch.Field = "Pinch";
	pinch.Deadzone = 0.1;
	VirtualDeviceFieldProfile tracked;
	tracked.Field = "Tracked";
	tracked.From = "Pinch";
	tracked.Press = 0.8;
	tracked.Release = 0.4;
	tracked.DebounceTicks = 3;

	VirtualDeviceOptions options;
	options.Name = "Left";
	options.Profile = {"Desk", {tip, pinch, tracked}};
	ecs::Entity left;
	REQUIRE(bench.Registry.CreateDevice(bench.Store, bench.Hand, options, LEFT_SCRIPT, 0, left));
	const auto at = [&](double strength, uint64_t tick) {
		// `Tracked` is worked out, so the sample leaves it out.
		REQUIRE(
			bench.Push(left, {{"Pinch", strength}, {"IndexTip", core::Vector3{3.0f, 4.0f, 5.0f}}}, tick) ==
			VirtualDeviceRefusal::None
		);
		return bench.Registry.Find(left)->Current;
	};
	const size_t tip3 = 0, pinch1 = 2, tracked1 = 3;
	const auto quiet = at(0.05, 1);
	CHECK(std::get<double>(quiet->Values[pinch1]) == 0.0);
	CHECK(std::get<core::Vector3>(quiet->Values[tip3]) == core::Vector3{7.0f, 14.0f, -5.0f});
	CHECK_FALSE(std::get<bool>(at(0.79, 2)->Values[tracked1]));
	CHECK(std::get<bool>(at(0.8, 3)->Values[tracked1]));
	CHECK(std::get<bool>(at(0.41, 4)->Values[tracked1]));
	// Below the release, but too soon after the press.
	CHECK(std::get<bool>(at(0.1, 5)->Values[tracked1]));
	CHECK_FALSE(std::get<bool>(at(0.1, 6)->Values[tracked1]));

	const auto refused = [&](VirtualDeviceFieldProfile entry) {
		return bench.Registry.SetProfile(left, {"Bad", {entry}}, LEFT_SCRIPT).Refusal;
	};
	VirtualDeviceFieldProfile bad;
	bad.Field = "Nothing";
	CHECK(refused(bad) == VirtualDeviceRefusal::UnknownField);
	bad.Field = "Pinch";
	bad.From = "Pinch";
	CHECK(refused(bad) == VirtualDeviceRefusal::InvalidOptions);
	bad.Field = "Tracked";
	bad.From = "IndexTip";
	CHECK(refused(bad) == VirtualDeviceRefusal::InvalidOptions);
	bad.From = "Pinch";
	bad.Release = 1.0;
	CHECK(refused(bad) == VirtualDeviceRefusal::InvalidOptions);
	CHECK(bench.Registry.SetProfile(left, {}, RIGHT_SCRIPT).Refusal == VirtualDeviceRefusal::NotOwner);
	CHECK(bench.Registry.SetProfile(left, {}, LEFT_SCRIPT));
}

TEST_CASE("a script or a runtime that ends takes its devices with it", "[scene][devices]") {
	Bench bench;
	uint64_t shared = 0;
	REQUIRE(bench.Registry.Define(
		"Hand", VirtualDeviceMultiplicity::Multiple, HandSchema(), RIGHT_SCRIPT, false, shared
	));
	const ecs::Entity left = bench.Make("Left");
	const ecs::Entity right = bench.Make("Right", RIGHT_SCRIPT);
	bench.Push(left, HandSample(true, 0.5, 1.0f), 1);
	bench.Read();

	std::vector<ecs::Entity> ended;
	bench.Registry.ReleaseScript(bench.Store, LEFT_SCRIPT, 2, ended);
	CHECK(ended == std::vector<ecs::Entity>{left});
	CHECK(bench.Read() == std::vector<std::string>{"status:Destroyed:OwnerStopped"});

	// The other script registered it too, so the definition is now that script's.
	REQUIRE(bench.Registry.FindDefinition("Hand") != nullptr);
	CHECK(bench.Registry.FindDefinition("Hand")->Owner == RIGHT_SCRIPT);
	bench.Registry.ReleaseRuntime(bench.Store, RIGHT_SCRIPT.Runtime, 3);
	CHECK(bench.Registry.Find(right) == nullptr);
	CHECK(bench.Registry.Definitions().empty());
}

TEST_CASE("a slow reader loses the oldest transitions and is told how many", "[scene][devices]") {
	Bench bench;
	const ecs::Entity left = bench.Make("Left");
	for (uint64_t tick = 1; tick <= MAX_VIRTUAL_DEVICE_EVENTS + 10; tick++)
		bench.Push(left, HandSample(true, 0.5, 1.0f), tick);
	uint64_t missed = 0;
	const VirtualDeviceEvent *event = bench.Registry.Next(0, missed);
	REQUIRE(event != nullptr);
	CHECK(missed == 10);
	CHECK(event->Index == 11);
	CHECK(bench.Registry.Next(bench.Registry.LastEvent(), missed) == nullptr);
}

TEST_CASE("the registry works in a replica and is not saved", "[scene][devices]") {
	Bench bench;
	bench.Store.SetAdoptOnly(true);
	const ecs::Entity left = bench.Make("Left");
	CHECK(bench.Store.Alive(left));
	CHECK(bench.Registry.Destroy(bench.Store, left, "Asked", 1));
	CHECK_FALSE(bench.Store.Alive(left));

	const auto has = [](const char *name, const char *member) {
		return ecs::EnumTable::Has(core::Name(name), core::Name(member));
	};
	CHECK(has("VirtualDeviceValueType", "Pose"));
	CHECK(has("VirtualDeviceDefinitions", "Singleton"));
	CHECK(has("VirtualDeviceStatus", "Stale"));
}
