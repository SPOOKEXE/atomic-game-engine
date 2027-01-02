#include "terrain/TerrainRegions.hpp"

#include <engine/core/Bytes.hpp>

#include <algorithm>
#include <cstdint>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <memory>
#include <span>
#include <string_view>
#include <vector>

// The edited ground of a planet as it comes from a data store, a place file or a server. The
// first byte says which reader the rest is for. What is inside a packed region is read as it is,
// for whoever forges one packs it properly.
namespace {
	using namespace engine::scene;

	enum Reader : uint8_t { REGION, PACKED_REGION, PACK, NAME, READERS };

	void Require(bool condition, const char *what) {
		if (condition) return;
		std::cerr << what << '\n';
		std::abort();
	}

	TerrainRegion Seed(int32_t x, TerrainMatter matter) {
		TerrainRegion region;
		region.X = x, region.Y = -2, region.Z = 5;
		region.Matter = matter;
		for (const size_t index : {1, 6}) {
			auto brick = std::make_shared<TerrainBrick>();
			for (size_t corner = 0; corner < brick->Distance.size(); ++corner)
				brick->Distance[corner] = int8_t(int(corner / 256) * 16 - 120);
			brick->Material.fill(uint8_t(index));
			region.Signatures[index] = TerrainBrickSignature(*brick);
			region.Bricks[index] = std::move(brick);
		}
		detail::SignRegion(region);
		return region;
	}

	void CheckRegion(const TerrainRegion &region) {
		Require(detail::InLattice(detail::PlaceOf(region)), "a region is outside the ground");
		for (size_t index = 0; index < region.Bricks.size(); ++index)
			Require(
				region.Bricks[index] == nullptr
					? region.Signatures[index] == 0
					: region.Signatures[index] == TerrainBrickSignature(*region.Bricks[index]),
				"a brick has another's signature"
			);
		if (detail::BricksIn(region) == 0) return;
		const std::vector<std::byte> packed = detail::PackRegion(region);
		Require(packed.size() <= MAXIMUM_TERRAIN_REGION_BYTES, "a region is larger than any may be");
		TerrainRegion again;
		Require(detail::UnpackRegion(packed, again) == nullptr, "a region is not read back");
		Require(again.Key == region.Key, "a region is another once packed");
	}
}

extern "C" int LLVMFuzzerInitialize(int *count, char ***arguments) {
	if (*count != 3 || std::string_view((*arguments)[1]) != "--write-seeds") return 0;
	const std::filesystem::path directory((*arguments)[2]);
	std::filesystem::create_directories(directory);
	const auto write = [&](const char *name, Reader reader, std::span<const std::byte> bytes) {
		std::ofstream file(directory / name, std::ios::binary);
		file.put(char(reader));
		file.write(reinterpret_cast<const char *>(bytes.data()), std::streamsize(bytes.size()));
		Require(file.good(), "a seed was not written");
	};
	const std::vector regions{Seed(4, TerrainMatter::Ground), Seed(5, TerrainMatter::Water)};
	engine::core::ByteWriter plain;
	detail::WriteRegion(plain, regions[0]);
	write("region", REGION, plain.Bytes());
	write("packed", PACKED_REGION, detail::PackRegion(regions[1]));
	TerrainRegion held = regions[1];
	held.Packed = std::make_shared<const std::vector<std::byte>>(detail::PackRegion(held));
	engine::core::ByteWriter travels;
	detail::WriteHeldRegion(travels, held);
	write("held", REGION, travels.Bytes());
	detail::PackedPatch packed = detail::PackRegions(regions);
	TerrainPack pack;
	pack.Patch = detail::PatchOf(detail::PlaceOf(regions[0]));
	pack.Regions = std::move(packed.Regions);
	pack.Bytes = std::make_shared<const TerrainPackBytes>(std::move(packed.Bytes));
	engine::core::ByteWriter whole;
	detail::WritePack(whole, pack);
	write("pack", PACK, whole.Bytes());
	constexpr std::string_view KEY = "12,-3,40,water";
	write("name", NAME, std::as_bytes(std::span(KEY)));
	std::cout << "wrote 5 terrain edit seeds\n";
	std::exit(0);
}

extern "C" int LLVMFuzzerTestOneInput(const uint8_t *input, size_t size) {
	if (size == 0) return 0;
	const std::span<const std::byte> bytes(reinterpret_cast<const std::byte *>(input + 1), size - 1);
	engine::core::ByteReader reader(bytes);
	switch (input[0] % READERS) {
	case REGION: {
		TerrainRegion region;
		if (detail::ReadHeldRegion(reader, region)) CheckRegion(region);
		break;
	}
	case PACKED_REGION: {
		TerrainRegion region;
		const char *const why = detail::UnpackRegion(bytes, region);
		if (why == nullptr)
			CheckRegion(region);
		else
			Require(*why != 0, "is refused without a reason");
		break;
	}
	case PACK: {
		TerrainPack pack;
		if (!detail::ReadPack(reader, pack)) break;
		Require(pack.Regions.size() <= detail::MAXIMUM_PACK_REGIONS, "a pack has too many regions");
		Require(pack.Bytes != nullptr, "a pack has no bytes");
		const std::vector<TerrainRegion> out = detail::UnpackRegions(pack);
		Require(out.size() <= pack.Regions.size(), "a pack gave more than it has");
		for (const TerrainRegion &region : out)
			Require(detail::PatchOf(detail::PlaceOf(region)) == pack.Patch, "a region is of another patch");
		engine::core::ByteWriter writer;
		detail::WritePack(writer, pack);
		engine::core::ByteReader back(writer.Bytes());
		TerrainPack again;
		Require(detail::ReadPack(back, again) && again.Key == pack.Key, "a pack is another once written");
		break;
	}
	default: {
		const std::string_view name(reinterpret_cast<const char *>(bytes.data()), bytes.size());
		if (const auto key = ParseTerrainRegionName(name))
			Require(TerrainRegionName(*key) == name && name.size() <= 40, "a region has two names");
	}
	}
	return 0;
}
