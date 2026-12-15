// What leaving the far side of a town out of a publish saves, and what deciding
// it costs.
//
// The town is 40 by 40 cells of 64 m with sixteen rows in each, and a hundred
// clients spread over it that see 192 m and keep 256 m. The `whole town` rows
// send every client everything, which is what a server without cells does.
// Both run the same authority over the same rows, so the difference is the
// interest and nothing else.
//
// `walking` moves every client a metre a tick, so cells come and go. The
// `detail` lines are bytes on the wire, which no timing row shows.

#include <engine/core/Bytes.hpp>
#include <engine/core/Name.hpp>
#include <engine/ecs/Components.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/parallel/Jobs.hpp>
#include <engine/replication/Authority.hpp>
#include <engine/replication/Protocol.hpp>
#include <engine/replication/SpatialInterest.hpp>
#include <engine/testing/Bench.hpp>

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <iostream>
#include <memory>
#include <span>
#include <utility>
#include <vector>

TEST_SUITE_ID("engine.replication.bench.spatialinterest")

namespace spatial_bench {
	using engine::core::Name;
	using engine::core::Vector3;
	using engine::ecs::Entity;
	using engine::ecs::Store;
	using engine::replication::Authority;
	using engine::replication::AuthoritySettings;
	using engine::replication::ClientId;
	using engine::replication::SpatialGroup;
	using engine::replication::SpatialInterest;
	using engine::replication::SpatialRow;

	constexpr int SIDE = 40;
	constexpr int PER_CELL = 16;
	constexpr float CELL = 64.0f;
	constexpr size_t CLIENTS = 100;
	constexpr size_t MOVING = 500;

	struct SpatialThing {
		float Field[8] = {};
	};

	struct SpatialPool {
		SpatialPool() {
			engine::parallel::Jobs::Stop();
		}
		~SpatialPool() {
			engine::parallel::Jobs::Stop();
		}
	};
	const SpatialPool Workers;

	struct SpatialTown {
		Store World{"engine.bench.spatial"};
		std::vector<Entity> Things;
		SpatialInterest Interest;
		Authority Server;
		std::vector<ClientId> Clients;
		std::vector<Vector3> Places;
		bool Narrowed;
		uint64_t Tick = 0;
		size_t Cursor = 0;
		uint64_t Bytes = 0;

		explicit SpatialTown(bool narrowed) : Narrowed(narrowed) {
			static const bool once = [] {
				engine::ecs::Components::Register<SpatialThing>("engine.bench.spatial.Thing");
				engine::parallel::Jobs::Start(0);
				return true;
			}();
			(void)once;
			World.Observe<SpatialThing>();
			std::vector<SpatialGroup> groups;
			std::vector<SpatialRow> rows;
			for (int x = 0; x < SIDE; x++)
				for (int z = 0; z < SIDE; z++) {
					const engine::world::CellCoordinate at{x, 0, z};
					for (int index = 0; index < PER_CELL; index++) {
						Things.push_back(World.Create());
						World.Set<SpatialThing>(Things.back(), {});
						rows.push_back({Things.back().Id, static_cast<uint32_t>(groups.size())});
					}
					groups.push_back({at, {at, at}, false});
				}
			std::sort(rows.begin(), rows.end(), [](const SpatialRow &left, const SpatialRow &right) {
				return left.Entity < right.Entity;
			});
			Interest.Regroup(engine::world::CellGrid{{CELL, CELL, CELL}}, std::move(groups), std::move(rows));

			AuthoritySettings settings;
			settings.JoinsPerTick = 0;
			Server = Authority(settings);
			Server.Replicate(Name("engine.bench.spatial.Thing"));
			Server.SetInterestBatch([this](
										ClientId client,
										const Store &,
										std::span<const Entity> candidates,
										std::span<uint8_t> accepted
									) {
				std::fill(accepted.begin(), accepted.end(), uint8_t{1});
				if (Narrowed) Interest.Narrow(client, candidates, accepted);
			});
			for (size_t at = 0; at < CLIENTS; at++) {
				Clients.push_back(Server.Admit());
				const float x = static_cast<float>(at % 10) * 256.0f + 128.0f;
				const float z = static_cast<float>(at / 10) * 256.0f + 128.0f;
				Places.push_back({x, 32.0f, z});
			}
		}

