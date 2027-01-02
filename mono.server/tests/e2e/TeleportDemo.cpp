// The teleport demo on real servers: one player alone, a party together, a
// party to a server of its own, and a client that asks.
//
// The lobby runs in this process and the arena in a spawned host. Each client
// is a raw connection that does what `game::TeleportFollow` does: wait to be
// told which server, dial it, and claim the player it holds.
//
// Skipped when the server binary is not beside the test binary.

#include <engine/assets/Signature.hpp>
#include <engine/core/Clock.hpp>
#include <engine/core/Paths.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/examples/Scene.hpp>
#include <engine/game/Play.hpp>
#include <engine/game/PortalSession.hpp>
#include <engine/net/Transport.hpp>
#include <engine/replication/Connector.hpp>
#include <engine/scene/Components.hpp>
#include <engine/scene/Services.hpp>
#include <engine/scene/characters/Characters.hpp>
#include <engine/script/Teleport.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_test_macros.hpp>

#include <array>
#include <functional>
#include <memory>
#include <optional>
#include <server/Server.hpp>
#include <string>
#include <thread>
#include <vector>

TEST_SUITE_ID("server.e2e.teleport-demo")
TEST_TIER("e2e")
TEST_DEPENDS("server.teleport-handoff")
TEST_DEPENDS("engine.game.teleportfollow")

namespace {
	using namespace engine;

	// One client, through as many servers as it is sent to.
	struct Client {
		assets::SigningKey Key;
		std::unique_ptr<net::Transport> Socket;
		std::unique_ptr<replication::Connector> Link;
		std::unique_ptr<ecs::Store> Replica;
		// The player it was given, and the world that gave it.
		ecs::Entity Player;
		std::string World;
		// What the server has told it since it arrived.
		std::vector<script::TeleportNotice> Steps;
		std::vector<game::TeleportRequestResult> Answers;
		std::optional<game::TeleportHandoff> Handoff;
		// What it says once admitted, until it has been sent.
		std::vector<std::byte> Admission;
		uint64_t Requests = 0;

		explicit Client(uint8_t seed) : Key(MakeKey(seed)) {}

		static assets::SigningKey MakeKey(uint8_t seed) {
			std::array<std::byte, assets::SigningKey::SEED_BYTES> bytes{};
			bytes.fill(std::byte{seed});
			auto key = assets::SigningKey::FromSeed(bytes);
			REQUIRE(key);
			return std::move(*key);
		}

		void Dial(uint16_t port, std::optional<assets::PublicKey> pinned, std::vector<std::byte> admission) {
			const double now = core::Clock::Seconds();
			if (Link) Link->Disconnect(now);
			Link.reset();
			Socket = net::MakeUdpTransport(0);
			REQUIRE(Socket);
			Replica = std::make_unique<ecs::Store>("teleport-demo-replica");
			Player = {};
			World.clear();
			Steps.clear();
			Answers.clear();
			Handoff.reset();
			Admission = std::move(admission);
			replication::ConnectorSettings settings;
			settings.ClientIdentity = &Key;
			settings.ServerIdentity = pinned;
			Link = std::make_unique<replication::Connector>(
				*Socket, net::Endpoint::LoopbackIPv4(port), now, settings
			);
			Link->OnUserMessage([this](std::span<const std::byte> bytes) { Hear(bytes); });
		}

		void Join(uint16_t port) {
			game::PortalSessionMessage fresh;
			fresh.Kind = game::PortalSessionKind::Fresh;
			fresh.Attempt = 1;
			Dial(port, {}, game::EncodePortalSession(fresh));
		}

		void Hear(std::span<const std::byte> bytes) {
			game::PortalSessionMessage session;
			game::TeleportHandoff handoff;
			game::TeleportRequestResult answer;
			script::TeleportNotice step;
			if (game::DecodePortalSession(bytes, session) && session.Kind == game::PortalSessionKind::Ready) {
				Player = session.Player;
				World = session.World;
			} else if (game::DecodeTeleportHandoff(bytes, handoff))
				Handoff = handoff;
			else if (game::DecodeTeleportResult(bytes, answer))
				Answers.push_back(answer);
			else if (game::DecodeTeleportNotice(bytes, step))
				Steps.push_back(step);
		}

