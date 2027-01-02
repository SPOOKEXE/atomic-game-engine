#pragma once

// The edited regions of the ground as bytes: on the wire, in a save, in a pack and in the hands
// of a script.
//
// @tier L7 · shared

#include <engine/scene/terrain/SmoothTerrain.hpp>
#include <engine/scene/terrain/TerrainEdits.hpp>

#include <array>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <span>
#include <vector>

namespace engine::core {
	class ByteReader;
	class ByteWriter;
}

namespace engine::world {
	class SpilledCell;
}

namespace engine::scene {
	// The bytes of a pack's regions, one after the other. Never changed once made, so a copy of a
	// world shares them.
	class TerrainPackBytes {
	  public:
		// @param spill Where the host keeps such things, used when they are worth a file.
		explicit TerrainPackBytes(std::vector<std::byte> bytes, world::CellSpill *spill = nullptr);

		size_t Size() const {
			return Count;
		}
		bool OnDisk() const {
			return Laid != nullptr;
		}
		// On any thread.
		//
		// @return False when the disk does not give them back.
		bool Read(std::vector<std::byte> &out) const;

	  private:
		size_t Count = 0;
		std::vector<std::byte> Memory;
		std::shared_ptr<world::SpilledCell> Laid;
	};
}

namespace engine::scene::detail {
	// Regions further out than the lattice goes.
	inline constexpr int32_t MAXIMUM_REGION = (1 << 27) / (TERRAIN_BRICK * TERRAIN_REGION);
	inline constexpr uint32_t MAXIMUM_REGION_BYTES =
		64 + uint32_t(TERRAIN_REGION_BRICKS) * MAXIMUM_TERRAIN_BRICK_BYTES;

	// And packed, with its mark and the little that bytes which cannot be packed grow by.
	inline constexpr uint32_t MAXIMUM_HELD_REGION_BYTES =
		MAXIMUM_REGION_BYTES + (MAXIMUM_REGION_BYTES >> 8) + 256;

	inline TerrainRegionKey PlaceOf(const TerrainRegion &region) {
		return {region.X, region.Y, region.Z, region.Matter};
	}
	inline TerrainRegionKey RegionOf(const TerrainBrickKey &key, TerrainMatter matter) {
		return {key.X >> 1, key.Y >> 1, key.Z >> 1, matter};
	}
	inline size_t BrickInRegion(const TerrainBrickKey &key) {
		return size_t(key.X & 1) + size_t(key.Y & 1) * 2 + size_t(key.Z & 1) * 4;
	}
	inline TerrainBrickKey BrickOfRegion(const TerrainRegionKey &region, size_t index) {
		return {
			region.X * TERRAIN_REGION + int32_t(index & 1),
			region.Y * TERRAIN_REGION + int32_t((index >> 1) & 1),
			region.Z * TERRAIN_REGION + int32_t((index >> 2) & 1)
		};
	}
	// In patches from the world's zero.
	using PatchKey = std::array<int32_t, 3>;
	inline PatchKey PatchOf(const TerrainRegionKey &key) {
		return {key.X >> 2, key.Y >> 2, key.Z >> 2};
	}
	static_assert(TERRAIN_PATCH == 4);
	// Both matters in every place of a patch.
	inline constexpr size_t MAXIMUM_PACK_REGIONS =
		TERRAIN_MATTERS * TERRAIN_PATCH * TERRAIN_PATCH * TERRAIN_PATCH;
	inline bool InLattice(const TerrainRegionKey &key) {
		for (const int32_t part : {key.X, key.Y, key.Z})
			if (part < -MAXIMUM_REGION || part >= MAXIMUM_REGION) return false;
		return true;
	}
	uint32_t BricksIn(const TerrainRegion &region);

	// Sets `TerrainRegion::Key`.
	void SignRegion(TerrainRegion &region);

	// One region with nothing round it. `ReadRegion` refuses what is not whole or has a place or a
	// number no region has.
	//@{
	void WriteRegion(core::ByteWriter &writer, const TerrainRegion &region);
	bool ReadRegion(core::ByteReader &reader, TerrainRegion &out);
	//@}
	// The component's own form: that, or its packed bytes behind their size where it has them.
	//@{
	void WriteHeldRegion(core::ByteWriter &writer, const TerrainRegion &region);
	bool ReadHeldRegion(core::ByteReader &reader, TerrainRegion &out);
	//@}

	// The same with a mark before it, packed and with a check sum: the form of a pack and of
	// `ReadTerrainRegion`. On any thread.
	//@{
	std::vector<std::byte> PackRegion(const TerrainRegion &region);
	// @return Null, or why the bytes are refused.
	const char *UnpackRegion(std::span<const std::byte> bytes, TerrainRegion &out);
	//@}

	// The regions of one patch packed together, and out of it again. On any thread.
	//@{
	struct PackedPatch {
		std::vector<TerrainPack::Region> Regions;
		std::vector<std::byte> Bytes;
	};
	// @param regions Of one patch, in order of their places.
	PackedPatch PackRegions(std::span<const TerrainRegion> regions);
	// Leaves out, with an error in the log, what does not come back whole.
	std::vector<TerrainRegion> UnpackRegions(const TerrainPack &pack);
	//@}

	void SignPack(TerrainPack &pack);

	// The component's own form, with its bytes after it. `ReadPack` looks through all but the
	// packed regions themselves, which have check sums and are looked through when they are
	// taken out.
	//@{
	void WritePack(core::ByteWriter &writer, const TerrainPack &pack);
	bool ReadPack(core::ByteReader &reader, TerrainPack &out);
	//@}
}
