#pragma once

// Islands of a few kilometres, for the ground generator `Isles`.
//
// Each `TerrainIsland` under `Workspace.Terrain` is one island: a place, a size and what
// kind of land it is. Rain is run over it until its valleys have cut themselves, once for a
// set of numbers and on workers, and what comes out is kept as a coarse map. The height
// function reads that map and adds what is smaller than it: gullies, crags, rock bands,
// dunes, stacks and skerries. Islands that touch grow together, and the sea bed shelves
// between those that do not.
//
// Every machine grows them for itself and gets the same bits, so only the numbers are sent.
//
// @tier L7 · shared

#include <engine/core/types/Vector3.hpp>
#include <engine/ecs/Entity.hpp>
#include <engine/ecs/Instance.hpp>

#include <array>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <span>
#include <vector>

namespace engine::ecs {
	class Store;
}

namespace engine::scene {
	// The most islands of one world. More are left out, those furthest along x first.
	inline constexpr size_t MAXIMUM_TERRAIN_ISLANDS = 64;

	// One island, a child of the Terrain. The defaults are an island some 2.4 km across.
	struct TerrainIsland {
		// What makes two islands of the same numbers different.
		uint32_t Seed = 1;
		// Its middle, in metres from the world's zero. Its Y is not read: the sea is at zero.
		core::Vector3 Position{};
		// Metres from the middle to the shore, on average.
		float Radius = 1200.0f;
		// Metres of its highest land over the sea.
		float Height = 260.0f;
		// 0 is rounded hills all over, 1 is steep land along a few ridges.
		float Mountains = 0.5f;
		// How deep gullies cut and how much rock stands out of a slope, 0 to 1.
		float Ruggedness = 0.45f;
		// 0 is a round shore, 1 is bays, capes, stacks and skerries.
		float Coast = 0.55f;
		// The share of the shore that is cliff and not beach.
		float Cliffs = 0.4f;
		// Metres from the water to the back of a beach.
		float Beach = 26.0f;
		// The share of the land that is low and gentle.
		float Lowland = 0.3f;
		// How much harder some layers of the rock are, 0 to 1: they stand out as steps with
		// shelves over them.
		float Terraces = 0.35f;

		bool operator==(const TerrainIsland &) const = default;
	};

	// What its numbers may be.
	//@{
	inline constexpr std::array<float, 2> ISLAND_PLACE{-60'000.0f, 60'000.0f};
	inline constexpr std::array<float, 2> ISLAND_RADIUS{150.0f, 6'000.0f};
	inline constexpr std::array<float, 2> ISLAND_HEIGHT{5.0f, 2'000.0f};
	inline constexpr std::array<float, 2> ISLAND_BEACH{4.0f, 120.0f};
	inline constexpr std::array<float, 2> ISLAND_SHARE{0.0f, 1.0f};
	//@}

	// An island with every number in its range, those that are none being the default.
	TerrainIsland SanitizedIsland(TerrainIsland island);

	// One island grown: a square map of its land round its own middle.
	class IsleMap;

	// The land of all islands together.
	class TerrainIsles {
	  public:
		// Grows the islands that no other land has yet. A tenth of a second to a second of
		// one thread for each.
		//
		// @param islands Those of a world. None is one island of the default numbers.
		// @param seed    Of what is smaller than the maps.
		// @threadsafe
		static std::shared_ptr<const TerrainIsles>
		Grow(std::span<const TerrainIsland> islands, uint64_t seed);

		// Metres over the sea, below zero under it.
		//
		// @param x,z Metres from the world's zero.
		// @threadsafe
		float HeightAt(double x, double z) const;
		// About how many metres a place lies inland of the shore, below zero at sea.
		//
		// @threadsafe
		float InlandAt(double x, double z) const;

		// No land is higher and no sea deeper, in metres.
		float Extent() const {
			return Reach;
		}
		// The square round the world's zero that holds all of the land: metres from its
		// middle to a side.
		double Half() const {
			return Side;
		}
		// Of the numbers it grew from. Never zero.
		uint64_t Signature() const {
			return Key;
		}
		size_t Bytes() const;

	  private:
		// arch-waiver ecs-copy: the numbers this land was grown from. It never changes once made, and
		// jobs read it while the store moves on.
		std::vector<TerrainIsland> Islands;
		// By island.
		std::vector<std::shared_ptr<const IsleMap>> Maps;
		// `Rocks` is of what stands in the sea, and has a part of every island's own seed.
		uint64_t Seed = 0, Rocks = 0, Key = 1;
		double Side = 0.0;
		float Reach = 0.0f;
	};

	// The signature `TerrainIsles::Grow` gives for the same arguments, without growing any.
	uint64_t TerrainIslesSignature(std::span<const TerrainIsland> islands, uint64_t seed);

	// Whether an instance lies under the world's Terrain, and so has a say in its ground.
	bool ShapesTerrain(const ecs::Store &store, ecs::Entity entity, ecs::Entity terrain);

	// The islands of a world, sanitized and in an order every machine agrees on.
	std::vector<TerrainIsland> TerrainIslandsOf(ecs::Store &store);

	// The generator `Isles` where nobody has grown any: the default island, for a
	// `VerticalExtent` of `ISLES_EXTENT` metres.
	inline constexpr float ISLES_EXTENT = 512.0f;
	float IslesHeight(uint64_t seed, double x, double z);

	// The component and the class. Called by the scene's own registration.
	//@{
	void RegisterTerrainIslandComponent();
	void RegisterTerrainIslandClass(ecs::ClassId instance);
	//@}
}