		void Tick() {
			const double now = core::Clock::Seconds();
			Link->Poll(*Replica, now);
			Link->Advance(now);
			if (!Admission.empty() && Link->Admitted() && Link->SendUser(Admission, now)) Admission.clear();
		}

		void Ask(const char *place) {
			game::TeleportRequest request;
			request.Id = ++Requests;
			request.Place = place;
			REQUIRE(Link->SendUser(game::EncodeTeleportRequest(request), core::Clock::Seconds()));
		}

		bool Heard(script::TeleportState state) const {
			return std::ranges::any_of(Steps, [state](const auto &step) { return step.State == state; });
		}
	};

	struct Demo {
		server::Server Host;
		std::vector<std::unique_ptr<Client>> Clients;

		Client &Arrive() {
			auto &client =
				*Clients.emplace_back(std::make_unique<Client>(static_cast<uint8_t>(60 + Clients.size())));
			client.Join(Host.ListeningOn().Port);
			REQUIRE(Until([&] { return HasBody(client); }));
			return client;
		}

		void Pump() {
			for (auto &client : Clients)
				client->Tick();
			(void)Host.Run();
			std::this_thread::sleep_for(std::chrono::milliseconds(1));
		}

		bool Until(const std::function<bool()> &done, double seconds = 30.0) {
			const double deadline = core::Clock::Seconds() + seconds;
			while (!done()) {
				if (core::Clock::Seconds() > deadline) return false;
				Pump();
			}
			return true;
		}

		// What `time()` answers in the lobby.
		double WorldSeconds() {
			double elapsed = 0.0;
			Host.Enter([&](ecs::Store &store) { elapsed = store.Time().Elapsed; });
			return elapsed;
		}

		bool HasBody(Client &client) {
			bool found = false;
			Host.Enter([&](ecs::Store &store) {
				found = store.Alive(client.Player) &&
						scene::CharacterOf(store, client.Player) != ecs::NULL_ENTITY;
			});
			return found;
		}

		// Holds each client's character over a pad, as somebody standing there,
		// until the server has sent all of them away.
		void Stand(std::initializer_list<Client *> party, float x) {
			const auto everyoneSent = [&] {
				Host.Enter([&](ecs::Store &store) {
					for (const Client *client : party) {
						if (!store.Alive(client->Player)) continue;
						const ecs::Entity root = store.FindFirstChild(
							scene::CharacterOf(store, client->Player), "HumanoidRootPart"
						);
						auto *transform = store.GetMutable<scene::Transform>(root);
						if (transform != nullptr) transform->Frame.Position = {x, 4.0f, -12.0f};
					}
				});
				return std::ranges::all_of(party, [](const Client *client) {
					return client->Handoff.has_value();
				});
			};
			REQUIRE(Until(everyoneSent, 60.0));
		}

		// Dials where the server said, as the client program does.
		void Follow(Client &client) {
			REQUIRE(client.Handoff);
			CHECK(client.Heard(script::TeleportState::Started));
			REQUIRE(Until([&] { return client.Heard(script::TeleportState::InProgress); }));
			const game::TeleportHandoff handoff = *client.Handoff;
			client.Dial(handoff.Port, handoff.Identity, game::EncodeTeleportClaim({handoff.Token}));
			REQUIRE(Until([&] { return !client.World.empty(); }));
			REQUIRE(Until([&] {
				return script::ReadTeleportJoin(*client.Replica, client.Player).has_value();
			}));
		}
	};

	std::string FromOf(const script::TeleportJoin &join) {
		for (const auto &[key, value] : join.Data.Entries)
			if (key == "From") return value.Text;
		return {};
	}
}

