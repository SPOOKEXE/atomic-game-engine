#include <engine/ecs/Classes.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/scene/Services.hpp>
#include <engine/script/Instances.hpp>
#include <engine/script/RemoteEvent.hpp>
#include <engine/script/Runtime.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_test_macros.hpp>

#include <random>
#include <span>
#include <string>

TEST_SUITE_ID("engine.script.remoteevent")

namespace {
	using namespace engine;

	// An authority's world with one player and one event clients can see.
	struct World {
		ecs::Store Store{"remote_event_bounds"};
		ecs::Entity Player;
		ecs::Entity Remote;

		World() {
			(void)script::ScriptClass();
			scene::InstallServices(Store);
			Player = scene::AddPlayer(Store, "viewer");
			Remote = Make("RemoteEvent", scene::WorkspaceOf(Store));
		}

		ecs::Entity Make(const char *klass, ecs::Entity parent) {
			const auto made = Store.CreateInstance(ecs::Classes::Find(core::Name(klass)), klass);
			REQUIRE(Store.SetParent(made, parent));
			return made;
		}

		// Calls ready for a runtime of this role.
		std::vector<script::RemoteEventArrival> Take(bool connected = true) {
			return script::TakeRemoteEvents(Store, script::HostRole::OfServer(), [&](ecs::Entity, bool) {
				return connected;
			});
		}
	};

	script::ScriptValue Text(std::string text) {
		script::ScriptValue arguments(script::ValueTag::Array);
		arguments.Items.emplace_back(script::ValueTag::String).Text = std::move(text);
		return arguments;
	}
}

TEST_CASE("a RemoteEvent message is refused past its limit or the wrong way", "[script][remote-event]") {
	World world;
	std::vector<std::byte> message;
	auto large = Text(std::string(script::REMOTE_EVENT_MAXIMUM_REQUEST_BYTES, 'x'));
	CHECK_FALSE(script::EncodeRemoteEvent(world.Remote, true, large, message));
	CHECK(message.empty());

	// A push may be larger than a request, so it must not pass for one.
	REQUIRE(script::EncodeRemoteEvent(world.Remote, false, large, message));
	CHECK_FALSE(script::AcceptRemoteEvent(world.Store, message, world.Player));
	CHECK(script::AcceptRemoteEvent(world.Store, message));

	auto small = Text("x");
	REQUIRE(script::EncodeRemoteEvent(world.Remote, true, small, message));
	CHECK_FALSE(script::AcceptRemoteEvent(world.Store, message));
	CHECK(script::AcceptRemoteEvent(world.Store, message, world.Player));
	message.resize(message.size() - 1);
	REQUIRE(script::AcceptRemoteEvent(world.Store, message, world.Player));
	// The push, then the whole request. The cut one decodes to nothing.
	CHECK(world.Take().size() == 2);

	const auto hidden = world.Make("RemoteEvent", world.Store.FindFirstRoot("ServerStorage"));
	REQUIRE(script::EncodeRemoteEvent(hidden, true, small, message));
	CHECK_FALSE(script::AcceptRemoteEvent(world.Store, message, world.Player));
}

TEST_CASE("a RemoteEvent argument names only instances both ends hold", "[script][remote-event]") {
	World world;
	const auto shown = world.Make("Part", scene::WorkspaceOf(world.Store));
	const auto hidden = world.Make("Part", world.Store.FindFirstRoot("ServerStorage"));
	script::ScriptValue arguments(script::ValueTag::Array);
	for (const auto instance : {shown, hidden, ecs::Entity(shown.Id + 9999)})
		arguments.Items.emplace_back(script::ValueTag::Instance).Instance = instance;
	std::vector<std::byte> message;
	REQUIRE(script::EncodeRemoteEvent(world.Remote, true, arguments, message));
	REQUIRE(script::AcceptRemoteEvent(world.Store, message, world.Player));
	const auto calls = world.Take();
	REQUIRE(calls.size() == 1);
	REQUIRE(calls[0].Arguments.Items.size() == 3);
	CHECK(calls[0].Arguments.Items[0].Instance == shown);
	CHECK(calls[0].Arguments.Items[1].Tag == script::ValueTag::Nil);
	CHECK(calls[0].Arguments.Items[2].Tag == script::ValueTag::Nil);

	// Every other payload still refuses a handle.
	std::vector<std::byte> bytes;
	CHECK(script::Encode(arguments, bytes) == script::CodecStatus::Unsupported);
	REQUIRE(script::Encode(arguments, bytes, true) == script::CodecStatus::Ok);
	script::ScriptValue decoded;
	CHECK(script::Decode(bytes, decoded) == script::CodecStatus::Malformed);
}

