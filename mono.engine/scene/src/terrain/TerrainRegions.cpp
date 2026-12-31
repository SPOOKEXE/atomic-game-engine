// See `TerrainRegions.hpp`.

#include "TerrainRegions.hpp"

#include "../PropertyTags.hpp"
#include "../editable/SavedBlob.hpp"

#include <engine/core/Bytes.hpp>
#include <engine/core/Log.hpp>
#include <engine/ecs/Classes.hpp>
#include <engine/ecs/Components.hpp>
#include <engine/ecs/Property.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/world/CellSpill.hpp>

#include <algorithm>
#include <array>
#include <cstring>
#include <mutex>
#include <string>
#include <utility>
#include <zstd.h>

namespace engine::scene {
	namespace {
		// By `TerrainMatter`: "TRG1" and "TRW1".
		constexpr std::array<uint32_t, TERRAIN_MATTERS> REGION_FORMATS{0x31475254, 0x31575254};
		// "ATR1", before a packed region.
		constexpr std::array<std::byte, 4> REGION_MARK{
			std::byte{'A'}, std::byte{'T'}, std::byte{'R'}, std::byte{'1'}
		};
		// "TPK1".
		constexpr uint32_t PACK_FORMAT = 0x314B5054;
		// "TRP1": a region that follows packed, behind its size.
		constexpr uint32_t PACKED_REGION_FORMAT = 0x31505254;
		constexpr std::string_view RAW_PACK = "atomic-terrain-pack-raw-1:";
		constexpr std::string_view PACKED_PACK = "atomic-terrain-pack-1:";
		// Of a pack that would not be worth a file of its own.
		constexpr size_t SMALLEST_SPILL = 4096;
		constexpr size_t MAXIMUM_PACK_BYTES =
			detail::MAXIMUM_PACK_REGIONS * (MAXIMUM_TERRAIN_REGION_BYTES + 32);

		struct FreeContext {
			void operator()(ZSTD_CCtx *context) const {
				ZSTD_freeCCtx(context);
			}
		};
		using Context = std::unique_ptr<ZSTD_CCtx, FreeContext>;

		Context PackingContext() {
			Context context(ZSTD_createCCtx());
			ZSTD_CCtx_setParameter(context.get(), ZSTD_c_checksumFlag, 1);
			return context;
		}

		void AppendPacked(ZSTD_CCtx *context, const TerrainRegion &region, std::vector<std::byte> &out) {
			core::ByteWriter writer;
			detail::WriteRegion(writer, region);
			const std::span<const std::byte> bytes = writer.Bytes();
			out.insert(out.end(), REGION_MARK.begin(), REGION_MARK.end());
			const size_t from = out.size();
			out.resize(from + ZSTD_compressBound(bytes.size()));
			const size_t written =
				ZSTD_compress2(context, out.data() + from, out.size() - from, bytes.data(), bytes.size());
			// Into a buffer of the bound size it cannot fail.
			out.resize(from + (ZSTD_isError(written) ? 0 : written));
		}

		void WriteTerrainPacks(core::ByteWriter &writer, const void *source, size_t count) {
			const auto *packs = static_cast<const TerrainPack *>(source);
			for (size_t index = 0; index < count; ++index)
				detail::WritePack(writer, packs[index]);
		}

		void ReadTerrainPacks(core::ByteReader &reader, void *destination, size_t count) {
			auto *packs = static_cast<TerrainPack *>(destination);
			for (size_t index = 0; index < count; ++index)
				if (!detail::ReadPack(reader, packs[index])) {
					reader.Fail();
					return;
				}
		}

		// A pack as saved text, for a document.
		ecs::PropertyDescriptor PackRegionsProperty() {
			ecs::PropertyDescriptor property;
			property.Name = core::Name("Regions");
			property.Type = ecs::PropertyType::String;
			property.Size = sizeof(std::string);
			property.Scriptable = false;
			property.Reads = &ecs::ComponentSet::Intern({ecs::Components::Of<TerrainPack>()});
			property.Writes = property.Reads;
			property.Get = [](const ecs::Store &store, ecs::Entity instance, void *out) -> bool {
				const auto *pack = store.Get<TerrainPack>(instance);
				if (pack == nullptr) return false;
				core::ByteWriter writer;
				detail::WritePack(writer, *pack);
				*static_cast<std::string *>(out) = detail::EncodeSavedBlob(PACKED_PACK, writer.Bytes());
				return true;
			};
			property.Set = [](ecs::Store &store, ecs::Entity instance, const void *value) -> bool {
				std::vector<std::byte> bytes;
				if (!detail::DecodeSavedBlob(
						*static_cast<const std::string *>(value),
						RAW_PACK,
						PACKED_PACK,
						MAXIMUM_PACK_BYTES,
						bytes
					))
					return false;
				core::ByteReader reader(bytes);
				TerrainPack pack;
				if (!detail::ReadPack(reader, pack) || reader.Remaining() != 0) return false;
				store.Set(instance, std::move(pack));
				return true;
			};
			return property;
		}
	}

