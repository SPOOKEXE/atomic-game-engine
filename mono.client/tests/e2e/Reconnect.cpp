// A player drops off a server and rejoins: a real `client::Client` against
// in-process listeners.
//
// Disconnected and redialled several times, each cycle must hand back what the
// last one took: the replicated world, the server's slot, and the GPU and heap
// memory its content used. Teleported to a server that then dies, the client
// must come home to the one it was first pointed at.

#include <engine/assets/Signature.hpp>
#include <engine/core/Clock.hpp>
#include <engine/core/HeapProfile.hpp>
#include <engine/core/Paths.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/game/Play.hpp>
#include <engine/game/PortalSession.hpp>
#include <engine/net/Endpoint.hpp>
#include <engine/net/Transport.hpp>
#include <engine/replication/Defaults.hpp>
#include <engine/replication/Listener.hpp>
#include <engine/scene/Part.hpp>
#include <engine/scene/Registration.hpp>
#include <engine/scene/Services.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_test_macros.hpp>

#include <array>
#include <chrono>
#include <client/Client.hpp>
#include <client/Options.hpp>
#include <cstddef>
#include <filesystem>
#include <functional>
#include <memory>
#include <span>
#include <string>
#include <utility>
#include <vector>

TEST_SUITE_ID("client.e2e.reconnect")
TEST_TIER("e2e")
TEST_DEPENDS("engine.replication.endtoend")
TEST_DEPENDS("engine.net.transport")
TEST_DEPENDS("engine.core.heapprofile")

namespace {
	using namespace engine;

	// One authority world served over loopback UDP, stepped by hand.
	struct Authority {
		ecs::Store World{"reconnect.authority"};
		std::unique_ptr<net::Transport> Socket;
		std::optional<assets::SigningKey> Identity;
		std::unique_ptr<replication::Listener> Listener;
		uint64_t Tick = 0;
		// Players this server was asked to admit, by how they asked.
		int FreshJoins = 0;
		int Claims = 0;
		// Messages waiting for room on their client's link.
		std::vector<std::pair<replication::ClientId, std::vector<std::byte>>> Outbox;
		replication::ClientId Latest;

		// @param seedByte Which identity this server holds.
		explicit Authority(uint8_t seedByte = 71) {
			scene::EnsureClassTree();
			scene::RegisterSceneComponents();
			scene::RegisterSceneClasses();
			const ecs::Entity workspace = scene::InstallServices(World);
			REQUIRE(workspace != ecs::NULL_ENTITY);
			for (int index = 0; index < 32; index++) {
				scene::PartDesc part;
				part.Frame = core::CFrame(core::Vector3{float(index) * 3.0f, 0, -10});
				part.Size = {2, 2, 2};
				const ecs::Entity made = scene::MakePart(World, part);
				REQUIRE(made != ecs::NULL_ENTITY);
				REQUIRE(World.SetParent(made, workspace));
			}

			std::array<std::byte, assets::SigningKey::SEED_BYTES> seed{};
			seed.fill(std::byte{seedByte});
			Identity = assets::SigningKey::FromSeed(seed);
			REQUIRE(Identity);

			Socket = net::MakeUdpTransport(0);
			REQUIRE(Socket);
			replication::ListenerSettings settings;
			settings.Quic.Connection.Tls.Seed = seed;
			settings.Quic.Connection.Tls.HasSeed = true;
			// The shorter of the two ends' timeouts holds, so a test that kills
			// this server does not wait out the default twenty seconds.
			settings.Quic.Connection.IdleTimeoutMilliseconds = 2000;
			Listener = std::make_unique<replication::Listener>(*Socket, settings);
			Listener->SetIdentity(&*Identity);
			for (const auto &component : replication::DefaultReplicatedComponents()) {
				Listener->Authority().Replicate(
					core::Name(component.Name), component.Detection, component.Resource
				);
				if (!component.Suppressor.empty())
					Listener->Authority().SuppressWhenTagged(
						core::Name(component.Name), core::Name(component.Suppressor)
					);
			}
			Listener->OnUserMessage([this](replication::ClientId client, std::span<const std::byte> bytes) {
				game::PortalSessionMessage admission;
				game::TeleportClaim claim;
				const bool fresh = game::DecodePortalSession(bytes, admission) &&
								   admission.Kind == game::PortalSessionKind::Fresh;
				const bool claimed = game::DecodeTeleportClaim(bytes, claim);
				if (!fresh && !claimed) return;
				(fresh ? FreshJoins : Claims)++;
				Latest = client;
				game::PortalSessionMessage ready;
				ready.Kind = game::PortalSessionKind::Ready;
				ready.Attempt = 1;
				ready.Player = ecs::Entity{1};
				ready.World = "reconnect.authority";
				Outbox.emplace_back(client, game::EncodePortalSession(ready));
			});
		}

