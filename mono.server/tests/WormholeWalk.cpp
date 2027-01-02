// A player walks through a square cross-world doorway on a floor level with
// its opening, from one product server to another, and walks back.

#include "fixtures/RouteAddresses.hpp"

#include <engine/core/Clock.hpp>
#include <engine/core/Paths.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/game/Game.hpp>
#include <engine/game/Play.hpp>
#include <engine/game/PortalSession.hpp>
#include <engine/game/ViewerLocale.hpp>
#include <engine/replication/Connector.hpp>
#include <engine/scene/Registration.hpp>
#include <engine/scene/Services.hpp>
#include <engine/scene/characters/Characters.hpp>
#include <engine/scene/characters/Controls.hpp>
#include <engine/scene/portals/WormholeRider.hpp>
#include <engine/script/Instances.hpp>
#include <engine/script/PortalTransfer.hpp>
#include <engine/script/SourceCache.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>

#include <algorithm>
#include <server/Server.hpp>
#include <thread>

TEST_SUITE_ID("server.wormholewalk")
TEST_DEPENDS("server.host")

namespace {
	// How long to pump for something another server process has to do. Counted in real
	// time, because on a busy machine a number of loops says nothing about how far the
	// other process got. Only a fault uses it up.
	struct Patience {
		static constexpr double SECONDS = 60.0;
		double Until = engine::core::Clock::Seconds() + SECONDS;

		bool Left() const {
			return engine::core::Clock::Seconds() < Until;
		}
	};
}