TEST_CASE("a client names only what it was sent", "[script][remote-event][security]") {
	World world;
	const auto other = scene::AddPlayer(world.Store, "other");
	const auto guiOf = [&](ecs::Entity player) {
		const auto gui = world.Store.FindFirstChild(player, scene::PLAYER_GUI_NAME);
		return gui != ecs::NULL_ENTITY ? gui : world.Make("Folder", player);
	};
	const auto own = guiOf(world.Player), theirs = guiOf(other);
	(void)world.Store.SetInstanceName(own, scene::PLAYER_GUI_NAME);
	(void)world.Store.SetInstanceName(theirs, scene::PLAYER_GUI_NAME);
	const auto workspace = scene::WorkspaceOf(world.Store);
	const auto withheld = world.Make("RemoteEvent", workspace);
	world.Store.Set(withheld, ecs::Replicate{.Replicates = false});
	const auto script = world.Make("Script", workspace);

	auto small = Text("x");
	std::vector<std::byte> message;
	const auto accepts = [&](ecs::Entity event) {
		REQUIRE(script::EncodeRemoteEvent(event, true, small, message));
		return script::AcceptRemoteEvent(world.Store, message, world.Player);
	};
	CHECK(accepts(world.Make("RemoteEvent", own)));
	CHECK_FALSE(accepts(world.Make("RemoteEvent", theirs)));
	CHECK_FALSE(accepts(withheld));
	CHECK_FALSE(accepts(world.Make("RemoteEvent", withheld)));
	CHECK_FALSE(accepts(world.Make("RemoteEvent", script)));

	// Neither does an argument hand a handler what its caller cannot see.
	script::ScriptValue arguments(script::ValueTag::Array);
	for (const auto instance : {own, theirs, withheld, world.Player, other})
		arguments.Items.emplace_back(script::ValueTag::Instance).Instance = instance;
	REQUIRE(script::EncodeRemoteEvent(world.Remote, true, arguments, message));
	REQUIRE(script::AcceptRemoteEvent(world.Store, message, world.Player));
	const auto calls = world.Take();
	REQUIRE(calls.size() == 2);
	const auto &named = calls[1].Arguments.Items;
	REQUIRE(named.size() == 5);
	CHECK(named[0].Instance == own);
	CHECK(named[1].Tag == script::ValueTag::Nil);
	CHECK(named[2].Tag == script::ValueTag::Nil);
	CHECK(named[3].Instance == world.Player);
	CHECK(named[4].Instance == other);

	// Damaged at every length and in every byte, it is refused or harmless.
	const std::vector<std::byte> whole = message;
	for (size_t length = 0; length < whole.size(); length++)
		(void)script::AcceptRemoteEvent(world.Store, std::span(whole).first(length), world.Player);
	std::minstd_rand random(7);
	for (size_t round = 0; round < 4000; round++) {
		auto damaged = whole;
		for (size_t flips = 1 + random() % 4; flips != 0; flips--)
			damaged[random() % damaged.size()] ^= static_cast<std::byte>(1 + random() % 255);
		(void)script::AcceptRemoteEvent(
			world.Store, damaged, round % 2 == 0 ? world.Player : ecs::Entity(ecs::NULL_ENTITY)
		);
		if (round % 64 == 0) (void)world.Take();
	}
	(void)world.Take();
	CHECK(world.Store.Alive(world.Player));
}

TEST_CASE("one caller cannot crowd out another's waiting RemoteEvents", "[script][remote-event]") {
	World world;
	const auto quiet = scene::AddPlayer(world.Store, "quiet");
	std::vector<std::byte> message;
	auto first = Text("first");
	REQUIRE(script::EncodeRemoteEvent(world.Remote, true, first, message));
	REQUIRE(script::AcceptRemoteEvent(world.Store, message, quiet));
	for (size_t call = 0; call < script::REMOTE_EVENT_MAXIMUM_WAITING_PER_SENDER * 2; call++)
		REQUIRE(script::AcceptRemoteEvent(world.Store, message, world.Player));
	CHECK(world.Take(false).empty());
	const auto calls = world.Take();
	REQUIRE(calls.size() == script::REMOTE_EVENT_MAXIMUM_WAITING_PER_SENDER + 1);
	CHECK(calls[0].Sender == quiet);
	CHECK(world.Take().empty());
}
