#pragma once

// The simulated bodies of a world: a grid over the ground of each, what flows
// into it, and the tiles the authority sends it in.
//
// The authority finds the ground with rays, steps the grid once a tick and writes
// what changed into `scene::WaterTile` rows, a few a tick. A replica finds the
// same ground, reads the tiles, and leaves the motion between them to its
// picture. Both answer `WaterField::At` from the grid.
//
// @tier L9 · shared

#include <engine/core/types/Vector3.hpp>
#include <engine/ecs/Entity.hpp>
#include <engine/water/ShallowWater.hpp>

#include <cstdint>
#include <memory>
#include <vector>

namespace engine::ecs {
	class Store;
}

namespace engine::water {
	// Simulated bodies one world steps, in entity order.
	inline constexpr size_t MAX_WATER_REGIONS = 8;
	// Rays a world sends down to find the ground, a tick.
	inline constexpr size_t GROUND_RAYS_PER_TICK = 4096;
	// Tiles a world sends, a tick. Each is 516 bytes.
	inline constexpr size_t WATER_TILES_PER_TICK = 2;

	// Another body of water that reaches into a region. The cells it covers are
	// held at its level, so a lake that rises floods the box and a flood drains
	// into the lake.
	struct WaterHolder {
		ecs::Entity Body;
		// Metres its surface is over its authored rest: level and displaced water.
		float Lift = 0.0f;
	};

	// One part floating in a region, with the volume it pushes aside eased in.
	struct RegionFloater {
		ecs::Entity Part;
		ShallowBody Body;
	};

	// Water poured in or scooped out by `AddWater`, still to be let in.
	struct WaterPour {
		// Metres from the box's low corner.
		//@{
		float X = 0.0f;
		float Z = 0.0f;
		//@}
		float Radius = 1.0f;
		// Cubic metres left; below zero they are taken out.
		float Left = 0.0f;
	};
	// Pours one region keeps waiting. Each lets in a column at most a quarter of a
	// metre deep a tick, so a big one takes a while.
	inline constexpr size_t MAX_WATER_POURS = 64;

	// The simulated grid of one body of water, and what stands in it or runs into it.
	struct WaterRegion {
		ecs::Entity Body;
		// The box's low corner over X and Z, and over Y the body's position, which
		// every height in the grid is measured from.
		core::Vector3 Corner;
		// The box the ground was looked for in, below and above `Corner.Y`.
		//@{
		float Floor = 8.0f;
		float Ceiling = 8.0f;
		//@}
		ShallowGrid Grid;
		// Which of `Holders` covers each cell, less one, and that body's surface at
		// its authored rest there.
		//@{
		std::vector<uint8_t> HeldBy;
		std::vector<float> HeldRest;
		std::vector<WaterHolder> Holders;
		//@}
		// What its steps read: `scene::Gravity` and `scene::WaterCells`, bounded.
		//@{
		float Gravity = 9.81f;
		float Roughness = 0.03f;
		float Calming = 0.1f;
		//@}
		std::vector<ShallowSource> Sources;
		std::vector<WaterPour> Pours;
		std::vector<RegionFloater> Floaters;
		// Metres of rain and of soaking not yet worth a step.
		//@{
		float PendingRain = 0.0f;
		float PendingSoak = 0.0f;
		//@}
		// Ticks nothing has moved for. A still region is not stepped.
		uint32_t StillTicks = 0;
		// The next cell to look for the ground under. At the end, all are known.
		uint32_t GroundCursor = 0;
		// Seconds since the last look round was finished.
		float GroundAge = 0.0f;
		// What the ground was looked for against, so a change starts another look.
		uint64_t GroundKey = 0;
		// Whether every cell's ground has been found once.
		bool Ready = false;
		// Whether this region's own first water has been let in.
		bool Started = false;
		// Rise with every change of the ground or of who holds a cell, and with
		// every change of the depths.
		//@{
		uint64_t GroundRevision = 1;
		uint64_t WaterRevision = 1;
		//@}

		// The depth of each cell as last sent, or on a replica as last heard, in
		// steps of `scene::WATER_TILE_STEP`, and the tile rows themselves.
		//@{
		std::vector<uint16_t> Sent;
		std::vector<ecs::Entity> Tiles;
		uint32_t TileCursor = 0;
		//@}

		// Metres per second over X and Z in the middle of a cell.
		[[nodiscard]] core::Vector3 SpeedIn(int32_t x, int32_t z) const;
		// Whether a place in the world is inside the box.
		[[nodiscard]] bool Holds(const core::Vector3 &place) const;
		[[nodiscard]] int32_t TilesX() const;
		[[nodiscard]] int32_t TilesZ() const;
	};

	// The region a simulated body runs in, or null before its ground is known.
	[[nodiscard]] std::shared_ptr<const WaterRegion> RegionOf(const ecs::Store &store, ecs::Entity body);
}