	TerrainPackBytes::TerrainPackBytes(std::vector<std::byte> bytes, world::CellSpill *spill)
		: Count(bytes.size()), Memory(std::move(bytes)) {
		if (spill == nullptr || Count < SMALLEST_SPILL || !spill->Accepts()) return;
		Laid = spill->Put(Memory);
		if (Laid != nullptr) Memory = {};
	}

	bool TerrainPackBytes::Read(std::vector<std::byte> &out) const {
		if (Laid != nullptr) return Laid->Read(out) && out.size() == Count;
		out = Memory;
		return true;
	}

	uint32_t detail::BricksIn(const TerrainRegion &region) {
		return uint32_t(std::ranges::count_if(region.Bricks, [](const auto &brick) {
			return brick != nullptr;
		}));
	}

	void detail::SignRegion(TerrainRegion &region) {
		uint64_t key = TerrainMix(uint32_t(region.X), uint32_t(region.Y));
		key = TerrainMix(key, uint32_t(region.Z));
		for (const uint64_t part : region.Signatures)
			key = TerrainMix(key, part);
		if (region.Matter != TerrainMatter::Ground) key = TerrainMix(key, uint64_t(region.Matter));
		region.Key = key == 0 ? 1 : key;
		region.Packed = nullptr;
	}

	void detail::WriteRegion(core::ByteWriter &writer, const TerrainRegion &region) {
		writer.WriteUInt32(REGION_FORMATS[size_t(region.Matter)]);
		writer.WriteInt32(region.X);
		writer.WriteInt32(region.Y);
		writer.WriteInt32(region.Z);
		uint8_t held = 0;
		for (size_t index = 0; index < TERRAIN_REGION_BRICKS; ++index)
			if (region.Bricks[index] != nullptr) held |= uint8_t(1u << index);
		writer.WriteUInt8(held);
		for (const auto &brick : region.Bricks)
			if (brick != nullptr) WriteTerrainBrick(writer, *brick);
	}

	bool detail::ReadRegion(core::ByteReader &reader, TerrainRegion &out) {
		const auto format = std::ranges::find(REGION_FORMATS, reader.ReadUInt32());
		if (format == REGION_FORMATS.end()) return false;
		TerrainRegion region;
		region.Matter = TerrainMatter(format - REGION_FORMATS.begin());
		region.X = reader.ReadInt32();
		region.Y = reader.ReadInt32();
		region.Z = reader.ReadInt32();
		if (!InLattice(PlaceOf(region))) return false;
		const uint8_t held = reader.ReadUInt8();
		if (reader.Failed()) return false;
		for (size_t index = 0; index < TERRAIN_REGION_BRICKS; ++index) {
			if ((held >> index & 1) == 0) continue;
			auto brick = std::make_shared<TerrainBrick>();
			if (!ReadTerrainBrick(reader, *brick)) return false;
			region.Signatures[index] = TerrainBrickSignature(*brick);
			region.Bricks[index] = std::move(brick);
		}
		SignRegion(region);
		out = std::move(region);
		return true;
	}

	void detail::WriteHeldRegion(core::ByteWriter &writer, const TerrainRegion &region) {
		if (region.Packed == nullptr) return WriteRegion(writer, region);
		writer.WriteUInt32(PACKED_REGION_FORMAT);
		writer.WriteUInt32(uint32_t(region.Packed->size()));
		writer.WriteRaw(region.Packed->data(), region.Packed->size());
	}

	bool detail::ReadHeldRegion(core::ByteReader &reader, TerrainRegion &out) {
		core::ByteReader ahead = reader;
		if (ahead.ReadUInt32() != PACKED_REGION_FORMAT) return ReadRegion(reader, out);
		(void)reader.ReadUInt32();
		const uint32_t size = reader.ReadUInt32();
		if (reader.Failed() || size > MAXIMUM_HELD_REGION_BYTES || size > reader.Remaining()) return false;
		std::vector<std::byte> bytes(size);
		reader.ReadRaw(bytes.data(), bytes.size());
		if (reader.Failed() || UnpackRegion(bytes, out) != nullptr) return false;
		out.Packed = std::make_shared<const std::vector<std::byte>>(std::move(bytes));
		return true;
	}

