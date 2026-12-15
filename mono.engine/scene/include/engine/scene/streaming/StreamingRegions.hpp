#pragma once

// Boxes and balls that say when what is in them is loaded.
//
// A `StreamingRegion` is an ordinary placed instance: a developer moves and
// resizes it, a script makes one and destroys it, and it is saved, replicated and
// undone like any other. One with `Group` is a cell of its own
// (`world::CellSpace`), so what is in it loads, rests, leaves and is handed over
// together. Any other asks for the grid cells it touches.
//
// **A player does not get into a group that is not all there for them.**
// `HoldAtRegions` is that rule, and both the authority and a client's prediction
// step their characters through it.
//
// @tier L7 · shared

#include <engine/core/types/Vector3.hpp>
#include <engine/ecs/ClassId.hpp>
#include <engine/ecs/Entity.hpp>
#include <engine/scene/streaming/StreamingLeases.hpp>
#include <engine/scene/streaming/WorldStreaming.hpp>
#include <engine/world/CellDemand.hpp>
#include <engine/world/CellSpace.hpp>

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <vector>

namespace engine::ecs {
	class Store;
}

namespace engine::scene {

	// What a region's `Bounds` mean.
	enum class RegionShape : uint8_t {
		// The box, turned as it is.
		Box,
		// The largest ball in it.
		Ball,
	};

	// When a region is loaded.
	enum class RegionLoad : uint8_t {
		// As long as it is there.
		Always,
		// By distance, as cells are.
		Range,
		// While a player is in it or within its `EntryMargin`.
		Inside,
		// While a script says so, for everybody or for one player.
		Manual,
	};

	// On a `StreamingRegion`, beside its `Transform` and `Bounds`.
	struct StreamingRegion {
		// What it goes by in a cell's name. Given once by `NumberRegions`, zero
		// before that.
		uint32_t Number = 0;
		// Metres outside it at which somebody counts as being in it.
		float EntryMargin = 4.0f;
		RegionShape Shape = RegionShape::Box;
		RegionLoad Load = RegionLoad::Always;
		// Whether it is a cell of its own.
		bool Group = false;
		// Whether it runs whenever it is loaded, with nobody near.
		bool Simulate = true;
		// Whether it counts at all.
		bool Enabled = true;
		// Whether a `Manual` one is loaded for everybody.
		bool Loaded = false;
		// Explicit padding.
		uint8_t Reserved[2] = {};
	};

	// How many `Manual` regions one player may have loaded for them alone.
	inline constexpr size_t MAXIMUM_REGION_GRANTS = 16;
	// How many groups one player's machine is told it has.
	inline constexpr size_t MAXIMUM_REGION_PASSES = 32;

	// On a `Player`: the `Manual` regions loaded for them, by number.
	struct RegionGrants {
		std::array<uint32_t, MAXIMUM_REGION_GRANTS> Numbers{};

		bool operator==(const RegionGrants &) const = default;
	};

	// On a `Player` who plays from another machine: the groups that machine has all
	// of, by number. Written by the host from what the machine has acknowledged.
	struct RegionPasses {
		std::array<uint32_t, MAXIMUM_REGION_PASSES> Numbers{};

		bool operator==(const RegionPasses &) const = default;
	};

	// The regions of a world that count, and who owns which position.
	struct StreamingRegions {
		// One region: the instance it came from, its settings and its volume.
		struct Row {
			ecs::Entity Instance;
			StreamingRegion Settings;
			world::CellVolume Volume;
		};
		// By number.
		std::vector<Row> Rows;
		world::CellSpace Space;
		// Regions left out: past `world::cell_limits::REGIONS`, of no usable size,
		// or in something that itself streams.
		uint32_t Refused = 0;

		// The region with a number, or null.
		const Row *Find(uint32_t number) const;

		// The region a cell is the own cell of, or null.
		const Row *Of(const world::CellCoordinate &cell) const;
	};

	// Reads every region that counts: one under Workspace, in folders or in other
	// regions. Nothing in a world that does not stream.
	StreamingRegions StreamingRegionsOf(const ecs::Store &store);

	// What owns the positions of this world. Ask `OwnerOf` of it and nothing else.
	world::CellSpace StreamingSpaceOf(const ecs::Store &store);

	// Numbers every region that has no number or shares one. The older row keeps a
	// shared one, so a copy gets its own. A number is not used again while a cell
	// still goes by it. For the authority and an editor.
	//
	// @return Whether anything changed.
	bool NumberRegions(ecs::Store &store);

	// Gives every group its `StreamingCell`, and drops those of groups that are
	// gone and nobody has edited. For the authority and an editor.
	//
	// @return Whether anything changed.
	bool DeclareRegionGroups(ecs::Store &store, const StreamingRegions &regions);

	// Appends what the regions ask for right now.
	//
	// @param sources Who is where. A script's lease and a listener are near a
	//                `Range` region and never in an `Inside` one.
	// @param player  Whose `RegionGrants` count, or null for anybody's.
	// @param held    Numbers that were asked for last time, sorted. Replaced. A
	//                region is let go a little later than it is taken.
	void AppendRegionHolds(
		const ecs::Store &store,
		const StreamingRegions &regions,
		std::span<const world::InterestSource> sources,
		ecs::Entity player,
		std::vector<uint32_t> &held,
		std::vector<world::CellHold> &out
	);

	// Whether all of a group is there for a player: loaded for them, in this world,
	// and on their machine. Always true for a region that is no group.
	//
	// @param player May be null, for what is true of everybody.
	bool IsRegionOpen(const ecs::Store &store, const StreamingRegions::Row &region, ecs::Entity player);

	// Keeps a player's body out of every group that is not open to them.
	//
	// @param from     Where its middle was.
	// @param to       Where it is going. One already in such a group stays where it
	//                 was, and one that came a long way at once stays where it
	//                 landed.
	// @param velocity Loses what pushes it in.
	// @return Whether it was held.
	bool HoldAtRegions(
		const ecs::Store &store,
		const StreamingRegions &regions,
		ecs::Entity player,
		const core::Vector3 &from,
		core::Vector3 &to,
		core::Vector3 &velocity
	);

	// `HoldAtRegions` for every player's character, after they have moved, and then
	// who went in or out. Does nothing in a replica, whose client holds its own
	// prediction.
	void StepPlayersAtRegions(ecs::Store &store);

	// Resource: who is in which region. Saved, so a restored world does not say
	// again that everybody came in.
	struct RegionVisits {
		// One player in one region.
		struct Visit {
			uint32_t Region = 0;
			ecs::Entity Player;

			bool operator==(const Visit &) const = default;
		};
		// By region, then by player.
		std::vector<Visit> Inside;
	};

	// Finds out who went in and out of a region since the last call, and appends
	// an event for each.
	//
	// @param player Only this one, or null for every player.
	void StepRegionVisits(
		ecs::Store &store,
		const StreamingRegions &regions,
		ecs::Entity player,
		std::vector<StreamingEvent> &events
	);

	// Loads or unloads a `Manual` region.
	//
	// @param player For this one alone, or null for everybody.
	// @return False when it is no such region, or the player has
	//         `MAXIMUM_REGION_GRANTS` already.
	bool SetRegionLoaded(ecs::Store &store, ecs::Entity region, ecs::Entity player, bool loaded);

	// The `StreamingRegion` class.
	ecs::ClassId StreamingRegionClass();

	// The components above. Called by `RegisterStreamingComponents`.
	void RegisterStreamingRegionComponents();
}
