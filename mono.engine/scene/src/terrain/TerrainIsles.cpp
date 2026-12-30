// The numbers of islands: their ranges, their signature and the islands of a world.
// `IslesGround.cpp` has the land.

#include "../PropertyTags.hpp"
#include "IsleMap.hpp"

#include <engine/ecs/Classes.hpp>
#include <engine/ecs/Components.hpp>
#include <engine/ecs/Property.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/scene/content/Terrain.hpp>
#include <engine/scene/terrain/TerrainIsles.hpp>
#include <engine/scene/terrain/TerrainVolume.hpp>

#include <algorithm>
#include <bit>
#include <cmath>
#include <mutex>

namespace engine::scene {
	namespace {
		float IslandWithin(float value, const std::array<float, 2> &range, float fallback) {
			return std::isfinite(value) ? std::clamp(value, range[0], range[1]) : fallback;
		}
	}

	TerrainIsland SanitizedIsland(TerrainIsland island) {
		const TerrainIsland plain;
		island.Position = {
			IslandWithin(island.Position.X, ISLAND_PLACE, 0.0f),
			0.0f,
			IslandWithin(island.Position.Z, ISLAND_PLACE, 0.0f)
		};
		island.Radius = IslandWithin(island.Radius, ISLAND_RADIUS, plain.Radius);
		// No land is steeper than it is wide.
		island.Height = std::min(IslandWithin(island.Height, ISLAND_HEIGHT, plain.Height), island.Radius);
		island.Beach = IslandWithin(island.Beach, ISLAND_BEACH, plain.Beach);
		for (float TerrainIsland::*const share :
			 {&TerrainIsland::Mountains,
			  &TerrainIsland::Ruggedness,
			  &TerrainIsland::Coast,
			  &TerrainIsland::Cliffs,
			  &TerrainIsland::Lowland,
			  &TerrainIsland::Terraces})
			island.*share = IslandWithin(island.*share, ISLAND_SHARE, plain.*share);
		return island;
	}

	uint64_t TerrainIslesSignature(std::span<const TerrainIsland> islands, uint64_t seed) {
		uint64_t key = TerrainMix(0x49534c45ull, seed);
		for (const TerrainIsland &given : islands.first(std::min(islands.size(), MAXIMUM_TERRAIN_ISLANDS))) {
			const TerrainIsland island = SanitizedIsland(given);
			key = TerrainMix(key, island.Seed);
			for (const float value :
				 {island.Position.X,
				  island.Position.Z,
				  island.Radius,
				  island.Height,
				  island.Mountains,
				  island.Ruggedness,
				  island.Coast,
				  island.Cliffs,
				  island.Beach,
				  island.Lowland,
				  island.Terraces})
				key = TerrainMix(key, std::bit_cast<uint32_t>(value));
		}
		return key == 0 ? 1 : key;
	}

	size_t TerrainIsles::Bytes() const {
		size_t bytes = 0;
		for (const auto &map : Maps)
			bytes += map->Bytes();
		return bytes;
	}

	bool ShapesTerrain(const ecs::Store &store, ecs::Entity entity, ecs::Entity terrain) {
		// A folder or two between them is fine. A tree has no loops, and no sane one is deeper.
		for (int up = 0; up < 8 && entity != ecs::NULL_ENTITY; ++up)
			if ((entity = store.ParentOf(entity)) == terrain) return terrain != ecs::NULL_ENTITY;
		return false;
	}

	std::vector<TerrainIsland> TerrainIslandsOf(ecs::Store &store) {
		std::vector<TerrainIsland> islands;
		const ecs::Entity terrain = TerrainInstanceOf(store);
		store.Each<const TerrainIsland>([&](ecs::Entity entity, const TerrainIsland &island) {
			if (ShapesTerrain(store, entity, terrain)) islands.push_back(SanitizedIsland(island));
		});
		// By their numbers, for a client need not have made them in the server's order.
		std::ranges::sort(islands, {}, [](const TerrainIsland &island) {
			return std::array{
				island.Position.X,
				island.Position.Z,
				island.Radius,
				island.Height,
				island.Mountains,
				island.Ruggedness,
				island.Coast,
				island.Cliffs,
				island.Beach,
				island.Lowland,
				island.Terraces,
				float(island.Seed >> 16),
				float(island.Seed & 0xffff),
			};
		});
		if (islands.size() > MAXIMUM_TERRAIN_ISLANDS) islands.resize(MAXIMUM_TERRAIN_ISLANDS);
		return islands;
	}

