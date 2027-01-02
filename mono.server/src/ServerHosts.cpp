// Hosts on other machines: how this process joins a driver, how a driver lets
// one in, and how a host builds a world it is given while it runs.

#include "ProjectWorlds.hpp"

#include <engine/core/Bytes.hpp>
#include <engine/core/Clock.hpp>
#include <engine/core/Log.hpp>
#include <engine/core/Metrics.hpp>
#include <engine/core/Profiling.hpp>
#include <engine/core/SecureWipe.hpp>
#include <engine/core/Version.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/game/Play.hpp>
#include <engine/orchestration/Join.hpp>
#include <engine/scene/Services.hpp>
#include <engine/scene/characters/Characters.hpp>
#include <engine/scene/streaming/ShardPassenger.hpp>
#include <engine/scene/streaming/WorldShard.hpp>
#include <engine/script/PortalTransfer.hpp>
#include <engine/script/Teleport.hpp>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <network/SessionKey.hpp>
#include <server/Server.hpp>
#include <server/Simulation.hpp>
#include <span>
#include <thread>
#include <vector>

namespace server {
	using namespace engine;

	namespace {
		// How long a host keeps trying a driver that is not up, or that still has
		// this host's last connection open.
		constexpr double JOIN_SECONDS = 30.0;

		// Names this process gives the hosts it starts.
		constexpr std::string_view LOCAL_PREFIX = "host.";

		// Under a label of its own, so the key text a session was also made
		// private with does not become one secret doing two jobs.
		std::optional<orchestration::HostSecret> SecretOf(std::string_view text) {
			const auto key = network::SessionKey::FromText(text);
			if (!key) return std::nullopt;
			constexpr std::string_view LABEL = "atomic host join v1";
			return key->Tag(std::as_bytes(std::span(LABEL.data(), LABEL.size())));
		}

		// Empty for an address only this machine can use, which is how every
		// route says "the machine you are already on".
		std::string Reachable(std::string address) {
			const bool loopback = address.starts_with("127.") || address == "::1";
			return loopback ? std::string() : address;
		}

		// Everybody who was in a saved world was connected to the host that saved
		// it, so nobody is coming back as the player that is in it.
		void RemovePlayers(ecs::Store &store) {
			std::vector<ecs::Entity> players;
			if (const ecs::Entity service = scene::PlayersOf(store); service != ecs::NULL_ENTITY) {
				store.EachChild(service, [&](ecs::Entity child) {
					// A copy goes when the shard that has the player says so.
					if (store.IsA(child, scene::PlayerClass()) && scene::IsHere(store, child))
						players.push_back(child);
				});
			}
			for (const ecs::Entity player : players) {
				(void)scene::RemoveCharacter(store, player);
				store.DestroyInstance(player);
			}
		}
	}

	bool Server::CheckHostOptions() {
		const bool joins = !Settings.JoinAddress.empty();
		if (!std::isfinite(Settings.CheckpointSeconds) || Settings.CheckpointSeconds < 0.0) {
			ENGINE_ERROR("--checkpoint-seconds must be zero or more");
			return false;
		}
		if (joins || IsHost()) {
			// A host shares its driver's settings file when they share a machine,
			// and the driver half of it is not for the host.
			Settings.AcceptHostsPort = -1;
		}
		if (Settings.AwaitGrants && !IsHost()) {
			ENGINE_ERROR("--await-grants is for a supervised host and needs --host");
			return false;
		}
		if (!joins && Settings.AcceptHostsPort < 0) {
			return true;
		}

		if (!SecretOf(Settings.HostKey)) {
			ENGINE_ERROR(
				"a driver and the hosts that join it need the same --host-key, 64 hex characters of random "
				"bytes"
			);
			return false;
		}
		if (joins) {
			if (!IsHost() || Settings.HostName.starts_with(LOCAL_PREFIX)) {
				ENGINE_ERROR(
					"--join needs --host with a name for this host that does not start with '{}'",
					LOCAL_PREFIX
				);
				return false;
			}
			if (!Settings.HostWorlds.empty()) {
				ENGINE_ERROR(
					"a host that joins is given its worlds, so --join and --world exclude each other"
				);
				return false;
			}
			if (!Settings.HostAddress.empty() && !game::IsNumericAddress(Settings.HostAddress)) {
				ENGINE_ERROR("--host-address '{}' is not a numeric address", Settings.HostAddress);
				return false;
			}
			Settings.AwaitGrants = true;
			return true;
		}

		if (Settings.AcceptHostsPort > 65535) {
			ENGINE_ERROR("--accept-hosts takes a port between 0 and 65535");
			return false;
		}
		if (Settings.Worlds != 1 || Settings.RemoteWorlds.empty()) {
			ENGINE_ERROR(
				"--accept-hosts needs a --remote-world for each world the hosts run, and no --worlds"
			);
			return false;
		}
		return true;
	}

