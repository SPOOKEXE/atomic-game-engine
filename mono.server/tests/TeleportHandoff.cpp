// A teleport between two server processes, end to end.
//
// The source world teleports its player to a place another host holds. The
// destination rebuilds the player, answers over the world bus, and the source
// hands the client a token. A fresh connection to the destination claims the
// player with it, once, and is teleported back. What each server tells the player
// just before it goes and just after it came is heard, with the parts it names.

#include "fixtures/RouteAddresses.hpp"
#include "fixtures/ShardTown.hpp"

#include <engine/assets/Signature.hpp>
#include <engine/core/Clock.hpp>
#include <engine/core/Paths.hpp>
#include <engine/ecs/Classes.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/game/Game.hpp>
#include <engine/game/Play.hpp>
#include <engine/game/PlayerAccount.hpp>
#include <engine/game/PortalSession.hpp>
#include <engine/replication/Connector.hpp>
#include <engine/scene/Components.hpp>
#include <engine/scene/Registration.hpp>
#include <engine/scene/Services.hpp>
#include <engine/scene/characters/Characters.hpp>
#include <engine/script/Instances.hpp>
#include <engine/script/SourceCache.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_test_macros.hpp>

#include <server/Server.hpp>
#include <thread>

TEST_SUITE_ID("server.teleport-handoff")
TEST_DEPENDS("server.host")

namespace {
	// Runs a source server with a spawned destination host, joins one raw
	// connection to the source, and lets a script teleport it on join.
	// `destinationFull` makes the destination admit nobody.
	template <class Then> void WithTeleportingSource(bool destinationFull, Then then) {
		using namespace engine;
		const auto program = core::Paths::Base().parent_path() / "server" / core::Paths::Program("server");
		if (!std::filesystem::exists(program)) SKIP("the server program was not built");

		const std::string sceneSource = R"(
local Players = game:GetService("Players")
local TeleportService = game:GetService("TeleportService")
local MessagingService = game:GetService("MessagingService")
local news = game:GetService("ReplicatedStorage").News
local function tell(player, from, count)
		for number = 1, count do
			local part = Instance.new("Part")
			part.Name = from .. number
			part.Anchored = true
			part.Parent = workspace
			news:FireClient(player, from, number, part)
		end
end
if game.JobId ~= "server.world" then
		Players.PlayerAdded:Connect(function(player) tell(player, "after", 20) end)
		MessagingService:SubscribeAsync("send-back", function()
			for _, player in Players:GetPlayers() do
				TeleportService:Teleport("server.world", player)
			end
		end)
		return
end
workspace.ChildAdded:Connect(function(child)
		if child.Name == "SendBack" then MessagingService:PublishAsync("send-back", true) end
end)
local function mark(name, text)
		local value = Instance.new("StringValue")
		value.Name = name
		value.Value = text
		value.Parent = workspace
end
Players.PlayerAdded:Connect(function(player)
		mark("Added", player.Name)
		player.OnTeleport:Connect(function(state, place)
			if state == Enum.TeleportState.InProgress then mark("Teleported", place) end
		end)
		task.wait(0.25)
		tell(player, "before", 20)
		TeleportService:Teleport("walk.destination", player, { Gold = 7 })
end)
TeleportService.TeleportInitFailed:Connect(function(player, result, message, place)
		mark("Failed", `{result.Name} {place}: {message}`)
end)
Players.PlayerRemoving:Connect(function(player)
		mark("Removed", player.Name)
end)
)";
		scene::RegisterSceneClasses();
		script::RegisterScriptComponents();
		// The worlds are authored before a host registers the classes of a script.
		(void)script::ScriptClass();
		world::Universe authored;
		for (const auto *name : {"server.world", "walk.destination"}) {
			const auto id = authored.Create({.Name = core::Name(name)});
			authored.Enter(id, [&](ecs::Store &store) {
				scene::InstallServices(store);
				REQUIRE(store.SetParent(
					store.CreateInstance(ecs::Classes::Find(core::Name("RemoteEvent")), "News"),
					store.FindFirstRoot("ReplicatedStorage")
				));
				if (destinationFull && std::string_view(name) == "walk.destination")
					store.GetMutable<scene::PlayersServiceComponent>(scene::PlayersOf(store))->MaxPlayers = 0;
				script::SourceCache programs;
				programs.Set(core::Name("teleport.luau"), sceneSource);
				store.SetResource(programs);
				REQUIRE(store.SetParent(
					script::MakeScript(store, "teleport.luau", "Teleport"),
					store.FindFirstRoot("ServerScriptService")
				));
			});
		}
		const auto path = core::Paths::Base() /
						  (destinationFull ? "teleport-handoff-full.agame" : "teleport-handoff.agame");
		std::string saveError;
		REQUIRE(game::SaveGame(authored, core::Name("teleport handoff"), path, saveError));

