// Several players share one real server process, from the first join to a
// reconnect.
//
// One goal walked end to end over a real UDP socket: clients join a `server`
// child started with `--listen`, each is told which `Player` is its own, each
// sees the others arrive and walk, each holds only its own containers, they
// chat, and a dropped client that comes back is a fresh player with fresh
// private state. The steps share one server because standing a process up and
// joining it costs about a second; the facts do not interact, so the world is
// what is worth paying for once.
//
// Skipped rather than failed when the server binary is not beside the test
// binary: a preset that builds tests without the program is a legal
// configuration.

#include "../fixtures/ReplicationRemote.hpp"

#include <engine/testing/Suite.hpp>

#include <catch2/catch_test_macros.hpp>

TEST_SUITE_ID("server.e2e.players-share-server")
TEST_TIER("e2e")
TEST_DEPENDS("engine.scene.registration")

using namespace server_replication_test;

namespace {
	// The scene every step runs in. Each part of it is there for one check:
	//
	//   * an anchored floor, so characters have somewhere to stand and the
	//     entity count is not racing a body falling out of the world;
	//   * a Part in `ServerStorage`, which no replica may ever hold;
	//   * a `Tool` in `StarterPack`, which `AddPlayer` clones into each
	//     occupant's `StarterGear` and the spawn refills `Backpack` from, so a
	//     container is only private if what is in it is;
	//   * this script cloning itself under a Part at runtime. The copy is a
	//     server `Script` added while the game runs: its attribute write proves
	//     the authority started it, and the replicas prove it never crossed.
	//     The host sits far from the spawn so nobody walks into it.
	std::filesystem::path WriteScene() {
		const std::filesystem::path scene =
			std::filesystem::temp_directory_path() / "server_e2e_players_share_server.luau";
		std::ofstream file(scene, std::ios::trunc);
		REQUIRE(file);
		file << "local parent = script.Parent\n"
			 << "if parent ~= nil and parent.Name == \"RuntimeScriptHost\" then\n"
			 << "  parent:SetAttribute(\"Starts\", (parent:GetAttribute(\"Starts\") or 0) + 1)\n"
			 << "  return\n"
			 << "end\n"
			 << "local floor = Instance.new(\"Part\")\n"
			 << "floor.Size = Vector3.new(400, 4, 400)\n"
			 << "floor.Position = Vector3.new(0, -2, 0)\n"
			 << "floor.Anchored = true\n"
			 << "floor.Parent = workspace\n"
			 << "local secret = Instance.new(\"Part\")\n"
			 << "secret.Name = \"ServerOnlySecret\"\n"
			 << "secret.Parent = game:GetService(\"ServerStorage\")\n"
			 << "local tool = Instance.new(\"Tool\")\n"
			 << "tool.Name = \"Sword\"\n"
			 << "local handle = Instance.new(\"Part\")\n"
			 << "handle.Name = \"Handle\"\n"
			 << "handle.Parent = tool\n"
			 << "tool.Parent = game:GetService(\"StarterPack\")\n"
			 << "local host = Instance.new(\"Part\")\n"
			 << "host.Name = \"RuntimeScriptHost\"\n"
			 << "host.Anchored = true\n"
			 << "host.Position = Vector3.new(150, 2, 150)\n"
			 << "host.Parent = workspace\n"
			 << "local copy = script:Clone()\n"
			 << "copy.Name = \"ServerOnlyRuntimeScript\"\n"
			 << "copy.Parent = host\n";
		return scene;
	}

	// True once `viewer` holds `owner`'s player and a character for it.
	bool SeesCharacterOf(Remote &viewer, Entity owner) {
		return owner != engine::ecs::NULL_ENTITY && viewer.World.Alive(owner) &&
			   engine::scene::CharacterOf(viewer.World, owner) != engine::ecs::NULL_ENTITY;
	}

	size_t Children(const Store &world, Entity parent) {
		size_t found = 0;
		world.EachChild(parent, [&](Entity) { found++; });
		return found;
	}

	bool Named(Store &world, std::string_view name) {
		bool found = false;
		world.EachEntity([&](Entity entity) {
			if (world.InstanceNameOf(entity) == Name(name)) found = true;
		});
		return found;
	}