		void Pump() {
			const double now = core::Clock::Seconds();
			Listener->Poll(now);
			std::erase_if(Outbox, [&](const auto &message) {
				return Listener->SendTo(message.first, message.second, now);
			});
			Listener->Advance(now);
			Listener->ClearInputs();
			World.ClearChanges();
			Listener->Publish(World, ++Tick, now);
			Listener->Flush(now);
		}

		std::string Address() const {
			return net::Endpoint::LoopbackIPv4(Socket->Local().Port).Text();
		}
	};

	// Points assets at the build tree's own copy, which other suites may have
	// redirected, and puts the previous choice back.
	struct BuildAssets {
		std::filesystem::path Previous = core::Paths::Assets();
		BuildAssets() {
			core::Paths::SetAssetsOverride(core::Paths::Base());
		}
		~BuildAssets() {
			core::Paths::SetAssetsOverride(Previous);
		}
	};

	// Steps both sides until `done` holds, at most `steps` times.
	bool StepUntil(client::Client &player, Authority &server, const std::function<bool()> &done, int steps) {
		for (int step = 0; step < steps; step++) {
			if (done()) return true;
			server.Pump();
			player.Step();
		}
		return done();
	}
}

TEST_CASE("[client] repeated disconnects release the session each time", "[client][reconnect]") {
	BuildAssets assets;
	Authority server;
	client::Client player;
	client::Options options;
	options.Headless = true;
	options.Width = 96;
	options.Height = 64;
	options.Uncapped = true;
	options.MaximumFrameRate = 0;
	options.ConnectAddress = server.Address();
	options.ServerKey = server.Identity->Public().ToHex();
	options.ReconnectAttempts = 0;
	// The local world beside the session runs an empty scene. The default demo
	// moves hundreds of parts by script, and its physics index and script heap
	// keep growing to their high-water marks for several cycles, which would be
	// measured here as heap the session failed to release.
	options.ScriptPath = (core::Paths::Base().parent_path() / "assets/examples/scripts/Empty.luau").string();
	REQUIRE(player.Initialise(options));

	const auto joined = [&] { return player.Server() != nullptr && player.Server()->Joined(); };
	const auto released = [&] { return server.Listener->Count() == 0; };

	REQUIRE(StepUntil(player, server, joined, 2000));
	const size_t connectedWorlds = player.WorldCount();

	// The renderer fills its three retained scene frames lazily, one per cycle
	// here, so memory is compared only once that fixed ring is full.
	constexpr int WARM_CYCLES = 3;
	constexpr int CYCLES = WARM_CYCLES + 4;
	uint64_t settledGpuBytes = 0;
	int64_t settledHeapBytes = 0;
	for (int cycle = 0; cycle < CYCLES; cycle++) {
		INFO("cycle " << cycle);
		player.Disconnect();
		CHECK(player.Server() == nullptr);
		CHECK(player.WorldCount() == connectedWorlds - 1);
		// The QUIC goodbye frees the slot without waiting out the idle timeout.
		CHECK(StepUntil(player, server, released, 200));
		const auto gpu = player.GpuMemory();
		INFO(
			"buffers " << gpu.Buffers << "/" << gpu.BufferBytes << " transfer " << gpu.TransferBuffers << "/"
					   << gpu.TransferBufferBytes << " textures " << gpu.Textures << "/" << gpu.TextureBytes
		);
		const int64_t heapBytes = core::HeapProfile::Totals().LiveBytes;
		if (cycle == WARM_CYCLES - 1) {
			settledGpuBytes = gpu.LiveBytes;
			settledHeapBytes = heapBytes;
		} else if (cycle >= WARM_CYCLES) {
			CHECK(gpu.LiveBytes == settledGpuBytes);
			// Settled heap holds still from cycle to cycle. A module-level map
			// that keeps an entry per closed world grows by a few hundred bytes
			// a cycle, which this catches by the second or third.
			if (core::HeapProfile::IsCompiledIn()) CHECK(heapBytes - settledHeapBytes < 1024);
		}

		REQUIRE(player.Connect(server.Address()));
		REQUIRE(StepUntil(player, server, joined, 2000));
		CHECK(player.WorldCount() == connectedWorlds);
		CHECK(server.Listener->Count() == 1);
	}

	// Shutdown says goodbye too, so the server does not hold a dead slot.
	player.Shutdown();
	for (int step = 0; step < 200 && !released(); step++)
		server.Pump();
	CHECK(released());
}