		server::Options options;
		options.GamePath = path.string();
		options.HostProgram = program;
		options.RemoteWorlds = {"walk.destination"};
		options.Listening = true;
		options.DataStoreRoot = core::Paths::Base() / "teleport-handoff-store";
		std::error_code ignored;
		std::filesystem::remove_all(options.DataStoreRoot, ignored);
		options.MaximumTicks = 1;
		options.Unpaced = true;
		server::Server host;
		REQUIRE(host.Initialise(options));

		std::array<std::byte, assets::SigningKey::SEED_BYTES> seed{};
		seed.fill(std::byte{53});
		const auto identity = assets::SigningKey::FromSeed(seed);
		REQUIRE(identity);

		struct Peer {
			std::unique_ptr<net::Transport> Socket;
			std::unique_ptr<replication::Connector> Link;
			ecs::Store Replica{"teleport-handoff-replica"};
			std::vector<game::PortalSessionMessage> Replies;
			std::vector<game::TeleportHandoff> Handoffs;
			// Everything of the player's own, in order: "before 3", or what was wrong.
			std::vector<std::string> Log;
		};
		std::vector<std::unique_ptr<Peer>> peers;
		double now = core::Clock::Seconds();
		const auto connect = [&](uint16_t port, std::optional<assets::PublicKey> pinned = {}) -> Peer & {
			auto peer = std::make_unique<Peer>();
			peer->Socket = net::MakeUdpTransport(0);
			REQUIRE(peer->Socket);
			replication::ConnectorSettings settings;
			settings.ClientIdentity = &*identity;
			settings.ServerIdentity = pinned;
			peer->Link = std::make_unique<replication::Connector>(
				*peer->Socket, net::Endpoint::LoopbackIPv4(port), now, settings
			);
			peer->Link->OnUserMessage([received = peer.get()](std::span<const std::byte> bytes) {
				game::PortalSessionMessage message;
				game::TeleportHandoff handoff;
				if (game::DecodePortalSession(bytes, message))
					received->Replies.push_back(std::move(message));
				if (game::DecodeTeleportHandoff(bytes, handoff)) {
					received->Handoffs.push_back(std::move(handoff));
					received->Log.push_back("handoff");
				}
				for (const auto &event : shard_town::TakeEvents(received->Replica, bytes))
					received->Log.push_back(
						event.From + " " + std::to_string(event.Number) +
						(event.Missing	? " names nothing"
						 : event.Orphan ? " names an orphan"
										: "")
					);
			});
			peers.push_back(std::move(peer));
			return *peers.back();
		};
		const auto pump = [&] {
			now = core::Clock::Seconds();
			for (auto &peer : peers) {
				peer->Link->Poll(peer->Replica, now);
				peer->Link->Advance(now);
			}
			(void)host.Run();
			for (auto &peer : peers)
				peer->Link->Poll(peer->Replica, now);
			std::this_thread::sleep_for(std::chrono::milliseconds(1));
		};
		const auto admitted = [&](Peer &peer) {
			for (int tick = 0; tick < 600 && !peer.Link->Admitted(); ++tick)
				pump();
			REQUIRE(peer.Link->Admitted());
		};
		// Sends one admission message and waits for its `PortalSession` answer.
		const auto admit = [&](Peer &peer, std::vector<std::byte> request) {
			bool sent = false;
			for (int tick = 0; tick < 300 && !sent; ++tick) {
				sent = peer.Link->SendUser(request, now);
				pump();
			}
			REQUIRE(sent);
			for (int tick = 0; tick < 600 && peer.Replies.empty(); ++tick)
				pump();
			REQUIRE_FALSE(peer.Replies.empty());
			const auto reply = peer.Replies.back();
			peer.Replies.clear();
			return reply;
		};

		auto &source = connect(host.ListeningOn().Port);
		admitted(source);
		game::PortalSessionMessage fresh;
		fresh.Attempt = 1;
		const auto joined = admit(source, game::EncodePortalSession(fresh));
		REQUIRE(joined.Kind == game::PortalSessionKind::Ready);

		const auto marks = [&](std::string_view name) {
			size_t count = 0;
			host.Enter([&](ecs::Store &store) {
				const ecs::Entity workspace = store.FindFirstRoot("Workspace");
				store.EachChild(workspace, [&](ecs::Entity child) {
					if (store.InstanceNameOf(child).Text() == name) count++;
				});
			});
			return count;
		};
		then(host, source, pump, connect, admitted, admit, marks);
		host.Shutdown();
	}
}