	std::vector<std::byte> detail::PackRegion(const TerrainRegion &region) {
		if (region.Packed != nullptr) return *region.Packed;
		std::vector<std::byte> out;
		AppendPacked(PackingContext().get(), region, out);
		return out;
	}

	const char *detail::UnpackRegion(std::span<const std::byte> bytes, TerrainRegion &out) {
		if (bytes.size() > MAXIMUM_TERRAIN_REGION_BYTES) return "its bytes are too many";
		if (bytes.size() < REGION_MARK.size() ||
			!std::ranges::equal(bytes.first(REGION_MARK.size()), REGION_MARK))
			return "its bytes are not those of a saved region";
		bytes = bytes.subspan(REGION_MARK.size());
		constexpr const char *DAMAGED = "its bytes are cut short or damaged";
		// One frame and nothing after it. What it says of its size is read before anything is
		// put aside for it.
		const size_t frame = ZSTD_findFrameCompressedSize(bytes.data(), bytes.size());
		if (ZSTD_isError(frame) || frame != bytes.size()) return DAMAGED;
		const unsigned long long size = ZSTD_getFrameContentSize(bytes.data(), bytes.size());
		if (size == ZSTD_CONTENTSIZE_UNKNOWN || size == ZSTD_CONTENTSIZE_ERROR || size > MAXIMUM_REGION_BYTES)
			return DAMAGED;
		std::vector<std::byte> plain(static_cast<size_t>(size));
		const size_t read = ZSTD_decompress(plain.data(), plain.size(), bytes.data(), bytes.size());
		if (ZSTD_isError(read) || read != plain.size()) return DAMAGED;
		core::ByteReader reader(plain);
		TerrainRegion region;
		if (!ReadRegion(reader, region) || reader.Remaining() != 0) return "its bytes hold no ground";
		if (BricksIn(region) == 0) return "its bytes hold nothing that was edited";
		out = std::move(region);
		return nullptr;
	}

	detail::PackedPatch detail::PackRegions(std::span<const TerrainRegion> regions) {
		PackedPatch packed;
		packed.Regions.reserve(regions.size());
		const Context context = PackingContext();
		for (const TerrainRegion &region : regions) {
			const size_t from = packed.Bytes.size();
			if (region.Packed != nullptr)
				packed.Bytes.insert(packed.Bytes.end(), region.Packed->begin(), region.Packed->end());
			else
				AppendPacked(context.get(), region, packed.Bytes);
			packed.Regions.push_back(
				{PlaceOf(region),
				 region.Key,
				 uint32_t(from),
				 uint32_t(packed.Bytes.size() - from),
				 BricksIn(region)}
			);
		}
		packed.Bytes.shrink_to_fit();
		return packed;
	}

	std::vector<TerrainRegion> detail::UnpackRegions(const TerrainPack &pack) {
		std::vector<TerrainRegion> out;
		std::vector<std::byte> bytes;
		if (pack.Bytes == nullptr || !pack.Bytes->Read(bytes)) {
			ENGINE_ERROR(
				"terrain: {} edited regions round patch {}, {}, {} could not be read back from the disk",
				pack.Regions.size(),
				pack.Patch[0],
				pack.Patch[1],
				pack.Patch[2]
			);
			return out;
		}
		out.reserve(pack.Regions.size());
		for (const TerrainPack::Region &held : pack.Regions) {
			TerrainRegion region;
			const char *fault = "its bytes are not all there";
			const bool whole = size_t(held.Offset) + held.Size <= bytes.size();
			const auto part = std::span(bytes).subspan(whole ? held.Offset : 0, whole ? held.Size : 0);
			if (whole) fault = UnpackRegion(part, region);
			if (fault == nullptr && (PlaceOf(region) != held.Place || region.Key != held.Key))
				fault = "its bytes are those of another region";
			if (fault != nullptr) {
				ENGINE_ERROR(
					"terrain: the edits of region {} are lost, as {}", TerrainRegionName(held.Place), fault
				);
				continue;
			}
			region.Packed = std::make_shared<const std::vector<std::byte>>(part.begin(), part.end());
			out.push_back(std::move(region));
		}
		return out;
	}