	bool Server::JoinAsHost() {
		if (IsProject(Settings.GamePath)) {
			// Read once here for its identity, which the driver asks for before
			// it says at what rate and in which universe to build anything.
			world::Universe scratch;
			game::GameInfo info;
			if (!LoadProjectWorlds(scratch, Settings.GamePath, info)) return false;
			auto documents = WorldDocuments(scratch);
			if (!documents) return false;
			GrantDocuments = std::move(*documents);
			// A host that would cut the world elsewhere is another game too.
			ContentIdentity = IdentityOf(GrantDocuments, Settings.SplitWorld);
		} else {
			const auto identity = IdentityOfScene(Settings.GamePath, Settings.Entities);
			if (!identity) return false;
			ContentIdentity = *identity;
		}

		orchestration::HostOffer offer;
		offer.Name = Settings.HostName;
		offer.Version = core::Version();
		offer.ContentDigest = ContentIdentity;
		offer.Capacity = Settings.Listening ? 1u : std::max(Settings.WorldsPerHost, 1u);
		offer.Listening = Settings.Listening;

		auto secret = *SecretOf(Settings.HostKey);
		std::optional<orchestration::JoinedDriver> joined;
		std::string said;
		const double giveUpAt = core::Clock::Seconds() + JOIN_SECONDS;
		for (;;) {
			std::string error;
			joined = orchestration::JoinDriver(Settings.JoinAddress, secret, offer, 5.0, error);
			if (joined || core::Clock::Seconds() >= giveUpAt) break;
			if (error != said) {
				ENGINE_WARN("host '{}' has not joined yet: {}", Settings.HostName, error);
				said = error;
			}
			std::this_thread::sleep_for(std::chrono::seconds(1));
		}
		core::SecureWipe(secret);
		if (!joined) {
			ENGINE_ERROR("host '{}' could not join a driver at {}", Settings.HostName, Settings.JoinAddress);
			return false;
		}

		// One universe has one set of rates, and the driver is where they are
		// written down.
		const orchestration::HostWelcome &terms = joined->Terms;
		if (terms.TickRate <= 0.0) {
			ENGINE_ERROR("the driver at {} sent no usable tick rate", Settings.JoinAddress);
			return false;
		}
		Settings.TickRate = terms.TickRate;
		Settings.PhysicsTickRate = terms.PhysicsTickRate;
		Settings.ReplicationTickRate = terms.ReplicationTickRate;
		Settings.WallClock = terms.WallClock;
		Settings.CheckpointSeconds = std::max(terms.CheckpointSeconds, 0.0);
		Settings.HostTickExchange = terms.CoordinateTicks;
		Settings.Chatter = terms.Chatter;
		Settings.Unpaced = terms.CoordinateTicks;
		PublicAddress =
			Settings.HostAddress.empty() ? Reachable(terms.ObservedAddress) : Settings.HostAddress;
		DriverAddress = Reachable(joined->DriverAddress);
		JoinedChannel = std::move(joined->Channel);
		ENGINE_INFO("host '{}' joined the driver at {}", Settings.HostName, Settings.JoinAddress);
		return true;
	}

	uint16_t Server::AcceptingHostsOn() const {
		return Gate == nullptr ? uint16_t(0) : GatePort;
	}

