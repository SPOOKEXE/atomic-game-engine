#pragma once

// The ground as a signed distance: a height function, and sparse bricks where
// somebody changed it.
//
// Distances are metres from the surface, negative inside the ground. Everything
// is sampled at the corners of one lattice, `VoxelSize` apart, named by whole
// numbers from the world's zero, so two chunks that meet read the same numbers.
//
// A brick replaces the height function where it is. It stores the distance to
// about four voxels each way and forgets what lies further, because only the
// sign matters there.
//
// @tier L7 · shared

#include <engine/core/math/Noise.hpp>
#include <engine/core/types/Vector3.hpp>

#include <array>
#include <compare>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <span>
#include <vector>

namespace engine::core {
	class ByteReader;
	class ByteWriter;
}

namespace engine::scene {
	class RiverNetwork;
	class RoundGround;

	// Corners along one side of a brick.
	inline constexpr int32_t TERRAIN_BRICK = 16;
	inline constexpr size_t TERRAIN_BRICK_CORNERS = size_t(TERRAIN_BRICK) * TERRAIN_BRICK * TERRAIN_BRICK;
	// Steps of a stored distance in one voxel.
	inline constexpr float TERRAIN_DISTANCE_STEPS = 32.0f;
	// The most bricks one world holds: 512 MiB of them unpacked.
	inline constexpr size_t MAX_TERRAIN_BRICKS = 1u << 16;
	// A corner whose material is whatever the ground's rules say.
	inline constexpr uint8_t TERRAIN_NATURAL = 255;

	// Where a brick is, in bricks from the world's zero.
	struct TerrainBrickKey {
		int32_t X = 0, Y = 0, Z = 0;
		auto operator<=>(const TerrainBrickKey &) const = default;
	};

	// The corners of one brick, x fastest, then y, then z.
	struct TerrainBrick {
		// 1/32 of a voxel, clamped.
		std::array<int8_t, TERRAIN_BRICK_CORNERS> Distance{};
		// Index of a material of the world's ground, or `TERRAIN_NATURAL`.
		std::array<uint8_t, TERRAIN_BRICK_CORNERS> Material{};

		bool operator==(const TerrainBrick &) const = default;
	};

	// One brick and where it belongs.
	struct TerrainPlacedBrick {
		TerrainBrickKey Key;
		// Null, in a list of changes, is the ground as it grew.
		std::shared_ptr<const TerrainBrick> Brick;
		// Of the brick's corners, so two volumes compare without reading them.
		uint64_t Signature = 0;
	};

	// Joins a word to a hash. Ground is told apart by these alone, and the numbers of
	// near and far chunks are small and alike, so `MixSignature` is not enough here:
	// with it two chunks of one world came out the same, and one was never drawn.
	inline uint64_t TerrainMix(uint64_t hash, uint64_t word) {
		return core::math::noise::Mix(hash ^ word * 0x9E3779B97F4A7C15ull);
	}

	// Never zero.
	uint64_t TerrainBrickSignature(const TerrainBrick &brick);

	// The bricks of a world, in key order. Copying one copies handles, so a worker
	// keeps a copy and reads it while the world changes its own.
	class TerrainVolume {
	  public:
		const TerrainBrick *Find(const TerrainBrickKey &key) const;

		// Takes these bricks and no others. Of two with one key the first stays.
		// Past the limit the last ones are dropped.
		void Assign(std::vector<TerrainPlacedBrick> bricks);

		// Whether a brick reaches into the box of corners from `low` to `high`,
		// both included.
		bool Touches(const std::array<int32_t, 3> &low, const std::array<int32_t, 3> &high) const;

		// A signature of the bricks that reach into the columns from `low` to
		// `high`, both included, at any height. Zero where nobody changed the
		// ground, and zero again when a change is taken back.
		uint64_t Signature(const std::array<int32_t, 2> &low, const std::array<int32_t, 2> &high) const;
		// The same for a box of corners.
		uint64_t SignatureInBox(const std::array<int32_t, 3> &low, const std::array<int32_t, 3> &high) const;

		// Adds the heights, in bricks, of the bricks over one square.
		void Column(int32_t x, int32_t z, std::vector<int32_t> &heights) const;

		std::span<const TerrainPlacedBrick> Bricks() const {
			return Placed;
		}
		bool Empty() const {
			return Placed.empty();
		}

	  private:
		std::vector<TerrainPlacedBrick> Placed;
	};

	// The brick a corner is in and where in it.
	//@{
	constexpr TerrainBrickKey TerrainBrickOf(int32_t x, int32_t y, int32_t z) {
		return {x >> 4, y >> 4, z >> 4};
	}
	constexpr size_t TerrainCornerOf(int32_t x, int32_t y, int32_t z) {
		return size_t(x & 15) + size_t(y & 15) * TERRAIN_BRICK +
			   size_t(z & 15) * size_t(TERRAIN_BRICK) * TERRAIN_BRICK;
	}
	//@}

