// How long a player who is sent to a world in another process waits for the
// ground there, when nobody was near and its cells had gone to disk.
//
// The lobby runs here and the town in a host process, both at 60 ticks a second.
// Around the town's spawn are four cells of 128 parts. With `UnloadWhenEmpty` they
// are files on the host's disk when nobody is there, and with `AlwaysSimulate` they
// never leave. Each trial is a new client: it joins the lobby, is teleported, dials
// the town and claims its player. The clock starts when the lobby's script asks and
// stops when the client's replica holds its character and all 512 parts.

#include <engine/assets/Signature.hpp>
#include <engine/core/Clock.hpp>
#include <engine/core/Paths.hpp>
#include <engine/ecs/Classes.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/game/Game.hpp>
#include <engine/game/PortalSession.hpp>
#include <engine/net/Transport.hpp>
#include <engine/parallel/Process.hpp>
#include <engine/replication/Connector.hpp>
#include <engine/scene/Components.hpp>
#include <engine/scene/Services.hpp>
#include <engine/scene/characters/Characters.hpp>
#include <engine/scene/streaming/WorldStreaming.hpp>
#include <engine/script/Instances.hpp>
#include <engine/script/SourceCache.hpp>
#include <engine/testing/Bench.hpp>
#include <engine/world/Universe.hpp>

#include <algorithm>
#include <array>
#include <chrono>
#include <filesystem>
#include <functional>
#include <iostream>
#include <memory>
#include <optional>
#include <server/Server.hpp>
#include <stdexcept>
#include <string>
#include <string_view>
#include <thread>
#include <vector>

TEST_SUITE_ID("server.bench.celltravel")

namespace cell_travel_bench {
	using namespace engine;
	using core::Name;
	using core::Vector3;
	using ecs::Entity;
	namespace fs = std::filesystem;

	constexpr float CELL = 32.0f;
	constexpr size_t CELLS = 4;
	constexpr size_t PARTS = 128;
	constexpr int TRIALS = 11;
	constexpr double RATE = 60.0;