TEST_CASE(
	"player walks through a cross-world doorway between product servers and back with its transferred rig",
	"[server][wormhole-product-walk]"
) {
	using namespace engine;
	const double worldTickRate = GENERATE(30.0, 60.0, 144.0, 240.0);
	// Ticks covering ten seconds of walking, one world tick per pump.
	const int walkTicks = int(10.0 * worldTickRate);
	CAPTURE(worldTickRate);
	const auto program = core::Paths::Base().parent_path() / "server" / core::Paths::Program("server");
	if (!std::filesystem::exists(program)) SKIP("the server program was not built");
	const auto path = core::Paths::Base() / "wormhole-product-walk.agame";
	// A 6 by 8 square doorway with a 1 mm throat standing on each world's
	// floor, the opening's bottom level with the floor's top. Each world's
	// real mouth names a stand-in where the other world's mouth is: the source
	// mouth at x = 0, the destination's at x = 20, both at z = -3.
	const std::string sceneSource = R"(
local floor = Instance.new("Part")
floor.Anchored = true
floor.Size = Vector3.new(100, 2, 100)
floor.Position = Vector3.new(0, -1, 0)
floor.Parent = workspace
local isDestination = game.JobId == "walk.destination"
local standIn = Instance.new("Wormhole")
standIn.Name = "Beyond"
standIn.CFrame = CFrame.new(isDestination and 0 or 20, 4, -3)
standIn.Parent = workspace
local mouth = Instance.new("Wormhole")
mouth.Name = "Doorway"
mouth.CFrame = CFrame.new(isDestination and 20 or 0, 4, -3)
mouth.Shape = Enum.WormholeShape.Box
mouth.Size = Vector3.new(3, 4, 0.05)
mouth.Depth = 0.001
mouth.Softness = 0.001
mouth.DestinationWorld = isDestination and "server.world" or "walk.destination"
mouth.Destination = standIn
mouth.Parent = workspace
)";
	scene::RegisterSceneClasses();
	script::RegisterScriptComponents();
	world::Universe authored;
	for (const auto *name : {"server.world", "walk.destination"}) {
		const auto id = authored.Create({.Name = core::Name(name), .TickRate = worldTickRate});
		authored.Enter(id, [&](ecs::Store &store) {
			scene::InstallServices(store);
			script::SourceCache programs;
			programs.Set(core::Name("walk.luau"), sceneSource);
			store.SetResource(programs);
			REQUIRE(store.SetParent(
				script::MakeScript(store, "walk.luau", "Walk"), store.FindFirstRoot("ServerScriptService")
			));
		});
	}
	std::string saveError;
	REQUIRE(game::SaveGame(authored, core::Name("wormhole walk"), path, saveError));
	server::Options options;
	options.GamePath = path.string();
	options.HostProgram = program;
	options.RemoteWorlds = {"walk.destination"};
	options.Listening = true;
	options.Transport = GENERATE(net::WireMode::Datagram, net::WireMode::Quic);
	CAPTURE(options.Transport);
	options.DataStoreRoot = core::Paths::Base() / "wormhole-product-walk-store";
	std::error_code ignored;
	std::filesystem::remove_all(options.DataStoreRoot, ignored);
	options.MaximumTicks = 1;
	options.Unpaced = true;
	server::Server host;
	REQUIRE(host.Initialise(options));
	// As if this server were on another machine than the driver and the far one
	// on the driver's. Routes carry these; the test still dials loopback.
	server::RouteAddresses::Set(host, "198.51.100.4", "203.0.113.7");
	std::array<std::byte, assets::SigningKey::SEED_BYTES> seed{};
	seed.fill(std::byte{31});
	const auto identity = assets::SigningKey::FromSeed(seed);
	REQUIRE(identity);
	struct Peer {
		std::unique_ptr<net::Transport> Socket;
		std::unique_ptr<replication::Connector> Link;
		ecs::Store Replica{"wormhole-walk-replica"};
		std::vector<game::PortalSessionMessage> Replies;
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
			if (game::DecodePortalSession(bytes, message)) received->Replies.push_back(std::move(message));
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
		// Starting the far server holds the host for seconds.
		now = core::Clock::Seconds();
		for (auto &peer : peers)
			peer->Link->Poll(peer->Replica, now);
		std::this_thread::sleep_for(std::chrono::milliseconds(1));
	};
	const auto admitted = [&](Peer &peer) {
		for (const Patience wait; wait.Left() && !peer.Link->Admitted();)
			pump();
		REQUIRE(peer.Link->Admitted());
	};
	const auto exchange = [&](Peer &peer,
							  game::PortalSessionMessage request,
							  game::PortalSessionKind expected) {
		const auto bytes = game::EncodePortalSession(request);
		bool sent = false;
		for (const Patience wait; wait.Left() && !sent;) {
			sent = peer.Link->SendUser(bytes, now);
			pump();
		}
		REQUIRE(sent);
		// Few turns say the machine was busy, many that the answer was lost.
		size_t turns = 0;
		for (const Patience wait; wait.Left(); ++turns) {
			for (const auto &reply : peer.Replies) {
				if (reply.Attempt != request.Attempt) continue;
				if (reply.Kind == game::PortalSessionKind::Refused) {
					INFO(reply.Diagnostic);
					REQUIRE(reply.Kind == expected);
				}
				if (reply.Kind == expected) return reply;
			}
			pump();
		}
		FAIL(
			"no answer of kind " << int(expected) << " to a request of kind " << int(request.Kind) << " in "
								 << Patience::SECONDS << " s and " << turns << " turns of the host"
		);
		return game::PortalSessionMessage{};
	};
	auto &source = connect(host.ListeningOn().Port);
	admitted(source);
	game::PortalSessionMessage fresh;
	fresh.Attempt = 1;
	const auto joined = exchange(source, fresh, game::PortalSessionKind::Ready);
	REQUIRE(host.Enter([&](ecs::Store &store) {
		const auto *rig = store.Get<scene::Character>(scene::CharacterOf(store, joined.Player));
		REQUIRE(rig);
		store.GetMutable<scene::Humanoid>(rig->Humanoid)->Health = 23;
	}));
	game::PortalSessionMessage offer;
	// Stamped with the possession the authority granted at the join, as the
	// client's replica would stamp it.
	game::MoveInput walking{{0, 0, -1}, false};
	REQUIRE(host.Enter([&](ecs::Store &store) {
		walking.PossessionRevision = scene::PossessionRevisionOf(store, joined.Player);
	}));
	const auto walk = game::EncodeMoveInput(walking);
	for (int tick = 0; tick < walkTicks && offer.Kind != game::PortalSessionKind::Transfer; ++tick) {
		(void)source.Link->Submit(source.Link->Applied(), walk, now);
		pump();
		for (const auto &reply : source.Replies)
			if (reply.Kind == game::PortalSessionKind::Transfer) offer = reply;
	}
	host.Enter([&](ecs::Store &store) {
		const auto *rig = store.Get<scene::Character>(scene::CharacterOf(store, joined.Player));
		REQUIRE(rig);
		const auto position = store.Get<scene::Transform>(rig->Root)->Frame.Position;
		const auto *humanoid = store.Get<scene::Humanoid>(rig->Humanoid);
		const auto receipt = script::PortalTransferOfPlayer(store, joined.Player);
		CAPTURE(position.X, position.Y, position.Z, humanoid->MoveDirection.Z);
		const auto *riding = store.Get<scene::WormholeRider>(rig->Root);
		const double throatW = riding != nullptr ? riding->Position[3] : 0.0;
		CAPTURE(riding != nullptr, throatW);
		INFO((receipt ? receipt->Diagnostic : "no transfer receipt"));
		const auto stage = receipt ? static_cast<int>(receipt->Stage) : -1;
		CAPTURE(stage);
		for (const auto &reply : source.Replies)
			if (reply.Kind == game::PortalSessionKind::Refused) FAIL(reply.Diagnostic);
		REQUIRE(offer.Kind == game::PortalSessionKind::Transfer);
	});
	CHECK(offer.Claim.Destination == "walk.destination");
	CHECK(offer.Port != 0);
	CHECK(offer.Address == "203.0.113.7");
	CHECK_FALSE(offer.Identity.IsZero());
	// The advisory route warmed on the way names the same endpoint, or the
	// client could not promote it.
	const auto approach = std::find_if(source.Replies.begin(), source.Replies.end(), [](const auto &reply) {
		return reply.Kind == game::PortalSessionKind::Approach;
	});
	REQUIRE(approach != source.Replies.end());
	CHECK(approach->Port == offer.Port);
	CHECK(approach->Address == offer.Address);
	game::PortalSessionMessage proceed;
	proceed.Kind = game::PortalSessionKind::Proceed;
	proceed.Attempt = offer.Attempt;
	proceed.Claim = offer.Claim;
	auto &destination = connect(offer.Port, offer.Identity);
	admitted(destination);
	// A client speaks as soon as it is admitted; a silent one has its join held
	// for the player it may be about to ask for.
	REQUIRE(destination.Link->SendUser(game::EncodeViewerLocale("en"), now));
	for (const Patience wait; wait.Left() && !destination.Link->Joined();)
		pump();
	REQUIRE(destination.Link->Joined());
	(void)exchange(source, proceed, game::PortalSessionKind::Crossed);
	REQUIRE(host.Enter([&](ecs::Store &store) { CHECK_FALSE(store.Alive(joined.Player)); }));
	constexpr uint64_t retainedInputTick = 900000;
	REQUIRE(source.Link->Submit(retainedInputTick, game::EncodeMoveInput({{}, false}), now));
	bool stampAcknowledged = false;
	for (const Patience wait; wait.Left() && !stampAcknowledged;) {
		pump();
		host.Enter([&](ecs::Store &store) {
			const auto receipt = script::PortalTransferOfPlayer(store, joined.Player);
			stampAcknowledged =
				receipt && receipt->AcknowledgedInputTick == retainedInputTick && receipt->Motion &&
				receipt->Motion->InputTick == retainedInputTick &&
				receipt->Motion->DestinationIncarnation == offer.Claim.DestinationIncarnation &&
				receipt->Motion->DestinationTick != 0;
		});
	}
	REQUIRE(stampAcknowledged);
	const auto receivedMotion = [&] {
		return std::any_of(source.Replies.begin(), source.Replies.end(), [&](const auto &message) {
			return message.Kind == game::PortalSessionKind::Motion && message.Attempt == offer.Attempt &&
				   message.Claim == offer.Claim && message.Motion &&
				   message.Motion->InputTick == retainedInputTick;
		});
	};
	for (const Patience wait; wait.Left() && !receivedMotion();)
		pump();
	REQUIRE(receivedMotion());

	game::PortalSessionMessage resume = proceed;
	resume.Kind = game::PortalSessionKind::Resume;
	const auto ready = exchange(destination, resume, game::PortalSessionKind::Ready);
	CHECK(ready.World == "walk.destination");
	for (const Patience wait;
		 wait.Left() &&
		 !destination.Replica.Has<scene::Character>(scene::CharacterOf(destination.Replica, ready.Player));)
		pump();
	const auto *rig =
		destination.Replica.Get<scene::Character>(scene::CharacterOf(destination.Replica, ready.Player));
	REQUIRE(rig);
	const auto *humanoid = destination.Replica.Get<scene::Humanoid>(rig->Humanoid);
	REQUIRE(humanoid);
	CHECK(humanoid->Health == 23);
	resume.Kind = game::PortalSessionKind::Commit;
	const auto committed = exchange(destination, resume, game::PortalSessionKind::Committed);
	CHECK(committed.Player == ready.Player);
	CHECK(scene::PlayerCount(destination.Replica) == 1);
	game::PortalSessionMessage returnOffer;
	game::MoveInput returning{{0, 0, 1}, false};
	returning.PossessionRevision = scene::PossessionRevisionOf(destination.Replica, committed.Player);
	const auto returnWalk = game::EncodeMoveInput(returning);
	for (int tick = 0; tick < walkTicks && returnOffer.Kind != game::PortalSessionKind::Transfer; ++tick) {
		(void)destination.Link->Submit(destination.Link->Applied(), returnWalk, now);
		pump();
		for (const auto &reply : destination.Replies) {
			if (reply.Kind == game::PortalSessionKind::Refused) FAIL(reply.Diagnostic);
			if (reply.Kind == game::PortalSessionKind::Transfer) returnOffer = reply;
		}
	}
	REQUIRE(returnOffer.Kind == game::PortalSessionKind::Transfer);
	CHECK(returnOffer.Claim.Destination == "server.world");
	CHECK(returnOffer.Port == host.ListeningOn().Port);
	// Stamped here as the destination, and forwarded whole by the far server.
	CHECK(returnOffer.Address == "198.51.100.4");
	const auto returnApproach =
		std::find_if(destination.Replies.begin(), destination.Replies.end(), [](const auto &reply) {
			return reply.Kind == game::PortalSessionKind::Approach;
		});
	REQUIRE(returnApproach != destination.Replies.end());
	CHECK(returnApproach->Address == returnOffer.Address);
	proceed.Attempt = returnOffer.Attempt;
	proceed.Claim = returnOffer.Claim;
	auto &returned = connect(returnOffer.Port, returnOffer.Identity);
	admitted(returned);
	REQUIRE(returned.Link->SendUser(game::EncodeViewerLocale("en"), now));
	for (const Patience wait; wait.Left() && !returned.Link->Joined();)
		pump();
	REQUIRE(returned.Link->Joined());
	(void)exchange(destination, proceed, game::PortalSessionKind::Crossed);
	// The body turns round before its client has claimed it, steered through the
	// world it left, and is sealed for the way back while nobody can be asked.
	std::optional<script::PortalTransferReceipt> turned;
	for (int tick = 0;
		 tick < walkTicks && (!turned || turned->Stage != script::PortalTransferStage::Prepared);
		 ++tick) {
		(void)destination.Link->Submit(destination.Link->Applied(), walk, now);
		pump();
		host.Enter([&](ecs::Store &store) {
			turned = script::PortalTransferOfPlayer(
				store, script::PortalTransferPlayer(store, returnOffer.Claim.Transfer)
			);
		});
	}
	REQUIRE(turned);
	REQUIRE(turned->Stage == script::PortalTransferStage::Prepared);
	resume = proceed;
	resume.Kind = game::PortalSessionKind::Resume;
	const auto returnedReady = exchange(returned, resume, game::PortalSessionKind::Ready);
	CHECK(returnedReady.World == "server.world");
	for (const Patience wait;
		 wait.Left() &&
		 !returned.Replica.Has<scene::Character>(scene::CharacterOf(returned.Replica, returnedReady.Player));)
		pump();
	ecs::Entity authorityCharacter{};
	host.Enter([&](ecs::Store &store) {
		authorityCharacter = scene::CharacterOf(store, returnedReady.Player);
		REQUIRE(store.Has<scene::Character>(authorityCharacter));
	});
	const auto replicaCharacter = scene::CharacterOf(returned.Replica, returnedReady.Player);
	CAPTURE(
		authorityCharacter.Id,
		replicaCharacter.Id,
		returnedReady.Player.Id,
		returned.Replica.Alive(authorityCharacter),
		returned.Replica.ComponentsOf(authorityCharacter).size()
	);
	REQUIRE(returned.Replica.Has<scene::Character>(replicaCharacter));
	resume.Kind = game::PortalSessionKind::Commit;
	const auto returnedCommit = exchange(returned, resume, game::PortalSessionKind::Committed);
	CHECK(returnedCommit.Player == returnedReady.Player);
	// Now that it has a client, the client is offered that crossing. Turning it
	// down gives the body back to this world.
	game::PortalSessionMessage lateOffer;
	for (int tick = 0; tick < walkTicks && lateOffer.Kind != game::PortalSessionKind::Transfer; ++tick) {
		pump();
		for (const auto &reply : returned.Replies)
			if (reply.Kind == game::PortalSessionKind::Transfer) lateOffer = reply;
	}
	REQUIRE(lateOffer.Kind == game::PortalSessionKind::Transfer);
	CHECK(lateOffer.Claim.Transfer == turned->Id);
	game::PortalSessionMessage stay;
	stay.Kind = game::PortalSessionKind::Refused;
	stay.Attempt = lateOffer.Attempt;
	stay.Claim = lateOffer.Claim;
	stay.Diagnostic = "staying";
	REQUIRE(returned.Link->SendUser(game::EncodePortalSession(stay), now));
	bool held = true;
	for (const Patience wait; wait.Left() && held;) {
		pump();
		host.Enter([&](ecs::Store &store) {
			const auto *rig = store.Get<scene::Character>(scene::CharacterOf(store, returnedReady.Player));
			REQUIRE(rig);
			const auto *rider = store.Get<scene::WormholeRider>(rig->Root);
			held = rider != nullptr && rider->Sealed;
		});
	}
	CHECK_FALSE(held);
	for (const Patience wait; wait.Left() && destination.Replica.Alive(ready.Player);)
		pump();
	CHECK_FALSE(destination.Replica.Alive(ready.Player));
	CHECK(scene::PlayerCount(destination.Replica) == 0);
	REQUIRE(host.Enter([&](ecs::Store &store) {
		const auto *returnedRig =
			store.Get<scene::Character>(scene::CharacterOf(store, returnedReady.Player));
		REQUIRE(returnedRig);
		CHECK(store.Get<scene::Humanoid>(returnedRig->Humanoid)->Health == 23);
		CHECK(scene::PlayerCount(store) == 1);
	}));
	host.Shutdown();
}
