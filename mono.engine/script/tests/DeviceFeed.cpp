// What a program outside the engine may say to feed a virtual device, and what the
// world does with it. No socket: `control`'s suite has one.

#include <engine/ecs/Store.hpp>
#include <engine/scene/Part.hpp>
#include <engine/scene/Registration.hpp>
#include <engine/scene/devices/VirtualDevices.hpp>
#include <engine/script/DeviceFeed.hpp>
#include <engine/script/SourceCache.hpp>
#include <engine/script/VirtualDeviceService.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_test_macros.hpp>

#include <string>
#include <string_view>

TEST_SUITE_ID("engine.script.devicefeed")
TEST_DEPENDS("engine.scene.virtual-devices")

using namespace engine;
using namespace engine::script;
using scene::VirtualDeviceRefusal;
using scene::VirtualDeviceStatus;

namespace {
	template <class Message> Message Read(std::string_view text) {
		DeviceFeedLine line;
		std::string reason;
		INFO(text << " " << reason);
		const bool read = ReadDeviceFeedLine(text, line, reason);
		INFO(reason);
		REQUIRE(read);
		REQUIRE(std::holds_alternative<Message>(line));
		return std::get<Message>(std::move(line));
	}

	std::string Refused(std::string_view text) {
		DeviceFeedLine line;
		std::string reason;
		INFO(text);
		CHECK_FALSE(ReadDeviceFeedLine(text, line, reason));
		CHECK_FALSE(reason.empty());
		return reason;
	}

	constexpr scene::VirtualDeviceOwner OWNER{7, {}};

	ecs::Entity Make(ecs::Store &store, uint64_t definition, std::string name, std::string source) {
		scene::VirtualDeviceOptions options;
		options.Name = std::move(name);
		options.ExternalSource = std::move(source);
		ecs::Entity device;
		REQUIRE(
			scene::EnsureVirtualDevices(store).CreateDevice(
				store, definition, options, OWNER, store.Time().Tick, device
			)
		);
		return device;
	}
}

TEST_CASE("a producer's lines are read whole or refused", "[virtualdevices]") {
	const auto hello = Read<DeviceFeedHello>(
		R"({"type":"hello","version":1,"token":"0123456789abcdef","name":"hand tracker"})"
	);
	CHECK(hello.Token == "0123456789abcdef");
	CHECK(hello.Name == "hand tracker");

	const auto sample = Read<DeviceFeedSample>(
		R"( {"data":{"tracked":true,"points":[[0.5,-1,2]]},"time":1.25,"source":"hand.left","sequence":9007199254740991,"type":"sample"} )"
	);
	CHECK(sample.Source == "hand.left");
	CHECK(sample.Sequence == 9007199254740991ull);
	CHECK(sample.Timestamp == 1.25);
	CHECK(sample.Data.Tag == ValueTag::Map);
	const auto bare = Read<DeviceFeedSample>(R"({"type":"sample","source":"a","data":false})");
	CHECK_FALSE(bare.Sequence.has_value());
	CHECK_FALSE(bare.Timestamp.has_value());
	CHECK(bare.Data.Tag == ValueTag::False);
	CHECK(Read<DeviceFeedEnd>(R"({"type":"end","source":"hand.left"})").Source == "hand.left");

	for (const std::string_view text : {
			 "",
			 "nonsense",
			 "[]",
			 "1",
			 "{}",
			 R"({"type":7})",
			 R"({"type":"welcome"})",
			 R"({"type":"end","source":"a"} {})",
			 // A hello that is another version's, or has no token.
			 R"({"type":"hello","version":2,"token":"0123456789abcdef","name":"a"})",
			 R"({"type":"hello","version":1,"name":"a"})",
			 R"({"type":"hello","version":1,"token":"","name":"a"})",
			 R"({"type":"hello","version":1,"token":5,"name":"a"})",
			 R"({"type":"hello","version":1,"token":"0123456789abcdef"})",
			 // Names that are no names.
			 R"({"type":"sample","data":1})",
			 R"({"type":"sample","source":"","data":1})",
			 R"({"type":"sample","source":"a/b","data":1})",
			 R"({"type":"sample","source":"a\u0007","data":1})",
			 R"({"type":"sample","source":["a"],"data":1})",
			 // Numbers that order nothing.
			 R"({"type":"sample","source":"a","sequence":-1,"data":1})",
			 R"({"type":"sample","source":"a","sequence":1.5,"data":1})",
			 R"({"type":"sample","source":"a","sequence":9007199254740992,"data":1})",
			 R"({"type":"sample","source":"a","sequence":"1","data":1})",
			 R"({"type":"sample","source":"a","time":"now","data":1})",
			 R"({"type":"sample","source":"a","time":1e999,"data":1})",
			 // Nothing sent, something more sent, and one name twice.
			 R"({"type":"sample","source":"a"})",
			 R"({"type":"sample","source":"a","data":null})",
			 R"({"type":"sample","source":"a","data":1,"sequnce":4})",
			 R"({"type":"end","source":"a","data":1})",
		 })
		(void)Refused(text);

	const std::string longest(scene::MAX_VIRTUAL_DEVICE_NAME_BYTES, 'n');
	CHECK(Read<DeviceFeedEnd>(R"({"type":"end","source":")" + longest + "\"}").Source == longest);
	(void)Refused(R"({"type":"end","source":")" + longest + "n\"}");
	const std::string token(MAX_DEVICE_FEED_TOKEN + 1, 't');
	(void)Refused(R"({"type":"hello","version":1,"name":"a","token":")" + token + "\"}");
	// The limit is on the line, whatever is in it.
	std::string wide = R"({"type":"sample","source":"a","data":")";
	wide += std::string(MAX_DEVICE_FEED_LINE - wide.size() - 2, 'x') + "\"}";
	REQUIRE(wide.size() == MAX_DEVICE_FEED_LINE);
	(void)Read<DeviceFeedSample>(wide);
	CHECK(Refused(wide + " ").find("65536") != std::string::npos);
	// Deep enough to run a reader out of stack, if it had no limit of its own.
	(void)Refused(
		R"({"type":"sample","source":"a","data":)" + std::string(30000, '[') + std::string(30000, ']') + "}"
	);
}