TEST_CASE("the teleport demo moves one player, a party and a private party", "[server][teleport]") {
	const auto program = core::Paths::Base().parent_path() / "server" / core::Paths::Program("server");
	if (!std::filesystem::exists(program)) SKIP("the server program was not built");

	server::Options options;
	options.GamePath = examples::ExamplePath("Teleport.luau");
	options.HostProgram = program;
	options.RemoteWorlds = {"TeleportArena"};
	options.ReservedServers = 1;
	options.ReservedServerIdleSeconds = 1.0;
	options.Listening = true;
	options.MaximumTicks = 1;
	options.Unpaced = true;
	Demo demo;
	REQUIRE(demo.Host.Initialise(options));

	// One player alone.
	Client &ada = demo.Arrive();
	Client &bea = demo.Arrive();
	demo.Stand({&ada}, -22.0f);
	const uint16_t arena = ada.Handoff->Port;
	CHECK(ada.Handoff->Place == "TeleportArena");
	CHECK_FALSE(bea.Handoff);
	CHECK(bea.Steps.empty());
	demo.Follow(ada);
	CHECK(ada.World == "TeleportArena");
	auto join = script::ReadTeleportJoin(*ada.Replica, ada.Player);
	CHECK(join->Members.size() == 1);
	CHECK(FromOf(*join) == "the solo pad");

	// Two together, to the server Ada is already on.
	Client &cy = demo.Arrive();
	demo.Stand({&bea, &cy}, 0.0f);
	CHECK(bea.Handoff->Port == arena);
	CHECK(cy.Handoff->Port == arena);
	CHECK(bea.Handoff->Token != cy.Handoff->Token);
	demo.Follow(bea);
	demo.Follow(cy);
	join = script::ReadTeleportJoin(*bea.Replica, bea.Player);
	CHECK(join->Members.size() == 2);
	CHECK(FromOf(*join) == "the party pad");
	REQUIRE(demo.Until([&] { return scene::PlayerCount(*ada.Replica) == 3; }));

	// Two more to a server only they reach, which starts for them and ends
	// after them.
	Client &dot = demo.Arrive();
	Client &eli = demo.Arrive();
	CHECK(demo.Host.RunningReservedServers() == 0);
	demo.Stand({&dot, &eli}, 22.0f);
	CHECK(demo.Host.RunningReservedServers() == 1);
	CHECK(dot.Handoff->Port != arena);
	CHECK(dot.Handoff->Port == eli.Handoff->Port);
	demo.Follow(dot);
	demo.Follow(eli);
	CHECK(dot.World == eli.World);
	const auto server = script::SplitInstanceName(dot.World);
	CHECK(server.Place == "TeleportArena");
	CHECK(server.PrivateServer.size() == 32);
	REQUIRE(demo.Until([&] { return scene::PlayerCount(*dot.Replica) == 2; }));
	CHECK(FromOf(*script::ReadTeleportJoin(*eli.Replica, eli.Player)) == "the private pad");
	dot.Join(demo.Host.ListeningOn().Port);
	eli.Join(demo.Host.ListeningOn().Port);
	REQUIRE(demo.Until([&] { return demo.Host.RunningReservedServers() == 0; }));

	// A client asks. The policy refuses a place it does not name, refuses to be
	// rushed, and allows the arena.
	REQUIRE(demo.Until([&] { return demo.HasBody(dot); }));
	dot.Ask("TeleportVault");
	dot.Ask("TeleportArena");
	REQUIRE(demo.Until([&] { return dot.Answers.size() == 2; }));
	CHECK(dot.Answers[0].Decision == game::TeleportRequestDecision::Denied);
	CHECK(dot.Answers[0].Message == "no way from here to TeleportVault");
	CHECK(dot.Answers[1].Decision == game::TeleportRequestDecision::Denied);
	CHECK(dot.Answers[1].Message == "too soon after the last request");
	CHECK_FALSE(dot.Handoff);
	// The demo counts its pause between requests in the world's seconds, which pass
	// slower than the clock on the wall when the machine is busy.
	const double patient = demo.WorldSeconds() + 2.5;
	REQUIRE(demo.Until([&] { return demo.WorldSeconds() > patient; }));
	dot.Ask("TeleportArena");
	REQUIRE(demo.Until([&] { return dot.Answers.size() == 3; }));
	INFO("answered: " << dot.Answers[2].Message);
	REQUIRE(dot.Answers[2].Decision == game::TeleportRequestDecision::Processed);
	REQUIRE(demo.Until([&] { return dot.Handoff.has_value(); }));
	CHECK(dot.Answers.back().Decision == game::TeleportRequestDecision::Processed);
	CHECK(dot.Handoff->Port == arena);
	demo.Follow(dot);
	CHECK(dot.World == "TeleportArena");

	demo.Host.Shutdown();
}
