#pragma once

// A chunk of a ground of cubes as the faces somebody can see.
//
// A chunk is 32 cells a side and named as a chunk of smooth ground is, by a `TerrainChunkKey`.
// A cell is one cube at level zero and twice as wide each level up, so `SelectTerrainChunks`
// chooses them and `TerrainChunkCorner` places them with the size of a cube for the voxels'.
//
// A chunk has the faces of its own solid cells that look at air. Cells of a wider one beside it
// are looked at as they are there, and the sides it shows to a finer one are cut into that one's
// cells. So the faces of any set of chunks that covers a place once close round its solid cells,
// with no skirts.
//
// Faces that lie in one plane, of one kind and with one shade along the seam, are one face. They
// lie in six runs by the way they look, and a run that looks away from the eye need not be drawn.
//
// The device makes the four corners from one record: `BlockFaceCorner` says how.
//
// @tier L7 · shared

#include <engine/core/types/AABB.hpp>
#include <engine/scene/Enums.hpp>
#include <engine/scene/terrain/BlockGround.hpp>
#include <engine/scene/terrain/TerrainSurface.hpp>

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <utility>
#include <vector>

namespace engine::scene {
	// Ways a face can look, in the order of `NormalId`: +x, +y, +z, -x, -y, -z.
	inline constexpr size_t BLOCK_FACINGS = 6;
	// Steps of a face's numbers along one cell. Two, for the border to a finer chunk.
	inline constexpr int32_t BLOCK_FACE_STEPS = 2;

	// One face, 8 bytes as the device reads them, the lowest bits first.
	//
	// `Place`: x, y and z of its low corner from the chunk's, 7 bits each in half cells, then 3 bits
	// of the way it looks and 8 of its kind.
	// `Spread`: how far it goes along its first and its second axis, 6 bits each and one less than
	// it is, in half cells, then 2 bits of shade for each corner. The rest is zero.
	//
	// The axes of a face that looks along x are y and z, along y they are z and x, along z they
	// are x and y.
	struct BlockFace {
		uint32_t Place = 0;
		uint32_t Spread = 0;

		static constexpr BlockFace
		Of(const std::array<uint32_t, 3> &low,
		   NormalId facing,
		   BlockKind kind,
		   uint32_t across,
		   uint32_t along,
		   uint32_t shades) {
			return {
				low[0] | low[1] << 7 | low[2] << 14 | uint32_t(facing) << 21 | uint32_t(kind) << 24,
				(across - 1) | (along - 1) << 6 | shades << 12
			};
		}
		constexpr uint32_t Low(size_t axis) const {
			return Place >> (7 * axis) & 127u;
		}
		constexpr NormalId Facing() const {
			return NormalId(Place >> 21 & 7u);
		}
		constexpr BlockKind Kind() const {
			return BlockKind(Place >> 24);
		}
		// Half cells along the first and the second axis.
		//@{
		constexpr uint32_t Across() const {
			return (Spread & 63u) + 1;
		}
		constexpr uint32_t Along() const {
			return (Spread >> 6 & 63u) + 1;
		}
		//@}
		// How open corner 0 to 3 is, from 0 in a corner of three walls to 3 in the open.
		constexpr uint32_t Shade(size_t corner) const {
			return Spread >> (12 + 2 * corner) & 3u;
		}
		bool operator==(const BlockFace &) const = default;
	};
	static_assert(sizeof(BlockFace) == 8);

	// The axis a face looks along, and whether it looks towards less.
	//@{
	constexpr size_t BlockAxisOf(NormalId facing) {
		return size_t(facing) % 3;
	}
	constexpr bool IsBlockFacingBack(NormalId facing) {
		return size_t(facing) >= 3;
	}
	//@}

	// Corner 0 to 3 of a face in half cells from the chunk's low corner. Bit 0 is its far end along
	// the first axis, bit 1 along the second.
	constexpr std::array<uint32_t, 3> BlockFaceCorner(const BlockFace &face, size_t corner) {
		std::array<uint32_t, 3> at{face.Low(0), face.Low(1), face.Low(2)};
		const size_t axis = BlockAxisOf(face.Facing());
		if ((corner & 1) != 0) at[(axis + 1) % 3] += face.Across();
		if ((corner & 2) != 0) at[(axis + 2) % 3] += face.Along();
		return at;
	}