	void RegisterTerrainIslandComponent() {
		ecs::Components::Register<TerrainIsland>("scene.TerrainIsland");
	}

	void RegisterTerrainIslandClass(ecs::ClassId instance) {
		using ecs::Classes;
		const ecs::ClassId island =
			Classes::Register("TerrainIsland", instance, std::array{ecs::Components::Of<TerrainIsland>()});
		Classes::Property<&TerrainIsland::Position>(island, "Position");
		Classes::Property<&TerrainIsland::Seed>(island, "Seed");
		Classes::ClampedProperty<&TerrainIsland::Radius, ISLAND_RADIUS[0], ISLAND_RADIUS[1]>(
			island, "Radius"
		);
		Classes::ClampedProperty<&TerrainIsland::Height, ISLAND_HEIGHT[0], ISLAND_HEIGHT[1]>(
			island, "Height"
		);
		Classes::ClampedProperty<&TerrainIsland::Beach, ISLAND_BEACH[0], ISLAND_BEACH[1]>(island, "Beach");
		Classes::ClampedProperty<&TerrainIsland::Mountains, 0.0f, 1.0f>(island, "Mountains");
		Classes::ClampedProperty<&TerrainIsland::Ruggedness, 0.0f, 1.0f>(island, "Ruggedness");
		Classes::ClampedProperty<&TerrainIsland::Coast, 0.0f, 1.0f>(island, "Coast");
		Classes::ClampedProperty<&TerrainIsland::Cliffs, 0.0f, 1.0f>(island, "Cliffs");
		Classes::ClampedProperty<&TerrainIsland::Lowland, 0.0f, 1.0f>(island, "Lowland");
		Classes::ClampedProperty<&TerrainIsland::Terraces, 0.0f, 1.0f>(island, "Terraces");
		TagDeclaredProperties(island, core::Name("Terrain"));
		constexpr ecs::PropertyDoc DOCS[] = {
			{"Position",
			 "Its middle, in metres from the world's zero. The sea is at height zero, whatever Y says."},
			{"Seed", "What makes two islands with the same numbers different."},
			{"Radius", "Metres from its middle to the shore, on average."},
			{"Height", "Metres of its highest land over the sea. No more than its radius."},
			{"Beach", "Metres from the water to the back of a beach."},
			{"Mountains", "0 is rounded hills all over, 1 is steep land along a few ridges."},
			{"Ruggedness", "How deep gullies cut and how much rock stands out of a slope, 0 to 1."},
			{"Coast", "0 is a round shore, 1 is bays, capes, stacks and skerries."},
			{"Cliffs", "The share of the shore that is cliff and not beach, 0 to 1."},
			{"Lowland", "The share of the land that is low and gentle, fit to build on, 0 to 1."},
			{"Terraces",
			 "How much harder some layers of the rock are, 0 to 1: steps with shelves over them."},
		};
		Classes::Document(island, DOCS);
	}

	float IslesHeight(uint64_t seed, double x, double z) {
		// Grown once for the seed asked last: whoever asks here has no place to keep it.
		static std::mutex lock;
		static std::shared_ptr<const TerrainIsles> held;
		static uint64_t of = 0;
		std::shared_ptr<const TerrainIsles> isles;
		{
			const std::lock_guard guard(lock);
			if (held == nullptr || of != seed) held = TerrainIsles::Grow({}, seed), of = seed;
			isles = held;
		}
		return isles->HeightAt(x, z) / ISLES_EXTENT;
	}
}