	void detail::SignPack(TerrainPack &pack) {
		uint64_t key = 1;
		for (const int32_t part : pack.Patch)
			key = TerrainMix(key, uint32_t(part));
		for (const TerrainPack::Region &region : pack.Regions)
			key = TerrainMix(key, region.Key);
		pack.Key = key == 0 ? 1 : key;
	}

	void detail::WritePack(core::ByteWriter &writer, const TerrainPack &pack) {
		std::vector<std::byte> bytes;
		// A component that was never filled, or whose file is gone, is a pack of nothing.
		const bool whole = pack.Bytes != nullptr && pack.Bytes->Read(bytes);
		if (!whole && !pack.Regions.empty())
			ENGINE_ERROR(
				"terrain: {} edited regions could not be saved, as the disk does not give them back",
				pack.Regions.size()
			);
		writer.WriteUInt32(PACK_FORMAT);
		for (const int32_t part : pack.Patch)
			writer.WriteInt32(part);
		writer.WriteUInt32(whole ? uint32_t(pack.Regions.size()) : 0);
		if (!whole) return;
		for (const TerrainPack::Region &region : pack.Regions) {
			writer.WriteInt32(region.Place.X);
			writer.WriteInt32(region.Place.Y);
			writer.WriteInt32(region.Place.Z);
			writer.WriteUInt8(uint8_t(region.Place.Matter));
			writer.WriteUInt8(uint8_t(region.Bricks));
			writer.WriteUInt64(region.Key);
			writer.WriteUInt32(region.Size);
		}
		writer.WriteRaw(bytes.data(), bytes.size());
	}

	bool detail::ReadPack(core::ByteReader &reader, TerrainPack &out) {
		if (reader.ReadUInt32() != PACK_FORMAT) return false;
		TerrainPack pack;
		for (int32_t &part : pack.Patch)
			part = reader.ReadInt32();
		const uint32_t count = reader.ReadUInt32();
		if (reader.Failed() || count > MAXIMUM_PACK_REGIONS) return false;
		size_t bytes = 0;
		for (uint32_t index = 0; index < count; ++index) {
			TerrainPack::Region region;
			region.Place.X = reader.ReadInt32();
			region.Place.Y = reader.ReadInt32();
			region.Place.Z = reader.ReadInt32();
			const uint8_t matter = reader.ReadUInt8();
			region.Bricks = reader.ReadUInt8();
			region.Key = reader.ReadUInt64();
			region.Size = reader.ReadUInt32();
			region.Offset = uint32_t(bytes);
			if (reader.Failed() || matter >= TERRAIN_MATTERS) return false;
			region.Place.Matter = TerrainMatter(matter);
			if (!InLattice(region.Place) || PatchOf(region.Place) != pack.Patch || region.Bricks == 0 ||
				region.Bricks > TERRAIN_REGION_BRICKS || region.Size > MAXIMUM_TERRAIN_REGION_BYTES)
				return false;
			if (!pack.Regions.empty() && !(pack.Regions.back().Place < region.Place)) return false;
			bytes += region.Size;
			pack.Regions.push_back(region);
		}
		if (bytes > reader.Remaining()) return false;
		std::vector<std::byte> held(bytes);
		reader.ReadRaw(held.data(), held.size());
		pack.Bytes = std::make_shared<const TerrainPackBytes>(std::move(held));
		SignPack(pack);
		out = std::move(pack);
		return !reader.Failed();
	}

	void RegisterTerrainPackComponent() {
		ecs::Components::Register<TerrainPack>(
			"scene.TerrainPack",
			WriteTerrainPacks,
			ReadTerrainPacks,
			uint32_t(MAXIMUM_PACK_BYTES),
			[](const void *value) { return static_cast<const TerrainPack *>(value)->Key; }
		);
	}

	void RegisterTerrainPackClass(ecs::ClassId instance) {
		using ecs::Classes;
		const ecs::ClassId pack =
			Classes::Register("TerrainPack", instance, std::array{ecs::Components::Of<TerrainPack>()});
		Classes::SetCreatable(pack, false);
		Classes::SetStudioVisible(pack, false);
		Classes::SetAuthorityOnly(pack, true);
		Classes::Computed(pack, PackRegionsProperty());
		TagDeclaredProperties(pack, core::Name("Terrain"));
		constexpr ecs::PropertyDoc PACK_DOCS[] = {
			{"Regions",
			 "Edited ground of a planet that nobody is near, 128 voxels a side, packed as text for a saved "
			 "file."},
		};
		Classes::Document(pack, PACK_DOCS);
	}
}