	// The corners of the two triangles of a face, counter-clockwise seen from outside. They meet
	// along the brighter of its two diagonals, so a dark corner looks the same on all four sides.
	constexpr std::array<uint8_t, 6> BlockFaceTriangles(const BlockFace &face) {
		const bool flips = face.Shade(0) + face.Shade(3) < face.Shade(1) + face.Shade(2);
		std::array<uint8_t, 6> out = flips ? std::array<uint8_t, 6>{0, 1, 2, 2, 1, 3}
										   : std::array<uint8_t, 6>{0, 1, 3, 0, 3, 2};
		if (IsBlockFacingBack(face.Facing()))
			for (size_t triangle = 0; triangle < 6; triangle += 3)
				std::swap(out[triangle + 1], out[triangle + 2]);
		return out;
	}

	// The faces of one chunk.
	struct BlockChunkMesh {
		std::vector<BlockFace> Faces;
		// Where the run of each way begins in `Faces`, and the end of the last.
		std::array<uint32_t, BLOCK_FACINGS + 1> Runs{};
		// Half cells from the chunk's low corner to the plane of each run that an eye passes first:
		// the lowest for a run that looks towards more, the highest for the others. An eye on the
		// other side of it sees none of the run.
		std::array<uint8_t, BLOCK_FACINGS> Planes{};
		// The layers in it, a bit for each.
		uint32_t Kinds = 0;
		// Metres from the chunk's low corner.
		core::AABB Bounds;

		std::span<const BlockFace> Run(NormalId facing) const {
			const auto at = size_t(facing);
			return std::span(Faces).subspan(Runs[at], Runs[at + 1] - Runs[at]);
		}
	};

	// The runs of a chunk an eye may see, a bit for each by `NormalId`. Three past it on all axes,
	// up to five level with it, and more only for an eye in the chunk.
	//
	// @param eye Half cells from the chunk's low corner.
	uint32_t BlockRunsSeen(
		const std::array<uint32_t, BLOCK_FACINGS + 1> &runs,
		const std::array<uint8_t, BLOCK_FACINGS> &planes,
		const std::array<double, 3> &eye
	);
	// Those light or a picture without a vanishing point sees.
	//
	// @param way The way the light goes, or the picture looks.
	uint32_t BlockRunsFacing(const std::array<uint32_t, BLOCK_FACINGS + 1> &runs, const core::Vector3 &way);

	// The heights of the land over the cells of a column of chunks and one round it, read once for
	// all the chunks over each other.
	struct BlockColumn {
		static constexpr int32_t SIDE = TERRAIN_CHUNK_CELLS + 2;

		int32_t X = 0, Z = 0;
		uint8_t Level = 0;
		std::vector<float> Heights;
		float Lowest = 0.0f, Highest = 0.0f;

		// At a cell counted from the column's own low one, from -1 to 32.
		float At(int32_t x, int32_t z) const {
			return Heights[size_t(z + 1) * SIDE + size_t(x + 1)];
		}
	};
	// @threadsafe
	BlockColumn SampleBlockColumn(const BlockGround &ground, int32_t x, int32_t z, uint8_t level);

	// Whether a chunk may have a face. False is certain, and costs no more than a look at the
	// heights of its column and at the edits near it.
	bool MayHaveBlockFaces(
		const BlockGround &ground,
		const BlockColumn &column,
		const TerrainChunkKey &key,
		const TerrainSurroundings &around
	);

	// Makes the faces of one chunk. Pure, so any thread may run it. No faces is a chunk nobody
	// sees anything of: all air, or all ground.
	//
	// @param column The heights of the chunk's own column.
	// @param around The levels of its neighbours, each at most one from its own.
	//@{
	BlockChunkMesh MeshBlockChunk(
		const BlockGround &ground,
		const BlockColumn &column,
		const TerrainChunkKey &key,
		const TerrainSurroundings &around
	);
	BlockChunkMesh
	MeshBlockChunk(const BlockGround &ground, const TerrainChunkKey &key, const TerrainSurroundings &around);
	//@}

	// A signature of all a chunk's faces are made from: where it is, the recipe there, the layers'
	// rules, the edits in it and those one cell round it, and the levels beside it. Equal ones are
	// equal meshes. Never zero. A change of a colour or a material leaves it as it is, and so does
	// a cube that no cell of the chunk touches.
	uint64_t BlockChunkSignature(
		const BlockGround &ground, const TerrainChunkKey &key, const TerrainSurroundings &around
	);
}
