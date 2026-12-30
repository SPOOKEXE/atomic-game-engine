#include "WorldActivity.hpp"

#include <engine/ecs/Store.hpp>
#include <engine/scene/content/TerrainGeneration.hpp>
#include <engine/scene/streaming/CellSimulation.hpp>
#include <engine/scene/streaming/Viewers.hpp>
#include <engine/scene/streaming/WorldStreaming.hpp>
#include <engine/scene/terrain/SmoothTerrain.hpp>
#include <engine/scene/terrain/TerrainEdits.hpp>
#include <engine/vegetation/Layer.hpp>
#include <engine/vegetation/Streaming.hpp>
#include <engine/world/CellState.hpp>

#include <algorithm>
#include <set>

namespace studio {
	namespace {
		using engine::ecs::Entity;
		using engine::ecs::Store;

		void ReadCells(Store &store, WorldActivity &out) {
			const engine::scene::StreamingSettings settings = engine::scene::StreamingSettingsOf(store);
			out.Partitioned = settings.Enabled;
			if (!settings.Enabled) return;
			out.LoadRange = settings.StreamingRange;
			out.LeaveRange = settings.LeaveRange;
			out.SimulationRange = settings.SimulationRange;

			std::set<engine::world::CellCoordinate> occupied;
			store.Each<const engine::scene::CellMember>([&](Entity, const engine::scene::CellMember &member) {
				occupied.insert(member.Home);
			});
			const auto *activities = store.Resource<engine::scene::CellActivities>();
			const Entity service = engine::scene::WorldStreamingServiceOf(store);
			store.EachChild(service, [&](Entity child) {
				const auto *cell = store.Get<engine::scene::StreamingCellDeclaration>(child);
				if (cell == nullptr) return;
				out.Cells++;
				out.CellsHere += occupied.contains(cell->Coordinate) ? 1 : 0;
				if (const auto *residency = store.Get<engine::scene::CellResidency>(child)) {
					using engine::world::CellState;
					const CellState state = residency->Life.State;
					out.CellsLoading += state == CellState::Requested || state == CellState::Preparing ||
												state == CellState::Staged
											? 1
											: 0;
					out.CellsFailed += state == CellState::Failed ? 1 : 0;
				}
				const auto *activity = activities != nullptr ? activities->Find(cell->Coordinate) : nullptr;
				if (activity == nullptr) return;
				using engine::scene::CellRing;
				out.CellsRunning += activity->Ring == CellRing::Running ? 1 : 0;
				out.CellsResting += activity->Ring == CellRing::Resting ? 1 : 0;
				out.CellsStored += activity->Ring == CellRing::Stored ? 1 : 0;
			});
		}

		void ReadGround(Store &store, WorldActivity &out) {
			const bool smooth = engine::scene::HasSmoothTerrain(store);
			out.GroundSquares = store.CountMatching<engine::scene::TerrainChunk>();
			out.GroundEdits = store.CountMatching<engine::scene::TerrainRegion>();
			if (store.CountMatching<engine::scene::TerrainPack>() != 0)
				out.GroundEdits += engine::scene::TerrainEditsStatisticsOf(store).PackedRegions;
			out.Ground = smooth || out.GroundSquares > 0;
			// The grid is drawn from the squares themselves, so it has no other reach.
			if (smooth) out.GroundRange = engine::scene::SmoothTerrainSettings(store).Horizon;
		}

		void ReadPlants(Store &store, WorldActivity &out) {
			store.Each<const engine::vegetation::VegetationLayer>(
				[&](Entity entity, const engine::vegetation::VegetationLayer &layer) {
					if (!layer.Enabled) return;
					const engine::vegetation::VegetationStats stats =
						engine::vegetation::StatsOf(store, entity);
					out.PlantLayers++;
					out.PlantChunks += stats.Chunks;
					out.PlantChunksWaiting += stats.Waiting;
					out.Trees += stats.Trees;
					out.GroundPlants += stats.GroundPlants;
					out.PlantBytes += stats.MeshBytes + stats.PlantBytes;
					out.PlantRange = std::max({out.PlantRange, layer.ViewDistance, layer.FarDistance});
				}
			);
		}
	}

	WorldActivity ReadWorldActivity(Store &store) {
		WorldActivity out;
		out.Viewers = engine::scene::ViewerPositions(store).size();
		ReadCells(store, out);
		ReadGround(store, out);
		ReadPlants(store, out);
		return out;
	}
}