		void Look(float step) {
			for (size_t at = 0; at < CLIENTS; at++) {
				// Back and forth over 128 m, so nobody leaves the town.
				const float along = static_cast<float>(Tick % 256) * step;
				engine::world::InterestSource source;
				source.Name = Name("character");
				source.Kind = engine::world::InterestKind::Character;
				source.Needs = engine::world::CellNeed::Replication;
				source.Class = engine::world::CellPriority::Gameplay;
				source.Position = Places[at] + Vector3{along < 128.0f ? along : 256.0f - along, 0.0f, 0.0f};
				source.NearRange = 64.0f;
				source.EnterRange = 192.0f;
				source.LeaveRange = 256.0f;
				Interest.Observe(Clients[at], {&source, 1}, false);
			}
			Interest.Freeze(Tick);
		}

		// Publishes one tick and acknowledges it for every client.
		void Step(float step) {
			Tick++;
			for (size_t at = 0; at < MOVING; at++)
				World.Set<SpatialThing>(
					Things[(Cursor + at * 51) % Things.size()], {{static_cast<float>(Tick)}}
				);
			Cursor = (Cursor + 1) % Things.size();
			if (Narrowed) Look(step);
			Server.Publish(World, Tick);
			for (const ClientId client : Clients) {
				uint64_t revision = 0;
				for (const auto &bytes : Server.Outgoing(client)) {
					Bytes += bytes.size();
					engine::core::ByteReader reader(bytes);
					engine::replication::Message message;
					if (!engine::replication::ReadMessage(reader, message)) continue;
					if (message.Kind == engine::replication::MessageKind::Delta)
						revision = std::max(revision, message.Delta.Revision);
					if (message.Kind == engine::replication::MessageKind::SnapshotChunk)
						revision = std::max(revision, message.Chunk.Revision);
				}
				engine::core::ByteWriter writer;
				WriteMessage(writer, engine::replication::Applied{Tick, 0, revision});
				if (revision != 0) Server.Receive(client, writer.Bytes());
			}
			World.ClearChanges();
		}
	};

	SpatialTown &TownOf(bool narrowed) {
		static std::unique_ptr<SpatialTown> towns[2];
		std::unique_ptr<SpatialTown> &town = towns[narrowed ? 1 : 0];
		if (town != nullptr) return *town;
		town = std::make_unique<SpatialTown>(narrowed);
		size_t ticks = 0;
		// Until a whole tick has nothing left of the join in it.
		while (ticks < 4'000 && (ticks < 8 || town->Server.HasPendingSnapshots())) {
			town->Step(0.0f);
			ticks++;
		}
		town->Bytes = 0;
		for (int tick = 0; tick < 60; tick++)
			town->Step(0.0f);
		std::cout << "detail\tspatial-interest\tnarrowed=" << narrowed << "\tentities=" << town->Things.size()
				  << "\tclients=" << CLIENTS
				  << "\tsteady_bytes_per_client_tick=" << town->Bytes / CLIENTS / 60
				  << "\theld_per_client=" << town->Server.StatusOf(town->Clients[55]).Known << '\n';
		if (std::atexit([] {
				for (auto &held : towns)
					held.reset();
			}) != 0)
			std::abort();
		return *town;
	}
}

using namespace spatial_bench;

BENCH_PER_ITEM("Publish · 25.6k entities · 100 clients · whole town", CLIENTS) {
	TownOf(false).Step(0.0f);
}

BENCH_PER_ITEM("Publish · 25.6k entities · 100 clients · cells, standing", CLIENTS) {
	TownOf(true).Step(0.0f);
}

BENCH_PER_ITEM("Publish · 25.6k entities · 100 clients · cells, walking", CLIENTS) {
	TownOf(true).Step(1.0f);
}

BENCH_PER_ITEM("SpatialInterest · observe and freeze · 100 clients · 1,600 cells", CLIENTS) {
	SpatialTown &town = TownOf(true);
	town.Tick++;
	town.Look(1.0f);
}