TEST_CASE(
	"a teleport to another server hands the client over with a single-use token", "[server][teleport]"
) {
	using namespace engine;
	WithTeleportingSource(
		false,
		[&](auto &host, auto &source, auto &pump, auto &connect, auto &admitted, auto &admit, auto &marks) {
			server::RouteAddresses::Set(host, "198.51.100.4", "203.0.113.7");
			for (int tick = 0; tick < 3000 && source.Handoffs.empty(); ++tick)
				pump();
			REQUIRE(source.Handoffs.size() == 1);
			const auto handoff = source.Handoffs.front();
			// The destination stamped no address, so this source spells out the
			// driver's machine for its client.
			CHECK(handoff.Address == "203.0.113.7");
			CHECK(handoff.Place == "walk.destination");
			CHECK(handoff.Port != 0);
			CHECK(handoff.Port != host.ListeningOn().Port);
			// The client drops this connection on the handoff, so it comes last.
			std::vector<std::string> told;
			for (int number = 1; number <= 20; number++)
				told.push_back("before " + std::to_string(number));
			told.push_back("handoff");
			CHECK(source.Log == told);
			// The player stays on the source until its client disconnects, and the
			// source has said where it went.
			for (int tick = 0; tick < 300 && marks("Teleported") == 0; ++tick)
				pump();
			CHECK(marks("Teleported") == 1);
			CHECK(marks("Removed") == 0);
			REQUIRE(host.Enter([&](ecs::Store &store) { CHECK(scene::PlayerCount(store) == 1); }));

			auto &arrived = connect(handoff.Port, handoff.Identity);
			admitted(arrived);
			const auto claimed = admit(arrived, game::EncodeTeleportClaim({handoff.Token}));
			INFO(claimed.Diagnostic);
			REQUIRE(claimed.Kind == game::PortalSessionKind::Ready);
			CHECK(claimed.World == "walk.destination");

			// The arrival replicates to its claimant, carrying the teleport data.
			const auto carried = [&] {
				const ecs::Entity player = claimed.Player;
				return arrived.Replica.Alive(player) &&
					   arrived.Replica.FindFirstChild(player, "TeleportData") != ecs::NULL_ENTITY;
			};
			for (int tick = 0; tick < 600 && !carried(); ++tick)
				pump();
			CHECK(carried());
			CHECK(scene::PlayerCount(arrived.Replica) == 1);
			// The same person on both servers.
			std::array<std::byte, assets::SigningKey::SEED_BYTES> seed{};
			seed.fill(std::byte{53});
			const auto *person = arrived.Replica.template Get<scene::PlayerIdentity>(claimed.Player);
			REQUIRE(person != nullptr);
			CHECK(person->UserId == game::UserIdOf(assets::SigningKey::FromSeed(seed)->Public()));
			for (int tick = 0; tick < 600 && arrived.Log.size() < 20; ++tick)
				pump();
			told.clear();
			for (int number = 1; number <= 20; number++)
				told.push_back("after " + std::to_string(number));
			CHECK(arrived.Log == told);

			// The token is spent: a second claim of it is refused.
			auto &replay = connect(handoff.Port, handoff.Identity);
			admitted(replay);
			const auto refused = admit(replay, game::EncodeTeleportClaim({handoff.Token}));
			CHECK(refused.Kind == game::PortalSessionKind::Refused);

			// This client kept its first connection. The source hears that it was
			// claimed elsewhere and lets go of it, so nobody is in two places.
			// Nothing fires a second PlayerAdded.
			for (int tick = 0; tick < 600 && marks("Removed") == 0; ++tick)
				pump();
			CHECK(marks("Removed") == 1);
			CHECK(marks("Added") == 1);
			REQUIRE(host.Enter([&](ecs::Store &store) { CHECK(scene::PlayerCount(store) == 0); }));

			// The way back: this server is the destination, so it stamps its own
			// address, and a source with no addresses of its own forwards it whole.
			REQUIRE(host.Enter([&](ecs::Store &store) {
				const ecs::Entity signal =
					store.CreateInstance(ecs::Classes::Find(core::Name("StringValue")), "SendBack");
				REQUIRE(store.SetParent(signal, store.FindFirstRoot("Workspace")));
			}));
			for (int tick = 0; tick < 3000 && arrived.Handoffs.empty(); ++tick)
				pump();
			REQUIRE(arrived.Handoffs.size() == 1);
			CHECK(arrived.Handoffs.front().Place == "server.world");
			CHECK(arrived.Handoffs.front().Port == host.ListeningOn().Port);
			CHECK(arrived.Handoffs.front().Address == "198.51.100.4");
		}
	);
}

TEST_CASE("a teleport the destination refuses keeps the player and says why", "[server][teleport]") {
	using namespace engine;
	WithTeleportingSource(
		true, [&](auto &host, auto &source, auto &pump, auto &, auto &, auto &, auto &marks) {
			for (int tick = 0; tick < 3000 && marks("Failed") == 0; ++tick)
				pump();
			CHECK(marks("Failed") == 1);
			CHECK(source.Handoffs.empty());
			CHECK(marks("Teleported") == 0);
			CHECK(marks("Removed") == 0);
			CHECK(marks("Added") == 1);
			REQUIRE(host.Enter([&](ecs::Store &store) {
				CHECK(scene::PlayerCount(store) == 1);
				const ecs::Entity failed = store.FindFirstChild(store.FindFirstRoot("Workspace"), "Failed");
				REQUIRE(failed != ecs::NULL_ENTITY);
				CHECK(
					store.Get<scene::TextContent>(failed)->Value ==
					"GameFull walk.destination: the destination is full"
				);
			}));
		}
	);
}
