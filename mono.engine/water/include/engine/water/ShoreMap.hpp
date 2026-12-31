#pragma once

// What the ground does to the waves of an open sea: how they bend, slow down,
// shrink, break and run up a shore.
//
// The map is made once from the ground and the sea's settings, a few rows a
// tick, and only read after that. Waves are not simulated: a place on the map
// says which place of the open sea its water moves like, so the one wave
// function stays the one wave function.
//
// The same ground and settings make the same bits on every machine. The bake
// uses whole numbers for the ground and nothing but + - * / and square roots,
// and `ShoreMap.cpp` is compiled without fused multiply-adds. So a server and
// its clients agree without the map being sent.
//
// @tier L9 · shared

#include <engine/scene/environment/WaterBody.hpp>

#include <array>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <span>
#include <vector>

namespace engine::water {
	// The most cells along one side of a map. A wider box gets bigger ones.
	inline constexpr int32_t MAX_SHORE_CELLS = 512;
	// Headings a map is made for when the wind may turn the sea.
	inline constexpr int32_t SHORE_HEADINGS = 4;
	// The outer share of the box over which the map fades into the open sea.
	inline constexpr float SHORE_EDGE_SHARE = 0.14f;
	// Metres of water from which on no wave feels the ground.
	inline constexpr float SHORE_FELT_DEPTH = 6.0f;

	// The ground a map is made from, seen from above.
	struct ShoreGround {
		int32_t CellsX = 0;
		int32_t CellsZ = 0;
		float CellMetres = 1.0f;
		// Metres from the still water down to the lowest ground there is.
		float Floor = 0.0f;
		// Height over that, in steps of `scene::WATER_TILE_STEP`, row after row along Z.
		std::vector<uint16_t> Steps;
	};

	// The open sea around it.
	struct ShoreSea {
		// Metres between crests of the longest wave.
		float Length = 40.0f;
		// Metres from trough to crest of the highest third of the waves.
		float Height = 1.0f;
		// Metres of water out there.
		float Depth = 20.0f;
		// The way the waves travel, in degrees from +X toward +Z.
		float Direction = 0.0f;
		// Degrees either side of it they fan out over, which softens the edge of the calm
		// behind an island.
		float Spread = 25.0f;
		// 1, or `SHORE_HEADINGS` for a sea that may come from any side.
		int32_t Headings = 1;

		bool operator==(const ShoreSea &) const = default;
	};

	// What a cell is for waves from every side. Four floats and nothing else, as is
	// `ShoreWay`: the renderer copies the rows into textures.
	struct ShoreCell {
		// Metres the ground stands over the still water; below zero under it.
		float Ground = 0.0f;
		// Metres of water a wave feels there: the least within a couple of metres, so that
		// the side of a rock is no step to it.
		float WaveDepth = 0.0f;
		// Share of the water over ground that a sheet running up it keeps: little on a
		// gentle slope, all of it against a wall.
		float Sheet = 1.0f;
		// Share of the sideways move of a wave that is left, for whichever heading leaves
		// least. It keeps the surface from folding where the map is steep.
		float Sideways = 1.0f;
	};

	// What a cell is for waves of one heading.
	struct ShoreWay {
		// Metres from here to the place of the open sea whose waves are here now.
		//@{
		float PlaceX = 0.0f;
		float PlaceZ = 0.0f;
		//@}
		// Share of the open sea's wave height that is left, over 1 where waves crowd together.
		float Height = 1.0f;
		// Metres the water climbs for each metre of wave at sea.
		float RunUp = 0.0f;
	};

	// What a cell in front of a steep shore is for the long waves of every heading.
	//
	// A swell that runs past a cliff bends toward it, strikes it along a whole stretch, and
	// runs back out. A place of the open sea cannot tell that, for its waves cross as they
	// please. So near walls the long waves all come from square off the broad line of the
	// land, go round each rock that stands before it, and are thrown back by what they strike.
	struct ShoreWall {
		// Metres of open sea the wave on its way in has behind it, counted from the line of the
		// land, and the wave on its way back out. Alike where it strikes.
		//@{
		float Coming = 0.0f;
		float Leaving = 0.0f;
		//@}
		// Share of the long waves that do this here, 0 at a beach and at sea. A cell of 0 has none
		// beside it that is more, so a reader may ask that one and leave out the rest.
		float Share = 0.0f;
		// How high they are on their way out, for each metre on their way in.
		float Thrown = 0.0f;
	};

	// The map. Never changes once made, so any thread may read it.
	struct ShoreMap {
		int32_t CellsX = 0;
		int32_t CellsZ = 0;
		float CellMetres = 1.0f;
		ShoreSea Sea;
		std::vector<ShoreCell> Cells;
		// For each heading, a cell each. Heading `h` is turned `h` even shares of a circle
		// from `Sea.Direction`.
		std::vector<std::vector<ShoreWay>> Ways;
		// A cell each. Empty in a map that knows no walls.
		std::vector<ShoreWall> Walls;

		// Between the cells, by the smooth curve through three of them each way that the
		// shader uses. `x` and `z` are metres from the low corner; outside is the edge.
		//@{
		[[nodiscard]] ShoreCell CellAt(float x, float z) const;
		[[nodiscard]] ShoreWay WayAt(int32_t heading, float x, float z) const;
		[[nodiscard]] ShoreWall WallAt(float x, float z) const;
		//@}

		// A number of every bit in the map, for comparing two machines.
		[[nodiscard]] uint64_t Signature() const;
	};

	// Makes a map, a few rows at a time.
	class ShoreBake {
	  public:
		// `ground.Steps` must hold a step for each cell. Settings that are no number, or
		// out of range, are brought into it.
		ShoreBake(const ShoreGround &ground, const ShoreSea &sea);
		// Bakes one heading of the map alone, or its walls, for a thread of its own. `Join`
		// makes the map of the parts.
		//
		// @param heading From zero to one less than the headings of the sea, and that number
		//                itself for the walls.
		ShoreBake(const ShoreGround &ground, const ShoreSea &sea, int32_t heading);
		~ShoreBake();
		ShoreBake(const ShoreBake &) = delete;
		ShoreBake &operator=(const ShoreBake &) = delete;

		// Does about as much work as `rows` rows of cells are. How the work is cut up
		// changes nothing in the map.
		//
		// @return True once the map is done.
		bool Step(size_t rows);

		// Rows of the whole work, by the size of the grid and the number of headings alone.
		[[nodiscard]] size_t Rows() const;

		// Share of the work that is done, 0 to 1.
		[[nodiscard]] float Progress() const;

		// The map, or null while it is not done.
		[[nodiscard]] std::shared_ptr<const ShoreMap> Map() const;

		// The map of parts that are all done, one for each heading in turn and then the walls:
		// the same bits as of one bake for all. Empties the parts.
		[[nodiscard]] static std::shared_ptr<const ShoreMap>
		Join(std::span<const std::unique_ptr<ShoreBake>> parts);

	  private:
		struct Work;
		std::unique_ptr<Work> State;

		// The headings from `first` to before `last`, and the walls if that is past them all.
		void Plan(const ShoreGround &ground, const ShoreSea &sea, int32_t first, int32_t last);
	};
}