	constexpr std::string_view SEND = R"(
local Players = game:GetService("Players")
local TeleportService = game:GetService("TeleportService")
workspace.ChildAdded:Connect(function(child)
	if child.Name ~= "Go" then return end
	child:Destroy()
	for _, player in Players:GetPlayers() do TeleportService:Teleport("Town", player) end
end)
)";

	void Require(bool accepted, const std::string &why) {
		if (!accepted) throw std::runtime_error("cell travel bench: " + why);
	}

	template <class T> void Set(ecs::Store &store, Entity at, std::string_view property, const T &value) {
		Require(store.SetProperty(at, Name(property), &value, sizeof(T)), std::string(property));
	}

	Entity Make(ecs::Store &store, std::string_view klass, std::string_view name, Entity parent) {
		const Entity made = store.CreateInstance(ecs::Classes::Find(Name(klass)), name);
		Require(store.SetParent(made, parent), "no instance");
		return made;
	}

	void
	Block(ecs::Store &store, std::string_view klass, Entity parent, const Vector3 &at, const Vector3 &size) {
		const Entity part = Make(store, klass, klass, parent);
		Set(store, part, "Position", at);
		Set(store, part, "Size", size);
		Set(store, part, "Anchored", true);
	}

	void Build(ecs::Store &store, const char *simulation) {
		const Entity workspace = scene::InstallServices(store);
		const Entity service = scene::WorldStreamingServiceOf(store);
		Set(store, service, "CellSize", Vector3{CELL, 256.0f, CELL});
		Set(store, service, "StreamingRange", 48.0f);
		Set(store, service, "LeaveRange", 64.0f);
		Set(store, service, "GraceSeconds", 0.2f);
		Set(store, service, "Simulation", Name(simulation));
		Set(store, service, "Enabled", true);
		const Entity global = Make(store, "Folder", "Global", workspace);
		Set(store, global, "StreamingMode", Name("AlwaysLoaded"));
		Block(store, "Part", global, {0.0f, -2.0f, 0.0f}, {200.0f, 4.0f, 200.0f});
		Block(store, "SpawnLocation", global, {0.0f, 0.5f, 0.0f}, {6.0f, 1.0f, 6.0f});
		for (size_t cell = 0; cell < CELLS; cell++) {
			const Entity house = Make(store, "Model", "House", workspace);
			for (size_t part = 0; part < PARTS; part++)
				Block(
					store,
					"Part",
					house,
					{(cell % 2 == 0 ? 8.0f : -24.0f) + static_cast<float>(part % 16),
					 1.0f + static_cast<float>(part / 16),
					 cell / 2 == 0 ? 16.0f : -16.0f},
					{1.0f, 1.0f, 1.0f}
				);
		}
		scene::DeclareCells(store);
	}

	// One client, through the lobby and the town.
	struct Client {
		std::optional<assets::SigningKey> Key;
		std::unique_ptr<net::Transport> Socket;
		std::unique_ptr<replication::Connector> Link;
		std::unique_ptr<ecs::Store> Replica;
		Entity Player;
		std::string World;
		std::optional<game::TeleportHandoff> Handoff;
		std::vector<std::byte> Admission;

		explicit Client(uint8_t seed) {
			std::array<std::byte, assets::SigningKey::SEED_BYTES> bytes{};
			bytes.fill(std::byte{seed});
			Key = assets::SigningKey::FromSeed(bytes);
			Require(Key.has_value(), "no key");
		}

		void Dial(uint16_t port, std::optional<assets::PublicKey> pinned, std::vector<std::byte> admission) {
			const double now = core::Clock::Seconds();
			if (Link) Link->Disconnect(now);
			Link.reset();
			Socket = net::MakeUdpTransport(0);
			Require(Socket != nullptr, "no socket");
			Replica = std::make_unique<ecs::Store>("cell-travel-replica");
			World.clear();
			Admission = std::move(admission);
			replication::ConnectorSettings settings;
			settings.ClientIdentity = &*Key;
			settings.ServerIdentity = pinned;
			Link = std::make_unique<replication::Connector>(
				*Socket, net::Endpoint::LoopbackIPv4(port), now, settings
			);
			Link->OnUserMessage([this](std::span<const std::byte> bytes) {
				game::PortalSessionMessage session;
				game::TeleportHandoff handoff;
				if (game::DecodePortalSession(bytes, session) &&
					session.Kind == game::PortalSessionKind::Ready) {
					Player = session.Player;
					World = session.World;
				} else if (game::DecodeTeleportHandoff(bytes, handoff))
					Handoff = handoff;
			});
		}

		void Tick() {
			const double now = core::Clock::Seconds();
			Link->Poll(*Replica, now);
			Link->Advance(now);
			for (const Entity gone : Link->Forgotten())
				if (Replica->Alive(gone)) Replica->Destroy(gone);
			Link->ClearForgotten();
			if (!Admission.empty() && Link->Admitted() && Link->SendUser(Admission, now)) Admission.clear();
		}

		bool HasBody() const {
			return Replica->Alive(Player) && scene::CharacterOf(*Replica, Player) != ecs::NULL_ENTITY;
		}

		size_t Parts() const {
			size_t parts = 0;
			const Entity workspace = Replica->FindFirstRoot("Workspace");
			if (workspace == ecs::NULL_ENTITY) return parts;
			Replica->EachChild(workspace, [&](Entity house) {
				if (Replica->InstanceNameOf(house).Text() != "House") return;
				Replica->EachChild(house, [&](Entity part) {
					parts += Replica->Has<scene::Transform>(part);
				});
			});
			return parts;
		}
	};

	// The lobby in this process and the town in another.
	struct Servers {
		fs::path Root;
		server::Server Host;
		std::unique_ptr<Client> Visitor;
		std::chrono::steady_clock::time_point Next = std::chrono::steady_clock::now();

		explicit Servers(const char *simulation)
			: Root(
				  fs::temp_directory_path() /
				  ("bench-cell-travel-" + std::to_string(parallel::CurrentProcessId()) + simulation)
			  ) {
			fs::create_directories(Root / "spill");
			game::RegisterGameClasses();
			script::RegisterScriptComponents();
			world::Universe authored;
			authored.Enter(
				authored.Create({.Name = Name("server.world"), .TickRate = RATE}), [](ecs::Store &store) {
					scene::InstallServices(store);
					script::SourceCache programs;
					programs.Set(Name("send.luau"), std::string(SEND));
					store.SetResource(programs);
					Require(
						store.SetParent(
							script::MakeScript(store, "send.luau", "Send"),
							store.FindFirstRoot("ServerScriptService")
						),
						"no script"
					);
				}
			);
			authored.Enter(authored.Create({.Name = Name("Town"), .TickRate = RATE}), [&](ecs::Store &store) {
				Build(store, simulation);
			});
			std::string error;
			Require(game::SaveGame(authored, Name("travel"), Root / "travel.agame", error), error);

			server::Options options;
			options.GamePath = (Root / "travel.agame").string();
			options.HostProgram =
				core::Paths::Base().parent_path() / "server" / core::Paths::Program("server");
			options.RemoteWorlds = {"Town"};
			options.Listening = true;
			options.DataStoreRoot = Root / "store";
			options.CellSpill.Root = Root / "spill";
			options.MaximumTicks = 1;
			options.Unpaced = true;
			options.TickRate = RATE;
			Require(Host.Initialise(options), "the servers did not start");
		}
		~Servers() {
			Host.Shutdown();
			std::error_code ignored;
			fs::remove_all(Root, ignored);
		}

		void Tick() {
			if (Visitor) Visitor->Tick();
			(void)Host.Run();
			Next += std::chrono::nanoseconds(static_cast<int64_t>(1e9 / RATE));
			std::this_thread::sleep_until(Next);
			Next = std::max(Next, std::chrono::steady_clock::now() - std::chrono::milliseconds(50));
		}

		// Ticks until it is so, and says how many milliseconds that took.
		double Until(const char *what, const std::function<bool()> &done) {
			const double began = core::Clock::Seconds();
			while (!done()) {
				Require(core::Clock::Seconds() < began + 30.0, std::string(what) + " did not happen");
				Tick();
			}
			return (core::Clock::Seconds() - began) * 1'000.0;
		}

		size_t OnDisk() const {
			size_t cells = 0;
			std::error_code ignored;
			for (const fs::directory_entry &entry : fs::recursive_directory_iterator(Root / "spill", ignored))
				cells += entry.path().extension() == ".cell" ? 1 : 0;
			return cells;
		}
	};

	double Median(std::vector<double> &of) {
		std::ranges::sort(of);
		return of[of.size() / 2];
	}

	void Travel(const char *simulation, bool stored) {
		Servers servers(simulation);
		std::vector<double> sent, admitted, whole, all;
		for (int trial = 0; trial < TRIALS; trial++) {
			servers.Visitor = std::make_unique<Client>(static_cast<uint8_t>(trial + 1));
			Client &visitor = *servers.Visitor;
			game::PortalSessionMessage fresh;
			fresh.Kind = game::PortalSessionKind::Fresh;
			fresh.Attempt = 1;
			visitor.Dial(servers.Host.ListeningOn().Port, {}, game::EncodePortalSession(fresh));
			servers.Until("the join", [&] { return visitor.HasBody(); });
			if (stored) servers.Until("the cells going to disk", [&] { return servers.OnDisk() == CELLS; });
			Require(stored || servers.OnDisk() == 0, "a cell that stays is on disk");

			servers.Host.Enter([](ecs::Store &store) {
				(void)Make(store, "StringValue", "Go", scene::WorkspaceOf(store));
			});
			sent.push_back(servers.Until("the handoff", [&] { return visitor.Handoff.has_value(); }));
			const game::TeleportHandoff handoff = *visitor.Handoff;
			visitor.Dial(handoff.Port, handoff.Identity, game::EncodeTeleportClaim({handoff.Token}));
			admitted.push_back(servers.Until("the claim", [&] { return visitor.World == "Town"; }));
			whole.push_back(servers.Until("the town", [&] {
				return visitor.HasBody() && visitor.Parts() == CELLS * PARTS;
			}));
			all.push_back(sent.back() + admitted.back() + whole.back());
			Require(servers.OnDisk() == 0, "a cell somebody is in is on disk");

			visitor.Link->Disconnect(core::Clock::Seconds());
			for (int tick = 0; tick < 30; tick++)
				servers.Tick();
		}
		std::cout << "detail\tcell-travel\tcells=" << (stored ? "on disk" : "held")
				  << "\tto_handoff_ms=" << Median(sent) << "\tto_claim_ms=" << Median(admitted)
				  << "\tto_whole_ms=" << Median(whole) << "\tall_ms=" << Median(all)
				  << "\tworst_ms=" << all.back() << '\n';
	}
}

BENCH("A teleport to another process · its cells held", 1) {
	cell_travel_bench::Travel("AlwaysSimulate", false);
}
BENCH("A teleport to another process · its cells on disk", 1) {
	cell_travel_bench::Travel("UnloadWhenEmpty", true);
}