	bool SwordIn(Store &world, Entity player, std::string_view container) {
		const Entity holder = world.FindFirstChild(player, container);
		return holder != engine::ecs::NULL_ENTITY &&
			   world.FindFirstChild(holder, "Sword") != engine::ecs::NULL_ENTITY;
	}

	// Tools anywhere under `player`, so "two, and not one or three" is checked
	// as well as "the named one is there": a spawn that refilled `Backpack`
	// twice would pass every named check.
	size_t ToolsUnder(Store &world, Entity player) {
		size_t found = 0;
		world.Each<const engine::scene::Tool>([&](Entity tool, const engine::scene::Tool &) {
			for (Entity at = tool; at != engine::ecs::NULL_ENTITY; at = world.ParentOf(at)) {
				if (at == player) {
					found++;
					return;
				}
			}
		});
		return found;
	}

	void Say(Remote &client, std::string_view text) {
		const auto bytes = engine::game::EncodeTextChatSend({"General", std::string(text)});
		REQUIRE_FALSE(bytes.empty());
		REQUIRE(client.Link->SendUser(bytes, engine::core::Clock::Seconds()));
	}

	size_t CountChat(const Remote &client, engine::script::TextChatStatus status) {
		size_t count = 0;
		for (const auto &message : client.Chat)
			count += message.Status == status ? 1 : 0;
		return count;
	}
}

