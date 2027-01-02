#pragma once

// Ground made of cubes.
//
// `Terrain.Blocks` turns the recipe of a world into cubes of `BlockSize` metres. A cube is air
// or one of the world's `TerrainLayer`s, by its `Index`. What the recipe puts at a place hangs on
// the height of the land over the middle of its column and on the layers' own rules, so a cube is
// the same on every machine and at any time.
//
// What somebody built or dug lies in `TerrainRegion`s as it does for smooth ground, 32 cubes a
// side, of the matter `Blocks`. Each of their corners stands for one cube: `Material` is its
// kind, `BLOCK_AIR` where it was dug, and `BLOCK_NATURAL` where the recipe still has the say. So
// they are saved, sent, listed and undone by what does it for bricks, and a world may go over
// from one kind of ground to the other and back and lose neither.
//
// A cube is named by whole numbers from the world's zero, and covers the metres from its number
// times `BlockSize` to the next one's.
//
// `BlockMesh.hpp` makes what is drawn of it. Not for planets.
//
// @tier L7 · shared

#include <engine/core/types/Vector3.hpp>
#include <engine/ecs/Instance.hpp>
#include <engine/scene/Enums.hpp>
#include <engine/scene/terrain/SmoothTerrain.hpp>
#include <engine/scene/terrain/TerrainVolume.hpp>

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <optional>
#include <span>
#include <vector>

namespace engine::ecs {
	class Store;
}

namespace engine::scene {
	// On the Terrain instance: whether its ground is cubes, and how wide one is.
	struct BlockTerrain {
		// Metres along one side of a cube. Edits are kept in cubes, so a change of it stretches
		// them.
		float BlockSize = 1.0f;
		// On goes before `SmoothTerrain::Smooth`.
		bool Blocks = false;
		// Explicit padding.
		std::array<uint8_t, 3> Reserved{};
	};
	inline constexpr float MINIMUM_BLOCK_SIZE = 0.125f;
	inline constexpr float MAXIMUM_BLOCK_SIZE = 64.0f;

	// What a cube is: the `Index` of a `TerrainLayer`, or air.
	using BlockKind = uint8_t;
	inline constexpr BlockKind BLOCK_AIR = TERRAIN_NATURAL - 1;
	// Of an edit alone: whatever the recipe has there.
	inline constexpr BlockKind BLOCK_NATURAL = TERRAIN_NATURAL;
	constexpr bool IsSolidBlock(BlockKind kind) {
		return kind < BLOCK_AIR;
	}

	// How many cubes from the top of a column down are of the kind its surface has. What lies
	// deeper is what the layers give a cliff there.
	inline constexpr int32_t BLOCK_SURFACE_DEPTH = 3;

	// The cubes of a world at one moment. A worker keeps it and reads it while the world goes on
	// changing. Pure: equal recipes, layers and edits give equal cubes on every machine.
	class BlockGround {
	  public:
		// The cubes of one column as the recipe has them, for cells of some level.
		struct Column {
			// The first cell over the ground, counted in cells of the level.
			int32_t Top = 0;
			BlockKind Surface = 0;
			BlockKind Under = 0;
		};

		// @param land   The ground as it was generated. Its own edits are not looked at.
		// @param edits  Of the matter `Blocks`, or null for none.
		// @param layers Those of the world, as `TerrainLayersOf` gives them.
		static std::shared_ptr<const BlockGround> Make(
			TerrainSnapshot land,
			std::shared_ptr<const TerrainVolume> edits,
			std::span<const TerrainLayer> layers,
			float blockSize
		);

		float BlockSize() const {
			return Size;
		}
		const TerrainVolume &Edits() const {
			return *Changes;
		}
		// What the recipe was made from. Its volume is empty.
		const TerrainSnapshot &Land() const {
			return Generated;
		}
		// Whether the recipe makes any ground.
		bool Grows() const {
			return Generated.Height != nullptr;
		}

		// The land over a place along the ground, in metres.
		float HeightAt(double x, double z) const;
		// The height of the land over the middle of a column of cells.
		float CellHeight(int32_t x, int32_t z, uint8_t level) const;
		// What grows in a column.
		//
		// @param height Of it, from `CellHeight`.
		// @param slopes How much the land rises in one metre along x and z.
		Column ColumnOf(
			int32_t x, int32_t z, uint8_t level, float height, const std::array<float, 2> &slopes
		) const;
		// How many cells of ground stand in a column over the world's zero, below it less than none.
		int32_t TopOf(int32_t x, int32_t z, uint8_t level, float height) const;
		// What a cell of a column is made of, by its number from the world's zero.
		BlockKind KindIn(const Column &column, int32_t y, uint8_t level) const {
			if (y >= column.Top) return BLOCK_AIR;
			const int32_t depth = BLOCK_SURFACE_DEPTH >> std::min<uint8_t>(level, 8);
			return column.Top - y <= std::max(depth, 1) ? column.Surface : column.Under;
		}

		// What one cube is, edits included.
		BlockKind At(const TerrainBrickKey &block) const;
		// What the recipe has there.
		BlockKind GrownAt(const TerrainBrickKey &block) const;