	bool Server::OpenHostGate() {
		if (Settings.AcceptHostsPort < 0) return true;

		if (ContentIdentity.empty()) {
			const auto identity = IdentityOfScene(Settings.GamePath, Settings.Entities);
			if (!identity) return false;
			ContentIdentity = *identity;
		}

		auto listener = orchestration::HostListener::Bind(static_cast<uint16_t>(Settings.AcceptHostsPort));
		if (listener == nullptr) {
			ENGINE_ERROR("could not listen for hosts on TCP port {}", Settings.AcceptHostsPort);
			return false;
		}
		GatePort = listener->Port();

		orchestration::HostWelcome terms;
		terms.TickRate = Settings.TickRate;
		terms.PhysicsTickRate = Settings.PhysicsTickRate;
		terms.ReplicationTickRate = Settings.ReplicationTickRate;
		terms.WallClock = Settings.WallClock;
		terms.CheckpointSeconds = Settings.CheckpointSeconds;
		terms.CoordinateTicks = true;
		terms.Chatter = Settings.Chatter;

		auto secret = *SecretOf(Settings.HostKey);
		Gate = std::make_unique<orchestration::HostGate>(std::move(listener), secret, terms);
		core::SecureWipe(secret);
		ENGINE_INFO("accepting hosts on TCP port {} for {} world(s)", GatePort, Settings.RemoteWorlds.size());
		return true;
	}

	void Server::PumpHostGate(double nowSeconds) {
		if (Gate == nullptr) return;

		for (orchestration::JoinRequest &request : Gate->Pump(nowSeconds)) {
			const orchestration::HostOffer &offer = request.Offer;
			std::string refusal;
			if (offer.Name.empty() || std::string_view(offer.Name).starts_with(LOCAL_PREFIX)) {
				refusal = "the name is empty, or starts with the '" + std::string(LOCAL_PREFIX) +
						  "' this driver names its own hosts with";
			} else if (offer.Version != core::Version()) {
				refusal = "this driver runs engine " + std::string(core::Version()) + " and the host runs " +
						  offer.Version;
			} else if (offer.ContentDigest != ContentIdentity) {
				refusal = "the host loaded a different game, or built it with different options";
			} else if (Settings.Listening && !offer.Listening) {
				refusal = "this driver serves players, so the host needs --listen";
			} else if (const auto known = Driver_->Hosts().StatusOf(core::Name(offer.Name));
					   known.Linked && known.State != world::HostState::Failed) {
				refusal = "a host of that name is still here";
			}
			if (!refusal.empty()) {
				Gate->Refuse(request, refusal);
				continue;
			}

			world::HostJoin host;
			host.Name = core::Name(offer.Name);
			host.Capacity = Settings.Listening ? 1u : std::max(offer.Capacity, 1u);
			host.Address = request.Address;
			if (Gate->Welcome(request)) {
				(void)Driver_->Hosts().Join(host, std::move(request.Channel), nowSeconds);
			}
		}
	}

	bool Server::BuildGrantedWorld(core::Name world) {
		const std::string place = PlaceOf(world);
		if (HostedProject == nullptr) {
			const world::WorldId id = Worlds().Create(HostedWorldSettings(world));
			if (!id.IsValid()) return false;
			if (std::ranges::find(ProjectPlaces, place) == ProjectPlaces.end()) {
				ProjectPlaces.push_back(place);
			}
			bool built = false;
			const auto status = Worlds().Enter(id, [&](ecs::Store &store, ecs::Scheduler &systems) {
				built = BuildWorld(store, systems);
			});
			return status == world::WorldStatus::Ok && built;
		}

		const auto document = GrantDocuments.find(place);
		if (document == GrantDocuments.end()) {
			ENGINE_ERROR("granted world '{}' is absent from the project", world.Text());
			return false;
		}
		std::string error;
		const world::WorldId id = game::ReadWorldDocument(Worlds(), document->second, world, error);
		if (!id.IsValid()) {
			ENGINE_ERROR("granted world '{}' could not be built: {}", world.Text(), error);
			return false;
		}
		if (!OpenCells(id)) return false;
		PrepareProjectWorld(id);
		return true;
	}

	bool Server::RestoreGrantedWorld(const world::Checkpoint &saved) {
		core::ByteReader reader(saved.State);
		const world::WorldId id = Worlds().LoadWorld(reader, saved.World);
		if (!id.IsValid()) {
			ENGINE_ERROR("the checkpoint of world '{}' could not be read", saved.World.Text());
			return false;
		}
		const double physicsTickRate = Worlds().SettingsOf(id).PhysicsTickRate;
		return Worlds().Enter(id, [&](ecs::Store &store, ecs::Scheduler &systems) {
			RegisterServerDiagnostics(systems);
			PrepareSimulation(store, systems, physicsTickRate, Settings.CellSpill);
			InstallCollisionShapes(store);
			script::AbandonPortalTransfers(store);
			RemovePlayers(store);
		}) == world::WorldStatus::Ok;
	}

