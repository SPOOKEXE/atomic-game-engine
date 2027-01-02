// Who a person is to a server: the same number in every run, for the key their
// client proves, also when they come back before the old connection was given up.

#include <engine/assets/Signature.hpp>
#include <engine/core/Clock.hpp>
#include <engine/core/Name.hpp>
#include <engine/core/Paths.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/game/Game.hpp>
#include <engine/game/PlayerAccount.hpp>
#include <engine/game/PortalSession.hpp>
#include <engine/net/Transport.hpp>
#include <engine/replication/Connector.hpp>
#include <engine/scene/Registration.hpp>
#include <engine/scene/Services.hpp>
#include <engine/testing/Suite.hpp>
#include <engine/world/Universe.hpp>

#include <catch2/catch_test_macros.hpp>

#include <chrono>
#include <memory>
#include <optional>
#include <server/Server.hpp>
#include <string>
#include <thread>

TEST_SUITE_ID("server.player-accounts")
TEST_DEPENDS("server.host")
TEST_DEPENDS("engine.game.playeraccount")

namespace {
	using namespace engine;

	assets::SigningKey KeyOf(int seed) {
		std::array<std::byte, assets::SigningKey::SEED_BYTES> bytes{};
		bytes.fill(std::byte(seed));
		return std::move(*assets::SigningKey::FromSeed(bytes));
	}

	// A connection that asks for a player and reads what it gets.
	struct Visitor {
		std::unique_ptr<net::Transport> Socket = net::MakeUdpTransport(0);
		ecs::Store Replica{"player-accounts-replica"};
		std::optional<replication::Connector> Link;
		std::optional<game::PortalSessionMessage> Reply;
		bool Asked = false;

		Visitor(uint16_t port, const assets::SigningKey *key) {
			replication::ConnectorSettings settings;
			settings.ClientIdentity = key;
			Link.emplace(*Socket, net::Endpoint::LoopbackIPv4(port), core::Clock::Seconds(), settings);
			Link->OnUserMessage([this](std::span<const std::byte> bytes) {
				if (game::PortalSessionMessage message; game::DecodePortalSession(bytes, message))
					Reply = message;
			});
		}

		void Pump() {
			const double now = core::Clock::Seconds();
			Link->Poll(Replica, now);
			if (Link->Admitted() && !Asked) {
				game::PortalSessionMessage fresh;
				fresh.Attempt = 1;
				Asked = Link->SendUser(game::EncodePortalSession(fresh), now);
			}
			Link->Advance(now);
		}
	};

	struct House {
		server::Server Host;

		explicit House(const std::filesystem::path &path) {
			server::Options options;
			options.GamePath = path.string();
			options.Listening = true;
			options.MaximumTicks = 1;
			options.Unpaced = true;
			REQUIRE(Host.Initialise(options));
		}
		~House() {
			Host.Shutdown();
		}

		std::unique_ptr<Visitor> Visit(const assets::SigningKey *key) {
			return std::make_unique<Visitor>(Host.ListeningOn().Port, key);
		}

		// Runs until the last of them has its answer.
		void Until(std::initializer_list<Visitor *> visitors) {
			const double end = core::Clock::Seconds() + 20.0;
			while (!(*(visitors.end() - 1))->Reply && core::Clock::Seconds() < end) {
				for (Visitor *visitor : visitors)
					visitor->Pump();
				(void)Host.Run();
				std::this_thread::sleep_for(std::chrono::milliseconds(2));
			}
			REQUIRE((*(visitors.end() - 1))->Reply);
			REQUIRE((*(visitors.end() - 1))->Reply->Kind == game::PortalSessionKind::Ready);
		}

		int64_t IdOf(const Visitor &visitor) {
			int64_t id = -1;
			REQUIRE(Host.Enter([&](ecs::Store &store) {
				if (const auto *identity = store.Get<scene::PlayerIdentity>(visitor.Reply->Player))
					id = identity->UserId;
			}));
			return id;
		}

		size_t Players() {
			size_t count = 0;
			REQUIRE(Host.Enter([&](ecs::Store &store) { count = scene::PlayerCount(store); }));
			return count;
		}
	};
}

TEST_CASE("a person has the same user id in every run of a server", "[server][multiplayer]") {
	scene::RegisterSceneClasses();
	world::Universe authored;
	const auto world = authored.Create({.Name = core::Name("server.world")});
	authored.Enter(world, [](ecs::Store &store) { scene::InstallServices(store); });
	const auto path = core::Paths::Base() / "player-accounts.agame";
	std::string error;
	REQUIRE(game::SaveGame(authored, core::Name("player accounts"), path, error));

	const assets::SigningKey ann = KeyOf(21);
	const assets::SigningKey bob = KeyOf(22);
	const int64_t annId = game::UserIdOf(ann.Public());
	const int64_t bobId = game::UserIdOf(bob.Public());
	{
		House house(path);
		auto first = house.Visit(&ann);
		house.Until({first.get()});
		CHECK(house.IdOf(*first) == annId);
		auto second = house.Visit(&bob);
		house.Until({first.get(), second.get()});
		CHECK(house.IdOf(*second) == bobId);
		// Somebody with no key is a guest.
		auto third = house.Visit(nullptr);
		house.Until({first.get(), second.get(), third.get()});
		CHECK(house.IdOf(*third) == 1);
	}
	{
		// The next run, with the two in the other order.
		House house(path);
		auto second = house.Visit(&bob);
		house.Until({second.get()});
		CHECK(house.IdOf(*second) == bobId);
		auto first = house.Visit(&ann);
		house.Until({second.get(), first.get()});
		CHECK(house.IdOf(*first) == annId);

		// Ann's program dies without a word and she starts it again.
		auto back = house.Visit(&ann);
		house.Until({second.get(), back.get()});
		CHECK(house.IdOf(*back) == annId);
		CHECK(house.Players() == 2);

		// Two programs that share a key both go on, and only one is Ann.
		auto twin = house.Visit(&ann);
		house.Until({second.get(), back.get(), twin.get()});
		CHECK(house.IdOf(*twin) < scene::FIRST_PROVED_USER_ID);
		CHECK(house.IdOf(*back) == annId);
		CHECK(house.Players() == 3);
	}
	std::filesystem::remove(path);
}