TEST_CASE("[client] a lost teleport destination sends the client home", "[client][reconnect][home]") {
	BuildAssets assets;
	Authority home(71);
	auto away = std::make_unique<Authority>(uint8_t{72});
	client::Client player;
	client::Options options;
	options.Headless = true;
	options.Width = 96;
	options.Height = 64;
	options.Uncapped = true;
	options.MaximumFrameRate = 0;
	options.ConnectAddress = home.Address();
	options.ServerKey = home.Identity->Public().ToHex();
	options.ReconnectAttempts = 1;
	options.ScriptPath = (core::Paths::Base().parent_path() / "assets/examples/scripts/Empty.luau").string();
	REQUIRE(player.Initialise(options));

	// A dead server is noticed by timeouts, so these waits are wall clock. The
	// limits only bound a failure.
	const auto until = [&](const std::function<bool()> &done, std::chrono::seconds limit) {
		const auto deadline = std::chrono::steady_clock::now() + limit;
		while (!done() && std::chrono::steady_clock::now() < deadline) {
			home.Pump();
			if (away) away->Pump();
			player.Step();
		}
		return done();
	};
	const auto joined = [&] { return player.Server() != nullptr && player.Server()->Joined(); };

	REQUIRE(until([&] { return home.FreshJoins == 1 && joined(); }, std::chrono::seconds(30)));
	game::TeleportHandoff handoff;
	handoff.Place = "away";
	handoff.Token = std::string(64, 'a');
	handoff.Port = away->Socket->Local().Port;
	handoff.Address = "127.0.0.1";
	handoff.Identity = away->Identity->Public();
	home.Outbox.emplace_back(home.Latest, game::EncodeTeleportHandoff(handoff));
	REQUIRE(until([&] { return away->Claims == 1 && joined(); }, std::chrono::seconds(30)));
	CHECK(away->FreshJoins == 0);

	// The machine goes without a goodbye. Its redial is never answered, and the
	// client is admitted at home again, whose pin differs from the one it held.
	away.reset();
	REQUIRE(until([&] { return home.FreshJoins == 2 && joined(); }, std::chrono::seconds(60)));
	CHECK(home.Claims == 0);

	// A server the person chose is home from then on: losing that one ends
	// disconnected and never returns to the old one.
	away = std::make_unique<Authority>(uint8_t{71});
	REQUIRE(player.Connect(away->Address()));
	REQUIRE(until([&] { return away->FreshJoins == 1 && joined(); }, std::chrono::seconds(30)));
	away.reset();
	// The pause before a redial is one second, so three without a connection is
	// a client that has stopped.
	auto connectedAt = std::chrono::steady_clock::now();
	CHECK(until(
		[&] {
			const auto now = std::chrono::steady_clock::now();
			if (player.Server() != nullptr) connectedAt = now;
			return now - connectedAt > std::chrono::seconds(3);
		},
		std::chrono::seconds(60)
	));
	CHECK(home.FreshJoins == 2);

	player.Shutdown();
}
