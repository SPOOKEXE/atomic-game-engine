#include <engine/core/Name.hpp>
#include <engine/ecs/Classes.hpp>
#include <engine/ecs/Entity.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/scene/Services.hpp>
#include <engine/scene/content/Terrain.hpp>

#include <algorithm>
#include <cmath>
#include <limits>
#include <stdexcept>

namespace engine::scene {

	namespace {
		// Brings a recipe inside the limits the header states.
		//
		// **Clamped on read rather than refused on write**: the values arrive from
		// a save file and a wire as often as from a property setter, and a reader
		// that trusted them would turn somebody else's number into an allocation.
		Terrain Clamped(Terrain terrain) {
			// What is no number is no length.
			const auto length = [](float value, float most) {
				return std::isfinite(value) ? std::clamp(value, 0.0f, most) : 0.0f;
			};
			terrain.ChunkExtent = length(terrain.ChunkExtent, MAX_CHUNK_EXTENT);
			terrain.VerticalExtent = length(terrain.VerticalExtent, std::numeric_limits<float>::max());
			terrain.ViewDistance = length(terrain.ViewDistance, std::numeric_limits<float>::max());
			terrain.ChunkResolution = std::min(terrain.ChunkResolution, MAX_CHUNK_RESOLUTION);
			return terrain;
		}

	}

	ecs::Entity TerrainInstanceOf(const ecs::Store &store) {
		const ecs::Entity workspace = WorkspaceOf(store);
		return ServiceUnder(store, workspace, ecs::Classes::Find(core::Name("Terrain")));
	}

	Terrain &TerrainOf(ecs::Store &store) {
		ecs::Entity terrain = TerrainInstanceOf(store);
		if (terrain == ecs::NULL_ENTITY && !store.AdoptOnly()) {
			InstallServices(store);
			terrain = TerrainInstanceOf(store);
		}
		if (terrain != ecs::NULL_ENTITY) {
			if (Terrain *recipe = store.GetMutable<Terrain>(terrain)) {
				return *recipe;
			}
		}
		throw std::logic_error("TerrainOf requires the generated Terrain instance");
	}

	Terrain TerrainSettings(const ecs::Store &store) {
		if (const ecs::Entity instance = TerrainInstanceOf(store); instance != ecs::NULL_ENTITY) {
			if (const Terrain *existing = store.Get<Terrain>(instance)) {
				return Clamped(*existing);
			}
		}
		// Old snapshots stored the recipe as a resource. Installation migrates it
		// onto the generated instance and removes this compatibility path.
		if (const Terrain *existing = store.Resource<Terrain>()) {
			return Clamped(*existing);
		}
		return Terrain{};
	}

	bool GeneratesGround(const Terrain &terrain) {
		return terrain.Enabled && terrain.Generator.IsValid() && terrain.ChunkExtent > 0.0f &&
			   terrain.ChunkResolution > 0;
	}
}