TEST_CASE("players join, see each other, keep their own state, chat and reconnect", "[server][replication]") {
	if (!ServerAvailable()) {
		SKIP("the server program is not built into this preset");
	}

	const std::filesystem::path scene = WriteScene();

	Remote first;
	REQUIRE(first.Start(0, scene.string()));
	REQUIRE(first.Join(400));
	REQUIRE(first.Wait([&] { return SeesCharacterOf(first, first.Mine); }, 2000));
	Settle(first);
	const size_t alone = first.Entities();
	REQUIRE(alone > 0);

	Remote second;
	REQUIRE(second.Connect(first.Port));
	REQUIRE(second.Join(400));
	REQUIRE(second.Wait([&] { return SeesCharacterOf(second, second.Mine); }, 2000));
	REQUIRE(first.Wait([&] { return SeesCharacterOf(first, second.Mine); }, 2000));
	Settle(first);
	Settle(second);
	const size_t withTwo = first.Entities();

	// Each client was told about a player, and never about the same one: a bug
	// that assigned both to one player would pass every single-client check.
	REQUIRE(first.Mine != engine::ecs::NULL_ENTITY);
	REQUIRE(second.Mine != engine::ecs::NULL_ENTITY);
	CHECK(first.Mine != second.Mine);

	// A connecting client becomes a player in the hosted world, seen from the
	// first client's replica. Measured twice, so what is asserted is the rule
	// and not the number: each arrival costs the same, and it is not nothing.
	{
		Remote third;
		REQUIRE(third.Connect(first.Port));
		REQUIRE(third.Join(400));
		REQUIRE(third.Wait([&] { return third.Mine != engine::ecs::NULL_ENTITY; }, 2000));
		REQUIRE(first.Wait([&] { return SeesCharacterOf(first, third.Mine); }, 2000));
		Settle(first);
		const size_t withThree = first.Entities();

		CHECK(withTwo > alone);
		CHECK(withThree - withTwo == withTwo - alone);
	}

	// The character arrived whole: `Character` names two entities, and a
	// replica holding the component without its rows has no body.
	const Entity mine = engine::scene::CharacterOf(first.World, first.Mine);
	REQUIRE(mine != engine::ecs::NULL_ENTITY);
	const Character *rig = first.World.Get<Character>(mine);
	REQUIRE(rig != nullptr);
	REQUIRE(first.World.Alive(rig->Root));
	REQUIRE(first.World.Get<Transform>(rig->Root) != nullptr);
	CHECK(SeesCharacterOf(second, first.Mine));

	// Both `Player` rows are public, because `GetPlayers` is how a game knows
	// who is in it. What is under one is not: four named containers of its
	// own and none of the other's, from both sides.
	CHECK(first.World.Alive(second.Mine));
	CHECK(second.World.Alive(first.Mine));
	for (const std::string_view container : {"PlayerGui", "PlayerScripts", "Backpack", "StarterGear"}) {
		INFO("container: " << container);
		CHECK(first.World.FindFirstChild(first.Mine, container) != engine::ecs::NULL_ENTITY);
		CHECK(second.World.FindFirstChild(second.Mine, container) != engine::ecs::NULL_ENTITY);
	}
	CHECK(Children(first.World, first.Mine) == 4);
	CHECK(Children(first.World, second.Mine) == 0);
	CHECK(Children(second.World, second.Mine) == 4);
	CHECK(Children(second.World, first.Mine) == 0);

	// The gear inside them: each occupant has the template twice, in
	// `StarterGear` and in the `Backpack` the spawn refilled, and can reach
	// none of anybody else's.
	CHECK(SwordIn(first.World, first.Mine, "Backpack"));
	CHECK(SwordIn(first.World, first.Mine, "StarterGear"));
	CHECK(SwordIn(second.World, second.Mine, "Backpack"));
	CHECK(SwordIn(second.World, second.Mine, "StarterGear"));
	CHECK_FALSE(SwordIn(first.World, second.Mine, "Backpack"));
	CHECK_FALSE(SwordIn(second.World, first.Mine, "Backpack"));
	CHECK(ToolsUnder(first.World, first.Mine) == 2);
	CHECK(ToolsUnder(first.World, second.Mine) == 0);
	CHECK(ToolsUnder(second.World, second.Mine) == 2);
	CHECK(ToolsUnder(second.World, first.Mine) == 0);

	// `ServerStorage` and everything under it stay out of every replica, and
	// so does the Script cloned in at runtime, for the first client and for
	// one that joined after it ran. The Part's attribute proves it did run,
	// once, on the server.
	const engine::ecs::ClassId scriptClass = engine::ecs::Classes::Find(Name("Script"));
	REQUIRE(scriptClass.IsValid());
	for (Remote *remote : {&first, &second}) {
		Store &world = remote->World;
		CHECK_FALSE(Named(world, "ServerOnlySecret"));

		const Entity host = world.FindFirstChild(world.FindFirstRoot("Workspace"), "RuntimeScriptHost");
		REQUIRE(host != engine::ecs::NULL_ENTITY);
		engine::ecs::AttributeValue starts;
		REQUIRE(engine::ecs::GetAttribute(world, host, Name("Starts"), starts));
		CHECK(starts.Double == 1.0);

		bool anyScript = false;
		world.EachEntity([&](Entity entity) {
			if (world.InstanceNameOf(entity) == Name("ServerOnlyRuntimeScript") ||
				world.ClassOf(entity) == scriptClass)
				anyScript = true;
		});
		CHECK_FALSE(anyScript);
	}

	// A chat message reaches every player, trimmed, with the sender's name.
	Say(first, "  hello everyone  ");
	REQUIRE(first.Wait(
		[&] {
			second.Tick();
			return !first.Chat.empty() && !second.Chat.empty();
		},
		400
	));
	for (const Remote *client : {&first, &second}) {
		const engine::script::TextChatMessage &message = client->Chat.front();
		CHECK(message.Status == engine::script::TextChatStatus::Success);
		CHECK(message.Text == "hello everyone");
		CHECK(message.Channel == "General");
		CHECK(message.SenderName == std::string(first.World.InstanceNameOf(first.Mine).Text()));
		CHECK(message.Id != 0);
	}

	// An empty send and a burst past the rate limit are refused to the sender
	// only.
	Say(second, "   ");
	for (int index = 0; index < 6; index++)
		Say(second, "spam");
	REQUIRE(second.Wait(
		[&] {
			first.Tick();
			return CountChat(second, engine::script::TextChatStatus::Throttled) >= 1 &&
				   CountChat(second, engine::script::TextChatStatus::Empty) >= 1;
		},
		400
	));
	REQUIRE(first.Wait(
		[&] {
			second.Tick();
			return CountChat(first, engine::script::TextChatStatus::Success) >= 6 &&
				   CountChat(second, engine::script::TextChatStatus::Success) >= 6;
		},
		400
	));
	Settle(first);
	CHECK(CountChat(second, engine::script::TextChatStatus::Success) == 6);
	CHECK(CountChat(first, engine::script::TextChatStatus::Success) == 6);
	CHECK(CountChat(first, engine::script::TextChatStatus::Throttled) == 0);
	CHECK(CountChat(first, engine::script::TextChatStatus::Empty) == 0);

	// Walk, and keep walking. The input channel is unreliable by design and the
	// server clears what it applied every tick, so a single submission is a
	// single tick of movement. Both clients tick throughout: a client that
	// stops polling stops acknowledging, and its world goes stale.
	const engine::core::Vector3 before = first.World.Get<Transform>(rig->Root)->Frame.Position;
	const uint64_t priorReplicaTick = second.Link->Applied();
	second.Observations.Clear();
	bool sawMoveExchange = false;
	for (int tick = 0; tick < 200; tick++) {
		first.Walk(engine::core::Vector3{1.0f, 0.0f, 0.0f});
		first.Tick();
		second.Tick();
		while (const auto record = second.Observations.Poll()) {
			if (record->Hook == engine::replication::ReplicationHook::ReplicaApplied) {
				const auto *applied =
					std::get_if<engine::replication::ReplicaAppliedObservation>(&record->Context);
				if (applied != nullptr && applied->Identity.TickAvailable &&
					applied->Identity.Tick > priorReplicaTick)
					sawMoveExchange = true;
			}
		}
		std::this_thread::sleep_for(std::chrono::milliseconds(4));
	}
	CHECK(sawMoveExchange);

	// Along X and not merely "somewhere else": a character that fell through
	// the floor also moved. The native motion message is per client, so only
	// the walker hears one.
	const engine::core::Vector3 after = first.World.Get<Transform>(rig->Root)->Frame.Position;
	CHECK(after.X > before.X + 1.0f);
	REQUIRE(first.NativeMotion);
	CHECK(first.NativeMotion->Player == first.Mine);
	CHECK(first.NativeMotion->Root == rig->Root);
	CHECK(first.NativeMotion->Motion.InputTick != 0);
	CHECK(first.NativeMotion->Motion.DestinationTick != 0);
	CHECK(first.NativeMotion->Motion.Frame.Position.X > before.X + 1.0f);
	CHECK_FALSE(second.NativeMotion);

	// The motion message echoes the input tick it answered.
	engine::game::MoveInput still;
	still.PossessionRevision = engine::scene::PossessionRevisionOf(first.World, first.Mine);
	REQUIRE(first.Link->Submit(900000, engine::game::EncodeMoveInput(still), first.Now));
	REQUIRE(first.Wait(
		[&] {
			second.Tick();
			return first.NativeMotion->Motion.InputTick == 900000;
		},
		1200
	));
	CHECK(first.NativeMotion->Motion.DestinationTick < 900000);

	// And the other client sees the same body in the new place, which is the
	// half that separates "the server moved it" from "everybody was told".
	REQUIRE(second.Wait(
		[&] {
			first.Tick();
			const Entity character = engine::scene::CharacterOf(second.World, first.Mine);
			const Character *current = second.World.Get<Character>(character);
			const Transform *position =
				current == nullptr ? nullptr : second.World.Get<Transform>(current->Root);
			return position != nullptr && position->Frame.Position.X > before.X + 1.0f;
		},
		400
	));

	// Drop the second connection, then admit a new one. The listener owns the
	// transport timeout, so this relies only on the new connection getting its
	// own private state, not on a particular time for slot reuse.
	second.Link.reset();
	second.Socket->Close();
	Settle(first);

	Remote reconnected;
	REQUIRE(reconnected.Connect(first.Port));
	REQUIRE(reconnected.Join(400));
	REQUIRE(reconnected.Wait(
		[&] {
			return reconnected.Mine != engine::ecs::NULL_ENTITY &&
				   SwordIn(reconnected.World, reconnected.Mine, "Backpack");
		},
		2000
	));
	CHECK_FALSE(SwordIn(reconnected.World, first.Mine, "Backpack"));

	std::error_code ignored;
	std::filesystem::remove(scene, ignored);
}