		// The highest solid cube of a column at or under `from`.
		//
		// @return False where there is none down to the end of what was edited and grown.
		bool TopUnder(int32_t x, int32_t z, int32_t from, int32_t &top) const;

		// What the recipe and the layers come to, without the edits. Never zero.
		uint64_t Recipe() const {
			return Key;
		}
		// The same for a box along the ground, as `TerrainSnapshot::RecipeOver` has it.
		uint64_t RecipeOver(const std::array<double, 2> &low, const std::array<double, 2> &high) const;

	  private:
		// A layer as its rules are asked for.
		struct Rule {
			float LeastSlope = 0.0f, MostSlope = 90.0f, SlopeBlend = 0.0f;
			float LeastHeight = 0.0f, MostHeight = 0.0f, HeightBlend = 0.0f;
			float NearWater = 0.0f, Cover = 1.0f, PatchSize = 32.0f;
			BlockKind Kind = 0;
		};

		BlockKind KindAt(double x, double z, float height, float slope) const;

		TerrainSnapshot Generated;
		TerrainField Field;
		std::shared_ptr<const TerrainVolume> Changes;
		// From the top layer down.
		std::vector<Rule> Rules;
		BlockKind Ground = 0;
		float Size = 1.0f;
		uint64_t RuleKey = 0;
		uint64_t Key = 0;
	};

	// The settings on the world's Terrain, clamped, or the defaults.
	BlockTerrain BlockTerrainSettings(const ecs::Store &store);
	// Whether the world's ground is cubes.
	bool HasBlockTerrain(const ecs::Store &store);
	// The cubes now, or null in a world whose ground is something else. `TerrainSnapshotOf` has
	// the same in `TerrainSnapshot::Blocks`.
	std::shared_ptr<const BlockGround> BlockGroundOf(ecs::Store &store, TerrainWait wait = TerrainWait::Always);

	// The cube a place is in, or nothing for one past the end of the lattice.
	//
	// @param place Metres from the world's zero.
	std::optional<TerrainBrickKey> BlockAt(const std::array<double, 3> &place, float blockSize);

	// A box of cubes, both ends included.
	struct BlockBox {
		TerrainBrickKey Low, High;
		// Cubes along an axis.
		int64_t Side(size_t axis) const {
			return axis == 0   ? int64_t(High.X) - Low.X + 1
				   : axis == 1 ? int64_t(High.Y) - Low.Y + 1
							   : int64_t(High.Z) - Low.Z + 1;
		}
		int64_t Count() const {
			return Side(0) * Side(1) * Side(2);
		}
	};
	// The most cubes one call reads or writes, and the most along one side of it.
	//@{
	inline constexpr int64_t MAXIMUM_BLOCKS_AT_ONCE = int64_t(1) << 24;
	inline constexpr int64_t MAXIMUM_BLOCK_SIDE = 1024;
	//@}
	// Whether a box is in the lattice, the right way round and no larger than one call takes.
	bool IsBlockBox(const BlockBox &box);

	// Makes every cube of a box of one kind. `BLOCK_NATURAL` gives them back to the recipe.
	//
	// @return False with nothing changed for a box or a kind that is none, in a replica, and where
	//         the ground is not cubes.
	bool FillBlocks(ecs::Store &store, const BlockBox &box, BlockKind kind);
	// Puts a box of kinds in, x fastest, then y, then z.
	bool WriteBlocks(ecs::Store &store, const BlockBox &box, std::span<const BlockKind> kinds);
	// Reads them, edits and all. Empty for a box that is none.
	std::vector<BlockKind> ReadBlocks(const BlockGround &ground, const BlockBox &box);

	// Where a line first meets a cube.
	struct BlockHit {
		TerrainBrickKey Block;
		// Metres from the world's zero.
		std::array<double, 3> Place{};
		// The face it went in through.
		NormalId Face = NormalId::Top;
		BlockKind Kind = 0;
	};
	// Steps from cube to cube, so nothing thin is passed by.
	//
	// @param direction Of length one.
	// @param reach     Metres, at most `MAXIMUM_TERRAIN_HORIZON`.
	// @return False when it meets none, or starts in one.
	bool BlockRay(
		const BlockGround &ground,
		const std::array<double, 3> &from,
		const core::Vector3 &direction,
		double reach,
		BlockHit &hit
	);

	// A run of equal solid cubes as one box: what bodies stand on.
	struct SolidBlocks {
		// From the low corner of the cube of 32 it is in, both ends included.
		//@{
		std::array<uint8_t, 3> Low{}, High{};
		//@}
		bool operator==(const SolidBlocks &) const = default;
	};
	// The boxes that fill the solid cubes of one chunk of 32, as few as a greedy walk finds. Those
	// no body can reach are left out where that makes none of the others smaller.
	//
	// @param key In chunks from the world's zero.
	// @threadsafe
	std::vector<SolidBlocks> SolidBlocksIn(const BlockGround &ground, const TerrainBrickKey &key);

	// The component. Called by the scene's own registration.
	//@{
	void RegisterBlockTerrainComponent();
	void RegisterBlockTerrainProperties(ecs::ClassId terrain);
	//@}
}