	// A height function over world metres, giving metres.
	using TerrainGround = float (*)(const void *context, double x, double z);

	// The ground of one world as a worker reads it. Pure: equal fields give equal
	// answers on every machine.
	struct TerrainField {
		TerrainGround Ground = nullptr;
		const void *Context = nullptr;
		const TerrainVolume *Volume = nullptr;
		float VoxelSize = 1.0f;
		// The water whose beds are in `Ground`, or none.
		const RiverNetwork *Rivers = nullptr;
		// Round bodies in place of `Ground`, or none. They have no columns, so whoever
		// shares a height between corners has to ask for this first.
		const RoundGround *Round = nullptr;

		// The height function at a corner's column, or far below with none.
		float HeightAt(int32_t x, int32_t z) const;
		// The distance at a corner whose column's height is `height`. Round ground is
		// measured at the corner itself.
		float DistanceAt(int32_t x, int32_t y, int32_t z, float height) const;
		float DistanceAt(int32_t x, int32_t y, int32_t z) const {
			return DistanceAt(x, y, z, HeightAt(x, z));
		}
		uint8_t MaterialAt(int32_t x, int32_t y, int32_t z) const;
	};

	// What a brush puts down. Each has a field of its own.
	enum class TerrainMatter : uint8_t {
		Ground,
		// Painted water. Nothing of it is there until somebody paints it.
		Water,
	};
	inline constexpr size_t TERRAIN_MATTERS = 2;

	// What a brush does to the ground.
	enum class TerrainEditKind : uint8_t {
		// Adds ground, joined smoothly to what is there.
		Add,
		// Takes ground away.
		Subtract,
		// Evens out bumps.
		Smooth,
		// Pulls the ground to the brush's middle height.
		Flatten,
		// Changes the material of the ground that is there.
		Paint,
	};
	enum class TerrainBrushShape : uint8_t {
		Ball,
		Box,
		// A box whose top follows `TerrainEdit::Heights`. It cannot be smoothed or flattened.
		Heights,
	};

	// One stroke's worth of change.
	struct TerrainEdit {
		TerrainEditKind Kind = TerrainEditKind::Add;
		TerrainBrushShape Shape = TerrainBrushShape::Ball;
		// Metres from the world's zero.
		std::array<double, 3> Centre{};
		// A ball's radius in X, or a box's half sides.
		core::Vector3 Extent{4.0f, 4.0f, 4.0f};
		// For `Heights`: metres over the floor of the box, `HeightColumns` along X and then
		// row after row along Z, spread evenly from one side of the box to the other. The
		// ground runs straight between them. At least two each way. Two grids side by side
		// need to overlap by one step: where they only touch, neither has ground.
		//@{
		std::span<const float> Heights = {};
		int32_t HeightColumns = 0;
		//@}
		// Metres over which an added or removed shape melts into the ground.
		float Blend = 0.0f;
		// How much of a `Smooth` or `Flatten` one stroke does, 0 to 1.
		float Strength = 1.0f;
		// For `Add` and `Paint`.
		uint8_t Material = TERRAIN_NATURAL;
	};

	// The corners an edit may change, both ends included. False when it reaches
	// past what one edit or the lattice may.
	bool TerrainEditReach(
		const TerrainEdit &edit, float voxelSize, std::array<int32_t, 3> &low, std::array<int32_t, 3> &high
	);

	// The most corners one edit may touch along an axis, and one of `Heights` along X
	// and Z.
	//@{
	inline constexpr int32_t MAX_TERRAIN_EDIT_CORNERS = 256;
	inline constexpr int32_t MAX_TERRAIN_HEIGHT_CORNERS = 1024;
	//@}

	// Works out what an edit does. The bricks are worked out from the ground as it
	// is, so smoothing does not read its own answers.
	//
	// @param made The bricks that change, null where the ground is again as it grew.
	// @return False, with nothing made, when the edit is too large or has a bad
	//         number.
	bool WorkOutTerrainEdit(
		const TerrainField &field, const TerrainEdit &edit, std::vector<TerrainPlacedBrick> &made
	);

	// One brick, runs of equal corners folded, and back.
	//@{
	inline constexpr uint32_t MAXIMUM_TERRAIN_BRICK_BYTES = uint32_t(TERRAIN_BRICK_CORNERS) * 4;
	void WriteTerrainBrick(core::ByteWriter &writer, const TerrainBrick &brick);
	bool ReadTerrainBrick(core::ByteReader &reader, TerrainBrick &out);
	//@}
}
