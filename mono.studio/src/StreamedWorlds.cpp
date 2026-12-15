#include "StreamedWorlds.hpp"

#include <engine/core/Clock.hpp>
#include <engine/delivery/Client.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/game/CellBake.hpp>
#include <engine/game/CellStreamer.hpp>
#include <engine/scene/streaming/WorldStreaming.hpp>

#include <memory>

namespace studio {

	bool FinishCellBake(
		engine::ecs::Store &store,
		engine::game::CellBaker &baker,
		const std::filesystem::path &baked,
		std::string_view world,
		std::string &error
	) {
		return baker.Complete(store, error) &&
			   engine::game::WriteBakedCells(baked, world, baker.Report(), error) &&
			   baker.Finish(store, error);
	}

	WorldBake::WorldBake() = default;
	WorldBake::~WorldBake() = default;
	WorldBake::WorldBake(WorldBake &&) noexcept = default;
	WorldBake &WorldBake::operator=(WorldBake &&) noexcept = default;

	WorldBake BeginWorldBake(engine::ecs::Store &store, std::string place, uint64_t history, bool writes) {
		WorldBake bake;
		bake.World = store.Identity();
		bake.History = history;
		bake.Place = std::move(place);
		bake.Writes = writes;
		bake.Baker = std::make_unique<engine::game::CellBaker>(store, bake.Place);
		return bake;
	}

	WorldBakeStep StepWorldBake(
		WorldBake &bake,
		engine::ecs::Store &store,
		uint64_t history,
		const std::filesystem::path &baked,
		double seconds,
		std::string &error
	) {
		if (bake.World != store.Identity() || bake.History != history) {
			error = "the world was edited while it was baked";
			return WorldBakeStep::Failed;
		}
		const double until = engine::core::Clock::Seconds() + seconds;
		while (bake.Baker->Done() < bake.Baker->Total()) {
			if (!bake.Baker->Refusal().empty()) break;
			bake.Baker->Advance(store, 1);
			if (engine::core::Clock::Seconds() >= until && bake.Baker->Done() < bake.Baker->Total())
				return WorldBakeStep::Working;
		}
		const bool whole = bake.Writes ? FinishCellBake(store, *bake.Baker, baked, bake.Place, error)
									   : bake.Baker->Complete(store, error);
		return whole ? WorldBakeStep::Done : WorldBakeStep::Failed;
	}

	bool BakeStreamedWorlds(
		engine::world::Universe &universe,
		const std::filesystem::path &baked,
		size_t &cells,
		std::string &error
	) {
		cells = 0;
		for (const engine::world::WorldId id : universe.Worlds()) {
			if (universe.IsRemote(id)) continue;
			const std::string name(universe.NameOf(id).Text());
			bool written = true;
			const auto entered = universe.Enter(id, [&](engine::ecs::Store &store) {
				if (!engine::scene::StreamingSettingsOf(store).Enabled) return;
				(void)engine::scene::DeclareCells(store);
				engine::game::CellBaker baker(store, name);
				baker.Advance(store, baker.Total());
				written = FinishCellBake(store, baker, baked, name, error);
				if (written) cells += baker.Report().Cells.size();
			});
			if (entered != engine::world::WorldStatus::Ok) {
				error = "the world is busy";
				written = false;
			}
			if (written) continue;
			error = "world '" + name + "': " + error;
			return false;
		}
		return true;
	}

	namespace {
		// `FillStreamedWorld` over a client several worlds may share, made when
		// the first one needs it.
		bool FillWorldCells(
			engine::ecs::Store &store,
			std::string_view place,
			const ContentSources &content,
			std::unique_ptr<engine::delivery::AssetClient> &client,
			const std::function<bool(float)> &progress,
			std::string &error
		) {
			namespace game = engine::game;
			if (store.Resource<game::CellPartition>() == nullptr) return true;
			if (const auto settings = content.ToSettings(); client == nullptr && settings.IsValid())
				client = engine::delivery::MakeAssetClient(settings);

			size_t total = 0;
			store.Each<const engine::scene::StreamingCellDeclaration>(
				[&](engine::ecs::Entity, const engine::scene::StreamingCellDeclaration &cell) {
					total += cell.IsBaked() ? 1 : 0;
				}
			);
			size_t taken = 0;
			bool wanted = true;
			const auto tell = [&] {
				if (progress && wanted)
					wanted =
						progress(total == 0 ? 1.0f : static_cast<float>(taken) / static_cast<float>(total));
				return wanted;
			};
			game::CellPatience patience;
			const auto pump = [&] { return tell() && patience.Wait(client->Pump() != 0); };
			// Which bundles there are is known only from a catalogue.
			while (client != nullptr && !client->Ready() && pump()) {}
			const bool ready = client != nullptr && client->Ready();
			game::CellSource source = ready ? game::CellSourceOf(*client) : game::CellSource{};
			if (ready)
				source.Take = [&, take = std::move(source.Take)](uint64_t request) {
					auto bytes = take(request);
					taken += bytes ? 1 : 0;
					(void)tell();
					return bytes;
				};
			game::CellOpenReport report;
			const bool whole =
				game::OpenStreamedWorld(store, place, ready ? &source : nullptr, pump, false, report, error);
			if (!whole && !wanted) error = "cancelled";
			return whole;
		}
	}

	bool FillStreamedWorld(
		engine::ecs::Store &store,
		std::string_view place,
		const ContentSources &content,
		const std::function<bool(float)> &progress,
		std::string &error
	) {
		std::unique_ptr<engine::delivery::AssetClient> client;
		return FillWorldCells(store, place, content, client, progress, error);
	}

	bool RestoreStreamedWorlds(
		engine::world::Universe &universe,
		std::span<const engine::world::WorldId> worlds,
		const ContentSources &content,
		std::string &error
	) {
		std::unique_ptr<engine::delivery::AssetClient> client;
		for (const engine::world::WorldId id : worlds) {
			if (universe.IsRemote(id)) continue;
			const std::string name(universe.NameOf(id).Text());
			bool whole = true;
			const auto entered = universe.Enter(id, [&](engine::ecs::Store &store) {
				whole = FillWorldCells(store, name, content, client, {}, error);
			});
			if (entered != engine::world::WorldStatus::Ok) {
				error = "the world is busy";
				whole = false;
			}
			if (whole) continue;
			error = "world '" + name + "': " + error;
			return false;
		}
		return true;
	}

	std::pair<size_t, size_t> CellBundlesIn(const AssetGrounding &grounding) {
		std::pair<size_t, size_t> cells;
		for (const GroundedAssetRequest &request : grounding.Requests)
			if (std::string_view(request.Entry.Name).ends_with(".acell")) {
				cells.first++;
				cells.second += request.Complete ? 1 : 0;
			}
		return cells;
	}
}