	bool Server::TakeGrant(core::Name world, uint64_t tick) {
		ENGINE_PROFILE("host take grant");
		const world::Checkpoint saved = Arriving.Take();

		world::WorldId id = Worlds().Find(world);
		if (id.IsValid() && !Worlds().IsRemote(id)) {
			// The answer was lost with nothing else, so it is given again.
			return Link->AnswerGrant(world, true, Worlds().StatisticsOf(id).Ticks, ListeningOn().Port);
		}

		// Known here until now as somebody else's.
		const bool known = id.IsValid();
		if (known) {
			std::erase(PortalRouteWorlds, id);
			(void)Worlds().Destroy(id);
		}

		bool built = false;
		if (tick == 0) {
			built = BuildGrantedWorld(world);
		} else if (saved.World == world && saved.Tick == tick) {
			built = RestoreGrantedWorld(saved);
		} else {
			ENGINE_ERROR("the checkpoint for world '{}' did not arrive whole", world.Text());
		}
		id = Worlds().Find(world);
		if (!built || (!IsShard(world) && !StartScriptsOf(id))) {
			std::erase_if(Runtimes, [id](const auto &entry) { return entry.first == id; });
			if (id.IsValid()) (void)Worlds().Destroy(id);
			if (known) {
				(void)Worlds().CreateRemote(HostedWorldSettings(world), core::Name("presentation-driver"));
			}
			return Link->AnswerGrant(world, false);
		}

		if (!PrimaryWorld.IsValid()) {
			PrimaryWorld = id;
			if (!BeginListening()) {
				(void)Link->AnswerGrant(world, false);
				return false;
			}
		}
		ENGINE_INFO(
			"host '{}' holds '{}', {}",
			Settings.HostName,
			world.Text(),
			tick == 0 ? std::string("built from the game") : "brought back from tick " + std::to_string(tick)
		);
		return Link->AnswerGrant(world, true, tick, ListeningOn().Port);
	}

	void Server::SendCheckpoints(double nowSeconds) {
		if (Link == nullptr || Settings.CheckpointSeconds <= 0.0 || Worlds().TickExchangeFrameOpen()) {
			return;
		}

		if (Departing.World.IsValid()) {
			world::CheckpointPiece piece = world::CutCheckpoint(Departing, DepartingOffset);
			const size_t size = piece.Bytes.size();
			// A full link keeps the piece for the next call.
			if (!Link->SendCheckpoint(std::move(piece))) return;
			DepartingOffset += size;
			if (DepartingOffset >= Departing.State.size()) Departing = {};
			return;
		}

		for (const world::WorldId id : Worlds().Worlds()) {
			if (Worlds().IsRemote(id)) continue;
			const uint64_t tick = Worlds().StatisticsOf(id).Ticks;
			auto clock = std::ranges::find(CheckpointClocks, id, &CheckpointClock::World);
			if (clock == CheckpointClocks.end()) {
				CheckpointClocks.push_back({id, nowSeconds, tick});
				continue;
			}
			if (nowSeconds - clock->TakenAt < Settings.CheckpointSeconds || tick == clock->Tick) continue;

			// One a call, oldest first by the order worlds are walked in: taking
			// two would put both on one tick.
			ENGINE_PROFILE("host checkpoint");
			clock->TakenAt = nowSeconds;
			clock->Tick = tick;
			core::ByteWriter writer;
			if (!Worlds().SaveWorld(id, writer) || writer.Size() > world::MAXIMUM_CHECKPOINT_BYTES) {
				ENGINE_WARN_EVERY(
					60.0,
					"world '{}' cannot be checkpointed, so it starts from the game if this host is lost",
					Worlds().NameOf(id).Text()
				);
				continue;
			}
			core::Metrics::Count("server.checkpoint.bytes", static_cast<double>(writer.Size()));
			Departing = {Worlds().NameOf(id), tick, writer.TakeBytes()};
			(void)Worlds().Enter(id, [this](ecs::Store &store) {
				if (const auto *shard = store.Resource<scene::WorldShard>())
					Departing.Applied = shard->Applied;
			});
			DepartingOffset = 0;
			return;
		}
	}
}