TEST_CASE("a source feeds the one device made for it", "[virtualdevices]") {
	scene::EnsureClassTree();
	scene::RegisterSceneComponents();
	RegisterScriptComponents();
	ecs::Store store("device-feed");
	auto &registry = scene::EnsureVirtualDevices(store);
	scene::VirtualDeviceSchema schema;
	schema.Fields.emplace_back().Name = "On";
	uint64_t hand = 0;
	REQUIRE(registry.Define(
		"Hand", scene::VirtualDeviceMultiplicity::Multiple, std::move(schema), OWNER, false, hand
	));
	const auto send = [&](std::string source, uint64_t sequence, std::string_view session) {
		DeviceFeedSample sample;
		sample.Source = std::move(source);
		sample.Sequence = sequence;
		sample.Timestamp = 0.5;
		sample.Data = ScriptValue(ValueTag::Map);
		return FeedDevice(store, std::move(sample), session);
	};
	CHECK(send("hand.left", 1, "bridge-1") == VirtualDeviceRefusal::NotFound);

	const ecs::Entity left = Make(store, hand, "Left", "hand.left");
	const ecs::Entity plain = Make(store, hand, "Plain", "");
	scene::VirtualDeviceOptions second;
	second.Name = "Other";
	second.ExternalSource = "hand.left";
	ecs::Entity refused;
	CHECK(
		registry.CreateDevice(store, hand, second, OWNER, 0, refused).Refusal ==
		VirtualDeviceRefusal::AlreadyExists
	);

	CHECK(send("hand.left", 1, "bridge-1") == VirtualDeviceRefusal::None);
	CHECK(send("hand.right", 1, "bridge-1") == VirtualDeviceRefusal::NotFound);
	CHECK(send("", 1, "bridge-1") == VirtualDeviceRefusal::NotFound);
	auto &ingress = *store.ResourceMutable<VirtualDeviceIngress>();
	CHECK(ingress.WaitsFor(left, "bridge-1"));
	CHECK_FALSE(ingress.WaitsFor(left, "bridge-2"));
	CHECK_FALSE(ingress.WaitsFor(plain, "bridge-1"));
	// The rest of the way is the one a script's samples go.
	for (uint64_t more = 2; more <= MAX_PENDING_DEVICE_SAMPLES; more++)
		CHECK(send("hand.left", more, "bridge-1") == VirtualDeviceRefusal::None);
	CHECK(send("hand.left", 99, "bridge-1") == VirtualDeviceRefusal::QueueFull);
	const auto taken = ingress.Take(OWNER.Runtime);
	REQUIRE(taken.size() == MAX_PENDING_DEVICE_SAMPLES);
	CHECK(taken[1].Source.Sequence == 2);
	CHECK(taken[1].Source.Session == "bridge-1");
	CHECK(taken[1].Source.Timestamp == 0.5);
	CHECK(taken[1].Metadata.Entries.size() == 4);

	// An end reaches what the session fed and nothing else.
	REQUIRE(registry.Admit(left, taken[0].Source, 1));
	const scene::VirtualDeviceInput on{"On", true};
	REQUIRE(registry.Commit(left, {&on, 1}, taken[0].Source, 1, 1));
	CHECK(EndDeviceFeed(store, "bridge-2", {}, "SourceLost") == 0);
	CHECK(EndDeviceFeed(store, "bridge-1", "hand.right", "SourceEnded") == 0);
	CHECK(registry.Find(left)->Status == VirtualDeviceStatus::Connected);
	CHECK(send("hand.left", 200, "bridge-1") == VirtualDeviceRefusal::None);
	CHECK(EndDeviceFeed(store, "bridge-1", "hand.left", "SourceEnded") == 1);
	CHECK(registry.Find(left)->Status == VirtualDeviceStatus::Disconnected);
	CHECK(registry.Find(left)->StatusReason == "SourceEnded");
	CHECK(ingress.Size() == 0);
	CHECK(EndDeviceFeed(store, "bridge-1", {}, "SourceLost") == 0);
	CHECK(registry.Find(plain)->Status == VirtualDeviceStatus::Created);
}
